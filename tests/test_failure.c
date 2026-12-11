#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "music_backend.h"
#include "test_support.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#define CHECK(c) do { if(!(c)) { fprintf(stderr,"line %d: %s\n",__LINE__,#c); exit(1); } } while(0)
static music_project_status wait_export(music_backend *b,music_project_id id) {
    music_project_status s={0}; struct timespec pause={0,10000000};
    for(int i=0;i<3000;i++) {
        CHECK(music_project_get_status(b,id,&s)==MUSIC_OK);
        if(s.state==MUSIC_STOPPED) return s;
        nanosleep(&pause,NULL);
    }
    CHECK(!"export timed out"); return s;
}
int main(int argc,char **argv) {
    CHECK(argc==2);
    char dir[]="/tmp/musicfs-failure-XXXXXX"; CHECK(mkdtemp(dir));
    char font[256]; snprintf(font,sizeof font,"%s/test.sf2",dir);
    /* Hard-link the regular target, not a symlink: backend canonicalizes the
     * font path, so unlinking a symlink would leave its real target readable. */
    char source[4096]; CHECK(realpath(argv[1],source));
    if(link(source,font)) {
        FILE *in=fopen(source,"rb"), *out=fopen(font,"wb"); CHECK(in && out);
        char buffer[65536]; size_t n;
        while((n=fread(buffer,1,sizeof buffer,in))) CHECK(fwrite(buffer,1,n,out)==n);
        CHECK(!ferror(in)); CHECK(!fclose(in) && !fclose(out));
    }
    music_backend_options options={.soundfont=font,.storage_parent=dir};
    music_backend *b; music_project_id id;
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"failure",&id)==MUSIC_OK);
    CHECK(music_project_write(b,id,MUSIC_REPEAT,"1",1)==MUSIC_OK);
    CHECK(music_project_export(b,id)==MUSIC_OK);
    music_project_status s=wait_export(b,id); CHECK(s.last_error==MUSIC_OK);
    int old_fd; uint64_t old_size;
    CHECK(music_project_open_result(b,id,&old_fd,&old_size)==MUSIC_OK);
    /* Real write failure, not a mock: the new WAV exceeds the process limit. */
    struct rlimit original, limited; CHECK(!getrlimit(RLIMIT_FSIZE,&original));
    limited=original; limited.rlim_cur=1024;
    void (*old_handler)(int)=signal(SIGXFSZ,SIG_IGN); CHECK(old_handler!=SIG_ERR);
    CHECK(!setrlimit(RLIMIT_FSIZE,&limited));
    CHECK(music_project_export(b,id)==MUSIC_OK); s=wait_export(b,id);
    CHECK(!setrlimit(RLIMIT_FSIZE,&original)); CHECK(signal(SIGXFSZ,old_handler)!=SIG_ERR);
    CHECK(s.last_error==MUSIC_IO && s.export_state==MUSIC_EXPORT_READY);
    int current; uint64_t size;
    CHECK(music_project_open_result(b,id,&current,&size)==MUSIC_OK && size==old_size);
    close(current);
    /* Failure while initializing a later export also preserves the result. */
    CHECK(!unlink(font)); CHECK(music_project_export(b,id)==MUSIC_OK); s=wait_export(b,id);
    CHECK(s.last_error==MUSIC_AUDIO && s.export_state==MUSIC_EXPORT_READY);
    CHECK(music_project_open_result(b,id,&current,&size)==MUSIC_OK && size==old_size);
    close(current); music_backend_destroy(b);
    char header[4]; CHECK(pread(old_fd,header,4,0)==4 && !memcmp(header,"RIFF",4));
    close(old_fd); test_remove_tree(dir); /* Permanent JSON/WAV are deliberately retained by destroy. */
    puts("failure: real WAV write/load failures preserve result; old fd survives destroy; cleanup OK");
    return 0;
}
