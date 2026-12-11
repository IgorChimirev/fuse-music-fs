#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <fluidsynth.h>
#include <errno.h>
#include <dirent.h>
#include <limits.h>
#include <strings.h>
#include <fcntl.h>
#include <math.h>
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* A <=10-second sample at 300 BPM can overlap 200 sixteenth-note triggers.
 * One spare slot covers the endpoint without allocating in the callback. */
#define SAMPLE_VOICES 201
#define MAX_SAMPLE_FRAMES (10u * MUSIC_SAMPLE_RATE)

static int read_at(int fd,unsigned char *data,size_t size,uint64_t offset) {
    size_t done=0;
    while(done<size) {
        ssize_t got=pread(fd,data+done,size-done,(off_t)(offset+done));
        if(got<0 && errno==EINTR) continue;
        if(got<=0) return 0;
        done+=(size_t)got;
    }
    return 1;
}
static uint32_t wav_u32(const unsigned char *p,int big) {
    if(big) return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
    return (uint32_t)p[3]<<24 | (uint32_t)p[2]<<16 | (uint32_t)p[1]<<8 | p[0];
}
int wav_data_size(int fd,uint64_t *audio_bytes) {
    /* libsndfile tolerates truncated WAVs by shortening info.frames. Verify
     * the RIFF container and each declared chunk against the SAME open fd
     * first, so that a damaged sample cannot silently become a shorter one. */
    struct stat st; unsigned char header[12];
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<12 ||
       !read_at(fd,header,sizeof header,0) || memcmp(header+8,"WAVE",4)) return 0;
    int big=!memcmp(header,"RIFX",4);
    if(!big && memcmp(header,"RIFF",4)) return 0;
    uint64_t end=(uint64_t)wav_u32(header+4,big)+8;
    if(end!=(uint64_t)st.st_size || end<12) return 0;
    uint64_t offset=12; int found=0;
    while(offset<end) {
        unsigned char chunk[8];
        if(end-offset<8 || !read_at(fd,chunk,sizeof chunk,offset)) return 0;
        uint32_t bytes=wav_u32(chunk+4,big); offset+=8;
        if((uint64_t)bytes>end-offset) return 0;
        if(!memcmp(chunk,"data",4)) {
            if(found) return 0;
            *audio_bytes=bytes; found=1;
        }
        offset+=(uint64_t)bytes+(bytes&1u);
        if(offset>end) return 0;
    }
    return found;
}
static int close_sample(SNDFILE *file,int fd) {
    int status=sf_close(file);
    if(close(fd)) status=1;
    return status;
}

void sample_bank_free(sample_bank *bank) {
    for(size_t i=0;i<bank->count;i++) free(bank->items[i].pcm);
    memset(bank,0,sizeof *bank);
}

music_status sample_bank_load(const char *paths[MUSIC_SAMPLE_COUNT], sample_bank *bank,
                              char *error, size_t n) {
    static const char *names[]={"dog","fart"};
    memset(bank,0,sizeof *bank);
    for(int track=0;track<MUSIC_SAMPLE_COUNT;track++) {
        strcpy(bank->names[track],names[track]); bank->count=(size_t)track+1;
        if(!paths[track]) continue;
        int fd=open(paths[track],O_RDONLY|O_CLOEXEC|O_NONBLOCK);
        if(fd<0) {
            snprintf(error,n,"cannot open %s sample: %.180s",names[track],strerror(errno));
            sample_bank_free(bank); return MUSIC_IO;
        }
        uint64_t audio_bytes=0;
        if(!wav_data_size(fd,&audio_bytes)) {
            snprintf(error,n,"%s sample has an invalid or truncated RIFF/WAV container",names[track]);
            close(fd); sample_bank_free(bank); return MUSIC_INVALID;
        }
        SF_INFO info={0}; SNDFILE *file=sf_open_fd(fd,SFM_READ,&info,0);
        if(!file) {
            snprintf(error,n,"cannot open %s sample: %.180s",names[track],sf_strerror(NULL));
            close(fd); sample_bank_free(bank); return MUSIC_IO;
        }
        if(info.frames<=0 || info.frames>MAX_SAMPLE_FRAMES || info.samplerate!=MUSIC_SAMPLE_RATE ||
           (info.channels!=1 && info.channels!=2) || (info.format&SF_FORMAT_TYPEMASK)!=SF_FORMAT_WAV ||
           (info.format&SF_FORMAT_SUBMASK)!=SF_FORMAT_PCM_16 ||
           audio_bytes!=(uint64_t)info.frames*2*(unsigned)info.channels) {
            snprintf(error,n,"%s sample must be PCM16 WAV, 44100 Hz, mono/stereo, >0 to 10 seconds",names[track]);
            close_sample(file,fd); sample_bank_free(bank); return MUSIC_INVALID;
        }
        sample_buffer *sample=&bank->items[track];
        sample->frames=(size_t)info.frames;
        sample->pcm=calloc(sample->frames*2,sizeof(float));
        if(!sample->pcm) { close_sample(file,fd); sample_bank_free(bank); return MUSIC_NO_MEMORY; }
        size_t offset=0; float block[2048]; music_status status=MUSIC_OK;
        while(offset<sample->frames) {
            size_t frames=sample->frames-offset;
            if(frames>1024) frames=1024;
            if(sf_readf_float(file,block,(sf_count_t)frames)!=(sf_count_t)frames) {
                snprintf(error,n,"cannot read full %s sample",names[track]); status=MUSIC_IO; break;
            }
            for(size_t i=0;i<frames;i++) {
                sample->pcm[(offset+i)*2]=block[i*(size_t)info.channels];
                sample->pcm[(offset+i)*2+1]=block[i*(size_t)info.channels+(info.channels==2 ? 1 : 0)];
            }
            offset+=frames;
        }
        if(close_sample(file,fd) && status==MUSIC_OK) {
            snprintf(error,n,"cannot close %s sample",names[track]); status=MUSIC_IO;
        }
        if(status!=MUSIC_OK) { sample_bank_free(bank); return status; }
    }
    return MUSIC_OK;
}

const sample_buffer *sample_bank_find(const sample_bank *bank,const char *name) {
    for(size_t i=0;i<bank->count;i++)
        if(!strcmp(bank->names[i],name) && bank->items[i].pcm) return &bank->items[i];
    return NULL;
}
static int compare_names(const void *a,const void *b) { return strcmp(a,b); }
music_status sample_directory_load(const char *directory,sample_bank *bank,char *error,size_t n) {
    memset(bank,0,sizeof *bank);
    DIR *dir=opendir(directory); if(!dir) return MUSIC_IO;
    char files[MUSIC_MAX_SAMPLES][MUSIC_MAX_NAME+5]; size_t count=0;
    struct dirent *entry; music_status status=MUSIC_OK;
    errno=0;
    while((entry=readdir(dir))) {
        size_t length=strlen(entry->d_name);
        if(length<=4 || strcasecmp(entry->d_name+length-4,".wav")) { errno=0; continue; }
        if(length-4>MUSIC_MAX_NAME || count==MUSIC_MAX_SAMPLES) { status=MUSIC_INVALID; break; }
        struct stat st;
        if(fstatat(dirfd(dir),entry->d_name,&st,AT_SYMLINK_NOFOLLOW)) { status=MUSIC_IO; break; }
        if(!S_ISREG(st.st_mode)) { status=MUSIC_INVALID; break; }
        strcpy(files[count++],entry->d_name); errno=0;
    }
    if(errno && status==MUSIC_OK) status=MUSIC_IO;
    if(closedir(dir) && status==MUSIC_OK) status=MUSIC_IO;
    if(status!=MUSIC_OK) return status;
    qsort(files,count,sizeof files[0],compare_names);
    for(size_t i=0;i<count;i++) {
        char path[PATH_MAX],name[MUSIC_MAX_NAME+1];
        size_t length=strlen(files[i])-4; memcpy(name,files[i],length); name[length]=0;
        if(!music_valid_name(name)) { status=MUSIC_INVALID; break; }
        for(size_t j=0;j<bank->count;j++) if(!strcmp(bank->names[j],name)) status=MUSIC_INVALID;
        if(status!=MUSIC_OK) break;
        if(snprintf(path,sizeof path,"%s/%s",directory,files[i])>=(int)sizeof path) { status=MUSIC_INVALID; break; }
        const char *paths[MUSIC_SAMPLE_COUNT]={path,NULL}; sample_bank loaded;
        status=sample_bank_load(paths,&loaded,error,n);
        if(status!=MUSIC_OK) break;
        bank->items[bank->count]=loaded.items[0]; strcpy(bank->names[bank->count],name); ++bank->count;
        /* Transfer decoded PCM ownership, not a second copy. */
        loaded.items[0].pcm=NULL; sample_bank_free(&loaded);
    }
    if(status!=MUSIC_OK) sample_bank_free(bank);
    return status;
}

struct music_engine {
    fluid_settings_t *settings;
    fluid_synth_t *synth;
    fluid_audio_driver_t *driver;
    music_project_data snapshot;
    const sample_buffer *buffers[MUSIC_MAX_SAMPLES+2];
    char patterns[MUSIC_MAX_SAMPLES+2][MUSIC_STEPS+1];
    size_t track_count;
    size_t positions[MUSIC_MAX_SAMPLES+2][SAMPLE_VOICES];
    uint64_t frame, next_step;
    atomic_int failed;
    atomic_uint_fast64_t last_callback_ns;
};

static uint64_t monotonic_ns(void) {
    struct timespec now;
    if(clock_gettime(CLOCK_MONOTONIC,&now)) return 0;
    return (uint64_t)now.tv_sec*1000000000u+(uint64_t)now.tv_nsec;
}

uint64_t engine_total_frames(const music_project_data *p) {
    return (uint64_t)llround((double)p->repeat*240.0*MUSIC_SAMPLE_RATE/p->bpm);
}

static uint64_t step_frame(music_engine *e, uint64_t step) {
    /* Absolute rounding avoids accumulating a fractional-frame error each bar. */
    return (uint64_t)llround((double)step*(60.0*MUSIC_SAMPLE_RATE)/(e->snapshot.bpm*4.0));
}

static music_status dispatch(music_engine *e) {
    const music_project_data *p=&e->snapshot;
    int step=(int)(e->next_step%16);
    /* Release before re-trigger, including the end/start of consecutive bars. */
    if(e->next_step) {
        for(size_t i=0;i<p->note_count;i++) {
            music_note note=p->notes[i];
            if((note.start-1+note.duration)%16==step)
                (void)fluid_synth_noteoff(e->synth,0,note.midi);
        }
    }
    static const int drums[]={36,38,42};
    for(int i=0;i<3;i++) {
        if(p->drums[i][step]=='x' && fluid_synth_noteon(e->synth,9,drums[i],100)!=FLUID_OK)
            return MUSIC_AUDIO;
    }
    for(size_t i=0;i<p->note_count;i++) {
        music_note note=p->notes[i];
        if(note.start-1==step && fluid_synth_noteon(e->synth,0,note.midi,90)!=FLUID_OK)
            return MUSIC_AUDIO;
    }
    for(size_t track=0;track<e->track_count;track++) {
        if(e->patterns[track][step]!='x') continue;
        size_t frames=e->buffers[track]->frames;
        int slot=0;
        while(slot<SAMPLE_VOICES && e->positions[track][slot]<frames) ++slot;
        if(slot==SAMPLE_VOICES) return MUSIC_AUDIO;
        e->positions[track][slot]=0;
    }
    ++e->next_step; return MUSIC_OK;
}

static void mix_samples(music_engine *e,float *left,float *right,int offset,int frames) {
    float gain=0.5f*e->snapshot.volume/100.0f;
    for(size_t track=0;track<e->track_count;track++) {
        const sample_buffer *sample=e->buffers[track];
        if(!sample->pcm) continue;
        for(int voice=0;voice<SAMPLE_VOICES;voice++) {
            size_t position=e->positions[track][voice];
            if(position>=sample->frames) continue;
            size_t count=sample->frames-position;
            if(count>(size_t)frames) count=(size_t)frames;
            for(size_t i=0;i<count;i++) {
                left[(size_t)offset+i]+=sample->pcm[(position+i)*2]*gain;
                right[(size_t)offset+i]+=sample->pcm[(position+i)*2+1]*gain;
            }
            e->positions[track][voice]+=count;
        }
    }
}

music_status engine_render(music_engine *e, float *left, float *right, int frames) {
    int offset=0;
    while(offset<frames) {
        uint64_t boundary=step_frame(e,e->next_step);
        if(e->frame==boundary) {
            music_status s=dispatch(e); if(s!=MUSIC_OK) return s;
            boundary=step_frame(e,e->next_step);
        }
        int count=frames-offset;
        if((uint64_t)count>boundary-e->frame) count=(int)(boundary-e->frame);
        if(count<=0) return MUSIC_AUDIO;
        if(fluid_synth_write_float(e->synth,count,left,offset,1,right,offset,1)!=FLUID_OK)
            return MUSIC_AUDIO;
        mix_samples(e,left,right,offset,count);
        e->frame+=(uint64_t)count; offset+=count;
    }
    return MUSIC_OK;
}

static int audio_callback(void *data, int frames, int nfx, float *fx[], int nout, float *out[]) {
    music_engine *e=data;
    atomic_store(&e->last_callback_ns,monotonic_ns());
    /* write_float mixes the common chorus/reverb into the stereo output.
     * Extra driver outputs are kept silent; default audio groups = one. */
    for(int i=0;i<nout;i++) memset(out[i],0,(size_t)frames*sizeof(float));
    for(int i=0;i<nfx;i++) memset(fx[i],0,(size_t)frames*sizeof(float));
    if(nout<2 || engine_render(e,out[0],out[1],frames)!=MUSIC_OK) {
        for(int i=0;i<nout;i++) memset(out[i],0,(size_t)frames*sizeof(float));
        atomic_store(&e->failed,1); return FLUID_FAILED;
    }
    return FLUID_OK;
}

int engine_failed(music_engine *e) {
    if(atomic_load(&e->failed)) return 1;
    /* Some FluidSynth drivers stop their thread on an I/O error without
     * notifying this callback. A 2-second heartbeat detects that condition;
     * normal callbacks arrive every few milliseconds with our period size. */
    uint64_t last=atomic_load(&e->last_callback_ns), now=monotonic_ns();
    return e->driver && now>last && now-last>2000000000u;
}

music_status engine_create(const char *soundfont, const sample_bank *samples, const music_project_data *p,
                           music_engine **out, char *error, size_t n) {
    *out=NULL;
    music_engine *e=calloc(1,sizeof *e);
    if(!e) return MUSIC_NO_MEMORY;
    e->snapshot=*p; atomic_init(&e->failed,0); atomic_init(&e->last_callback_ns,0);
    for(size_t i=0;i<p->sample_track_count+MUSIC_SAMPLE_COUNT;i++) {
        const char *name,*pattern;
        if(i<p->sample_track_count) { name=p->sample_tracks[i].name; pattern=p->sample_tracks[i].pattern; }
        else {
            size_t legacy=i-p->sample_track_count;
            name=legacy==0 ? "dog" : "fart"; pattern=p->samples[legacy];
            int exists=0;
            for(size_t j=0;j<p->sample_track_count;j++) if(!strcmp(name,p->sample_tracks[j].name)) exists=1;
            if(exists) continue;
        }
        if(!strchr(pattern,'x')) continue;
        const sample_buffer *buffer=sample_bank_find(samples,name);
        if(!buffer) { snprintf(error,n,"sample %.127s is not available",name); free(e); return MUSIC_NOT_FOUND; }
        size_t track=e->track_count++;
        e->buffers[track]=buffer; strcpy(e->patterns[track],pattern);
        for(int voice=0;voice<SAMPLE_VOICES;voice++) e->positions[track][voice]=SIZE_MAX;
    }
    music_status status=MUSIC_AUDIO;
    e->settings=new_fluid_settings();
    if(!e->settings) { status=MUSIC_NO_MEMORY; goto fail; }
#define CONFIG(call) do { if((call)!=FLUID_OK) { snprintf(error,n,"FluidSynth configuration failed: %s",#call); goto fail; } } while(0)
    CONFIG(fluid_settings_setnum(e->settings,"synth.sample-rate",MUSIC_SAMPLE_RATE));
    CONFIG(fluid_settings_setint(e->settings,"synth.polyphony",1024));
    CONFIG(fluid_settings_setint(e->settings,"synth.cpu-cores",1));
    CONFIG(fluid_settings_setint(e->settings,"audio.period-size",256));
    CONFIG(fluid_settings_setint(e->settings,"audio.periods",4));
    e->synth=new_fluid_synth(e->settings);
    if(!e->synth) { snprintf(error,n,"cannot create FluidSynth synthesizer"); goto fail; }
    int sfid=fluid_synth_sfload(e->synth,soundfont,1);
    if(sfid<0) { snprintf(error,n,"cannot load SoundFont: %.180s",soundfont); goto fail; }
    static const int programs[]={0,24,32,80};
    for(int i=0;i<4;i++) {
        if(fluid_synth_program_select(e->synth,0,sfid,0,programs[i])!=FLUID_OK) {
            snprintf(error,n,"SoundFont lacks required GM bank 0 program %d",programs[i]); goto fail;
        }
    }
    CONFIG(fluid_synth_program_select(e->synth,0,sfid,0,programs[p->instrument]));
    CONFIG(fluid_synth_program_select(e->synth,9,sfid,128,0));
    fluid_synth_set_gain(e->synth,0.5f*p->volume/100.0f);
    CONFIG(fluid_synth_cc(e->synth,0,7,(p->melody_volume*127+50)/100));
    CONFIG(fluid_synth_cc(e->synth,0,10,((p->pan+100)*127+100)/200));
    /* Some stereo SF presets have hard-panned sample layers. CC10 is an
     * offset to those layers, so add channel balance to reach either edge. */
    float balance=0;
    if(p->pan) {
        double attenuation=abs(p->pan)==100 ? 960 : -200*log10(1-abs(p->pan)/100.0);
        balance=(float)(p->pan<0 ? -attenuation : attenuation);
    }
    CONFIG(fluid_synth_set_gen(e->synth,0,GEN_CUSTOM_BALANCE,balance));
    CONFIG(fluid_synth_cc(e->synth,9,7,127));
    CONFIG(fluid_synth_cc(e->synth,9,10,64));
    /* Explicit sends override preset-specific sends: 0 really disables FX. */
    for(int channel=0;channel<=9;channel+=9) {
        CONFIG(fluid_synth_cc(e->synth,channel,91,p->reverb?127:0));
        CONFIG(fluid_synth_cc(e->synth,channel,93,p->chorus?127:0));
    }
    CONFIG(fluid_synth_reverb_on(e->synth,-1,p->reverb!=0));
    CONFIG(fluid_synth_set_reverb_group_roomsize(e->synth,-1,0.6));
    CONFIG(fluid_synth_set_reverb_group_damp(e->synth,-1,0.3));
    CONFIG(fluid_synth_set_reverb_group_width(e->synth,-1,50));
    CONFIG(fluid_synth_set_reverb_group_level(e->synth,-1,p->reverb/100.0));
    CONFIG(fluid_synth_chorus_on(e->synth,-1,p->chorus!=0));
    CONFIG(fluid_synth_set_chorus_group_nr(e->synth,-1,3));
    CONFIG(fluid_synth_set_chorus_group_level(e->synth,-1,p->chorus/100.0));
    CONFIG(fluid_synth_set_chorus_group_speed(e->synth,-1,0.3));
    CONFIG(fluid_synth_set_chorus_group_depth(e->synth,-1,8));
    CONFIG(fluid_synth_set_chorus_group_type(e->synth,-1,FLUID_CHORUS_MOD_SINE));
    CONFIG(fluid_synth_set_custom_filter(e->synth,
        p->filter==MUSIC_FILTER_OFF ? FLUID_IIR_DISABLED : FLUID_IIR_LOWPASS,
        FLUID_IIR_Q_LINEAR|FLUID_IIR_Q_ZERO_OFF|FLUID_IIR_NO_GAIN_AMP));
    /* Q==0 bypasses the additional filter on drums. Only channel 0 uses it.
     * GEN_CUSTOM_FILTERFC uses absolute cents, not Hz. SF native filters remain. */
    CONFIG(fluid_synth_set_gen(e->synth,0,GEN_CUSTOM_FILTERFC,(float)(1200*log2(p->cutoff_hz/8.175798915643707))));
    CONFIG(fluid_synth_set_gen(e->synth,0,GEN_CUSTOM_FILTERQ,0.70710678f));
    CONFIG(fluid_synth_set_gen(e->synth,9,GEN_CUSTOM_FILTERQ,0));
#undef CONFIG
    *out=e; return MUSIC_OK;
fail:
    engine_destroy(e); return status;
}

music_status engine_play(music_engine *e, const char *driver,
                         char *error, size_t n) {
    if(fluid_settings_setstr(e->settings,"audio.driver",driver)!=FLUID_OK) {
        snprintf(error,n,"unsupported audio driver: %.100s",driver); return MUSIC_AUDIO;
    }
    atomic_store(&e->last_callback_ns,monotonic_ns());
    e->driver=new_fluid_audio_driver2(e->settings,audio_callback,e);
    if(!e->driver) {
        snprintf(error,n,"cannot open audio driver %.100s; check audio session/device",driver);
        return MUSIC_AUDIO;
    }
    return MUSIC_OK;
}

void engine_destroy(music_engine *e) {
    if(!e) return;
    if(e->driver) delete_fluid_audio_driver(e->driver);
    if(e->synth) {
        (void)fluid_synth_all_sounds_off(e->synth,0);
        (void)fluid_synth_all_sounds_off(e->synth,9);
        delete_fluid_synth(e->synth);
    }
    if(e->settings) delete_fluid_settings(e->settings);
    free(e);
}
