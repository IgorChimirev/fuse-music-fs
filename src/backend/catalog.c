#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <stdlib.h>
#include <stdio.h>

#include <string.h>

music_status sample_track_set(music_project_data *data,const char *name,const char *pattern) {
    char value[MUSIC_STEPS+1]; memcpy(value,pattern,sizeof value);
    pattern=value;
    size_t index=0;
    while(index<data->sample_track_count && strcmp(data->sample_tracks[index].name,name)) ++index;
    if(index==data->sample_track_count) {
        if(index==MUSIC_MAX_SAMPLES) return MUSIC_INVALID;
        strcpy(data->sample_tracks[index].name,name); ++data->sample_track_count;
    }
    strcpy(data->sample_tracks[index].pattern,pattern);
    if(!strcmp(name,"dog")) strcpy(data->samples[0],pattern);
    if(!strcmp(name,"fart")) strcpy(data->samples[1],pattern);
    return MUSIC_OK;
}
static project *lookup(music_backend *b,music_project_id id) {
    for(project *p=b->projects;p;p=p->next) if(p->info.id==id) return p;
    return NULL;
}
static const music_sample_track *find_track(const music_project_data *d,const char *name) {
    for(size_t i=0;i<d->sample_track_count;i++) if(!strcmp(d->sample_tracks[i].name,name)) return &d->sample_tracks[i];
    return NULL;
}
music_status music_samples_refresh(music_backend *b) {
    if(!b) return MUSIC_INVALID;
    pthread_mutex_lock(&b->mutex);
    music_status s=b->closing ? MUSIC_CLOSED : b->active ? MUSIC_BUSY : MUSIC_OK;
    if(s==MUSIC_OK) {
        sample_bank fresh; char error[256];
        const char *paths[MUSIC_SAMPLE_COUNT]={b->legacy_sample_paths[0],b->legacy_sample_paths[1]};
        s=b->samples_dir ? sample_directory_load(b->samples_dir,&fresh,error,sizeof error) : sample_bank_load(paths,&fresh,error,sizeof error);
        if(s==MUSIC_OK) { sample_bank_free(&b->samples); b->samples=fresh; }
    }
    pthread_mutex_unlock(&b->mutex); return s;
}
static music_status list_locked(music_backend *b,const project *p,music_sample_info **out,size_t *count) {
    /* The union may include 64 available sounds and 64 missing saved tracks. */
    music_sample_info *list=calloc(MUSIC_MAX_SAMPLES*2,sizeof *list);
    if(!list) return MUSIC_NO_MEMORY;
    size_t n=0;
    for(size_t i=0;i<b->samples.count;i++) if(b->samples.items[i].pcm) {
        strcpy(list[n].name,b->samples.names[i]); list[n].available=1;
        list[n++].duration_seconds=(double)b->samples.items[i].frames/MUSIC_SAMPLE_RATE;
    }
    if(p) for(size_t i=0;i<p->data.sample_track_count;i++) {
        const char *name=p->data.sample_tracks[i].name;
        if(sample_bank_find(&b->samples,name)) continue;
        strcpy(list[n++].name,name);
    }
    *out=list; *count=n; return MUSIC_OK;
}
music_status music_samples_list(music_backend *b,music_sample_info **out,size_t *count) {
    if(!b || !out || !count) return MUSIC_INVALID;
    *out=NULL; *count=0; pthread_mutex_lock(&b->mutex);
    music_status s=b->closing ? MUSIC_CLOSED : list_locked(b,NULL,out,count);
    pthread_mutex_unlock(&b->mutex); return s;
}
music_status music_project_sample_list(music_backend *b,music_project_id id,music_sample_info **out,size_t *count) {
    if(!b || !out || !count) return MUSIC_INVALID;
    *out=NULL; *count=0; pthread_mutex_lock(&b->mutex); project *p=lookup(b,id);
    music_status s=b->closing ? MUSIC_CLOSED : !p ? MUSIC_NOT_FOUND : list_locked(b,p,out,count);
    pthread_mutex_unlock(&b->mutex); return s;
}
music_status music_project_sample_write(music_backend *b,music_project_id id,const char *name,const void *bytes,size_t size) {
    if(!b || !music_valid_name(name)) return MUSIC_INVALID;
    pthread_mutex_lock(&b->mutex); project *p=lookup(b,id); char error[256]={0};
    music_status s=b->closing ? MUSIC_CLOSED : !p ? MUSIC_NOT_FOUND :
        (b->active && b->active->status.state==MUSIC_EXPORTING) ? MUSIC_BUSY : MUSIC_OK;
    if(s==MUSIC_OK && !sample_bank_find(&b->samples,name) && !find_track(&p->data,name)) s=MUSIC_NOT_FOUND;
    if(s==MUSIC_OK) {
        music_project_data copy=p->data;
        /* Reuse the exact same pattern parser as drums and legacy tracks. */
        s=model_write(&copy,MUSIC_DOG,bytes,size,error,sizeof error);
        if(s==MUSIC_OK) {
            char pattern[MUSIC_STEPS+1]; strcpy(pattern,copy.samples[0]);
            copy=p->data; s=sample_track_set(&copy,name,pattern);
        }
        if(s==MUSIC_OK && memcmp(&copy,&p->data,sizeof copy)) {
            if(copy.revision==UINT64_MAX-1) s=MUSIC_INVALID;
            else {
                ++copy.revision; int committed=0;
                s=storage_save(b,p,&copy,&committed); if(committed) { p->data=copy; project_sync_result(p,0,committed==2); }
            }
        }
    }
    if(p) { p->status.last_error=s; snprintf(p->status.diagnostic,sizeof p->status.diagnostic,"%s",s==MUSIC_OK ? (p->status.durability_warning ? "file published; directory sync failed, crash durability not confirmed" : "") : error[0] ? error : music_status_string(s)); }
    pthread_mutex_unlock(&b->mutex); return s;
}
music_status music_project_sample_read(music_backend *b,music_project_id id,const char *name,char **out,size_t *size) {
    if(!b || !out || !size || !music_valid_name(name)) return MUSIC_INVALID;
    *out=NULL; *size=0; pthread_mutex_lock(&b->mutex); project *p=lookup(b,id);
    music_status s=b->closing ? MUSIC_CLOSED : !p ? MUSIC_NOT_FOUND : MUSIC_OK;
    if(s==MUSIC_OK) {
        const music_sample_track *track=find_track(&p->data,name);
        if(!track && !sample_bank_find(&b->samples,name)) s=MUSIC_NOT_FOUND;
        else {
            *out=malloc(MUSIC_STEPS+2);
            if(!*out) s=MUSIC_NO_MEMORY;
            else { memcpy(*out,track ? track->pattern : "................",MUSIC_STEPS); (*out)[16]='\n'; (*out)[17]=0; *size=17; }
        }
    }
    pthread_mutex_unlock(&b->mutex); return s;
}
