#ifndef LV_ABOUT_H
#define LV_ABOUT_H
#include <stdint.h>
enum { ABOUT_FRAMES = 0x6f0, ABOUT_WIDTH = 320, ABOUT_HEIGHT = 240 };
typedef struct {
    unsigned char *pack, *gpu_cache;
    unsigned frame;
    uint64_t units;
    int presented, suspended;
} About;
int about_load(About *, const char *);
void about_close(About *);
/* Nominal one NTSC VBlank per original scroll iteration. Actual hardware GPU
   stalls are not established; compare on reference hardware before claiming wall-clock parity. */
int about_tick(About *, int ms);
int about_draw(About *, uint32_t *, int, int, int);
/* Native exact RGB555 compositor for fenced GPU texture upload. Does not
   present a frame; the caller commits presented only after submitting it. */
int about_gpu_pixels(About *, uint32_t *, int);
#endif
