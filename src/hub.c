/* Site artwork and world geometry, pinned lainTSX 7eb05f5.
   Native low-resolution software renderer; no browser or packaged game assets. */
#include "hub.h"
#include "site_clock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__vita__) || defined(LV_WIDE_QA)
#define W 424
#else
#define W 320
#endif
#define H 240
#define PI 3.14159265359f
#define FOCUS 380.59138f
#define RGB(r, g, b)                                                                               \
    (UINT32_C(0xff000000) | (uint32_t)(b) << 16 | (uint32_t)(g) << 8 | (uint32_t)(r))
typedef struct {
    float x, y, z;
} V;
typedef HubGpuVertex P;
typedef struct {
    float y, z, fy, fz;
} Camera;
static ViewAngles published_view;
static int published_manual_hold;
void hub_set_view_manual_hold(int held) {
    published_manual_hold = held != 0;
}
int hub_view_manual_held(void) {
    return published_manual_hold;
}
void hub_set_view_motion(ViewAngles a) {
    published_view = view_angles_safe(a);
}
ViewAngles hub_get_view_motion(void) {
    return published_view;
}
/* One rigid camera-space rotation for all world primitives, including
   rings, Lain, stars and nodes. Transform (x,y,d) back into camera space,
   rotate, then reproject. The same geometry callbacks implement picking.
   Native HUD remains screen-space. Zero angles skip every operation. */
typedef struct {
    float m[9];
    int active;
} ViewTransform;
static ViewTransform view_transform;
static void set_view_transform(ViewAngles a) {
    a = view_angles_safe(a);
    view_transform.active = a.yaw != 0 || a.pitch != 0 || a.roll != 0;
    if (!view_transform.active)
        return;
    float cy = cosf(a.yaw), sy = sinf(a.yaw), cp = cosf(a.pitch), sp = sinf(a.pitch),
          cr = cosf(a.roll), sr = sinf(a.roll);
    float *m = view_transform.m;
    m[0] = cr * cy - sr * sp * sy;
    m[1] = sr * cp;
    m[2] = -cr * sy - sr * sp * cy;
    m[3] = -sr * cy - cr * sp * sy;
    m[4] = cr * cp;
    m[5] = sr * sy - cr * sp * cy;
    m[6] = cp * sy;
    m[7] = sp;
    m[8] = cp * cy;
}
static P view_point(P p) {
    if (!view_transform.active || p.d < .03f)
        return p;
    const float *m = view_transform.m;
    float x = (p.x - W * .5f) * p.d / FOCUS, y = (H * .5f - p.y) * p.d / FOCUS, d = p.d;
    float rx = m[0] * x + m[1] * y + m[2] * d, ry = m[3] * x + m[4] * y + m[5] * d,
          rz = m[6] * x + m[7] * y + m[8] * d;
    p.d = rz;
    if (rz >= .03f) {
        p.x = W * .5f + FOCUS * rx / rz;
        p.y = H * .5f - FOCUS * ry / rz;
    }
    return p;
}
static uint32_t canvas[W * H];
static float zbuf[W * H];
/* Rendering is invoked on the sole game/render thread. Never retain these
   callbacks beyond hub_emit_scene(), nor access canvas from the backend. */
static const HubGpuCommands *gpu;
static int gpu_ok, gpu_dynamic;
/* One point query uses the real synchronous geometry callbacks. This
   pointer is NULL in ordinary rendered frames. */
typedef struct {
    float x, y, screen_x, screen_y, depth;
    int floor, slot, segment;
    const RenderNode *node;
} PointPick;
static PointPick *point_pick;
static int emit_triangle(const HubArt *a, P p, P q, P r, float gain, float alpha, int depth,
                         int write) {
    if (!gpu)
        return 0;
    if (gpu_ok && p.d >= .03f && q.d >= .03f && r.d >= .03f && fmaxf(p.x, fmaxf(q.x, r.x)) > 0 &&
        fminf(p.x, fminf(q.x, r.x)) < W && fmaxf(p.y, fmaxf(q.y, r.y)) > 0 &&
        fminf(p.y, fminf(q.y, r.y)) < H) {
        const P vertices[3] = {p, q, r};
        gpu_ok = gpu->tri(gpu->ctx, a, vertices, gain, alpha, depth, write, gpu_dynamic) > 0;
    }
    return 1;
}
static const unsigned static_dims[8][2] = {{32, 64}, {128, 8},   {135, 15},  {248, 7},
                                           {255, 7}, {256, 136}, {256, 136}, {256, 136}};
static unsigned rd16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
    return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
static float rf(const unsigned char *p) {
    uint32_t b = rd32(p);
    float x;
    memcpy(&x, &b, 4);
    return x;
}
static float clamp(float v, float a, float b) {
    return v >= a ? (v <= b ? v : b) : a;
}
static float frac(float v) {
    return v - floorf(v);
}
void hub_close(Hub *h) {
    if (h) {
        motion_close(&h->movement);
        motion_close(&h->idle_motion);
        motion_close(&h->selection);
        free(h->medium_readable);
        free(h->storage);
        memset(h, 0, sizeof *h);
    }
}
int hub_load(Hub *h, const char *root) {
    hub_close(h);
    if (!root || strlen(root) > 430)
        return -1;
    char path[480];
    snprintf(path, sizeof path, "%s/special/hub.lvh", root);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fseek(f, 0, SEEK_END) == 0;
    long len = ok ? ftell(f) : -1;
    if (len < 860 || len > 24 * 1024 * 1024 || fseek(f, 0, SEEK_SET)) {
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
    if (!ok || memcmp(data, "LVH1", 4) || rd16(data + 4) != 71 || rd16(data + 6))
        goto bad;
    size_t off = 8 + 71 * 12;
    for (unsigned i = 0; i < 71; i++) {
        const unsigned char *p = data + 8 + 12 * i;
        unsigned w = rd16(p + 2), hh = rd16(p + 4);
        unsigned ew = i < 8    ? static_dims[i][0]
                      : i < 29 ? 64
                      : i < 33 ? 352
                               : 4096,
                 eh = i < 8    ? static_dims[i][1]
                      : i < 29 ? 32
                      : i < 33 ? 367
                               : 24;
        if (rd16(p) != i || w != ew || hh != eh || rd16(p + 6) || rd32(p + 8) != off ||
            off + (size_t)w * hh * 4 > (size_t)len)
            goto bad;
        h->sprites[i] = (HubArt){w, hh, data + off};
        off += (size_t)w * hh * 4;
    }
    if (off + 2 * 95 * 10 + 716 * 69 + 12 * 12 + 24 != (size_t)len)
        goto bad;
    for (unsigned k = 0; k < 2; k++)
        for (unsigned i = 0; i < 95; i++) {
            uint16_t *g = h->glyph[k][i];
            for (unsigned j = 0; j < 5; j++) {
                g[j] = (uint16_t)rd16(data + off);
                off += 2;
            }
            if (g[0] + g[2] > 256 || g[1] + g[3] > 136 || g[4] > g[3])
                goto bad;
        }
    h->titles = data + off;
    for (unsigned i = 0; i < 716; i++) {
        const unsigned char *p = data + off + 69 * i;
        if (p[4] != 'a' && p[4] != 'b')
            goto bad;
        for (unsigned j = 0; j < 4; j++)
            if (p[j] < '0' || p[j] > '9')
                goto bad;
        if (i && memcmp(p - 69, p, 5) == 0)
            goto bad;
        if (!memchr(p + 5, 0, 64))
            goto bad;
        for (unsigned j = 0; j < 64 && p[5 + j]; j++)
            if (p[5 + j] < 32 || p[5 + j] > 126)
                goto bad;
    }
    off += 716 * 69;
    for (unsigned i = 0; i < 12; i++)
        for (unsigned j = 0; j < 3; j++) {
            float x = rf(data + off);
            off += 4;
            if (!isfinite(x) || fabsf(x) > .1f)
                goto bad;
            h->crystal[i][j] = x;
        }
    for (unsigned i = 0; i < 12; i++) {
        h->indices[i] = (uint16_t)rd16(data + off);
        off += 2;
        if (h->indices[i] >= 12)
            goto bad;
    }
    h->storage = data;
#if defined(__vita__) || defined(LV_WIDE_QA)
    /* Same original glyph shapes, alpha and black shadow; a modest
       luminance lift on original teal ink improves small OLED contrast. */
    const HubArt *font = &h->sprites[7];
    size_t bytes = (size_t)font->w * font->h * 4;
    h->medium_readable = malloc(bytes);
    if (h->medium_readable) {
        memcpy(h->medium_readable, font->rgba, bytes);
        for (size_t j = 0; j < bytes; j += 4) {
            unsigned char *p = h->medium_readable + j;
            if (p[3] && p[0] == 0 && p[1] == 173 && p[2] == 123) {
                p[1] = 224;
                p[2] = 159;
            }
        }
    }
#endif
    (void)motion_load(&h->movement, root);
    return 1;
bad:
    free(data);
    memset(h, 0, sizeof *h);
    return -1;
}
void hub_start_intro(Hub *h) {
    if (h->storage) {
        h->intro = 1;
        h->intro_ms = 0;
        h->paused = 0;
    }
}
void hub_tick(Hub *h, int dt) {
    if (!h->intro || dt < 0)
        return;
    if (dt > 1000) {
        h->paused = 1;
        return;
    }
    if (h->paused)
        return;
    h->intro_ms += (uint32_t)dt;
    uint32_t end = site_clock_ms(LV_SITE_INTRO_LOOPS);
    if (h->intro_ms >= end) {
        h->intro_ms = end;
        h->intro = 0;
    }
}
/* Packet 54: exactly 48 references to source ID636, then ID637 and
   ID638. site_cam_path_step separately evaluates t=0..50 and clears
   the action busy flag on the following loop. While waiting, original
   lain_anim_play_sequence returns to default packet 9 (source ID0). */
unsigned hub_intro_frame_id(const Hub *h) {
    return site_intro_frame_id(h->intro_ms);
}
static unsigned intro_art(const Hub *h) {
    unsigned id = hub_intro_frame_id(h);
    return id ? 29u + id - 636u : 32u;
}
static Camera camera(const Scene *s, uint32_t age, int intro) {
    if (intro) {
        /* Original EXE viewpoint positions:
           intro=(0,-17000,0), middle=(0,-2000,-750),
           map=(0,0,-1750). Preserve the existing native viewport endpoints
           and evaluate its exact relative quadratic Bezier continuously.
           Keep packet IDs and the 52-loop completion clock discrete;
           only the visual camera/ring projection uses the fractional age.
           Native coordinates/lights are still approximate,
           not the original GTE projection. */
        float u = clamp((float)age * (1000.f / (50.f * LV_SITE_LOOP_US)), 0, 1), q = 1 - u;
        float cy = 25.f * q * q + 2 * q * u * (25.f * 2000.f / 17000.f);
        float cz = -2.5f * q * q + 2 * q * u * (-2.5f * 1000.f / 1750.f);
        float dist = hypotf(cy, 4 + cz);
        return (Camera){cy, cz, -cy / dist, (-4 - cz) / dist};
    }
    return (Camera){0, 0, sinf(s->tilt * .1f), -cosf(s->tilt * .1f)};
}
typedef struct {
    float c, s;
} Rot;
static Rot rotation(float angle) {
    return (Rot){cosf(angle), sinf(angle)};
}
static V rotate(V p, Rot r) {
    return (V){p.x * r.c + p.z * r.s, p.y, -p.x * r.s + p.z * r.c};
}
static V ry(V p, float a) {
    return rotate(p, rotation(a));
}
static P project(Camera c, V p, float u, float v) {
    float y = p.y - c.y, z = p.z - c.z, d = y * c.fy + z * c.fz;
    float h = -y * c.fz + z * c.fy;
    float sd = fmaxf(.01f, d);
    return (P){W * .5f + p.x * FOCUS / sd, H * .5f - h * FOCUS / sd, d, u, v};
}
static float edge(P a, P b, float x, float y) {
    return (x - a.x) * (b.y - a.y) - (y - a.y) * (b.x - a.x);
}
static const unsigned char *sample(const HubArt *a, float u, float v) {
    unsigned x = (unsigned)(clamp(u, 0, .999999f) * a->w),
             y = (unsigned)(clamp(v, 0, .999999f) * a->h);
    return a->rgba + ((size_t)y * a->w + x) * 4;
}
static inline void blend(unsigned i, const unsigned char *p, float gain, float alpha) {
    if (p[3] == 255 && gain == 1.f && alpha == 1.f) {
        canvas[i] = RGB(p[0], p[1], p[2]);
        return;
    }
    float a = alpha * p[3] / 255.f;
    if (a <= 0)
        return;
    uint32_t q = canvas[i];
    unsigned r = (unsigned)(clamp(gain * p[0], 0, 255) * a + (q & 255u) * (1 - a) + .5f);
    unsigned g = (unsigned)(clamp(gain * p[1], 0, 255) * a + ((q >> 8) & 255u) * (1 - a) + .5f);
    unsigned b = (unsigned)(clamp(gain * p[2], 0, 255) * a + ((q >> 16) & 255u) * (1 - a) + .5f);
    canvas[i] = RGB(r, g, b);
}
#if defined(__vita__) || defined(LV_FAST_QA)
static inline void blend_fast(unsigned i, const unsigned char *p, unsigned g, unsigned a) {
    if (!p[3])
        return;
    unsigned opacity = (a * p[3] + 127u) / 255u;
    if (opacity == 256 && g == 256) {
        canvas[i] = RGB(p[0], p[1], p[2]);
        return;
    }
    unsigned r = (g * p[0] + 128u) >> 8, gr = (g * p[1] + 128u) >> 8, b = (g * p[2] + 128u) >> 8;
    if (r > 255)
        r = 255;
    if (gr > 255)
        gr = 255;
    if (b > 255)
        b = 255;
    uint32_t q = canvas[i];
    unsigned inv = 256 - opacity;
    canvas[i] = RGB((r * opacity + (q & 255u) * inv + 128u) >> 8,
                    (gr * opacity + ((q >> 8) & 255u) * inv + 128u) >> 8,
                    (b * opacity + ((q >> 16) & 255u) * inv + 128u) >> 8);
}
static void tri(const HubArt *a, P p, P q, P r, float gain, float alpha, int depth, int write) {
    if (view_transform.active) {
        p = view_point(p);
        q = view_point(q);
        r = view_point(r);
    }
    if (emit_triangle(a, p, q, r, gain, alpha, depth, write))
        return;
    if (p.d < .03f || q.d < .03f || r.d < .03f)
        return;
    float det = edge(p, q, r.x, r.y);
    if (fabsf(det) < 1e-7f)
        return;
    float inv = 1.f / det;
    unsigned g = (unsigned)(gain * 256.f + .5f), alpha8 = (unsigned)(alpha * 256.f + .5f);
    int x0 = (int)clamp(floorf(fminf(p.x, fminf(q.x, r.x))), 0, W),
        x1 = (int)clamp(ceilf(fmaxf(p.x, fmaxf(q.x, r.x))), 0, W);
    int y0 = (int)clamp(floorf(fminf(p.y, fminf(q.y, r.y))), 0, H),
        y1 = (int)clamp(ceilf(fmaxf(p.y, fmaxf(q.y, r.y))), 0, H);
    if (x0 >= x1 || y0 >= y1)
        return;
    float da = (r.y - q.y) * inv, db = (p.y - r.y) * inv;
    float pa = 1.f / p.d, pb = 1.f / q.d, pc = 1.f / r.d;
    float au = p.u * pa - r.u * pc, bu = q.u * pb - r.u * pc;
    float av = p.v * pa - r.v * pc, bv = q.v * pb - r.v * pc;
    float dd = da * (pa - pc) + db * (pb - pc), du = da * au + db * bu, dv = da * av + db * bv;
    for (int y = y0; y < y1; y++) {
        float a1 = edge(q, r, x0 + .5f, y + .5f) * inv, a2 = edge(r, p, x0 + .5f, y + .5f) * inv;
        float iz = pc + a1 * (pa - pc) + a2 * (pb - pc), iu = r.u * pc + a1 * au + a2 * bu,
              iv = r.v * pc + a1 * av + a2 * bv;
        unsigned i = (unsigned)(y * W + x0);
        for (int x = x0; x < x1; x++, i++, a1 += da, a2 += db, iz += dd, iu += du, iv += dv) {
            if (a1 < 0 || a2 < 0 || 1 - a1 - a2 < 0 || iz <= 0)
                continue;
            if (depth && iz <= zbuf[i])
                continue;
            float k = 1.f / iz;
            const unsigned char *col = sample(a, iu * k, iv * k);
            if (!col[3])
                continue;
            blend_fast(i, col, g, alpha8);
            if (write && col[3] > 127)
                zbuf[i] = iz;
        }
    }
}
#else
static void tri(const HubArt *a, P p, P q, P r, float gain, float alpha, int depth, int write) {
    if (view_transform.active) {
        p = view_point(p);
        q = view_point(q);
        r = view_point(r);
    }
    if (emit_triangle(a, p, q, r, gain, alpha, depth, write))
        return;
    if (p.d < .03f || q.d < .03f || r.d < .03f)
        return;
    float d = edge(p, q, r.x, r.y);
    if (fabsf(d) < 1e-7f)
        return;
    int x0 = (int)clamp(floorf(fminf(p.x, fminf(q.x, r.x))), 0, W),
        x1 = (int)clamp(ceilf(fmaxf(p.x, fmaxf(q.x, r.x))), 0, W);
    int y0 = (int)clamp(floorf(fminf(p.y, fminf(q.y, r.y))), 0, H),
        y1 = (int)clamp(ceilf(fmaxf(p.y, fmaxf(q.y, r.y))), 0, H);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float a1 = edge(q, r, x + .5f, y + .5f) / d, a2 = edge(r, p, x + .5f, y + .5f) / d,
                  a3 = 1 - a1 - a2;
            if (a1 < 0 || a2 < 0 || a3 < 0)
                continue;
            float k = 1 / (a1 / p.d + a2 / q.d + a3 / r.d);
            unsigned i = (unsigned)(y * W + x);
            if (depth && k >= zbuf[i])
                continue;
            float u = (a1 * p.u / p.d + a2 * q.u / q.d + a3 * r.u / r.d) * k,
                  v = (a1 * p.v / p.d + a2 * q.v / q.d + a3 * r.v / r.d) * k;
            const unsigned char *col = sample(a, u, v);
            if (!col[3])
                continue;
            blend(i, col, gain, alpha);
            if (write && col[3] > 127)
                zbuf[i] = k;
        }
}
#endif
static void quad(Camera c, HubArt a, V center, float width, float height, float rotate, float gain,
                 float alpha, int depth, int write) {
    V dx = ry((V){width * .5f, 0, 0}, rotate);
    P p = project(c, (V){center.x - dx.x, center.y + height * .5f, center.z - dx.z}, 0, 0);
    P q = project(c, (V){center.x + dx.x, center.y + height * .5f, center.z + dx.z}, 1, 0);
    P r = project(c, (V){center.x + dx.x, center.y - height * .5f, center.z + dx.z}, 1, 1);
    P s = project(c, (V){center.x - dx.x, center.y - height * .5f, center.z - dx.z}, 0, 1);
    tri(&a, p, q, r, gain, alpha, depth, write);
    tri(&a, p, r, s, gain, alpha, depth, write);
}
static void billboard(HubArt a, float x, float y, float d, float width, float height, float gain,
                      float opacity, int flip, int depth, int write) {
    float l = W * .5f + FOCUS * (x - width * .5f) / d, t = H * .5f - FOCUS * (y + height * .5f) / d;
    float sw = FOCUS * width / d, sh = FOCUS * height / d;
    if (gpu || view_transform.active) {
        P p = {l, t, d, flip ? 1 : 0, 0}, q = {l + sw, t, d, flip ? 0 : 1, 0};
        P r = {l + sw, t + sh, d, flip ? 0 : 1, 1}, s = {l, t + sh, d, flip ? 1 : 0, 1};
        if (view_transform.active) {
            tri(&a, p, q, r, gain, opacity, depth, write);
            tri(&a, p, r, s, gain, opacity, depth, write);
        } else {
            (void)emit_triangle(&a, p, q, r, gain, opacity, depth, write);
            (void)emit_triangle(&a, p, r, s, gain, opacity, depth, write);
        }
        return;
    }
    int x0 = (int)clamp(ceilf(l - .5f), 0, W), x1 = (int)clamp(ceilf(l + sw - .5f), 0, W);
    int y0 = (int)clamp(ceilf(t - .5f), 0, H), y1 = (int)clamp(ceilf(t + sh - .5f), 0, H);
    unsigned columns[W];
#if defined(__vita__) || defined(LV_FAST_QA)
    float id = 1.f / d;
    unsigned g = (unsigned)(gain * 256.f + .5f), alpha8 = (unsigned)(opacity * 256.f + .5f);
#endif
    for (int xx = x0; xx < x1; xx++) {
        float u = (xx + .5f - l) / sw;
        if (flip)
            u = 1 - u;
        columns[xx] = (unsigned)(clamp(u, 0, .999999f) * a.w);
    }
    for (int yy = y0; yy < y1; yy++) {
        unsigned row = (unsigned)(clamp((yy + .5f - t) / sh, 0, .999999f) * a.h);
        const unsigned char *tex = a.rgba + (size_t)row * a.w * 4;
        for (int xx = x0; xx < x1; xx++) {
            unsigned i = (unsigned)(yy * W + xx);
#if defined(__vita__) || defined(LV_FAST_QA)
            if (depth && id <= zbuf[i])
                continue;
#else
            if (depth && d >= zbuf[i])
                continue;
#endif
            const unsigned char *p = tex + columns[xx] * 4;
            if (!p[3])
                continue;
#if defined(__vita__) || defined(LV_FAST_QA)
            blend_fast(i, p, g, alpha8);
#else
            blend(i, p, gain, opacity);
#endif
            if (write && p[3] > 127) {
#if defined(__vita__) || defined(LV_FAST_QA)
                zbuf[i] = id;
#else
                zbuf[i] = d;
#endif
            }
        }
    }
}
/* The same angular paths are used for every floor's rings in a frame.
   Cache only exact sin/cos/lighting inputs; preserve original operation
   order, geometry, depth testing, alpha and triangle submission. */
typedef struct {
    float sn[65], cs[65], shade[64];
} RingPath;
static void ring_path(RingPath *p, float angle, int shade) {
    for (unsigned j = 0; j <= 64; j++) {
        float u = (float)j / 64, t = u * 2 * PI + angle;
        p->sn[j] = sinf(t);
        p->cs[j] = cosf(t);
        if (j < 64) {
            float v = (float)(j + 1) / 64, s = v * 2 * PI + angle;
            p->shade[j] = shade ? .6f + .4f * fabsf(cosf((t + s) * .5f)) : 1.f;
        }
    }
}
static void ring(Camera c, HubArt a, float cy, float cz, float radius, float height,
                 const RingPath *path, float gain, float opacity, int shade) {
    /* Consecutive faces share exactly the two projected edge vertices.
       Carry them forward instead of redoing floating-point division and
       projection twice. Keep original UVs, arithmetic, and draw order. */
    V p = {radius * path->sn[0], cy + height * .5f, cz + radius * path->cs[0]};
    V k = p;
    k.y -= height;
    P p1 = project(c, p, 0, 0), p4 = project(c, k, 0, 1);
    for (unsigned j = 0; j < 64; j++) {
        float v = (float)(j + 1) / 64;
        V q = {radius * path->sn[j + 1], cy + height * .5f, cz + radius * path->cs[j + 1]};
        V r = q;
        r.y -= height;
        P p2 = project(c, q, v, 0), p3 = project(c, r, v, 1);
        float tone = shade ? gain * path->shade[j] : gain;
        tri(&a, p1, p2, p3, tone, opacity, 1, opacity == 1);
        tri(&a, p1, p3, p4, tone, opacity, 1, opacity == 1);
        p1 = p2;
        p4 = p3;
    }
}
static unsigned node_art(const RenderNode *n, int active) {
    int kind = n->type == 0   ? 0
               : n->type == 2 ? 1
               : n->type == 3 ? 2
               : n->type == 4 ? 3
               : n->type == 5 ? 4
               : n->type == 7 ? 5
                              : 6;
    return 8u + kind * 3u + (active ? 1 : n->status == 2 ? 2 : 0);
}
static V node_position(const Scene *s, const RenderNode *n) {
    float a = (float)(n->slot % 8) * PI * .25f;
    V v = {1.3f * cosf(a), (n->floor - s->hub_floor) * 1.5f - .33f + (n->slot / 8) * .33f,
           1.3f * sinf(a)};
    v = ry(v, s->yaw - 5 * PI / 8);
    v.z -= 3.2f;
    return v;
}
typedef struct {
    float x, z, angle;
} NodeRot;
static void node_rots(NodeRot out[8], const Scene *s) {
    /* The original ring positions and billboard angles depend only on
       segment and camera yaw, not on floor, layer or access state. */
    for (unsigned i = 0; i < 8; i++) {
        RenderNode n = {.slot = (int)i, .floor = s->floor};
        V p = node_position(s, &n);
        float a = i * PI * .25f;
        out[i] = (NodeRot){p.x, p.z, -atan2f(-sinf(a), -cosf(a)) - PI * .5f + s->yaw - 5 * PI / 8};
    }
}
static void node(Camera c, const Hub *h, const Scene *s, const RenderNode *n,
                 const NodeRot rots[8]) {
    NodeRot r = rots[n->slot % 8];
    V p = {r.x, (n->floor - s->hub_floor) * 1.5f - .33f + (n->slot / 8) * .33f, r.z};
    int active = n->floor == s->floor && n->slot == s->slot;
    float gain = n->status == 0 ? .55f : active ? 1.1f : .8f;
    if (point_pick)
        point_pick->node = n;
    quad(c, h->sprites[node_art(n, active)], p, .34f, .17f, r.angle, gain, 1, 1, 1);
    if (point_pick)
        point_pick->node = NULL;
}
static void crystal_geometry(V local[12], const Hub *h, Rot yaw) {
    for (unsigned i = 0; i < 12; i++) {
        const float *v = h->crystal[i];
        V q = ry((V){5 * v[0], 10 * v[1], 5 * v[2]}, -1.1f);
        q.x -= 1;
        q.z += .4f;
        q = rotate(q, yaw);
        q.z -= 3.2f;
        local[i] = q;
    }
}
static void crystal(Camera c, const Hub *h, const V local[12], float cy) {
    static const unsigned char color[] = {5, 250, 209, 255};
    HubArt a = {1, 1, color};
    P p[12];
    for (unsigned i = 0; i < 12; i++) {
        V q = local[i];
        q.y += cy - .6f;
        p[i] = project(c, q, 0, 0);
    }
    for (unsigned i = 0; i < 12; i += 3)
        tri(&a, p[h->indices[i]], p[h->indices[i + 1]], p[h->indices[i + 2]], .65f + (i % 6) * .08f,
            1, 1, 1);
}
static void line(P a, P b, uint32_t color) {
    if (view_transform.active) {
        a = view_point(a);
        b = view_point(b);
    }
    if (a.d < .03f || b.d < .03f)
        return;
    if (gpu) {
        if (gpu_ok && fmaxf(a.x, b.x) > 0 && fminf(a.x, b.x) < W && fmaxf(a.y, b.y) > 0 &&
            fminf(a.y, b.y) < H)
            gpu_ok = gpu->line(gpu->ctx, &a, &b, color) > 0;
        return;
    }
    float dx = b.x - a.x, dy = b.y - a.y;
    int steps = (int)clamp(ceilf(fmaxf(fabsf(dx), fabsf(dy))), 1, 1200);
    for (int j = 0; j <= steps; j++) {
        float t = (float)j / steps;
        int x = (int)(a.x + dx * t), y = (int)(a.y + dy * t);
        if ((unsigned)x < W && (unsigned)y < H)
            canvas[y * W + x] = color;
    }
}
static uint32_t rand32(uint32_t *s) {
    *s = *s * UINT32_C(1664525) + UINT32_C(1013904223);
    return *s;
}
static void stars(Camera c, float seconds, int intro) {
    uint32_t state = intro ? 44 : 4, speed = 55;
    const uint32_t colors[] = {RGB(10, 15, 130), RGB(0, 180, 200), RGB(210, 220, 225)};
    for (unsigned i = 0; i < (intro ? 135u : 28u); i++) {
        float x = rand32(&state) * 1e-9f, y = rand32(&state) * 1e-10f, z = rand32(&state) * 1e-9f;
        float v = 1 + rand32(&speed) * (4.f / 4294967295.f);
        V a, b;
        if (intro) {
            unsigned k = i % 3;
            y *= k == 0 ? 1 : k == 1 ? 15 : 20;
            a = (V){x - 2.3f, y - 8 + seconds * v * 4, z - 4};
            b = a;
            b.y += 3;
        } else {
            float t = frac((y + seconds * v) / 16) * 16;
            a = (V){(i < 14 ? 8 - t : -12.5f + t), -1.5f + z * .4f, -16 + x};
            b = a;
            b.x += i < 14 ? -3 : 3;
        }
        line(project(c, a, 0, 0), project(c, b, 0, 0),
             colors[intro ? i / 45
                          : (i % 14 < 8    ? 0
                             : i % 14 < 12 ? 1
                                           : 2)]);
    }
}
static void bg(const Hub *h, Camera c, float y) {
    P p = project(c, (V){0, y, -3.5f}, 0, 0);
    if (p.d > .03f) {
        float x = (p.x - W * .5f) * p.d / FOCUS, yy = (H * .5f - p.y) * p.d / FOCUS;
        billboard(h->sprites[0], x, yy, p.d, 10, .65f, 1, 1, 0, 0, 0);
    }
}
static void gray_lines(Camera c, float t) {
    static const unsigned char col[] = {211, 211, 211, 204};
    HubArt a = {1, 1, col};
    for (int i = 0; i < 7; i++) {
        float theta = i * 2 * PI / 7 + t * 1.2f;
        quad(c, a, (V){.6f * cosf(theta), 0, -3.8f + .15f * sinf(theta)}, .02f, 20, -t, .4f, .2f, 1,
             0);
    }
}
#if !defined(__vita__) && !defined(LV_WIDE_QA)
static void text_run(const Hub *h, const char *text, int medium, float x, float y, float d, float k,
                     int orange) {
    if (!text || gpu)
        return;
    unsigned first = (unsigned char)*text;
    unsigned ci = first >= 32 && first < 127 ? first - 32 : 0;
    const uint16_t *gf = h->glyph[medium][ci];
    float base = gf[4] - gf[3] * .5f;
    float left = x - gf[2] * k * .5f;
    for (unsigned n = 0; text[n] && n < 60; n++) {
        unsigned a = (unsigned char)text[n];
        if (a < 32 || a >= 127)
            a = '?';
        const uint16_t *g = h->glyph[medium][a - 32];
        if (!g[2] || !g[3])
            continue;
        if (a != ' ') {
            HubArt atlas = h->sprites[medium ? 7 : orange && n == 0 ? 6 : 5];
            /* Atlas sample using cropped glyph rows without changing pixels. */
            float w = g[2] * k, he = g[3] * k, cx = left + w * .5f,
                  cy = y + (base + g[3] * .5f - g[4]) * k;
            float lx = W * .5f + FOCUS * (cx - w * .5f) / d,
                  ty = H * .5f - FOCUS * (cy + he * .5f) / d;
            float sw = FOCUS * w / d, sh = FOCUS * he / d;
            int x0 = (int)clamp(ceilf(lx - .5f), 0, W), x1 = (int)clamp(ceilf(lx + sw - .5f), 0, W);
            int y0 = (int)clamp(ceilf(ty - .5f), 0, H), y1 = (int)clamp(ceilf(ty + sh - .5f), 0, H);
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    unsigned u = g[0] + (unsigned)((xx + .5f - lx) * g[2] / sw),
                             v = g[1] + (unsigned)((yy + .5f - ty) * g[3] / sh);
                    if (u < atlas.w && v < atlas.h)
                        blend((unsigned)(yy * W + xx), atlas.rgba + ((size_t)v * atlas.w + u) * 4,
                              1, 1);
                }
        }
        left += g[2] * k;
    }
}
#else
/* Final native-pixel UI. Original bevels/connectors and original glyph
   atlases, with fractional world anchors mapped to native screen pixels.
   The GPU and CPU fallback consume identical clipped rectangles. */
typedef struct {
    uint32_t *fb;
    int stride;
    const HubGpuCommands *cmd;
    int ok;
} NativeHud;
static void native_rect(NativeHud *out, const HubArt *a, float x, float y, float w, float h,
                        float u0, float v0, float u1, float v1) {
    if (!out->ok || !a || !a->rgba || w <= 0 || h <= 0)
        return;
    float margin = render_fullscreen() ? 0.f : (LV_WIDTH - LV_HEIGHT * 4 / 3) * .5f;
    float l = fmaxf(x, margin), t = fmaxf(y, 0), r = fminf(x + w, LV_WIDTH - margin),
          b = fminf(y + h, LV_HEIGHT);
    if (l >= r || t >= b)
        return;
    float lu = u0 + (u1 - u0) * (l - x) / w, ru = u0 + (u1 - u0) * (r - x) / w;
    float tv = v0 + (v1 - v0) * (t - y) / h, bv = v0 + (v1 - v0) * (b - y) / h;
    if (out->cmd && out->cmd->native_tri) {
        const P p = {l, t, 1, lu, tv}, q = {r, t, 1, ru, tv}, z = {r, b, 1, ru, bv},
                k = {l, b, 1, lu, bv};
        const P v[3] = {p, q, z}, vv[3] = {p, z, k};
        out->ok = out->cmd->native_tri(out->cmd->ctx, a, v) > 0 &&
                  out->cmd->native_tri(out->cmd->ctx, a, vv) > 0;
        return;
    }
    if (!out->fb)
        return;
    int x0 = (int)ceilf(l - .5f), x1 = (int)ceilf(r - .5f), y0 = (int)ceilf(t - .5f),
        y1 = (int)ceilf(b - .5f);
    float du = (u1 - u0) / w, dv = (v1 - v0) / h;
    unsigned columns[LV_WIDTH];
    for (int xx = x0; xx < x1; xx++)
        columns[xx] = (unsigned)(clamp(u0 + (xx + .5f - x) * du, 0, .999999f) * a->w);
    for (int yy = y0; yy < y1; yy++) {
        unsigned row = (unsigned)(clamp(v0 + (yy + .5f - y) * dv, 0, .999999f) * a->h);
        for (int xx = x0; xx < x1; xx++) {
            const unsigned char *p = a->rgba + ((size_t)row * a->w + columns[xx]) * 4;
            unsigned alpha = p[3];
            if (!alpha)
                continue;
            uint32_t *d = out->fb + (size_t)yy * out->stride + xx;
            if (alpha == 255) {
                *d = RGB(p[0], p[1], p[2]);
                continue;
            }
            if (!(*d >> 24)) {
                *d =
                    ((uint32_t)alpha << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
                continue;
            }
            unsigned inv = 255 - alpha;
            *d = RGB((p[0] * alpha + (*d & 255u) * inv + 127u) / 255u,
                     (p[1] * alpha + ((*d >> 8) & 255u) * inv + 127u) / 255u,
                     (p[2] * alpha + ((*d >> 16) & 255u) * inv + 127u) / 255u);
        }
    }
}
static void native_art(NativeHud *out, const HubArt *a, float cx, float cy, float scale, int flip) {
    float w = a->w * scale, h = a->h * scale;
    native_rect(out, a, cx - w * .5f, cy - h * .5f, w, h, flip ? 1 : 0, 0, flip ? 0 : 1, 1);
}
static float glyph_width(const Hub *h, int medium, const char *text) {
    float w = 0;
    if (text)
        for (unsigned n = 0; text[n] && n < 64; n++) {
            unsigned c = (unsigned char)text[n];
            if (c < 32 || c >= 127)
                c = '?';
            w += h->glyph[medium][c - 32][2];
        }
    return w;
}
static void native_text(NativeHud *out, const Hub *h, const char *text, int medium, float left,
                        float center_y, float scale, int orange) {
    if (!text || !*text || scale <= 0)
        return;
    unsigned first = (unsigned char)*text, ci = first >= 32 && first < 127 ? first - 32 : 0;
    const uint16_t *gf = h->glyph[medium][ci];
    float base = gf[4] - gf[3] * .5f;
    for (unsigned n = 0; text[n] && n < 64; n++) {
        unsigned c = (unsigned char)text[n];
        if (c < 32 || c >= 127)
            c = '?';
        const uint16_t *g = h->glyph[medium][c - 32];
        if (!g[2] || !g[3])
            continue;
        if (c != ' ') {
            HubArt atlas = h->sprites[medium ? 7 : orange && n == 0 ? 6 : 5];
            if (medium && h->medium_readable)
                atlas.rgba = h->medium_readable;
            float top = center_y - (base + g[3] - g[4]) * scale;
            native_rect(out, &atlas, left, top, g[2] * scale, g[3] * scale, (float)g[0] / atlas.w,
                        (float)g[1] / atlas.h, (float)(g[0] + g[2]) / atlas.w,
                        (float)(g[1] + g[3]) / atlas.h);
        }
        left += g[2] * scale;
    }
}

#endif
static const char *title_for(const Hub *h, const char *id) {
    if (!id || strlen(id) != 5)
        return "";
    for (unsigned i = 0; i < 716; i++) {
        const unsigned char *p = h->titles + i * 69;
        if (!memcmp(p, id, 5))
            return (const char *)p + 5;
    }
    return "";
}
static void hud(const Hub *h, const Scene *s) {
    int row = 2 - s->slot / 8, col = s->hub_col;
    float xs[] = {-1, -.43f, .73f, 1.28f}, ys[] = {.71f, -.14f, -1};
    float y = ys[row] + ((col == 1 || col == 2) ? (row == 0 ? -.45f : row == 2 ? .46f : 0) : 0);
#if !defined(__vita__) && !defined(LV_WIDE_QA)
    text_run(h, s->node_name ? s->node_name : "Unknown", 0, xs[col], y, 5, .015f, 1);
#else
    (void)xs;
    (void)y;
#endif
    float off = (col == 1 || col == 2) ? -.043f * row : -.09f * row;
    float bx[] = {.16f, .22f, -.11f, -.05f}, by[] = {.065f, .018f, .018f, .065f};
    float mx[] = {-.16f, -.1f, .22f, .275f}, my[] = {.058f, .01f, .01f, .058f};
    float tx[] = {row == 2 ? .09f : .12f, .12f, row == 2 ? -.1f : -.12f, row == 2 ? -.09f : -.12f};
    float ty[] = {row == 2 ? .07f : .049f, .002f, row == 2 ? .0234f : .002f,
                  row == 2 ? .07f : .049f};
    int flip = col > 1;
    HubArt a = h->sprites[4], m = h->sprites[3], b = h->sprites[2];
    billboard(a, bx[col], by[col] + off, .529f, a.w * .00135f, a.h * .00135f, 1, 1, flip, 0, 0);
    billboard(m, mx[col], my[col] + off, .529f, m.w * .00135f, m.h * .00135f, 1, 1, flip, 0, 0);
    billboard(b, tx[col], ty[col] + off, .529f, b.w * .00135f, b.h * .00135f, 1, 1, flip, 0, 0);
#if !defined(__vita__) && !defined(LV_WIDE_QA)
    text_run(h, title_for(h, s->node_id), 1, tx[col] - .075f, ty[col] + off, .529f, .0013f, 0);
#endif
    if (s->show_protocol) {
        int above = row == 2 && col != 1, vd = above ? 1 : -1, hd = (flip == above) ? -1 : 1;
        for (int i = 0; i < 3; i++) {
            float x = tx[col] + .01f * (i + 1) * hd,
                  yy = ty[col] + off + (b.h * .00135f + .003f) * (i + 1) * vd;
            billboard(b, x, yy, .529f, b.w * .00135f, b.h * .00135f, 1, 1, flip, 0, 0);
#if !defined(__vita__) && !defined(LV_WIDE_QA)
            text_run(h, s->protocol[i], 1, x - .075f, yy, .529f, .0013f, 0);
#endif
        }
    }
}
#if defined(__vita__) || defined(LV_WIDE_QA)
static int hud_native(const Hub *h, const Scene *s, NativeHud *out) {
    int row = 2 - s->slot / 8, col = s->hub_col;
    if (row < 0 || row > 2 || col < 0 || col > 3)
        return 0;
    const float f = FOCUS * LV_HEIGHT / 240.f;
    float xs[] = {-1, -.43f, .73f, 1.28f}, ys[] = {.71f, -.14f, -1};
    float y = ys[row] + ((col == 1 || col == 2) ? (row == 0 ? -.45f : row == 2 ? .46f : 0) : 0);
    const char *name = s->node_name ? s->node_name : "Unknown";
    unsigned first = (unsigned char)*name;
    unsigned ci = first >= 32 && first < 127 ? first - 32 : 0;
    float name_scale = f * .015f / 5.f;
    float name_left = LV_WIDTH * .5f + f * xs[col] / 5.f - h->glyph[0][ci][2] * name_scale * .5f;
    native_text(out, h, name, 0, name_left, LV_HEIGHT * .5f - f * y / 5.f, name_scale, 1);
    float off = (col == 1 || col == 2) ? -.043f * row : -.09f * row;
    float bx[] = {.16f, .22f, -.11f, -.05f}, by[] = {.065f, .018f, .018f, .065f};
    float mx[] = {-.16f, -.1f, .22f, .275f}, my[] = {.058f, .01f, .01f, .058f};
    float tx[] = {row == 2 ? .09f : .12f, .12f, row == 2 ? -.1f : -.12f, row == 2 ? -.09f : -.12f};
    float ty[] = {row == 2 ? .07f : .049f, .002f, row == 2 ? .0234f : .002f,
                  row == 2 ? .07f : .049f};
    int flip = col > 1;
    const HubArt *a = h->sprites + 4, *m = h->sprites + 3, *b = h->sprites + 2;
    const float line_scale = f * .00135f / .529f, panel_scale = f * .00168f / .529f;
    float center_x = LV_WIDTH * .5f + f * tx[col] / .529f,
          center_y = LV_HEIGHT * .5f - f * (ty[col] + off) / .529f;
    int above = row == 2 && col != 1, vd = above ? 1 : -1, hd = (flip == above) ? -1 : 1;
    float step = f * (b->h * .00168f + .003f) / .529f;
    int lines = s->show_protocol ? 4 : 1;
    float last_y = center_y - (lines - 1) * step * vd, half_h = b->h * panel_scale * .5f;
    float min_y = fminf(center_y, last_y) - half_h, max_y = fmaxf(center_y, last_y) + half_h;
    float shift = min_y < 6 ? 6 - min_y : max_y > LV_HEIGHT - 6 ? LV_HEIGHT - 6 - max_y : 0;
    native_art(out, a, LV_WIDTH * .5f + f * bx[col] / .529f,
               LV_HEIGHT * .5f - f * (by[col] + off) / .529f + shift, line_scale, flip);
    native_art(out, m, LV_WIDTH * .5f + f * mx[col] / .529f,
               LV_HEIGHT * .5f - f * (my[col] + off) / .529f + shift, line_scale, flip);
    for (int i = 0; i < lines; i++) {
        float cx = center_x + f * .01f * i * hd / .529f, cy = center_y - step * i * vd + shift;
        const char *text = i ? s->protocol[i - 1] : title_for(h, s->node_id);
        native_art(out, b, cx, cy, panel_scale, flip);
        float available = b->w * panel_scale - 34.f, w = glyph_width(h, 1, text);
        float k = w > 0 ? fminf(2.90f, available / w) : 2.90f;
        native_text(out, h, text, 1, cx - b->w * panel_scale * .5f + 17.f, cy, k, 0);
    }
    return out->ok;
}

#endif
/* Lain is a world-space plane at z=-2.7, like the middle ring. Keep
   default projection bit-exact, but when the camera tilts project her
   corners through that same camera so the ring cannot slide up her body. */
static void lain_billboard(Camera c, int intro, HubArt a, float x, float y, float w, float h) {
    if (intro || (c.y == 0.f && c.z == 0.f && c.fy == 0.f && c.fz == -1.f))
        billboard(a, x, y, 2.7f, w, h, 1, 1, 0, 1, 1);
    else
        quad(c, a, (V){x, y, -2.7f}, w, h, 0, 1, 1, 1, 1);
}
static void hub_geometry(const Hub *h, const Scene *s) {
    set_view_transform(h->intro ? (ViewAngles){0} : s->view_motion);
    Camera c = camera(s, h->intro_ms, h->intro);
    float t = h->intro ? h->intro_ms * .001f : s->seconds;
    if (!h->intro || c.y <= 5) {
        float age = h->intro ? fmaxf(0, (5 - c.y) / 6) : 1;
        bg(h, c, h->intro ? fmaxf(0, 3 - age * 4) : 0);
        gray_lines(c, t);
    }
    stars(c, t, h->intro);
    RingPath gray, purple_path, foreground;
    ring_path(&gray, s->yaw - 5 * PI / 8, 1);
    ring_path(&purple_path, s->yaw - 5 * PI / 8 + t / 3, 1);
    if (!h->intro)
        ring_path(&foreground, -t, 0);
    V crystal_local[12];
    crystal_geometry(crystal_local, h, rotation(s->yaw - 5 * PI / 8));
    NodeRot rots[8];
    node_rots(rots, s);
    int top = s->site ? 13 : 22;
    for (int f = 0; f <= top; f++) {
        float rel = f - s->hub_floor;
        if (h->intro && fabsf(rel) > 3)
            continue;
        if (!h->intro && fabsf(rel) > 5)
            continue;
        float cy = rel * 1.5f;
        unsigned purple = 34 + (s->site ? 23 : 0) + f;
        ring(c, h->sprites[33], cy - .37f, -3.2f, 1.188f, .099f, &gray, .72f, 1, 1);
        ring(c, h->sprites[purple], cy + .46f, -3.2f, 1.152f, .096f, &purple_path, .95f, 1, 1);
        crystal(c, h, crystal_local, cy);
    }
    for (int i = 0; i < s->count; i++)
        if (fabsf(s->nodes[i].floor - s->hub_floor) < (h->intro ? 3.1f : 5.1f))
            node(c, h, s, s->nodes + i, rots);
    if (!h->intro)
        ring(c, h->sprites[1], -.14f * .75f, -2.6f - .15f * .75f, .5625f, .02475f, &foreground, 1,
             .5f, 0);
    unsigned frame = 32;
    if (h->intro)
        frame = intro_art(h);
    float pose_dx = 0.f, pose_dy = 0.f;
    const MotionFrame *mf = motion_frame(&h->selection);
    if (!mf)
        mf = motion_visual_frame(&h->movement, &pose_dx, &pose_dy);
    if (!mf)
        mf = motion_frame(&h->idle_motion);
    if (mf && !h->intro) {
        HubArt art = {mf->w, mf->h, mf->rgba};
        gpu_dynamic = (int)mf->token;
        lain_billboard(c, 0, art, (mf->x + mf->w * .5f + pose_dx - 176) * .007f,
                       -.15f + (183.5f - mf->y - mf->h * .5f - pose_dy) * .007f, mf->w * .007f,
                       mf->h * .007f);
        gpu_dynamic = 0;
    } else
        lain_billboard(c, h->intro, h->sprites[frame], 0, -.15f, 352 * .007f, 367 * .007f);
    if (!h->intro) {
        ring(c, h->sprites[1], -.14f * .75f, -2.6f - .1f * .75f, .5625f * .99f, .02475f,
             &foreground, 1, .5f, 0);
        view_transform.active = 0; /* legacy logical HUD is screen-space too */
        if (!h->movement.active) {
#if !defined(__vita__) && !defined(LV_WIDE_QA)
            hud(h, s);
#else
            /* Legacy GPU callers lacking the native callback retain panel
               geometry; modern callers and CPU fallback use native UI. */
            if (gpu && !gpu->native_tri)
                hud(h, s);
#endif
        }
    }
    view_transform.active = 0;
}
int hub_emit_scene(const Hub *h, const Scene *s, const HubGpuCommands *commands) {
    if (!h || !h->storage || !s || !commands || !commands->tri || !commands->line || gpu)
        return 0;
    gpu = commands;
    gpu_ok = 1;
    gpu_dynamic = 0;
    hub_geometry(h, s);
#if defined(__vita__) || defined(LV_WIDE_QA)
    if (gpu_ok && commands->native_tri && !h->intro && !h->movement.active) {
        NativeHud out = {.cmd = commands, .ok = 1};
        gpu_ok = hud_native(h, s, &out);
    }
#endif
    gpu = NULL;
    gpu_dynamic = 0;
    return gpu_ok;
}
void hub_draw_text(const Hub *h, const Scene *s, uint32_t *fb, int stride) {
    if (!h || !h->storage || !s || !fb || stride < LV_WIDTH)
        return;
#if defined(__vita__) || defined(LV_WIDE_QA)
    if (!h->intro && !h->movement.active) {
        NativeHud out = {.fb = fb, .stride = stride, .ok = 1};
        (void)hud_native(h, s, &out);
    }
#endif
}
void hub_draw(const Hub *h, const Scene *s, uint32_t *fb, int stride) {
    if (!h || !h->storage || !s || !fb || stride < LV_WIDTH)
        return;
    for (unsigned i = 0; i < W * H; i++) {
        canvas[i] = RGB(0, 0, 0);
#if defined(__vita__) || defined(LV_FAST_QA)
        zbuf[i] = 0.f;
#else
        zbuf[i] = 10000.f;
#endif
    }
    hub_geometry(h, s);
#if defined(__vita__) || defined(LV_WIDE_QA)
    render_present_live(fb, stride, canvas, W, render_fullscreen());
    hub_draw_text(h, s, fb, stride);
#else
    render_present_4x3(fb, stride, canvas);
#endif
}
/* Resolve the same point sample, perspective-correct UV and opacity
   cutoff used by the scene draw. A nearer opaque Lain sprite, ring, HUD
   panel, inaccessible node or node on another floor must not let a hidden
   node consume this tap. No full-frame raster/readback and no work until a
   valid tap release. */
static int pick_sample(const HubArt *a, const P v[3], float x, float y, float *depth,
                       unsigned *opacity) {
    if (!a || !a->rgba || !a->w || !a->h)
        return 0;
    P p = v[0], q = v[1], r = v[2];
    if (p.d < .03f || q.d < .03f || r.d < .03f)
        return 0;
    if (x < fminf(p.x, fminf(q.x, r.x)) || x > fmaxf(p.x, fmaxf(q.x, r.x)) ||
        y < fminf(p.y, fminf(q.y, r.y)) || y > fmaxf(p.y, fmaxf(q.y, r.y)))
        return 0;
    float det = edge(p, q, r.x, r.y);
    if (fabsf(det) < 1e-7f)
        return 0;
    float a1 = edge(q, r, x, y) / det, a2 = edge(r, p, x, y) / det, a3 = 1 - a1 - a2;
    if (a1 < 0 || a2 < 0 || a3 < 0)
        return 0;
    float k = 1.f / (a1 / p.d + a2 / q.d + a3 / r.d);
    float u = (a1 * p.u / p.d + a2 * q.u / q.d + a3 * r.u / r.d) * k;
    float vv = (a1 * p.v / p.d + a2 * q.v / q.d + a3 * r.v / r.d) * k;
    *depth = k;
    *opacity = sample(a, u, vv)[3];
    return *opacity > 0;
}
static int pick_tri(void *ctx, const HubArt *a, const P v[3], float gain, float alpha, int test,
                    int write, int dynamic) {
    (void)gain;
    (void)dynamic;
    PointPick *p = ctx;
    float depth;
    unsigned opacity;
    if (!pick_sample(a, v, p->x, p->y, &depth, &opacity) || (test && depth >= p->depth))
        return 1;
    if (write && opacity > 127)
        p->depth = depth;
    /* Only a substantial visible bubble is selectable; transparent
       texels/fringe cannot steal touches. Non-node opaque draws block. */
    if (opacity > 127 && alpha * opacity >= 128.f) {
        const RenderNode *n = p->node;
        int delta = n ? (n->slot % 8 - p->segment + 8) % 8 : -1;
        /* Directly rear inner columns should never intercept a touch,
           even where a sliver is visible at Lain's alpha edge. The
           player must rotate first; side columns remain touchable. */
        p->slot =
            n && n->floor == p->floor && n->status > 0 && delta != 3 && delta != 4 ? n->slot : -1;
    }
    return 1;
}
static int pick_line(void *ctx, const P *a, const P *b, uint32_t color) {
    (void)ctx;
    (void)a;
    (void)b;
    (void)color;
    return 1;
}
static int pick_native(void *ctx, const HubArt *a, const P v[3]) {
    PointPick *p = ctx;
    float depth;
    unsigned opacity;
    if (pick_sample(a, v, p->screen_x, p->screen_y, &depth, &opacity) && opacity > 127)
        p->slot = -1;
    return 1;
}
int hub_hit_slot(const Scene *s, int x, int y) {
    if (!s || !s->hub_pick || !s->hub_pick->storage || s->playing || s->menu || s->jump ||
        s->wordlink || point_pick || gpu)
        return -1;
    const int logical = render_fullscreen() ? W : 320, offset = (W - logical) / 2;
    const int width = render_fullscreen() ? LV_WIDTH : LV_HEIGHT * 4 / 3,
              left = (LV_WIDTH - width) / 2;
    if (x < left || x >= left + width || (unsigned)y >= LV_HEIGHT)
        return -1;
    PointPick p = {.x = offset + (x - left + .5f) * (float)logical / width,
                   .y = (y + .5f) * (float)H / LV_HEIGHT,
                   .screen_x = x + .5f,
                   .screen_y = y + .5f,
                   .depth = 10000.f,
                   .floor = s->floor,
                   .slot = -1,
                   .segment = s->hub_segment};
    const HubGpuCommands cmd = {
        .ctx = &p, .tri = pick_tri, .line = pick_line, .native_tri = pick_native};
    point_pick = &p;
    int ok = hub_emit_scene(s->hub_pick, s, &cmd);
    point_pick = NULL;
    return ok ? p.slot : -1;
}
