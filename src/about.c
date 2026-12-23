/* Source-based original About scroller, independent of the ending movie.
   Reference: original credits_upload_scroll / credits_run, 80039734.c.
   4bpp PSM, RGB555 and semi-transparency preserved. Raster nearest sampling
   and software clock are native approximations, not tested PS1 pixel parity. */
#include "about.h"
#include "render.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum {
    STRIP_BYTES = 320 * 1536 / 2,
    OVER_BYTES = 8 * 240 / 2,
    TILE_BYTES = 256 * 64 / 2,
    PACK_BYTES = 32 + STRIP_BYTES + 32 + OVER_BYTES + 32 + TILE_BYTES
};
void about_close(About *a) {
    if (a) {
        free(a->pack);
        free(a->gpu_cache);
        memset(a, 0, sizeof *a);
    }
}
int about_load(About *a, const char *path) {
    if (!a || !path)
        return -1;
    about_close(a);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    unsigned char h[4];
    int ok = fread(h, 1, 4, f) == 4 && !memcmp(h, "LVB1", 4);
    if (ok) {
        a->pack = malloc(PACK_BYTES);
        ok = a->pack && fread(a->pack, 1, PACK_BYTES, f) == PACK_BYTES && fgetc(f) == EOF &&
             !ferror(f);
    }
    if (fclose(f))
        ok = 0;
    if (!ok) {
        about_close(a);
        return -1;
    }
    return 1;
}
int about_tick(About *a, int ms) {
    if (!a || !a->pack || ms < 0)
        return -1;
    if (ms > 1000) {
        a->suspended = 1;
        return 0;
    }
    if (a->suspended)
        return 0;
    a->units += (uint64_t)ms * 60;
    if (a->frame == ABOUT_FRAMES - 1 && a->presented && a->units >= (uint64_t)ABOUT_FRAMES * 1001)
        return 1;
    unsigned next = (unsigned)(a->units / 1001);
    if (next >= ABOUT_FRAMES)
        next = ABOUT_FRAMES - 1;
    if (next != a->frame) {
        a->frame = next;
        a->presented = 0;
    }
    return 0;
}
static unsigned pixel4(const unsigned char *data, unsigned pitch, unsigned x, unsigned y) {
    unsigned b = data[(size_t)y * pitch + x / 2];
    return (b >> (4 * (x & 1u))) & 15u;
}
static unsigned clut(const unsigned char *p, unsigned n) {
    return p[2 * n] | (unsigned)p[2 * n + 1] << 8;
}
static unsigned blend(unsigned back, unsigned front, int subtract) {
    if (!front)
        return back; /* transparent zero, not 0x8000 */
    if (!(front & 0x8000))
        return front & 0x7fff;
    unsigned out = 0;
    for (unsigned k = 0; k < 15; k += 5) {
        unsigned b = (back >> k) & 31u, f = (front >> k) & 31u;
        unsigned v = subtract ? (b > f ? b - f : 0) : (b / 2 + f / 2);
        out |= v << k;
    }
    return out;
}
static uint32_t expand(unsigned rgb) {
    unsigned r = rgb & 31u, g = (rgb >> 5) & 31u, b = (rgb >> 10) & 31u;
    return 0xff000000u | (r << 3 | r >> 2) | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2) << 16;
}
int about_draw(About *a, uint32_t *fb, int stride, int w, int h) {
    if (!a || !a->pack || !fb || w < 1 || h < 1 || stride < w || a->frame >= ABOUT_FRAMES)
        return 0;
    const unsigned char *sc = a->pack, *strips = sc + 32, *oc = strips + STRIP_BYTES,
                        *overlay = oc + 32, *tc = overlay + OVER_BYTES, *tiles = tc + 32;
    int iw = w, ih = h;
    if (w * 240 > h * 320)
        iw = h * 320 / 240;
    else
        ih = w * 240 / 320;
    if (iw <= 0 || ih <= 0)
        return 0;
    int l = (w - iw) / 2, t = (h - ih) / 2, prior = -1;
    uint32_t row[320];
    unsigned phase = a->frame % 4;
    for (int y = 0; y < h; y++) {
        uint32_t *d = fb + (size_t)y * stride;
        if (y < t || y >= t + ih) {
            for (int x = 0; x < w; x++)
                d[x] = 0xff000000u;
            continue;
        }
        int sy = (y - t) * 240 / ih;
        if (sy == prior) {
            memcpy(d, d - stride, (size_t)w * sizeof *d);
            continue;
        }
        int scroll = (int)a->frame - 240 + sy;
        for (unsigned x = 0; x < 320; x++) {
            unsigned bg =
                clut(tc, pixel4(tiles, 128, phase * 64 + x % 64, (unsigned)sy % 64)) & 0x7fff;
            /* credits_upload_scroll fills blank row first 0x3e bytes (124 pixels) with index7.
               At iteration 0 original returns without upload (cleared VRAM). */
            unsigned i = scroll >= 0 && scroll < 1536 ? pixel4(strips, 160, x, (unsigned)scroll)
                         : a->frame && x < 124        ? 7
                                                      : 0;
            unsigned c = blend(bg, clut(sc, i), 0);
            c = blend(c, clut(oc, pixel4(overlay, 4, x * 8 / 320, (unsigned)sy)), 1);
            row[x] = expand(c);
        }
        for (int x = 0; x < l; x++)
            d[x] = 0xff000000u;
        for (int x = 0; x < iw; x++)
            d[l + x] = row[x * 320 / iw];
        for (int x = l + iw; x < w; x++)
            d[x] = 0xff000000u;
        prior = sy;
    }
    a->presented = 1;
    return 1;
}

/* The original quarter-frame tile phase and 5-bit integer blend are not
   equivalent to stock 8-bit alpha blending. Precompute every palette
   combination, then decode only native 320x240 pixels into a fenced GPU
   texture. The GPU performs presentation/scaling; no full framebuffer blit.
   The reference CPU renderer above remains available if allocation fails. */
enum { ABOUT_PAIRS = 4 * ABOUT_WIDTH * ABOUT_HEIGHT, ABOUT_LUT = 16 * 16 * 16 };
static int about_gpu_prepare(About *a) {
    if (a->gpu_cache)
        return 1;
    unsigned char *cache = malloc(ABOUT_PAIRS + ABOUT_LUT * sizeof(uint32_t));
    if (!cache)
        return 0;
    const unsigned char *sc = a->pack, *strips = sc + 32, *oc = strips + STRIP_BYTES,
                        *overlay = oc + 32, *tc = overlay + OVER_BYTES, *tiles = tc + 32;
    uint32_t *lut = (uint32_t *)(cache + ABOUT_PAIRS);
    for (unsigned bg = 0; bg < 16; bg++)
        for (unsigned ov = 0; ov < 16; ov++)
            for (unsigned st = 0; st < 16; st++) {
                unsigned c = blend(clut(tc, bg) & 0x7fff, clut(sc, st), 0);
                lut[(bg << 8) | (ov << 4) | st] = expand(blend(c, clut(oc, ov), 1));
            }
    for (unsigned ph = 0; ph < 4; ph++)
        for (unsigned y = 0; y < ABOUT_HEIGHT; y++)
            for (unsigned x = 0; x < ABOUT_WIDTH; x++) {
                unsigned bg = pixel4(tiles, 128, ph * 64 + x % 64, y % 64);
                unsigned ov = pixel4(overlay, 4, x * 8 / 320, y);
                cache[((size_t)ph * ABOUT_HEIGHT + y) * ABOUT_WIDTH + x] =
                    (unsigned char)((bg << 4) | ov);
            }
    a->gpu_cache = cache;
    return 1;
}
int about_gpu_pixels(About *a, uint32_t *dst, int stride) {
    if (!a || !a->pack || !dst || stride < ABOUT_WIDTH || a->frame >= ABOUT_FRAMES ||
        !about_gpu_prepare(a))
        return 0;
    const unsigned char *pair = a->gpu_cache + (size_t)(a->frame % 4) * ABOUT_WIDTH * ABOUT_HEIGHT;
    const uint32_t *lut = (const uint32_t *)(a->gpu_cache + ABOUT_PAIRS);
    const unsigned char *strips = a->pack + 32;
    for (unsigned y = 0; y < ABOUT_HEIGHT; y++) {
        uint32_t *d = dst + (size_t)y * stride;
        const unsigned char *pp = pair + (size_t)y * ABOUT_WIDTH;
        int scroll = (int)a->frame - 240 + (int)y;
        if (scroll >= 0 && scroll < 1536) {
            const unsigned char *row = strips + (size_t)scroll * 160;
            for (unsigned x = 0; x < ABOUT_WIDTH; x += 2) {
                unsigned b = row[x / 2];
                d[x] = lut[((unsigned)pp[x] << 4) | (b & 15)];
                d[x + 1] = lut[((unsigned)pp[x + 1] << 4) | (b >> 4)];
            }
        } else {
            unsigned x = 0;
            if (a->frame)
                for (; x < 124; x++)
                    d[x] = lut[((unsigned)pp[x] << 4) | 7u];
            for (; x < ABOUT_WIDTH; x++)
                d[x] = lut[(unsigned)pp[x] << 4];
        }
    }
    return 1;
}
