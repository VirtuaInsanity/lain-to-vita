#ifndef LV_SSKN_H
#define LV_SSKN_H
#include <stdint.h>
#include "hub.h"
typedef struct {
    unsigned w, h;
    const unsigned char *rgba;
} SsknArt;
typedef struct {
    unsigned char *storage;
    SsknArt art[22];
    unsigned age, progress_ms, fade_ms, generation;
    int cancel, loading, fading, paused, ready_presented;
    unsigned parts;
    const unsigned char *glyph;
} Sskn;
int sskn_load(Sskn *, const char *);
int polytan_load(Sskn *, const char *, unsigned);
int polytan_draw(Sskn *, uint32_t *, int);
void sskn_close(Sskn *);
enum { SSKN_FADE_MS = 550, SSKN_PROGRESS_MS = 6017 };
int sskn_tick(Sskn *, int);
int sskn_draw(Sskn *, uint32_t *, int);
int sskn_emit_scene(Sskn *, const HubGpuCommands *);
#endif
