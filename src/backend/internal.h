#ifndef MUSIC_INTERNAL_H
#define MUSIC_INTERNAL_H
#include "music_backend.h"
#include <pthread.h>
#include <stdatomic.h>

typedef struct { float *pcm; size_t frames; } sample_buffer;
typedef struct {
    sample_buffer items[MUSIC_MAX_SAMPLES];
    char names[MUSIC_MAX_SAMPLES][MUSIC_MAX_NAME+1];
    size_t count;
} sample_bank;
music_status sample_bank_load(const char *paths[MUSIC_SAMPLE_COUNT], sample_bank *, char *, size_t);
music_status sample_directory_load(const char *, sample_bank *, char *, size_t);
const sample_buffer *sample_bank_find(const sample_bank *, const char *);
void sample_bank_free(sample_bank *);

typedef struct project {
    music_project_info info;
    music_project_data data;
    music_project_status status;
    int project_sync_warning, export_sync_warning;
    struct project *next;
} project;

static inline void project_sync_result(project *p,int exports,int failed) {
    if(exports) p->export_sync_warning=failed; else p->project_sync_warning=failed;
    p->status.durability_warning=p->project_sync_warning || p->export_sync_warning;
}

struct music_backend {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    pthread_t worker;
    int closing, stop_requested;
    project *projects, *active;
    music_project_data snapshot;
    char *soundfont, *audio_driver, *storage;
    char *samples_dir, *legacy_sample_paths[MUSIC_SAMPLE_COUNT];
    int lock_fd;
    sample_bank samples;
    uint64_t next_id, job_serial;
};

music_status storage_init(music_backend *, const music_backend_options *);
void storage_close(music_backend *);
music_status storage_save(music_backend *, const project *, const music_project_data *, int *committed);
void storage_result_path(music_backend *, const project *, char *, size_t);
int storage_sync_exports(music_backend *);
int wav_data_size(int, uint64_t *);
music_status sample_track_set(music_project_data *, const char *, const char *);
int music_valid_name(const char *);

void model_defaults(music_project_data *);
music_status model_write(music_project_data *, music_field, const void *, size_t,
                         char *error, size_t error_size);
music_status model_read(const music_project_data *, music_field, char **, size_t *);

typedef struct music_engine music_engine;
music_status engine_create(const char *, const sample_bank *, const music_project_data *, music_engine **,
                           char *, size_t);
void engine_destroy(music_engine *);
music_status engine_play(music_engine *, const char *driver,
                        char *error, size_t);
music_status engine_render(music_engine *, float *left, float *right, int frames);
int engine_failed(music_engine *);
uint64_t engine_total_frames(const music_project_data *);

/* Internal event plan uses absolute sample positions; exposed only to tests
 * of the scheduler through actual rendered audio and backend state. */
#endif
