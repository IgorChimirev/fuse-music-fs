#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <pulse/simple.h>
#include <pulse/error.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(c) do { if(!(c)) { fprintf(stderr,"line %d: %s\n",__LINE__,#c); exit(1); } } while(0)
typedef struct { music_backend *b; music_project_id id; } lifecycle_context;
static void *restart_many(void *arg) {
    lifecycle_context *ctx=arg;
    for(int i=0;i<40;i++) {
        music_status s=music_project_play(ctx->b,ctx->id);
        CHECK(s==MUSIC_OK || s==MUSIC_BUSY);
        CHECK(music_project_stop(ctx->b,ctx->id)==MUSIC_OK);
    }
    return NULL;
}
static int record_peak(pa_simple *record) {
    short buffer[2048]; int peak=0, error;
    for(int i=0;i<44;i++) {
        CHECK(pa_simple_read(record,buffer,sizeof buffer,&error)==0);
        for(int j=0;j<2048;j++) if(abs(buffer[j])>peak) peak=abs(buffer[j]);
    }
    return peak;
}
int main(int argc,char **argv) {
    CHECK(argc==3);
    char dog[4096],fart[4096];
    CHECK(snprintf(dog,sizeof dog,"%s/dog.wav",argv[2])<(int)sizeof dog);
    CHECK(snprintf(fart,sizeof fart,"%s/fart.wav",argv[2])<(int)sizeof fart);
    music_backend_options options={.data_dir=test_state_dir(),.soundfont=argv[1],.audio_driver="pulseaudio",
                                   .dog_sample=dog,.fart_sample=fart};
    music_backend *b; music_project_id first,second;
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"first",&first)==MUSIC_OK);
    CHECK(music_project_create(b,"second",&second)==MUSIC_OK);
    const pa_sample_spec spec={PA_SAMPLE_S16LE,44100,2}; int error;
    pa_buffer_attr attr={.maxlength=(uint32_t)-1,.tlength=(uint32_t)-1,
        .prebuf=(uint32_t)-1,.minreq=(uint32_t)-1,.fragsize=4096};
    pa_simple *record=pa_simple_new(NULL,"musicfs-test",PA_STREAM_RECORD,"musicfs.monitor",
                                  "capture",&spec,NULL,&attr,&error);
    if(!record) fprintf(stderr,"capture: %s\n",pa_strerror(error));
    CHECK(record);
    CHECK(music_project_play(b,first)==MUSIC_OK);
    CHECK(music_samples_refresh(b)==MUSIC_BUSY);
    CHECK(music_project_play(b,first)==MUSIC_OK);
    CHECK(music_project_write(b,first,MUSIC_DOG,"x...............",16)==MUSIC_OK);
    CHECK(music_project_write(b,first,MUSIC_FART,"x...............",16)==MUSIC_OK);
    CHECK(record_peak(record)<=1); /* The already-playing snapshot remains silent. */
    music_project_status status;
    CHECK(music_project_get_status(b,first,&status)==MUSIC_OK);
    if(status.state!=MUSIC_PLAYING) fprintf(stderr,"live: %s\n",status.diagnostic);
    CHECK(status.state==MUSIC_PLAYING && status.changes_pending);
    CHECK(music_project_stop(b,second)==MUSIC_OK);
    CHECK(music_project_play(b,second)==MUSIC_BUSY);
    CHECK(music_project_export(b,first)==MUSIC_BUSY);
    CHECK(music_project_stop(b,first)==MUSIC_OK);
    CHECK(music_project_stop(b,first)==MUSIC_OK);
    CHECK(music_project_play(b,first)==MUSIC_OK);
    CHECK(music_project_get_status(b,first,&status)==MUSIC_OK && !status.changes_pending);
    CHECK(record_peak(record)>100); /* stop -> play applied both pending sample tracks. */
    CHECK(music_project_stop(b,first)==MUSIC_OK);
    pa_simple_free(record);
    /* Concurrent restart/stop calls must finish without one stop accidentally
     * waiting for a later playback of the same project. */
    lifecycle_context ctx={b,first}; pthread_t threads[3];
    for(int i=0;i<3;i++) CHECK(!pthread_create(&threads[i],NULL,restart_many,&ctx));
    for(int i=0;i<3;i++) CHECK(!pthread_join(threads[i],NULL));
    CHECK(music_project_stop(b,first)==MUSIC_OK);
    /* The library driver can silently end its thread after the server dies.
     * The backend must release the active project and diagnose audio loss. */
    CHECK(music_project_play(b,first)==MUSIC_OK);
    struct timespec pause={0,500000000}; nanosleep(&pause,NULL);
    const char *pid_text=getenv("MUSIC_TEST_PULSE_PID"); CHECK(pid_text);
    long server_pid=strtol(pid_text,NULL,10); CHECK(server_pid>1);
    CHECK(!kill((pid_t)server_pid,SIGTERM));
    int stopped=0; pause.tv_nsec=100000000;
    for(int i=0;i<60;i++) {
        CHECK(music_project_get_status(b,first,&status)==MUSIC_OK);
        if(status.state==MUSIC_STOPPED) { stopped=1; break; }
        nanosleep(&pause,NULL);
    }
    CHECK(stopped && status.last_error==MUSIC_AUDIO && status.diagnostic[0]);
    music_backend_destroy(b);
    puts("live: real PCM samples through PulseAudio, frozen snapshot, restart and one active project OK");
    return 0;
}
