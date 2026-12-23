/* Native GaTE scene. Coordinate/timing reference: lainTSX 7eb05f5 gate.ts.
   All art and mesh data are imported from a matching private local checkout. */
#include "gate.h"
#include "render.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define GW 320
#define GH 240
#define PI 3.14159265359f
#define LENS 230.5179f /* GH/2 / tan(55 degrees/2) */
#define PIX(r, g, b)                                                                               \
    (UINT32_C(0xff000000) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
typedef struct {
    float x, y, z;
} V;
typedef struct {
    float x, y, d, u, v;
} P;
typedef struct {
    unsigned kind, delay;
    float x, y;
} Digit;
static const Digit digits[44] = {
    {0, 50, 1, .8},    {0, 100, 1, .8},   {1, 1200, -1, .8}, {1, 150, -1, .8},  {1, 600, 1, .8},
    {0, 500, 1, .8},   {1, 400, 1, .8},   {0, 300, 1, .8},   {0, 150, 1, .8},   {0, 900, 1, .8},
    {1, 50, -1, .6},   {1, 250, 1, .8},   {1, 200, 1, .4},   {0, 200, 1, .8},   {1, 300, 1, .3},
    {1, 400, -1, .8},  {1, 650, 1, .4},   {1, 400, 1, .8},   {0, 300, -1, .4},  {1, 1000, 1, .3},
    {0, 800, 1, .4},   {0, 700, 1, .8},   {1, 600, -1, .4},  {0, 500, 1, -.3},  {0, 900, 1, .4},
    {1, 800, 1, .8},   {1, 700, -1, -.4}, {1, 600, 1, .3},   {0, 300, 1, .4},   {1, 1100, 1, .8},
    {1, 700, -1, -.4}, {1, 900, 1, .3},   {1, 500, -1, .2},  {0, 300, 1, .8},   {0, 800, 1, .8},
    {0, 900, 1, .3},   {1, 1000, 1, -.4}, {1, 900, 1, .8},   {1, 400, -1, .8},  {1, 500, -1, -.4},
    {0, 400, 1, -.4},  {1, 1000, 1, .8},  {1, 900, -1, .8},  {0, 1100, -1, -.4}};
static const float xs[] = {.5f, .57f, .63f, .68f};
static const unsigned dims[10][2] = {{192, 32}, {3, 8},    {7, 8},    {256, 88}, {119, 16},
                                     {320, 1},  {111, 24}, {145, 10}, {50, 26},  {50, 26}};
static uint32_t canvas[GW * GH];
static float depth[GW * GH];
static unsigned gate_generation;
static const HubGpuCommands *gate_gpu;
static Gate *gpu_gate;
static int gpu_ok;
static unsigned u16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t u32(const unsigned char *p) {
    return u16(p) | (uint32_t)u16(p + 2) << 16;
}
static float f32(const unsigned char *p) {
    uint32_t bits = u32(p);
    float f;
    memcpy(&f, &bits, 4);
    return f;
}
static float clamp(float v, float a, float b) {
    return v <= b ? (v >= a ? v : a) : b;
}
static float frac(float v) {
    return v - floorf(v);
}
static float smooth(float v) {
    v = clamp(v, 0, 1);
    return v * v * (3 - 2 * v);
}
static float digit_distance(unsigned i) {
    return hypotf(xs[i % 4] - digits[i].x, .1f - .065f * (1 + i / 4) - digits[i].y);
}
static float digit_end(void) {
    float end = 0;
    for (unsigned i = 0; i < 44; i++)
        end = fmaxf(end, digits[i].delay * .001f + digit_distance(i) / 15.f);
    return end;
}
unsigned gate_ready_ms(void) {
    return (unsigned)ceilf((digit_end() + hypotf(.6f, .3f) / .7f + .5f) * 1000.f);
}
void gate_close(Gate *g) {
    if (g) {
        free(g->gpu_storage);
        free(g->storage);
        memset(g, 0, sizeof *g);
    }
}
int gate_load(Gate *g, const char *root, unsigned level) {
    gate_close(g);
    if (!root || strlen(root) > 430 || level < 1 || level > 4)
        return -1;
    char path[480];
    snprintf(path, sizeof path, "%s/special/gate.lvg", root);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fseek(f, 0, SEEK_END) == 0;
    long len = ok ? ftell(f) : -1;
    if (len < 8 || len > 1024 * 1024 || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return -1;
    }
    unsigned char *bytes = malloc((size_t)len);
    if (!bytes) {
        fclose(f);
        return -1;
    }
    ok = fread(bytes, 1, (size_t)len, f) == (size_t)len;
    if (fclose(f))
        ok = 0;
    if (!ok || memcmp(bytes, "LVG1", 4) || u16(bytes + 4) != 11 || u16(bytes + 6) != 0)
        goto bad;
    /* Header + 11 image descriptors (last is original font prompt strip).
       The prompt is stored after fixed assets and before the mesh. */
    size_t at = 8 + 11 * 12;
    if ((size_t)len < at)
        goto bad;
    for (unsigned i = 0; i < 11; i++) {
        const unsigned char *r = bytes + 8 + i * 12;
        unsigned w = u16(r + 2), h = u16(r + 4);
        uint64_t size = (uint64_t)w * h * 4;
        if (u16(r) != i || u16(r + 6) || u32(r + 8) != at ||
            (i < 10 && (w != dims[i][0] || h != dims[i][1])) || (i == 10 && (w != 136 || h != 9)) ||
            at + size > (size_t)len)
            goto bad;
        /* last sprite is addressed directly from the final payload position */
        if (i < 10)
            g->art[i] = (GateArt){w, h, bytes + at};
        at += (size_t)size;
    }
    if (at + 52 * 20 + 84 * 2 != (size_t)len)
        goto bad;
    for (unsigned i = 0; i < 52; i++)
        for (unsigned j = 0; j < 5; j++) {
            float v = f32(bytes + at + (i * 5 + j) * 4);
            if (!isfinite(v) || fabsf(v) > 8)
                goto bad;
            g->vertices[i][j] = v;
        }
    at += 52 * 20;
    for (unsigned i = 0; i < 84; i++) {
        g->indices[i] = (uint16_t)u16(bytes + at + 2 * i);
        if (g->indices[i] >= 52)
            goto bad;
    }
    g->storage = bytes;
    g->level = level;
    g->ready_ms = gate_ready_ms();
    if (++gate_generation == 0)
        ++gate_generation;
    g->generation = gate_generation;
    return 1;
bad:
    free(bytes);
    memset(g, 0, sizeof *g);
    return -1;
}
static GateArt prompt_art(const Gate *g) {
    return (GateArt){136, 9, g->storage + u32(g->storage + 8 + 10 * 12 + 8)};
}
static const unsigned char *sample(const GateArt *a, float u, float v, int repeat) {
    if (repeat) {
        u = frac(u);
        v = frac(v);
    } else {
        u = clamp(u, 0, .999999f);
        v = clamp(v, 0, .999999f);
    }
    return a->rgba + ((size_t)(v * a->h) * a->w + (unsigned)(u * a->w)) * 4;
}
/* The original side shader repeats the source tile 5x and applies
   smoothstep(U) or 1-smoothstep(U), ignoring texture alpha. Bake that
   analytic gradient once at source texel density. Its maximum RGB shade
   rounding difference per texel is one level; native GPU interpolation
   gives the rotating geometry/full-screen code without software raster. */
static int gate_gpu_prepare(Gate *g) {
    if (g->gpu_storage)
        return 1;
    for (unsigned i = 0; i < 52; i++)
        if (g->vertices[i][3] < 0 || g->vertices[i][3] > 1 || g->vertices[i][4] <= 0 ||
            g->vertices[i][4] >= 1)
            return 0;
    for (unsigned i = 0; i < g->art[3].w * g->art[3].h; i++)
        if (g->art[3].rgba[i * 4 + 3] != 255)
            return 0;
    const unsigned sw = 192 * 5, sh = 32 * 5, mw = 256 * 2, mh = 88;
    size_t bytes = (2u * sw * sh + mw * mh + 2u * 136u * 9u) * 4u;
    unsigned char *data = malloc(bytes);
    if (!data)
        return 0;
    unsigned char *dst = data;
    for (unsigned side = 0; side < 2; side++) {
        g->gpu_side[side] = (GateArt){sw, sh, dst};
        float shade[192 * 5];
        for (unsigned x = 0; x < sw; x++) {
            float k = smooth((x + .5f) / sw);
            shade[x] = side ? k : 1 - k;
        }
        for (unsigned y = 0; y < sh; y++)
            for (unsigned x = 0; x < sw; x++) {
                const unsigned char *p = g->art[0].rgba + ((y % 32) * 192 + x % 192) * 4;
                unsigned char *q = dst + ((size_t)y * sw + x) * 4;
                float k = shade[x];
                q[0] = (unsigned char)(p[0] * k);
                q[1] = (unsigned char)(p[1] * k);
                q[2] = (unsigned char)(p[2] * k);
                q[3] = 255;
            }
        dst += (size_t)sw * sh * 4;
    }
    g->gpu_mirror = (GateArt){mw, mh, dst};
    for (unsigned y = 0; y < mh; y++) {
        memcpy(dst + (size_t)y * mw * 4, g->art[3].rgba + y * 256 * 4, 256 * 4);
        memcpy(dst + ((size_t)y * mw + 256) * 4, g->art[3].rgba + y * 256 * 4, 256 * 4);
    }
    dst += (size_t)mw * mh * 4;
    GateArt prompt = prompt_art(g);
    const uint32_t tint[2] = {0x05b0fa, 0x05c5fa};
    for (unsigned i = 0; i < 2; i++) {
        g->gpu_prompt[i] = (GateArt){prompt.w, prompt.h, dst};
        for (unsigned j = 0; j < prompt.w * prompt.h; j++) {
            for (unsigned c = 0; c < 3; c++)
                dst[j * 4 + c] = (unsigned char)((unsigned)prompt.rgba[j * 4 + c] *
                                                     ((tint[i] >> (8 * c)) & 255u) / 255.f +
                                                 .5f);
            dst[j * 4 + 3] = prompt.rgba[j * 4 + 3];
        }
        dst += (size_t)prompt.w * prompt.h * 4;
    }
    g->gpu_storage = data;
    return 1;
}
static void emit(GateArt art, P a, P b, P c, float gain, int depth_write) {
    if (!gpu_ok)
        return;
    HubArt tex = {art.w, art.h, art.rgba};
    const HubGpuVertex face[3] = {{a.x + 52, a.y, a.d, a.u, a.v},
                                  {b.x + 52, b.y, b.d, b.u, b.v},
                                  {c.x + 52, c.y, c.d, c.u, c.v}};
    gpu_ok = gate_gpu->tri(gate_gpu->ctx, &tex, face, gain, 1, depth_write, depth_write, 0) > 0;
}
static P gate_project(float x, float y, float z, float u, float v) {
    float d = -z;
    return (P){GW * .5f + LENS * x / d, GH * .5f - LENS * y / d, d, u, v};
}
static void put(unsigned index, const unsigned char *p, float gain, float opacity, uint32_t tint) {
    float a = p[3] * (opacity / 255.f);
    if (a <= 0)
        return;
    a = fminf(1, a * gain);
    uint32_t old = canvas[index];
    unsigned r = (unsigned)(clamp(p[0] * gain * (tint & 255u) / 255.f, 0, 255) * a +
                            (old & 255u) * (1 - a) + .5f);
    unsigned g = (unsigned)(clamp(p[1] * gain * ((tint >> 8) & 255u) / 255.f, 0, 255) * a +
                            ((old >> 8) & 255u) * (1 - a) + .5f);
    unsigned b = (unsigned)(clamp(p[2] * gain * ((tint >> 16) & 255u) / 255.f, 0, 255) * a +
                            ((old >> 16) & 255u) * (1 - a) + .5f);
    canvas[index] = PIX(r, g, b);
}
static void sprite(GateArt a, float x, float y, float z, float w, float h, float gain,
                   uint32_t tint) {
    float dz = -z;
    if (dz < .01f)
        return;
    float left = GW * .5f + LENS * (x - w * .5f) / dz, top = GH * .5f - LENS * (y + h * .5f) / dz;
    float sw = LENS * w / dz, sh = LENS * h / dz;
    if (gate_gpu) {
        if (tint != 0xffffff) {
            gpu_ok = 0;
            return;
        }
        float l = fmaxf(left, 0), r = fminf(left + sw, GW), t = fmaxf(top, 0),
              b = fminf(top + sh, GH);
        if (l >= r || t >= b)
            return;
        float u0 = clamp((l - left) / sw, 0, 1), u1 = clamp((r - left) / sw, 0, 1),
              v0 = clamp((t - top) / sh, 0, 1), v1 = clamp((b - top) / sh, 0, 1);
        P p = {l, t, dz, u0, v0}, q = {r, t, dz, u1, v0}, zv = {r, b, dz, u1, v1},
          k = {l, b, dz, u0, v1};
        emit(a, p, q, zv, gain, 0);
        emit(a, p, zv, k, gain, 0);
        return;
    }
    int x0 = (int)clamp(ceilf(left - .5f), 0, GW), x1 = (int)clamp(ceilf(left + sw - .5f), 0, GW);
    int y0 = (int)clamp(ceilf(top - .5f), 0, GH), y1 = (int)clamp(ceilf(top + sh - .5f), 0, GH);
    unsigned columns[GW];
    for (int xx = x0; xx < x1; xx++)
        columns[xx] = (unsigned)(clamp((xx + .5f - left) / sw, 0, .999999f) * a.w);
    for (int yy = y0; yy < y1; yy++) {
        size_t row = (size_t)(clamp((yy + .5f - top) / sh, 0, .999999f) * a.h);
        const unsigned char *tex = a.rgba + row * a.w * 4;
        for (int xx = x0; xx < x1; xx++)
            put((unsigned)(yy * GW + xx), tex + columns[xx] * 4, gain, 1, tint);
    }
}
static void normal_sprite(GateArt a, float x, float y, float scale) {
    sprite(a, x, y, -1, a.w * scale * .001f, a.h * scale * .001f, 1, 0xffffff);
}
static void side(const Gate *g, int sign, float y) {
    float a = sign * -PI / 6.f, cs = cosf(a), sn = sinf(a), cx = sign * 1.1f, cz = -1.4f;
    if (gate_gpu) {
        /* The original inverse-projected side rectangle: local x spans
           [-2,2], local y [-1,1], perspective-correct UV; native depth. */
        P p = gate_project(cx - 2 * cs, y + 1, cz + 2 * sn, 0, 0),
          q = gate_project(cx + 2 * cs, y + 1, cz - 2 * sn, 1, 0);
        P r = gate_project(cx + 2 * cs, y - 1, cz - 2 * sn, 1, 1),
          k = gate_project(cx - 2 * cs, y - 1, cz + 2 * sn, 0, 1);
        GateArt tex = g->gpu_side[sign > 0];
        emit(tex, p, q, r, 1, 1);
        emit(tex, p, r, k, 1, 1);
        return;
    }
    float dc = sn * cx + cs * cz;
    for (int py = 0; py < GH; py++) {
        float ry = (GH * .5f - py - .5f) / LENS;
        for (int px = 0; px < GW; px++) {
            float rx = (px + .5f - GW * .5f) / LENS;
            float den = sn * rx - cs;
            if (fabsf(den) < 1e-7f)
                continue;
            float t = dc / den;
            if (t <= .0001f)
                continue;
            float u = .5f + ((rx * t - cx) * cs - (-t - cz) * sn) / 4.f;
            float v = .5f + (ry * t - y) / 2.f;
            if (u < 0 || u >= 1 || v < 0 || v >= 1)
                continue;
            unsigned i = (unsigned)(py * GW + px);
            if (t >= depth[i])
                continue;
            depth[i] = t;
            const unsigned char *p = sample(g->art, 5 * u, 1 - 5 * v, 1);
            float k = sign < 0 ? 1 - smooth(u) : smooth(u);
            /* Original Gate side fragment shader mixes with black. */
            canvas[i] = PIX((unsigned)(p[0] * k), (unsigned)(p[1] * k), (unsigned)(p[2] * k));
        }
    }
}
static V ry(V p, float angle) {
    float c = cosf(angle), s = sinf(angle);
    return (V){p.x * c + p.z * s, p.y, -p.x * s + p.z * c};
}
static float edge(P a, P b, float x, float y) {
    return (x - a.x) * (b.y - a.y) - (y - a.y) * (b.x - a.x);
}
static void triangle(const GateArt *tex, P a, P b, P c, float offset) {
    if (gate_gpu) {
        /* U offset wraps into a two-copy texture, with exactly the same
           perspective interpolation. V is interior to [0,1] (validated). */
        float o = frac(offset);
        a.u = (a.u + o) * .5f;
        b.u = (b.u + o) * .5f;
        c.u = (c.u + o) * .5f;
        a.v = 1 - a.v;
        b.v = 1 - b.v;
        c.v = 1 - c.v;
        if (a.d <= .03f || b.d <= .03f || c.d <= .03f) {
            gpu_ok = 0;
            return;
        }
        emit(gpu_gate->gpu_mirror, a, b, c, 1, 1);
        return;
    }
    float area = edge(a, b, c.x, c.y);
    if (fabsf(area) < 1e-7f)
        return;
    int x0 = (int)clamp(floorf(fminf(a.x, fminf(b.x, c.x))), 0, GW),
        x1 = (int)clamp(ceilf(fmaxf(a.x, fmaxf(b.x, c.x))), 0, GW);
    int y0 = (int)clamp(floorf(fminf(a.y, fminf(b.y, c.y))), 0, GH),
        y1 = (int)clamp(ceilf(fmaxf(a.y, fmaxf(b.y, c.y))), 0, GH);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float wa = edge(b, c, x + .5f, y + .5f) / area,
                  wb = edge(c, a, x + .5f, y + .5f) / area, wc = 1 - wa - wb;
            if (wa < 0 || wb < 0 || wc < 0)
                continue;
            float iz = wa / a.d + wb / b.d + wc / c.d, d = 1 / iz;
            unsigned i = (unsigned)(y * GW + x);
            if (d >= depth[i])
                continue;
            float u = (wa * a.u / a.d + wb * b.u / b.d + wc * c.u / c.d) * d + offset;
            float v = (wa * a.v / a.d + wb * b.v / b.d + wc * c.v / c.d) * d;
            depth[i] = d;
            put(i, sample(tex, u, 1 - v, 1), 1, 1, 0xffffff);
        }
}
static void mirrors(const Gate *g, float time, unsigned count) {
    for (unsigned k = 0; k < count; k++) {
        float angle = k * PI * .5f, x = .125f * cosf(angle), z = .125f * sinf(angle);
        float local = -atan2f(-z, -x);
        P p[52];
        for (unsigned j = 0; j < 52; j++) {
            const float *v = g->vertices[j];
            V q = ry((V){v[0] * .06f, v[1] * .06f, v[2] * .06f}, local);
            q.x += x;
            q.z += z;
            q = ry(q, -2 * time);
            q.z -= 1;
            float d = -q.z;
            p[j] = (P){GW * .5f + LENS * q.x / d, GH * .5f - LENS * q.y / d, d, v[3], v[4]};
        }
        for (unsigned j = 0; j < 84; j += 3)
            triangle(g->art + 3, p[g->indices[j]], p[g->indices[j + 1]], p[g->indices[j + 2]],
                     -.8f * time);
    }
}
static void gate_scene(const Gate *g, uint32_t ms) {
    float t = ms * .001f;
    unsigned ready = ms >= g->ready_ms;
    static const float cycle[] = {.2f, .1f, 0.f};
    side(g, -1, cycle[(ms / 40u) % 3]);
    side(g, 1, cycle[(ms / 40u) % 3]);
    mirrors(g, t, g->level - 1 + ready);
    normal_sprite(g->art[4], 0, .39f, 4.2f);
    normal_sprite(g->art[5], 0, .35f, 4.2f);
    if (!ready) {
        float done = digit_end(), group = clamp((t - done) * .7f / hypotf(.6f, .3f), 0, 1);
        for (unsigned i = 0; i < 44; i++) {
            const Digit *d = digits + i;
            float start = d->delay * .001f;
            if (t < start)
                continue;
            float k = clamp((t - start) * 15 / digit_distance(i), 0, 1),
                  x = d->x + (xs[i % 4] - d->x) * k;
            float y = d->y + (.1f - .065f * (1 + i / 4) - d->y) * k;
            sprite(g->art[d->kind ? 1 : 2], x - .6f * group, y + .3f * group, -2,
                   d->kind ? .024f : .056f, .064f, t >= done ? 2.5f : 1, 0xffffff);
        }
    } else {
        if (g->level == 4) {
            normal_sprite(g->art[6], 0, -.3f, 4.2f);
            normal_sprite(g->art[7], 0, .3f, 4.2f);
            normal_sprite(g->art[5], 0, .27f, 4.2f);
            normal_sprite(g->art[8], -.27f, -.3f, 4.2f);
            normal_sprite(g->art[9], .27f, -.3f, 4.2f);
        }
        if ((((ms - g->ready_ms) * 60u / 1000u) % 40u) < 20u) {
            GateArt a = prompt_art(g);
            sprite(gate_gpu ? g->gpu_prompt[0] : a, -.268f + 64 * .0045f, -.427f, -1, a.w * .0045f,
                   a.h * .0045f, 1, gate_gpu ? 0xffffff : 0x05b0fa);
            sprite(gate_gpu ? g->gpu_prompt[1] : a, -.27f + 64 * .0045f, -.425f, -1, a.w * .0045f,
                   a.h * .0045f, 1, gate_gpu ? 0xffffff : 0x05c5fa);
        }
    }
}
int gate_draw(const Gate *g, uint32_t ms, uint32_t *fb, int stride) {
    if (!g || !g->storage || !fb || stride < LV_WIDTH || gate_gpu)
        return 0;
    for (unsigned i = 0; i < GW * GH; i++) {
        canvas[i] = PIX(0, 0, 0);
        depth[i] = 10000.f;
    }
    gate_scene(g, ms);
    render_present_4x3(fb, stride, canvas);
    return 1;
}
int gate_emit_scene(Gate *g, uint32_t ms, const HubGpuCommands *cmds) {
    if (!g || !g->storage || !cmds || !cmds->tri || gate_gpu || !gate_gpu_prepare(g))
        return 0;
    gate_gpu = cmds;
    gpu_gate = g;
    gpu_ok = 1;
    gate_scene(g, ms);
    gate_gpu = NULL;
    gpu_gate = NULL;
    return gpu_ok;
}
