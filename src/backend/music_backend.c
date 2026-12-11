#define _GNU_SOURCE
#include "internal.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void *worker_main(void *);

const char *music_status_string(music_status s) {
    static const char *names[]={"OK","invalid value","not found","already exists",
        "busy","out of memory","I/O error","audio error","backend closed"};
    return (unsigned)s<sizeof names/sizeof *names ? names[s] : "unknown error";
}
void music_free(void *p) { free(p); }

static project *find_project(music_backend *b, music_project_id id) {
    for(project *p=b->projects;p;p=p->next) if(p->info.id==id) return p;
    return NULL;
}
static music_status report(project *p, music_status s, const char *message) {
    if(p) {
        p->status.last_error=s;
        snprintf(p->status.diagnostic,sizeof p->status.diagnostic,"%s",
                 s==MUSIC_OK ? (p->status.durability_warning ? "file published; directory sync failed, crash durability not confirmed" : "") : (message && *message ? message : music_status_string(s)));
    }
    return s;
}
static void result_path(music_backend *b, project *p, char path[PATH_MAX]) {
    storage_result_path(b,p,path,PATH_MAX);
}
static void status_copy(project *p, music_project_status *out) {
    *out=p->status;
    out->revision=p->data.revision;
    out->bpm=p->data.bpm;
    out->instrument=p->data.instrument;
    out->changes_pending=out->state==MUSIC_PLAYING && out->playing_revision!=out->revision;
    out->export_state=!out->exported_revision ? MUSIC_EXPORT_NONE :
        (out->exported_revision==out->revision ? MUSIC_EXPORT_READY : MUSIC_EXPORT_STALE);
}

music_status music_backend_create(const music_backend_options *o, music_backend **out) {
    if(!out) return MUSIC_INVALID;
    *out=NULL;
    if(!o || !o->soundfont || !*o->soundfont || (o->samples_dir && (o->dog_sample || o->fart_sample))) return MUSIC_INVALID;
    music_backend *b=calloc(1,sizeof *b);
    if(!b) return MUSIC_NO_MEMORY;
    b->lock_fd=-1;
    b->soundfont=realpath(o->soundfont,NULL);
    b->audio_driver=strdup(o->audio_driver ? o->audio_driver : "pulseaudio");
    music_status s=MUSIC_NO_MEMORY;
    if(!b->soundfont) { s=MUSIC_IO; goto fail; }
    if(!b->audio_driver) goto fail;
    /* Probe the actual bank, including all supported presets, before accepting
     * projects. No audio device is opened until play. */
    music_project_data defaults; model_defaults(&defaults);
    music_engine *probe=NULL; char error[256]={0};
    const char *sample_paths[MUSIC_SAMPLE_COUNT]={o->dog_sample,o->fart_sample};
    if(o->samples_dir) {
        b->samples_dir=realpath(o->samples_dir,NULL);
        if(!b->samples_dir) { s=MUSIC_IO; goto fail; }
    }
    for(int i=0;i<MUSIC_SAMPLE_COUNT;i++) if(sample_paths[i]) {
        b->legacy_sample_paths[i]=realpath(sample_paths[i],NULL);
        if(!b->legacy_sample_paths[i]) { s=MUSIC_IO; goto fail; }
    }
    s=b->samples_dir ? sample_directory_load(b->samples_dir,&b->samples,error,sizeof error) :
        sample_bank_load(sample_paths,&b->samples,error,sizeof error);
    if(s!=MUSIC_OK) goto fail;
    s=engine_create(b->soundfont,&b->samples,&defaults,&probe,error,sizeof error);
    if(s!=MUSIC_OK) goto fail;
    engine_destroy(probe);
    b->next_id=1;
    s=storage_init(b,o);
    if(s!=MUSIC_OK) goto fail;
    if(pthread_mutex_init(&b->mutex,NULL)) { s=MUSIC_IO; goto fail; }
    if(pthread_cond_init(&b->cond,NULL)) {
        pthread_mutex_destroy(&b->mutex); s=MUSIC_IO; goto fail;
    }
    if(pthread_create(&b->worker,NULL,worker_main,b)) {
        pthread_cond_destroy(&b->cond); pthread_mutex_destroy(&b->mutex);
        s=MUSIC_IO; goto fail;
    }
    *out=b; return MUSIC_OK;
fail:
    storage_close(b);
    sample_bank_free(&b->samples);
    free(b->samples_dir);
    for(int i=0;i<MUSIC_SAMPLE_COUNT;i++) free(b->legacy_sample_paths[i]);
    free(b->soundfont); free(b->audio_driver); free(b);
    return s;
}

void music_backend_destroy(music_backend *b) {
    if(!b) return;
    pthread_mutex_lock(&b->mutex); b->closing=1; b->stop_requested=1;
    pthread_cond_broadcast(&b->cond); pthread_mutex_unlock(&b->mutex);
    pthread_join(b->worker,NULL);
    storage_close(b);
    pthread_cond_destroy(&b->cond); pthread_mutex_destroy(&b->mutex);
    sample_bank_free(&b->samples);
    free(b->samples_dir);
    for(int i=0;i<MUSIC_SAMPLE_COUNT;i++) free(b->legacy_sample_paths[i]);
    free(b->soundfont); free(b->audio_driver); free(b);
}

music_status music_project_create(music_backend *b, const char *name, music_project_id *out) {
    if(out) *out=0;
    if(!b || !out || !music_valid_name(name)) return MUSIC_INVALID;
    pthread_mutex_lock(&b->mutex);
    music_status s=MUSIC_OK;
    if(b->closing) s=MUSIC_CLOSED;
    else if(b->active && b->active->status.state==MUSIC_EXPORTING) s=MUSIC_BUSY;
    else {
        for(project *p=b->projects;p;p=p->next)
            if(!strcmp(p->info.name,name)) { s=MUSIC_EXISTS; break; }
        size_t count=0; for(project *p=b->projects;p;p=p->next) ++count;
        if(s==MUSIC_OK && (count>=1024 || b->next_id==UINT64_MAX)) s=MUSIC_INVALID;
        if(s==MUSIC_OK) {
            project *p=calloc(1,sizeof *p);
            if(!p) s=MUSIC_NO_MEMORY;
            else {
                p->info.id=b->next_id; strcpy(p->info.name,name); model_defaults(&p->data);
                int committed=0;
                s=storage_save(b,p,&p->data,&committed);
                if(committed) { project_sync_result(p,0,committed==2); report(p,MUSIC_OK,NULL); ++b->next_id; p->next=b->projects; b->projects=p; *out=p->info.id; }
                else free(p);
            }
        }
    }
    pthread_mutex_unlock(&b->mutex); return s;
}

music_status music_project_list(music_backend *b, music_project_info **out, size_t *count) {
    if(!b || !out || !count) return MUSIC_INVALID;
    *out=NULL; *count=0; pthread_mutex_lock(&b->mutex);
    if(b->closing) { pthread_mutex_unlock(&b->mutex); return MUSIC_CLOSED; }
    size_t n=0; for(project *p=b->projects;p;p=p->next) ++n;
    music_project_info *list=n ? calloc(n,sizeof *list) : NULL;
    if(n && !list) { pthread_mutex_unlock(&b->mutex); return MUSIC_NO_MEMORY; }
    size_t i=n; for(project *p=b->projects;p;p=p->next) list[--i]=p->info;
    *out=list; *count=n; pthread_mutex_unlock(&b->mutex); return MUSIC_OK;
}

music_status music_project_get(music_backend *b, music_project_id id, music_project_data *out) {
    if(!b || !out) return MUSIC_INVALID;
    pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
    music_status s=b->closing ? MUSIC_CLOSED : (!p ? MUSIC_NOT_FOUND : MUSIC_OK);
    if(s==MUSIC_OK) *out=p->data;
    pthread_mutex_unlock(&b->mutex); return s;
}

music_status music_project_get_status(music_backend *b, music_project_id id, music_project_status *out) {
    if(!b || !out) return MUSIC_INVALID;
    pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
    music_status s=b->closing ? MUSIC_CLOSED : (!p ? MUSIC_NOT_FOUND : MUSIC_OK);
    if(s==MUSIC_OK) status_copy(p,out);
    pthread_mutex_unlock(&b->mutex); return s;
}

music_status music_project_write(music_backend *b, music_project_id id, music_field f,
                                 const void *bytes, size_t size) {
    if(!b) return MUSIC_INVALID;
    if(f==MUSIC_CONTROL) {
        char command[32];
        if(bytes && size<sizeof command && !memchr(bytes,0,size)) {
            memcpy(command,bytes,size); command[size]=0;
            char *start=command; while(isspace((unsigned char)*start)) ++start;
            size_t n=strlen(start); while(n && isspace((unsigned char)start[n-1])) start[--n]=0;
            if(!strcmp(start,"play")) return music_project_play(b,id);
            if(!strcmp(start,"stop")) return music_project_stop(b,id);
            if(!strcmp(start,"export")) return music_project_export(b,id);
        }
        pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
        music_status s=b->closing ? MUSIC_CLOSED : (!p ? MUSIC_NOT_FOUND :
            report(p,MUSIC_INVALID,"control accepts play, stop or export"));
        pthread_mutex_unlock(&b->mutex); return s;
    }
    pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
    music_status s=MUSIC_OK;
    if(b->closing) s=MUSIC_CLOSED;
    else if(!p) s=MUSIC_NOT_FOUND;
    else if(b->active && b->active->status.state==MUSIC_EXPORTING) s=report(p,MUSIC_BUSY,NULL);
    else {
        music_project_data copy=p->data; char error[256]={0};
        s=model_write(&copy,f,bytes,size,error,sizeof error);
        if(s==MUSIC_OK && (f==MUSIC_DOG || f==MUSIC_FART))
            s=sample_track_set(&copy,f==MUSIC_DOG ? "dog" : "fart",copy.samples[f==MUSIC_DOG ? 0 : 1]);
        if(s==MUSIC_OK && memcmp(&copy,&p->data,sizeof copy)) {
            if(p->data.revision==UINT64_MAX-1) s=MUSIC_INVALID;
            else {
                copy.revision=p->data.revision+1;
                int committed=0; s=storage_save(b,p,&copy,&committed);
                if(committed) { p->data=copy; project_sync_result(p,0,committed==2); }
                if(s!=MUSIC_OK) snprintf(error,sizeof error,"save project failed%s",committed?" after publication; directory sync failed":"; previous value retained");
            }
        }
        report(p,s,error);
    }
    pthread_mutex_unlock(&b->mutex); return s;
}

music_status music_project_read(music_backend *b, music_project_id id, music_field f,
                                char **out, size_t *size) {
    if(!b || !out || !size) return MUSIC_INVALID;
    *out=NULL; *size=0;
    pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
    music_status s=b->closing ? MUSIC_CLOSED : (!p ? MUSIC_NOT_FOUND : MUSIC_OK);
    if(s==MUSIC_OK && f==MUSIC_STATUS) {
        music_project_status st; status_copy(p,&st);
        static const char *states[]={"stopped","playing","exporting"};
        static const char *exports[]={"none","ready","stale"};
        static const char *instruments[]={"piano","guitar","bass","synth"};
        char text[1024];
        int n=snprintf(text,sizeof text,
            "durability_warning: %s\nstate: %s\nbpm: %d\ninstrument: %s\nchanges_pending: %s\nexport: %s\n"
            "duration_seconds: %.9f\nprogress: %.6f\nrevision: %" PRIu64 "\n"
            "playing_revision: %" PRIu64 "\nexported_revision: %" PRIu64 "\n"
            "last_error: %s\ndiagnostic: %s\n",
            st.durability_warning?"yes":"no",states[st.state],st.bpm,instruments[st.instrument],st.changes_pending?"yes":"no",
            exports[st.export_state],st.duration_seconds,st.progress,st.revision,
            st.playing_revision,st.exported_revision,music_status_string(st.last_error),st.diagnostic);
        *out=strdup(text);
        if(!*out) s=MUSIC_NO_MEMORY; else *size=(size_t)n;
    } else if(s==MUSIC_OK) s=model_read(&p->data,f,out,size);
    pthread_mutex_unlock(&b->mutex); return s;
}

static music_status begin(music_backend *b, music_project_id id, music_state state) {
    if(!b) return MUSIC_INVALID;
    pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
    music_status s=MUSIC_OK;
    if(b->closing) s=MUSIC_CLOSED;
    else if(!p) s=MUSIC_NOT_FOUND;
    else if(b->active) {
        if(state==MUSIC_PLAYING && b->active==p && p->status.state==MUSIC_PLAYING && !b->stop_requested)
            s=MUSIC_OK;
        else s=report(p,MUSIC_BUSY,NULL);
    } else {
        b->active=p; b->snapshot=p->data; b->stop_requested=0; ++b->job_serial;
        p->status.state=state; p->status.progress=0;
        if(state==MUSIC_PLAYING) p->status.playing_revision=p->data.revision;
        report(p,MUSIC_OK,NULL); pthread_cond_broadcast(&b->cond);
    }
    pthread_mutex_unlock(&b->mutex); return s;
}
music_status music_project_play(music_backend *b, music_project_id id) { return begin(b,id,MUSIC_PLAYING); }
music_status music_project_export(music_backend *b, music_project_id id) { return begin(b,id,MUSIC_EXPORTING); }

music_status music_project_stop(music_backend *b, music_project_id id) {
    if(!b) return MUSIC_INVALID;
    pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
    music_status s=MUSIC_OK;
    if(b->closing) s=MUSIC_CLOSED;
    else if(!p) s=MUSIC_NOT_FOUND;
    else if(b->active && b->active->status.state==MUSIC_EXPORTING) s=report(p,MUSIC_BUSY,NULL);
    else if(b->active==p) {
        uint64_t serial=b->job_serial;
        b->stop_requested=1; pthread_cond_broadcast(&b->cond);
        /* A concurrent play after this job finishes must not make this stop
         * wait for a different, newly started playback of the same project. */
        while(b->active==p && b->job_serial==serial && !b->closing)
            pthread_cond_wait(&b->cond,&b->mutex);
    }
    pthread_mutex_unlock(&b->mutex); return s;
}

music_status music_project_open_result(music_backend *b, music_project_id id, int *fd, uint64_t *size) {
    if(!b || !fd || !size) return MUSIC_INVALID;
    *fd=-1; *size=0;
    pthread_mutex_lock(&b->mutex); project *p=find_project(b,id);
    music_status s=b->closing ? MUSIC_CLOSED : (!p ? MUSIC_NOT_FOUND : MUSIC_OK);
    if(s==MUSIC_OK && !p->status.exported_revision) s=MUSIC_NOT_FOUND;
    if(s==MUSIC_OK) {
        char path[PATH_MAX]; result_path(b,p,path);
        int opened=open(path,O_RDONLY|O_CLOEXEC); struct stat st;
        if(opened<0) s=MUSIC_IO;
        else if(fstat(opened,&st)<0) { close(opened); s=MUSIC_IO; }
        else { *fd=opened; *size=(uint64_t)st.st_size; }
    }
    pthread_mutex_unlock(&b->mutex); return s;
}

static music_status export_audio(music_backend *b, project *p, music_engine *engine,
                                const music_project_data *snapshot, char *error, size_t n) {
    char temp[PATH_MAX], final[PATH_MAX];
    snprintf(temp,sizeof temp,"%s/exports/.musicfs-tmp-XXXXXX",b->storage); result_path(b,p,final);
    int fd=mkstemp(temp);
    if(fd<0) { snprintf(error,n,"create export: %s",strerror(errno)); return MUSIC_IO; }
    SF_INFO info={0}; info.samplerate=MUSIC_SAMPLE_RATE; info.channels=2;
    info.format=SF_FORMAT_WAV|SF_FORMAT_PCM_16;
    SNDFILE *file=sf_open_fd(fd,SFM_WRITE,&info,0);
    if(!file) { close(fd); unlink(temp); snprintf(error,n,"open WAV: %s",sf_strerror(NULL)); return MUSIC_IO; }
    sf_command(file,SFC_SET_CLIPPING,NULL,SF_TRUE);
    music_status s=MUSIC_OK;
    char metadata[128];
    snprintf(metadata,sizeof metadata,"musicfs:v1;project=%" PRIu64 ";revision=%" PRIu64,p->info.id,snapshot->revision);
    if(sf_set_string(file,SF_STR_COMMENT,metadata)) s=MUSIC_IO;
    uint64_t total=engine_total_frames(snapshot), done=0;
    float left[1024],right[1024],interleaved[2048];
    while(s==MUSIC_OK && done<total) {
        pthread_mutex_lock(&b->mutex); int closing=b->closing;
        p->status.progress=(double)done/(double)total; pthread_mutex_unlock(&b->mutex);
        if(closing) { s=MUSIC_CLOSED; break; }
        int frames=total-done>1024 ? 1024 : (int)(total-done);
        s=engine_render(engine,left,right,frames);
        if(s!=MUSIC_OK) { snprintf(error,n,"synthesizer render failed"); break; }
        for(int i=0;i<frames;i++) { interleaved[2*i]=left[i]; interleaved[2*i+1]=right[i]; }
        if(sf_writef_float(file,interleaved,frames)!=frames) {
            snprintf(error,n,"write WAV: %s",sf_strerror(file)); s=MUSIC_IO; break;
        }
        done+=(uint64_t)frames;
    }
    if(sf_close(file) && s==MUSIC_OK) { snprintf(error,n,"closing WAV failed"); s=MUSIC_IO; }
    if(s==MUSIC_OK && fsync(fd)) { snprintf(error,n,"sync WAV failed"); s=MUSIC_IO; }
    if(close(fd) && s==MUSIC_OK) { snprintf(error,n,"close WAV descriptor failed"); s=MUSIC_IO; }
    pthread_mutex_lock(&b->mutex);
    if(b->closing) s=MUSIC_CLOSED;
    if(s==MUSIC_OK && rename(temp,final)<0) {
        snprintf(error,n,"publish WAV: %s",strerror(errno)); s=MUSIC_IO;
    }
    if(s==MUSIC_OK) {
        p->status.exported_revision=snapshot->revision;
        p->status.duration_seconds=(double)total/MUSIC_SAMPLE_RATE; p->status.progress=1;
        project_sync_result(p,1,storage_sync_exports(b)!=0);
    }
    pthread_mutex_unlock(&b->mutex);
    if(s!=MUSIC_OK) unlink(temp);
    return s;
}

static void *worker_main(void *arg) {
    music_backend *b=arg;
    pthread_mutex_lock(&b->mutex);
    for(;;) {
        while(!b->active && !b->closing) pthread_cond_wait(&b->cond,&b->mutex);
        if(b->closing) break;
        project *p=b->active; music_project_data snapshot=b->snapshot;
        music_state state=p->status.state; pthread_mutex_unlock(&b->mutex);
        music_engine *engine=NULL; char error[256]={0};
        music_status s=engine_create(b->soundfont,&b->samples,&snapshot,&engine,error,sizeof error);
        pthread_mutex_lock(&b->mutex);
        int cancelled=b->closing || b->stop_requested;
        pthread_mutex_unlock(&b->mutex);
        if(s==MUSIC_OK && !cancelled) {
            if(state==MUSIC_EXPORTING) s=export_audio(b,p,engine,&snapshot,error,sizeof error);
            else {
                s=engine_play(engine,b->audio_driver,error,sizeof error);
                if(s==MUSIC_OK) {
                    pthread_mutex_lock(&b->mutex);
                    while(!b->closing && !b->stop_requested && !engine_failed(engine)) {
                        struct timespec until; clock_gettime(CLOCK_REALTIME,&until);
                        until.tv_nsec+=100000000;
                        if(until.tv_nsec>=1000000000) { until.tv_nsec-=1000000000; ++until.tv_sec; }
                        pthread_cond_timedwait(&b->cond,&b->mutex,&until);
                    }
                    pthread_mutex_unlock(&b->mutex);
                    if(engine_failed(engine)) { s=MUSIC_AUDIO; snprintf(error,sizeof error,"audio callback failed or output stopped responding"); }
                }
            }
        }
        engine_destroy(engine); /* Joins the audio callback before releasing its snapshot. */
        pthread_mutex_lock(&b->mutex);
        if(s!=MUSIC_CLOSED) report(p,s,error);
        p->status.state=MUSIC_STOPPED; b->active=NULL; b->stop_requested=0;
        pthread_cond_broadcast(&b->cond);
    }
    pthread_mutex_unlock(&b->mutex); return NULL;
}
