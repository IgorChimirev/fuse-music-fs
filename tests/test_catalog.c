#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static void wav(const char *path) {
    SF_INFO i={.samplerate=44100,.channels=1,.format=SF_FORMAT_WAV|SF_FORMAT_PCM_16};
    SNDFILE *f=sf_open(path,SFM_WRITE,&i); CHECK(f);
    short pcm[4410]; for(int n=0;n<4410;n++) pcm[n]=12000;
    CHECK(sf_writef_short(f,pcm,4410)==4410); CHECK(!sf_close(f));
}
int main(int argc,char **argv) {
    CHECK(argc==2); char dir[]="/tmp/musicfs-catalog-test-XXXXXX"; CHECK(mkdtemp(dir));
    char data[256],cat[256],dog[256]; snprintf(data,sizeof data,"%s/state",dir);
    snprintf(cat,sizeof cat,"%s/cat.wav",dir); snprintf(dog,sizeof dog,"%s/dog.wav",dir);
    wav(cat);
    music_backend_options o={.soundfont=argv[1],.data_dir=data,.samples_dir=dir};
    music_backend *b; CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    music_sample_info *list; size_t count;
    CHECK(music_samples_list(b,&list,&count)==MUSIC_OK);
    CHECK(count==1 && !strcmp(list[0].name,"cat") && list[0].available && list[0].duration_seconds>0.09); music_free(list);
    music_project_id id; CHECK(music_project_create(b,"first",&id)==MUSIC_OK);
    CHECK(music_project_sample_write(b,id,"cat","x...............",16)==MUSIC_OK);
    wav(dog); CHECK(music_samples_refresh(b)==MUSIC_OK);
    CHECK(music_samples_list(b,&list,&count)==MUSIC_OK && count==2); music_free(list);
    CHECK(music_project_sample_write(b,id,"dog","x...............",16)==MUSIC_OK);
    char *text; size_t length;
    CHECK(music_project_read(b,id,MUSIC_DOG,&text,&length)==MUSIC_OK && !memcmp(text,"x...............",16)); music_free(text);
    music_backend_destroy(b); CHECK(!unlink(cat));
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_sample_list(b,id,&list,&count)==MUSIC_OK && count==2);
    int missing=0; for(size_t n=0;n<count;n++) if(!strcmp(list[n].name,"cat")) missing=!list[n].available;
    CHECK(missing); music_free(list);
    CHECK(music_project_sample_read(b,id,"cat",&text,&length)==MUSIC_OK && !memcmp(text,"x...............",16)); music_free(text);
    CHECK(music_project_export(b,id)==MUSIC_OK);
    struct timespec delay={0,10000000}; music_project_status st;
    do { nanosleep(&delay,NULL); CHECK(music_project_get_status(b,id,&st)==MUSIC_OK); } while(st.state!=MUSIC_STOPPED);
    CHECK(st.last_error==MUSIC_NOT_FOUND);
    wav(cat); CHECK(music_samples_refresh(b)==MUSIC_OK);
    CHECK(music_project_export(b,id)==MUSIC_OK);
    do { nanosleep(&delay,NULL); CHECK(music_project_get_status(b,id,&st)==MUSIC_OK); } while(st.state!=MUSIC_STOPPED);
    CHECK(st.last_error==MUSIC_OK);
    int fd; uint64_t bytes; CHECK(music_project_open_result(b,id,&fd,&bytes)==MUSIC_OK);
    SF_INFO info={0}; SNDFILE *f=sf_open_fd(fd,SFM_READ,&info,1); CHECK(f);
    short pcm[128]; CHECK(sf_readf_short(f,pcm,64)==64); CHECK(pcm[0]>9000 && pcm[0]<10000); CHECK(!sf_close(f));
    /* A corrupt new file must not replace the working catalog. */
    FILE *bad=fopen(cat,"wb"); CHECK(bad); fputs("bad",bad); CHECK(!fclose(bad));
    CHECK(music_samples_refresh(b)==MUSIC_INVALID);
    CHECK(music_samples_list(b,&list,&count)==MUSIC_OK && count==2); music_free(list);
    wav(cat);
    char duplicate[256]; snprintf(duplicate,sizeof duplicate,"%s/cat.WAV",dir); wav(duplicate);
    CHECK(music_samples_refresh(b)==MUSIC_INVALID); CHECK(!unlink(duplicate));
    char unicode[256]; snprintf(unicode,sizeof unicode,"%s/кот хлопок.wav",dir); wav(unicode);
    CHECK(music_samples_refresh(b)==MUSIC_OK);
    CHECK(music_project_sample_write(b,id,"кот хлопок","....x...........",16)==MUSIC_OK);
    music_backend_destroy(b); CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_sample_read(b,id,"кот хлопок",&text,&length)==MUSIC_OK && !memcmp(text,"....x...........",16)); music_free(text);
    /* Changes do not regenerate WAV implicitly. */
    CHECK(music_project_get_status(b,id,&st)==MUSIC_OK && st.export_state==MUSIC_EXPORT_STALE);
    CHECK(music_project_write(b,id,MUSIC_BPM,"30",2)==MUSIC_OK);
    CHECK(music_project_write(b,id,MUSIC_REPEAT,"256",3)==MUSIC_OK);
    CHECK(music_project_export(b,id)==MUSIC_OK);
    CHECK(music_samples_refresh(b)==MUSIC_BUSY);
    music_backend_destroy(b); test_remove_tree(dir); puts("catalog: discovery, refresh, preserved tracks, overlapping mix OK"); return 0;
}
