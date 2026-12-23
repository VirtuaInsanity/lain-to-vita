#ifndef LV_MOTION_H
#define LV_MOTION_H
#include <stdint.h>
typedef struct {
    unsigned id, x, y, w, h;
    const unsigned char *rgba;
    unsigned token;
} MotionFrame;
typedef struct MotionCache MotionCache;
typedef struct {
    unsigned char *storage; /* reusable current RGBA frame */
    MotionCache *cache;
    MotionFrame frames[192];
    uint16_t sequence[4][74];
    unsigned count[4], frame_count, kind, ms;
    unsigned nav_half; /* remaining 0.5ms of original source clock */
    int active, paused;
} Motion;
int motion_load(Motion *, const char *);
int motion_load_idle(Motion *, const char *, unsigned);
int motion_load_selection(Motion *, const char *, unsigned);
void motion_close(Motion *);
void motion_start(Motion *, unsigned kind);
void motion_tick(Motion *, int);
/* Navigation runs at 1.5x while retaining the original source-frame clock. */
void motion_tick_navigation(Motion *, int);
float motion_navigation_fraction(const Motion *);
const MotionFrame *motion_visual_frame(const Motion *, float *, float *);
/* RGBA valid until next frame request on this Motion or close. */
const MotionFrame *motion_frame_at(const Motion *, unsigned index);
const MotionFrame *motion_frame(const Motion *);
unsigned motion_cache_bytes(const Motion *);
#endif
