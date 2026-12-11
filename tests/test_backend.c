#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define CHECK(c) do { if(!(c)) { fprintf(stderr,"line %d: %s\n",__LINE__,#c); exit(1); } } while(0)
static music_backend *b;
static music_project_id first;
static music_status put(music_project_id id, music_field f, const char *s) {
    return music_project_write(b,id,f,s,strlen(s));
}
static void *reader(void *arg) {
    (void)arg;
    for(int i=0;i<200;i++) {
        music_project_data p; CHECK(music_project_get(b,first,&p)==MUSIC_OK);
        CHECK(p.bpm>=30 && p.bpm<=300);
        music_project_info *list=NULL; size_t count=0;
        CHECK(music_project_list(b,&list,&count)==MUSIC_OK && count==2);
        music_free(list);
    }
    return NULL;
}
int main(int argc,char **argv) {
    CHECK(argc==2);
    music_backend_options options={.data_dir=test_state_dir(),.soundfont=argv[1],.audio_driver="not-a-real-driver"};
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    music_project_id second, duplicate;
    CHECK(music_project_create(b,"first",&first)==MUSIC_OK);
    CHECK(music_project_create(b,"second",&second)==MUSIC_OK && first!=second);
    CHECK(music_project_create(b,"first",&duplicate)==MUSIC_EXISTS);
    CHECK(music_project_create(b,"../bad",&duplicate)==MUSIC_INVALID);
    CHECK(music_project_create(b,"",&duplicate)==MUSIC_INVALID);
    CHECK(put(first,MUSIC_BPM,"100")==MUSIC_OK);
    music_project_data p; CHECK(music_project_get(b,first,&p)==MUSIC_OK);
    uint64_t revision=p.revision;
    CHECK(put(first,MUSIC_BPM,"-1")==MUSIC_INVALID);
    CHECK(music_project_get(b,first,&p)==MUSIC_OK && p.bpm==100 && p.revision==revision);
    music_project_status status;
    CHECK(music_project_get_status(b,first,&status)==MUSIC_OK);
    CHECK(status.last_error==MUSIC_INVALID && status.diagnostic[0]);
    char *text=NULL; size_t size=0;
    CHECK(music_project_read(b,first,MUSIC_BPM,&text,&size)==MUSIC_OK);
    CHECK(size==4 && !strcmp(text,"100\n")); music_free(text);
    CHECK(put(first,MUSIC_CONTROL,"nonsense")==MUSIC_INVALID);
    int fd=-1; uint64_t bytes=0;
    CHECK(music_project_open_result(b,first,&fd,&bytes)==MUSIC_NOT_FOUND && fd==-1);
    CHECK(music_project_get(b,99999,&p)==MUSIC_NOT_FOUND);
    pthread_t readers[3];
    for(int i=0;i<3;i++) CHECK(!pthread_create(&readers[i],NULL,reader,NULL));
    for(int i=0;i<200;i++) CHECK(put(first,MUSIC_BPM,(i%2)?"120":"100")==MUSIC_OK);
    for(int i=0;i<3;i++) CHECK(!pthread_join(readers[i],NULL));
    CHECK(put(first,MUSIC_BPM,"30")==MUSIC_OK);
    CHECK(put(first,MUSIC_REPEAT,"256")==MUSIC_OK);
    CHECK(music_project_export(b,first)==MUSIC_OK);
    CHECK(put(first,MUSIC_NOTES,"1 C4 4")==MUSIC_BUSY);
    CHECK(put(second,MUSIC_BPM,"100")==MUSIC_BUSY);
    CHECK(music_project_play(b,second)==MUSIC_BUSY);
    CHECK(music_project_export(b,second)==MUSIC_BUSY);
    CHECK(music_project_stop(b,first)==MUSIC_BUSY);
    CHECK(music_project_read(b,first,MUSIC_STATUS,&text,&size)==MUSIC_OK);
    CHECK(strstr(text,"state: exporting")); music_free(text);
    /* Destruction must cancel the 2048-second export promptly. */
    struct timespec start,end; clock_gettime(CLOCK_MONOTONIC,&start);
    music_backend_destroy(b); clock_gettime(CLOCK_MONOTONIC,&end);
    CHECK(end.tv_sec-start.tv_sec<10);
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"audio-error",&first)==MUSIC_OK);
    CHECK(music_project_play(b,first)==MUSIC_OK);
    struct timespec pause={0,10000000}; int done=0;
    for(int i=0;i<1000;i++) {
        CHECK(music_project_get_status(b,first,&status)==MUSIC_OK);
        if(status.state==MUSIC_STOPPED) { done=1; break; }
        nanosleep(&pause,NULL);
    }
    CHECK(done && status.last_error==MUSIC_AUDIO && status.diagnostic[0]);
    CHECK(music_project_stop(b,first)==MUSIC_OK);
    music_backend_destroy(b);
    options.soundfont="/nonexistent/musicfs.sf2";
    CHECK(music_backend_create(&options,&b)!=MUSIC_OK && b==NULL);
    puts("backend: projects, diagnostics, concurrency, busy, cancellation and audio errors OK");
    return 0;
}
