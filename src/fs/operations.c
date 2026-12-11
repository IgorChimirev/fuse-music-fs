#include <fuse_lowlevel.h>
#include <errno.h>
#include <stddef.h>
#include "inode/inode.h"
#include "operations.h"
#include <stdlib.h>
#include <string.h>
#include "context/context.h"
#include "context/context.h"
#include <fcntl.h>
#include <stdint.h>

typedef struct fs_write_state {
    music_project_id project_id;
    music_field field;

    char *buffer;
    size_t length;
    size_t capacity;

    int dirty;
} fs_write_state;

typedef struct fs_setting_definition {
    const char *name;
    music_field field;
} fs_setting_definition;

static const fs_setting_definition project_settings[] = {
    {"bpm", MUSIC_BPM},
    {"repeat", MUSIC_REPEAT},
    {"volume", MUSIC_VOLUME},
    {"status", MUSIC_STATUS},
    {"control", MUSIC_CONTROL},
};

static const size_t project_settings_count = sizeof(project_settings) / sizeof(project_settings[0]);

static const fs_setting_definition drums_settings[] = {
    {"kick", MUSIC_KICK},
    {"snare", MUSIC_SNARE},
    {"hihat", MUSIC_HIHAT},
};

static const size_t drums_settings_count = sizeof(drums_settings) / sizeof(drums_settings[0]);

static const fs_setting_definition melody_settings[] = {
    {"instrument", MUSIC_INSTRUMENT},
    {"notes", MUSIC_NOTES},
    {"volume", MUSIC_MELODY_VOLUME},
    {"pan", MUSIC_PAN},
    {"filter", MUSIC_FILTER},
    {"cutoff_hz", MUSIC_CUTOFF_HZ},
};

static const size_t melody_settings_count =
    sizeof(melody_settings) / sizeof(melody_settings[0]);

static const fs_setting_definition effects_settings[] = {
    {"reverb", MUSIC_REVERB},
    {"chorus", MUSIC_CHORUS},
};

static const size_t effects_settings_count =
    sizeof(effects_settings) / sizeof(effects_settings[0]);

static int fs_get_node_attributes(
    context *ctx,
    const fs_node *node,
    struct stat *attributes
) {
    fs_node_fill_stat(node, attributes);

    if (node->purpose == FS_NODE_SETTING && node->field != MUSIC_CONTROL) {
        char *text = NULL;
        size_t size = 0;

        music_status status = music_project_read(
            ctx->backend,
            node->project_id,
            node->field,
            &text,
            &size
        );
        if (status != MUSIC_OK) {
            music_free(text);

            if (status == MUSIC_NO_MEMORY) {
                return ENOMEM;
            }

            if (status == MUSIC_NOT_FOUND) {
                return ENOENT;
            }

            return EIO;
        }

        attributes->st_size = (off_t)size;
        music_free(text);
    }

    return 0;
};

static void fs_getattr(
    fuse_req_t request,
    fuse_ino_t inode_number,
    struct fuse_file_info *file_info
) {
    (void)file_info;

    context *ctx = fuse_req_userdata(request);
    fs_node *n = fs_node_find(inode_number);

    if (n == NULL) {
        fuse_reply_err(request, ENOENT);
        return;
    }
    struct stat attributes;

    int error = fs_get_node_attributes(ctx, n, &attributes);

    if (error != 0) {
        fuse_reply_err(request, error);
        return;
    }

    fuse_reply_attr(request, &attributes, 0.0);

}


static void fs_readdir(
    fuse_req_t request,
    fuse_ino_t inode_number,
    size_t size,
    off_t offset,
    struct fuse_file_info *file_info
) {
    (void) file_info;
    fs_node *n = fs_node_find(inode_number);


    if (n == NULL) {
        fuse_reply_err(request, ENOENT);
        return;
    }

    if (n->purpose != FS_NODE_ROOT &&
    n->purpose != FS_NODE_PROJECT
    && n->purpose != FS_NODE_DRUMS
    && n->purpose != FS_NODE_MELODY
    && n->purpose != FS_NODE_EFFECTS) {
        fuse_reply_err(request, ENOTDIR);
        return;
    }

    music_project_info *projects = NULL;
    size_t count = 0;


    if (n->purpose == FS_NODE_ROOT) {
        context *ctx = fuse_req_userdata(request);

        music_status status = music_project_list(
            ctx->backend,
            &projects,
            &count
        );

        if (status != MUSIC_OK) {
            if (status == MUSIC_NO_MEMORY) {
                fuse_reply_err(request, ENOMEM);
            } else {
                fuse_reply_err(request, EIO);
            }
            return;
        }
    }


    size_t entry_count = count + 2;

    if (n->purpose == FS_NODE_PROJECT) {
        entry_count = project_settings_count + 5;
    } else if (n->purpose == FS_NODE_DRUMS) {
        entry_count = drums_settings_count + 2;
    } else if (n->purpose == FS_NODE_MELODY) {
        entry_count = melody_settings_count + 2;
    } else if (n->purpose == FS_NODE_EFFECTS) {
        entry_count = effects_settings_count + 2;
    }


    if (offset < 0 || (size_t)offset > entry_count) {
        music_free(projects);
        fuse_reply_err(request, EINVAL);
        return;
    }

    if ((size_t)offset == entry_count || size == 0) {
        music_free(projects);
        fuse_reply_buf(request, NULL, 0);
        return;
    }

    char *buffer = malloc(size);

    if (buffer == NULL) {
        music_free(projects);
        fuse_reply_err(request, ENOMEM);
        return;
    }


    size_t used = 0;

    for (off_t index = offset; (size_t)index < entry_count; index++) {
        const char *entry_name;
        fs_node *entry_node;

        if (index == 0) {

            entry_name = ".";
            entry_node = n;

        } else if (index == 1){

            entry_name = "..";
            if (n->purpose == FS_NODE_DRUMS || n->purpose == FS_NODE_MELODY || n->purpose == FS_NODE_EFFECTS) {
                entry_node = fs_node_get_or_create_project(n->project_id);
            } else {
                entry_node = fs_node_find(FUSE_ROOT_ID);
            }

        } else if (n->purpose == FS_NODE_PROJECT) {
            size_t setting_index = (size_t)index - 2;

            if (setting_index < project_settings_count) {
                entry_name = project_settings[setting_index].name;

                entry_node = fs_node_get_or_create_setting(
                    n->project_id,
                    project_settings[setting_index].field
                );
            }
            else if (setting_index == project_settings_count) {
                entry_name = "drums";
                entry_node = fs_node_get_or_create_drums(n->project_id);
            } else if (setting_index == project_settings_count + 1) {
                entry_name = "melody";
                entry_node = fs_node_get_or_create_melody(n->project_id);
            } else {
                entry_name = "effects";
                entry_node = fs_node_get_or_create_effects(n->project_id);
            }
        }
        else if (n->purpose == FS_NODE_DRUMS) {
            size_t setting_index = (size_t)index - 2;

            entry_name = drums_settings[setting_index].name;

            entry_node = fs_node_get_or_create_setting(
                n->project_id,
                drums_settings[setting_index].field
            );
        } else if (n->purpose == FS_NODE_MELODY) {
            size_t setting_index = (size_t)index - 2;

            entry_name = melody_settings[setting_index].name;

            entry_node = fs_node_get_or_create_setting(
                n->project_id,
                melody_settings[setting_index].field
            );
        } else if (n->purpose == FS_NODE_EFFECTS) {
            size_t setting_index = (size_t)index - 2;

            entry_name = effects_settings[setting_index].name;

            entry_node = fs_node_get_or_create_setting(
                n->project_id,
                effects_settings[setting_index].field
            );
        }
        else {
            size_t project_index = (size_t)index - 2;
            entry_name = projects[project_index].name;
            entry_node = fs_node_get_or_create_project(projects[project_index].id);

        }
        if (entry_node == NULL) {
            free(buffer);
            music_free(projects);
            fuse_reply_err(request, ENOMEM);
            return;
        }

        struct stat attributes;
        fs_node_fill_stat(entry_node, &attributes);

        size_t entry_size = fuse_add_direntry(
            request,
            buffer + used,
            size - used,
            entry_name,
            &attributes,
            index+1);

        if (entry_size > size - used) {
            break;
        }

        used += entry_size;
    }

    music_free(projects);

    if (used == 0) {
        fuse_reply_err(request, EINVAL);
    } else {
        fuse_reply_buf(request, buffer, used);
    }
    free(buffer);

}

static void fs_lookup(
    fuse_req_t request,
    fuse_ino_t parent_inode,
    const char *name
) {

    fs_node *parent = fs_node_find(parent_inode);
    context *ctx = fuse_req_userdata(request);

    if (parent == NULL) {
        fuse_reply_err(request, ENOENT);
        return;
    }

    if (parent->purpose == FS_NODE_PROJECT || parent->purpose == FS_NODE_DRUMS
        || parent->purpose == FS_NODE_MELODY || parent->purpose == FS_NODE_EFFECTS) {
        if (parent->purpose == FS_NODE_PROJECT && strcmp(name, "drums") == 0) {
            fs_node *node = fs_node_get_or_create_drums(parent->project_id);

            if (node == NULL) {
                fuse_reply_err(request, ENOMEM);
                return;
            }

            struct fuse_entry_param entry = {0};
            entry.ino = node->inode_number;

            int error = fs_get_node_attributes(ctx, node, &entry.attr);

            if (error != 0) {
                fuse_reply_err(request, error);
                return;
            }

            fuse_reply_entry(request, &entry);
            return;
        }

        if (parent->purpose == FS_NODE_PROJECT && strcmp(name, "melody") == 0) {
            fs_node *node = fs_node_get_or_create_melody(parent->project_id);

            if (node == NULL) {
                fuse_reply_err(request, ENOMEM);
                return;
            }

            struct fuse_entry_param entry = {0};
            entry.ino = node->inode_number;

            int error = fs_get_node_attributes(ctx, node, &entry.attr);

            if (error != 0) {
                fuse_reply_err(request, error);
                return;
            }

            fuse_reply_entry(request, &entry);
            return;
        }

        if (parent->purpose == FS_NODE_PROJECT && strcmp(name, "effects") == 0) {
            fs_node *node = fs_node_get_or_create_effects(parent->project_id);

            if (node == NULL) {
                fuse_reply_err(request, ENOMEM);
                return;
            }

            struct fuse_entry_param entry = {0};
            entry.ino = node->inode_number;

            int error = fs_get_node_attributes(ctx, node, &entry.attr);

            if (error != 0) {
                fuse_reply_err(request, error);
                return;
            }

            fuse_reply_entry(request, &entry);
            return;
        }

        const fs_setting_definition *settings;
        size_t settings_count;

        if (parent->purpose == FS_NODE_PROJECT) {
            settings = project_settings;
            settings_count = project_settings_count;
        } else if (parent->purpose == FS_NODE_DRUMS) {
            settings = drums_settings;
            settings_count = drums_settings_count;
        }
        else if (parent->purpose == FS_NODE_EFFECTS) {
            settings = effects_settings;
            settings_count = effects_settings_count;
        }else {
            settings = melody_settings;
            settings_count = melody_settings_count;
        }

        for (size_t i = 0; i < settings_count; ++i) {
            if (strcmp(name, settings[i].name) != 0) {
                continue;
            }

            fs_node *node = fs_node_get_or_create_setting(
                parent->project_id,
                settings[i].field
            );

            if (node == NULL) {
                fuse_reply_err(request, ENOMEM);
                return;
            }

            struct fuse_entry_param entry = {0};
            entry.ino = node->inode_number;

            int error = fs_get_node_attributes(ctx, node, &entry.attr);

            if (error != 0) {
                fuse_reply_err(request, error);
                return;
            }

            fuse_reply_entry(request, &entry);
            return;
        }

        fuse_reply_err(request, ENOENT);
        return;
    }

    if (parent->purpose != FS_NODE_ROOT) {
        fuse_reply_err(request, ENOTDIR);
        return;
    }

    music_project_info *projects = NULL;
    size_t count = 0;

    music_status status = music_project_list(ctx->backend, &projects, &count);


    if (status != MUSIC_OK) {
        if (status == MUSIC_NO_MEMORY){
            fuse_reply_err(request, ENOMEM);
            return;
    }
        fuse_reply_err(request, EIO);
        return;
    }


    for (size_t i = 0; i < count; i ++) {

        if (strcmp(name, projects[i].name) == 0) {
            fs_node *node = fs_node_get_or_create_project(projects[i].id);
            music_free(projects);

            if (node == NULL) {
                fuse_reply_err(request, ENOMEM);
                return;
            }

            struct fuse_entry_param entry = {0};
            entry.ino = node->inode_number;

            int error = fs_get_node_attributes(ctx, node, &entry.attr);

            if (error != 0) {
                fuse_reply_err(request, error);
                return;
            }

            fuse_reply_entry(request, &entry);
            return;

        }
    }

    music_free(projects);
    fuse_reply_err(request, ENOENT);

}

static void fs_read(
    fuse_req_t request,
    fuse_ino_t inode_number,
    size_t size,
    off_t offset,
    struct fuse_file_info *file_info
) {
    fs_node *n = fs_node_find(inode_number);
    if (n == NULL) {
        fuse_reply_err(request, ENOENT);
        return;
    }

    if (n->purpose == FS_NODE_ROOT || n->purpose == FS_NODE_PROJECT
        || n->purpose == FS_NODE_DRUMS || n->purpose == FS_NODE_MELODY
        || n->purpose == FS_NODE_EFFECTS) {
        fuse_reply_err(request, EISDIR);
        return;
    }

    if (n->purpose == FS_NODE_SETTING &&
    n->field == MUSIC_CONTROL) {
        fuse_reply_err(request, EACCES);
        return;
    }

    if (offset < 0 ) {
        fuse_reply_err(request, EINVAL);
        return;
    }

    if (size == 0) {
        fuse_reply_buf(request, NULL, 0);
        return;
    }

    if (n->purpose == FS_NODE_SETTING) {

        if (file_info != NULL && file_info->fh != 0) {
            fs_write_state *state =
                (fs_write_state *)(uintptr_t)file_info->fh;

            if (state->dirty != 0) {
                size_t start = (size_t)offset;

                if (start >= state->length) {
                    fuse_reply_buf(request, NULL, 0);
                    return;
                }

                size_t bytes_to_send = state->length - start;

                if (bytes_to_send > size) {
                    bytes_to_send = size;
                }

                fuse_reply_buf(
                    request,
                    state->buffer + start,
                    bytes_to_send
                );
                return;
            }
        }

        context *ctx = fuse_req_userdata(request);
        char *text = NULL;
        size_t text_size = 0;
        music_status status = music_project_read(
            ctx->backend,
            n->project_id,
            n->field,
            &text,
            &text_size
        );
        if (status != MUSIC_OK) {
            music_free(text);

            if (status == MUSIC_NO_MEMORY) {
                fuse_reply_err(request, ENOMEM);
                return;
            }

            if (status == MUSIC_NOT_FOUND) {
                fuse_reply_err(request, ENOENT);
                return;
            }
            fuse_reply_err(request, EIO);
            return;
        }

        if ((size_t)offset >= text_size) {
            fuse_reply_buf(request, NULL, 0);
            music_free(text);
            return;
        }

        size_t bytes_to_send = text_size - (size_t)offset;

        if (bytes_to_send > size) {
            bytes_to_send = size;
        }

        fuse_reply_buf(request, &text[offset], bytes_to_send);
        music_free(text);
    }


}

void fs_open(fuse_req_t request,fuse_ino_t inode_number, struct fuse_file_info *file_info) {
    int mode = file_info->flags & O_ACCMODE;
    fs_node *n = fs_node_find(inode_number);
    if (n == NULL) {
        fuse_reply_err(request, ENOENT);
        return;
    }
    if (n->purpose == FS_NODE_ROOT || n->purpose == FS_NODE_PROJECT
        || n->purpose == FS_NODE_DRUMS || n->purpose == FS_NODE_MELODY
        ||  n->purpose == FS_NODE_EFFECTS) {
        fuse_reply_err(request, EISDIR);
        return;
    }

    if (n->purpose == FS_NODE_SETTING &&
    n->field == MUSIC_STATUS &&
    (mode != O_RDONLY ||
     (file_info->flags & O_TRUNC) != 0)) {
        fuse_reply_err(request, EACCES);
        return;
     }

    if (n->purpose == FS_NODE_SETTING &&
    n->field == MUSIC_CONTROL &&
    mode != O_WRONLY) {
        fuse_reply_err(request, EACCES);
        return;
    }

    if (mode == O_RDONLY) {
        file_info->fh = 0;
    } else if (mode == O_WRONLY || mode == O_RDWR) {
        if (n->purpose != FS_NODE_SETTING) {
            fuse_reply_err(request, EINVAL);
            return;
        }

        fs_write_state *state = calloc(1, sizeof(*state));

        if (state == NULL) {
            fuse_reply_err(request, ENOMEM);
            return;
        }

        state->project_id = n->project_id;
        state->field = n->field;

        file_info->fh = (uint64_t)(uintptr_t)state;
    } else {
        fuse_reply_err(request, EINVAL);
        return;
    }

    file_info->direct_io = 1;

    fuse_reply_open(request, file_info);
}

void fs_release(fuse_req_t request,fuse_ino_t  inode_number, struct fuse_file_info *file_info) {

    (void)inode_number;
    if (file_info->fh!=0) {
        fs_write_state *state = (fs_write_state *)(uintptr_t)file_info->fh;
        free(state->buffer);
        free(state);

    }

    fuse_reply_err(request, 0);
}

static void fs_write(
    fuse_req_t request,
    fuse_ino_t inode_number,
    const char *buffer,
    size_t size,
    off_t offset,
    struct fuse_file_info *file_info
) {
    (void)inode_number;

    if (file_info->fh == 0) {
        fuse_reply_err(request, EBADF);
        return;
    }


    if (offset < 0 ) {
        fuse_reply_err(request, EINVAL);
        return;
    }

    if (size == 0) {
        fuse_reply_write(request, 0);
        return;
    }

    fs_write_state *state = (fs_write_state *)(uintptr_t)file_info->fh;

    if (size > SIZE_MAX - offset) {// помещается ли в size_t
        fuse_reply_err(request, EFBIG);
        return;
    }

    size_t required = size + offset;

    if (required > state->capacity) {
        char *new_buffer = realloc(state->buffer, required);
        if (new_buffer == NULL) {
            fuse_reply_err(request, ENOMEM);
            return;
        }
        state->buffer = new_buffer;
        state->capacity = required;
    }

    if ((size_t)offset > state->length) {
        memset(state->buffer + state->length, 0, (size_t)offset - state->length);
    }

    memcpy(state->buffer + offset, buffer, size);

    if (state->length < required) {
        state->length = required;
    }

    state->dirty = 1;

    fuse_reply_write(request, size);
}

void fs_flush(fuse_req_t request, fuse_ino_t inode_number, struct fuse_file_info *file_info) {

    (void) inode_number;
    context *ctx = fuse_req_userdata(request);

    if (file_info->fh == 0) {
        fuse_reply_err(request, 0);
        return;
    }

    fs_write_state *state = (fs_write_state *)(uintptr_t)file_info->fh;

    if (state->dirty == 0) {
        fuse_reply_err(request, 0);
        return;
    }

    music_status status = music_project_write(ctx->backend, state->project_id, state->field, state->buffer, state->length);

    if (status != MUSIC_OK) {
        if (status == MUSIC_NO_MEMORY) {
            fuse_reply_err(request, ENOMEM);
            return;
        }

        if (status == MUSIC_NOT_FOUND) {
            fuse_reply_err(request, ENOENT);
            return;
        }

        if (status == MUSIC_INVALID) {
            fuse_reply_err(request, EINVAL);
            return;
        }

        if (status == MUSIC_BUSY) {
            fuse_reply_err(request, EBUSY);
            return;
        }

        fuse_reply_err(request, EIO);
        return;
    }
    state->dirty = 0;
    fuse_reply_err(request, 0);
}

static void fs_setattr(
    fuse_req_t request,
    fuse_ino_t inode_number,
    struct stat *attributes,
    int to_set,
    struct fuse_file_info *file_info
) {
    fs_node *n = fs_node_find(inode_number);

    if (n == NULL) {
        fuse_reply_err(request, ENOENT);
        return;
    }

    if (n->purpose != FS_NODE_SETTING) {
        fuse_reply_err(request, EISDIR);
        return;
    }

    if (n->field == MUSIC_STATUS) {
        fuse_reply_err(request, EACCES);
        return;
    }

    if (!(to_set & FUSE_SET_ATTR_SIZE)) {
        fuse_reply_err(request, EOPNOTSUPP);
        return;
    }

    if (attributes->st_size != 0) {
        fuse_reply_err(request, EINVAL);
        return;
    }

    if (file_info != NULL && file_info->fh != 0) {
        fs_write_state *state =
            (fs_write_state *)(uintptr_t)file_info->fh;

        state->length = 0;
        state->dirty = 0;
    }

    struct stat result;
    fs_node_fill_stat(n, &result);
    result.st_size = 0;

    fuse_reply_attr(request, &result, 0.0);
}

static void fs_mkdir(
    fuse_req_t request,
    fuse_ino_t parent_inode,
    const char *name,
    mode_t mode
) {
    (void)mode;

    fs_node *parent = fs_node_find(parent_inode);

    if (parent == NULL) {
        fuse_reply_err(request, ENOENT);
        return;
    }

    if (parent->purpose != FS_NODE_ROOT) {
        int error = EPERM;

        if (parent->purpose == FS_NODE_SETTING) {
            error = ENOTDIR;
        }

        fuse_reply_err(request, error);
        return;
    }

    context *ctx = fuse_req_userdata(request);
    music_project_id project_id = 0;

    music_status status = music_project_create(
        ctx->backend,
        name,
        &project_id
    );

    if (status != MUSIC_OK) {
        int error;

        switch (status) {
            case MUSIC_EXISTS:
                error = EEXIST;
                break;

            case MUSIC_INVALID:
                error = EINVAL;
                break;

            case MUSIC_NO_MEMORY:
                error = ENOMEM;
                break;

            case MUSIC_BUSY:
                error = EBUSY;
                break;

            default:
                error = EIO;
                break;
        }

        fuse_reply_err(request, error);
        return;
    }

    fs_node *node = fs_node_get_or_create_project(project_id);

    if (node == NULL) {
        fuse_reply_err(request, ENOMEM);
        return;
    }

    struct fuse_entry_param entry = {0};
    entry.ino = node->inode_number;
    fs_node_fill_stat(node, &entry.attr);

    fuse_reply_entry(request, &entry);
}

const struct fuse_lowlevel_ops musicfs_ops = {
    .getattr = fs_getattr,
    .readdir = fs_readdir,
    .lookup = fs_lookup,
    .read = fs_read,
    .open = fs_open,
    .release = fs_release,
    .write = fs_write,
    .flush = fs_flush,
    .setattr = fs_setattr,
    .mkdir  = fs_mkdir,
};

