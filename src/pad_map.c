#include "pad_map.h"
#ifdef __vita__
#include <psp2/ctrl.h>
typedef char verify_sdk_masks
    [((int)SCE_CTRL_SELECT == LV_PAD_SELECT && (int)SCE_CTRL_START == LV_PAD_START &&
      (int)SCE_CTRL_UP == LV_PAD_UP && (int)SCE_CTRL_DOWN == LV_PAD_DOWN &&
      (int)SCE_CTRL_LEFT == LV_PAD_LEFT && (int)SCE_CTRL_RIGHT == LV_PAD_RIGHT &&
      (int)SCE_CTRL_LTRIGGER == LV_PAD_L && (int)SCE_CTRL_RTRIGGER == LV_PAD_R &&
      (int)SCE_CTRL_TRIANGLE == LV_PAD_TRI && (int)SCE_CTRL_CIRCLE == LV_PAD_CIRCLE &&
      (int)SCE_CTRL_CROSS == LV_PAD_CROSS && (int)SCE_CTRL_SQUARE == LV_PAD_SQUARE &&
      (int)SCE_CTRL_INTERCEPTED == LV_PAD_INTERCEPTED)
         ? 1
         : -1];
#endif
#define VALID                                                                                      \
    (LV_PAD_SELECT | LV_PAD_START | LV_PAD_UP | LV_PAD_RIGHT | LV_PAD_DOWN | LV_PAD_LEFT |         \
     LV_PAD_L | LV_PAD_R | LV_PAD_TRI | LV_PAD_CIRCLE | LV_PAD_CROSS | LV_PAD_SQUARE)
PadEdges pad_edges(PadGate *s, uint32_t buttons, int valid, int suspended) {
    PadEdges e = {0, 0, 0};
    if (!valid || suspended || (buttons & LV_PAD_INTERCEPTED)) {
        s->gate = 1;
        s->prev = 0;
        s->prior_command = 0;
        e.blocked = 1;
        return e;
    }
    buttons &= VALID;
    if (s->gate) {
        if (!buttons)
            s->gate = 0;
        s->prev = 0;
        e.blocked = 1;
        return e;
    }
    e.down = buttons & ~s->prev;
    e.up = s->prev & ~buttons;
    s->prev = buttons;
    return e;
}
int pad_special_key(uint32_t down) {
    /* Original PS1 0x80018C40: one prioritized command. SELECT aliases
       Triangle. Rear touch supplies the absent L2/R2 separately. */
    static const uint32_t masks[] = {
        LV_PAD_CIRCLE, LV_PAD_CROSS, LV_PAD_START, LV_PAD_TRI | LV_PAD_SELECT,
        LV_PAD_SQUARE, LV_PAD_L,     LV_PAD_R,     LV_PAD_UP,
        LV_PAD_DOWN,   LV_PAD_LEFT,  LV_PAD_RIGHT};
    static const enum Key keys[] = {K_X,      K_O,  K_START, K_TRI,  K_SQUARE, K_SKIP_L,
                                    K_SKIP_R, K_UP, K_DOWN,  K_LEFT, K_RIGHT};
    for (unsigned i = 0; i < sizeof masks / sizeof masks[0]; i++)
        if (down & masks[i])
            return keys[i];
    return -1;
}

int pad_effective_key(PadGate *s, uint32_t buttons, PadEdges e) {
    if (e.blocked) {
        s->prior_command = 0;
        return -1;
    }
    int key = pad_special_key(buttons), code = key + 1;
    if (code == s->prior_command)
        return -1;
    s->prior_command = code;
    return key;
}
