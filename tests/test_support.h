#ifndef MUSIC_TEST_SUPPORT_H
#define MUSIC_TEST_SUPPORT_H
#include <dirent.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static inline void test_remove_tree(const char *path) {
    DIR *dir=opendir(path);
    if(!dir) { if(unlink(path)) abort(); return; }
    struct dirent *entry;
    while((entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,"..")) continue;
        char child[4096]; if(snprintf(child,sizeof child,"%s/%s",path,entry->d_name)>=(int)sizeof child) abort();
        struct stat st; if(lstat(child,&st)) abort();
        if(S_ISDIR(st.st_mode)) test_remove_tree(child); else if(unlink(child)) abort();
    }
    if(closedir(dir) || rmdir(path)) abort();
}
static char music_test_state[128];
static void test_cleanup_state(void) { if(music_test_state[0]) test_remove_tree(music_test_state); }
static inline const char *test_state_dir(void) {
    if(!music_test_state[0]) {
        strcpy(music_test_state,"/tmp/musicfs-owned-state-XXXXXX");
        if(!mkdtemp(music_test_state) || atexit(test_cleanup_state)) abort();
    }
    return music_test_state;
}
#endif
