#ifndef LV_RENDER_H
#define LV_RENDER_H
#include <stdint.h>
#include <string.h>
#include "view_motion.h"

enum {
    LV_WIDTH = 960,
    LV_HEIGHT = 544,
    LV_CAPTION_HEIGHT = 80,
    LV_JUMP_X = 151,
    LV_JUMP_Y = 171,
    LV_JUMP_W = 363,
    LV_JUMP_H = 194,
    LV_JUMP_BUTTON_W = 216,
    LV_JUMP_BUTTON_H = 44
};
typedef struct RenderNode {
    int floor, slot, status, type;
} RenderNode;
struct Hub;
typedef struct Scene {
    const RenderNode *nodes;
    int count, floor, slot, playing, paused, lang;
    float yaw, seconds, progress;
    const char *title, *kind, *subtitle, *notice;
    int jump, jump_floor, jump_button;
    int subtitle_mode;
    float tilt;
    ViewAngles view_motion;
    int menu, menu_pos, front_enabled, rear_enabled;
    int archive, site, wordlink, word_pos;
    const char *choices[3];
    float cue_progress;
    int show_protocol, change_prompt, prompt_yes;
    const char *protocol[3];
    int native_hub, hub_col, hub_segment;
    const struct Hub *hub_pick; /* borrowed source geometry for touch release */
    int media_native, media_left, media_side, media_layout, media_layout_from, media_started;
    float media_layout_elapsed;
    float hub_floor;
    const char *node_id, *node_name;
} Scene;

/* stride counts pixels, not bytes. Output pixel layout: 0xAABBGGRR. */
/* Vita can widen the live scene to 424x240. Fixed 4:3 media retain their aspect. */
#if defined(__vita__) || defined(LV_WIDE_QA)
extern int lv_fullscreen;
static inline int render_fullscreen(void) {
    return lv_fullscreen;
}
#else
static inline int render_fullscreen(void) {
    return 0;
}
#endif
static inline int render_viewport_width(void) {
    return LV_HEIGHT * 4 / 3;
}
static inline int render_viewport_left(void) {
    return (LV_WIDTH - render_viewport_width()) / 2;
}
static inline void render_present_scaled(uint32_t *fb, int stride, const uint32_t *src, int width) {
    enum { W = 320, H = 240 };
    if (width <= 0 || width > LV_WIDTH)
        return;
    const int left = (LV_WIDTH - width) / 2;
    uint16_t xmap[LV_WIDTH];
    if (width != LV_WIDTH)
        for (int x = 0; x < width; x++)
            xmap[x] = (uint16_t)(x * W / width);
    int prev = -1;
    for (int y = 0; y < LV_HEIGHT; y++) {
        int sy = y * H / LV_HEIGHT;
        uint32_t *row = fb + y * stride;
        if (sy == prev) {
            memcpy(row, row - stride, LV_WIDTH * sizeof *row);
            continue;
        }
        const uint32_t *input = src + sy * W;
        if (width == LV_WIDTH) {
            for (int x = 0; x < W; x++) {
                uint32_t p = input[x];
                row[3 * x] = row[3 * x + 1] = row[3 * x + 2] = p;
            }
        } else {
            for (int x = 0; x < left; x++)
                row[x] = 0xff000000u;
            for (int x = 0; x < width; x++)
                row[left + x] = input[xmap[x]];
            for (int x = left + width; x < LV_WIDTH; x++)
                row[x] = 0xff000000u;
        }
        prev = sy;
    }
}
static inline void render_present_4x3(uint32_t *fb, int stride, const uint32_t *src) {
    render_present_scaled(fb, stride, src, render_viewport_width());
}
/* Wider live source only; fixed images/media still use render_present_4x3.
   Comparison mode takes the exact original central 320 logical pixels. */
static inline void render_present_live(uint32_t *fb, int stride, const uint32_t *src,
                                       int source_width, int wide) {
    int sw = wide ? source_width : 320, xoff = (source_width - sw) / 2;
    int iw = wide ? LV_WIDTH : LV_HEIGHT * 4 / 3, left = (LV_WIDTH - iw) / 2;
    uint16_t xmap[LV_WIDTH];
    for (int x = 0; x < iw; x++)
        xmap[x] = (uint16_t)(xoff + x * sw / iw);
    int prev = -1;
    for (int y = 0; y < LV_HEIGHT; y++) {
        int sy = y * 240 / LV_HEIGHT;
        uint32_t *row = fb + y * stride;
        if (sy == prev) {
            memcpy(row, row - stride, LV_WIDTH * sizeof *row);
            continue;
        }
        const uint32_t *input = src + sy * source_width;
        for (int x = 0; x < left; x++)
            row[x] = 0xff000000u;
        for (int x = 0; x < iw; x++)
            row[left + x] = input[xmap[x]];
        for (int x = left + iw; x < LV_WIDTH; x++)
            row[x] = 0xff000000u;
        prev = sy;
    }
}
void render_perf_overlay(uint32_t *, int, const char *);
void render_readable_label(uint32_t *, int, const char *);
void render_node_labels(uint32_t *, int, const char *, const char *, const char *const *, int);
void render(uint32_t *abgr, int stride, const Scene *s);
void render_startup_paths(uint32_t *, int, const char *const *, unsigned, const char *);
void render_media_caption(uint32_t *, int, const Scene *);
/* Shared transparent lower-screen scratch, valid until the next notice or
   caption draw on the rendering thread. Upload before reusing it. */
const uint32_t *render_media_caption_texture(const Scene *);
const uint32_t *render_hub_notice_texture(const char *);
unsigned render_media_caption_page(const Scene *);
uint32_t render_media_caption_revision(const Scene *);
void render_language_select(uint32_t *, int, int, int);
int render_language_hit(int, int);
void render_hub_overlays(uint32_t *, int, const Scene *);
int render_jump_button_visible(const Scene *);
void render_jump_button_rect(int *, int *);
int render_jump_button_hit(const Scene *, int, int);
const uint32_t *render_jump_button_texture(const Scene *);
void render_jump_button(uint32_t *, int, const Scene *);
int render_hit_slot(const Scene *s, int x, int y);
#endif
