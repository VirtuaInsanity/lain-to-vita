#include "vita_touch.h"
#include <psp2/touch.h>

typedef struct Panel {
    SceTouchPanelInfo info;
    TouchPoint points[SCE_TOUCH_MAX_REPORT];
    int ready;
} Panel;
static Panel panels[2];
void vita_touch_init(void) {
    for (unsigned i = 0; i < 2; ++i) {
        Panel *p = &panels[i];
        int ok = sceTouchGetPanelInfo(i, &p->info);
        p->ready = (ok >= 0 && sceTouchSetSamplingState(i, SCE_TOUCH_SAMPLING_STATE_START) >= 0);
    }
}
static int poll(unsigned port) {
    Panel *p = &panels[port];
    SceTouchData data;
    if (!p->ready || sceTouchPeek(port, &data, 1) <= 0)
        return -1;
    int front = (port == SCE_TOUCH_PORT_FRONT);
    int minx = front ? p->info.minDispX : p->info.minAaX,
        maxx = front ? p->info.maxDispX : p->info.maxAaX;
    int miny = front ? p->info.minDispY : p->info.minAaY,
        maxy = front ? p->info.maxDispY : p->info.maxAaY;
    if (maxx <= minx || maxy <= miny)
        return -1;
    unsigned n = data.reportNum > SCE_TOUCH_MAX_REPORT ? SCE_TOUCH_MAX_REPORT : data.reportNum;
    for (unsigned j = 0; j < n; ++j) {
        SceTouchReport *r = &data.report[j];
        p->points[j] = (TouchPoint){r->id, touch_scale_coordinate(r->x, minx, maxx, LV_WIDTH),
                                    touch_scale_coordinate(r->y, miny, maxy, LV_HEIGHT)};
    }
    return (int)n;
}
void vita_touch_poll(TouchFrame *frame, uint32_t ms) {
    *frame = (TouchFrame){panels[0].points, panels[1].points, poll(SCE_TOUCH_PORT_FRONT),
                          poll(SCE_TOUCH_PORT_BACK), ms};
}
