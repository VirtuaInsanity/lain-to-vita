#ifndef LV_VIEW_LOOK_H
#define LV_VIEW_LOOK_H
#include "view_motion.h"
#include "pad_map.h"
/* L+R is a transient camera input, never a change to the saved hub
   cursor. A lone shoulder is dispatched on release (not on press), so
   even a deliberately staggered chord cannot accidentally skip nodes. */
enum { VIEW_LOOK_NONE, VIEW_LOOK_CONSUME, VIEW_LOOK_SKIP_L, VIEW_LOOK_SKIP_R };
enum { VIEW_LOOK_RETURN_MS = 280 };
typedef struct {
    uint32_t pending;
    int active, lockout;
    unsigned return_ms;
    ViewAngles offset, return_from;
} ViewLook;
static inline void view_look_reset(ViewLook *l) {
    memset(l, 0, sizeof *l);
}
static inline void view_look_end(ViewLook *l) {
    if (l->active) {
        l->active = 0;
        l->return_from = l->offset;
        l->return_ms = 0;
    }
}
/* Gate only the hub's shoulder navigation. Existing explicit SELECT/START
   chords retain priority before entering a free-look session. During an
   active session consume through complete release, including any D-pad. */
static inline int view_look_input(ViewLook *l, uint32_t buttons, PadEdges edges, int hub) {
    const uint32_t pair = LV_PAD_L | LV_PAD_R;
    if (edges.blocked) {
        view_look_reset(l);
        return VIEW_LOOK_CONSUME;
    }
    if (l->lockout) {
        if ((buttons & pair) != pair || !hub)
            view_look_end(l);
        if (!buttons)
            l->lockout = 0;
        return VIEW_LOOK_CONSUME;
    }
    if (!hub) {
        l->pending = 0;
        view_look_end(l);
        return VIEW_LOOK_NONE;
    }
    if (buttons & (LV_PAD_SELECT | LV_PAD_START)) {
        l->pending = 0;
        return VIEW_LOOK_NONE;
    }
    uint32_t shoulders = buttons & pair;
    if (shoulders == pair) {
        l->pending = 0;
        l->active = 1;
        l->lockout = 1;
        return VIEW_LOOK_CONSUME;
    }
    if (l->pending) {
        uint32_t was = l->pending;
        if (shoulders == was)
            return VIEW_LOOK_CONSUME;
        l->pending = 0;
        /* A zero-button release emits exactly one old shoulder action.
           A different simultaneous command cancels the deferred action. */
        if (!buttons)
            return was == LV_PAD_L ? VIEW_LOOK_SKIP_L : VIEW_LOOK_SKIP_R;
        if (shoulders) {
            l->pending = shoulders;
            return VIEW_LOOK_CONSUME;
        }
        return VIEW_LOOK_NONE;
    }
    if (shoulders && (edges.down & pair)) {
        l->pending = shoulders;
        return VIEW_LOOK_CONSUME;
    }
    return VIEW_LOOK_NONE;
}
static inline float view_look_axis(unsigned v) {
    float x = ((float)v - 127.5f) / 127.5f, a = fabsf(x);
    if (a < .16f)
        return 0;
    return copysignf((a - .16f) / .84f, x);
}
static inline ViewAngles view_look_update(ViewLook *l, unsigned rx, unsigned ry, unsigned lx,
                                          unsigned ly, uint32_t buttons, unsigned dt, int hub) {
    if (!hub || dt > 400) {
        view_look_end(l);
        l->offset = (ViewAngles){0};
        l->return_from = l->offset;
        l->return_ms = VIEW_LOOK_RETURN_MS;
        return l->offset;
    }
    if (l->active) {
        float x = view_look_axis(rx), y = view_look_axis(ry);
        if (x == 0 && y == 0) {
            x = view_look_axis(lx);
            y = view_look_axis(ly);
        }
        if (x == 0 && y == 0) {
            x = (float)(!!(buttons & LV_PAD_RIGHT) - !!(buttons & LV_PAD_LEFT));
            y = (float)(!!(buttons & LV_PAD_DOWN) - !!(buttons & LV_PAD_UP));
        }
        float k = dt / (65.f + dt);
        l->offset.yaw = view_smooth(l->offset.yaw, x * VIEW_LOOK_YAW, k);
        l->offset.pitch = view_smooth(l->offset.pitch, -y * VIEW_LOOK_PITCH, k);
        return l->offset;
    }
    if (l->return_ms < VIEW_LOOK_RETURN_MS) {
        l->return_ms += dt;
        float t = fminf(1.f, (float)l->return_ms / VIEW_LOOK_RETURN_MS);
        float remain = 1.f - t * t * (3.f - 2.f * t);
        l->offset = (ViewAngles){l->return_from.yaw * remain, l->return_from.pitch * remain, 0};
    } else
        l->offset = (ViewAngles){0};
    return l->offset;
}
#endif
