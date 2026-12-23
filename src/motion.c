#include "motion.h"
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
static unsigned lo16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t lo32(const unsigned char *p) {
    return lo16(p) | (uint32_t)lo16(p + 2) << 16;
}
struct MotionCache {
    FILE *file;
    uint32_t offset[192];
    unsigned capacity, cached, resident;
    unsigned slow_walk[4];
    float anchor_x[192], anchor_y[192];
};
/* Source poses retain their exact pixels. Register the alpha centroid once
   for the resident navigation pack, to tween translation without blending
   two silhouettes, changing textures or allocating during rendering. */
static void pose_anchor(MotionCache *c, const MotionFrame *f, unsigned i) {
    uint64_t total = 0, sx = 0, sy = 0;
    for (unsigned y = 0; y < f->h; ++y) {
        const unsigned char *a = f->rgba + ((size_t)y * f->w) * 4 + 3;
        unsigned row = 0, wx = 0;
        for (unsigned x = 0; x < f->w; ++x) {
            unsigned w = a[4 * x];
            row += w;
            wx += x * w;
        }
        total += row;
        sx += wx;
        sy += (uint64_t)y * row;
    }
    c->anchor_x[i] = f->x + (total ? (float)sx / (float)total : (float)f->w * .5f);
    c->anchor_y[i] = f->y + (total ? (float)sy / (float)total : (float)f->h * .5f);
}
static unsigned next_token = 1;
void motion_close(Motion *m) {
    if (m) {
        if (m->cache) {
            if (m->cache->file)
                fclose(m->cache->file);
            free(m->cache);
        }
        free(m->storage);
        memset(m, 0, sizeof *m);
    }
}
static int load(Motion *m, const char *root, unsigned kind, int selection) {
    motion_close(m);
    if (!root || strlen(root) > 430)
        return -1;
    char path[480];
    if (kind == 255)
        snprintf(path, sizeof path, "%s/special/movement.lvm", root);
    else
        snprintf(path, sizeof path,
                 selection ? "%s/special/idle/selection%02u.lvi" : "%s/special/idle/anim%02u.lvi",
                 root, kind);
    FILE *f = fopen(path, "rb");
    if (!f)
        return errno == ENOENT ? 0 : -1;
    int ok = fseek(f, 0, SEEK_END) == 0;
    long len = ok ? ftell(f) : -1;
    if (len < 8 || len > 64 * 1024 * 1024 || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return -1;
    }
    unsigned char data[8 + 192 * 16 + 4 * (2 + 2 * 74)];
    size_t header = (size_t)len < sizeof data ? (size_t)len : sizeof data;
    ok = fread(data, 1, header, f) == header;
    unsigned seqs = kind == 255 ? 4 : 1;
    if (!ok || memcmp(data, kind == 255 ? "LVM1" : "LVI1", 4) || lo16(data + 6) != seqs)
        goto bad;
    unsigned count = lo16(data + 4);
    size_t at = 8 + 16 * count;
    if (!count || count > 192 || at > header)
        goto bad;
    for (unsigned k = 0; k < seqs; k++) {
        unsigned n = kind == 255 ? (k < 2 ? 36 : 47) : (at + 2 <= header ? lo16(data + at) : 0);
        if (!n || n > 74)
            goto bad;
        if (at + 2 + 2 * n > header || lo16(data + at) != n)
            goto bad;
        at += 2;
        m->count[k] = n;
        for (unsigned j = 0; j < n; j++) {
            unsigned i = lo16(data + at);
            at += 2;
            if (i >= count)
                goto bad;
            m->sequence[k][j] = (uint16_t)i;
        }
    }
    m->cache = calloc(1, sizeof *m->cache);
    if (!m->cache)
        goto bad;
    unsigned prev = 0;
    for (unsigned i = 0; i < count; i++) {
        const unsigned char *p = data + 8 + 16 * i;
        unsigned id = lo16(p), x = lo16(p + 2), y = lo16(p + 4), w = lo16(p + 6), h = lo16(p + 8);
        size_t size = (size_t)w * h * 4;
        if (id >= 650 || (i && id <= prev) || !w || !h || x + w > 352 || y + h > 367 ||
            lo16(p + 10) || lo32(p + 12) != at || at + size > (size_t)len)
            goto bad;
        m->frames[i] = (MotionFrame){id, x, y, w, h, NULL, 0};
        m->cache->offset[i] = (uint32_t)at;
        if (size > m->cache->capacity)
            m->cache->capacity = (unsigned)size;
        at += size;
        prev = id;
    }
    if (at != (size_t)len)
        goto bad;
    /* The two real lateral sequences repeat gait positions 19..23 at
       positions 27..31. Retiming just the middle gait removes one repeat,
       not any unique LAPK art. Preserve entry/exit holds and the exact
       camera, navigation, sound and logical frame clocks. Validate the
       expected IDs instead of changing an arbitrary compatible pack. */
    if (kind == 255)
        for (unsigned k = 2; k < 4; k++) {
            unsigned first = k == 2 ? 188 : 210, match = 1;
            for (unsigned j = 0; j < 5; j++) {
                unsigned a = m->sequence[k][19 + j], b = m->sequence[k][27 + j];
                if (a != b || m->frames[a].id != first + j)
                    match = 0;
            }
            m->cache->slow_walk[k] = match;
        }
    /* Movement is requested during real-time navigation. Its entire 15 MB
       pack fits in bounded application RAM. No disk I/O in render/tick. 
       Idle/selection packs stay streamed to preserve the prior memory budget. */
    if (kind == 255) {
        const unsigned first = m->cache->offset[0];
        const size_t bytes = (size_t)len - first;
        m->storage = malloc(bytes);
        if (m->storage) {
            if (fseek(f, first, SEEK_SET) || fread(m->storage, 1, bytes, f) != bytes)
                goto bad;
            m->cache->resident = (unsigned)bytes;
            for (unsigned i = 0; i < count; i++) {
                m->frames[i].rgba = m->storage + m->cache->offset[i] - first;
                pose_anchor(m->cache, &m->frames[i], i);
            }
            fclose(f);
            f = NULL;
        }
    }
    if (!m->storage) {
        m->storage = malloc(m->cache->capacity);
        if (!m->storage)
            goto bad;
        for (unsigned i = 0; i < count; i++)
            m->frames[i].rgba = m->storage;
    }
    for (unsigned i = 0; i < count; i++) {
        m->frames[i].token = next_token++;
        if (next_token > 0x7fffffffu)
            next_token = 1;
    }
    m->cache->file = f;
    m->cache->cached = 192;
    m->frame_count = count;
    return 1;
bad:
    if (f)
        fclose(f);
    motion_close(m);
    return -1;
}
int motion_load(Motion *m, const char *root) {
    return load(m, root, 255, 0);
}
int motion_load_idle(Motion *m, const char *root, unsigned kind) {
    return kind <= 32 ? load(m, root, kind, 0) : -1;
}
int motion_load_selection(Motion *m, const char *root, unsigned kind) {
    return kind <= 32 ? load(m, root, kind, 1) : -1;
}
void motion_start(Motion *m, unsigned k) {
    if (m->storage && k < 4 && m->count[k]) {
        m->kind = k;
        m->ms = 0;
        m->nav_half = 0;
        m->active = 1;
        m->paused = 0;
    }
}
static int motion_can_tick(Motion *m, int dt) {
    if (!m->active || dt < 0)
        return 0;
    if (dt > 1000) {
        m->paused = 1;
        return 0;
    }
    return !m->paused;
}
static void motion_advance(Motion *m, unsigned source_ms) {
    m->ms += source_ms;
    unsigned end = m->count[m->kind] * 100;
    if (m->ms >= end) {
        m->ms = end;
        m->nav_half = 0;
        m->active = 0;
    }
}
void motion_tick(Motion *m, int dt) {
    if (motion_can_tick(m, dt))
        motion_advance(m, (unsigned)dt);
}
void motion_tick_navigation(Motion *m, int dt) {
    if (!motion_can_tick(m, dt))
        return;
    unsigned source_half = (unsigned)dt * 3u + m->nav_half;
    m->nav_half = source_half & 1u;
    motion_advance(m, source_half / 2u);
}
/* Source camera key positions are unchanged: tween between consecutive
   original steps instead of holding a step for a complete LAPK frame.
   The last turn interval also tweens to its exact original endpoint. */
float motion_navigation_fraction(const Motion *m) {
    if (!m || m->kind >= 4)
        return 0.f;
    const unsigned delays[] = {12, 13, 10, 10}, steps[] = {9, 12, 25, 26};
    unsigned delay = delays[m->kind], step_count = steps[m->kind];
    float t = ((float)m->ms + .5f * (float)m->nav_half) * .01f - (float)delay;
    if (t <= 0.f)
        return 0.f;
    if (t >= step_count)
        return 1.f;
    if (m->kind < 2)
        return t / (float)step_count;
    unsigned i = (unsigned)t;
    float f = t - (float)i;
    const float angular_step = 19.34222222222f / 512.f;
    float a = i * angular_step, b = i + 1 == step_count ? 1.f : (i + 1) * angular_step;
    return a + (b - a) * f;
}
unsigned motion_cache_bytes(const Motion *m) {
    return m && m->cache ? (m->cache->resident ? m->cache->resident : m->cache->capacity) : 0;
}
const MotionFrame *motion_frame_at(const Motion *m, unsigned index) {
    if (!m || !m->storage || !m->cache || index >= m->frame_count)
        return NULL;
    MotionCache *c = m->cache;
    const MotionFrame *f = &m->frames[index];
    if (c->resident)
        return f;
    if (c->cached != index) {
        c->cached = 192;
        size_t size = (size_t)f->w * f->h * 4;
        if (fseek(c->file, (long)c->offset[index], SEEK_SET) ||
            fread(m->storage, 1, size, c->file) != size)
            return NULL;
        c->cached = index;
    }
    return f;
}
const MotionFrame *motion_frame(const Motion *m) {
    if (!m->active || !m->storage || m->kind > 3)
        return NULL;
    unsigned i = m->ms / 100;
    if (i >= m->count[m->kind])
        return NULL;
    return motion_frame_at(m, m->sequence[m->kind][i]);
}

/* Map the original logical clock onto the shorter visual-only gait.
   The middle phase lasts the original 27 source intervals but visits 22
   visual intervals: ~12.2 poses/s instead of 15. No discontinuity at
   either boundary, and exact idle endpoints are retained. */
static float visual_position(const Motion *m) {
    float p = ((float)m->ms + .5f * (float)m->nav_half) / 100.f;
    if (!m->cache || !m->cache->slow_walk[m->kind])
        return p;
    if (p < 12.f)
        return p;
    if (p < 39.f)
        return 12.f + (p - 12.f) * (22.f / 27.f);
    return p - 5.f;
}
static unsigned visual_index(const Motion *m, unsigned i) {
    return m->cache && m->cache->slow_walk[m->kind] && i >= 27 ? i + 5 : i;
}
const MotionFrame *motion_visual_frame(const Motion *m, float *dx, float *dy) {
    if (dx)
        *dx = 0.f;
    if (dy)
        *dy = 0.f;
    if (!m || !m->active || !m->storage || m->kind >= 4)
        return NULL;
    float p = visual_position(m);
    unsigned i = (unsigned)p;
    unsigned aidx = visual_index(m, i), bidx = visual_index(m, i + 1);
    if (aidx >= m->count[m->kind])
        return NULL;
    unsigned a = m->sequence[m->kind][aidx];
    /* Allocation fallback deliberately reads only one frame from disk.
       Retimed frame selection is safe even without resident memory. */
    if (!m->cache || !m->cache->resident || bidx >= m->count[m->kind])
        return motion_frame_at(m, a);
    unsigned b = m->sequence[m->kind][bidx];
    if (a == b)
        return motion_frame_at(m, a);
    const float t = p - (float)i;
    unsigned pose = t < .5f ? a : b;
    MotionCache *c = m->cache;
    if (dx)
        *dx = c->anchor_x[a] + (c->anchor_x[b] - c->anchor_x[a]) * t - c->anchor_x[pose];
    if (dy)
        *dy = c->anchor_y[a] + (c->anchor_y[b] - c->anchor_y[a]) * t - c->anchor_y[pose];
    return motion_frame_at(m, pose);
}
