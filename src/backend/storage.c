#define _GNU_SOURCE
#include "internal.h"
#include "vendor/cJSON.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/* Fields are stored as the same validated text values accepted by the API.
 * IDs/revisions are strings to retain all 64 bits through JSON parsers. */
static const char *keys[]={"bpm","repeat","volume","kick","snare","hihat",
    "instrument","notes","melody_volume","pan","filter","cutoff_hz","reverb","chorus"};

int music_valid_name(const char *name) {
    if(!name || !*name || strlen(name)>MUSIC_MAX_NAME || !strcmp(name,".") ||
       !strcmp(name,"..") || strchr(name,'/')) return 0;
    const unsigned char *p=(const unsigned char *)name;
    while(*p) {
        unsigned c=*p++;
        if(c<32 || c==127) return 0;
        if(c<128) continue;
        unsigned value; int n;
        if(c>=0xc2 && c<=0xdf) { value=c&31; n=1; }
        else if(c>=0xe0 && c<=0xef) { value=c&15; n=2; }
        else if(c>=0xf0 && c<=0xf4) { value=c&7; n=3; }
        else return 0;
        int bytes=n;
        while(n--) { if((*p&0xc0)!=0x80) return 0; value=(value<<6)|(*p++&63); }
        if((bytes==2 && value<0x800) || (bytes==3 && value<0x10000) ||
           value>0x10ffff || (value>=0xd800 && value<=0xdfff)) return 0;
    }
    return 1;
}
static int directory_sync(const char *);
static int mkdir_tree(const char *path) {
    char copy[PATH_MAX];
    if(!path || !*path || strlen(path)>=sizeof copy) return -1;
    strcpy(copy,path);
    for(char *p=copy+1;;p++) if(*p=='/' || !*p) {
        char saved=*p; *p=0; struct stat st;
        int created=mkdir(copy,0700)==0;
        if(!created && errno!=EEXIST) return -1;
        if(stat(copy,&st) || !S_ISDIR(st.st_mode)) return -1;
        if(created) {
            if(directory_sync(copy)) return -1;
            char *slash=strrchr(copy,'/'); int rc;
            if(!slash) rc=directory_sync(".");
            else if(slash==copy) rc=directory_sync("/");
            else { *slash=0; rc=directory_sync(copy); *slash='/'; }
            if(rc) return -1;
        }
        *p=saved; if(!saved) break;
    }
    return 0;
}
static int directory_sync(const char *path) {
    int fd=open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(fd<0) return -1;
    int rc=fsync(fd); if(close(fd)) rc=-1; return rc;
}
int storage_sync_exports(music_backend *b) {
    char path[PATH_MAX]; snprintf(path,sizeof path,"%s/exports",b->storage);
    return directory_sync(path);
}
void storage_result_path(music_backend *b,const project *p,char *out,size_t n) {
    snprintf(out,n,"%s/exports/%s.wav",b->storage,p->info.name);
}
static int add_string(cJSON *obj,const char *key,const char *value) {
    return cJSON_AddStringToObject(obj,key,value)!=NULL;
}
music_status storage_save(music_backend *b,const project *p,const music_project_data *data,int *committed) {
    *committed=0;
    cJSON *json=cJSON_CreateObject(); if(!json) return MUSIC_NO_MEMORY;
    char number[32]; music_status status=MUSIC_NO_MEMORY;
    if(!cJSON_AddNumberToObject(json,"schema",1) || !add_string(json,"name",p->info.name)) goto done;
    snprintf(number,sizeof number,"%" PRIu64,p->info.id); if(!add_string(json,"id",number)) goto done;
    snprintf(number,sizeof number,"%" PRIu64,data->revision); if(!add_string(json,"revision",number)) goto done;
    for(size_t i=0;i<sizeof keys/sizeof *keys;i++) {
        char *value=NULL; size_t length;
        status=model_read(data,(music_field)i,&value,&length);
        if(status!=MUSIC_OK) goto done;
        int ok=add_string(json,keys[i],value); free(value);
        if(!ok) { status=MUSIC_NO_MEMORY; goto done; }
    }
    cJSON *samples=cJSON_AddObjectToObject(json,"samples");
    if(!samples) { status=MUSIC_NO_MEMORY; goto done; }
    for(size_t i=0;i<data->sample_track_count;i++)
        if(!add_string(samples,data->sample_tracks[i].name,data->sample_tracks[i].pattern)) { status=MUSIC_NO_MEMORY; goto done; }
    char *text=cJSON_PrintUnformatted(json);
    if(!text) { status=MUSIC_NO_MEMORY; goto done; }
    char temp[PATH_MAX],final[PATH_MAX],dir[PATH_MAX];
    snprintf(dir,sizeof dir,"%s/projects",b->storage);
    snprintf(temp,sizeof temp,"%s/projects/.musicfs-tmp-XXXXXX",b->storage);
    snprintf(final,sizeof final,"%s/projects/%s.json",b->storage,p->info.name);
    int fd=mkstemp(temp); status=MUSIC_IO;
    if(fd>=0) {
        size_t length=strlen(text),offset=0;
        while(offset<length) {
            ssize_t n=write(fd,text+offset,length-offset);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) break;
            offset+=(size_t)n;
        }
        int ok=offset==length && !fsync(fd);
        if(close(fd)) ok=0;
        if(ok && !rename(temp,final)) {
            *committed=1;
            if(directory_sync(dir)) *committed=2;
            status=MUSIC_OK;
        }
        if(!*committed) unlink(temp);
    }
    free(text);
done:
    cJSON_Delete(json); return status;
}
static const cJSON *item(const cJSON *j,const char *key) { return cJSON_GetObjectItemCaseSensitive(j,key); }
static int get_u64(const cJSON *j,uint64_t *out) {
    if(!cJSON_IsString(j) || !j->valuestring[0]) return 0;
    uint64_t value=0;
    for(const char *p=j->valuestring;*p;p++) {
        if(*p<'0' || *p>'9' || value>(UINT64_MAX-(unsigned)(*p-'0'))/10) return 0;
        value=value*10+(unsigned)(*p-'0');
    }
    if(!value || value==UINT64_MAX) return 0;
    *out=value; return 1;
}
static int unique_keys(const cJSON *j) {
    if(cJSON_IsObject(j)) for(const cJSON *a=j->child;a;a=a->next) {
        for(const cJSON *z=a->next;z;z=z->next)
            if(!strcmp(a->string,z->string)) return 0;
    }
    for(const cJSON *a=j->child;a;a=a->next) if(!unique_keys(a)) return 0;
    return 1;
}
static music_status restore_project(music_backend *b,const char *filename) {
    char path[PATH_MAX]; snprintf(path,sizeof path,"%s/projects/%s",b->storage,filename);
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK); struct stat st;
    if(fd<0) return MUSIC_IO;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<=0 || st.st_size>MUSIC_MAX_INPUT) { close(fd); return MUSIC_INVALID; }
    size_t size=(size_t)st.st_size; char *text=calloc(size+1,1);
    if(!text) { close(fd); return MUSIC_NO_MEMORY; }
    size_t got=0;
    while(got<size) {
        ssize_t n=read(fd,text+got,size-got);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) break;
        got+=(size_t)n;
    }
    int closed=close(fd); music_status status=MUSIC_INVALID;
    /* cJSON represents strings with C NUL termination; reject encoded NUL. */
    int bad_null=0;
    for(size_t i=0;i+1<size;i++) if(text[i]=='\\') {
        if(text[i+1]=='u' && i+5<size && !memcmp(text+i+2,"0000",4)) bad_null=1;
        ++i;
    }
    const char *end=NULL;
    static pthread_mutex_t json_parse_mutex=PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&json_parse_mutex);
    cJSON *json=(got==size && !closed && !memchr(text,0,size) && !bad_null) ?
        cJSON_ParseWithLengthOpts(text,size+1,&end,1) : NULL;
    pthread_mutex_unlock(&json_parse_mutex);
    project *p=NULL;
    if(!json || !cJSON_IsObject(json) || !unique_keys(json)) goto done;
    const cJSON *schema=item(json,"schema"), *name=item(json,"name");
    if(!cJSON_IsNumber(schema) || schema->valuedouble!=1 || !cJSON_IsString(name) || !music_valid_name(name->valuestring)) goto done;
    char expected[MUSIC_MAX_NAME+6]; snprintf(expected,sizeof expected,"%s.json",name->valuestring);
    if(strcmp(expected,filename)) goto done;
    p=calloc(1,sizeof *p); if(!p) { status=MUSIC_NO_MEMORY; goto done; }
    strcpy(p->info.name,name->valuestring); model_defaults(&p->data);
    if(!get_u64(item(json,"id"),&p->info.id) || !get_u64(item(json,"revision"),&p->data.revision)) goto done;
    for(size_t i=0;i<sizeof keys/sizeof *keys;i++) {
        const cJSON *v=item(json,keys[i]); char error[256];
        if(!cJSON_IsString(v) || model_write(&p->data,(music_field)i,v->valuestring,strlen(v->valuestring),error,sizeof error)!=MUSIC_OK) goto done;
    }
    const cJSON *samples=item(json,"samples"); if(!cJSON_IsObject(samples)) goto done;
    for(const cJSON *v=samples->child;v;v=v->next) {
        char error[256]; music_project_data parsed=p->data;
        if(!music_valid_name(v->string) || !cJSON_IsString(v) ||
           model_write(&parsed,MUSIC_DOG,v->valuestring,strlen(v->valuestring),error,sizeof error)!=MUSIC_OK ||
           sample_track_set(&p->data,v->string,parsed.samples[0])!=MUSIC_OK) goto done;
    }
    for(project *q=b->projects;q;q=q->next)
        if(q->info.id==p->info.id || !strcmp(q->info.name,p->info.name)) goto done;
    storage_result_path(b,p,path,sizeof path);
    fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd>=0) {
        uint64_t bytes; SF_INFO info={0};
        SNDFILE *wav=wav_data_size(fd,&bytes) ? sf_open_fd(fd,SFM_READ,&info,0) : NULL;
        if(!wav) { close(fd); goto done; }
        const char *comment=sf_get_string(wav,SF_STR_COMMENT);
        uint64_t id=0,revision=0; int used=0;
        int valid=comment && sscanf(comment,"musicfs:v1;project=%" SCNu64 ";revision=%" SCNu64 "%n",&id,&revision,&used)==2 &&
            !comment[used] && id==p->info.id && revision && revision<=p->data.revision &&
            info.samplerate==MUSIC_SAMPLE_RATE && info.channels==2 &&
            (info.format&SF_FORMAT_SUBMASK)==SF_FORMAT_PCM_16 && info.frames>0 && bytes==(uint64_t)info.frames*4;
        int rc=sf_close(wav); if(close(fd)) rc=-1;
        if(!valid || rc) goto done;
        p->status.exported_revision=revision; p->status.duration_seconds=(double)info.frames/MUSIC_SAMPLE_RATE;
        p->status.progress=1;
    } else if(errno!=ENOENT) { status=MUSIC_IO; goto done; }
    if(p->info.id>=b->next_id) b->next_id=p->info.id+1;
    /* Descending ID order preserves the public list's creation ordering. */
    project **place=&b->projects;
    while(*place && (*place)->info.id>p->info.id) place=&(*place)->next;
    p->next=*place; *place=p; p=NULL; status=MUSIC_OK;
done:
    free(p); cJSON_Delete(json); free(text); return status;
}
static music_status cleanup_interrupted(const char *path) {
    DIR *dir=opendir(path); if(!dir) return MUSIC_IO;
    struct dirent *entry; music_status s=MUSIC_OK; int changed=0;
    errno=0;
    while((entry=readdir(dir))) {
        if(strlen(entry->d_name)==19 && !strncmp(entry->d_name,".musicfs-tmp-",13)) {
            int temporary=1;
            for(size_t i=13;i<19;i++) {
                unsigned char c=(unsigned char)entry->d_name[i];
                if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9'))) temporary=0;
            }
            if(!temporary) { errno=0; continue; }
            struct stat st;
            if(fstatat(dirfd(dir),entry->d_name,&st,AT_SYMLINK_NOFOLLOW)) { s=MUSIC_IO; break; }
            if(S_ISREG(st.st_mode) && st.st_uid==geteuid()) {
                if(unlinkat(dirfd(dir),entry->d_name,0)) { s=MUSIC_IO; break; }
                changed=1;
            }
        }
        errno=0;
    }
    if(errno && s==MUSIC_OK) s=MUSIC_IO;
    if(changed && fsync(dirfd(dir)) && s==MUSIC_OK) s=MUSIC_IO;
    if(closedir(dir) && s==MUSIC_OK) s=MUSIC_IO;
    return s;
}
void storage_close(music_backend *b) {
    while(b->projects) { project *p=b->projects; b->projects=p->next; free(p); }
    if(b->lock_fd>=0) { close(b->lock_fd); b->lock_fd=-1; }
    free(b->storage); b->storage=NULL;
}
music_status storage_init(music_backend *b,const music_backend_options *o) {
    if(o->data_dir && o->storage_parent) return MUSIC_INVALID;
    const char *root=o->data_dir ? o->data_dir : o->storage_parent;
    char path[PATH_MAX];
    if(!root) {
        const char *xdg=getenv("XDG_DATA_HOME"), *home=getenv("HOME");
        if(xdg && xdg[0]=='/') { if(snprintf(path,sizeof path,"%s/musicfs",xdg)>=(int)sizeof path) return MUSIC_INVALID; }
        else { if(!home || home[0]!='/') return MUSIC_INVALID;
            if(snprintf(path,sizeof path,"%s/.local/share/musicfs",home)>=(int)sizeof path) return MUSIC_INVALID; }
        root=path;
    }
    if(strlen(root)>PATH_MAX-256 || mkdir_tree(root)) return MUSIC_IO;
    b->storage=realpath(root,NULL); if(!b->storage) return MUSIC_IO;
    if(strlen(b->storage)>PATH_MAX-256) return MUSIC_INVALID;
    snprintf(path,sizeof path,"%s/.lock",b->storage);
    b->lock_fd=open(path,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
    if(b->lock_fd<0) return MUSIC_IO;
    if(flock(b->lock_fd,LOCK_EX|LOCK_NB)) return errno==EWOULDBLOCK ? MUSIC_BUSY : MUSIC_IO;
    snprintf(path,sizeof path,"%s/exports",b->storage); if(mkdir_tree(path)) return MUSIC_IO;
    snprintf(path,sizeof path,"%s/projects",b->storage); if(mkdir_tree(path)) return MUSIC_IO;
    DIR *dir=opendir(path); if(!dir) return MUSIC_IO;
    music_status status=MUSIC_OK; size_t count=0; struct dirent *entry;
    errno=0;
    while((entry=readdir(dir))) {
        size_t length=strlen(entry->d_name);
        if(length>5 && !strcmp(entry->d_name+length-5,".json")) {
            if(++count>1024) { status=MUSIC_INVALID; break; }
            status=restore_project(b,entry->d_name); if(status!=MUSIC_OK) break;
        }
        errno=0;
    }
    if(errno && status==MUSIC_OK) status=MUSIC_IO;
    if(closedir(dir) && status==MUSIC_OK) status=MUSIC_IO;
    if(status==MUSIC_OK) {
        status=cleanup_interrupted(path);
        if(status==MUSIC_OK && directory_sync(path)) status=MUSIC_IO;
        if(status==MUSIC_OK) { snprintf(path,sizeof path,"%s/exports",b->storage); status=cleanup_interrupted(path);
            if(status==MUSIC_OK && directory_sync(path)) status=MUSIC_IO; }
        if(status==MUSIC_OK && directory_sync(b->storage)) status=MUSIC_IO;
    }
    return status;
}
