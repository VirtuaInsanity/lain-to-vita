#ifndef LV_TOUCH_H
#define LV_TOUCH_H
#include "render.h"

enum { TOUCH_L2 = 1, TOUCH_R2 = 2 };
typedef struct TouchPoint {
    int id, x, y;
} TouchPoint;
typedef struct TouchFrame {
    const TouchPoint *front, *rear;
    int front_count, rear_count; /* negative means no valid hardware sample */
    uint32_t ms;
} TouchFrame;
typedef struct TouchEvents {
    int focus_slot, ring, floor, rear_pressed, rear_released, tap_x, tap_y, front_cancelled,
        jump_pressed;
} TouchEvents;
typedef struct TouchRear {
    int active, id, x, y, fired, rejected;
    uint32_t start;
} TouchRear;
typedef struct TouchState {
    int front_gate, rear_gate;
    int front_active, front_id, start_x, start_y, last_x, last_y, tap_moved, front_jump;
    uint32_t front_start;
    TouchRear rear[2];
} TouchState;
/* Zero initialize once. Cancel after a scene change: both panels must lift. */
int touch_scale_coordinate(int, int, int, int);
void touch_cancel(TouchState *state);
typedef struct {
    uint32_t last_ms;
    int node, armed;
} TouchDoubleTap;
void touch_double_reset(TouchDoubleTap *);
int touch_double_feed(TouchDoubleTap *, int node, uint32_t release_ms);
TouchEvents touch_update(TouchState *state, const TouchFrame *frame, const Scene *scene,
                         int allow_front, int allow_rear);
#endif
