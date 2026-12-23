#ifndef LV_SPECIAL_H
#define LV_SPECIAL_H
#include "clip.h"
#include "gate.h"
#include "sskn.h"
#include "credits.h"
#include "engine.h"
typedef enum {
    SPECIAL_GATE = 1,
    SPECIAL_CHANGE,
    SPECIAL_BOOT,
    SPECIAL_SSKN,
    SPECIAL_POLYTAN,
    SPECIAL_CREDITS
} SpecialKind;
typedef enum { SPECIAL_MISSING = 0, SPECIAL_STARTED, SPECIAL_BAD_INPUT } SpecialResult;
typedef enum {
    SPECIAL_IDLE = 0,
    SPECIAL_DONE_GATE,
    SPECIAL_DONE_CHANGE,
    SPECIAL_READ_ERROR,
    SPECIAL_DONE_BOOT,
    SPECIAL_DONE_SSKN,
    SPECIAL_CANCELLED,
    SPECIAL_DONE_POLYTAN,
    SPECIAL_DONE_CREDITS
} SpecialEvent;
typedef struct {
    Clip clip;
    Gate gate;
    Sskn sskn;
    Credits credits;
    SpecialKind kind;
    uint32_t ms, duration, ready_ms, loop_start, loop_end;
    int active, paused, has_ready_frame, failed, audible;
    char ready_sfx[480];
} Special;
/* Zero initialize once. gate variant=1..4, change variant=0 (A) or 1 (B).
   No progress/cursor writes; the archive owns the transaction. */
SpecialResult special_begin(Special *s, SpecialKind kind, const char *asset_root, unsigned variant);
SpecialResult special_begin_credits(Special *, const char *, const SiteCatalog *,
                                    const SiteProgress *);
SpecialEvent special_tick(Special *s, int ms);
SpecialEvent special_key(Special *, enum Key);
SpecialEvent special_press(Special *s);
int special_draw_gpu(Special *, const Scene *);
int special_draw(Special *s, uint32_t *fb, int stride);
void special_close(Special *s);
#endif
