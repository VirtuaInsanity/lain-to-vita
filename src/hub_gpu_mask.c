#include "hub_gpu_mask.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
static int classify(unsigned a) {
    return a > 127 ? 2 : a ? 1 : 0;
}
void hub_mask_free(HubMask *m) {
    if (m) {
        free(m->rects);
        memset(m, 0, sizeof *m);
    }
}
static int add(HubMask *m, HubMaskRect r, size_t *out) {
    if (m->count == m->capacity) {
        size_t cap = m->capacity ? m->capacity * 2 : 64;
        if (cap > SIZE_MAX / sizeof r)
            return 0;
        HubMaskRect *p = realloc(m->rects, cap * sizeof r);
        if (!p)
            return 0;
        m->rects = p;
        m->capacity = cap;
    }
    *out = m->count;
    m->rects[m->count++] = r;
    return 1;
}
int hub_mask_build(HubMask *m, const HubArt *a) {
    if (!m || !a || !a->rgba || !a->w || !a->h || a->w > 4096 || a->h > 4096)
        return 0;
    m->count = 0;
    m->width = a->w;
    m->height = a->h;
    size_t *prev = malloc(2 * (size_t)a->w * sizeof *prev);
    if (!prev)
        return 0;
    size_t *next = prev + a->w, *begin = prev;
    size_t pc = 0;
    for (unsigned y = 0; y < a->h; y++) {
        const unsigned char *row = a->rgba + (size_t)y * a->w * 4;
        size_t p = 0, nc = 0;
        for (unsigned x = 0; x < a->w;) {
            int k = classify(row[x * 4 + 3]);
            unsigned x0 = x++;
            if (!k)
                continue;
            while (x < a->w && classify(row[x * 4 + 3]) == k)
                x++;
            while (p < pc && m->rects[prev[p]].x0 < x0)
                p++;
            if (p < pc) {
                HubMaskRect *r = m->rects + prev[p];
                if (r->x0 == x0 && r->x1 == x && r->write == (k == 2)) {
                    r->y1 = y + 1;
                    next[nc++] = prev[p++];
                    continue;
                }
            }
            size_t idx;
            if (!add(m, (HubMaskRect){x0, y, x, y + 1, k == 2}, &idx)) {
                free(begin);
                m->count = 0;
                return 0;
            }
            next[nc++] = idx;
        }
        size_t *tmp = prev;
        prev = next;
        next = tmp;
        pc = nc;
    }
    free(begin);
    return 1;
}
static float axis(HubGpuVertex p, int xy) {
    return xy ? p.v : p.u;
}
static HubGpuVertex cut(HubGpuVertex a, HubGpuVertex b, float t) {
    /* x*d and y*d are camera-space linear in source UV (not screen x,y).
    All input d>0; depth-weighted interpolation preserves perspective. */
    float q = 1 - t, d = a.d * q + b.d * t;
    return (HubGpuVertex){(a.x * a.d * q + b.x * b.d * t) / d, (a.y * a.d * q + b.y * b.d * t) / d,
                          d, a.u * q + b.u * t, a.v * q + b.v * t};
}
static unsigned clip(const HubGpuVertex *in, unsigned n, HubGpuVertex *out, int xy, float boundary,
                     int keep_greater) {
    unsigned count = 0;
    if (!n)
        return 0;
    HubGpuVertex a = in[n - 1];
    float da = axis(a, xy) - boundary;
    int inside_a = keep_greater ? da >= 0 : da <= 0;
    for (unsigned i = 0; i < n; i++) {
        HubGpuVertex b = in[i];
        float db = axis(b, xy) - boundary;
        int inside_b = keep_greater ? db >= 0 : db <= 0;
        if (inside_a != inside_b) {
            HubGpuVertex p = cut(a, b, da / (da - db));
            if (xy)
                p.v = boundary;
            else
                p.u = boundary;
            out[count++] = p;
        }
        if (inside_b)
            out[count++] = b;
        a = b;
        da = db;
        inside_a = inside_b;
    }
    return count;
}
int hub_mask_emit(const HubMask *m, const HubGpuVertex v[3], void *ctx, HubMaskEmit emit) {
    if (!m || !m->width || !m->height || !v || !emit)
        return 0;
    float umin = fminf(v[0].u, fminf(v[1].u, v[2].u)), umax = fmaxf(v[0].u, fmaxf(v[1].u, v[2].u));
    float vmin = fminf(v[0].v, fminf(v[1].v, v[2].v)), vmax = fmaxf(v[0].v, fmaxf(v[1].v, v[2].v));
    for (size_t i = 0; i < m->count; i++) {
        const HubMaskRect *r = m->rects + i;
        float l = (float)r->x0 / m->width, rr = (float)r->x1 / m->width,
              t = (float)r->y0 / m->height, b = (float)r->y1 / m->height;
        if (rr < umin || l > umax || b < vmin || t > vmax)
            continue;
        HubGpuVertex a[12], c[12];
        memcpy(a, v, 3 * sizeof *v);
        unsigned n = clip(a, 3, c, 0, l, 1);
        n = clip(c, n, a, 0, rr, 0);
        n = clip(a, n, c, 1, t, 1);
        n = clip(c, n, a, 1, b, 0);
        for (unsigned j = 1; j + 1 < n; j++) {
            HubGpuVertex triangle[3] = {a[0], a[j], a[j + 1]};
            float d = (triangle[1].x - triangle[0].x) * (triangle[2].y - triangle[0].y) -
                      (triangle[1].y - triangle[0].y) * (triangle[2].x - triangle[0].x);
            if (fabsf(d) > 1e-7f && !emit(ctx, triangle, r->write))
                return 0;
        }
    }
    return 1;
}
int hub_gpu_mask_build(HubGpuMask *m, const HubArt *a) {
    if (!hub_mask_build(m, a))
        return 0;
    /* Keep only >127 texel coverage. Alpha 1..127 remains in the normal
    blended color pass without touching depth. */
    size_t write = 0;
    for (size_t i = 0; i < m->count; i++)
        if (m->rects[i].write)
            m->rects[write++] = m->rects[i];
    m->count = write;
    return 1;
}
void hub_gpu_mask_free(HubGpuMask *m) {
    hub_mask_free(m);
}
typedef struct {
    HubGpuVertex *out;
    size_t cap, n;
    float left, top, right, bottom;
    int cull;
} MaskOutput;
static int append_triangle(void *ctx, const HubGpuVertex v[3], int write) {
    MaskOutput *o = ctx;
    if (!write)
        return 1;
    if (o->cull && (fmaxf(v[0].x, fmaxf(v[1].x, v[2].x)) <= o->left ||
                    fminf(v[0].x, fminf(v[1].x, v[2].x)) >= o->right ||
                    fmaxf(v[0].y, fmaxf(v[1].y, v[2].y)) <= o->top ||
                    fminf(v[0].y, fminf(v[1].y, v[2].y)) >= o->bottom))
        return 1;
    if (o->cap - o->n < 3)
        return 0;
    memcpy(o->out + o->n, v, 3 * sizeof *v);
    o->n += 3;
    return 1;
}
size_t hub_gpu_mask_clip(const HubGpuMask *m, const HubGpuVertex v[3], HubGpuVertex *out,
                         size_t cap) {
    if (!out && cap)
        return SIZE_MAX;
    MaskOutput o = {.out = out, .cap = cap};
    return hub_mask_emit(m, v, &o, append_triangle) ? o.n : SIZE_MAX;
}

size_t hub_gpu_mask_clip_view(const HubGpuMask *m, const HubGpuVertex v[3], HubGpuVertex *out,
                              size_t cap, float left, float top, float right, float bottom) {
    if ((!out && cap) || right <= left || bottom <= top)
        return SIZE_MAX;
    MaskOutput o = {.out = out,
                    .cap = cap,
                    .left = left,
                    .top = top,
                    .right = right,
                    .bottom = bottom,
                    .cull = 1};
    return hub_mask_emit(m, v, &o, append_triangle) ? o.n : SIZE_MAX;
}
