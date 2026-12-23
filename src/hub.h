#ifndef LV_HUB_H
#define LV_HUB_H
#include "render.h"
#include "motion.h"
typedef struct {
    unsigned w, h;
    const unsigned char *rgba;
} HubArt;
/* Backend borrows RGBA only during callbacks; dynamic frames can reuse
   addresses and must be uploaded before motion advances. Positions are
   logical screen pixels, and d is original positive camera depth. */
typedef struct {
    float x, y, d, u, v;
} HubGpuVertex;
typedef struct {
    void *ctx;
    int (*tri)(void *, const HubArt *, const HubGpuVertex[3], float, float, int, int, int);
    int (*line)(void *, const HubGpuVertex *, const HubGpuVertex *, uint32_t);
    /* Optional native-pixel UI pass after scene geometry; depth disabled. */
    int (*native_tri)(void *, const HubArt *, const HubGpuVertex[3]);
} HubGpuCommands;
typedef struct Hub {
    unsigned char *storage;
    unsigned char *medium_readable; /* original medium glyph atlas, luminance-only lift */
    Motion movement, idle_motion, selection;
    HubArt sprites[71];
    uint16_t glyph[2][95][5];
    const unsigned char *titles;
    float crystal[12][3];
    uint16_t indices[12];
    uint32_t intro_ms;
    int intro, paused;
} Hub;
int hub_load(Hub *, const char *);
void hub_close(Hub *);
void hub_start_intro(Hub *);
void hub_tick(Hub *, int);
unsigned hub_intro_frame_id(const Hub *);
void hub_draw(const Hub *, const Scene *, uint32_t *, int);
int hub_hit_slot(const Scene *, int, int);
int hub_emit_scene(const Hub *, const Scene *, const HubGpuCommands *);
void hub_draw_text(const Hub *, const Scene *, uint32_t *, int);
#endif
