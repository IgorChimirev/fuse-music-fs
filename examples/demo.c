#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static music_backend *backend;
static music_project_id project;

static void check(music_status s, const char *operation) {
    if(s==MUSIC_OK) return;
    fprintf(stderr,"%s: %s\n",operation,music_status_string(s));
    if(backend && project) {
        music_project_status status;
        if(music_project_get_status(backend,project,&status)==MUSIC_OK && status.diagnostic[0])
            fprintf(stderr,"%s\n",status.diagnostic);
    }
    music_backend_destroy(backend); exit(1);
}
static void set(music_field field, const char *value) {
    check(music_project_write(backend,project,field,value,strlen(value)),"write project");
}
static void print_status(void) {
    char *text; size_t size;
    check(music_project_read(backend,project,MUSIC_STATUS,&text,&size),"read status");
    fwrite(text,1,size,stdout); music_free(text);
}
/* Copy to a sibling temporary file then publish, so a failed save cannot
 * truncate an existing user output or leave a partial WAV in its place. */
static int save_wav(const char *path) {
    int source; uint64_t size;
    check(music_project_open_result(backend,project,&source,&size),"open result");
    char *temp=malloc(strlen(path)+16);
    if(!temp) { close(source); return -1; }
    sprintf(temp,"%s.XXXXXX",path);
    int target=mkstemp(temp), ok=target>=0; unsigned char buffer[65536];
    while(ok) {
        ssize_t n=read(source,buffer,sizeof buffer);
        if(n<0) { if(errno==EINTR) continue; ok=0; break; }
        if(n==0) break;
        for(ssize_t offset=0;offset<n;) {
            ssize_t written=write(target,buffer+offset,(size_t)(n-offset));
            if(written<0 && errno==EINTR) continue;
            if(written<=0) { ok=0; break; }
            offset+=written;
        }
    }
    if(close(source)) ok=0;
    if(target>=0 && close(target)) ok=0;
    if(ok && rename(temp,path)) ok=0;
    if(!ok) unlink(temp);
    free(temp); return ok ? 0 : -1;
}

int main(int argc, char **argv) {
    if(argc<3) {
        fprintf(stderr,"Usage: %s SOUNDFONT OUTPUT.wav [NOTES_FILE] [--play] [--samples DIR] [--data-dir DIR]\n",argv[0]);
        return 2;
    }
    const char *notes_path="examples/complex.notes", *samples_dir=NULL, *data_dir=NULL;
    int play=0, notes_given=0;
    for(int i=3;i<argc;i++) {
        if(!strcmp(argv[i],"--play")) play=1;
        else if(!strcmp(argv[i],"--samples") && i+1<argc) samples_dir=argv[++i];
        else if(!strcmp(argv[i],"--data-dir") && i+1<argc) data_dir=argv[++i];
        else if(argv[i][0]!='-' && !notes_given) { notes_path=argv[i]; notes_given=1; }
        else { fprintf(stderr,"Unknown or incomplete argument: %s\n",argv[i]); return 2; }
    }
    FILE *notes=fopen(notes_path,"rb");
    if(!notes) { perror(notes_path); return 1; }
    char *text=malloc(MUSIC_MAX_INPUT+1); if(!text) { fclose(notes); return 1; }
    size_t length=fread(text,1,MUSIC_MAX_INPUT+1,notes);
    int bad=ferror(notes) || length>MUSIC_MAX_INPUT; fclose(notes);
    if(bad) { fprintf(stderr,"Cannot read notes or notes file is too large\n"); free(text); return 1; }
    music_backend_options options={.soundfont=argv[1],
        .samples_dir=samples_dir, .data_dir=data_dir};
    music_status s=music_backend_create(&options,&backend);
    if(s!=MUSIC_OK) { free(text); check(s,"create backend"); }
    s=music_project_create(backend,"demo",&project);
    if(s==MUSIC_EXISTS) {
        music_project_info *list; size_t count;
        s=music_project_list(backend,&list,&count);
        if(s==MUSIC_OK) {
            for(size_t i=0;i<count;i++) if(!strcmp(list[i].name,"demo")) project=list[i].id;
            music_free(list); if(!project) s=MUSIC_NOT_FOUND;
        }
    }
    if(s!=MUSIC_OK) { free(text); check(s,"create project"); }
    s=music_project_write(backend,project,MUSIC_NOTES,text,length); free(text);
    check(s,"write notes");
    set(MUSIC_BPM,"100"); set(MUSIC_REPEAT,"4"); set(MUSIC_INSTRUMENT,"guitar");
    set(MUSIC_KICK,"x.....x.x..x...."); set(MUSIC_SNARE,"....x.......x...");
    set(MUSIC_HIHAT,"x.x.xx..x.x.x.xx");
    music_project_data current; check(music_project_get(backend,project,&current),"get demo");
    for(size_t i=0;i<current.sample_track_count;i++)
        check(music_project_sample_write(backend,project,current.sample_tracks[i].name,"................",16),"clear demo sample");
    if(samples_dir) {
        check(music_project_sample_write(backend,project,"dog","x...............",16),"demo dog");
        check(music_project_sample_write(backend,project,"fart","x.......x.......",16),"demo fart");
    }
    check(music_project_export(backend,project),"start export");
    struct timespec pause={0,10000000}; music_project_status status;
    do {
        nanosleep(&pause,NULL);
        check(music_project_get_status(backend,project,&status),"export status");
    } while(status.state==MUSIC_EXPORTING);
    check(status.last_error,"export");
    if(save_wav(argv[2])) { perror("save WAV"); music_backend_destroy(backend); return 1; }
    printf("Saved: %s\n",argv[2]); print_status();
    if(play) {
        check(music_project_play(backend,project),"play");
        /* Give asynchronous initialization a chance to report device errors. */
        for(int i=0;i<50;i++) {
            nanosleep(&pause,NULL);
            check(music_project_get_status(backend,project,&status),"play status");
            if(status.state==MUSIC_STOPPED) check(status.last_error,"audio device");
        }
        puts("Playing in a loop. Press Enter to stop."); (void)getchar();
        check(music_project_stop(backend,project),"stop");
    }
    music_backend_destroy(backend); return 0;
}
