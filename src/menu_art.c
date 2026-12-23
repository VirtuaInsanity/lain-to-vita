#include "menu_art.h"
#include "render.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum {
    MW = 248,
    MH = 48,
    FW = 256,
    FH = 136,
    MENU_PAL = 4,
    MENU_PIX = MENU_PAL + 64,
    FONT_PAL = MENU_PIX + MW * MH / 2,
    FONT_PIX = FONT_PAL + 128,
    ICONS = FONT_PIX + FW * FH / 2,
    FLIPS = ICONS + 49,
    ROWS = FLIPS + 98,
    ORDER = ROWS + 20,
    LARGE = ORDER + 49,
    SMALL = LARGE + 256,
    PACK = SMALL + 256,
    OPEN_MS = 1667,
    SWITCH_MS = 284,
    CLOSE_MS = 550,
    GPU_W = 256,
    GPU_MENU_ROWS = 3 * MH,
    GPU_ROWS = 26,
    GPU_H = GPU_MENU_ROWS + GPU_ROWS * 24,
    GPU_LABEL_ROW = 0,
    GPU_VERSION = 15,
    GPU_PROMPT = 23
};
typedef struct {
    float x, y;
} Point;
typedef struct {
    const unsigned char *pixels, *pal;
    int width, height, packed, atlas_y;
} Tex;
typedef struct {
    uint32_t *fb;
    int stride, width, height, left, right;
    const MenuArt *menu;
    const HubGpuCommands *gpu;
    int *ok;
} Frame;
static uint32_t next_gpu_generation;
static uint32_t menu_base[320 * 240], menu_canvas[320 * 240];
static unsigned nibble(const unsigned char *p, int w, int x, int y) {
    return (p[y * w / 2 + x / 2] >> ((x & 1) * 4)) & 15;
}
static unsigned u16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static unsigned c8(unsigned x) {
    return (x << 3) | (x >> 2);
}
static uint32_t pixel(const unsigned char *pal, unsigned code, uint32_t bg, int semi) {
    unsigned v = u16(pal + 2 * code);
    if (!v)
        return bg;
    unsigned r = c8(v & 31), g = c8((v >> 5) & 31), b = c8((v >> 10) & 31);
    if (semi && (v & 0x8000)) {
        r = (r + (bg & 255)) / 2;
        g = (g + ((bg >> 8) & 255)) / 2;
        b = (b + ((bg >> 16) & 255)) / 2;
    }
    return 0xff000000u | r | (g << 8) | (b << 16);
}
static float edge(Point a, Point b, Point p) {
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}
static int clamp(int v, int lo, int hi) {
    return v < lo ? lo : v > hi ? hi : v;
}
static void triangle(Frame f, const Tex *t, Point a, Point b, Point c, Point ua, Point ub, Point uc,
                     int semi) {
    float det = edge(a, b, c);
    if (fabsf(det) < .001f)
        return;
    if (f.gpu) {
        if (!*f.ok)
            return;
        /* Native overlay always occupies the original centered 4:3 menu area.
     Draw order, projected source vertices and affine UVs are identical
     to the reference; alpha palette implements PS1 transparent/opaque/
     half blend. No depth or background readback is needed. */
        const int atlas_y = semi && t->packed && t->atlas_y == MH ? 2 * MH : t->atlas_y;
        /* The old menu clips to 320x240 even when the hub itself is wide.
     Clip in logical coordinates and interpolate affine UV on boundaries
     (rather than painting over the new widescreen side margins). */
        HubGpuVertex poly[12] = {
            {a.x, a.y, 1.f, ua.x, ua.y}, {b.x, b.y, 1.f, ub.x, ub.y}, {c.x, c.y, 1.f, uc.x, uc.y}};
        unsigned count = 3;
        for (int side = 0; side < 4 && count; side++) {
            HubGpuVertex out[12];
            unsigned n = 0;
            float bound = side == 0 || side == 2 ? 0.f : side == 1 ? 320.f : 240.f;
            for (unsigned i = 0; i < count; i++) {
                HubGpuVertex p = poly[i], q = poly[(i + 1) % count];
                float av = side < 2 ? p.x : p.y, bv = side < 2 ? q.x : q.y;
                int ai = side % 2 ? av <= bound : av >= bound,
                    bi = side % 2 ? bv <= bound : bv >= bound;
                if (ai)
                    out[n++] = p;
                if (ai != bi) {
                    float t = (bound - av) / (bv - av);
                    HubGpuVertex r = {p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, 1.f,
                                      p.u + (q.u - p.u) * t, p.v + (q.v - p.v) * t};
                    if (side < 2)
                        r.x = bound;
                    else
                        r.y = bound;
                    out[n++] = r;
                }
            }
            count = n;
            memcpy(poly, out, n * sizeof(*out));
        }
        HubArt art = {GPU_W, GPU_H, f.menu->gpu_rgba};
        for (unsigned i = 0; i < count; i++) {
            poly[i].x = f.left + poly[i].x * (f.right - f.left) / 320.f;
            poly[i].y = poly[i].y * f.height / 240.f;
            poly[i].u /= GPU_W;
            poly[i].v = (poly[i].v + atlas_y) / GPU_H;
        }
        for (unsigned i = 1; i + 1 < count && *f.ok; i++) {
            HubGpuVertex v[3] = {poly[0], poly[i], poly[i + 1]};
            *f.ok = f.gpu->native_tri(f.gpu->ctx, &art, v);
        }
        return;
    }
    const int iw = f.right - f.left, left = f.left;
    int x0 = clamp((int)floorf(fminf(a.x, fminf(b.x, c.x)) * iw / 320 + left), left, left + iw);
    int y0 = clamp((int)floorf(fminf(a.y, fminf(b.y, c.y)) * f.height / 240), 0, f.height);
    int x1 = clamp((int)ceilf(fmaxf(a.x, fmaxf(b.x, c.x)) * iw / 320 + left), left, left + iw);
    int y1 = clamp((int)ceilf(fmaxf(a.y, fmaxf(b.y, c.y)) * f.height / 240), 0, f.height);
#if defined(__vita__) || defined(LV_FAST_QA)
    float inv = 1.f / det, dx = 320.f / iw, dy = 240.f / f.height;
    float du = -(c.y - b.y) * dx * inv, dv = -(a.y - c.y) * dx * inv;
    for (int y = y0; y < y1; y++) {
        Point p = {(x0 - left + .5f) * dx, (y + .5f) * dy};
        float u = edge(b, c, p) * inv, v = edge(c, a, p) * inv;
        for (int x = x0; x < x1; x++, u += du, v += dv) {
            float w = 1 - u - v;
            if (u < 0 || v < 0 || w < 0)
                continue;
            float fx = ua.x * u + ub.x * v + uc.x * w, fy = ua.y * u + ub.y * v + uc.y * w;
            if (fx < 0 || fy < 0 || fx >= t->width || fy >= t->height)
                continue;
            int sx = (int)fx, sy = (int)fy;
            unsigned index =
                t->packed ? nibble(t->pixels, t->width, sx, sy) : t->pixels[sy * t->width + sx];
            uint32_t *dst = f.fb + y * f.stride + x;
            *dst = pixel(t->pal, index, *dst, semi);
        }
    }
#else
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            Point p = {(x - left + .5f) * 320.f / iw, (y + .5f) * 240.f / f.height};
            float u = edge(b, c, p) / det, v = edge(c, a, p) / det, w = 1 - u - v;
            if (u < 0 || v < 0 || w < 0)
                continue;
            int sx = (int)floorf(ua.x * u + ub.x * v + uc.x * w),
                sy = (int)floorf(ua.y * u + ub.y * v + uc.y * w);
            if ((unsigned)sx >= (unsigned)t->width || (unsigned)sy >= (unsigned)t->height)
                continue;
            unsigned index =
                t->packed ? nibble(t->pixels, t->width, sx, sy) : t->pixels[sy * t->width + sx];
            uint32_t *dst = f.fb + y * f.stride + x;
            *dst = pixel(t->pal, index, *dst, semi);
        }
#endif
}
static void quad(Frame f, const Tex *t, int u, int v, int w, int h, float x, float y, float sx,
                 float sy, float rx, float ry, float rz, int fx, int fy, int semi) {
    float ax = rx * 6.283185307f / 4096, ay = ry * 6.283185307f / 4096,
          az = rz * 6.283185307f / 4096;
    float cx = cosf(ax), cy = cosf(ay), cz = cosf(az), snx = sinf(ax), sny = sinf(ay),
          snz = sinf(az);
    float xx[4], yy[4], zz[4], zmin = 0;
    for (int i = 0; i < 4; i++) {
        float a = ((i & 1) ? 1 : -1) * w * .5f * sx, b = ((i & 2) ? 1 : -1) * h * .5f * sy;
        float q1 = b * cx, q2 = b * snx, q3 = a * cy + q2 * sny;
        xx[i] = q3 * cz - q1 * snz;
        yy[i] = q3 * snz + q1 * cz;
        zz[i] = -a * sny + q2 * cy;
        if (zz[i] < zmin)
            zmin = zz[i];
    }
    Point p[4], uv[4];
    float dist = 350 - zmin;
    for (int i = 0; i < 4; i++) {
        p[i] = (Point){x + w * .5f + dist * xx[i] / (zz[i] + dist),
                       y + h * .5f + dist * yy[i] / (zz[i] + dist)};
        uv[i] = (Point){u + (((i & 1) != 0) ^ fx ? w - .001f : 0),
                        v + (((i & 2) != 0) ^ fy ? h - .001f : 0)};
    }
    triangle(f, t, p[0], p[1], p[2], uv[0], uv[1], uv[2], semi);
    triangle(f, t, p[1], p[3], p[2], uv[1], uv[3], uv[2], semi);
}
static Tex menu_tex(const unsigned char *d, int pal) {
    return (Tex){d + MENU_PIX, d + MENU_PAL + pal * 32, MW, MH, 1, pal * MH};
}
static Tex label_tex(const unsigned char *d, const unsigned char *p, int pal, int entry) {
    return (Tex){p, d + FONT_PAL + pal * 32, 256, 24, 0, GPU_MENU_ROWS + entry * 24};
}
static int label(const unsigned char *d, unsigned char *b, const char *text, int wide, int small) {
    memset(b, 0, 256 * 24);
    unsigned pos = 0;
    for (unsigned i = 0; text[i] && i < 32; i++) {
        unsigned ch = (unsigned char)text[i];
        if (ch >= 128)
            continue;
        const unsigned char *g = d + (small ? SMALL : LARGE) + ch * 2;
        unsigned w = g[1] >> 3, row = g[1] & 7, x = g[0] & ~1u;
        unsigned y = small ? 80 + row * 8 : row < 2 ? row * 16 : 32 + (row - 2) * 24;
        unsigned h = small ? w + 1 : row < 2 ? 16 : 24;
        unsigned dst = wide ? i * (small ? 8 : 16) : pos,
                 copyw = small ? 8 : ((w > 16 && wide ? 16 : w) + 2) & ~1u;
        if (w && dst + copyw <= 256 && x + copyw <= 256 && y + h <= 136 && h <= 24) {
            for (unsigned j = 0; j < h; j++)
                for (unsigned k = 0; k < copyw; k++)
                    b[j * 256 + dst + k] = nibble(d + FONT_PIX, FW, x + k, y + j);
        }
        unsigned adv = small ? 8 : w ? (w > 16 && wide ? 16 : w) + 1 : 0;
        pos += (adv + 1) & ~1u;
    }
    return (int)(pos > 256 ? 256 : pos);
}
static const char *const names[5] = {"Load", "About", "Change", "Save", "Exit"};
static const char *const prompts[3] = {"Are you sure?", "Yes", "No"};
static void rgba_color(unsigned char *out, const unsigned char *pal, unsigned code, int semi) {
    unsigned v = u16(pal + 2 * code);
    out[0] = c8(v & 31);
    out[1] = c8((v >> 5) & 31);
    out[2] = c8((v >> 10) & 31);
    out[3] = !v ? 0 : semi && (v & 0x8000) ? 128 : 255;
}
static void build_gpu_atlas(MenuArt *m) {
    unsigned char *rgba = calloc((size_t)GPU_W * GPU_H, 4);
    if (!rgba)
        return; /* optional native path, CPU pack remains valid */
    const unsigned char *d = m->data;
    for (unsigned i = 0; i < 3; i++) {
        Tex t = menu_tex(d, i ? 1 : 0);
        for (int y = 0; y < MH; y++)
            for (int x = 0; x < MW; x++)
                rgba_color(rgba + ((size_t)(i * MH + y) * GPU_W + x) * 4, t.pal,
                           nibble(t.pixels, MW, x, y), i == 2);
    }
    for (int i = 0; i < GPU_ROWS; i++) {
        unsigned char b[256 * 24];
        char version[40];
        const char *str;
        int pal, wide, small;
        if (i < GPU_VERSION) {
            str = names[i / 3];
            pal = i % 3;
            wide = 1;
            small = 0;
        } else if (i < GPU_PROMPT) {
            snprintf(version, sizeof version, "Application Version %u.0",
                     (unsigned)(i - GPU_VERSION + 1));
            str = version;
            pal = 0;
            wide = small = 1;
        } else {
            str = prompts[i - GPU_PROMPT];
            pal = 1;
            wide = small = 0;
        }
        m->gpu_label_width[i] = (unsigned short)label(d, b, str, wide, small);
        Tex t = label_tex(d, b, pal, i);
        for (int y = 0; y < t.height; y++)
            for (int x = 0; x < t.width; x++)
                rgba_color(rgba + ((size_t)(t.atlas_y + y) * GPU_W + x) * 4, t.pal, b[y * 256 + x],
                           0);
    }
    m->gpu_rgba = rgba;
    if (++next_gpu_generation == 0)
        next_gpu_generation = 1;
    m->gpu_generation = next_gpu_generation;
}
static void font_sprite(Frame f, const unsigned char *d, const char *str, int pal, int x, int y,
                        int small, int entry) {
    unsigned char b[256 * 24];
    int w = f.gpu ? f.menu->gpu_label_width[entry] : label(d, b, str, small, small);
    Tex t = label_tex(d, b, pal, entry);
    if (w)
        quad(f, &t, 0, 0, w, small ? 16 : 24, x, y, 1, 1, 0, 0, 0, 0, 0, 0);
}
static void cell(Frame f, const unsigned char *d, int i, float x, float y, float rx, float ry,
                 float rz, int backing) {
    int id = d[ICONS + i] - 1;
    Tex t = menu_tex(d, backing ? 1 : 0);
    int u = backing ? 0 : (id % 12) * 16, v = backing ? 32 : id < 12 ? 0 : 16;
    int fx = d[FLIPS + i * 2 + (backing ? 0 : 1)], fy = d[FLIPS + i * 2 + (backing ? 1 : 0)];
    quad(f, &t, u, v, backing ? 14 : 16, backing ? 14 : 16, x, y, 1, 1, rx, ry, rz, fx, fy, 0);
}
static void label_cell(Frame f, const unsigned char *d, int row, int n, float x, float y, float rx,
                       float ry) {
    unsigned char b[256 * 24];
    int pal = n ? 2 : 1;
    if (!f.gpu)
        label(d, b, names[row], 1, 0);
    Tex t = label_tex(d, b, pal, row * 3 + pal);
    quad(f, &t, n * 16, 0, 16, 16, x, y, 1, 1, rx, ry, 0, 0, 0, 0);
}
/* Original key angles evaluated with fractional visual frame time.
   Source texture/label swaps still use integer steps below. */
static float flip_angle(float phase) {
    return (phase <= 8.f ? phase : fmaxf(0.f, 16.f - phase)) * 256.f;
}
static float spin_angle(float phase) {
    if (phase <= 8.f)
        return phase * 256.f;
    if (phase <= 9.f)
        return 8.f * 256.f;
    return (phase - 1.f) * 256.f;
}
static float phase_time(unsigned ms, float cap) {
    return fminf(ms * .06f, cap);
}
int menu_art_load(MenuArt *m, const char *root) {
    if (!m || !root || strlen(root) > 430)
        return -1;
    menu_art_free(m);
    char path[480];
    snprintf(path, sizeof path, "%s/special/menu.lvmn", root);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    unsigned char *d = malloc(PACK);
    if (!d) {
        fclose(f);
        return -1;
    }
    int ok = fread(d, 1, PACK, f) == PACK && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!ok || memcmp(d, "LVMN", 4)) {
        free(d);
        return -1;
    }
    static const unsigned char rows[20] = {8, 4, 1,  3, 19, 5, 1,  2, 24, 6,
                                           1, 1, 36, 4, 0,  2, 47, 4, 0,  1};
    if (memcmp(d + ROWS, rows, 20)) {
        free(d);
        return -1;
    }
    for (int i = 0; i < 49; i++)
        if (d[ICONS + i] < 1 || d[ICONS + i] > 16 || d[ORDER + i] > 12 || d[FLIPS + 2 * i] > 1 ||
            d[FLIPS + 2 * i + 1] > 1) {
            free(d);
            return -1;
        }
    m->data = d;
    build_gpu_atlas(m);
    return 1;
}
void menu_art_free(MenuArt *m) {
    if (m) {
        free(m->data);
        free(m->gpu_rgba);
        memset(m, 0, sizeof *m);
    }
}
void menu_art_step(MenuArt *m, int dt, int open, int row) {
    if (!m || !m->data || dt < 0 || dt > 1000)
        return;
    if (row < 0 || row > 4)
        open = 0;
    if (open) {
        if (!m->visible || m->closing) {
            m->visible = 1;
            m->closing = 0;
            m->age_ms = 0;
            m->row = m->previous = row;
            m->row_ms = SWITCH_MS;
        }
        if (m->row != row) {
            m->previous = m->row;
            m->row = row;
            m->row_ms = 0;
        }
        m->age_ms = m->age_ms + (unsigned)dt > OPEN_MS ? OPEN_MS : m->age_ms + (unsigned)dt;
        m->row_ms = m->row_ms + (unsigned)dt > SWITCH_MS ? SWITCH_MS : m->row_ms + (unsigned)dt;
    } else if (m->visible) {
        if (!m->closing) {
            m->closing = 1;
            m->close_ms = 0;
        }
        m->close_ms += (unsigned)dt;
        if (m->close_ms >= CLOSE_MS) {
            m->visible = 0;
            m->closing = 0;
        }
    }
}
int menu_art_busy(const MenuArt *m) {
    return m && m->data && m->visible &&
           (m->closing || m->age_ms < OPEN_MS || m->row_ms < SWITCH_MS);
}
static int menu_art_draw_to(const MenuArt *m, Frame f, unsigned upgrade, int prompt, int yes) {
    const unsigned char *d = m->data;
    unsigned frame = m->age_ms * 60 / 1000, sw = m->row_ms * 60 / 1000,
             close = m->close_ms * 60 / 1000;
    if (frame > 99)
        frame = 99;
    if (sw > 16)
        sw = 16;
    const float vf = phase_time(m->age_ms, 99.f), vs = phase_time(m->row_ms, 16.f),
                vc = phase_time(m->close_ms, 33.f);
    float scatter = fminf(vf / 16.f, 1.f);
    if (m->closing && vc >= 17.f)
        scatter = 1 + (vc - 17.f) * 5.f / 24;
    /* Original backing grid is tighter (21px) than the icon grid (24px).
    Both begin at the same center, then unfold in different positions. */
    for (int i = 48; i >= 0; i--) {
        float ry = fmaxf(0.f, 16.f - vf) * 64.f, rz = ry;
        if (m->closing && vc > 16.f)
            ry = rz = (vc - 16.f) * 64.f;
        cell(f, d, i, 153 + (i % 7 - 3) * 21 * scatter, 97 + (i / 7 - 3) * 21 * scatter, 0, ry, rz,
             1);
    }
    for (int i = 48; i >= 0; i--) {
        float x = 152 + (i % 7 - 3) * 24 * scatter, y = 96 + (i / 7 - 3) * 24 * scatter, rx = 0,
              ry = 0, rz = 0;
        int active = -1, n = 0;
        for (int r = 0; r < 5; r++)
            if (i >= d[ROWS + 4 * r] && i < d[ROWS + 4 * r] + d[ROWS + 4 * r + 1] &&
                i / 7 == d[ROWS + 4 * r] / 7) {
                active = r;
                n = i - d[ROWS + 4 * r];
            }
        int show = 0, pal = -1;
        if (frame < 17)
            ry = rz = fmaxf(0.f, 16.f - vf) * 64.f;
        else if (frame < 82) {
            int t = (int)frame - (17 + 4 * d[ORDER + i]);
            if (t >= 0 && t < 17) {
                float vt = vf - (17 + 4 * d[ORDER + i]);
                /* The last key at 16 advances to the equivalent full rotation
          when this cell returns to its static transform at 17. */
                rx = vt <= 16.f ? spin_angle(vt) : (15.f + (vt - 16.f)) * 256.f;
                ry = flip_angle(vt);
            }
            if (active >= 0 && n == 0 && t >= 9)
                show = 1, pal = 0;
        } else {
            if (active >= 0 && n == 0)
                show = 1, pal = 0;
            unsigned phase = frame < 99 ? frame - 82 : sw;
            float vp = frame < 99 ? fminf(vf - 82.f, 16.f) : vs;
            if (active == m->row) {
                rx = spin_angle(vp);
                ry = flip_angle(vp);
                if (phase >= 9)
                    show = 1, pal = 1;
            } else if (active == m->previous && m->previous != m->row && sw < 17) {
                rx = spin_angle(vs);
                ry = flip_angle(vs);
                if (sw < 9)
                    show = 1, pal = 1;
            }
            if (m->closing && close < 17 && active == m->row) {
                rx = vc <= 16.f ? spin_angle(vc) : (15.f + (vc - 16.f)) * 256.f;
                ry = flip_angle(vc);
                show = close < 9;
                pal = show ? 1 : -1;
            }
            if (m->closing && close >= 17) {
                show = 0;
                ry = rz = (vc - 16.f) * 64.f;
            }
        }
        if (m->closing && close < 17 && vc > 16.f) {
            ry = rz = (vc - 16.f) * 64.f;
        }
        if (show && pal == 1)
            label_cell(f, d, active, n, x, y, rx, ry);
        else if (show && pal == 0) {
            unsigned char b[256 * 24];
            if (!f.gpu)
                label(d, b, names[active], 1, 0);
            Tex t = label_tex(d, b, 0, active * 3);
            quad(f, &t, 0, 0, 16, 16, x, y, 1, 1, rx, ry, rz, 0, 0, 0);
        } else
            cell(f, d, i, x, y, rx, ry, rz, 0);
    }
    int r = m->row, start = d[ROWS + 4 * r], len = d[ROWS + 4 * r + 1], span = 7 - start % 7;
    if (!m->closing && frame >= 91 && sw >= 9)
        for (int n = span; n < len; n++)
            label_cell(f, d, r, n, 248 + (n - span) * 24, 24 + (start / 7) * 24, 0, 0);
    if (frame >= 82 && !m->closing) {
        Tex t = menu_tex(d, 1);
        quad(f, &t, 194, 2, 40, 10, 140, 209, 7, 5, 0, 0, 0, 0, 0, 1);
        char version[40];
        snprintf(version, sizeof version, "Application Version %u.0", upgrade + 1);
        unsigned char b[256 * 24];
        int w = f.gpu ? m->gpu_label_width[GPU_VERSION + upgrade] : label(d, b, version, 1, 1);
        Tex l = label_tex(d, b, 0, GPU_VERSION + (int)upgrade);
        quad(f, &l, 0, 0, 256, 16, 160 - w / 2, 200, 1, 1, 0, 0, 0, 0, 0, 0);
    }
    if (prompt && !m->closing) {
        Tex t = menu_tex(d, 1);
        quad(f, &t, 64, 24, 160, 24, 0, 105, 1, 1, 0, 0, 0, 0, 0, 1);
        quad(f, &t, 64, 24, 160, 24, 160, 105, 1, 1, 0, 0, 0, 1, 0, 1);
        font_sprite(f, d, "Are you sure?", 1, 83, 108, 0, GPU_PROMPT);
        quad(f, &t, 192, 0, 51, 24, yes ? 34 : 230, 140, 1, 1, 0, 0, 0, 0, 0, 1);
        font_sprite(f, d, "Yes", 1, 40, 143, 0, GPU_PROMPT + 1);
        font_sprite(f, d, "No", 1, 243, 143, 0, GPU_PROMPT + 2);
    }
    return f.gpu ? *f.ok : 1;
}

int menu_art_emit(const MenuArt *m, unsigned upgrade, int prompt, int yes,
                  const HubGpuCommands *cmd) {
    if (!m || !m->data || !m->visible || !m->gpu_rgba || upgrade > 7 || !cmd || !cmd->native_tri)
        return 0;
    int ok = 1, left = render_viewport_left();
    Frame f = {.width = LV_WIDTH,
               .height = LV_HEIGHT,
               .left = left,
               .right = left + render_viewport_width(),
               .menu = m,
               .gpu = cmd,
               .ok = &ok};
    return menu_art_draw_to(m, f, upgrade, prompt, yes);
}

int menu_art_draw_psx(const MenuArt *m, uint32_t *fb, int stride, unsigned upgrade, int prompt,
                      int yes) {
    if (!m || !m->data || !m->visible || !fb || stride < LV_WIDTH)
        return 0;
    int iw = render_viewport_width(), left = render_viewport_left();
    int xs[321], ys[241];
    for (int x = 0; x <= 320; x++)
        xs[x] = left + (x * iw + 319) / 320;
    for (int y = 0; y <= 240; y++)
        ys[y] = (y * LV_HEIGHT + 239) / 240;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            menu_base[y * 320 + x] = fb[ys[y] * stride + xs[x]];
    memcpy(menu_canvas, menu_base, sizeof menu_canvas);
    Frame f = {
        .fb = menu_canvas, .stride = 320, .width = 320, .height = 240, .left = 0, .right = 320};
    int ok = menu_art_draw_to(m, f, upgrade, prompt, yes);
    for (int y = 0; y < 240; y++) {
        int y0 = ys[y], y1 = ys[y + 1];
        for (int x = 0; x < 320; x++) {
            uint32_t pix = menu_canvas[y * 320 + x];
            if (pix == menu_base[y * 320 + x])
                continue;
            int x0 = xs[x], x1 = xs[x + 1];
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++)
                    fb[yy * stride + xx] = pix;
        }
    }
    return ok;
}
int menu_art_draw(const MenuArt *m, uint32_t *fb, int stride, unsigned upgrade, int prompt,
                  int yes) {
    if (!m || !m->data || !m->visible || !fb || stride < LV_WIDTH)
        return 0;
#ifdef __vita__
    return menu_art_draw_psx(m, fb, stride, upgrade, prompt, yes);
#else
    Frame f = {.fb = fb,
               .stride = stride,
               .width = LV_WIDTH,
               .height = LV_HEIGHT,
               .left = render_viewport_left(),
               .right = render_viewport_left() + render_viewport_width()};
    return menu_art_draw_to(m, f, upgrade, prompt, yes);
#endif
}
