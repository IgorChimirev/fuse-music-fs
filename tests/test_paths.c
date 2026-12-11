#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <time.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
int main(int argc,char **argv) {
    CHECK(argc==2); const char *root=test_state_dir();
    char xdg[4096],home[4096],path[4096];
    CHECK(snprintf(xdg,sizeof xdg,"%s/xdg",root)<(int)sizeof xdg);
    CHECK(snprintf(home,sizeof home,"%s/home",root)<(int)sizeof home);
    const char *value=getenv("HOME"); char *old_home=value ? strdup(value) : NULL;
    value=getenv("XDG_DATA_HOME"); char *old_xdg=value ? strdup(value) : NULL;
    CHECK(!setenv("HOME",home,1) && !setenv("XDG_DATA_HOME",xdg,1));
    music_backend_options o={.soundfont=argv[1]}; music_backend *b; music_project_id first,second;
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_create(b,".musicfs-tmp-a",&first)==MUSIC_OK);
    CHECK(music_project_create(b,".musicfs-tmp-ab",&second)==MUSIC_OK);
    CHECK(music_project_write(b,second,MUSIC_REPEAT,"1",1)==MUSIC_OK);
    CHECK(music_project_write(b,second,MUSIC_BPM,"300",3)==MUSIC_OK);
    CHECK(music_project_export(b,second)==MUSIC_OK);
    music_project_status st; struct timespec delay={0,10000000};
    do { nanosleep(&delay,NULL); CHECK(music_project_get_status(b,second,&st)==MUSIC_OK); } while(st.state!=MUSIC_STOPPED);
    CHECK(st.last_error==MUSIC_OK); music_backend_destroy(b);
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(snprintf(path,sizeof path,"%s/musicfs/projects/.musicfs-tmp-a.json",xdg)<(int)sizeof path);
    CHECK(!access(path,F_OK));
    int fd; uint64_t size; CHECK(music_project_open_result(b,second,&fd,&size)==MUSIC_OK); close(fd);
    music_backend_destroy(b); CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    music_project_info *projects; size_t count;
    CHECK(music_project_list(b,&projects,&count)==MUSIC_OK && count==2); music_free(projects);
    music_backend_destroy(b);
    /* Relative XDG values fall back to HOME, rather than the working directory. */
    CHECK(!setenv("XDG_DATA_HOME","relative/path",1));
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"home-project",&first)==MUSIC_OK); music_backend_destroy(b);
    CHECK(snprintf(path,sizeof path,"%s/.local/share/musicfs/projects/home-project.json",home)<(int)sizeof path);
    CHECK(!access(path,F_OK));
    if(old_home) { CHECK(!setenv("HOME",old_home,1)); free(old_home); } else CHECK(!unsetenv("HOME"));
    if(old_xdg) { CHECK(!setenv("XDG_DATA_HOME",old_xdg,1)); free(old_xdg); } else CHECK(!unsetenv("XDG_DATA_HOME"));
    /* A short symlink may expand to a path too long for project filenames. */
    char deep[4096],link_path[4096]; strcpy(deep,root);
    while(strlen(deep)<3950) {
        size_t used=strlen(deep),add=3950-used;
        if(add>200) add=200;
        CHECK(add>1); deep[used]='/'; memset(deep+used+1,'d',add-1); deep[used+add]=0;
        CHECK(!mkdir(deep,0700));
    }
    CHECK(snprintf(link_path,sizeof link_path,"%s/short-link",root)<(int)sizeof link_path);
    CHECK(!symlink(deep,link_path)); o.data_dir=link_path;
    CHECK(music_backend_create(&o,&b)==MUSIC_INVALID && !b);
    puts("paths: XDG/HOME defaults and temp-like project names survive restart OK"); return 0;
}
