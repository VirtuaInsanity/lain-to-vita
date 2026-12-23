#include "idle.h"
#include "sound.h"
#include "media_audio_clock.h"
#include <stdio.h>
#include <errno.h>
#include <math.h>
#include <string.h>
static unsigned random15(uint32_t *r) {
    *r = *r * 1103515245u + 12345u;
    return (*r >> 16) & 32767u;
}
IdleChoice idle_pick(unsigned site, unsigned parts, uint32_t *r) {
    IdleChoice c = {{0}, 0, site};
    /* PS1 idle_play_random_media: even selects movie, odd selects voice.
    The movie pool draw happens before the conditional Site-B PO draw.
    The original reseeds the global LCG with the next 15-bit result. */
    c.video = (random15(r) & 1) == 0;
    if (!c.video) {
        unsigned n = random15(r);
        if (site)
            snprintf(c.id, sizeof c.id, "BV%02u", n / 3640 > 9 ? 9 : n / 3640);
        else
            snprintf(c.id, sizeof c.id, "00%02ua", n / 3640 > 9 ? 9 : n / 3640);
    } else {
        unsigned id = random15(r) / (site ? 4681 : 1489) + (site ? 0x2d4u : 0x2c5u);
        if (site && parts == 63 && random15(r) / 10922 == 1)
            id = 0x2dbu + random15(r) % 2;
        unsigned max = site * 2 + 0x2dau;
        if (id > max)
            id = max;
        if (id >= 0x2dbu)
            snprintf(c.id, sizeof c.id, "PO%u", id - 0x2dau);
        else
            snprintf(c.id, sizeof c.id, "INS%02u", id - 0x2c4u);
    }
    unsigned next_seed = random15(r);
    *r = next_seed;
    return c;
}
void idle_close(IdleScene *s) {
    if (!s)
        return;
    if (s->audible)
        sound_stop();
    clip_close(&s->clip);
    media_view_node_close(&s->visual);
    memset(s, 0, sizeof *s);
}
/* Explicit original-disc duplicate routing. The importer compares every
   Mode2 sector byte except the LBA-specific sync/address/mode header.
   A separate marker makes a missing/corrupt B variant fail closed. A
   legacy unmarked common file is permitted only if there is no alternate
   B file indicating an incomplete or unmanaged split import. */
int idle_video_path(const char *root, IdleChoice c, char *out, size_t cap) {
    if (!root || !out || !cap || !c.video || c.site > 1)
        return 0;
    const char *suffix = "";
    if (c.site == 1 && strlen(c.id) == 5 && !memcmp(c.id, "INS", 3) && c.id[3] >= '0' &&
        c.id[3] <= '9' && c.id[4] >= '0' && c.id[4] <= '9') {
        unsigned n = (unsigned)(c.id[3] - '0') * 10u + (unsigned)(c.id[4] - '0');
        if (n < 16 || n > 22)
            return 0;
        char path[512];
        int k = snprintf(path, sizeof path, "%s/special/idle/%s-b.route", root, c.id);
        if (k < 0 || (size_t)k >= sizeof path)
            return 0;
        FILE *f = fopen(path, "rb");
        if (f) {
            char b[16];
            size_t got = fread(b, 1, sizeof b, f);
            int ok = !ferror(f);
            fclose(f);
            static const char shared[] = "LVIB1 shared\n", separate[] = "LVIB1 separate\n";
            if (!ok)
                return 0;
            if (got == sizeof separate - 1 && !memcmp(b, separate, got))
                suffix = "-b";
            else if (got != sizeof shared - 1 || memcmp(b, shared, got))
                return 0;
        } else {
            if (errno != ENOENT)
                return 0;
            /* No source proof yet; retain old common-file compatibility only if
      neither alternate file exists, never hide an unmanaged B stream. */
            for (unsigned i = 0; i < 3; i++) {
                k = snprintf(path, sizeof path, "%s/special/idle/%s-b.%s", root, c.id,
                             i == 0   ? "lvc"
                             : i == 1 ? "wav"
                                      : "flac");
                if (k < 0 || (size_t)k >= sizeof path)
                    return 0;
                f = fopen(path, "rb");
                if (f) {
                    fclose(f);
                    return 0;
                }
                if (errno != ENOENT)
                    return 0;
            }
        }
    }
    int k = snprintf(out, cap, "%s/special/idle/%s%s.lvc", root, c.id, suffix);
    return k >= 0 && (size_t)k < cap;
}
int idle_voice_folder(const char *root, IdleChoice c, char *out, size_t cap) {
    if (!root || !out || !cap || c.video || c.site > 1)
        return 0;
    /* The original Site B voice pool is not the Site A catalog nodes nor
    the web Site B pool. Dedicated Disc2 LAIN21 + SITEB art only. */
    if (c.site == 1 &&
        (strlen(c.id) != 4 || memcmp(c.id, "BV0", 3) || c.id[3] < '0' || c.id[3] > '9'))
        return 0;
    int n = snprintf(out, cap, c.site ? "%s/special/idle/%s" : "%s/nodes/%s", root, c.id);
    return n >= 0 && (size_t)n < cap;
}
int idle_open(IdleScene *s, const char *root, IdleChoice c) {
    idle_close(s);
    char p[512], folder[480], wav[512];
    if (!root || strlen(root) > 400)
        return 0;
    s->choice = c;
    if (c.video) {
        if (!idle_video_path(root, c, p, sizeof p) || !clip_open(&s->clip, p))
            goto fail;
        uint64_t d =
            ((uint64_t)s->clip.frames * 1000 * s->clip.fps_den + s->clip.fps - 1) / s->clip.fps;
        if (!d || d > 3600000u)
            goto fail;
        s->duration = (unsigned)d;
        size_t n = strlen(p);
        if (n < 4 || n >= sizeof wav)
            goto fail;
        memcpy(wav, p, n - 3);
        memcpy(wav + n - 3, "wav", 4);
    } else {
        if (!idle_voice_folder(root, c, folder, sizeof folder))
            goto fail;
        int k = snprintf(wav, sizeof wav, "%s/audio/%s.wav", folder, c.id);
        if (k < 0 || (size_t)k >= sizeof wav)
            goto fail;
        int loaded = media_view_node_load(&s->visual, folder);
        if (loaded < 0 || (c.site == 1 && (loaded != 1 || s->visual.slide_count != 3)))
            goto fail;
    }
    SoundInfo a;
    int audio = sound_read_info(wav, &a);
    if (audio == 1) {
        uint64_t d = ((uint64_t)a.frames * 1000 + a.rate - 1) / a.rate;
        if (!d || d > 3600000u)
            goto fail;
        if (d > s->duration)
            s->duration = (unsigned)d;
        s->audio_rate = a.rate;
#ifdef __vita__
        if (!sound_start(wav))
            goto fail;
        s->audible = 1;
#endif
    } else if (!c.video || audio < 0)
        goto fail;
    if (!s->duration)
        goto fail;
    s->active = 1;
    return 1;
fail:
    idle_close(s);
    return 0;
}
int idle_tick(IdleScene *s, int dt) {
    if (dt > 1000) {
        s->paused = 1;
        if (s->audible)
            sound_pause(1);
        return 0;
    }
    if (s->paused || dt < 0)
        return 0;
    if (s->audible) {
        SoundStats fg;
        sound_stats(false, &fg);
        return media_audio_advance(&fg, s->audio_rate, s->duration, s->choice.video, (unsigned)dt,
                                   &s->ms);
    }
    s->ms += (unsigned)dt;
    return s->ms >= s->duration;
}
int idle_key(IdleScene *s, enum Key key) {
    if (s->paused) {
        s->paused = 0;
        if (s->audible)
            sound_pause(0);
        return 0;
    }
    return key == K_X;
}
int idle_draw(IdleScene *s, uint32_t *fb, int stride) {
    if (!s->active || !fb || stride < LV_WIDTH)
        return 0;
    for (int y = 0; y < LV_HEIGHT; y++)
        for (int x = 0; x < LV_WIDTH; x++)
            fb[y * stride + x] = 0xff000000u;
    int iw = render_viewport_width(), l = render_viewport_left();
    if (s->choice.video)
        return clip_draw(&s->clip, fb, stride, l, 0, iw, LV_HEIGHT, s->ms);
    return media_view_idle_draw(&s->visual, s->ms, s->duration, fb, stride);
}

int idle_orb_load(const char *root, unsigned char *rgba) {
    char p[512];
    snprintf(p, sizeof p, "%s/special/idle/orb.lvo", root);
    FILE *f = fopen(p, "rb");
    if (!f)
        return 0;
    unsigned char h[8];
    int ok = fread(h, 1, 8, f) == 8 && !memcmp(h, "LVO1\100\0\100\0", 8) &&
             fread(rgba, 1, 64 * 64 * 4, f) == 64 * 64 * 4 && fgetc(f) == EOF;
    fclose(f);
    return ok;
}
static unsigned add(unsigned a, unsigned b) {
    return a + b > 255 ? 255 : a + b;
}
void idle_orb_draw(const unsigned char *rgba, float cx, float cy, unsigned ms, uint32_t *fb,
                   int stride) {
    if (!rgba || !fb || stride < LV_WIDTH)
        return;
    float t = fminf(1, ms / 600.f);
    float radius = 55 * (1 + 3 * t);
    float x = LV_WIDTH * .5f + cx * (1 - t), y = LV_HEIGHT * .5f + cy * (1 - t);
    int l = (int)fmaxf(0, x - radius), r = (int)fminf(LV_WIDTH, x + radius),
        top = (int)fmaxf(0, y - radius), bot = (int)fminf(LV_HEIGHT, y + radius);
    for (int j = top; j < bot; j++)
        for (int i = l; i < r; i++) {
            unsigned u = (unsigned)((i - x + radius) * 32 / radius),
                     v = (unsigned)((j - y + radius) * 32 / radius);
            if (u >= 64 || v >= 64)
                continue;
            const unsigned char *p = rgba + 4 * (v * 64 + u);
            uint32_t q = fb[j * stride + i];
            unsigned a = p[3] * 3 / 2;
            if (a > 255)
                a = 255;
            fb[j * stride + i] = 0xff000000u | add(q & 255, p[0] * a / 255) |
                                 add((q >> 8) & 255, p[1] * a / 255) << 8 |
                                 add((q >> 16) & 255, p[2] * a / 255) << 16;
        }
}
