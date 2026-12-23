#include "title.h"
#include "voice_name.h"
#include "render.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    MIN_FILE = 8,
    LIMIT_BYTES = 5 * 1024 * 1024,
    AUTH_MS = 388,
    LOAD_MS = 405,
    STATUS_MS = 4000,
    SPLASH_MS = 1500,
    FEEDBACK_MS = 1000,
    LOADING_MS = 500
};
static uint32_t render_generation;
static unsigned lo16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t lo32(const unsigned char *p) {
    return lo16(p) | (uint32_t)lo16(p + 2) << 16;
}
static int valid_id(unsigned i) {
    return (i >= 1 && i <= 21) || (i >= 32 && i <= 60) || (i >= 70 && i < TITLE_MAX_SPRITE);
}
int title_init(Title *t, const char *root, int can_load) {
    if (!t || !root || strlen(root) > 430)
        return -1;
    title_close(t);
    char path[480];
    snprintf(path, sizeof path, "%s/special/title.lvt", root);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    if (fseek(f, 0, SEEK_END)) {
        fclose(f);
        return -1;
    }
    long length = ftell(f);
    if (length < MIN_FILE || length > LIMIT_BYTES || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return -1;
    }
    unsigned char *data = malloc((size_t)length);
    if (!data) {
        fclose(f);
        return -1;
    }
    int ok = fread(data, 1, (size_t)length, f) == (size_t)length;
    if (fclose(f))
        ok = 0;
    if (!ok || memcmp(data, "LVT1", 4) || lo16(data + 6))
        goto bad;
    unsigned count = lo16(data + 4);
    if (count == 0 || count >= TITLE_MAX_SPRITE || 8 + count * 12 > (unsigned long)length)
        goto bad;
    unsigned expected = 8 + count * 12;
    for (unsigned k = 0; k < count; k++) {
        const unsigned char *p = data + 8 + 12 * k;
        unsigned id = lo16(p), w = lo16(p + 2), h = lo16(p + 4), off = lo32(p + 8);
        if (!valid_id(id) || t->sprites[id].rgba || !w || !h || w > 640 || h > 320 || lo16(p + 6) ||
            off != expected || off + w * h * 4 > (unsigned long)length)
            goto bad;
        t->sprites[id] = (TitleSprite){w, h, data + off};
        expected = off + w * h * 4;
    }
    if (expected != (unsigned long)length)
        goto bad;
    for (unsigned i = 1; i <= 21; i++)
        if (!t->sprites[i].rgba)
            goto bad;
    for (unsigned i = 32; i <= 60; i++)
        if (t->sprites[i].w != 24 || t->sprites[i].h != 40)
            goto bad;
    for (unsigned i = 70; i <= 86; i++)
        if (!t->sprites[i].rgba)
            goto bad;
    for (unsigned i = 88; i <= 90; i++)
        if (!t->sprites[i].rgba)
            goto bad;
    if (t->sprites[91].w != 240 || t->sprites[91].h != 120 || !t->sprites[92].rgba)
        goto bad;
    if (t->sprites[82].w != 624 || t->sprites[83].w != 624 || t->sprites[82].h != 160 ||
        t->sprites[83].h != 160)
        goto bad;
    t->storage = data;
    t->can_load = can_load;
    t->row = 1;
    t->col = 7;
    if (++render_generation == 0)
        ++render_generation;
    t->render_generation = render_generation;
    t->prng = UINT32_C(0x92abf11c);
    t->cue = -1;
    t->front_release = 1;
    return 1;
bad:
    free(data);
    memset(t, 0, sizeof *t);
    return -1;
}
void title_close(Title *t) {
    if (t) {
        free(t->storage);
        memset(t, 0, sizeof *t);
    }
}
int title_name_cell(unsigned index) {
    const unsigned mask[5] = {0x1fff, 0x1fd4, 0x1ff7, 0x1fd5, 0x1fff};
    return index < 65 && (mask[index / 13] & (1u << (index % 13))) != 0;
}
static void stage(Title *t, int phase) {
    t->phase = phase;
    t->age = 0;
    title_cancel_touch(t);
}
void title_tick(Title *t, int dt) {
    if (!t->storage || dt < 0 || t->phase == TITLE_DONE)
        return;
    if (dt > 1000) {
        t->suspended = 1;
        title_cancel_touch(t);
        return;
    }
    if (t->suspended)
        return;
    if (t->total < UINT32_MAX - (unsigned)dt)
        t->total += (unsigned)dt;
    if (t->age < UINT32_MAX - (unsigned)dt)
        t->age += (unsigned)dt;
    if (t->phase == TITLE_SPLASH && t->total >= SPLASH_MS)
        stage(t, TITLE_STATUS);
    if (t->phase == TITLE_STATUS && t->total >= STATUS_MS)
        stage(t, TITLE_MAIN);
    else if (t->phase == TITLE_AUTH_ENTER && t->age >= AUTH_MS)
        stage(t, TITLE_AUTH);
    else if (t->phase == TITLE_AUTH_EXIT && t->age >= AUTH_MS)
        stage(t, TITLE_MAIN);
    else if (t->phase == TITLE_LOAD_ENTER && t->age >= LOAD_MS) {
        t->prompt_yes = 1;
        stage(t, TITLE_PROMPT);
    } else if (t->phase == TITLE_LOAD_EXIT && t->age >= LOAD_MS)
        stage(t, TITLE_MAIN);
    else if (t->phase == TITLE_LOAD_FEEDBACK && t->age >= FEEDBACK_MS) {
        if (t->feedback_ok)
            stage(t, TITLE_LOADING);
        else
            stage(t, t->feedback_auth ? TITLE_AUTH : TITLE_PROMPT);
    } else if (t->phase == TITLE_LOADING && t->age >= LOADING_MS)
        stage(t, TITLE_DONE);
}
static void move_cursor(Title *t, int x, int y) {
    for (int c = t->col + x, r = t->row + y; c >= 0 && c < 13 && r >= 0 && r < 5; c += x, r += y)
        if (title_name_cell((unsigned)(r * 13 + c))) {
            t->col = c;
            t->row = r;
            return;
        }
}
enum TitleAction title_key(Title *t, enum Key k) {
    if (!t->storage)
        return TITLE_NONE;
    if (t->suspended) {
        t->suspended = 0;
        return TITLE_NONE;
    }
    if (t->phase == TITLE_MAIN) {
        if (k == K_UP || k == K_DOWN) {
            int s = k == K_DOWN;
            t->selection = s;
            t->cue = 1;
        } else if (k == K_X) {
            t->cue = 0;
            if (t->selection)
                stage(t, TITLE_LOAD_ENTER);
            else {
                t->name_len = 0;
                stage(t, TITLE_AUTH_ENTER);
            }
        }
    } else if (t->phase == TITLE_AUTH) {
        if (k == K_LEFT)
            move_cursor(t, -1, 0);
        if (k == K_RIGHT)
            move_cursor(t, 1, 0);
        if (k == K_UP)
            move_cursor(t, 0, -1);
        if (k == K_DOWN)
            move_cursor(t, 0, 1);
        if (k == K_X) {
            unsigned n = (unsigned)t->name_len;
            t->cue = 0; /* original plays confirm even for a rejected cell */
            if (voice_name_append(t->name, &n, (unsigned)(t->row * 13 + t->col)))
                t->name_len = (int)n;
        }
        if (k == K_O) {
            t->cue = 27;
            if (t->name_len)
                t->name_len--;
            else
                stage(t, TITLE_AUTH_EXIT);
        }
        if (k == K_START && t->name_len) {
            char roman[32];
            if (voice_romaji(t->name, t->name_len, roman, sizeof roman)) {
                t->cue = 30;
                return TITLE_AUTHORIZE;
            }
        }
    } else if (t->phase == TITLE_PROMPT) {
        if (k == K_LEFT || k == K_RIGHT) {
            int yes = k == K_LEFT;
            t->prompt_yes = yes;
            t->cue = 1;
        }
        if (k == K_X) {
            t->cue = t->prompt_yes ? 26 : 27;
            if (t->prompt_yes)
                return TITLE_RESUME;
            stage(t, TITLE_LOAD_EXIT);
        }
    }
    return TITLE_NONE;
}
void title_authorized(Title *t, int saved) {
    if (t->phase == TITLE_AUTH) {
        if (saved) {
            t->can_load = 1;
            stage(t, TITLE_LOADING);
        } else {
            t->feedback_auth = 1;
            t->feedback_ok = 0;
            stage(t, TITLE_LOAD_FEEDBACK);
        }
    } else if (t->phase == TITLE_PROMPT) {
        t->feedback_auth = 0;
        t->feedback_ok = saved;
        if (!saved)
            t->cue = 28;
        stage(t, TITLE_LOAD_FEEDBACK);
    }
}
void title_cancel_touch(Title *t) {
    t->front_release = 1;
    t->front_armed = 0;
}
static int menu_touch_item(int x, int y) {
    if (x < 323 || x > 637)
        return -1;
    if (y >= 138 && y <= 202)
        return 0;
    if (y >= 341 && y <= 405)
        return 1;
    return -1;
}
void title_touch(Title *t, const TouchFrame *f) {
    if (!t->storage || t->phase != TITLE_MAIN || t->suspended || !f || f->front_count < 0 ||
        f->front_count > 1) {
        title_cancel_touch(t);
        return;
    }
    if (t->front_release) {
        if (!f->front_count)
            t->front_release = 0;
        return;
    }
    if (f->front_count == 0) {
        if (t->front_armed && t->front_valid && f->ms - t->touch_start <= 300) {
            int pick = menu_touch_item(t->start_x, t->start_y);
            if (pick >= 0 && pick != t->selection) {
                t->selection = pick;
                t->cue = 1;
            }
        }
        t->front_armed = 0;
        return;
    }
    if (!f->front) {
        title_cancel_touch(t);
        return;
    }
    const TouchPoint *p = f->front;
    if (!t->front_armed) {
        t->front_id = p->id;
        t->front_armed = t->front_valid = 1;
        t->touch_start = f->ms;
        t->start_x = p->x;
        t->start_y = p->y;
    } else if (t->front_id != p->id)
        title_cancel_touch(t);
    else if (abs(p->x - t->start_x) > 13 || abs(p->y - t->start_y) > 13)
        t->front_valid = 0;
}
