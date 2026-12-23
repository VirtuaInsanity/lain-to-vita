/* Native source-art media presentation. Uses the authorized atlas and GLB,
   independent of hardware decoder; visualizer values precomputed from source WAV. */
#include "media_view.h"
#include <math.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W 320
#define H 240
#define F 230.5179f
#define PI 3.14159265f
static uint32_t canvas[W * H];
static float depth[W * H];
/* Sole render thread: command capture reuses reference geometry without
   clearing/rasterizing canvas. Backend must consume textures synchronously. */
static const HubGpuCommands *media_gpu;
static int media_gpu_ok;
static unsigned generation;
static uint32_t video_pixels[W * H];
static uint32_t video_generation, video_frame = UINT32_MAX, video_token = 0x80000000u;
static unsigned next_generation(void) {
    if (++generation == 0)
        ++generation;
    return generation;
}

static const unsigned dims[18][2] = {{256, 136}, {256, 136}, {256, 136}, {192, 23}, {153, 15},
                                     {132, 14},  {132, 14},  {75, 15},   {24, 24},  {24, 24},
                                     {12, 12},   {12, 12},   {7, 7},     {7, 7},    {7, 7},
                                     {7, 7},     {7, 7},     {7, 7}};
static unsigned rd16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
    return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
static float rd_float(const unsigned char *p) {
    uint32_t u = rd32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static unsigned char *read_file(const char *path, size_t *size, size_t limit) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        *size = errno == ENOENT ? 0 : 1;
        return NULL;
    }
    int ok = fseek(f, 0, SEEK_END) == 0;
    long n = ok ? ftell(f) : -1;
    if (n <= 0 || (size_t)n > limit || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        *size = 1;
        return NULL;
    }
    unsigned char *b = malloc((size_t)n);
    ok = b && fread(b, 1, (size_t)n, f) == (size_t)n;
    if (fclose(f))
        ok = 0;
    if (!ok) {
        free(b);
        *size = 1;
        return NULL;
    }
    *size = (size_t)n;
    return b;
}
void media_view_node_close(MediaView *m) {
    free(m->node_storage);
    m->node_storage = NULL;
    m->node_generation = next_generation();
    m->slide_count = m->spectrum_count = 0;
    m->spectrum = NULL;
}
void media_view_close(MediaView *m) {
    if (m) {
        media_view_node_close(m);
        free(m->storage);
        free(m->black_glyphs);
        memset(m, 0, sizeof *m);
    }
}
int media_view_load(MediaView *m, const char *root) {
    media_view_close(m);
    if (!root || strlen(root) > 430)
        return -1;
    char p[480];
    snprintf(p, sizeof p, "%s/special/media.lva", root);
    size_t size;
    unsigned char *b = read_file(p, &size, 1024 * 1024);
    if (!b)
        return size ? -1 : 0;
    if (size < 224 || memcmp(b, "LVA1", 4) || rd16(b + 4) != 18 || rd16(b + 6))
        goto bad;
    size_t at = 8 + 18 * 12;
    for (unsigned i = 0; i < 18; i++) {
        const unsigned char *r = b + 8 + 12 * i;
        unsigned w = rd16(r + 2), h = rd16(r + 4);
        if (rd16(r) != i || rd16(r + 6) || rd32(r + 8) != at || w != dims[i][0] ||
            h != dims[i][1] || at + (size_t)w * h * 4 > size)
            goto bad;
        m->art[i] = (MediaSprite){w, h, b + at};
        at += (size_t)w * h * 4;
    }
    if (at + 1900 + 18 * 20 + 24 * 2 != size)
        goto bad;
    for (unsigned k = 0; k < 2; k++)
        for (unsigned g = 0; g < 95; g++) {
            uint16_t *v = m->glyph[k][g];
            for (unsigned j = 0; j < 5; j++)
                v[j] = (uint16_t)rd16(b + at + 2 * j);
            if (v[0] + v[2] > 256 || v[1] + v[3] > 136 || v[4] > 256)
                goto bad;
            at += 10;
        }
    for (unsigned i = 0; i < 18; i++)
        for (unsigned j = 0; j < 5; j++) {
            float f = rd_float(b + at);
            at += 4;
            if (!isfinite(f) || fabsf(f) > 8)
                goto bad;
            m->model[i][j] = f;
        }
    for (unsigned i = 0; i < 24; i++) {
        m->indices[i] = (uint16_t)rd16(b + at);
        at += 2;
        if (m->indices[i] >= 18)
            goto bad;
    }
    m->storage = b;
    m->node_generation = next_generation();
    /* Exact CPU black tint copies alpha only. Failure merely disables GPU
    text capture, not the reference media path. */
    size_t bytes = (size_t)m->art[0].w * m->art[0].h * 4;
    m->black_glyphs = calloc(bytes, 1);
    if (m->black_glyphs)
        for (size_t i = 3; i < bytes; i += 4)
            m->black_glyphs[i] = m->art[0].rgba[i];
    return 1;
bad:
    free(b);
    memset(m, 0, sizeof *m);
    return -1;
}
int media_view_node_load(MediaView *m, const char *folder) {
    media_view_node_close(m);
    if (!folder || strlen(folder) > 560)
        return -1;
    char p[600];
    snprintf(p, sizeof p, "%s/media.lvb", folder);
    size_t size;
    unsigned char *b = read_file(p, &size, 10u * 1024u * 1024u);
    if (!b)
        return size ? -1 : 0;
    if (size < 12 || memcmp(b, "LVB1", 4) || rd16(b + 4) > 3 || rd16(b + 6) != 60 ||
        rd32(b + 8) > 216000)
        goto bad;
    unsigned count = rd16(b + 4), frames = rd32(b + 8);
    size_t at = 12 + count * 12;
    if (at > size)
        goto bad;
    for (unsigned i = 0; i < count; i++) {
        const unsigned char *r = b + 12 + i * 12;
        unsigned w = rd16(r + 2), h = rd16(r + 4);
        if (rd16(r) != i || rd16(r + 6) || rd32(r + 8) != at || !w || !h || w > 512 || h > 512 ||
            at + (size_t)w * h * 4 > size)
            goto bad;
        m->slide[i] = (MediaSprite){w, h, b + at};
        at += (size_t)w * h * 4;
    }
    if (at + (size_t)frames * 15 != size)
        goto bad;
    m->node_storage = b;
    m->slide_count = count;
    m->spectrum_count = frames;
    m->spectrum = b + at;
    return 1;
bad:
    free(b);
    media_view_node_close(m);
    return -1;
}
static float clamp(float x, float a, float b) {
    return x >= a ? (x <= b ? x : b) : a;
}
/* Clip sprite rectangles to the original 320x240 logical view or fixed native
   4:3 panel. Recompute UV after clipping; no viewport stretching. */
static void gpu_rect(MediaSprite a, float x, float y, float w, float h, float d, float u0, float v0,
                     float u1, float v1, float gain, float alpha, int native, int dynamic) {
    if (!media_gpu_ok || !a.rgba || !a.w || !a.h || w <= 0 || h <= 0 || d < .03f || alpha <= 0)
        return;
    float margin = native ? (float)render_viewport_left() : 0,
          maxx = native ? (float)(LV_WIDTH - render_viewport_left()) : (float)W;
    float l = fmaxf(x, margin), r = fminf(x + w, maxx), t = fmaxf(y, 0),
          b = fminf(y + h, native ? LV_HEIGHT : H);
    if (l >= r || t >= b)
        return;
    float lu = clamp(u0 + (u1 - u0) * (l - x) / w, 0, 1),
          ru = clamp(u0 + (u1 - u0) * (r - x) / w, 0, 1);
    float tv = clamp(v0 + (v1 - v0) * (t - y) / h, 0, 1),
          bv = clamp(v0 + (v1 - v0) * (b - y) / h, 0, 1);
    if (!native) {
        l += 52.f;
        r += 52.f;
    }
    HubArt tex = {a.w, a.h, a.rgba};
    const HubGpuVertex p = {l, t, d, lu, tv}, q = {r, t, d, ru, tv}, z = {r, b, d, ru, bv},
                       k = {l, b, d, lu, bv};
    const HubGpuVertex v[3] = {p, q, z}, vv[3] = {p, z, k};
    if (native)
        media_gpu_ok = media_gpu->native_tri(media_gpu->ctx, &tex, v) > 0 &&
                       media_gpu->native_tri(media_gpu->ctx, &tex, vv) > 0;
    else
        media_gpu_ok = media_gpu->tri(media_gpu->ctx, &tex, v, gain, alpha, 0, 0, dynamic) > 0 &&
                       media_gpu->tri(media_gpu->ctx, &tex, vv, gain, alpha, 0, 0, dynamic) > 0;
}
static void crosshair(int x, int y) {
    if (x < 0 || x >= W || y < 0 || y >= H)
        return;
    if (media_gpu) {
        /* One original logical pixel, not a sub-native-thickness GXM line. */
        static const unsigned char grey[4] = {87, 87, 87, 255};
        MediaSprite p = {1, 1, grey};
        gpu_rect(p, (float)x, 0, 1, H, 3, 0, 0, 1, 1, 1, 1, 0, 0);
        gpu_rect(p, 0, (float)y, W, 1, 3, 0, 0, 1, 1, 1, 1, 0, 0);
    } else {
        for (int i = 0; i < H; i++)
            canvas[i * W + x] = 0xff575757;
        for (int i = 0; i < W; i++)
            canvas[y * W + i] = 0xff575757;
    }
}
static void put(int x, int y, const unsigned char *p, float opacity, float shade, int tint) {
    float a = p[3] * opacity / 255.f;
    if (a <= 0)
        return;
    unsigned index = (unsigned)(y * W + x);
    uint32_t q = canvas[index];
    unsigned r =
        (unsigned)(clamp(tint ? 0 : p[0] * shade, 0, 255) * a + (q & 255u) * (1 - a) + .5f);
    unsigned g =
        (unsigned)(clamp(tint ? 0 : p[1] * shade, 0, 255) * a + ((q >> 8) & 255u) * (1 - a) + .5f);
    unsigned b =
        (unsigned)(clamp(tint ? 0 : p[2] * shade, 0, 255) * a + ((q >> 16) & 255u) * (1 - a) + .5f);
    canvas[index] = 0xff000000u | b << 16 | g << 8 | r;
}
static void blit(MediaSprite a, float x, float y, float d, float ww, float hh, float opacity,
                 unsigned sx, unsigned sy, unsigned sw, unsigned sh, int black) {
    if (d <= 0 || ww <= 0 || hh <= 0 || !a.rgba || !sw || !sh)
        return;
    float w = F * ww / d, h = F * hh / d, l = W * .5f + F * x / d - w * .5f,
          t = H * .5f - F * y / d - h * .5f;
    if (media_gpu) {
        gpu_rect(a, l, t, w, h, d, sx / (float)a.w, sy / (float)a.h, (sx + sw) / (float)a.w,
                 (sy + sh) / (float)a.h, black ? 0 : 1, opacity, 0, 0);
        return;
    }
    int x0 = (int)clamp(ceilf(l - .5f), 0, W), x1 = (int)clamp(ceilf(l + w - .5f), 0, W);
    int y0 = (int)clamp(ceilf(t - .5f), 0, H), y1 = (int)clamp(ceilf(t + h - .5f), 0, H);
    unsigned columns[W];
    for (int px = x0; px < x1; px++)
        columns[px] = sx + (unsigned)((px + .5f - l) * sw / w);
    for (int py = y0; py < y1; py++) {
        unsigned v = sy + (unsigned)((py + .5f - t) * sh / h);
        if (v >= a.h)
            continue;
        const unsigned char *tex = a.rgba + (size_t)v * a.w * 4;
        for (int px = x0; px < x1; px++)
            if (columns[px] < a.w)
                put(px, py, tex + columns[px] * 4, opacity, 1, black);
    }
}
static void sprite(MediaSprite a, float x, float y, float d, float k, float opacity) {
    blit(a, x, y, d, a.w * k * .001f, a.h * k * .001f, opacity, 0, 0, a.w, a.h, 0);
}
/* Draw atlas glyphs at the final Vita pixel grid: unlike downsampling to a
 * 320x240 scratch canvas, this retains the source 1px glyph strokes. */
static void text(const MediaView *m, const char *s, unsigned medium, float x, float y, float d,
                 float k, int black, uint32_t *fb, int stride) {
    if (!s || !*s)
        return;
    k *= .001f;
    float f = F * LV_HEIGHT / H;
    unsigned ch = (unsigned char)*s;
    if (ch < 32 || ch > 126)
        ch = '?';
    const uint16_t *g = m->glyph[medium][ch - 32];
    float left = x - g[2] * k * .5f, base = g[4] - g[3] * .5f;
    int panel = render_viewport_left();
    float fx = f * (render_viewport_width() / (float)(LV_HEIGHT * 4 / 3));
    for (unsigned i = 0; s[i] && i < 60; i++) {
        unsigned c = (unsigned char)s[i];
        if (c < 32 || c > 126)
            c = '?';
        g = m->glyph[medium][c - 32];
        if (g[2] && g[3] && c != ' ') {
            MediaSprite a = m->art[medium ? (black ? 0 : 2) : i == 0 ? 1 : 0];
            float w = fx * g[2] * k / d, h = f * g[3] * k / d, l = LV_WIDTH * .5f + fx * left / d,
                  t = LV_HEIGHT * .5f - f * (y + (base + g[3] - g[4]) * k) / d;
            if (media_gpu) {
                if (black == 1) {
                    if (!m->black_glyphs) {
                        media_gpu_ok = 0;
                        return;
                    }
                    a.rgba = m->black_glyphs;
                }
                gpu_rect(a, l, t, w, h, 1, g[0] / (float)a.w, g[1] / (float)a.h,
                         (g[0] + g[2]) / (float)a.w, (g[1] + g[3]) / (float)a.h, 1, 1, 1, 0);
            } else
                for (int py = (int)clamp(ceilf(t - .5f), 0, LV_HEIGHT);
                     py < (int)clamp(ceilf(t + h - .5f), 0, LV_HEIGHT); py++)
                    for (int px = (int)clamp(ceilf(l - .5f), panel, LV_WIDTH - panel);
                         px < (int)clamp(ceilf(l + w - .5f), panel, LV_WIDTH - panel); px++) {
                        unsigned u = g[0] + (unsigned)((px + .5f - l) * g[2] / w),
                                 v = g[1] + (unsigned)((py + .5f - t) * g[3] / h);
                        if (u >= a.w || v >= a.h)
                            continue;
                        const unsigned char *p = a.rgba + ((size_t)v * a.w + u) * 4;
                        float alpha = p[3] / 255.f;
                        uint32_t q = fb[(size_t)py * stride + px];
                        unsigned r = (unsigned)((black == 1 ? 0 : p[0]) * alpha +
                                                (q & 255u) * (1 - alpha) + .5f),
                                 g0 = (unsigned)((black == 1 ? 0 : p[1]) * alpha +
                                                 ((q >> 8) & 255u) * (1 - alpha) + .5f),
                                 b = (unsigned)((black == 1 ? 0 : p[2]) * alpha +
                                                ((q >> 16) & 255u) * (1 - alpha) + .5f);
                        fb[(size_t)py * stride + px] = 0xff000000u | b << 16 | g0 << 8 | r;
                    }
        }
        left += g[2] * k;
    }
}
typedef struct {
    float x, y, d, u, v;
} P;
static float edge(P a, P b, float x, float y) {
    return (x - a.x) * (b.y - a.y) - (y - a.y) * (b.x - a.x);
}
static void triangle(MediaSprite art, P a, P b, P c, float shade) {
    float area = edge(a, b, c.x, c.y);
    if (fabsf(area) < .001f)
        return;
    if (media_gpu) {
        if (media_gpu_ok && a.d >= .03f && b.d >= .03f && c.d >= .03f &&
            fmaxf(a.x, fmaxf(b.x, c.x)) > 0 && fminf(a.x, fminf(b.x, c.x)) < W &&
            fmaxf(a.y, fmaxf(b.y, c.y)) > 0 && fminf(a.y, fminf(b.y, c.y)) < H) {
            HubArt art0 = {art.w, art.h, art.rgba};
            const P p[3] = {a, b, c};
            HubGpuVertex v[3];
            for (unsigned i = 0; i < 3; i++)
                v[i] = (HubGpuVertex){p[i].x + 52, p[i].y, p[i].d, clamp(p[i].u, 0, 1),
                                      clamp(1 - p[i].v, 0, 1)};
            /* Original 24x24 prism/cube textures are fully opaque. */
            media_gpu_ok = media_gpu->tri(media_gpu->ctx, &art0, v, shade, 1, 1, 1, 0) > 0;
        }
        return;
    }
    int l = (int)clamp(floorf(fminf(a.x, fminf(b.x, c.x))), 0, W),
        r = (int)clamp(ceilf(fmaxf(a.x, fmaxf(b.x, c.x))), 0, W);
    int t = (int)clamp(floorf(fminf(a.y, fminf(b.y, c.y))), 0, H),
        bot = (int)clamp(ceilf(fmaxf(a.y, fmaxf(b.y, c.y))), 0, H);
    for (int y = t; y < bot; y++)
        for (int x = l; x < r; x++) {
            float p = edge(b, c, x + .5f, y + .5f) / area, q = edge(c, a, x + .5f, y + .5f) / area,
                  z = 1 - p - q;
            if (p < 0 || q < 0 || z < 0)
                continue;
            float inv = p / a.d + q / b.d + z / c.d, d = 1 / inv;
            unsigned pos = (unsigned)(y * W + x);
            if (d >= depth[pos])
                continue;
            float u = (p * a.u / a.d + q * b.u / b.d + z * c.u / c.d) / inv,
                  v = (p * a.v / a.d + q * b.v / b.d + z * c.v / c.d) / inv;
            unsigned tx = (unsigned)(clamp(u, 0, .999999f) * art.w),
                     ty = (unsigned)(clamp(1 - v, 0, .999999f) * art.h);
            put(x, y, art.rgba + ((size_t)ty * art.w + tx) * 4, 1, shade, 0);
            depth[pos] = d;
        }
}
static P project(float x, float y, float z, float u, float v) {
    return (P){W * .5f + F * x / z, H * .5f - F * y / z, z, u, v};
}
static void prism(const MediaView *m, MediaSprite tex, float x, float y, float d, float angle) {
    P p[18];
    float sn = sinf(angle), cs = cosf(angle);
    for (unsigned i = 0; i < 18; i++) {
        const float *v = m->model[i];
        float xx = (v[0] * cs + v[2] * sn) * .4f, zz = (-v[0] * sn + v[2] * cs) * .4f;
        p[i] = project(x + xx, y + v[1] * .4f, d - zz, v[3], v[4]);
    }
    for (unsigned i = 0; i < 24; i += 3)
        triangle(tex, p[m->indices[i]], p[m->indices[i + 1]], p[m->indices[i + 2]],
                 .63f + .15f * (i % 9) / 3);
}
static void cube(MediaSprite tex, float x, float y, float d, float angle) {
    static const int corners[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                                      {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
    static const unsigned faces[6][4] = {{0, 1, 2, 3}, {5, 4, 7, 6}, {4, 0, 3, 7},
                                         {1, 5, 6, 2}, {3, 2, 6, 7}, {4, 5, 1, 0}};
    P p[8];
    float sn = sinf(angle), cs = cosf(angle);
    for (unsigned i = 0; i < 8; i++) {
        float a = corners[i][0] * .4f, b = corners[i][2] * .4f;
        p[i] = project(x + a * cs + b * sn, y + corners[i][1] * .4f, d + a * sn - b * cs, 0, 0);
    }
    for (unsigned i = 0; i < 6; i++) {
        P a = p[faces[i][0]], b = p[faces[i][1]], c = p[faces[i][2]], d0 = p[faces[i][3]];
        b.u = c.u = 1;
        c.v = d0.v = 1;
        float shade = .55f + (i == 1 || i == 4 ? .25f : 0);
        triangle(tex, a, b, c, shade);
        triangle(tex, a, c, d0, shade);
    }
}

static void idle_slides(const MediaView *m, unsigned ms, unsigned duration, float progress) {
    if (m->slide_count) {
        unsigned i = progress > .70f ? 2 : progress > .35f ? 1 : 0;
        float sy = 1;
        if (i >= m->slide_count)
            i = m->slide_count - 1;
        if (i && progress > .35f) {
            unsigned threshold = (unsigned)(duration * (i == 2 ? .7f : .35f));
            unsigned dt = ms - threshold;
            if (dt < 500) {
                i--;
                sy = 1;
            } else if (dt < 1593) {
                i--;
                sy = 1 - (dt - 500) / 1093.f;
            } else if (dt < 2686)
                sy = (dt - 1593) / 1093.f;
        }
        MediaSprite bg = m->slide[i];
        blit(bg, 0, 0, 6, 3.2768f, 3.2768f * sy, 1, 0, 0, bg.w, bg.h, 0);
    }
}
int media_view_idle_draw(const MediaView *m, unsigned ms, unsigned duration, uint32_t *fb,
                         int stride) {
    if (!m || !duration || !fb || stride < LV_WIDTH)
        return 0;
    for (unsigned i = 0; i < W * H; i++) {
        canvas[i] = 0xff000000u;
        depth[i] = 10000;
    }
    idle_slides(m, ms, duration, clamp((float)ms / duration, 0, 1));
    render_present_4x3(fb, stride, canvas);
    return 1;
}
static int media_scene(const MediaView *m, const Scene *s, Clip *c, unsigned ms, unsigned duration,
                       const char *const *words, uint32_t *fb, int stride) {
    if (!m || !m->storage || !s || (!media_gpu && (!fb || stride < LV_WIDTH)) || !duration)
        return 0;
    const MediaSprite *a = m->art;
    int video = c && c->file;
    if (!media_gpu)
        for (unsigned i = 0; i < W * H; i++) {
            canvas[i] = 0xff000000u;
            depth[i] = 10000;
        }
    if (video && media_gpu) {
        /* Preserve the exact reference 320x240 packed frame (including bars and
     RGB565 expansion), then scale as native scene geometry. No CPU panel
     rasterization or full-screen upload. Frame identity survives repeats,
     pauses and file pointer reuse; decoder failures keep CPU error path. */
        uint32_t f = clip_frame_at_ms(c, ms);
        if (f == UINT32_MAX)
            return -1;
        if (video_generation != c->generation || video_frame != f) {
            if (!clip_draw(c, video_pixels, W, 0, 0, W, H, ms))
                return -1;
            video_generation = c->generation;
            video_frame = f;
            if (++video_token < 0x80000000u)
                video_token = 0x80000000u;
        }
        MediaSprite bg = {W, H, (const unsigned char *)video_pixels};
        gpu_rect(bg, 0, 0, W, H, 6, 0, 0, 1, 1, 1, 1, 0, (int)video_token);
    } else if (video && !clip_draw(c, canvas, W, 0, 0, W, H, ms))
        return -1;
    float progress = clamp((float)ms / duration, 0, 1);
    if (!video)
        idle_slides(m, ms, duration, progress);
    int exit = s->media_left;
    float angle = -s->seconds * .5f;
    static const float qp[4][3] = {
        {-4.7f, -3, 8}, {-4.7f, -3, 9}, {-3.7f, -1.7f, 9}, {-3.7f, -1.7f, 8}};
    static const float qc[4][3] = {
        {-4.7f, -1.7f, 8}, {-4.7f, -1.7f, 9}, {-3.5f, -3, 9}, {-3.5f, -3, 8}};
    for (unsigned i = 0; i < 4; i++) {
        prism(m, a[exit || s->media_side ? 8 : 9], qp[i][0], qp[i][1], qp[i][2],
              i == 3 && !exit ? angle : 0);
        cube(a[exit && !s->media_side ? 9 : 8], qc[i][0], qc[i][1], qc[i][2],
             i == 3 && exit ? angle : 0);
    }

    sprite(a[7], 1.56f, 1.145f, 3, 14, 1);
    sprite(a[4], 1.05f, 1.35f, 3, 13.5f, 1);

    unsigned percent = (unsigned)(progress * 100) / 5;
    unsigned n = percent < 6 ? percent : 6;
    /* Original progress cells appear in five-percent steps; their group
    position glides between those keys rather than jumping each step. */
    float px = .01f + progress * 1.89f;
    for (unsigned i = 0; i < n; i++)
        sprite(a[12 + i], px - .1f * i, 1.32f, 3, 12, 1);
    float wordxy[3][2] = {{0}};
    int drawn_words = 0;
    unsigned text_selected = 0;
    int text_active = 0;
    if (!video) {
        unsigned frame = (unsigned)(s->seconds * 14) % 8;
        blit(a[3], -.7f, .6f, 3, 24 * .015f, 23 * .015f, 1, 24 * frame, 0, 24, 23, 0);
        if (words && words[0] && words[1] && words[2]) {
            static const float layout[6][3][2] = {{{-.7f, .7f}, {.5f, -.55f}, {.85f, -1.08f}},
                                                  {{.03f, -.35f}, {-.08f, .15f}, {.68f, -.8f}},
                                                  {{.84f, -1.08f}, {-.7f, .7f}, {.5f, -.58f}},
                                                  {{.66f, -.82f}, {.015f, -.35f}, {-.08f, .12f}},
                                                  {{.5f, -.55f}, {.85f, -1.08f}, {-.7f, .7f}},
                                                  {{-.08f, .15f}, {.68f, -.8f}, {.03f, -.35f}}};
            unsigned ix = (unsigned)s->media_layout % 6, selected = ix % 3,
                     from = (unsigned)s->media_layout_from % 6;
            float (*xy)[2] = wordxy;
            drawn_words = 1;
            text_selected = selected;
            text_active = s->media_side && (ix == from || s->media_layout_elapsed >= .5f);
            for (unsigned i = 0; i < 3; i++) {
                float dx = layout[ix][i][0] - layout[from][i][0],
                      dy = layout[ix][i][1] - layout[from][i][1];
                float dist = sqrtf(dx * dx + dy * dy),
                      k = dist > 0 ? clamp(s->media_layout_elapsed * 5 / dist, 0, 1) : 1;
                xy[i][0] = layout[from][i][0] + dx * k;
                xy[i][1] = layout[from][i][1] + dy * k;
            }
            float dx = layout[ix][selected][0] - layout[from][from % 3][0],
                  dy = layout[ix][selected][1] - layout[from][from % 3][1];
            float dist = sqrtf(dx * dx + dy * dy),
                  k = dist > 0 ? clamp(s->media_layout_elapsed * 5 / dist, 0, 1) : 1;
            int cross = (int)(W * .5f + F * (layout[from][from % 3][0] + dx * k) / 3),
                cy = (int)(H * .5f - F * (layout[from][from % 3][1] + dy * k) / 3);
            crosshair(cross, cy);
            for (unsigned i = 0; i < 3; i++) {
                int active = s->media_side && i == selected &&
                             (ix == from || s->media_layout_elapsed >= .5f);
                sprite(a[active ? 5 : 6], xy[i][0], xy[i][1], 3, 12.5f, 1);
            }
        }
        if (m->spectrum_count && !s->paused) {
            unsigned i = ms * 60 / 1000;
            if (i >= m->spectrum_count)
                i = m->spectrum_count - 1;
            for (unsigned y = 0; y < 15; y++) {
                unsigned v = m->spectrum[15 * i + y], count = v == 255 ? 4 : v / 64;
                if (count > 4)
                    count = 4;
                for (unsigned j = 0; j < count; j++)
                    sprite(a[j ? 11 : 10], -2.25f + .3f * (j + 1), 1.465f - .21f * y, 3, 13, .5f);
            }
        }
    }
    if (!media_gpu)
        render_present_4x3(fb, stride, canvas);
    if (!s->media_side)
        text(m, exit ? "Exit" : "Play", 0, -1.3f, exit ? -1.3f : -.75f, 3, 14, 0, fb, stride);
    text(m, s->node_name, 1, 1.2f, 1.11f, 3, 11.5f, 0, fb, stride);
    if (drawn_words)
        for (unsigned i = 0; i < 3; i++)
            text(m, words[i], 1, wordxy[i][0] - .75f, wordxy[i][1], 3, 11.5f,
                 (text_active && i == text_selected) ? 2 : 1, fb, stride);
    return 1;
}
int media_view_draw(const MediaView *m, const Scene *s, Clip *c, unsigned ms, unsigned duration,
                    const char *const *words, uint32_t *fb, int stride) {
    if (media_gpu)
        return 0; /* no reentrant backend callback */
    return media_scene(m, s, c, ms, duration, words, fb, stride);
}
int media_view_emit_video_scene(const MediaView *m, const Scene *s, Clip *c, unsigned ms,
                                unsigned duration, const char *const *words,
                                const HubGpuCommands *commands) {
    if (!m || !m->black_glyphs || !commands || !commands->tri || !commands->native_tri || media_gpu)
        return 0;
    media_gpu = commands;
    media_gpu_ok = 1;
    int ok = media_scene(m, s, c, ms, duration, words, NULL, 0) > 0 && media_gpu_ok;
    media_gpu = NULL;
    return ok;
}

int media_view_emit_scene(const MediaView *m, const Scene *s, unsigned ms, unsigned duration,
                          const char *const *words, const HubGpuCommands *commands) {
    return media_view_emit_video_scene(m, s, NULL, ms, duration, words, commands);
}

int media_view_emit_idle_scene(const MediaView *m, Clip *c, unsigned ms, unsigned duration,
                               const HubGpuCommands *commands) {
    if (!m || !commands || !commands->tri || !duration || media_gpu)
        return 0;
    media_gpu = commands;
    media_gpu_ok = 1;
    if (c && c->file) {
        uint32_t f = clip_frame_at_ms(c, ms);
        if (f == UINT32_MAX)
            media_gpu_ok = 0;
        else {
            /* Decode/expand original pixels once per video frame. Fit the exact
      native viewport used by clip_draw, avoiding its full-screen CPU
      scaling and a second reduction to the 320x240 logical canvas. */
            static uint32_t idle_generation, idle_frame = UINT32_MAX;
            if (idle_generation != c->generation || idle_frame != f ||
                video_generation != c->generation) {
                if (!c->width || !c->height || c->width > W || c->height > H ||
                    !clip_draw(c, video_pixels, (int)c->width, 0, 0, (int)c->width, (int)c->height,
                               ms))
                    media_gpu_ok = 0;
                else {
                    idle_generation = video_generation = c->generation;
                    idle_frame = video_frame = f;
                    if (++video_token < 0x80000000u)
                        video_token = 0x80000000u;
                }
            }
            int iw = render_viewport_width(), ih = LV_HEIGHT, ow = iw, oh = ih;
            if (c->pixel_size == 3) {
                if (iw * (int)c->height > ih * (int)c->width)
                    ow = ih * (int)c->width / (int)c->height;
                else
                    oh = iw * (int)c->height / (int)c->width;
                if (ow < 1)
                    ow = 1;
                if (oh < 1)
                    oh = 1;
            }
            MediaSprite bg = {c->width, c->height, (const unsigned char *)video_pixels};
            gpu_rect(bg, ((iw - ow) / 2) * (float)W / iw, ((ih - oh) / 2) * (float)H / ih,
                     ow * (float)W / iw, oh * (float)H / ih, 6, 0, 0, 1, 1, 1, 1, 0,
                     (int)video_token);
        }
    } else
        idle_slides(m, ms, duration, clamp((float)ms / duration, 0, 1));
    int ok = media_gpu_ok;
    media_gpu = NULL;
    return ok;
}
