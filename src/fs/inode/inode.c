#define _DEFAULT_SOURCE

#include "inode.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static fs_node *node_table;
static fuse_ino_t next_inode_number = 2;

int fs_nodes_init(void) {

    if (node_table != NULL) {
        return 0;
    }
    fs_node *root = calloc(1, sizeof(fs_node));

    if (!root) {
        return -1;
    }

    root->inode_number =  FUSE_ROOT_ID;
    root->purpose = FS_NODE_ROOT;

    HASH_ADD(
     inode_index,
     node_table,
     inode_number,
     sizeof(root->inode_number),
     root
 );

    return 0;
}


fs_node *fs_node_find(fuse_ino_t inode_id) {

    fs_node *found = NULL;

    HASH_FIND(
    inode_index,
    node_table,
    &inode_id,
    sizeof(inode_id),
    found
    );

    return found;
}

void fs_nodes_destroy(void) {
    fs_node *current;
    fs_node *next;

    HASH_ITER(inode_index, node_table, current, next) {
        HASH_DELETE(inode_index, node_table, current);
        free(current);
    }

    next_inode_number = 2;
    node_table = NULL;

}

void fs_node_fill_stat(const fs_node *n,struct stat *attributes) {
    memset(attributes, 0, sizeof(*attributes));
    attributes->st_ino = n->inode_number;
    attributes->st_uid = getuid();
    attributes->st_gid = getgid();

    switch (n->purpose) {
        case FS_NODE_ROOT:
        case FS_NODE_PROJECT:
        case FS_NODE_DRUMS:
        case FS_NODE_MELODY:
        case FS_NODE_EFFECTS:
            attributes->st_mode = S_IFDIR | 0755;
            attributes->st_nlink = 2;
            break;

        case FS_NODE_SETTING:
            if (n->field == MUSIC_STATUS) {
                attributes->st_mode = S_IFREG | 0444;
            } else if (n->field == MUSIC_CONTROL) {
                attributes->st_mode = S_IFREG | 0200;
            } else {
                attributes->st_mode = S_IFREG | 0644;
            }
            attributes->st_nlink = 1;
            break;

    }
}

fs_node *fs_node_get_or_create_project(music_project_id id){

        fs_node *current;
        fs_node *next;

        HASH_ITER(inode_index, node_table, current, next) {
            if (current->purpose == FS_NODE_PROJECT && current->project_id== id) {
                return current;
            }

        }
        fs_node *node = calloc(1, sizeof(fs_node));

        if (!node) {
            return NULL;
        }

        node->inode_number =  next_inode_number;
        next_inode_number+=1;
        node->purpose = FS_NODE_PROJECT;
        node->project_id = id;

    HASH_ADD(
        inode_index,
        node_table,
        inode_number,
        sizeof(node->inode_number),
        node
    );

        return node;
    }


fs_node *fs_node_get_or_create_drums(music_project_id id){

    fs_node *current;
    fs_node *next;

    HASH_ITER(inode_index, node_table, current, next) {
        if (current->purpose == FS_NODE_DRUMS && current->project_id== id) {
            return current;
        }

    }
    fs_node *node = calloc(1, sizeof(fs_node));

    if (!node) {
        return NULL;
    }

    node->inode_number =  next_inode_number;
    next_inode_number+=1;
    node->purpose = FS_NODE_DRUMS;
    node->project_id = id;

    HASH_ADD(
        inode_index,
        node_table,
        inode_number,
        sizeof(node->inode_number),
        node
    );

    return node;
}


fs_node *fs_node_get_or_create_setting(
    music_project_id id,
    music_field field
) {

    fs_node *current;
    fs_node *next;

    HASH_ITER(inode_index, node_table, current, next) {
        if (current->purpose == FS_NODE_SETTING && current->project_id== id && current->field == field) {
            return current;
        }

    }
    fs_node *node = calloc(1, sizeof(fs_node));

    if (!node) {
        return NULL;
    }

    node->inode_number =  next_inode_number;
    node->field = field;
    next_inode_number+=1;
    node->purpose = FS_NODE_SETTING;
    node->project_id = id;

    HASH_ADD(
        inode_index,
        node_table,
        inode_number,
        sizeof(node->inode_number),
        node
    );

    return node;
}

fs_node *fs_node_get_or_create_melody(music_project_id id){

    fs_node *current;
    fs_node *next;

    HASH_ITER(inode_index, node_table, current, next) {
        if (current->purpose == FS_NODE_MELODY && current->project_id== id) {
            return current;
        }

    }
    fs_node *node = calloc(1, sizeof(fs_node));

    if (!node) {
        return NULL;
    }

    node->inode_number =  next_inode_number;
    next_inode_number+=1;
    node->purpose = FS_NODE_MELODY;
    node->project_id = id;

    HASH_ADD(
        inode_index,
        node_table,
        inode_number,
        sizeof(node->inode_number),
        node
    );

    return node;
}

fs_node *fs_node_get_or_create_effects(music_project_id id){

    fs_node *current;
    fs_node *next;

    HASH_ITER(inode_index, node_table, current, next) {
        if (current->purpose == FS_NODE_EFFECTS && current->project_id== id) {
            return current;
        }

    }
    fs_node *node = calloc(1, sizeof(fs_node));

    if (!node) {
        return NULL;
    }

    node->inode_number =  next_inode_number;
    next_inode_number+=1;
    node->purpose = FS_NODE_EFFECTS;
    node->project_id = id;

    HASH_ADD(
        inode_index,
        node_table,
        inode_number,
        sizeof(node->inode_number),
        node
    );

    return node;
}



