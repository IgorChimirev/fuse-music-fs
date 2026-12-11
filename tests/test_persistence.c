#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static void exported(music_backend *b,music_project_id id) {
    music_project_status st; struct timespec delay={0,10000000};
    for(int i=0;i<3000;i++) {
        CHECK(music_project_get_status(b,id,&st)==MUSIC_OK);
        if(st.state==MUSIC_STOPPED) { CHECK(st.last_error==MUSIC_OK); return; }
        nanosleep(&delay,NULL);
    }
    CHECK(0);
}
int main(int argc,char **argv) {
    CHECK(argc==2); char dir[]="/tmp/musicfs-persistence-test-XXXXXX"; CHECK(mkdtemp(dir));
    music_backend_options o={.soundfont=argv[1],.storage_parent=dir};
    music_backend *b; music_project_id id;
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"first",&id)==MUSIC_OK);
    CHECK(music_project_write(b,id,MUSIC_BPM,"137",3)==MUSIC_OK);
    CHECK(music_project_write(b,id,MUSIC_REPEAT,"1",1)==MUSIC_OK);
    CHECK(music_project_write(b,id,MUSIC_NOTES,"1 A3 3\n1 C4 3\n1 E4 3\n",21)==MUSIC_OK);
    const char *values[]={"137","1","73","x...x...........","....x.......x...","x.x.x.x.x.x.x.x.",
        "guitar","1 A3 3\n1 C4 3\n1 E4 3\n","63","-41","lowpass","1200","37","23"};
    for(size_t i=0;i<sizeof values/sizeof *values;i++)
        CHECK(music_project_write(b,id,(music_field)i,values[i],strlen(values[i]))==MUSIC_OK);
    CHECK(music_project_export(b,id)==MUSIC_OK); exported(b,id);
    music_project_data before,after; CHECK(music_project_get(b,id,&before)==MUSIC_OK);
    int fd; uint64_t size; CHECK(music_project_open_result(b,id,&fd,&size)==MUSIC_OK); close(fd);
    music_backend_destroy(b);
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    music_project_info *list; size_t count;
    CHECK(music_project_list(b,&list,&count)==MUSIC_OK);
    CHECK(count==1 && list[0].id==id && !strcmp(list[0].name,"first")); music_free(list);
    CHECK(music_project_get(b,id,&after)==MUSIC_OK && !memcmp(&before,&after,sizeof before));
    uint64_t restored; CHECK(music_project_open_result(b,id,&fd,&restored)==MUSIC_OK && restored==size); close(fd);
    music_project_status st; CHECK(music_project_get_status(b,id,&st)==MUSIC_OK && st.export_state==MUSIC_EXPORT_READY);
    CHECK(music_project_write(b,id,MUSIC_VOLUME,"31",2)==MUSIC_OK);
    music_backend_destroy(b); CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_get_status(b,id,&st)==MUSIC_OK && st.export_state==MUSIC_EXPORT_STALE);
    music_backend_destroy(b); test_remove_tree(dir); puts("persistence: restore settings, IDs, WAV and stale state OK"); return 0;
}
