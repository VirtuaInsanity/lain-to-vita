#ifndef LV_APP_H
#define LV_APP_H
#include "engine.h"
#include <stdint.h>
#include "touch.h"
const char *app_startup_error(void);
int app_init(const char *assets, const char *savedir);
void app_key(enum Key);
enum Extra { EX_JUMP, EX_TILT, EX_MENU, EX_FRONT, EX_REAR };
void app_extra(enum Extra);
void app_cancel_input(void);
void app_touch(const TouchFrame *);
int app_mode(void);
void app_tick(int elapsed_ms);
void app_render(uint32_t *fb, int stride);
void app_close(void);
const Game *app_state(void);
#endif
