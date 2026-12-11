#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <math.h>
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define CHECK(c) do { if(!(c)) { fprintf(stderr,"line %d: %s\n",__LINE__,#c); exit(1); } } while(0)
static music_backend *b;
static music_project_id id;
static music_status put(music_field f,const char *s) { return music_project_write(b,id,f,s,strlen(s)); }
static void fixture(const char *path,int rate,int channels,int frames,int left,int right) {
    SF_INFO info={0}; info.samplerate=rate; info.channels=channels;
    info.format=SF_FORMAT_WAV|SF_FORMAT_PCM_16;
    SNDFILE *file=sf_open(path,SFM_WRITE,&info); CHECK(file);
    short data[512];
    for(int i=0;i<256;i++) {
        data[i*channels]=(short)left;
        if(channels==2) data[i*channels+1]=(short)right;
    }
    while(frames) {
        int n=frames>256 ? 256 : frames;
        CHECK(sf_writef_short(file,data,n)==n); frames-=n;
    }
    CHECK(sf_close(file)==0);
}
static music_project_status wait_done(void) {
    music_project_status s={0}; struct timespec pause={0,10000000};
    for(int i=0;i<3000;i++) {
        CHECK(music_project_get_status(b,id,&s)==MUSIC_OK);
        if(s.state==MUSIC_STOPPED) return s;
        nanosleep(&pause,NULL);
    }
    CHECK(!"export timeout"); return s;
}
static short *render(int frames) {
    CHECK(music_project_export(b,id)==MUSIC_OK);
    music_project_status s=wait_done();
    if(s.last_error!=MUSIC_OK) fprintf(stderr,"export: %s\n",s.diagnostic);
    CHECK(s.last_error==MUSIC_OK);
    int fd; uint64_t size;
    CHECK(music_project_open_result(b,id,&fd,&size)==MUSIC_OK);
    SF_INFO info={0}; SNDFILE *file=sf_open_fd(fd,SFM_READ,&info,1); CHECK(file);
    CHECK(info.frames==frames && info.channels==2 && info.samplerate==44100);
    short *data=calloc((size_t)frames*2,sizeof *data); CHECK(data);
    CHECK(sf_readf_short(file,data,frames)==frames && sf_close(file)==0);
    return data;
}
static void at(const short *data,int frame,int left,int right) {
    CHECK(abs((int)data[frame*2]-left)<=3);
    CHECK(abs((int)data[frame*2+1]-right)<=3);
}
int main(int argc,char **argv) {
    CHECK(argc==2);
    char dir[]="/tmp/musicfs-samples-test-XXXXXX"; CHECK(mkdtemp(dir));
    char dog[256],fart[256],bad[256];
    snprintf(dog,sizeof dog,"%s/dog.wav",dir);
    snprintf(fart,sizeof fart,"%s/fart.wav",dir);
    snprintf(bad,sizeof bad,"%s/bad.wav",dir);
    fixture(dog,44100,1,33075,1000,0);
    fixture(fart,44100,2,11025,2000,-1000);
    music_backend_options options={.data_dir=test_state_dir(),.soundfont=argv[1],.dog_sample=dog,.fart_sample=fart};
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"samples",&id)==MUSIC_OK);
    CHECK(put(MUSIC_REPEAT,"2")==MUSIC_OK);
    CHECK(put(MUSIC_DOG,"x.......x.......")==MUSIC_OK);
    CHECK(put(MUSIC_FART,"x.......x.......")==MUSIC_OK);
    short *data=render(176400);
    at(data,1000,1200,0); at(data,44100+1000,1200,0); at(data,88200+1000,1200,0);
    at(data,20000,400,400); at(data,40000,0,0); free(data);
    /* Two independent activations of the same sample must overlap. */
    CHECK(put(MUSIC_FART,"................")==MUSIC_OK);
    CHECK(put(MUSIC_DOG,"xx..............")==MUSIC_OK);
    data=render(176400); at(data,6000,800,800); at(data,33200,400,400); free(data);
    /* A sample that started near the end of a bar continues into the next. */
    CHECK(put(MUSIC_DOG,"...............x")==MUSIC_OK);
    data=render(176400); at(data,82600,0,0); at(data,82700,400,400);
    at(data,89000,400,400); at(data,116000,0,0); free(data);
    CHECK(put(MUSIC_VOLUME,"0")==MUSIC_OK);
    data=render(176400);
    for(int i=0;i<176400*2;i++) CHECK(abs(data[i])<=1);
    free(data); CHECK(put(MUSIC_VOLUME,"80")==MUSIC_OK);
    /* BPM changes trigger times; it must not change the sample's speed. */
    CHECK(put(MUSIC_BPM,"300")==MUSIC_OK && put(MUSIC_REPEAT,"1")==MUSIC_OK);
    CHECK(put(MUSIC_DOG,"x...............")==MUSIC_OK);
    data=render(35280); at(data,30000,400,400); at(data,34000,0,0); free(data);
    music_backend_destroy(b);
    options.fart_sample=bad; /* A failure loading the second file must free the first. */
    CHECK(music_backend_create(&options,&b)==MUSIC_IO && b==NULL);
    options.fart_sample=fart;
    /* A 10-second file at max BPM needs 200 simultaneous voices per track. */
    fixture(dog,44100,1,441000,50,0);
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"dense",&id)==MUSIC_OK);
    CHECK(put(MUSIC_BPM,"300")==MUSIC_OK && put(MUSIC_REPEAT,"16")==MUSIC_OK);
    CHECK(put(MUSIC_DOG,"xxxxxxxxxxxxxxxx")==MUSIC_OK);
    CHECK(unlink(dog)==0); /* PCM was copied at create, not read in callback. */
    data=render(564480); at(data,400000,3640,3640); at(data,440999,4000,4000);
    at(data,441001,4000,4000); free(data); music_backend_destroy(b);
    /* Existing clients without sample options still work with empty tracks;
     * active tracks must produce a clear error rather than silent omission. */
    options.dog_sample=NULL; options.fart_sample=NULL;
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"unconfigured",&id)==MUSIC_OK);
    CHECK(put(MUSIC_DOG,"x...............")==MUSIC_OK);
    CHECK(music_project_export(b,id)==MUSIC_OK);
    music_project_status s=wait_done();
    CHECK(s.last_error==MUSIC_NOT_FOUND && strstr(s.diagnostic,"dog"));
    music_backend_destroy(b);
    options.dog_sample=bad;
    CHECK(music_backend_create(&options,&b)==MUSIC_IO && b==NULL);
    fixture(bad,22050,1,100,100,0);
    CHECK(music_backend_create(&options,&b)==MUSIC_INVALID && b==NULL);
    fixture(bad,44100,1,0,100,0);
    CHECK(music_backend_create(&options,&b)==MUSIC_INVALID && b==NULL);
    /* libsndfile reports only the physically available frames for a damaged
     * file, even when its RIFF/data headers promise more. Reject both cases. */
    fixture(bad,44100,1,100,100,0);
    struct stat st; CHECK(stat(bad,&st)==0 && truncate(bad,st.st_size-100)==0);
    CHECK(music_backend_create(&options,&b)==MUSIC_INVALID && b==NULL);
    CHECK(stat(bad,&st)==0);
    FILE *damaged=fopen(bad,"r+b"); CHECK(damaged);
    uint32_t riff_size=(uint32_t)(st.st_size-8);
    unsigned char header[4]={(unsigned char)riff_size,(unsigned char)(riff_size>>8),
        (unsigned char)(riff_size>>16),(unsigned char)(riff_size>>24)};
    CHECK(fseek(damaged,4,SEEK_SET)==0 && fwrite(header,1,4,damaged)==4 && fclose(damaged)==0);
    CHECK(music_backend_create(&options,&b)==MUSIC_INVALID && b==NULL);
    fixture(bad,44100,1,441001,100,0);
    CHECK(music_backend_create(&options,&b)==MUSIC_INVALID && b==NULL);
    unlink(fart); unlink(bad); CHECK(rmdir(dir)==0);
    puts("samples: exact mixing, stereo/mono, overlap, loops, mute, timing, ownership, validation OK");
    return 0;
}
