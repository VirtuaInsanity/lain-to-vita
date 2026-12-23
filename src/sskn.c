/* Original source-matched SSkn sprite screen and progress animation. */
#include "sskn.h"
#include "render.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W 320
#define H 240
#define FOCUS 230.5179f
#define RGB(r, g, b)                                                                               \
    (UINT32_C(0xff000000) | (uint32_t)(b) << 16 | (uint32_t)(g) << 8 | (uint32_t)(r))
static uint32_t canvas[W * H];
static unsigned sskn_generation;
static const HubGpuCommands *gpu;
static int gpu_ok;
static const unsigned poly_size[16][2] = {
    {128, 112}, {120, 104}, {128, 160}, {48, 56},  {56, 64},  {56, 32},  {48, 32},  {64, 56},
    {80, 80},   {103, 46},  {89, 23},   {118, 48}, {111, 30}, {124, 30}, {130, 30}, {256, 136}};
static const unsigned size[22][2] = {
    {152, 192}, {170, 10}, {152, 39}, {152, 31}, {123, 14}, {106, 12}, {106, 12}, {92, 80},
    {86, 18},   {75, 7},   {69, 14},  {69, 14},  {61, 17},  {32, 14},  {32, 14},  {29, 1},
    {7, 7},     {7, 7},    {7, 7},    {7, 7},    {7, 7},    {7, 7}};
static unsigned rd16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
    return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
void sskn_close(Sskn *s) {
    if (s) {
        free(s->storage);
        memset(s, 0, sizeof *s);
    }
}
int sskn_load(Sskn *s, const char *root) {
    sskn_close(s);
    if (!root || strlen(root) > 430)
        return -1;
    char path[480];
    snprintf(path, sizeof path, "%s/special/sskn.lvs", root);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fseek(f, 0, SEEK_END) == 0;
    long len = ok ? ftell(f) : -1;
    if (len < 272 || len > 1024 * 1024 || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return -1;
    }
    unsigned char *data = malloc((size_t)len);
    if (!data) {
        fclose(f);
        return -1;
    }
    ok = fread(data, 1, (size_t)len, f) == (size_t)len;
    if (fclose(f))
        ok = 0;
    if (!ok || memcmp(data, "LVS1", 4) || rd16(data + 4) != 22 || rd16(data + 6))
        goto bad;
    size_t at = 8 + 22 * 12;
    for (unsigned i = 0; i < 22; i++) {
        const unsigned char *p = data + 8 + i * 12;
        unsigned w = rd16(p + 2), h = rd16(p + 4);
        if (rd16(p) != i || w != size[i][0] || h != size[i][1] || rd16(p + 6) ||
            rd32(p + 8) != at || at + (size_t)w * h * 4 > (size_t)len)
            goto bad;
        s->art[i] = (SsknArt){w, h, data + at};
        at += (size_t)w * h * 4;
    }
    if (at != (size_t)len)
        goto bad;
    s->storage = data;
    if (++sskn_generation == 0)
        ++sskn_generation;
    s->generation = sskn_generation;
    return 1;
bad:
    free(data);
    memset(s, 0, sizeof *s);
    return -1;
}
int sskn_tick(Sskn *s, int dt) {
    if (dt < 0 || !s->storage)
        return 0;
    if (dt > 1000) {
        s->paused = 1;
        return 0;
    }
    if (s->paused)
        return 0;
    if ((s->loading || s->fading) && s->ready_presented)
        return 1;
    s->age += (unsigned)dt;
    if (s->age > 3600000)
        s->age = SSKN_FADE_MS + s->age % 3600000;
    /* 361 VSyncs of progress, then 33 VSyncs of fade; cancel fades only.
       Millisecond ceiling preserves the original lower timing bounds. */
    if (s->loading && !s->fading) {
        unsigned next = s->progress_ms + (unsigned)dt;
        if (next >= SSKN_PROGRESS_MS) {
            s->progress_ms = SSKN_PROGRESS_MS;
            s->fading = 1;
            dt = (int)(next - SSKN_PROGRESS_MS);
        } else {
            s->progress_ms = next;
            dt = 0;
        }
    }
    if (s->fading) {
        s->fade_ms += (unsigned)dt;
        if (s->fade_ms > SSKN_FADE_MS)
            s->fade_ms = SSKN_FADE_MS;
    }
    return 0;
}
static float clamp(float x, float a, float b) {
    return fminf(fmaxf(x, a), b);
}
static void blend(unsigned i, const unsigned char *p, float alpha, int shadow) {
    float a = p[3] * alpha / 255.f;
    if (!a)
        return;
    uint32_t q = canvas[i];
    unsigned r = (unsigned)((shadow ? 0 : p[0]) * a + (q & 255u) * (1 - a) + .5f);
    unsigned g = (unsigned)((shadow ? 0 : p[1]) * a + ((q >> 8) & 255u) * (1 - a) + .5f);
    unsigned b = (unsigned)((shadow ? 0 : p[2]) * a + ((q >> 16) & 255u) * (1 - a) + .5f);
    canvas[i] = RGB(r, g, b);
}
static void emit(SsknArt a, HubGpuVertex p, HubGpuVertex q, HubGpuVertex r, float gain,
                 float alpha) {
    if (!gpu_ok || alpha <= 0)
        return;
    HubArt tex = {a.w, a.h, a.rgba};
    p.x += 52;
    q.x += 52;
    r.x += 52;
    const HubGpuVertex v[3] = {p, q, r};
    gpu_ok = gpu->tri(gpu->ctx, &tex, v, gain, alpha, 0, 0, 0) > 0;
}
static void quad(SsknArt a, HubGpuVertex p, HubGpuVertex q, HubGpuVertex r, HubGpuVertex k,
                 float gain, float alpha) {
    emit(a, p, q, r, gain, alpha);
    emit(a, p, r, k, gain, alpha);
}
static void gpu_rect(SsknArt a, float l, float t, float sw, float sh, float d, float u0, float v0,
                     float u1, float v1, float gain, float alpha) {
    float x0 = fmaxf(0, l), x1 = fminf(W, l + sw), y0 = fmaxf(0, t), y1 = fminf(H, t + sh);
    if (x0 >= x1 || y0 >= y1)
        return;
    float ul = u0 + (u1 - u0) * clamp((x0 - l) / sw, 0, 1),
          ur = u0 + (u1 - u0) * clamp((x1 - l) / sw, 0, 1);
    float vt = v0 + (v1 - v0) * clamp((y0 - t) / sh, 0, 1),
          vb = v0 + (v1 - v0) * clamp((y1 - t) / sh, 0, 1);
    HubGpuVertex p = {x0, y0, d, ul, vt}, q = {x1, y0, d, ur, vt}, r = {x1, y1, d, ur, vb},
                 k = {x0, y1, d, ul, vb};
    quad(a, p, q, r, k, gain, alpha);
}
static HubGpuVertex project(float x, float y, float z, float u, float v) {
    float d = -z;
    return (HubGpuVertex){W * .5f + FOCUS * x / d, H * .5f - FOCUS * y / d, d, u, v};
}
static void sprite(SsknArt a, float x, float y, float z, float k, float alpha) {
    float scale = k * .001f, d = -z, sw = FOCUS * a.w * scale / d, sh = FOCUS * a.h * scale / d;
    float l = W * .5f + FOCUS * x / d - sw * .5f, t = H * .5f - FOCUS * y / d - sh * .5f;
    if (gpu) {
        gpu_rect(a, l, t, sw, sh, d, 0, 0, 1, 1, 1, alpha);
        return;
    }
    int x0 = (int)clamp(ceilf(l - .5f), 0, W), x1 = (int)clamp(ceilf(l + sw - .5f), 0, W);
    int y0 = (int)clamp(ceilf(t - .5f), 0, H), y1 = (int)clamp(ceilf(t + sh - .5f), 0, H);
    for (int py = y0; py < y1; py++)
        for (int px = x0; px < x1; px++) {
            unsigned u = (unsigned)((px + .5f - l) * a.w / sw),
                     v = (unsigned)((py + .5f - t) * a.h / sh);
            if (u < a.w && v < a.h)
                blend((unsigned)(py * W + px), a.rgba + ((size_t)v * a.w + u) * 4, alpha, 0);
        }
}
static void rotate_icon(SsknArt a, float cx, float cy, float k, float angle, float alpha,
                        int shadow) {
    float sn = sinf(angle), cs = cosf(angle), d = sn * cx - cs, ww = a.w * k * .001f,
          hh = a.h * k * .001f;
    if (gpu) {
        /* Project the same inverse-ray rotated plane directly. The shadow
           is the texture's alpha with original black RGB/tint. */
        float dx = ww * .5f * cs, dz = ww * .5f * sn, dy = hh * .5f;
        HubGpuVertex p = project(cx - dx, cy + dy, -1 + dz, 0, 0),
                     q = project(cx + dx, cy + dy, -1 - dz, 1, 0);
        HubGpuVertex r = project(cx + dx, cy - dy, -1 - dz, 1, 1),
                     k0 = project(cx - dx, cy - dy, -1 + dz, 0, 1);
        quad(a, p, q, r, k0, shadow ? 0 : 1, alpha);
        return;
    }
    for (int py = 0; py < H; py++) {
        float ry = (H * .5f - py - .5f) / FOCUS;
        for (int px = 0; px < W; px++) {
            float rx = (px + .5f - W * .5f) / FOCUS, den = sn * rx - cs;
            if (fabsf(den) < 1e-6f)
                continue;
            float t = d / den;
            if (t < .01f)
                continue;
            float u = .5f + ((t * rx - cx) * cs - (-t + 1) * sn) / ww, v = .5f - (t * ry - cy) / hh;
            if (u < 0 || u >= 1 || v < 0 || v >= 1)
                continue;
            blend((unsigned)(py * W + px),
                  a.rgba + ((size_t)(v * a.h) * a.w + (unsigned)(u * a.w)) * 4, alpha, shadow);
        }
    }
}
static void sskn_scene(Sskn *s) {
    SsknArt *a = s->art;
    float t = s->age * .001f;
    sprite(a[0], -.035f, -.02f, -1, 4.2f, 1);
    sprite(a[4], -.38f, .43f, -1, 4.2f, .4f);
    sprite(a[2], .26f, .12f, -.9f, 4.2f, .4f);
    sprite(a[3], .26f, -.08f, -.9f, 4.2f, .4f);
    sprite(a[12], .47f, .42f, -1, 4.4f, 1);
    rotate_icon(a[7], -.2f, -.15f, 9.2f, t * 1.47262156f, .6f, 1);
    rotate_icon(a[7], -.28f, .15f, 4.6f, t * 1.47262156f, 1, 0);
    sprite(a[8], -.36f, -.35f, -1, 4.5f, 1);
    if (!s->loading) {
        sprite(a[s->cancel ? 14 : 13], .36f, -.27f, -1, 4.5f, 1);
        sprite(a[s->cancel ? 6 : 5], .47f, -.295f, -1, 4.5f, 1);
        sprite(a[s->cancel ? 10 : 11], .445f, -.38f, -1, 4.5f, 1);
        sprite(a[s->cancel ? 5 : 6], .47f, -.405f, -1, 4.5f, 1);
        sprite(a[9], .025f, -.345f, -1, 4.5f, 1);
        sprite(a[15], -.64f, -.345f, -1, 4.5f, 1);
    } else {
        sprite(a[1], .26f, -.355f, -1, 4.2f, 1);
        unsigned step = s->progress_ms / 300, phase = (s->progress_ms / 50) % 6;
        if (step > 20)
            step = 20;
        unsigned n = step + 1 < 6 ? step + 1 : 6;
        float travel = fminf(20.f, s->progress_ms / 300.f);
        for (unsigned i = 0; i < n; i++) {
            unsigned id = i == 0 ? 16 + phase : 16 + (6 - i) % 6;
            sprite(a[id], -.07f + .03f * (travel - i), -.353f, -1, 3.5f, 1);
        }
    }
    unsigned gain = s->fading               ? (SSKN_FADE_MS - s->fade_ms) * 128u / SSKN_FADE_MS
                    : s->age < SSKN_FADE_MS ? s->age * 128u / SSKN_FADE_MS
                                            : 128u;
    if (gain != 128) {
        if (gpu) {
            static const unsigned char black[4] = {0, 0, 0, 255};
            gpu_rect((SsknArt){1, 1, black}, 0, 0, W, H, 1, 0, 0, 1, 1, 1, 1 - gain / 128.f);
        } else
            for (unsigned i = 0; i < W * H; i++) {
                uint32_t c = canvas[i];
                canvas[i] = RGB((c & 255u) * gain / 128, ((c >> 8) & 255u) * gain / 128,
                                ((c >> 16) & 255u) * gain / 128);
            }
    }
}

int polytan_load(Sskn *s, const char *root, unsigned parts) {
    sskn_close(s);
    if (!root || strlen(root) > 430 || !parts || parts > 63)
        return -1;
    char path[480];
    snprintf(path, sizeof path, "%s/special/polytan.lvp", root);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fseek(f, 0, SEEK_END) == 0;
    long len = ok ? ftell(f) : -1;
    if (len < 200 || len > 1024 * 1024 || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return -1;
    }
    unsigned char *data = malloc((size_t)len);
    if (!data) {
        fclose(f);
        return -1;
    }
    ok = fread(data, 1, (size_t)len, f) == (size_t)len;
    if (fclose(f))
        ok = 0;
    if (!ok || memcmp(data, "LVP1", 4) || rd16(data + 4) != 16 || rd16(data + 6))
        goto bad;
    size_t at = 8 + 16 * 12;
    for (unsigned i = 0; i < 16; i++) {
        const unsigned char *p = data + 8 + i * 12;
        unsigned w = rd16(p + 2), h = rd16(p + 4);
        if (rd16(p) != i || w != poly_size[i][0] || h != poly_size[i][1] || rd16(p + 6) ||
            rd32(p + 8) != at || at + (size_t)w * h * 4 > (size_t)len)
            goto bad;
        s->art[i] = (SsknArt){w, h, data + at};
        at += (size_t)w * h * 4;
    }
    if (at + 950 != (size_t)len)
        goto bad;
    for (unsigned i = 0; i < 95; i++) {
        const unsigned char *g = data + at + i * 10;
        if (rd16(g) + rd16(g + 4) > 256 || rd16(g + 2) + rd16(g + 6) > 136 || rd16(g + 8) > 256)
            goto bad;
    }
    s->glyph = data + at;
    s->parts = parts;
    s->storage = data;
    if (++sskn_generation == 0)
        ++sskn_generation;
    s->generation = sskn_generation;
    return 1;
bad:
    free(data);
    memset(s, 0, sizeof *s);
    return -1;
}
static void poly_text(Sskn *s) {
    const char *str = "press ANY button";
    float k = .0048f, x = -.26f, y = -.45f;
    const unsigned char *g = s->glyph + ((unsigned)*str - 32) * 10;
    float base = rd16(g + 8) - rd16(g + 6) * .5f, left = x - rd16(g + 4) * k * .5f;
    SsknArt a = s->art[15];
    for (; *str; str++) {
        g = s->glyph + ((unsigned)*str - 32) * 10;
        unsigned w = rd16(g + 4), h = rd16(g + 6);
        float cx = left + w * k * .5f, cy = y + (base + h * .5f - rd16(g + 8)) * k;
        float sw = FOCUS * w * k, sh = FOCUS * h * k, l = W * .5f + FOCUS * cx - sw * .5f,
              t = H * .5f - FOCUS * cy - sh * .5f;
        if (gpu && *str != ' ' && w && h) {
            float u0 = rd16(g) / (float)a.w, v0 = rd16(g + 2) / (float)a.h,
                  u1 = (rd16(g) + w) / (float)a.w, v1 = (rd16(g + 2) + h) / (float)a.h;
            gpu_rect(a, l, t, sw, sh, 1, u0, v0, u1, v1, 1, 1);
        } else if (*str != ' ' && w && h)
            for (int py = (int)clamp(ceilf(t - .5f), 0, H);
                 py < (int)clamp(ceilf(t + sh - .5f), 0, H); py++)
                for (int px = (int)clamp(ceilf(l - .5f), 0, W);
                     px < (int)clamp(ceilf(l + sw - .5f), 0, W); px++) {
                    unsigned u = rd16(g) + (unsigned)((px + .5f - l) * w / sw),
                             v = rd16(g + 2) + (unsigned)((py + .5f - t) * h / sh);
                    if (u < a.w && v < a.h)
                        blend((unsigned)(py * W + px), a.rgba + ((size_t)v * a.w + u) * 4, 1, 0);
                }
        left += w * k;
    }
}
static void polytan_scene(Sskn *s) {
    static const float xy[15][3] = {{-.43f, -.3f, 5},     {.43f, .3f, 5},       {0, -.05f, 4},
                                    {.15f, -.045f, 4.1f}, {-.16f, -.16f, 4},    {.136f, -.285f, 4},
                                    {-.14f, -.285f, 4},   {-.01f, -.14f, 4.1f}, {-.01f, .1f, 4.1f},
                                    {-.38f, -.1f, 4},     {-.37f, -.35f, 4},    {.34f, -.18f, 4},
                                    {.38f, .04f, 4},      {.2f, -.29f, 4},      {-.28f, .27f, 4}};
    static const unsigned bits[6] = {8, 16, 2, 4, 1, 32};
    for (unsigned i = 0; i < 15; i++) {
        if (i >= 3 && i <= 8 && (s->parts & bits[i - 3]) == 0)
            continue;
        sprite(s->art[i], xy[i][0], xy[i][1], -1, xy[i][2], 1);
    }
    if (s->age >= 500 && (s->age - 500) % 1000 < 500)
        poly_text(s);
}
static void presented(Sskn *s) {
    if (s->glyph ? s->age >= 500 : s->fading && s->fade_ms >= SSKN_FADE_MS)
        s->ready_presented = 1;
}
int sskn_draw(Sskn *s, uint32_t *fb, int stride) {
    if (!s || !s->storage || !fb || stride < LV_WIDTH || gpu)
        return 0;
    for (unsigned i = 0; i < W * H; i++)
        canvas[i] = RGB(0, 0, 0);
    sskn_scene(s);
    presented(s);
    render_present_4x3(fb, stride, canvas);
    return 1;
}
int polytan_draw(Sskn *s, uint32_t *fb, int stride) {
    if (!s || !s->storage || !s->glyph || !fb || stride < LV_WIDTH || gpu)
        return 0;
    for (unsigned i = 0; i < W * H; i++)
        canvas[i] = RGB(0, 0, 0);
    polytan_scene(s);
    render_present_4x3(fb, stride, canvas);
    presented(s);
    return 1;
}
int sskn_emit_scene(Sskn *s, const HubGpuCommands *cmds) {
    if (!s || !s->storage || !cmds || !cmds->tri || gpu)
        return 0;
    gpu = cmds;
    gpu_ok = 1;
    if (s->glyph)
        polytan_scene(s);
    else
        sskn_scene(s);
    gpu = NULL;
    if (gpu_ok)
        presented(s);
    return gpu_ok;
}
