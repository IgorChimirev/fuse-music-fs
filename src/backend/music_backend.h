#ifndef MUSIC_BACKEND_H
#define MUSIC_BACKEND_H

/* Public C11 interface. No FUSE, FluidSynth or libsndfile types escape here. */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MUSIC_STEPS 16
#define MUSIC_MAX_NOTES 1024
#define MUSIC_MAX_NAME 127
#define MUSIC_MAX_INPUT (1024u * 1024u)
#define MUSIC_SAMPLE_RATE 44100
#define MUSIC_SAMPLE_COUNT 2 /* Legacy dog/fart aliases. */
#define MUSIC_MAX_SAMPLES 64

typedef struct music_backend music_backend;
typedef uint64_t music_project_id;

typedef enum {
    MUSIC_OK = 0, MUSIC_INVALID, MUSIC_NOT_FOUND, MUSIC_EXISTS,
    MUSIC_BUSY, MUSIC_NO_MEMORY, MUSIC_IO, MUSIC_AUDIO, MUSIC_CLOSED
} music_status;

typedef enum { MUSIC_PIANO, MUSIC_GUITAR, MUSIC_BASS, MUSIC_SYNTH } music_instrument;
typedef enum { MUSIC_FILTER_OFF, MUSIC_FILTER_LOWPASS } music_filter;
typedef enum { MUSIC_STOPPED, MUSIC_PLAYING, MUSIC_EXPORTING } music_state;
typedef enum { MUSIC_EXPORT_NONE, MUSIC_EXPORT_READY, MUSIC_EXPORT_STALE } music_export_state;

/* Backend fields, not filesystem paths. An eventual FUSE adapter maps paths. */
typedef enum {
    MUSIC_BPM, MUSIC_REPEAT, MUSIC_VOLUME,
    MUSIC_KICK, MUSIC_SNARE, MUSIC_HIHAT,
    MUSIC_INSTRUMENT, MUSIC_NOTES, MUSIC_MELODY_VOLUME, MUSIC_PAN,
    MUSIC_FILTER, MUSIC_CUTOFF_HZ, MUSIC_REVERB, MUSIC_CHORUS,
    MUSIC_CONTROL, MUSIC_STATUS,
    MUSIC_DOG, MUSIC_FART
} music_field;

typedef struct { int start, midi, duration; } music_note;

typedef struct {
    char name[MUSIC_MAX_NAME + 1];
    char pattern[MUSIC_STEPS + 1];
} music_sample_track;
typedef struct {
    char name[MUSIC_MAX_NAME + 1];
    double duration_seconds;
    int available; /* 0 for a saved track whose WAV is currently missing. */
} music_sample_info;

/* A self-contained copy, safe to keep after the call and edit locally. */
typedef struct {
    int bpm, repeat, volume;
    char drums[3][MUSIC_STEPS + 1];
    music_instrument instrument;
    music_note notes[MUSIC_MAX_NOTES];
    size_t note_count;
    int melody_volume, pan;
    music_filter filter;
    int cutoff_hz, reverb, chorus;
    uint64_t revision;
    char samples[MUSIC_SAMPLE_COUNT][MUSIC_STEPS + 1]; /* Compatibility mirrors: dog, fart. */
    music_sample_track sample_tracks[MUSIC_MAX_SAMPLES];
    size_t sample_track_count;
} music_project_data;

typedef struct {
    music_project_id id;
    char name[MUSIC_MAX_NAME + 1];
} music_project_info;

typedef struct {
    music_state state;
    music_export_state export_state;
    int changes_pending;
    int durability_warning;        /* New file published, but directory fsync failed. */
    uint64_t revision, playing_revision, exported_revision;
    int bpm;                      /* Current editable settings. */
    music_instrument instrument;
    double duration_seconds;      /* Duration of the last successful export. */
    double progress;              /* Export progress in [0, 1]. */
    music_status last_error;
    char diagnostic[256];
} music_project_status;

typedef struct {
    const char *soundfont;         /* Required GM .sf2, copied by create. */
    const char *storage_parent;    /* Deprecated alias for data_dir; persistent, no random subdir. */
    const char *audio_driver;      /* NULL -> pulseaudio on Linux. */
    const char *dog_sample;        /* Optional WAV PCM16, 44100 Hz, mono/stereo. */
    const char *fart_sample;       /* Decoded/copied at create; max 10 s each. */
    const char *data_dir;          /* NULL -> $XDG_DATA_HOME/musicfs or $HOME/.local/share/musicfs. */
    const char *samples_dir;       /* Scan top-level WAVs; incompatible with legacy explicit paths. */
} music_backend_options;

/* create validates the SoundFont and all five required GM presets.
 * destroy stops playback, cancels any export, joins the worker and preserves
 * saved projects and exports. Independently opened result fds survive.
 * Successful complete changes are autosaved atomically. rename is the commit
 * point: directory fsync failure afterward returns OK with durability_warning.
 * JSON and WAV synchronization warnings are tracked independently.
 * Up to 1024 projects and 64 named tracks/project; data_dir has one writer.
 * All calls are thread-safe; callers must finish calls before destroy, and
 * must not start new calls once destroy begins. */
music_status music_backend_create(const music_backend_options *, music_backend **out);
void music_backend_destroy(music_backend *);
const char *music_status_string(music_status);

music_status music_project_create(music_backend *, const char *name, music_project_id *out);
music_status music_project_list(music_backend *, music_project_info **out, size_t *count);
void music_free(void *);          /* Free lists and text returned by this API. */
music_status music_project_get(music_backend *, music_project_id, music_project_data *out);

/* Writes accept a COMPLETE value, including an optional trailing newline.
 * FUSE must collect fragmented writes before calling this method once per
 * committed value. Invalid input never changes the existing value. Binary
 * NULs, excess input, unknown fields and out-of-range values are rejected.
 * Empty notes clears the track; drum/sample patterns contain exactly 16 x/.
 * MUSIC_DOG and MUSIC_FART each trigger the corresponding sample at x steps.
 * Samples retain their native speed and may overlap within/across bars.
 * notes: "start C#4 duration\n", C0..B8; same-pitch overlaps forbidden.
 * read returns malloc-owned UTF-8 text and length, excluding its trailing NUL.
 * CONTROL accepts play/stop/export; it cannot be read. STATUS is read-only. */
music_status music_project_write(music_backend *, music_project_id, music_field,
                                 const void *data, size_t size);
music_status music_project_read(music_backend *, music_project_id, music_field,
                                char **text, size_t *size);
music_status music_project_get_status(music_backend *, music_project_id,
                                     music_project_status *out);

/* One active project per backend. play returns after asynchronous acceptance;
 * initialization/device errors are published in status. The driver must
 * support new_fluid_audio_driver2 (e.g. pulseaudio, alsa; not file). Playback uses an
 * immutable snapshot and loops until stop. Repeated play/stop is idempotent.
 * export accepts only when stopped and runs in the worker. All writes and
 * play are BUSY during export. Stop during export returns BUSY.
 * A failed export preserves the previous result. Active sample tracks without
 * a configured WAV report MUSIC_NOT_FOUND asynchronously in status.
 * Master volume applies to samples; melody settings/FluidSynth FX do not. */
music_status music_project_play(music_backend *, music_project_id);
music_status music_project_stop(music_backend *, music_project_id);
music_status music_project_export(music_backend *, music_project_id);

/* Open the published WAV for pread/fstat. Caller owns fd and must close it.
 * No file exists before the first successful export. Atomic publication means
 * readers already holding a previous fd keep a consistent previous version. */
music_status music_project_open_result(music_backend *, music_project_id,
                                      int *fd, uint64_t *size);

/* Names are WAV basenames without extension; results are owned copies.
 * refresh is explicit and allowed only while stopped. It atomically replaces
 * the catalog; projects keep patterns for missing WAVs. No callback does I/O.
 * Generic writes accept registered names or existing saved tracks, 16 x/.
 * Missing active WAVs fail play/export with MUSIC_NOT_FOUND in status. */
music_status music_samples_refresh(music_backend *);
music_status music_samples_list(music_backend *, music_sample_info **, size_t *);
music_status music_project_sample_list(music_backend *, music_project_id, music_sample_info **, size_t *);
music_status music_project_sample_write(music_backend *, music_project_id, const char *, const void *, size_t);
music_status music_project_sample_read(music_backend *, music_project_id, const char *, char **, size_t *);

#ifdef __cplusplus
}
#endif
#endif
