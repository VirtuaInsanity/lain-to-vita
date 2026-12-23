#ifndef LVA_SOUND_H
#define LVA_SOUND_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef struct {
    unsigned rate, channels;
    uint32_t frames;
} SoundInfo;
/* Reads a little-endian RIFF/WAVE header, leaves file at PCM bytes on success. */
bool sound_wave(FILE *file, SoundInfo *info);
/* Stateful bounded WAV/FLAC PCM16 reader. Return 1 valid, 0 absent, -1 invalid.
   Exact requested file first; only missing .wav permits adjacent .flac.
   A corrupt candidate never falls back to another file. */
typedef struct {
    FILE *file;
    void *flac;
    SoundInfo info;
    long data_offset;
    uint32_t position;
} SoundReader;
int sound_reader_open(SoundReader *, const char *);
void sound_reader_close(SoundReader *);
unsigned sound_reader_read(SoundReader *, int16_t *, unsigned);
bool sound_reader_seek(SoundReader *, uint32_t);
unsigned sound_reader_fill(SoundReader *, bool, int16_t *, unsigned);
int sound_read_info(const char *, SoundInfo *);
/* Single-caller API (main thread); false means silent fallback. */
bool sound_start(const char *path);
bool sound_effect_start(const char *path);
void sound_stop(void);
void sound_pause(bool pause);
unsigned sound_pcm_fill(FILE *, long, size_t, uint32_t, uint32_t *, bool, unsigned char *,
                        unsigned);
bool sound_theme_start(const char *path); /* isolated looping background */
void sound_theme_stop(void);
void sound_theme_pause(bool pause);
int sound_theme_state(void); /* 0 stopped, 1 playing, 2 paused; host verifies lifecycle only */
/* Nonblocking per-stream diagnostics. submitted counts genuine PCM frames
   accepted by the output port, not hardware playback position. */
typedef struct {
    int active, paused, failed;
    unsigned underruns, submitted_frames, queued_blocks, highwater_blocks;
    unsigned output_calls, output_max_us, last_output_us, late_outputs;
    unsigned rest_min, rest_max, rest_errors; /* UINT32_MAX means no successful RestSample yet */
    int last_output_error, configured_frames, configured_rate, configured_mode;
    /* Device clock estimates exclude cold-start silence and final zero pad.
       started is true only after first real PCM submission succeeds. */
    int started;
    unsigned played_frames, prime_frames, startup_delay_us, first_output_us;
} SoundStats;
void sound_stats(bool background, SoundStats *);
/* Last start failure for one stream, not overwritten by stop or the
   other stream's restart. stage/hex platform error/rate/channels/codec. */
void sound_last_error(bool background, char *out, size_t cap);
void sound_shutdown(void);
#endif
