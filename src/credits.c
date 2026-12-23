/* Original PS1 credits masking semantics; actual source asset required. */
#include "credits.h"
#include "render.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define RGB_BYTES (320u * 240u * 3u)
static unsigned rd16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
void credits_close(Credits *c) {
    if (c) {
        free(c->rgb);
        memset(c, 0, sizeof *c);
    }
}
static int by_name(const SiteCatalog *cat, unsigned id, const SiteProgress *p) {
    char name[12];
    snprintf(name, sizeof name, "Dc%04u", id);
    const SiteNode *n = NULL;
    for (unsigned i = 0; i < cat->count; i++)
        if (cat->nodes[i].type == 4 && !strcmp(cat->nodes[i].name, name)) {
            if (n)
                return -1;
            n = &cat->nodes[i];
        }
    return n ? site_viewed(n, p) : -1;
}
int credits_load(Credits *c, const char *path, const SiteCatalog *cat, const SiteProgress *p) {
    if (!c || !path || !cat || !p)
        return -1;
    credits_close(c);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    unsigned char h[8], r[6];
    if (fread(h, 1, 8, f) != 8 || memcmp(h, "LVE1", 4) || rd16(h + 4) != 57 || rd16(h + 6) != 0)
        goto bad;
    unsigned count = 0;
    for (unsigned i = 0; i < cat->count; i++)
        if (cat->nodes[i].type == 4)
            count++;
    if (count != 57)
        goto bad;
    unsigned id = 1001;
    for (unsigned i = 0; i < 57; i++, id++) {
        if (id == 1029)
            id++;
        if (fread(r, 1, sizeof r, f) != sizeof r || rd16(r) != id)
            goto bad;
        int watched = by_name(cat, id, p);
        if (watched < 0)
            goto bad;
        c->cue[i] = (CreditsCue){(int16_t)rd16(r + 2), (int16_t)rd16(r + 4), watched == 0};
    }
    c->rgb = malloc(RGB_BYTES);
    if (!c->rgb || fread(c->rgb, 1, RGB_BYTES, f) != RGB_BYTES || fgetc(f) != EOF || ferror(f))
        goto bad;
    if (fclose(f)) {
        credits_close(c);
        return -1;
    }
    return 1;
bad:
    fclose(f);
    credits_close(c);
    return -1;
}
/* Call once for each newly decoded source frame, including skipped render
 * frames. Intentionally no while loop for advancing the cue index, and stop
 * at 0x36; both correspond to 80018F48.c/movie_get_next_frame. */
int credits_next(Credits *c, unsigned frame) {
    if (!c || !c->rgb || frame > 32767u || frame < c->frame)
        return -1;
    if (frame == c->frame)
        return (int)c->shown;
    for (; c->frame < frame;) {
        int16_t f = (int16_t)++c->frame;
        if (c->cue[c->index].end < f) {
            c->shown = 0;
            if (c->index < 0x36)
                c->index++;
        }
        if (c->cue[c->index].start <= f && c->cue[c->index].show)
            c->shown = 1;
    }
    return (int)c->shown;
}
int credits_draw(const Credits *c, uint32_t *fb, int stride, int w, int h) {
    if (!c || !c->rgb || !fb || w <= 0 || h <= 0 || stride < w)
        return 0;
    int iw = w, ih = h;
    if (w * 240 > h * 320)
        iw = h * 320 / 240;
    else
        ih = w * 240 / 320;
    if (iw <= 0 || ih <= 0)
        return 0;
    int l = (w - iw) / 2, t = (h - ih) / 2;
    int previous = -1;
    for (int y = 0; y < h; y++) {
        uint32_t *row = fb + y * stride;
        if (y < t || y >= t + ih) {
            for (int x = 0; x < w; x++)
                row[x] = 0xff000000u;
            continue;
        }
        int sy = (y - t) * 240 / ih;
        if (previous == sy) {
            memcpy(row, row - stride, (size_t)w * sizeof *row);
            continue;
        }
        const unsigned char *input = c->rgb + (size_t)sy * 320 * 3;
        for (int x = 0; x < l; x++)
            row[x] = 0xff000000u;
        /* Integer accumulator gives exactly floor(x*320/iw), with no
           per-pixel division and no source sampling change. */
        unsigned sx = 0, rem = 0, step = 320u / (unsigned)iw, inc = 320u % (unsigned)iw;
        for (int x = 0; x < iw; x++) {
            const unsigned char *p = input + sx * 3;
            row[l + x] = 0xff000000u | (unsigned)p[2] << 16 | (unsigned)p[1] << 8 | p[0];
            sx += step;
            rem += inc;
            if (rem >= (unsigned)iw) {
                rem -= (unsigned)iw;
                sx++;
            }
        }
        for (int x = l + iw; x < w; x++)
            row[x] = 0xff000000u;
        previous = sy;
    }
    return 1;
}
