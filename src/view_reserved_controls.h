#ifndef LV_VIEW_RESERVED_CONTROLS_H
#define LV_VIEW_RESERVED_CONTROLS_H
#include "pad_map.h"
typedef struct {
    uint32_t held;
} ViewReservedControls;
/* Retired camera shortcuts are deliberate no-ops. Consume the entire
   chord until both keys are released so users of older builds do not
   inadvertently trigger a menu, node skip or floor navigation. */
static inline int view_reserved_controls(ViewReservedControls *c, uint32_t buttons, uint32_t down,
                                         int hub) {
    if (c->held) {
        if (!(buttons & c->held))
            c->held = 0;
        return 1;
    }
    if (!hub)
        return 0;
    const uint32_t a = LV_PAD_SELECT | LV_PAD_UP, b = LV_PAD_SELECT | LV_PAD_DOWN,
                   r = LV_PAD_START | LV_PAD_R;
    if ((buttons & a) == a && (down & a)) {
        c->held = buttons & (LV_PAD_SELECT | LV_PAD_UP | LV_PAD_DOWN);
        return 1;
    }
    if ((buttons & b) == b && (down & b)) {
        c->held = b;
        return 1;
    }
    if ((buttons & r) == r && (down & r)) {
        c->held = r;
        return 1;
    }
    return 0;
}
#endif
