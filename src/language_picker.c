/* Subtitle language selection using imported title and hub art. */
#include "language_picker.h"
#include "render.h"
#include "render_font.h"
#include <math.h>
#include <string.h>
#define RGB(r, g, b) (0xff000000u | (uint32_t)(b) << 16 | (uint32_t)(g) << 8 | (uint32_t)(r))
typedef struct {
    uint32_t *p;
    int stride;
    const HubGpuCommands *gpu;
    int *ok;
} Surface;
static float cap(float x, float a, float b) {
    return x < a ? a : x > b ? b : x;
}
static void picker_gpu_blit(Surface d, const unsigned char *rgba, unsigned aw, unsigned ah,
                            unsigned u, unsigned v, unsigned w, unsigned h, float x, float y,
                            float sw, float sh, unsigned opacity) {
    if (!*d.ok)
        return;
    HubArt art = {aw, ah, rgba};
    const float u0 = u / (float)aw, v0 = v / (float)ah, u1 = (u + w) / (float)aw,
                v1 = (v + h) / (float)ah;
    HubGpuVertex a = {x, y, 1, u0, v0}, b = {x + sw, y, 1, u1, v0}, c = {x + sw, y + sh, 1, u1, v1},
                 e = {x, y + sh, 1, u0, v1};
    HubGpuVertex tri[6] = {a, b, c, a, c, e};
    if (opacity == 255 && d.gpu->native_tri) {
        if (!d.gpu->native_tri(d.gpu->ctx, &art, tri) ||
            !d.gpu->native_tri(d.gpu->ctx, &art, tri + 3))
            *d.ok = 0;
    } else {
        /* Chooser is always wide. Convert native pixel coordinates to
           the perspective viewport for a partially transparent sprite. */
        for (unsigned i = 0; i < 6; i++) {
            tri[i].x *= 424.f / LV_WIDTH;
            tri[i].y *= 240.f / LV_HEIGHT;
        }
        if (!d.gpu->tri(d.gpu->ctx, &art, tri, 1, opacity / 255.f, 0, 0, 0) ||
            !d.gpu->tri(d.gpu->ctx, &art, tri + 3, 1, opacity / 255.f, 0, 0, 0))
            *d.ok = 0;
    }
}
static void blit(Surface d, const unsigned char *rgba, unsigned aw, unsigned ah, unsigned u,
                 unsigned v, unsigned w, unsigned h, float x, float y, float sw, float sh,
                 unsigned opacity) {
    if (!rgba || !w || !h || u + w > aw || v + h > ah || sw <= 0 || sh <= 0 || !opacity)
        return;
    if (d.gpu) {
        picker_gpu_blit(d, rgba, aw, ah, u, v, w, h, x, y, sw, sh, opacity);
        return;
    }
    int l = (int)cap(ceilf(x - .5f), 0, LV_WIDTH), r = (int)cap(ceilf(x + sw - .5f), 0, LV_WIDTH);
    int top = (int)cap(ceilf(y - .5f), 0, LV_HEIGHT),
        bottom = (int)cap(ceilf(y + sh - .5f), 0, LV_HEIGHT);
    unsigned xs[LV_WIDTH];
    for (int xx = l; xx < r; xx++)
        xs[xx] = u + (unsigned)(cap((xx + .5f - x) / sw, 0, .999999f) * w);
    for (int yy = top; yy < bottom; yy++) {
        unsigned ty = v + (unsigned)(cap((yy + .5f - y) / sh, 0, .999999f) * h);
        const unsigned char *row = rgba + (size_t)ty * aw * 4;
        uint32_t *dst = d.p + (size_t)yy * d.stride;
        for (int xx = l; xx < r; xx++) {
            const unsigned char *p = row + (size_t)xs[xx] * 4;
            unsigned a = (p[3] * opacity + 127u) / 255u;
            if (!a)
                continue;
            if (a == 255) {
                dst[xx] = RGB(p[0], p[1], p[2]);
                continue;
            }
            unsigned q = dst[xx], iv = 255 - a;
            dst[xx] = RGB((p[0] * a + (q & 255u) * iv + 127u) / 255u,
                          (p[1] * a + ((q >> 8) & 255u) * iv + 127u) / 255u,
                          (p[2] * a + ((q >> 16) & 255u) * iv + 127u) / 255u);
        }
    }
}
static void title_art(Surface d, const Title *t, unsigned id, float x, float y, float w, float h,
                      unsigned alpha) {
    if (!t || !t->storage || id >= TITLE_MAX_SPRITE)
        return;
    const TitleSprite *a = t->sprites + id;
    blit(d, a->rgba, a->w, a->h, 0, 0, a->w, a->h, x, y, w, h, alpha);
}
static void glyph_text(Surface d, const Hub *h, const char *str, float cx, float cy, float scale,
                       int active) {
    if (!h || !h->storage || !str || !*str)
        return;
    float len = 0;
    for (const unsigned char *p = (const unsigned char *)str; *p; p++) {
        unsigned c = *p;
        if (c < 32 || c > 126)
            c = '?';
        len += h->glyph[0][c - 32][2] * scale;
    }
    const HubArt *atlas = h->sprites + (active ? 6 : 7);
    float x = cx - len * .5f;
    unsigned first = (unsigned char)*str;
    const uint16_t *g0 = h->glyph[0][first >= 32 && first <= 126 ? first - 32 : '?' - 32];
    float baseline = (g0[4] - g0[3] * .5f) * scale;
    for (const unsigned char *p = (const unsigned char *)str; *p; p++) {
        unsigned c = *p;
        if (c < 32 || c > 126)
            c = '?';
        const uint16_t *g = h->glyph[0][c - 32];
        if (c != ' ' && g[2] && g[3])
            blit(d, atlas->rgba, atlas->w, atlas->h, g[0], g[1], g[2], g[3], x,
                 cy - baseline - (g[3] - g[4]) * scale, g[2] * scale, g[3] * scale, 255);
        x += g[2] * scale;
    }
}
static unsigned cp(const unsigned char **s) {
    unsigned a = *(*s)++;
    if (a < 128)
        return a;
    if (a >= 0xc2 && a <= 0xdf && ((**s) & 0xc0) == 0x80)
        return ((a & 31) << 6) | (*(*s)++ & 63);
    while (((**s) & 0xc0) == 0x80)
        (*s)++;
    return '?';
}
static int chars(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    int n = 0;
    while (*p) {
        cp(&p);
        n++;
    }
    return n;
}
/* Only the fixed chooser strings need these supplemental exact bitmap
   glyphs. Cache the actual lines, not five complete 191-glyph atlases.
   No heap, no per-frame glyph raster, all texture storage stays valid. */
enum { SMALL_CACHE_LINES = 12, SMALL_CACHE_PIXELS = 65536 };
typedef struct {
    const char *key;
    uint32_t color;
    unsigned w, off;
} SmallLine;
static uint32_t small_pixels[SMALL_CACHE_PIXELS];
static SmallLine small_lines[SMALL_CACHE_LINES];
static unsigned small_used, small_count;
static const SmallLine *small_line(const char *s, uint32_t color) {
    for (unsigned i = 0; i < small_count; i++)
        if (small_lines[i].color == color && !strcmp(small_lines[i].key, s))
            return &small_lines[i];
    unsigned w = (unsigned)chars(s) * 11, n = w * 20;
    if (!w || w > LV_WIDTH || small_count >= SMALL_CACHE_LINES ||
        n > SMALL_CACHE_PIXELS - small_used)
        return NULL;
    SmallLine *l = &small_lines[small_count++];
    *l = (SmallLine){s, color, w, small_used};
    uint32_t *dst = small_pixels + small_used;
    small_used += n;
    memset(dst, 0, n * sizeof *dst);
    const unsigned char *p = (const unsigned char *)s;
    unsigned col = 0;
    while (*p) {
        unsigned c = cp(&p), idx = '?' - 32;
        if (c >= 32 && c < 127)
            idx = c - 32;
        else if (c >= 0x400 && c < 0x460)
            idx = 95 + c - 0x400;
        for (unsigned j = 0; j < 20; j++) {
            unsigned bits = glyph_rows[idx][j] & 0x7ffu;
            for (unsigned k = 0; k < 11; k++)
                if (bits & (1u << k))
                    dst[j * w + col * 11 + k] = color;
        }
        col++;
    }
    return l;
}
/* Original PS1 title glyphs have no Cyrillic. Supplement only the new
   accessibility setting with the already licensed DejaVu bitmap, with
   matching warm/cool palette and exact native pixels. */
static void small_text(Surface d, const char *s, int cx, int y, uint32_t color) {
    if (d.gpu) {
        if (!*d.ok)
            return;
        const SmallLine *l = small_line(s, color);
        if (!l) {
            *d.ok = 0;
            return;
        }
        blit(d, (const unsigned char *)(small_pixels + l->off), l->w, 20, 0, 0, l->w, 20,
             (float)(cx - (int)l->w / 2), (float)y, (float)l->w, 20, 255);
        return;
    }
    const unsigned char *p = (const unsigned char *)s;
    int col = 0, x = cx - chars(s) * 11 / 2;
    while (*p) {
        unsigned c = cp(&p), idx = '?' - 32;
        if (c >= 32 && c < 127)
            idx = c - 32;
        else if (c >= 0x400 && c < 0x460)
            idx = 95 + c - 0x400;
        for (int j = 0; j < 20; j++) {
            unsigned bits = glyph_rows[idx][j] & 0x7ff;
            int yy = y + j;
            if ((unsigned)yy >= LV_HEIGHT)
                continue;
            for (int k = 0; k < 11; k++)
                if ((bits & (1u << k)) && (unsigned)(x + col * 11 + k) < LV_WIDTH)
                    d.p[(size_t)yy * d.stride + x + col * 11 + k] = color;
        }
        col++;
    }
}
static void picker_overlay(Surface d, const Title *t, const Hub *h, int selected, int available) {
    /* Use the title menu layout and orange selection cursor. */
    glyph_text(d, h, "Subtitle Language", 480, 98, 2.08f, 0);
    title_art(d, t, 71, 235, 122, 490, 2, 175);
    small_text(d, "Японская озвучка / Japanese audio", 480, 139, RGB(164, 186, 202));
    static const char *names[] = {"English", "Russian", "Original"};
    static const char *detail[] = {"Английские субтитры", "Русские субтитры", "Без субтитров"};
    for (int i = 0; i < 3; i++) {
        int y = 186 + i * 79;
        glyph_text(d, h, names[i], 480, y + 18, 2.2f, i == selected);
        small_text(d, detail[i], 480, y + 42,
                   i == selected ? RGB(233, 169, 92) : RGB(165, 169, 187));
        if (i == selected) {
            title_art(d, t, 78, 278, y + 12, 11, 11, 255);
            title_art(d, t, 81, 300, y + 34, 360, 2, 255);
        }
    }
    if (available <= 0) {
        small_text(d, available < 0 ? "SUBTITLE DATA invalid" : "SUBTITLE DATA not found", 480, 435,
                   RGB(255, 174, 71));
        small_text(d, "subtitles.lvs", 480, 454, RGB(172, 179, 194));
    } else {
        small_text(d, "Вверх / вниз    X продолжить", 480, 438, RGB(164, 186, 202));
    }
    title_art(d, t, 74, 255, 472, 450, 42, 220);
    glyph_text(d, h, "Connect", 480, 494, 1.55f, 1);
}

int language_picker_emit(const Title *t, const Hub *h, int selected, int available, uint32_t ms,
                         const HubGpuCommands *gpu) {
    if (!t || !t->storage || !h || !h->storage || !gpu || !gpu->tri)
        return 0;
    if (!title_emit_language_backdrop(t, ms, gpu))
        return 0;
    int ok = 1;
    Surface d = {NULL, 0, gpu, &ok};
    picker_overlay(d, t, h, selected, available);
    return ok;
}
void language_picker_draw(const Title *t, const Hub *h, uint32_t *fb, int stride, int selected,
                          int available, uint32_t ms) {
    if (!fb || stride < LV_WIDTH)
        return;
    if (!t || !t->storage || !h || !h->storage) {
        render_language_select(fb, stride, selected, available);
        return;
    }
    Surface d = {fb, stride, NULL, NULL};
    title_draw_language_backdrop(t, fb, stride, ms);
    picker_overlay(d, t, h, selected, available);
}
