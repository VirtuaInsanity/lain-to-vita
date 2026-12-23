#include "end_dialog.h"
#include "voice_name.h"
#include "sound.h"
#include "media_audio_clock.h"
#include "render.h"
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#define W 320
#define H 240
#define F 230.5179f
#define PI 3.14159265358979323846f
#define INTRO 3100u
#define OUTRO 3900u
#define SHRINK 2252u
static const unsigned dims[7][2] = {{512, 512}, {256, 128}, {178, 14}, {160, 56},
                                    {62, 30},   {62, 7},    {44, 14}};
static const unsigned outro_frames[39] = {34, 35, 36, 37, 38, 39, 39, 39, 39, 39, 39, 39, 39,
                                          39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51,
                                          52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 1,  1};
static uint32_t canvas[W * H];
static unsigned end_gpu_generation;
static unsigned rd16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
    return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
static void end_render_cache_reset(void);
struct EndArtCache {
    FILE *file;
    uint32_t offset[70];
    unsigned static_bytes, bytes, cached;
};
void end_dialog_close(EndDialog *d) {
    if (!d)
        return;
    end_render_cache_reset();
    if (d->audible)
        sound_stop();
    if (d->cache) {
        if (d->cache->file)
            fclose(d->cache->file);
        free(d->cache);
    }
    free(d->storage);
    free(d->mouth);
    memset(d, 0, sizeof *d);
}
static unsigned char *read_file(const char *path, size_t *size, size_t limit) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        *size = 0;
        return NULL;
    }
    int ok = fseek(f, 0, SEEK_END) == 0;
    long len = ok ? ftell(f) : -1;
    if (len <= 0 || (size_t)len > limit || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        *size = 1;
        return NULL;
    }
    unsigned char *b = malloc((size_t)len);
    ok = b && fread(b, 1, (size_t)len, f) == (size_t)len;
    if (fclose(f))
        ok = 0;
    if (!ok) {
        free(b);
        *size = 1;
        return NULL;
    }
    *size = (size_t)len;
    return b;
}
static int load_art(EndDialog *d, const char *root) {
    char path[520];
    unsigned char b[8 + 70 * 12];
    snprintf(path, sizeof path, "%s/special/ending.lvd", root);
    FILE *f = fopen(path, "rb");
    if (!f) {
        int r = errno == ENOENT ? 0 : -1;
        end_dialog_close(d);
        return r;
    }
    int ok = fseek(f, 0, SEEK_END) == 0;
    long size = ok ? ftell(f) : -1;
    if (size < (long)sizeof b || size > 40L * 1024L * 1024L || fseek(f, 0, SEEK_SET) ||
        fread(b, 1, sizeof b, f) != sizeof b || memcmp(b, "LVD1", 4) || rd16(b + 4) != 70 ||
        rd16(b + 6))
        goto bad_art;
    d->cache = calloc(1, sizeof *d->cache);
    if (!d->cache)
        goto bad_art;
    size_t at = sizeof b;
    unsigned static_bytes = 0;
    for (unsigned i = 0; i < 70; i++) {
        const unsigned char *r = b + 8 + 12 * i;
        unsigned w = rd16(r + 2), h = rd16(r + 4);
        if (rd16(r) != i || rd16(r + 6) || rd32(r + 8) != at ||
            (i < 7 ? (w != dims[i][0] || h != dims[i][1]) : (w != 352 || h != 367)) ||
            at + (size_t)w * h * 4 > (size_t)size)
            goto bad_art;
        d->art[i] = (EndArt){w, h, NULL};
        d->cache->offset[i] = (uint32_t)at;
        at += (size_t)w * h * 4;
        if (i < 7)
            static_bytes += w * h * 4;
    }
    if (at != (size_t)size)
        goto bad_art;
    d->cache->static_bytes = static_bytes;
    d->cache->bytes = static_bytes + 352u * 367u * 4u;
    d->cache->cached = 70;
    d->storage = malloc(d->cache->bytes);
    if (!d->storage || fread(d->storage, 1, static_bytes, f) != static_bytes)
        goto bad_art;
    for (unsigned i = 0; i < 70; i++)
        d->art[i].rgba = d->storage + (i < 7 ? d->cache->offset[i] - sizeof b : static_bytes);
    d->cache->file = f;
    if (++end_gpu_generation == 0)
        ++end_gpu_generation;
    d->gpu_generation = end_gpu_generation;
    return 1;
bad_art:
    fclose(f);
    end_dialog_close(d);
    return -1;
}
unsigned end_dialog_cache_bytes(const EndDialog *d) {
    return d && d->cache ? d->cache->bytes : 0;
}
const EndArt *end_dialog_art_at(EndDialog *d, unsigned index) {
    if (!d || !d->storage || !d->cache || index >= 70)
        return NULL;
    EndArtCache *c = d->cache;
    if (index >= 7 && c->cached != index) {
        c->cached = 70;
        if (fseek(c->file, (long)c->offset[index], SEEK_SET) ||
            fread(d->storage + c->static_bytes, 1, 352u * 367u * 4u, c->file) != 352u * 367u * 4u)
            return NULL;
        c->cached = index;
    }
    return &d->art[index];
}
int end_dialog_load(EndDialog *d, const char *root, const unsigned char *name, unsigned n) {
    end_dialog_close(d);
    voice_clear_error();
    if (!root || strlen(root) > 430 || !name || n == 0 || n > 8)
        return -1;
    char path[520], key[17], namebase[512];
    for (unsigned i = 0; i < n; i++) {
        unsigned base, mark;
        if (!voice_cell_decode(name[i], &base, &mark))
            return -1;
        snprintf(key + i * 2, 3, "%02x", name[i]);
    }
    size_t size;
    unsigned first_phrase_ms = 0;
    /* Prefer dynamic source corpus when present; malformed/incomplete bank does
       not silently select different phonemes or a stale generated cache. */
    snprintf(path, sizeof path, "%s/special/voice.lvv", root);
    FILE *bank = fopen(path, "rb");
    if (bank) {
        unsigned char header[16];
        int read_ok = fread(header, 1, sizeof header, bank) == sizeof header;
        fclose(bank);
        int generated = voice_generate_dialogue(root, name, n, namebase, sizeof namebase);
        if (generated != 1)
            return generated;
        /* Generation validates LVV1/LVV2. This is the exact initial phrase
           length used to concatenate dynamic user-name speech. */
        if (read_ok && (!memcmp(header, "LVV1", 4) || !memcmp(header, "LVV2", 4))) {
            uint32_t frames = rd32(header + 8);
            if (frames && frames <= 1440000u)
                first_phrase_ms = (frames + 47u) / 48u;
        }
    } else
        snprintf(namebase, sizeof namebase, "%s/special/ending-name-%s", root, key);
    snprintf(path, sizeof path, "%s.lvn", namebase);
    unsigned char *b = read_file(path, &size, 4096);
    if (!b)
        return size ? -1 : 0;
    if (size < 17 || memcmp(b, "LVN2", 4))
        goto bad_meta;
    unsigned end = rd32(b + 4), ready = rd32(b + 8), count = rd32(b + 12);
    if (end <= INTRO || end > 120000 || ready != end + OUTRO + SHRINK ||
        count != (end - INTRO + 99) / 100 || size != 16 + count)
        goto bad_meta;
    for (unsigned i = 0; i < count; i++)
        if (!(b[16 + i] == 0 || b[16 + i] == 31 || b[16 + i] == 32 || b[16 + i] == 33))
            goto bad_meta;
    d->mouth = malloc(count);
    if (!d->mouth)
        goto bad_meta;
    memcpy(d->mouth, b + 16, count);
    free(b);
    d->outro = end;
    d->ready = ready;
    d->mouth_count = count;
    d->first_phrase_ms = first_phrase_ms;
    int art = load_art(d, root);
    if (art != 1)
        return art;
    snprintf(path, sizeof path, "%s.wav", namebase);
    SoundInfo info;
    int ok = sound_read_info(path, &info);
    if (!ok) {
        end_dialog_close(d);
        return 0;
    }
    if (ok != 1 || info.rate != 48000 || info.channels != 1 || info.frames != ready * 48u) {
        end_dialog_close(d);
        return -1;
    }
#ifdef __vita__
    if (!sound_start(path)) {
        end_dialog_close(d);
        return -1;
    }
    d->audible = 1;
#endif
    /* Isolated native RNG stream; original PS-X shares its global LCG. */
    d->prng = (uint32_t)time(NULL);
    return 1;
bad_meta:
    free(b);
    end_dialog_close(d);
    return -1;
}
int end_dialog_frame(const EndDialog *d) {
    if (!d || !d->storage)
        return -1;
    if (d->ms < INTRO)
        return 1 + (int)(d->ms / 100);
    if (d->ms < d->outro) {
        unsigned i = (d->ms - INTRO) / 100;
        if (i >= d->mouth_count)
            i = d->mouth_count - 1;
        return d->mouth[i];
    }
    if (d->ms < d->outro + OUTRO)
        return (int)outro_frames[(d->ms - d->outro) / 100];
    return 1;
}
/* The prompt state/flash RNG still advances at original 29.97Hz.
   Only the geometric central square follows the fractional visual phase. */
static float prompt_angle(const EndDialog *d) {
    if (d->ms < d->ready)
        return 0.f;
    uint64_t phase = ((uint64_t)(d->ms - d->ready) * 30u) % (UINT64_C(256) * 1001u);
    return -(float)phase * (2 * PI / (256.f * 1001.f));
}
int end_dialog_tick(EndDialog *d, int dt) {
    if (!d->storage || dt < 0)
        return 0;
    if (dt > 1000) {
        d->paused = 1;
        if (d->audible)
            sound_pause(1);
        return 0;
    }
    if (d->paused)
        return 0;
    /* The dynamic WAV covers the initial silence, speech and collapse.
       Do not unlock depth or show the prompt before its actual drain. */
    if (d->audible && d->ms < d->ready) {
        SoundStats fg;
        sound_stats(false, &fg);
        if (media_audio_advance(&fg, 48000u, d->ready, 0, (unsigned)dt, &d->ms) ==
            MEDIA_AUDIO_ERROR)
            return -1;
    } else
        d->ms += (unsigned)dt;
    if (d->ms >= d->ready) {
        /* Original prompt runs after two VSyncs: 29.97 Hz NTSC.
           Draw a 180-loop additive flash only after a 1/500 RNG hit. */
        unsigned frame = (unsigned)(((uint64_t)(d->ms - d->ready) * 30u) / 1001u);
        while (d->prompt_frame < frame) {
            d->flash_brightness = 0;
            if (d->flash_remaining) {
                unsigned remaining = d->flash_remaining--;
                d->flash_brightness = remaining >= 164 ? (180 - remaining) * 8
                                      : remaining < 17 ? remaining * 8
                                                       : 128;
            } else {
                d->prng = d->prng * 1103515245u + 12345u;
                if (((d->prng >> 16) & 32767u) % 500u == 0)
                    d->flash_remaining = 180;
            }
            d->prompt_frame++;
        }
    }
    return 0;
}
int end_dialog_key(EndDialog *d, enum Key key) {
    if (!d->storage)
        return 0;
    if (d->paused) {
        d->paused = 0;
        if (d->audible)
            sound_pause(0);
        return 0;
    }
    if (d->ms < d->ready || !d->presented)
        return 0;
    if (key == K_UP)
        d->selection = 0;
    else if (key == K_DOWN)
        d->selection = 1;
    else if (key == K_X)
        return d->selection ? 2 : 1;
    return 0;
}
static float clamp(float x, float a, float b) {
    return x >= a ? (x <= b ? x : b) : a;
}
static void put(int px, int py, const unsigned char *p, float opacity) {
    float a = p[3] * opacity / 255.f;
    if (a <= 0)
        return;
    unsigned i = (unsigned)(py * W + px);
    uint32_t v = canvas[i];
    unsigned r = (unsigned)(p[0] * a + (v & 255u) * (1 - a) + .5f),
             g = (unsigned)(p[1] * a + ((v >> 8) & 255u) * (1 - a) + .5f),
             b = (unsigned)(p[2] * a + ((v >> 16) & 255u) * (1 - a) + .5f);
    canvas[i] = 0xff000000u | b << 16 | g << 8 | r;
}
static void sprite(EndArt a, float x, float y, float z, float k, float opacity, unsigned nx,
                   unsigned ny, unsigned index) {
    float w = a.w / (float)nx, h = a.h / (float)ny, sw = F * w * k * .001f / -z,
          sh = F * h * k * .001f / -z;
    float l = W * .5f + F * x / -z - sw * .5f, t = H * .5f - F * y / -z - sh * .5f;
    if (!sw || !sh)
        return;
    int x0 = (int)clamp(ceilf(l - .5f), 0, W), x1 = (int)clamp(ceilf(l + sw - .5f), 0, W);
    int y0 = (int)clamp(ceilf(t - .5f), 0, H), y1 = (int)clamp(ceilf(t + sh - .5f), 0, H);
    unsigned columns[W];
    for (int px = x0; px < x1; px++)
        columns[px] = (unsigned)(w * (index % nx + (px + .5f - l) / sw));
    for (int py = y0; py < y1; py++) {
        unsigned v = (unsigned)(h * (index / nx + (py + .5f - t) / sh));
        if (v >= a.h)
            continue;
        const unsigned char *row = a.rgba + (size_t)v * a.w * 4;
        for (int px = x0; px < x1; px++)
            if (columns[px] < a.w)
                put(px, py, row + columns[px] * 4, opacity);
    }
}
/* Existing native art is cropped from source TIM, not invented.
   Draw at its native raster geometry; eye flash uses PS-X tpage 0x3c
   (additive) and RGB modulation rather than a floating ghost fade. */
static void prompt_blit(EndArt a, int x, int y, unsigned u, unsigned v, unsigned w, unsigned h,
                        unsigned brightness, int additive) {
    if (u + w > a.w || v + h > a.h)
        return;
    for (unsigned i = 0; i < h; i++)
        for (unsigned j = 0; j < w; j++) {
            int px = x + (int)j, py = y + (int)i;
            if ((unsigned)px >= W || (unsigned)py >= H)
                continue;
            const unsigned char *p = a.rgba + ((size_t)(v + i) * a.w + u + j) * 4u;
            if (!p[3])
                continue;
            if (!additive) {
                put(px, py, p, brightness / 128.f);
                continue;
            }
            uint32_t old = canvas[py * W + px];
            unsigned r = (old & 255u) + (p[0] * p[3] * brightness) / (255u * 128u);
            unsigned g = ((old >> 8) & 255u) + (p[1] * p[3] * brightness) / (255u * 128u);
            unsigned b = ((old >> 16) & 255u) + (p[2] * p[3] * brightness) / (255u * 128u);
            canvas[py * W + px] = 0xff000000u | (r > 255 ? 255 : r) | ((g > 255 ? 255 : g) << 8) |
                                  ((b > 255 ? 255 : b) << 16);
        }
}
/* During the long stationary dialogue the five sphere geometries never
   change, only longitude rotation does. Cache the original atan2 result
   and integer texture row for each visible intersection in draw order.
   The original per-frame longitude transform and blend remain unchanged.
   This cache is optional, capped, and freed when collapse begins or the
   scene closes; allocation failure uses the exact analytic path. */
typedef struct {
    float az[2];
    uint16_t ty[2];
} SphereSample;
typedef struct {
    SphereSample *sample;
    int l, rt, t, b;
    unsigned w, h;
    float cx, cy, d, r, pmin, pmax;
    int blue;
} SphereCache;
static SphereCache spheres[5];
static size_t sphere_bytes;
#define SPHERE_LIMIT (1536u * 1024u)
static void end_render_cache_reset(void) {
    for (unsigned i = 0; i < 5; i++) {
        free(spheres[i].sample);
        memset(&spheres[i], 0, sizeof spheres[i]);
    }
    sphere_bytes = 0;
}
static int cached_sphere(EndArt a, float cx, float cy, float d, float r, float phi_min,
                         float phi_max, float rot, int blue, unsigned slot, int l, int rt, int t,
                         int b) {
    if (slot >= 5 || rt <= l || b <= t)
        return 0;
    SphereCache *c = &spheres[slot];
    size_t count = (size_t)(rt - l) * (b - t), bytes = count * sizeof(SphereSample);
    if (c->sample && !(c->l == l && c->rt == rt && c->t == t && c->b == b && c->w == a.w &&
                       c->h == a.h && c->cx == cx && c->cy == cy && c->d == d && c->r == r &&
                       c->pmin == phi_min && c->pmax == phi_max && c->blue == blue))
        return 0;
    if (!c->sample) {
        if (bytes > SPHERE_LIMIT - sphere_bytes)
            return 0;
        SphereSample *data = malloc(bytes);
        if (!data)
            return 0;
        *c = (SphereCache){data, l, rt, t, b, a.w, a.h, cx, cy, d, r, phi_min, phi_max, blue};
        sphere_bytes += bytes;
        for (int py = t; py < b; py++) {
            float ry = (H * .5f - py - .5f) / F;
            for (int px = l; px < rt; px++) {
                SphereSample *q = data + (size_t)(py - t) * (rt - l) + (px - l);
                q->ty[0] = q->ty[1] = UINT16_MAX;
                float rx = (px + .5f - W * .5f) / F, aa = 1 + rx * rx + ry * ry,
                      bb = rx * cx + ry * cy + d;
                float disc = bb * bb - aa * (cx * cx + cy * cy + d * d - r * r);
                if (disc <= 0)
                    continue;
                float sq = sqrtf(disc);
                for (int side = 0; side < 2; side++) {
                    float dist = (bb + (side ? -sq : sq)) / aa;
                    if (dist <= 0)
                        continue;
                    float sx = (dist * rx - cx) / r, sy = (dist * ry - cy) / r, sz = (d - dist) / r;
                    float phi = acosf(clamp(sy, -1, 1));
                    if (phi < phi_min || phi > phi_max)
                        continue;
                    float v = blue ? (1 - sy) * .5f : (phi - phi_min) / (phi_max - phi_min);
                    unsigned ty = (unsigned)(clamp(v, 0, .999999f) * a.h);
                    if (ty >= a.h)
                        continue;
                    q->az[side] = atan2f(sz, sx);
                    q->ty[side] = (uint16_t)ty;
                }
            }
        }
    }
    const SphereSample *q = c->sample;
    for (int py = t; py < b; py++)
        for (int px = l; px < rt; px++, q++)
            for (int side = 0; side < 2; side++) {
                unsigned ty = q->ty[side];
                if (ty == UINT16_MAX)
                    continue;
                float u = (q->az[side] + rot) / (2 * PI);
                u -= floorf(u);
                unsigned tx = (unsigned)(u * a.w);
                if (tx < a.w)
                    put(px, py, a.rgba + ((size_t)ty * a.w + tx) * 4, blue ? .80f : 1.f);
            }
    return 1;
}
/* Analytic sphere projection of source band textures and positions.
   Two ordered surfaces preserve transparent shell appearance. */
static void sphere(EndArt a, float cx, float cy, float d, float r, float phi_min, float phi_max,
                   float rot, int blue, unsigned cache_slot) {
    if (r <= .0001f)
        return;
    float sd = fmaxf(.025f, d - r), width = F * r / sd;
    float x = W * .5f + F * cx / d, y = H * .5f - F * cy / d;
    int l = blue ? 0 : (int)clamp(floorf(x - width - 3), 0, W),
        rt = blue ? W : (int)clamp(ceilf(x + width + 3), 0, W);
    int t = blue ? 0 : (int)clamp(floorf(y - width - 3), 0, H),
        b = blue ? H : (int)clamp(ceilf(y + width + 3), 0, H);
    if (cached_sphere(a, cx, cy, d, r, phi_min, phi_max, rot, blue, cache_slot, l, rt, t, b))
        return;
    for (int py = t; py < b; py++) {
        float ry = (H * .5f - py - .5f) / F;
        for (int px = l; px < rt; px++) {
            float rx = (px + .5f - W * .5f) / F, aa = 1 + rx * rx + ry * ry,
                  bb = rx * cx + ry * cy + d;
            float disc = bb * bb - aa * (cx * cx + cy * cy + d * d - r * r);
            if (disc <= 0)
                continue;
            float sq = sqrtf(disc);
            for (int side = 0; side < 2; side++) {
                float dist = (bb + (side ? -sq : sq)) / aa;
                if (dist <= 0)
                    continue;
                float sx = (dist * rx - cx) / r, sy = (dist * ry - cy) / r, sz = (d - dist) / r;
                float phi = acosf(clamp(sy, -1, 1));
                if (phi < phi_min || phi > phi_max)
                    continue;
                float u = (atan2f(sz, sx) + rot) / (2 * PI);
                u -= floorf(u);
                float v = blue ? (1 - sy) * .5f : (phi - phi_min) / (phi_max - phi_min);
                unsigned tx = (unsigned)(u * a.w), ty = (unsigned)(clamp(v, 0, .999999f) * a.h);
                if (tx < a.w && ty < a.h)
                    put(px, py, a.rgba + ((size_t)ty * a.w + tx) * 4, blue ? .80f : 1.f);
            }
        }
    }
}
int end_dialog_draw(EndDialog *d, uint32_t *fb, int stride) {
    if (!d->storage || !fb || stride < LV_WIDTH)
        return 0;
    for (unsigned i = 0; i < W * H; i++)
        canvas[i] = 0xff000000u;
    EndArt *a = d->art;
    float t = d->ms * .001f;
    if (d->ms < d->ready) {
        int frame = end_dialog_frame(d);
        const EndArt *image = frame < 0 ? NULL : end_dialog_art_at(d, 7 + (unsigned)frame);
        if (!image)
            return 0;
        sprite(*image, .25f, 1, -5, 22, 1, 1, 1, 0);
        float collapse = d->ms > d->outro + OUTRO ? (d->ms - d->outro - OUTRO) * .001f : 0;
        if (collapse > 0 && sphere_bytes)
            end_render_cache_reset();
        float blue = collapse > .52f ? fmaxf(0, 1 - (collapse - .52f) / 1.73205f) : 1;
        sphere(a[0], 0, 0, 1.5f, blue, PI * .25f, PI * .75f, -t * .4f - collapse * .8f, 1,
               collapse == 0 ? 0 : 5);
        static const float s[4][4] = {{.2f, .3f, .8f, .1f},
                                      {-.2f, .3f, .8f, .15f},
                                      {-.25f, -.2f, .74f, .13f},
                                      {.25f, -.15f, .7f, .11f}};
        for (unsigned i = 0; i < 4; i++)
            sphere(a[1], s[i][0], s[i][1], s[i][2], fmaxf(0, s[i][3] - collapse * .288675f),
                   PI * .1f, PI * .9f, t * .4f + collapse * .4f, 0, collapse == 0 ? i + 1 : 5);
    } else {
        if (sphere_bytes)
            end_render_cache_reset();
        unsigned phase = d->prompt_frame % 4, cursor = (d->prompt_frame / 2) % 8;
        /* Original source tables g_site_prompt_sprites: each strip is 160x14,
           placed at x=0 and x=160, y=113, using adjacent phase rows. */
        prompt_blit(a[3], 0, 113, 0, phase * 14, 160, 14, 128, 0);
        prompt_blit(a[3], 160, 113, 0, ((phase + 1) % 4) * 14, 160, 14, 128, 0);
        float angle = prompt_angle(d), cs = cosf(angle), sn = sinf(angle);
        for (int y = H / 2 - 8; y < H / 2 + 8; y++)
            for (int x = W / 2 - 8; x < W / 2 + 8; x++) {
                float X = x + .5f - W * .5f, Y = y + .5f - H * .5f;
                if (fabsf(X * cs - Y * sn) < F * .02f && fabsf(X * sn + Y * cs) < F * .02f)
                    canvas[y * W + x] = 0xff000000u;
            }
        if (d->flash_brightness)
            prompt_blit(a[2], 74, 113, 0, 0, a[2].w, a[2].h, d->flash_brightness, 1);
        /* Imported crops omit the outer columns of the original sprite
           cells. Preserve their offsets rather than stretching them. */
        prompt_blit(a[6], 138, 72, 0, 0, a[6].w, a[6].h, 128, 0);
        prompt_blit(a[5], 129, 144, 0, 0, a[5].w, a[5].h, 128, 0);
        /* Eight 16x16 source cursor cells were cropped as a 62x30 atlas;
           clipping the removed outer border avoids sampling adjacent cells. */
        unsigned col = cursor % 4, row = cursor / 4;
        unsigned u = col ? col * 16 - 1 : 0, v = row ? 15 : 0;
        unsigned cw = col == 0 || col == 3 ? 15 : 16, ch = 15;
        prompt_blit(a[4], 152 + (col == 0), d->selection ? 152 + (row == 0) : 88 + (row == 0), u, v,
                    cw, ch, 128, 0);
        d->presented = 1;
    }
    render_present_4x3(fb, stride, canvas);
    return 1;
}

void tak_close(TakScene *t) {
    if (t) {
        end_dialog_close(&t->rig);
        memset(t, 0, sizeof *t);
    }
}
int tak_load(TakScene *t, const char *root, const char *sound) {
    tak_close(t);
    if (!root || strlen(root) > 430 || !sound || strlen(sound) >= sizeof t->path)
        return -1;
    SoundReader reader;
    int ok = sound_reader_open(&reader, sound);
    if (ok != 1)
        return ok;
    SoundInfo info = reader.info;
    if (info.rate != 48000 || !info.frames || info.frames > 172800000u) {
        sound_reader_close(&reader);
        return -1;
    }
    unsigned count = (info.frames + 4799) / 4800;
    t->rig.mouth = malloc(count);
    if (!t->rig.mouth) {
        sound_reader_close(&reader);
        return -1;
    }
    unsigned remain = info.frames;
    int16_t buffer[4800 * 2];
    for (unsigned i = 0; i < count; i++) {
        unsigned n = remain > 4800 ? 4800 : remain;
        if (sound_reader_read(&reader, buffer, n) != n) {
            sound_reader_close(&reader);
            tak_close(t);
            return -1;
        }
        double sum = 0;
        for (unsigned j = 0; j < n; j++) {
            const int16_t *p = buffer + j * info.channels;
            float pcm = p[0];
            if (info.channels == 2)
                pcm = (pcm + p[1]) * .5f;
            double v = 128.0 + pcm / 256.0;
            sum += v * v;
        }
        double rms = sqrt(sum / n);
        t->rig.mouth[i] = (unsigned char)(rms >= 130 ? 0 : rms >= 129 ? 33 : rms > 128 ? 32 : 31);
        remain -= n;
    }
    sound_reader_close(&reader);
    t->audio_ms = (info.frames + 47) / 48;
    t->rig.mouth_count = count;
    t->rig.outro = INTRO + t->audio_ms;
    t->rig.ready = t->rig.outro + OUTRO;
    int r = load_art(&t->rig, root);
    if (r != 1) {
        tak_close(t);
        return r;
    }
    strcpy(t->path, sound);
    return 1;
}
int tak_tick(TakScene *t, int dt) {
    EndDialog *d = &t->rig;
    if (!d->storage || dt < 0)
        return -1;
    if (dt > 1000) {
        d->paused = 1;
        if (d->audible)
            sound_pause(1);
        return 0;
    }
    if (d->paused)
        return 0;
    if (d->ms >= d->ready)
        return d->presented ? 1 : 0;
    unsigned next = d->ms + (unsigned)dt;
    if (!t->started && next >= INTRO) {
#ifdef __vita__
        if (!sound_start(t->path))
            return -1;
        d->audible = 1;
#endif
        t->started = 1;
        d->ms = INTRO;
        return 0;
    }
    if (d->audible && t->started && d->ms < d->outro) {
        /* Mouth animation follows real source PCM; play the original
           outro only after the speech stream has drained. */
        SoundStats fg;
        sound_stats(false, &fg);
        unsigned speech = d->ms - INTRO;
        if (media_audio_advance(&fg, 48000u, t->audio_ms, 0, (unsigned)dt, &speech) ==
            MEDIA_AUDIO_ERROR)
            return -1;
        d->ms = INTRO + speech;
    } else
        d->ms = next > d->ready ? d->ready : next;
    return 0;
}
void tak_key(TakScene *t) {
    if (t && t->rig.paused) {
        t->rig.paused = 0;
        if (t->rig.audible)
            sound_pause(0);
    }
}
int tak_draw(TakScene *t, uint32_t *fb, int stride) {
    EndDialog *d = &t->rig;
    if (!d->storage || !fb || stride < LV_WIDTH)
        return 0;
    for (unsigned i = 0; i < W * H; i++)
        canvas[i] = 0xff000000u;
    int frame = end_dialog_frame(d);
    if (frame < 0 || frame >= 63)
        return 0;
    const EndArt *image = end_dialog_art_at(d, 7 + (unsigned)frame);
    if (!image)
        return 0;
    sprite(*image, .25f, 1, -5, 22, 1, 1, 1, 0);
    if (d->ms >= d->ready)
        d->presented = 1;
    render_present_4x3(fb, stride, canvas);
    return 1;
}

/* GPU equivalent of the original 320x240 perspective compositor. The PS1
   sphere surfaces are tessellated once per frame, rather than evaluating
   an expensive ray/atan2/acos and blend for every output pixel on CPU.
   Static assets and the native 4:3 viewport are unchanged. */
static int end_gpu_tri(const HubGpuCommands *c, EndArt a, HubGpuVertex p, HubGpuVertex q,
                       HubGpuVertex r, float alpha, int token) {
    HubArt art = {a.w, a.h, a.rgba};
    HubGpuVertex v[3] = {p, q, r};
    return c->tri(c->ctx, &art, v, 1, alpha, 0, 0, token) > 0;
}
static int end_gpu_rect(const HubGpuCommands *c, EndAddTri add, EndArt a, float x, float y, float w,
                        float h, float depth, float u0, float v0, float u1, float v1, float alpha,
                        int token, int additive) {
    if (w <= 0 || h <= 0)
        return 1;
    float l = fmaxf(x, 0), r = fminf(x + w, W), t = fmaxf(y, 0), b = fminf(y + h, H);
    if (l >= r || t >= b)
        return 1;
    float lu = u0 + (u1 - u0) * (l - x) / w, ru = u0 + (u1 - u0) * (r - x) / w,
          tv = v0 + (v1 - v0) * (t - y) / h, bv = v0 + (v1 - v0) * (b - y) / h;
    HubGpuVertex p = {l + 52, t, depth, lu, tv}, q = {r + 52, t, depth, ru, tv},
                 z = {r + 52, b, depth, ru, bv}, k = {l + 52, b, depth, lu, bv};
    if (additive) {
        HubArt art = {a.w, a.h, a.rgba};
        HubGpuVertex first[3] = {p, q, z}, last[3] = {p, z, k};
        return add && add(c->ctx, &art, first, alpha) > 0 && add(c->ctx, &art, last, alpha) > 0;
    }
    return end_gpu_tri(c, a, p, q, z, alpha, token) && end_gpu_tri(c, a, p, z, k, alpha, token);
}
static int end_gpu_sprite(const HubGpuCommands *c, EndArt a, int token) {
    float sw = F * a.w * 22 * .001f / 5, sh = F * a.h * 22 * .001f / 5;
    return end_gpu_rect(c, NULL, a, W * .5f + F * .25f / 5 - sw * .5f, H * .5f - F / 5 - sh * .5f,
                        sw, sh, 5, 0, 0, 1, 1, 1, token, 0);
}
typedef struct {
    HubGpuVertex v;
    float x, y, z;
} EndSphereVertex;
static int end_gpu_sphere(const HubGpuCommands *c, EndArt a, float cx, float cy, float d,
                          float radius, float pmin, float pmax, float rot, int blue) {
    if (radius <= .0001f)
        return 1;
    enum { MAXL = 64, MAXP = 18 };
    EndSphereVertex verts[MAXP + 1][MAXL + 1];
    const unsigned nl = blue ? 64 : 32, np = blue ? 18 : 14;
    float sr = sinf(rot), cr = cosf(rot);
    for (unsigned i = 0; i <= np; i++) {
        float phi = pmin + (pmax - pmin) * i / np, sy = cosf(phi), sphi = sinf(phi);
        float v = blue ? (1 - sy) * .5f : (float)i / np;
        for (unsigned j = 0; j <= nl; j++) {
            float az = 2 * PI * j / nl, ca = cosf(az), sa = sinf(az);
            float sx = sphi * (ca * cr + sa * sr), sz = sphi * (sa * cr - ca * sr);
            float x = cx + radius * sx, y = cy + radius * sy, z = d - radius * sz;
            if (z <= .03f)
                return 0;
            verts[i][j] = (EndSphereVertex){
                {212 + F * x / z, 120 - F * y / z, z, (float)j / nl, v}, sx, sy, sz};
        }
    }
    /* Backward ray intersection first, forward second. Split by facing of
       triangle centroid; source shell is transparent and uses painter order. */
    for (int front = 0; front <= 1; front++)
        for (unsigned i = 0; i < np; i++)
            for (unsigned j = 0; j < nl; j++) {
                EndSphereVertex *p = &verts[i][j], *q = &verts[i][j + 1], *r = &verts[i + 1][j + 1],
                                *s = &verts[i + 1][j];
                EndSphereVertex *t[2][3] = {{p, q, r}, {p, r, s}};
                for (unsigned k = 0; k < 2; k++) {
                    float nx = t[k][0]->x + t[k][1]->x + t[k][2]->x,
                          ny = t[k][0]->y + t[k][1]->y + t[k][2]->y,
                          nz = t[k][0]->z + t[k][1]->z + t[k][2]->z;
                    int facing = (-cx * nx - cy * ny + d * nz) > 3 * radius;
                    if (facing == front &&
                        !end_gpu_tri(c, a, t[k][0]->v, t[k][1]->v, t[k][2]->v, blue ? .8f : 1.f, 0))
                        return 0;
                }
            }
    return 1;
}
static int end_gpu_prompt_rect(const HubGpuCommands *c, EndAddTri add, EndArt a, int x, int y,
                               unsigned u, unsigned v, unsigned w, unsigned h, unsigned brightness,
                               int additive) {
    if (u + w > a.w || v + h > a.h)
        return 0;
    return end_gpu_rect(c, add, a, x, y, w, h, 1, (float)u / a.w, (float)v / a.h,
                        (float)(u + w) / a.w, (float)(v + h) / a.h, brightness / 128.f, 0,
                        additive);
}
int end_dialog_emit_gpu(EndDialog *d, int tak, const HubGpuCommands *c, EndAddTri add) {
    if (!d || !d->storage || !c || !c->tri)
        return 0;
    EndArt *a = d->art;
    if (tak || d->ms < d->ready) {
        int frame = end_dialog_frame(d);
        const EndArt *image =
            frame >= 0 && frame < 63 ? end_dialog_art_at(d, 7 + (unsigned)frame) : NULL;
        if (!image)
            return 0;
        /* Distinct dynamic texture namespace from motion and movie. The
           cached original frame can be overwritten by source I/O. */
        int token = (int)(0xc0000000u | ((d->gpu_generation & 0x003fffffu) << 6) | (unsigned)frame);
        if (!end_gpu_sprite(c, *image, token))
            return 0;
        if (tak) {
            if (d->ms >= d->ready)
                d->presented = 1;
            return 1;
        }
        float t = d->ms * .001f,
              collapse = d->ms > d->outro + OUTRO ? (d->ms - d->outro - OUTRO) * .001f : 0;
        float blue = collapse > .52f ? fmaxf(0, 1 - (collapse - .52f) / 1.73205f) : 1;
        if (!end_gpu_sphere(c, a[0], 0, 0, 1.5f, blue, PI * .25f, PI * .75f,
                            -t * .4f - collapse * .8f, 1))
            return 0;
        static const float s[4][4] = {{.2f, .3f, .8f, .1f},
                                      {-.2f, .3f, .8f, .15f},
                                      {-.25f, -.2f, .74f, .13f},
                                      {.25f, -.15f, .7f, .11f}};
        for (unsigned i = 0; i < 4; i++)
            if (!end_gpu_sphere(c, a[1], s[i][0], s[i][1], s[i][2],
                                fmaxf(0, s[i][3] - collapse * .288675f), PI * .1f, PI * .9f,
                                t * .4f + collapse * .4f, 0))
                return 0;
    } else {
        unsigned phase = d->prompt_frame % 4, cursor = (d->prompt_frame / 2) % 8;
        if (!end_gpu_prompt_rect(c, add, a[3], 0, 113, 0, phase * 14, 160, 14, 128, 0) ||
            !end_gpu_prompt_rect(c, add, a[3], 160, 113, 0, ((phase + 1) % 4) * 14, 160, 14, 128,
                                 0))
            return 0;
        static const unsigned char black[4] = {0, 0, 0, 255};
        EndArt square = {1, 1, black};
        float angle = prompt_angle(d), cs = cosf(angle), sn = sinf(angle), r = F * .02f;
        HubGpuVertex p[4];
        for (unsigned i = 0; i < 4; i++) {
            float x = i == 0 || i == 3 ? -r : r, y = i < 2 ? -r : r;
            p[i] = (HubGpuVertex){212 + x * cs + y * sn, 120 - x * sn + y * cs, 1, 0, 0};
        }
        if (!end_gpu_tri(c, square, p[0], p[1], p[2], 1, 0) ||
            !end_gpu_tri(c, square, p[0], p[2], p[3], 1, 0))
            return 0;
        if (d->flash_brightness && !end_gpu_prompt_rect(c, add, a[2], 74, 113, 0, 0, a[2].w, a[2].h,
                                                        d->flash_brightness, 1))
            return 0;
        if (!end_gpu_prompt_rect(c, add, a[6], 138, 72, 0, 0, a[6].w, a[6].h, 128, 0) ||
            !end_gpu_prompt_rect(c, add, a[5], 129, 144, 0, 0, a[5].w, a[5].h, 128, 0))
            return 0;
        unsigned col = cursor % 4, row = cursor / 4, u = col ? col * 16 - 1 : 0, v = row ? 15 : 0,
                 cw = col == 0 || col == 3 ? 15 : 16;
        if (!end_gpu_prompt_rect(c, add, a[4], 152 + (col == 0),
                                 d->selection ? 152 + (row == 0) : 88 + (row == 0), u, v, cw, 15,
                                 128, 0))
            return 0;
        d->presented = 1;
    }
    return 1;
}
