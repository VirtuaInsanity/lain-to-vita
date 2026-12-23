#ifndef CLIP_H
#define CLIP_H
#include <stdint.h>
#include <stdio.h>
typedef struct {
    FILE *file;
    uint32_t frames, current, generation, read_offset;
    unsigned width, height, fps, fps_den, pixel_size, header_size, packed_cap;
    uint32_t *offsets;
    unsigned char *packed, *delta;
    unsigned key_interval;
    unsigned char pixels[320 * 240 * 3];
} Clip;
/* Zero initialize before first use. Draw requires x >= 0 and w <= stride-x.
   Caller owns the framebuffer height and must keep y..y+h within it. */
int clip_open(Clip *c, const char *path);
void clip_close(Clip *c);
uint32_t clip_frame_at_ms(const Clip *, uint32_t ms);
int clip_decode_frame(Clip *c, uint32_t frame);
int clip_draw(Clip *c, uint32_t *abgr, int stride, int x, int y, int w, int h, uint32_t ms);
#endif
