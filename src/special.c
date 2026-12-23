#include "special.h"
#include "render.h"
#ifdef __vita__
#include "gpu_backend.h"
#endif
#include "sound.h"
#include "media_audio_clock.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

enum { CHANGE_MS = 3500, BOOT_MS = 1500, MIN_CAPTURE_MS = 100, MAX_CAPTURE_MS = 60000 };
static int number(const char **p, uint32_t *n) {
    while (isspace((unsigned char)**p))
        ++*p;
    if (!isdigit((unsigned char)**p))
        return 0;
    *n = 0;
    while (isdigit((unsigned char)**p)) {
        *n = *n * 10 + (uint32_t)(*(*p)++ - '0');
        if (*n > MAX_CAPTURE_MS)
            return 0;
    }
    return 1;
}
static int ready_file(const char *path, Special *s) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    char b[96];
    size_t n = fread(b, 1, sizeof b - 1, f);
    int ok = n > 0 && n < sizeof b - 1 && !ferror(f) && !memchr(b, 0, n);
    if (fclose(f))
        ok = 0;
    if (!ok)
        return -1;
    b[n] = '\0';
    const char *p = b;
    if (!number(&p, &s->ready_ms))
        return -1;
    while (isspace((unsigned char)*p))
        ++p;
    if (*p) {
        if (!number(&p, &s->loop_start) || !number(&p, &s->loop_end))
            return -1;
        while (isspace((unsigned char)*p))
            ++p;
        if (*p)
            return -1;
    }
    if (s->ready_ms < MIN_CAPTURE_MS || s->ready_ms >= s->duration)
        return -1;
    if (s->loop_end &&
        (s->loop_start < s->ready_ms || s->loop_start >= s->loop_end || s->loop_end > s->duration))
        return -1;
    if (!s->loop_end && s->loop_start)
        return -1;
    return 1;
}
static int exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}
void special_close(Special *s) {
    if (!s)
        return;
    if (s->audible)
        sound_stop();
    clip_close(&s->clip);
    gate_close(&s->gate);
    sskn_close(&s->sskn);
    credits_close(&s->credits);
    s->active = s->paused = s->has_ready_frame = s->failed = s->audible = 0;
    s->ready_sfx[0] = 0;
    s->ms = s->duration = s->ready_ms = s->loop_start = s->loop_end = 0;
}
SpecialResult special_begin(Special *s, SpecialKind kind, const char *root, unsigned variant) {
    if (!s)
        return SPECIAL_BAD_INPUT;
    special_close(s);
    if (!root || strlen(root) > 430 ||
        !((kind == SPECIAL_GATE && variant >= 1 && variant <= 4) ||
          (kind == SPECIAL_CHANGE && variant <= 1) || (kind == SPECIAL_BOOT && variant == 0) ||
          (kind == SPECIAL_SSKN && variant == 0) ||
          (kind == SPECIAL_POLYTAN && variant > 0 && variant <= 63)))
        return SPECIAL_BAD_INPUT;
    if (kind == SPECIAL_POLYTAN) {
        int ret = polytan_load(&s->sskn, root, variant);
        if (ret <= 0)
            return ret < 0 ? SPECIAL_BAD_INPUT : SPECIAL_MISSING;
        s->kind = kind;
        s->active = 1;
        if (variant == 63) {
            char path[480];
            snprintf(path, sizeof path, "%s/sfx/snd_30.wav", root);
            s->audible = sound_effect_start(path);
        }
        return SPECIAL_STARTED;
    }
    if (kind == SPECIAL_SSKN) {
        int ret = sskn_load(&s->sskn, root);
        if (ret <= 0)
            return ret < 0 ? SPECIAL_BAD_INPUT : SPECIAL_MISSING;
        s->kind = kind;
        s->active = 1;
        return SPECIAL_STARTED;
    }
    if (kind == SPECIAL_GATE) {
        int native = gate_load(&s->gate, root, variant);
        if (native < 0)
            return SPECIAL_BAD_INPUT;
        if (native > 0) {
            s->kind = kind;
            s->ready_ms = s->gate.ready_ms;
            s->active = 1;
            if (variant == 4)
                snprintf(s->ready_sfx, sizeof s->ready_sfx, "%s/sfx/snd_30.wav", root);
            return SPECIAL_STARTED;
        }
    }
    char base[480], path[496];
    if (kind == SPECIAL_GATE)
        snprintf(base, sizeof base, "%s/special/gate-%u", root, variant);
    else if (kind == SPECIAL_CHANGE)
        snprintf(base, sizeof base, "%s/special/change-%c", root, (char)('a' + variant));
    else
        snprintf(base, sizeof base, "%s/special/boot", root);
    snprintf(path, sizeof path, "%s.lvc", base);
    if (!exists(path))
        return SPECIAL_MISSING;
    if (!clip_open(&s->clip, path))
        return SPECIAL_BAD_INPUT;
    uint64_t time =
        ((uint64_t)s->clip.frames * 1000 * s->clip.fps_den + s->clip.fps - 1) / s->clip.fps;
    if (time < MIN_CAPTURE_MS || time > MAX_CAPTURE_MS)
        goto bad;
    s->duration = (uint32_t)time;
    s->kind = kind;
    if (kind == SPECIAL_GATE) {
        snprintf(path, sizeof path, "%s.ready", base);
        int r = ready_file(path, s);
        if (!r) {
            special_close(s);
            return SPECIAL_MISSING;
        }
        if (r < 0)
            goto bad;
    } else if (kind == SPECIAL_CHANGE && s->duration < CHANGE_MS)
        goto bad;
    else if (kind == SPECIAL_BOOT &&
             (s->clip.width != 320 || s->clip.height != 240 || s->clip.pixel_size != 3 ||
              s->clip.frames != 29 || s->clip.fps != 60 || s->clip.fps_den != 1))
        goto bad;
    uint32_t p;
    if (!clip_draw(&s->clip, &p, 1, 0, 0, 1, 1, 0))
        goto bad;
    snprintf(path, sizeof path, "%s.wav", base);
    SoundInfo info;
    int audio_status = kind == SPECIAL_BOOT ? 0 : sound_read_info(path, &info);
    if (audio_status < 0)
        goto bad;
    if (audio_status == 1) {
#ifdef __vita__
        if (!sound_start(path))
            goto bad;
        s->audible = 1;
#endif
    }
    s->active = 1;
    return SPECIAL_STARTED;
bad:
    special_close(s);
    return SPECIAL_BAD_INPUT;
}
/* Original endroll movie + cue/TIM pack, and uninterrupted original sound. */
SpecialResult special_begin_credits(Special *s, const char *root, const SiteCatalog *cat,
                                    const SiteProgress *progress) {
    if (!s || !root || strlen(root) > 430)
        return SPECIAL_BAD_INPUT;
    special_close(s);
    char path[480];
    snprintf(path, sizeof path, "%s/special/credits.lve", root);
    int ret = credits_load(&s->credits, path, cat, progress);
    if (ret <= 0)
        return ret < 0 ? SPECIAL_BAD_INPUT : SPECIAL_MISSING;
    snprintf(path, sizeof path, "%s/special/endroll.lvc", root);
    if (!exists(path)) {
        special_close(s);
        return SPECIAL_MISSING;
    }
    if (!clip_open(&s->clip, path) || s->clip.width != 320 || s->clip.height != 240 ||
        s->clip.pixel_size != 3 || s->clip.fps != 15 || s->clip.fps_den != 1)
        goto invalid;
    uint32_t p;
    if (!clip_draw(&s->clip, &p, 1, 0, 0, 1, 1, 0))
        goto invalid;
    uint32_t video = (s->clip.frames * 1000u + 14u) / 15u;
    snprintf(path, sizeof path, "%s/special/endroll.wav", root);
    SoundInfo info;
    int ok = sound_read_info(path, &info);
    if (!ok) {
        special_close(s);
        return SPECIAL_MISSING;
    }
    if (ok != 1 || info.rate != 48000)
        goto invalid;
    uint64_t audio = ((uint64_t)info.frames * 1000 + 47999) / 48000;
    if (audio > 3600000u || audio > video + 2000u || audio + 2000u < video)
        goto invalid;
#ifdef __vita__
    if (!sound_start(path))
        goto invalid;
    s->audible = 1;
#endif
    s->duration = audio > video ? (uint32_t)audio : video;
    s->kind = SPECIAL_CREDITS;
    s->active = 1;
    return SPECIAL_STARTED;
invalid:
    special_close(s);
    return SPECIAL_BAD_INPUT;
}
static SpecialEvent failed(Special *s) {
    special_close(s);
    return SPECIAL_READ_ERROR;
}
SpecialEvent special_tick(Special *s, int dt) {
    if (!s || !s->active || dt < 0)
        return SPECIAL_IDLE;
    if (s->failed)
        return failed(s);
    if (s->kind == SPECIAL_POLYTAN) {
        sskn_tick(&s->sskn, dt);
        if (s->sskn.paused && s->audible)
            sound_pause(1);
        return SPECIAL_IDLE;
    }
    if (s->sskn.storage) {
        if (sskn_tick(&s->sskn, dt)) {
            int cancel = s->sskn.cancel;
            special_close(s);
            return cancel ? SPECIAL_CANCELLED : SPECIAL_DONE_SSKN;
        }
        return SPECIAL_IDLE;
    }
    if (dt > 1000) {
        s->paused = 1;
        if (s->audible)
            sound_pause(1);
        return SPECIAL_IDLE;
    }
    if (s->paused)
        return SPECIAL_IDLE;
    if (s->gate.storage) {
        /* Retain ready state; periodically wrap the rotation/time safely. */
        uint32_t next = s->ms + (uint32_t)dt;
        if (next > s->ready_ms + 3600000u)
            next = s->ready_ms + (next - s->ready_ms) % 100000u;
        s->ms = next;
        return SPECIAL_IDLE;
    }
    uint32_t next = s->ms + (uint32_t)dt;
    if (s->kind == SPECIAL_CREDITS) {
        /* Keep credits tied to source playback, including cold startup,
           starvation and the final hardware drain; then finish video tail. */
        if (s->audible) {
            SoundStats fg;
            sound_stats(false, &fg);
            unsigned playhead = s->ms;
            int clock = media_audio_advance(&fg, 48000u, s->duration, 1, (unsigned)dt, &playhead);
            if (clock == MEDIA_AUDIO_ERROR)
                return failed(s);
            next = playhead;
        }
        if (next >= s->duration) {
            if (s->has_ready_frame) {
                special_close(s);
                return SPECIAL_DONE_CREDITS;
            }
            s->ms = s->duration - 1;
            return SPECIAL_IDLE;
        }
        s->ms = next;
        return SPECIAL_IDLE;
    }
    if (s->kind == SPECIAL_BOOT) {
        if (next >= BOOT_MS) {
            special_close(s);
            return SPECIAL_DONE_BOOT;
        }
        s->ms = next;
        return SPECIAL_IDLE;
    }
    if (s->kind == SPECIAL_CHANGE && next >= CHANGE_MS) {
        uint32_t p;
        if (!clip_draw(&s->clip, &p, 1, 0, 0, 1, 1, CHANGE_MS - 1))
            return failed(s);
        special_close(s);
        return SPECIAL_DONE_CHANGE;
    }
    if (s->loop_end && next >= s->loop_end)
        next = s->loop_start + (next - s->loop_end) % (s->loop_end - s->loop_start);
    if (next >= s->duration)
        next = s->duration - 1;
    s->ms = next;
    return SPECIAL_IDLE;
}
SpecialEvent special_key(Special *s, enum Key key) {
    if (!s || !s->active)
        return SPECIAL_IDLE;
    if (!s->sskn.storage)
        return special_press(s);
    if (s->failed)
        return failed(s);
    Sskn *v = &s->sskn;
    if (v->paused) {
        v->paused = 0;
        if (s->audible)
            sound_pause(0);
        return SPECIAL_IDLE;
    }
    if (s->kind == SPECIAL_POLYTAN) {
        if (v->age >= 500 && v->ready_presented) {
            special_close(s);
            return SPECIAL_DONE_POLYTAN;
        }
        return SPECIAL_IDLE;
    }
    if (v->loading || v->fading || v->age < SSKN_FADE_MS)
        return SPECIAL_IDLE;
    if (key == K_UP)
        v->cancel = 0;
    if (key == K_DOWN)
        v->cancel = 1;
    if (key == K_X) {
        if (v->cancel) {
            v->fading = 1;
            v->fade_ms = 0;
            return SPECIAL_IDLE;
        }
        v->loading = 1;
        v->progress_ms = 0;
    }
    return SPECIAL_IDLE;
}
SpecialEvent special_press(Special *s) {
    if (!s || !s->active)
        return SPECIAL_IDLE;
    if (s->failed)
        return failed(s);
    if (s->kind == SPECIAL_POLYTAN)
        return special_key(s, K_TRI);
    if (s->sskn.storage)
        return SPECIAL_IDLE;
    if (s->paused) {
        s->paused = 0;
        if (s->audible)
            sound_pause(0);
        return SPECIAL_IDLE;
    }
    if (s->kind == SPECIAL_GATE && s->ms >= s->ready_ms && s->has_ready_frame) {
        special_close(s);
        return SPECIAL_DONE_GATE;
    }
    return SPECIAL_IDLE;
}
static void gate_presented(Special *s) {
    if (s->ms >= s->ready_ms) {
        if (!s->has_ready_frame && s->ready_sfx[0]) {
            (void)sound_effect_start(s->ready_sfx);
            s->ready_sfx[0] = 0;
        }
        s->has_ready_frame = 1;
    }
}
int special_draw_gpu(Special *s, const Scene *scene) {
#ifdef __vita__
    if (!s || !s->active || s->failed)
        return 0;
    if (s->kind == SPECIAL_CREDITS) {
        unsigned frame = s->ms * 15 / 1000 + 1;
        if (frame > s->clip.frames)
            frame = s->clip.frames;
        int shown = credits_next(&s->credits, frame);
        if (shown < 0)
            return 0;
        if (!lv_gpu_credits(&s->clip, s->ms, shown ? &s->credits : NULL, scene))
            return 0;
        if (frame == s->clip.frames)
            s->has_ready_frame = 1;
        return 1;
    }
    if (s->gate.storage) {
        if (!lv_gpu_gate(&s->gate, s->ms, scene))
            return 0;
        gate_presented(s);
        return 1;
    }
    if (s->sskn.storage)
        return lv_gpu_sskn(&s->sskn, scene);
    uint32_t time = s->ms;
    if (s->kind == SPECIAL_BOOT) {
        uint32_t frame = (time * 60 / 1000) % 29;
        time = (frame * 1000 + 59) / 60;
    }
    if (!lv_gpu_special_clip(&s->clip, time, scene))
        return 0;
    if (s->kind == SPECIAL_GATE && s->ms >= s->ready_ms)
        s->has_ready_frame = 1;
    return 1;
#else
    (void)s;
    (void)scene;
    return 0;
#endif
}
int special_draw(Special *s, uint32_t *fb, int stride) {
    if (!s || !s->active || s->failed || !fb || stride < LV_WIDTH)
        return 0;
    if (s->kind == SPECIAL_CREDITS) {
        unsigned frame = s->ms * 15 / 1000 + 1;
        if (frame > s->clip.frames)
            frame = s->clip.frames;
        int shown = credits_next(&s->credits, frame);
        /* Always read video, even when the original card replaces display;
           corrupted stream data must not progress silently. */
        if (shown < 0 || !clip_draw(&s->clip, fb, stride, 0, 0, LV_WIDTH, LV_HEIGHT, s->ms)) {
            s->failed = 1;
            return 0;
        }
        if (shown && !credits_draw(&s->credits, fb, stride, LV_WIDTH, LV_HEIGHT)) {
            s->failed = 1;
            return 0;
        }
        if (frame == s->clip.frames)
            s->has_ready_frame = 1;
        return 1;
    }
    if (s->kind == SPECIAL_POLYTAN)
        return polytan_draw(&s->sskn, fb, stride);
    if (s->sskn.storage)
        return sskn_draw(&s->sskn, fb, stride);
    if (s->gate.storage) {
        if (!gate_draw(&s->gate, s->ms, fb, stride)) {
            s->failed = 1;
            return 0;
        }
        gate_presented(s);
        return 1;
    }
    uint32_t time = s->ms;
    if (s->kind == SPECIAL_BOOT) {
        uint32_t frame = (time * 60 / 1000) % 29;
        time = (frame * 1000 + 59) / 60;
    }
    if (!clip_draw(&s->clip, fb, stride, 0, 0, LV_WIDTH, LV_HEIGHT, time)) {
        s->failed = 1;
        return 0;
    }
    if (s->kind == SPECIAL_GATE && s->ms >= s->ready_ms)
        s->has_ready_frame = 1;
    return 1;
}
