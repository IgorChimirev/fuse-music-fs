#ifndef MUSICFS_INODE_H
#define MUSICFS_INODE_H
#include "music_backend.h"
#include "../../../third_party/uthash.h"

#include <fuse_lowlevel.h>
#include <sys/stat.h>

typedef enum {
    FS_NODE_ROOT,
    FS_NODE_PROJECT,
    FS_NODE_SETTING,
    FS_NODE_DRUMS,
    FS_NODE_MELODY,
    FS_NODE_EFFECTS,
    FS_NODE_RESULT
} fs_node_role;

typedef struct fs_node {
    fuse_ino_t inode_number;
    fs_node_role purpose;
    music_project_id project_id;
    music_field field;

    UT_hash_handle inode_index;
} fs_node;

int fs_nodes_init(void);
void fs_nodes_destroy(void);

fs_node *fs_node_find(fuse_ino_t inode_number);

fs_node *fs_node_get_or_create_project(music_project_id id);
fs_node *fs_node_get_or_create_setting(
    music_project_id id,
    music_field field
);

fs_node *fs_node_get_or_create_drums(music_project_id id);

void fs_node_fill_stat(
    const fs_node *node,
    struct stat *attributes
);

fs_node *fs_node_get_or_create_melody(music_project_id id);
fs_node *fs_node_get_or_create_effects(music_project_id id);
fs_node *fs_node_get_or_create_result(music_project_id id);


#endif