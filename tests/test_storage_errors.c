#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static char *read_text(const char *path) {
    FILE *f=fopen(path,"rb"); CHECK(f); CHECK(!fseek(f,0,SEEK_END)); long n=ftell(f); CHECK(n>=0); rewind(f);
    char *text=calloc((size_t)n+1,1); CHECK(text); CHECK(fread(text,1,(size_t)n,f)==(size_t)n && !fclose(f)); return text;
}
static void replace_text(const char *path,const char *text) {
    FILE *f=fopen(path,"wb"); CHECK(f); CHECK(fwrite(text,1,strlen(text),f)==strlen(text) && !fclose(f));
}
static int temporaries(const char *root,const char *child) {
    char path[4096]; snprintf(path,sizeof path,"%s/%s",root,child); DIR *d=opendir(path); CHECK(d);
    int count=0; struct dirent *entry;
    while((entry=readdir(d))) if(!strncmp(entry->d_name,".musicfs-tmp-",13)) ++count;
    CHECK(!closedir(d)); return count;
}
static void crash_child(const char *font,const char *root,music_project_id id) {
    music_backend_options o={.soundfont=font,.data_dir=root}; music_backend *b;
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_write(b,id,MUSIC_BPM,"101",3)==MUSIC_OK);
        CHECK(music_project_write(b,id,MUSIC_REPEAT,"1",1)==MUSIC_OK);
        CHECK(music_project_export(b,id)==MUSIC_OK);
        music_project_status st; struct timespec delay={0,10000000};
        do { nanosleep(&delay,NULL); CHECK(music_project_get_status(b,id,&st)==MUSIC_OK); } while(st.state!=MUSIC_STOPPED);
        CHECK(st.last_error==MUSIC_OK);
        CHECK(music_project_write(b,id,MUSIC_BPM,"30",2)==MUSIC_OK);
        CHECK(music_project_write(b,id,MUSIC_REPEAT,"256",3)==MUSIC_OK);
        CHECK(music_project_export(b,id)==MUSIC_OK);
        do { nanosleep(&delay,NULL); CHECK(music_project_get_status(b,id,&st)==MUSIC_OK); } while(st.state==MUSIC_EXPORTING && st.progress==0);
        CHECK(st.state==MUSIC_EXPORTING && st.progress>0); _exit(77);

}
int main(int argc,char **argv) {
    if(argc==4) crash_child(argv[1],argv[2],(music_project_id)strtoull(argv[3],NULL,10));
    CHECK(argc==2); const char *root=test_state_dir();
    music_backend_options o={.soundfont=argv[1],.data_dir=root}; music_backend *b,*other; music_project_id id,created;
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_backend_create(&o,&other)==MUSIC_BUSY && !other);
    CHECK(music_project_create(b,"first",&id)==MUSIC_OK);
    char path[4096]; snprintf(path,sizeof path,"%s/projects/first.json",root);
    char *original=read_text(path); music_project_data before,after;
    CHECK(music_project_get(b,id,&before)==MUSIC_OK);
    struct rlimit saved,small; CHECK(!getrlimit(RLIMIT_FSIZE,&saved)); small=saved; small.rlim_cur=40;
    void (*handler)(int)=signal(SIGXFSZ,SIG_IGN); CHECK(handler!=SIG_ERR);
    CHECK(!setrlimit(RLIMIT_FSIZE,&small));
    CHECK(music_project_write(b,id,MUSIC_BPM,"177",3)==MUSIC_IO);
    CHECK(music_project_create(b,"failed",&created)==MUSIC_IO && created==0);
    CHECK(!setrlimit(RLIMIT_FSIZE,&saved)); CHECK(signal(SIGXFSZ,handler)!=SIG_ERR);
    CHECK(music_project_get(b,id,&after)==MUSIC_OK && !memcmp(&before,&after,sizeof before));
    char *current=read_text(path); CHECK(!strcmp(current,original)); free(current);
    CHECK(!temporaries(root,"projects"));
    music_backend_destroy(b);
    /* Do not silently discard or overwrite a damaged saved project. */
    char *corrupt=malloc(strlen(original)+16); CHECK(corrupt); sprintf(corrupt,"%s trailing",original);
    replace_text(path,corrupt); CHECK(music_backend_create(&o,&b)==MUSIC_INVALID && !b);
    current=read_text(path); CHECK(!strcmp(current,corrupt)); free(current); free(corrupt);
    replace_text(path,original); free(original);
    /* Commit in another process, then terminate without destroy. */
    pid_t pid=fork(); CHECK(pid>=0);
    if(!pid) {
        char number[32]; snprintf(number,sizeof number,"%llu",(unsigned long long)id);
        execl(argv[0],argv[0],argv[1],root,number,(char *)NULL); _exit(127);
    }
    int status; CHECK(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==77);
    CHECK(temporaries(root,"exports")>0);
    CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    CHECK(music_project_get(b,id,&after)==MUSIC_OK && after.bpm==30 && after.repeat==256);
    music_project_status st; CHECK(music_project_get_status(b,id,&st)==MUSIC_OK && st.export_state==MUSIC_EXPORT_STALE);
    int fd; uint64_t bytes; CHECK(music_project_open_result(b,id,&fd,&bytes)==MUSIC_OK && bytes>1000); close(fd);
    CHECK(!temporaries(root,"exports"));
    for(int i=1;i<1024;i++) { char name[32]; snprintf(name,sizeof name,"limit-%04d",i); CHECK(music_project_create(b,name,&created)==MUSIC_OK); }
    CHECK(music_project_create(b,"overflow",&created)==MUSIC_INVALID && !created);
    music_backend_destroy(b); CHECK(music_backend_create(&o,&b)==MUSIC_OK);
    music_project_info *projects; size_t count;
    CHECK(music_project_list(b,&projects,&count)==MUSIC_OK && count==1024); music_free(projects);
    music_backend_destroy(b);
    puts("storage errors: lock, failed save rollback, corrupt JSON preservation, crash recovery OK"); return 0;
}
