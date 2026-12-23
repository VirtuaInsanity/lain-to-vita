#ifndef LV_VITA_TOUCH_H
#define LV_VITA_TOUCH_H
#include "touch.h"
void vita_touch_init(void);
void vita_touch_poll(TouchFrame *frame, uint32_t ms);
#endif
