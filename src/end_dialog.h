#ifndef LV_END_DIALOG_H
#define LV_END_DIALOG_H
#include <stdint.h>
#include "engine.h"
#include "hub.h"
typedef struct {
    unsigned w, h;
    const unsigned char *rgba;
} EndArt;
typedef struct EndArtCache EndArtCache;
typedef struct {
    unsigned char *storage, *mouth;
    EndArtCache *cache;
    EndArt art[70];
    unsigned ms, outro, ready, mouth_count, prng, prompt_frame, flash_remaining, flash_brightness;
    unsigned gpu_generation; /* source texture lifetime, preserves cache on pointer reuse */
    unsigned
        first_phrase_ms; /* exact first PCM segment from validated dynamic bank; zero for legacy metadata */
    int paused, presented, selection, audible;
} EndDialog;
/* 0 missing, -1 malformed, 1 ready. Exact locally imported name voice required. */
int end_dialog_load(EndDialog *, const char *, const unsigned char *, unsigned);
void end_dialog_close(EndDialog *);
int end_dialog_tick(EndDialog *, int);     /* -1 incomplete audio, 0 running or prompt */
int end_dialog_key(EndDialog *, enum Key); // 0 waiting, 1 End, 2 Continue
int end_dialog_draw(EndDialog *, uint32_t *, int);
int end_dialog_frame(const EndDialog *);
/* Original LVD1 frames are read on demand, static art remains resident. */
const EndArt *end_dialog_art_at(EndDialog *, unsigned index);
unsigned end_dialog_cache_bytes(const EndDialog *);
typedef int (*EndAddTri)(void *, const HubArt *, const HubGpuVertex[3], float);
/* Captures original scene geometry, textures and alpha; no CPU framebuffer. */
int end_dialog_emit_gpu(EndDialog *, int tak, const HubGpuCommands *, EndAddTri);
typedef struct {
    EndDialog rig;
    char path[608];
    unsigned audio_ms;
    int started;
} TakScene;
int tak_load(TakScene *, const char *, const char *);
void tak_close(TakScene *);
int tak_tick(TakScene *, int); // -1 read failure, 0 running, 1 shown complete
void tak_key(TakScene *);
int tak_draw(TakScene *, uint32_t *, int);
#endif
