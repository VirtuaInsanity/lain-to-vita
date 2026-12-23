#ifndef LV_TITLE_H
#define LV_TITLE_H
#include "engine.h"
#include "touch.h"
#include "hub.h"

enum TitlePhase {
    TITLE_SPLASH,
    TITLE_STATUS,
    TITLE_MAIN,
    TITLE_AUTH_ENTER,
    TITLE_AUTH,
    TITLE_AUTH_EXIT,
    TITLE_LOAD_ENTER,
    TITLE_PROMPT,
    TITLE_LOAD_EXIT,
    TITLE_LOAD_FEEDBACK,
    TITLE_LOADING,
    TITLE_DONE
};
enum TitleAction { TITLE_NONE, TITLE_AUTHORIZE, TITLE_RESUME };
typedef struct {
    unsigned w, h;
    const unsigned char *rgba;
} TitleSprite;
enum { TITLE_MAX_SPRITE = 128 };
typedef struct {
    unsigned char *storage;
    TitleSprite sprites[TITLE_MAX_SPRITE];
    int phase, selection, row, col, name_len, can_load, prompt_yes, feedback_ok, feedback_auth;
    int suspended, front_id, front_armed, front_release, front_valid, start_x, start_y;
    uint32_t total, age, touch_start, prng, render_generation;
    int cue;
    unsigned char name[8];
} Title;
int title_init(Title *, const char *catalog_folder, int can_load);
int title_name_cell(unsigned index);
void title_close(Title *);
void title_cancel_touch(Title *);
void title_touch(Title *, const TouchFrame *);
void title_tick(Title *, int elapsed_ms);
enum TitleAction title_key(Title *, enum Key);
void title_authorized(Title *, int saved);
void title_draw(const Title *, uint32_t *, int stride);
void title_draw_psx(const Title *, uint32_t *, int);
void title_draw_language_backdrop(const Title *, uint32_t *, int, uint32_t);
/* Same ordered art layers and projected source UVs as title_draw_psx. */
int title_emit_scene(const Title *, int wide, const HubGpuCommands *);
int title_emit_language_backdrop(const Title *, uint32_t, const HubGpuCommands *);
#endif
