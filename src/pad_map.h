#ifndef LV_PAD_MAP_H
#define LV_PAD_MAP_H
#include <stdint.h>
#include "engine.h"
/* SDK-compatible Vita physical bits, audited against psp2common/ctrl.h. */
enum {
    LV_PAD_SELECT = 1,
    LV_PAD_START = 8,
    LV_PAD_UP = 16,
    LV_PAD_RIGHT = 32,
    LV_PAD_DOWN = 64,
    LV_PAD_LEFT = 128,
    LV_PAD_L = 256,
    LV_PAD_R = 512,
    LV_PAD_TRI = 4096,
    LV_PAD_CIRCLE = 8192,
    LV_PAD_CROSS = 16384,
    LV_PAD_SQUARE = 32768,
    LV_PAD_INTERCEPTED = 65536
};
typedef struct {
    uint32_t prev;
    int gate, prior_command;
} PadGate;
typedef struct {
    uint32_t down, up;
    int blocked;
} PadEdges;
/* A missing/intercepted sample or suspend forces all buttons up before rearming. */
PadEdges pad_edges(PadGate *, uint32_t, int valid, int suspended);
/* Original PS1 command priority from pad_read_command (0x80018C40).
   Eight-direction D-pad input is reduced to its primary axis here. */
int pad_special_key(uint32_t);
/* Emit only a change of the effective held command, as on PS1. */
int pad_effective_key(PadGate *, uint32_t, PadEdges);
#endif
