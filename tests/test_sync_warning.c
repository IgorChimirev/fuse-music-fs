#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <errno.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <time.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
/* Link-time syscall fault injection, confined to this test. Simulates a
 * filesystem refusing directory fsync after a successful file publication. */
static atomic_int fail_directory_sync;
int __real_fsync(int);
int __wrap_fsync(int fd) {
    struct stat st;
    if(atomic_load(&fail_directory_sync) && !fstat(fd,&st) && S_ISDIR(st.st_mode)) { errno=EIO; return -1; }
    return __real_fsync(fd);
}
static void export_done(music_backend *b,music_project_id id) {
    CHECK(music_project_export(b,id)==MUSIC_OK);
    struct timespec delay={0,10000000}; music_project_status st;
    do { nanosleep(&delay,NULL); CHECK(music_project_get_status(b,id,&st)==MUSIC_OK); } while(st.state!=MUSIC_STOPPED);
    CHECK(st.last_error==MUSIC_OK);
}
static int warning(music_backend *b,music_project_id id) {
    music_project_status st; CHECK(music_project_get_status(b,id,&st)==MUSIC_OK);
    CHECK(!st.durability_warning || st.diagnostic[0]); return st.durability_warning;
}
int main(int argc,char **argv) {
    CHECK(argc==2); music_backend_options o={.soundfont=argv[1],.data_dir=test_state_dir()};
    music_backend *b; music_project_id id;
    CHECK(music_backend_create(&o,&b)==MUSIC_OK && music_project_create(b,"first",&id)==MUSIC_OK);
    CHECK(music_project_write(b,id,MUSIC_REPEAT,"1",1)==MUSIC_OK);
    atomic_store(&fail_directory_sync,1);
    CHECK(music_project_write(b,id,MUSIC_BPM,"110",3)==MUSIC_OK && warning(b,id));
    music_project_data data; CHECK(music_project_get(b,id,&data)==MUSIC_OK && data.bpm==110);
    atomic_store(&fail_directory_sync,0); export_done(b,id);
    CHECK(warning(b,id)); /* An exports fsync cannot confirm the JSON directory. */
    CHECK(music_project_write(b,id,MUSIC_BPM,"111",3)==MUSIC_OK && !warning(b,id));
    atomic_store(&fail_directory_sync,1); export_done(b,id); CHECK(warning(b,id));
    atomic_store(&fail_directory_sync,0);
    CHECK(music_project_write(b,id,MUSIC_BPM,"112",3)==MUSIC_OK && warning(b,id));
    export_done(b,id); CHECK(!warning(b,id));
    music_backend_destroy(b); puts("directory fsync warnings: published state and independent durability OK"); return 0;
}
