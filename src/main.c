#include <stdio.h>
#include <stdlib.h>
#include <fuse_lowlevel.h>
#include "music_backend.h"
#include "fs/context/context.h"
#include "fs/inode/inode.h"
#include "fs/operations.h"

int main(int argc, char *argv[]){
    struct fuse_args args = FUSE_ARGS_INIT(argc, argv);
    struct fuse_cmdline_opts opts = {0};
    music_backend *backend;
    context ctx = {0};

    if(fuse_parse_cmdline(&args, &opts) != 0){
        fuse_opt_free_args(&args);
        return 1;
    }

    if (!opts.mountpoint) {
        fprintf(stderr, "no mountpoint\n");
        fuse_opt_free_args(&args);
        return 1;
    }

    music_backend_options backend_options = {
        .soundfont = "/usr/share/sounds/sf2/FluidR3_GM.sf2",
        .samples_dir = "/home/igor/fuse-lab/assets/samples"
    };


    music_status status = music_backend_create(&backend_options, &backend);

    if (status != MUSIC_OK) {
        free(opts.mountpoint);
        fuse_opt_free_args(&args);
        return 1;
    }

    ctx.backend = backend;

    if (fs_nodes_init()) {

        fprintf(stderr, "inode init failed\n");
        music_backend_destroy(ctx.backend);
        free(opts.mountpoint);
        fuse_opt_free_args(&args);
        return 1;
    }

    struct fuse_session *session = fuse_session_new(
    &args,
    &musicfs_ops,
    sizeof(musicfs_ops),
    &ctx
    );

    if (session == NULL) {
        fprintf(stderr, "fuse session creation failed\n");

        fs_nodes_destroy();
        music_backend_destroy(ctx.backend);
        free(opts.mountpoint);
        fuse_opt_free_args(&args);
        return 1;
    }


    if (fuse_set_signal_handlers(session) != 0) {
        fprintf(stderr, "signal handlers setup failed\n");

        fuse_session_destroy(session);
        fs_nodes_destroy();
        music_backend_destroy(ctx.backend);
        free(opts.mountpoint);
        fuse_opt_free_args(&args);
        return 1;
    }

    if (fuse_session_mount(session, opts.mountpoint) != 0) {
        fprintf(stderr, "mount failed\n");

        fuse_remove_signal_handlers(session);
        fuse_session_destroy(session);
        fs_nodes_destroy();
        music_backend_destroy(ctx.backend);
        free(opts.mountpoint);
        fuse_opt_free_args(&args);
        return 1;
    }

    printf("Mounted at: %s\n", opts.mountpoint);

    fuse_session_loop(session);

    fuse_session_unmount(session);
    fuse_remove_signal_handlers(session);
    fuse_session_destroy(session);

    fs_nodes_destroy();
    music_backend_destroy(ctx.backend);
    free(opts.mountpoint);
    fuse_opt_free_args(&args);

    return 0;
}