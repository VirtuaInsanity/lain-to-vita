#include "touch.h"
#include <stdlib.h>
#include <string.h>

enum {
    TAP_RADIUS = 16,
    TAP_MS = 360,
    SWIPE_MIN = 60,
    SWIPE_MS = 850,
    REAR_DWELL_MS = 90,
    REAR_DRIFT = 28
};
int touch_scale_coordinate(int n, int lo, int hi, int pixels) {
    if (hi <= lo || pixels <= 0)
        return -1;
    if (n <= lo)
        return 0;
    if (n >= hi)
        return pixels - 1;
    return (int)(((int64_t)n - lo) * (pixels - 1) / ((int64_t)hi - lo));
}
static int rear_zone(int x, int y) {
    if (y >= LV_HEIGHT / 2)
        return -1;
    if (x <= LV_WIDTH * 38 / 100)
        return 0;
    if (x >= LV_WIDTH * 62 / 100)
        return 1;
    return -1;
}
void touch_cancel(TouchState *s) {
    memset(s, 0, sizeof *s);
    s->front_gate = s->rear_gate = 1;
}
static void front(TouchState *s, const TouchFrame *f, const Scene *scene, int allow,
                  TouchEvents *out) {
    int n = f->front_count;
    if (!allow || !scene || scene->playing || n < 0 || n > 1) {
        s->front_gate = 1;
        s->front_active = 0;
        out->front_cancelled = 1;
        return;
    }
    if (s->front_gate) {
        if (!n)
            s->front_gate = 0;
        return;
    }
    if (!n) {
        if (!s->front_active)
            return;
        s->front_active = 0;
        int dx = s->last_x - s->start_x, dy = s->last_y - s->start_y;
        int ax = abs(dx), ay = abs(dy);
        uint32_t dt = f->ms - s->front_start;
        if (s->front_jump) {
            /* A touch that begins on the button belongs to it until
               release. A drag, long hold, or changed scene does nothing. */
            if (dt <= TAP_MS && !s->tap_moved &&
                render_jump_button_hit(scene, s->last_x, s->last_y))
                out->jump_pressed = 1;
            else
                out->front_cancelled = 1;
        } else if (dt <= SWIPE_MS && ax >= SWIPE_MIN && ax * 2 >= ay * 3)
            out->ring = dx > 0 ? 1 : -1;
        else if (dt <= SWIPE_MS && ay >= SWIPE_MIN && ay * 2 >= ax * 3)
            out->floor = dy < 0 ? 1 : -1;
        else if (dt <= TAP_MS && !s->tap_moved &&
                 !render_jump_button_hit(scene, s->last_x, s->last_y)) {
            out->tap_x = s->last_x;
            out->tap_y = s->last_y;
            out->focus_slot = render_hit_slot(scene, s->last_x, s->last_y);
        } else
            out->front_cancelled = 1;
        return;
    }
    const TouchPoint *p = f->front;
    if (!s->front_active) {
        s->front_active = 1;
        s->front_id = p->id;
        s->start_x = p->x;
        s->start_y = p->y;
        s->front_start = f->ms;
        s->front_jump = render_jump_button_hit(scene, p->x, p->y);
        s->tap_moved = 0;
    } else if (p->id != s->front_id) {
        s->front_active = 0;
        s->front_gate = 1;
        out->front_cancelled = 1;
        return;
    }
    s->last_x = p->x;
    s->last_y = p->y;
    int dx = p->x - s->start_x, dy = p->y - s->start_y;
    if (dx * dx + dy * dy > TAP_RADIUS * TAP_RADIUS) {
        s->tap_moved = 1;
        out->front_cancelled = 1;
    }
}
static void rear(TouchState *s, const TouchFrame *f, int allow, TouchEvents *out) {
    int n = f->rear_count;
    if (!allow || n < 0) {
        s->rear_gate = 1;
        for (int z = 0; z < 2; ++z) {
            if (s->rear[z].fired)
                out->rear_released |= 1 << z;
            s->rear[z] = (TouchRear){0};
        }
        return;
    }
    if (s->rear_gate) {
        if (!n)
            s->rear_gate = 0;
        return;
    }
    for (int z = 0; z < 2; ++z) {
        TouchRear *r = &s->rear[z];
        const TouchPoint *matched = NULL;
        const TouchPoint *candidate = NULL;
        int candidates = 0;
        for (int i = 0; i < n; ++i) {
            const TouchPoint *p = f->rear + i;
            if (r->active && r->id == p->id)
                matched = p;
            if (rear_zone(p->x, p->y) == z) {
                candidate = p;
                ++candidates;
            }
        }
        if (!matched && r->active) {
            if (r->fired)
                out->rear_released |= 1 << z;
            *r = (TouchRear){0};
        }
        if (!r->active && !r->rejected && candidates == 1 && candidate &&
            (!s->rear[1 - z].active || s->rear[1 - z].id != candidate->id)) {
            *r = (TouchRear){1, candidate->id, candidate->x, candidate->y, 0, 0, f->ms};
            matched = candidate;
        }
        if (!matched)
            continue;
        if (rear_zone(matched->x, matched->y) != z || candidates != 1 ||
            abs(matched->x - r->x) > REAR_DRIFT || abs(matched->y - r->y) > REAR_DRIFT) {
            if (r->fired)
                out->rear_released |= 1 << z;
            r->fired = 0;
            r->rejected = 1;
        }
        if (!r->rejected && !r->fired && f->ms - r->start >= REAR_DWELL_MS) {
            r->fired = 1;
            out->rear_pressed |= 1 << z;
        }
    }
}
TouchEvents touch_update(TouchState *s, const TouchFrame *f, const Scene *scene, int allow_front,
                         int allow_rear) {
    TouchEvents out = {.focus_slot = -1, .tap_x = -1, .tap_y = -1};
    front(s, f, scene, allow_front, &out);
    rear(s, f, allow_rear, &out);
    return out;
}

void touch_double_reset(TouchDoubleTap *t) {
    if (t)
        t->armed = 0;
}
int touch_double_feed(TouchDoubleTap *t, int node, uint32_t release_ms) {
    if (!t)
        return 0;
    if (node < 0) {
        touch_double_reset(t);
        return 0;
    }
    uint32_t dt = release_ms - t->last_ms;
    if (t->armed && t->node == node && dt >= 40 && dt <= 420) {
        touch_double_reset(t);
        return 1;
    }
    t->armed = 1;
    t->node = node;
    t->last_ms = release_ms;
    return 0;
}
