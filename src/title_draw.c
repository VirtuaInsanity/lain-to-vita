#include "title.h"
#include "voice_name.h"
#include "render.h"
#include <math.h>
#include <stddef.h>

typedef struct {
    float x, y, z;
} V3;
typedef struct {
    uint32_t *fb;
    int stride, w, h, left, right;
    float lens;
    const HubGpuCommands *gpu;
    int *ok;
} Screen;
typedef struct {
    unsigned x, y, w, h;
} UV;
static const float lens = 522.514f; /* LV_HEIGHT / 2 / tan(55deg/2) */
static uint32_t title_psx_canvas[424 * 240];
static V3 vector(float x, float y, float z) {
    return (V3){x, y, z};
}
static V3 add(V3 a, V3 b) {
    return vector(a.x + b.x, a.y + b.y, a.z + b.z);
}
static V3 mul(V3 a, float f) {
    return vector(a.x * f, a.y * f, a.z * f);
}
static float dot(V3 a, V3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
static V3 cross(V3 a, V3 b) {
    return vector(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static V3 rotate(V3 p, float ax, float az) {
    float cz = cosf(az), sz = sinf(az), cx = cosf(ax), sx = sinf(ax);
    float y = p.x * sz + p.y * cz;
    return vector(p.x * cz - p.y * sz, y * cx - p.z * sx, y * sx + p.z * cx);
}
static float clamp(float x, float a, float b) {
    return x >= a ? (x <= b ? x : b) : a;
}
static float ramp(unsigned ms, unsigned duration) {
    return clamp((float)ms / duration, 0, 1);
}
static void blend(uint32_t *dst, const unsigned char *src, unsigned alpha, unsigned tone) {
    if (!src[3])
        return;
    if (src[3] == 255 && alpha == 255 && tone == 255) {
        *dst = UINT32_C(0xff000000) | ((uint32_t)src[2] << 16) | ((uint32_t)src[1] << 8) | src[0];
        return;
    }
    unsigned a = alpha == 255u ? src[3] : (src[3] * alpha + 127u) / 255u;
    if (!a)
        return;
    unsigned r = src[0], g = src[1], b = src[2];
    if (tone != 255u) {
        r = (r * tone + 127u) / 255u;
        g = (g * tone + 127u) / 255u;
        b = (b * tone + 127u) / 255u;
    }
    if (a < 255) {
        unsigned q = 255 - a;
        r = (r * a + q * (*dst & 255u) + 127u) / 255u;
        g = (g * a + q * ((*dst >> 8) & 255u) + 127u) / 255u;
        b = (b * a + q * ((*dst >> 16) & 255u) + 127u) / 255u;
    }
    *dst = UINT32_C(0xff000000) | (b << 16) | (g << 8) | r;
}
/* The same four corners used by the CPU ray/plane projection. Depth
   is retained for correct perspective interpolation of the tilted name card.
   Draw order and alpha/tint are the original painter's order. */
static void title_gpu_tile(Screen s, const TitleSprite *a, UV uv, V3 c, V3 u, V3 v, float alpha,
                           unsigned tone) {
    if (!*s.ok)
        return;
    HubArt art = {a->w, a->h, a->rgba};
    const float uu[4] = {0, 1, 1, 0}, vv[4] = {0, 0, 1, 1};
    HubGpuVertex q[4];
    for (unsigned i = 0; i < 4; i++) {
        V3 p = add(c, add(mul(u, uu[i] - .5f), mul(v, .5f - vv[i])));
        if (p.z >= -.05f)
            return;
        q[i] = (HubGpuVertex){s.w * .5f - s.lens * p.x / p.z + (424 - s.w) * .5f,
                              s.h * .5f + s.lens * p.y / p.z, -p.z, (uv.x + uu[i] * uv.w) / a->w,
                              (uv.y + vv[i] * uv.h) / a->h};
    }
    const HubGpuVertex tri[6] = {q[0], q[1], q[2], q[0], q[2], q[3]};
    float gain = (float)tone / 255.f,
          opacity = (unsigned)(clamp(alpha, 0, 1) * 255.f + .5f) / 255.f;
    if (!s.gpu->tri(s.gpu->ctx, &art, tri, gain, opacity, 0, 0, 0) ||
        !s.gpu->tri(s.gpu->ctx, &art, tri + 3, gain, opacity, 0, 0, 0))
        *s.ok = 0;
}
static void tile(Screen s, const TitleSprite *a, UV uv, V3 c, float wx, float hy, float ax,
                 float az, float alpha, unsigned tone) {
    if (!a->rgba || !uv.w || !uv.h || uv.x + uv.w > a->w || uv.y + uv.h > a->h || alpha <= 0 ||
        wx <= 0 || hy <= 0)
        return;
    float lens = s.lens;
    V3 u = rotate(vector(wx, 0, 0), ax, az), v = rotate(vector(0, hy, 0), ax, az);
    if (s.gpu) {
        title_gpu_tile(s, a, uv, c, u, v, alpha, tone);
        return;
    }
    V3 n = cross(u, v);
    float x0 = 2000, x1 = -2000, y0 = 2000, y1 = -2000;
    for (int i = -1; i <= 1; i += 2)
        for (int j = -1; j <= 1; j += 2) {
            V3 q = add(c, add(mul(u, .5f * i), mul(v, .5f * j)));
            if (q.z >= -.05f)
                return;
            float x = s.w * .5f - lens * q.x / q.z, y = s.h * .5f + lens * q.y / q.z;
            x0 = fminf(x0, x);
            x1 = fmaxf(x1, x);
            y0 = fminf(y0, y);
            y1 = fmaxf(y1, y);
        }
    int px0 = (int)clamp(ceilf(x0 - .5f), s.left, s.right),
        px1 = (int)clamp(ceilf(x1 - .5f), s.left, s.right);
    int py0 = (int)clamp(ceilf(y0 - .5f), 0, s.h), py1 = (int)clamp(ceilf(y1 - .5f), 0, s.h);
    V3 ui = mul(u, 1.0f / (wx * wx)), vi = mul(v, 1.0f / (hy * hy));
    const float left = .5f - dot(c, ui), top = .5f + dot(c, vi), den = dot(n, c);
    const unsigned oa = (unsigned)(clamp(alpha, 0, 1) * 255.f + .5f);
    for (int y = py0; y < py1; y++) {
        uint32_t *row = s.fb + y * s.stride;
        float yd = (s.h * .5f - (y + .5f)) / lens;
        const float dy = yd * n.y - n.z, uy = yd * ui.y - ui.z, vy = yd * vi.y - vi.z;
        if (n.x == 0 && n.y == 0) {
            float dist = den / dy;
            float ud = dist * ui.x / lens, vd = -dist * vi.x / lens;
            float offx = left + dist * uy, offy = top - dist * vy;
#if defined(__vita__) || defined(LV_FAST_QA)
            float offset = px0 + .5f - s.w * .5f;
            float tx = offx + ud * offset, ty = offy + vd * offset;
            for (int x = px0; x < px1; x++, tx += ud, ty += vd) {
#else
            for (int x = px0; x < px1; x++) {
                float offset = x + .5f - s.w * .5f, tx = offx + ud * offset,
                      ty = offy + vd * offset;
#endif
                if (tx < 0 || ty < 0 || tx >= 1 || ty >= 1)
                    continue;
                unsigned i = uv.x + (unsigned)(tx * uv.w), j = uv.y + (unsigned)(ty * uv.h);
                blend(row + x, a->rgba + ((size_t)j * a->w + i) * 4, oa, tone);
            }
        } else
            for (int x = px0; x < px1; x++) {
                float xd = (x + .5f - s.w * .5f) / lens;
                float d = xd * n.x + dy;
                if (fabsf(d) < 1e-9f)
                    continue;
                float dist = den / d;
                float tx = left + (xd * ui.x + uy) * dist, ty = top - (xd * vi.x + vy) * dist;
                if (tx < 0 || ty < 0 || tx >= 1 || ty >= 1)
                    continue;
                unsigned i = uv.x + (unsigned)(tx * uv.w), j = uv.y + (unsigned)(ty * uv.h);
                blend(row + x, a->rgba + ((size_t)j * a->w + i) * 4, oa, tone);
            }
    }
}
static void sprite(Screen s, const Title *t, int id, float x, float y, float z, float k,
                   float alpha, float az) {
    const TitleSprite *a = t->sprites + id;
    tile(s, a, (UV){0, 0, a->w, a->h}, vector(x, y, z), a->w * k * .001f, a->h * k * .001f, 0, az,
         alpha, 255);
}
static void bg(Screen s, const Title *t, double age, float xscale, float scale, float origin,
               float step, float a, float alpha) {
    const TitleSprite *p = t->sprites + 20;
    float h = p->h * scale * .001f, spacing = h * cosf(a);
    if (spacing <= 0)
        return;
    /* Recycle each copy independently, as the leading copy crosses the
       threshold. Resetting both at once used to jerk the remaining copy
       down by one entire texture even though it was still visible. */
    double y = origin + age * step, period = 2.0 * spacing;
    for (int i = 0; i < 2; i++) {
        double pos = y - i * spacing;
        if (pos > 1.2f)
            pos = 1.2f - period + fmod(pos - 1.2f, period);
        V3 c = add(vector(-.2f, 0, -1), rotate(vector(0, (float)pos, 0), 0, a));
        tile(s, p, (UV){0, 0, p->w, p->h}, c, p->w * scale * xscale * .001f, h, 0, a, alpha, 255);
    }
}
static void bottom(Screen s, const Title *t, float alpha) {
    if (alpha <= 0)
        return;
    const unsigned slots[] = {0, 900, 1200, 1500, 1600, 2100, 2400, 2500};
    unsigned time = t->total > 1500 ? t->total - 1500 : 0;
    int slot = 0;
    while (slot < 7 && time >= slots[slot + 1])
        slot++;
    unsigned blink = (t->total / 85u) ^ ((t->total / 305u) * 17u);
    sprite(s, t, 12, 0, -.25f, -1, 5, alpha, 0);
    sprite(s, t, 13, 0, -.25f, -1, 4.35f, alpha, 0);
    sprite(s, t, 9, .16f, (blink & 1) ? -.31f : -.34f, -1, 5, alpha, 0);
    sprite(s, t, 1 + slot, .4f, -.4f, -1, 4.35f, alpha, 0);
    sprite(s, t, 14, -.4f, -.36f, -1, 4.35f, alpha, 0);
    sprite(s, t, 15, .3f, -.32f, -1, 4.35f, alpha, 0);
}
static void sliced(Screen s, const Title *t, int id, UV uv, V3 center, float scale, float ax,
                   float az, unsigned tint) {
    tile(s, t->sprites + id, uv, center, uv.w * scale * .001f, uv.h * scale * .001f, ax, az, 1,
         tint);
}
static void name_card(Screen s, const Title *t) {
    const float ax = -.9f, az = -.4f;
    V3 pivot = vector(.1f, 0, -1.3f);
    float w = 48 * 4.35f * .001f, h = 32 * 4.35f * .001f;
    V3 base = add(pivot, rotate(vector((6 - t->col) * w, (t->row - 2) * h, 0), ax, az));
    tile(s, t->sprites + 82, (UV){0, 0, 624, 160}, base, 624 * 4.35f * .001f, 160 * 4.35f * .001f,
         ax, az, .6f, 200);
    UV pick = {(unsigned)t->col * 48u, (unsigned)t->row * 32u, 48, 32};
    if (t->row > 0)
        sliced(s, t, 83, (UV){pick.x, pick.y - 32u, 48, 32},
               add(pivot, rotate(vector(.04f, 0, .1f), ax, az)), 4.35f, ax, az, 0);
    sliced(s, t, 83, pick, pivot, 4.35f, ax, az, 0);
    sliced(s, t, 83, pick, add(pivot, rotate(vector(.02f, .01f, .02f), ax, az)), 8, ax, az, 255);
    sprite(s, t, 81, -.4f, -.136f, -1, 4.35f, 1, 0);
    sprite(s, t, 80, .075f, -.03f, -1, 4.35f, 1, 0);
    if (t->name_len < 8)
        sprite(s, t, 78, -.11f, -.09f, -1, 4.35f, 1, 0);
    sprite(s, t, 71, .11f, .38f, -1, 4.35f, 1, 0);
    for (int i = 0; i < t->name_len; i++) {
        unsigned cell, mark;
        if (!voice_cell_decode(t->name[i], &cell, &mark))
            continue;
        sliced(s, t, 83, (UV){(cell % 13) * 48, (cell / 13) * 32, 48, 32},
               vector(-.185f + i * .061f, -.09f, -.99f), 1.4f, 0, 0, 255);
        if (mark)
            sliced(s, t, 83, (UV){(mark % 13) * 48, (mark / 13) * 32, 48, 32},
                   vector(-.164f + i * .061f, -.072f, -.98f), .85f, 0, 0, 255);
    }
    if (t->name_len)
        sprite(s, t, 79, .28f, .34f, -1, 4.35f, 1, 0);
}
static void prompt(Screen s, const Title *t) {
    sprite(s, t, 74, 0, .05f, -1, 4.35f, .5f, 0);
    sprite(s, t, 75, t->prompt_yes ? -.425f : .425f, -.10f, -1, 4.35f, .5f, 0);
    sprite(s, t, 88, .027f, .0945f, -2, 7, 1, 0);
    sprite(s, t, 89, -.850f, -.20f, -2, 7, 1, 0);
    sprite(s, t, 90, .857f, -.20f, -2, 7, 1, 0);
    sprite(s, t, 73, -.11f, -.39f, -1, 4.35f, 1, 0);
}
static void title_draw_to(const Title *t, Screen s) {
    if (s.fb)
        for (int y = 0; y < s.h; y++)
            for (int x = 0; x < s.w; x++)
                s.fb[y * s.stride + x] = UINT32_C(0xff000000);
    if (t->phase == TITLE_SPLASH) {
        int k = 32 + (int)((t->total * 60u / 1000u) % 29);
        sprite(s, t, k, 0, .1f, -1, 5, 1, 0);
        sprite(s, t, 21, 0, -.1f, -1, 4, 1, 0);
        return;
    }
    if (t->phase == TITLE_LOADING) {
        unsigned k = t->age * 60u / 1000u % 29u;
        sliced(s, t, 91, (UV){(k % 10) * 24, (k / 10) * 40, 24, 40}, vector(0, .25f, -3), 15, 0, 0,
               255);
        sprite(s, t, 92, 0, -.4f, -3, 15, 1, 0);
        return;
    }
    float a = (t->total >= 4000u ? (t->total - 4000u) : 0) * .001f;
    float phase = ramp(t->age, 388), load = ramp(t->age, 405);
    int auth = (t->phase == TITLE_LOAD_FEEDBACK && t->feedback_auth) || t->phase == TITLE_AUTH ||
               t->phase == TITLE_AUTH_ENTER || t->phase == TITLE_AUTH_EXIT;
    int data = t->phase == TITLE_PROMPT || t->phase == TITLE_LOAD_ENTER ||
               t->phase == TITLE_LOAD_EXIT ||
               (t->phase == TITLE_LOAD_FEEDBACK && !t->feedback_auth);
    float pa = auth ? (t->phase == TITLE_AUTH_ENTER  ? phase
                       : t->phase == TITLE_AUTH_EXIT ? 1.f - phase
                                                     : 1.f)
                    : 0;
    float pl = data ? (t->phase == TITLE_LOAD_ENTER  ? load
                       : t->phase == TITLE_LOAD_EXIT ? 1.f - load
                                                     : 1.f)
                    : 0;
    float fade = 1.f - clamp((pa + pl) * 1.6f, 0, 1);
    if (t->phase != TITLE_STATUS && t->phase != TITLE_AUTH) {
        bg(s, t, a, .4f, 5, -2.3f, .8f, .5f, .5f);
        bg(s, t, a, 1, 4, -1.3f, .4f, -.1f, .5f);
    }
    bottom(s, t, clamp(1.f - a * 4, 0, 1));
    float square_move = clamp(a * 2, 0, 1), lof_move = clamp(a * 1.41421356f, 0, 1);
    sprite(s, t, 11, 0, -.25f + .25f * square_move, -1, 5, fade,
           -fmodf(t->total * .005f, 6.2831853f));
    sprite(s, t, 10, .4f * lof_move, .4f * lof_move, -1, 4.5f, fade, 0);
    if (t->phase != TITLE_STATUS) {
        sprite(s, t, auth ? 70 : (t->selection ? 17 : 16), .315f * pa, .2f + .225f * pa, -1, 4.2f,
               auth ? 1 : fade, 0);
        sprite(s, t, data ? 72 : (t->selection ? 18 : 19), -.375f * pl, -.2f - .15f * pl, -1, 4.2f,
               data ? 1 : fade, 0);
    }
    if (t->phase == TITLE_AUTH || (t->phase == TITLE_LOAD_FEEDBACK && t->feedback_auth))
        name_card(s, t);
    if (t->phase == TITLE_PROMPT || (t->phase == TITLE_LOAD_FEEDBACK && !t->feedback_auth))
        prompt(s, t);
    if (t->phase == TITLE_LOAD_FEEDBACK) {
        sprite(s, t, 85, 0, -.25f, -1, 4, 1, 0);
        sprite(s, t, t->feedback_ok ? 76 : 77, 0, -.25f, -1, 4, 1, 0);
    }
}

void title_draw_psx(const Title *t, uint32_t *fb, int stride) {
    if (!t || !t->storage || !fb || stride < LV_WIDTH)
        return;
#if defined(__vita__) || defined(LV_FAST_QA)
    if (render_fullscreen() && t->phase != TITLE_SPLASH && t->phase != TITLE_LOADING) {
        Screen w = {title_psx_canvas, 424, 424, 240, 0, 424, lens * 240.f / LV_HEIGHT, NULL, NULL};
        title_draw_to(t, w);
        render_present_live(fb, stride, title_psx_canvas, 424, 1);
        return;
    }
#endif
    Screen s = {title_psx_canvas, 320, 320, 240, 0, 320, lens * 240.f / LV_HEIGHT, NULL, NULL};
    title_draw_to(t, s);
    render_present_4x3(fb, stride, title_psx_canvas);
}
void title_draw(const Title *t, uint32_t *fb, int stride) {
    if (!t || !t->storage || !fb || stride < LV_WIDTH)
        return;
#if defined(__vita__) || defined(LV_FAST_QA)
    title_draw_psx(t, fb, stride);

#else
    Screen s = {fb, stride, LV_WIDTH, LV_HEIGHT, 117, 843, lens, NULL, NULL};
    title_draw_to(t, s);
#endif
}

/* Same native title drawing sequence; imported RGBA assets in the GPU
   cache, original 320x240 logical geometry or existing 424x240 expansion. */
int title_emit_scene(const Title *t, int wide, const HubGpuCommands *gpu) {
    if (!t || !t->storage || !gpu || !gpu->tri)
        return 0;
    int w = wide && t->phase != TITLE_SPLASH && t->phase != TITLE_LOADING ? 424 : 320, ok = 1;
    Screen s = {NULL, 0, w, 240, 0, w, lens * 240.f / LV_HEIGHT, gpu, &ok};
    title_draw_to(t, s);
    return ok;
}
static void title_ambient_to(const Title *t, Screen s, uint32_t ms) {
    /* No arbitrary 30-second scroll reset; each background recycles
       its own texture period and preserves fractional motion. */
    double age = 2.1 + (double)ms * .001;
    bg(s, t, age, .4f, 5, -2.3f, .8f, .5f, .22f);
    bg(s, t, age, 1, 4, -1.3f, .4f, -.1f, .24f);
    sprite(s, t, 11, -.48f, .05f, -1, 4.1f, .68f,
           -(float)fmod((double)ms * .003, 6.283185307179586));
    sprite(s, t, 10, .56f, .46f, -1, 3.0f, 1, 0);
}
int title_emit_language_backdrop(const Title *t, uint32_t ms, const HubGpuCommands *gpu) {
    if (!t || !t->storage || !gpu || !gpu->tri)
        return 0;
    int ok = 1;
    Screen s = {NULL, 0, 424, 240, 0, 424, lens * 240.f / LV_HEIGHT, gpu, &ok};
    title_ambient_to(t, s, ms);
    return ok;
}
/* Source-native title ambience isolated from the real controller state. */
void title_draw_language_backdrop(const Title *t, uint32_t *fb, int stride, uint32_t ms) {
    if (!fb || stride < LV_WIDTH || !t || !t->storage)
        return;
    Screen s = {title_psx_canvas, 424, 424, 240, 0, 424, lens * 240.f / LV_HEIGHT, NULL, NULL};
    for (int i = 0; i < 424 * 240; i++)
        title_psx_canvas[i] = UINT32_C(0xff000000);
    title_ambient_to(t, s, ms);
    render_present_live(fb, stride, title_psx_canvas, 424, 1);
}
