#include "render.h"
#include "hub.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "render_font.h"

typedef uint32_t Pixel;
#define RGB(r, g, b) (0xff000000u | ((Pixel)(b) << 16) | ((Pixel)(g) << 8) | (Pixel)(r))
static const float turn = 6.28318530718f;
static const Pixel paper = RGB(226, 239, 245), dim = RGB(154, 180, 194);
static const Pixel cyan = RGB(130, 223, 246), orange = RGB(230, 167, 110);
typedef struct Surface {
    Pixel *p;
    int stride;
} Surface;
typedef struct Point {
    float x, y, z;
} Point;
typedef struct Orb {
    Point p;
    int slot, status;
} Orb;

static void put(Surface d, int x, int y, Pixel v) {
    if ((unsigned)x < LV_WIDTH && (unsigned)y < LV_HEIGHT)
        d.p[y * d.stride + x] = v;
}
static void box(Surface d, int x, int y, int w, int h, Pixel v) {
    int x2 = x + w, y2 = y + h;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x2 > LV_WIDTH)
        x2 = LV_WIDTH;
    if (y2 > LV_HEIGHT)
        y2 = LV_HEIGHT;
    for (int j = y; j < y2; ++j) {
        Pixel *row = d.p + j * d.stride;
        for (int i = x; i < x2; ++i)
            row[i] = v;
    }
}
static void line(Surface d, int x, int y, int ex, int ey, Pixel v) {
    int dx = ex > x ? ex - x : x - ex, sx = x < ex ? 1 : -1;
    int dy = ey > y ? ey - y : y - ey, sy = y < ey ? 1 : -1, err = dx - dy;
    for (;;) {
        put(d, x, y, v);
        if (x == ex && y == ey)
            break;
        int e = 2 * err;
        if (e > -dy) {
            err -= dy;
            x += sx;
        }
        if (e < dx) {
            err += dx;
            y += sy;
        }
    }
}
static void disc(Surface d, int x, int y, int r, Pixel v) {
    for (int j = -r; j <= r; ++j) {
        int w = (int)sqrtf((float)(r * r - j * j));
        box(d, x - w, y + j, 2 * w + 1, 1, v);
    }
}
static unsigned codepoint(const unsigned char **p) {
    unsigned a = *(*p)++;
    if (a < 128)
        return a;
    unsigned n = 0, cp = 0;
    if (a >= 0xc2 && a < 0xe0) {
        n = 1;
        cp = a & 31;
    } else if (a >= 0xe0 && a < 0xf0) {
        n = 2;
        cp = a & 15;
    } else if (a >= 0xf0 && a < 0xf5) {
        n = 3;
        cp = a & 7;
    } else
        return '?';
    while (n--) {
        if (((**p) & 0xc0) != 0x80)
            return '?';
        cp = (cp << 6) | (*(*p)++ & 63u);
    }
    /* LRM is a formatting mark in ten official translated strings. Do not
       render it as a question mark. All source punctuation below has exact
       DejaVu bitmap glyphs; no ASCII normalization needed. */
    if (cp == 0x200e)
        return 0;
    return cp;
}
static unsigned glyph_index(unsigned cp) {
    if (cp >= 32 && cp < 127)
        return cp - 32;
    if (cp >= 0x400 && cp < 0x460)
        return 95 + cp - 0x400;
    static const unsigned extra[] = {0xA0,   0xAB,   0xBB,   0xE0,   0xE9,   0x2013, 0x2014,
                                     0x2018, 0x2019, 0x201C, 0x201D, 0x2026, 0x2116, 0x2212};
    for (unsigned i = 0; i < sizeof extra / sizeof *extra; i++)
        if (cp == extra[i])
            return 191 + i;
    return '?' - 32;
}
static void text(Surface d, int x, int y, const char *value, Pixel c, int scale, int cols,
                 int rows) {
    if (!value)
        return;
    const unsigned char *p = (const unsigned char *)value;
    int col = 0, row = 0;
    while (*p && row < rows) {
        if (col == cols || *p == '\n') {
            if (*p == '\n')
                ++p;
            else
                while (*p == ' ')
                    ++p;
            col = 0;
            ++row;
            if (row == rows || !*p)
                break;
        }
        if (*p != ' ' && (p == (const unsigned char *)value || p[-1] == ' ')) {
            const unsigned char *q = p;
            int word = 0;
            while (*q && *q != ' ' && *q != '\n' && word <= cols) {
                codepoint(&q);
                ++word;
            }
            if (col && word <= cols && col + word > cols) {
                col = 0;
                if (++row == rows)
                    break;
            }
        }
        unsigned cp = codepoint(&p);
        if (!cp)
            continue;
        unsigned idx = glyph_index(cp);
        for (int j = 0; j < 20; ++j) {
            unsigned bits = glyph_rows[idx][j] & 0x7ffu;
            while (bits) {
                int start = 0;
                while (!(bits & (1u << start)))
                    ++start;
                int end = start + 1;
                while (end < 11 && (bits & (1u << end)))
                    ++end;
                box(d, x + (col * 11 + start) * scale, y + (row * 22 + j) * scale,
                    (end - start) * scale, scale, c);
                bits &= ~(((1u << end) - 1u) ^ ((1u << start) - 1u));
            }
        }
        ++col;
    }
}
static Point project(float theta, int relative, float tilt, int ring_index) {
    float radius = ring_index < 0 ? 2.3f : 2.5f - ring_index * .58f;
    float x = radius * sinf(theta);
    float y = 1.33f * (float)relative + (ring_index < 0 ? 0.0f : (ring_index - 1) * .35f);
    float z = radius * cosf(theta);
    float pitch = 0.25f + 0.36f * tilt;
    float depth = z * cosf(pitch) - y * sinf(pitch);
    float vertical = y * cosf(pitch) - z * sinf(pitch);
    float lens = 422.0f / (6.5f - depth);
    return (Point){332.0f + x * lens, 271.0f - vertical * lens, depth};
}
static void connect(Surface d, Point p, Point q, Pixel v) {
    line(d, (int)p.x, (int)p.y, (int)q.x, (int)q.y, v);
}
static void ring(Surface d, int relative, float yaw, float tilt, int index, Pixel c) {
    Point p = project(-yaw, relative, tilt, index);
    for (int i = 1; i <= 64; ++i) {
        Point q = project(turn * (float)i / 64.0f - yaw, relative, tilt, index);
        connect(d, p, q, c);
        p = q;
    }
}
static void warp(Surface d, const Scene *s) {
    int adjacent[5] = {0};
    for (int i = 0; i < s->count; ++i) {
        int df = s->nodes[i].floor - s->floor;
        if (df >= -2 && df <= 2)
            adjacent[df + 2] = 1;
    }
    for (int r = -2; r <= 2; ++r)
        if (adjacent[r + 2]) {
            if (s->archive && !r) {
                for (int j = 0; j < 3; ++j)
                    ring(d, r, s->yaw, s->tilt, j, RGB(67 - j * 9, 128 - j * 16, 151 - j * 15));
            } else
                ring(d, r, s->yaw, s->tilt, -1, r == 0 ? RGB(67, 128, 151) : RGB(40, 61, 76));
        }
    for (int i = 0; i < 8; i += 2) {
        float phi = turn * (float)i / 8.0f - s->yaw;
        if (adjacent[1])
            connect(d, project(phi, 0, s->tilt, -1), project(phi, -1, s->tilt, -1),
                    RGB(33, 52, 67));
        if (adjacent[3])
            connect(d, project(phi, +1, s->tilt, -1), project(phi, 0, s->tilt, -1),
                    RGB(33, 52, 67));
    }
    Orb orbs[40];
    int count = 0;
    for (int i = 0; i < s->count && count < 40; ++i) {
        const RenderNode *n = &s->nodes[i];
        int r = n->floor - s->floor;
        if (r < -2 || r > 2)
            continue;
        Point p = project(turn * (float)(n->slot % 8) / 8.0f - s->yaw, r, s->tilt,
                          s->archive && !r ? n->slot / 8 : -1);
        if (r) {
            disc(d, (int)p.x, (int)p.y, 3, RGB(76, 106, 123));
            continue;
        }
        Orb o = {p, n->slot, n->status};
        int j = count++;
        while (j > 0 && orbs[j - 1].p.z > p.z) {
            orbs[j] = orbs[j - 1];
            --j;
        }
        orbs[j] = o;
    }
    for (int i = 0; i < count; ++i) {
        Orb o = orbs[i];
        int x = (int)o.p.x, y = (int)o.p.y, rad = 8 + (int)((o.p.z + 2.3f) * 1.7f);
        if (o.slot == s->slot) {
            int k = rad + 8 + (int)(2.0f * (1.0f + sinf(s->seconds * 4.0f)));
            line(d, x - k, y + k, x - k, y - k, cyan);
            line(d, x + k, y - k, x + k, y + k, cyan);
            box(d, x - k, y - k, 8, 1, cyan);
            box(d, x + k - 7, y - k, 8, 1, cyan);
            box(d, x - k, y + k, 8, 1, cyan);
            box(d, x + k - 7, y + k, 8, 1, cyan);
        }
        disc(d, x, y, rad + 1, RGB(17, 29, 41));
        if (o.status == 0) {
            disc(d, x, y, rad, orange);
            disc(d, x, y, rad - 2, RGB(67, 47, 41));
            box(d, x - 3, y - 1, 7, 6, orange);
            line(d, x - 2, y - 4, x + 2, y - 4, orange);
            line(d, x - 2, y - 4, x - 2, y - 1, orange);
            line(d, x + 2, y - 4, x + 2, y - 1, orange);
        } else {
            disc(d, x, y, rad, o.status == 2 ? RGB(115, 134, 146) : RGB(53, 134, 188));
            disc(d, x - 2, y - 2, rad * 2 / 3,
                 o.status == 2 ? RGB(163, 177, 185) : RGB(107, 205, 246));
            disc(d, x - rad / 3, y - rad / 3, 2, paper);
        }
    }
}

static void footer(Surface d, const Scene *s) {
    box(d, 26, 476, 908, 42, RGB(17, 30, 42));
    box(d, 26, 476, 908, 1, RGB(47, 72, 89));
    const char *nav = s->lang
                          ? "ВЛЕВО/ВПРАВО  УЗЕЛ   ВВЕРХ/ВНИЗ  УРОВЕНЬ   O  ОТКРЫТЬ   MENU: TRI/SEL"
                          : "LEFT/RIGHT  NODE     UP/DOWN  FLOOR     O  OPEN     MENU: TRI/SEL";
    const char *play = s->lang ? "O  ПАУЗА     X  НАЗАД     MENU: TRI/SEL"
                               : "O  PAUSE/RESUME     X  BACK     MENU: TRI/SEL";
    text(d, 40, 485, s->playing ? play : nav, paper, 1, 80, 1);
}
static void nav_panel(Surface d, const Scene *s) {
    char num[32];
    int status = 0;
    for (int i = 0; i < s->count; ++i)
        if (s->nodes[i].floor == s->floor && s->nodes[i].slot == s->slot)
            status = s->nodes[i].status;
    box(d, 636, 100, 298, 351, RGB(18, 32, 44));
    box(d, 636, 100, 3, 351, RGB(69, 139, 166));
    if (s->archive)
        snprintf(num, sizeof num, "SITE %c / %02d / %02d", (char)('A' + s->site), s->floor,
                 s->slot + 1);
    else
        snprintf(num, sizeof num, s->lang ? "УРОВЕНЬ %02d / УЗЕЛ %02d" : "FLOOR %02d / NODE %02d",
                 s->floor, s->slot + 1);
    text(d, 654, 113, num, cyan, 1, 24, 1);
    box(d, 654, 144, 261, 1, RGB(53, 77, 93));
    text(d, 654, 157, s->title, paper, 1, 24, 3);
    text(d, 654, 232, s->kind, dim, 1, 24, 1);
    const char *state = s->lang ? (status == 0   ? "ЗАКРЫТ"
                                   : status == 1 ? "НЕ ПРОЧИТАН"
                                                 : "ПРОЧИТАН")
                                : (status == 0   ? "LOCKED"
                                   : status == 1 ? "UNREAD"
                                                 : "READ");
    text(d, 654, 269, state, status == 0 ? orange : status == 1 ? cyan : paper, 1, 24, 1);
    if (s->archive && s->show_protocol) {
        box(d, 654, 301, 261, 1, RGB(53, 77, 93));
        text(d, 654, 309, s->lang ? "ИНТЕРНЕТ-ПРОТОКОЛ" : "INTERNET PROTOCOL", cyan, 1, 24, 1);
        for (int i = 0; i < 3; ++i)
            text(d, 654, 334 + i * 22, s->protocol[i] && s->protocol[i][0] ? s->protocol[i] : "-",
                 paper, 1, 24, 1);
        text(d, 654, 410, s->notice, orange, 1, 24, 1);
        return;
    }
    int seen = 0;
    for (int i = 0; i < s->count; ++i)
        if (s->nodes[i].status == 2)
            ++seen;
    snprintf(num, sizeof num, s->lang ? "ПРОЧИТАНО %d/%d" : "READ %d/%d", seen, s->count);
    text(d, 654, 318, num, dim, 1, 24, 1);
    box(d, 654, 347, 261, 2, RGB(48, 72, 89));
    if (s->count > 0)
        box(d, 654, 347, 261 * seen / s->count, 2, cyan);
    text(d, 654, 364, s->notice, orange, 1, 24, 3);
}
/* Reflow subtitles by visible glyphs. Keep the original cue time, the
   existing number of two-line pages, and the native 3/2-size font.
   A narrower wrap balances multi-page text instead of forcing the user
   through a very dense first page followed by a single orphan word. */
enum { SUB_COLS = 52, SUB_LINES = 80, SUB_BYTES = SUB_COLS * 4 + 1, SUB_CACHE_BYTES = 4096 };
typedef struct {
    char lines[SUB_LINES][SUB_BYTES];
    unsigned width[SUB_LINES], total;
} CaptionLayout;
static CaptionLayout caption_cached, caption_trial;
static char caption_key[SUB_CACHE_BYTES];
static uint32_t caption_hash;
static int caption_valid, caption_raster_valid;
static void caption_wrap(const char *value, unsigned cols, CaptionLayout *out) {
    out->total = 0;
    const unsigned char *p = (const unsigned char *)value;
    while (*p && out->total < SUB_LINES) {
        while (*p == ' ' || *p == '\n')
            p++;
        if (!*p)
            break;
        const unsigned char *from = p, *space = NULL;
        unsigned n = 0;
        while (*p && *p != '\n' && n < cols) {
            if (*p == ' ')
                space = p;
            if (codepoint(&p))
                n++;
        }
        if (n == cols && *p && *p != ' ' && *p != '\n' && space && space > from)
            p = space;
        /* Exclude direction markers from visible width and from the
           bounded line buffer, even if many appear consecutively. */
        unsigned idx = out->total, w = 0;
        char *dst = out->lines[idx];
        for (const unsigned char *q = from; q < p;) {
            const unsigned char *start = q;
            unsigned cp = codepoint(&q);
            if (!cp)
                continue;
            size_t bytes = (size_t)(q - start);
            memcpy(dst, start, bytes);
            dst += bytes;
            w++;
        }
        while (dst > out->lines[idx] && dst[-1] == ' ') {
            dst--;
            w--;
        }
        *dst = 0;
        if (w) {
            out->width[idx] = w;
            out->total++;
        }
        if (*p == '\n')
            p++;
    }
}
static unsigned caption_pages(const CaptionLayout *l) {
    return (l->total + 1) / 2;
}
static unsigned caption_spread(const CaptionLayout *l) {
    unsigned lo = SUB_COLS * 2, hi = 0;
    for (unsigned i = 0; i < l->total; i += 2) {
        unsigned width = l->width[i] + (i + 1 < l->total ? l->width[i + 1] : 0);
        if (width < lo)
            lo = width;
        if (width > hi)
            hi = width;
    }
    return l->total ? hi - lo : 0;
}
static const CaptionLayout *caption_layout(const char *value) {
    if (caption_valid && !strcmp(caption_key, value))
        return &caption_cached;
    caption_raster_valid = 0;
    caption_wrap(value, SUB_COLS, &caption_cached);
    unsigned pages = caption_pages(&caption_cached);
    /* Preserve authored line breaks, and don't rebalance truncated
       oversized imports. Single-page cues keep the normal full width. */
    if (pages > 1 && caption_cached.total < SUB_LINES && !strchr(value, '\n')) {
        unsigned glyphs = 0;
        for (const unsigned char *p = (const unsigned char *)value; *p;)
            if (codepoint(&p))
                glyphs++;
        unsigned target = (glyphs + pages * 2 - 1) / (pages * 2) + 4;
        unsigned best = caption_spread(&caption_cached);
        for (unsigned cols = target; cols < SUB_COLS; cols += 2) {
            caption_wrap(value, cols, &caption_trial);
            if (caption_pages(&caption_trial) != pages)
                continue;
            unsigned spread = caption_spread(&caption_trial);
            if (spread < best) {
                caption_cached = caption_trial;
                best = spread;
                if (!best)
                    break;
            }
        }
    }
    size_t len = strlen(value);
    caption_valid = len < sizeof caption_key;
    if (caption_valid)
        memcpy(caption_key, value, len + 1);
    caption_hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)value; *p; p++)
        caption_hash = (caption_hash ^ *p) * 16777619u;
    return &caption_cached;
}
static unsigned caption_page(const Scene *s, const CaptionLayout *l) {
    return (unsigned)(caption_pages(l) * fminf(.999f, fmaxf(0, s->cue_progress)));
}
unsigned render_media_caption_page(const Scene *s) {
    if (!s || !s->subtitle || !*s->subtitle)
        return 0;
    return caption_page(s, caption_layout(s->subtitle));
}
uint32_t render_media_caption_revision(const Scene *s) {
    if (!s || !s->subtitle || !*s->subtitle)
        return 0;
    const CaptionLayout *l = caption_layout(s->subtitle);
    uint32_t h = (caption_hash ^ caption_page(s, l)) * 16777619u;
    return h ? h : 1;
}
/* Same readable, native-size DejaVu glyphs; exact 3/2 scaling keeps
   two lines inside bottom 72 px. Shadow/outline, no opaque banner. */
static void caption_text(Surface d, int x, int y, const char *s, Pixel color) {
    const unsigned char *p = (const unsigned char *)s;
    int col = 0;
    while (*p && col < SUB_COLS) {
        unsigned cp = codepoint(&p);
        if (!cp)
            continue;
        unsigned idx = glyph_index(cp);
        for (int j = 0; j < 20; j++) {
            unsigned bits = glyph_rows[idx][j] & 0x7ffu;
            for (int k = 0; k < 11;) {
                if (!(bits & (1u << k))) {
                    k++;
                    continue;
                }
                int start = k++;
                while (k < 11 && (bits & (1u << k)))
                    k++;
                int xx = (col * 11 + start) * 3 / 2, ex = (col * 11 + k) * 3 / 2;
                box(d, x + xx, y + j * 3 / 2, ex - xx, ((j + 1) * 3 / 2) - (j * 3 / 2), color);
            }
        }
        col++;
    }
}
/* Cache the exact opaque glyph/shadow raster, not the background.
   The GPU uploads this small texture directly (no full-screen scratch).
   For CPU-drawn media we replay contiguous nontransparent spans only;
   unchanged pages don't decode UTF-8 or walk font glyphs each frame. */
enum { CAPTION_SPAN_CAP = 8192, CAPTION_TOP = LV_HEIGHT - LV_CAPTION_HEIGHT };
static Pixel caption_raster[LV_WIDTH * LV_CAPTION_HEIGHT];
static uint32_t caption_spans[CAPTION_SPAN_CAP];
static uint16_t caption_row_offset[LV_CAPTION_HEIGHT + 1];
static int caption_spans_ok, caption_spans_ready;
static unsigned caption_raster_page;
static void caption_build_spans(void) {
    unsigned count = 0;
    caption_spans_ready = 1;
    caption_spans_ok = 0;
    for (unsigned y = 0; y < LV_CAPTION_HEIGHT; y++) {
        caption_row_offset[y] = (uint16_t)count;
        const Pixel *row = caption_raster + y * LV_WIDTH;
        for (unsigned x = 0; x < LV_WIDTH;) {
            while (x < LV_WIDTH && !row[x])
                x++;
            unsigned start = x;
            while (x < LV_WIDTH && row[x])
                x++;
            if (x > start) {
                if (count == CAPTION_SPAN_CAP)
                    return;
                caption_spans[count++] = start | ((x - start) << 10);
            }
        }
    }
    caption_row_offset[LV_CAPTION_HEIGHT] = (uint16_t)count;
    caption_spans_ok = 1;
}
const uint32_t *render_media_caption_texture(const Scene *s) {
    if (!s || !s->subtitle || !*s->subtitle)
        return NULL;
    const CaptionLayout *l = caption_layout(s->subtitle);
    unsigned page = caption_page(s, l);
    if (caption_raster_valid && caption_raster_page == page)
        return caption_raster;
    memset(caption_raster, 0, sizeof caption_raster);
    Surface d = {caption_raster, LV_WIDTH};
    unsigned end = page * 2 + 2;
    if (end > l->total)
        end = l->total;
    for (unsigned i = page * 2; i < end; i++) {
        int x = (LV_WIDTH - (int)l->width[i] * 33 / 2) / 2,
            y = LV_CAPTION_HEIGHT - 4 - 33 * (int)(end - i);
        caption_text(d, x - 1, y - 1, l->lines[i], RGB(0, 0, 0));
        caption_text(d, x + 1, y + 1, l->lines[i], RGB(0, 0, 0));
        caption_text(d, x + 2, y + 2, l->lines[i], RGB(0, 0, 0));
        caption_text(d, x, y, l->lines[i], paper);
    }
    caption_raster_page = page;
    caption_raster_valid = 1;
    caption_spans_ready = 0;
    return caption_raster;
}
const uint32_t *render_hub_notice_texture(const char *notice) {
    /* Match render_hub_overlays' two-line notice at y=494 exactly.
       The same bounded 80px scratch is reused; invalidate the page. */
    caption_raster_valid = 0;
    memset(caption_raster, 0, sizeof caption_raster);
    if (notice && *notice) {
        Surface d = {caption_raster, LV_WIDTH};
        text(d, 160, 494 - CAPTION_TOP, notice, orange, 1, 55, 2);
    }
    return caption_raster;
}
void render_media_caption(uint32_t *fb, int stride, const Scene *s) {
    if (!fb || stride < LV_WIDTH)
        return;
    if (!render_media_caption_texture(s))
        return;
    if (!caption_spans_ready)
        caption_build_spans();
    for (unsigned y = 0; y < LV_CAPTION_HEIGHT; y++) {
        const Pixel *row = caption_raster + y * LV_WIDTH;
        Pixel *dst = fb + (size_t)(y + CAPTION_TOP) * stride;
        if (caption_spans_ok) {
            for (unsigned i = caption_row_offset[y]; i < caption_row_offset[y + 1]; i++) {
                unsigned x = caption_spans[i] & 1023u, len = caption_spans[i] >> 10;
                for (unsigned j = 0; j < len; j++)
                    dst[x + j] = row[x + j];
            }
        } else {
            /* A pathological future font/page can exceed span capacity.
               Preserve every pixel without allocating or overrunning. */
            for (unsigned x = 0; x < LV_WIDTH; x++)
                if (row[x])
                    dst[x] = row[x];
        }
    }
}
void render_language_select(uint32_t *fb, int stride, int selected, int available) {
    if (!fb || stride < LV_WIDTH)
        return;
    Surface d = {fb, stride};
    box(d, 0, 0, LV_WIDTH, LV_HEIGHT, RGB(4, 8, 17));
    box(d, 80, 70, 800, 2, RGB(101, 90, 173));
    text(d, 100, 92, "SELECT SUBTITLE LANGUAGE", paper, 2, 34, 1);
    text(d, 100, 141, "ЯПОНСКАЯ ОЗВУЧКА / ORIGINAL JAPANESE AUDIO", dim, 1, 66, 1);
    static const char *labels[] = {"ENGLISH", "РУССКИЕ СУБТИТРЫ", "ORIGINAL / БЕЗ СУБТИТРОВ"};
    for (int i = 0; i < 3; i++) {
        int y = 186 + i * 79;
        if (i == selected) {
            box(d, 100, y, 760, 62, RGB(25, 31, 61));
            box(d, 100, y, 3, 62, cyan);
        }
        box(d, 100, y, 760, 1, RGB(101, 90, 173));
        box(d, 100, y + 61, 760, 1, RGB(101, 90, 173));
        text(d, 124, y + 9, labels[i], i == selected ? cyan : paper, 2, 32, 1);
    }
    text(d, 100, 438,
         available > 0 ? "UP/DOWN SELECT  X CONTINUE  /  TAP TO SELECT"
                       : "SUBTITLE PACK NOT FOUND: subtitles.lvs",
         available > 0 ? dim : orange, 1, 70, 1);
    box(d, 100, 470, 760, 45, RGB(25, 31, 61));
    box(d, 100, 470, 760, 1, cyan);
    text(d, 275, 480, "X  CONNECT / ПРОДОЛЖИТЬ", paper, 1, 40, 1);
}
int render_language_hit(int x, int y) {
    if (x < 100 || x >= 860)
        return -1;
    for (int i = 0; i < 3; i++)
        if (y >= 186 + i * 79 && y < 248 + i * 79)
            return i;
    if (y >= 470 && y < 515)
        return 3;
    return -1;
}

static void captions(Surface d, const Scene *s) {
    enum { ROWS = 6, COLS = 38, MAX_LINES = 40 };
    char lines[MAX_LINES][COLS * 4 + 1];
    unsigned total = 0;
    const unsigned char *p = (const unsigned char *)s->subtitle;
    if (!p)
        return;
    while (*p && total < MAX_LINES) {
        while (*p == ' ')
            ++p;
        if (!*p)
            break;
        const unsigned char *from = p, *space = NULL;
        int n = 0;
        while (*p && *p != '\n' && n < COLS) {
            if (*p == ' ')
                space = p;
            codepoint(&p);
            ++n;
        }
        if (n == COLS && *p && *p != ' ' && *p != '\n' && space && space > from)
            p = space;
        memcpy(lines[total], from, (size_t)(p - from));
        lines[total++][p - from] = '\0';
        if (*p == '\n')
            ++p;
    }
    const unsigned page_count = (total + ROWS - 1u) / ROWS;
    if (!page_count)
        return;
    const float t = (s->cue_progress >= 0 && s->cue_progress < 1) ? s->cue_progress : 0;
    const unsigned page = (unsigned)(page_count * t);
    for (unsigned i = page * ROWS; i < total && i < (page + 1) * ROWS; ++i)
        text(d, 465, 222 + 22 * (int)(i - page * ROWS), lines[i], paper, 1, COLS, 1);
    if (page_count > 1) {
        char page_label[24];
        snprintf(page_label, sizeof page_label, "%u/%u", page + 1, page_count);
        text(d, 839, 354, page_label, dim, 1, 6, 1);
    }
}
static void playback(Surface d, const Scene *s) {
    char num[32];
    const float progress = (s->progress >= 0 && s->progress <= 1) ? s->progress : 0.0f;
    box(d, 26, 100, 908, 351, RGB(18, 32, 44));
    box(d, 26, 100, 3, 351, RGB(69, 139, 166));
    text(d, 49, 118, s->title, paper, 2, 38, 1);
    box(d, 49, 165, 384, 216, RGB(9, 20, 29));
    box(d, 449, 165, 462, 216, RGB(9, 20, 29));
    for (int y = 185; y <= 361; y += 22)
        box(d, 69, y, 343, 1, RGB(20, 42, 55));
    for (int x = 69; x <= 412; x += 28)
        box(d, x, 185, 1, 177, RGB(20, 42, 55));
    for (int i = 0; !s->archive && i < 82; ++i) {
        float t = (float)i * 0.23f;
        int amp = s->paused ? 5 : 17;
        int h = (int)(amp * sinf(t + progress * 19.0f) * cosf(t * 0.39f));
        box(d, 76 + i * 4, 272 - (h > 0 ? h : 0), 2, h > 0 ? h + 1 : 1 - h, RGB(74, 137, 154));
    }
    if (s->archive)
        text(d, 69, 257, s->lang ? "ЛОКАЛЬНОЕ МЕДИА" : "LOCAL MEDIA", dim, 1, 30, 1);
    text(d, 465, 178, s->kind, cyan, 1, 38, 1);
    box(d, 465, 208, 430, 1, RGB(53, 77, 93));
    if (s->archive)
        captions(d, s);
    else
        text(d, 465, 222, s->subtitle, paper, 1, 38, 6);
    snprintf(num, sizeof num, "%03d%%", (int)(100.0f * progress + 0.5f));
    box(d, 49, 397, 862, 4, RGB(51, 76, 92));
    box(d, 49, 397, (int)(862.0f * progress), 4, cyan);
    text(d, 860, 409, num, paper, 1, 4, 1);
    text(d, 49, 409,
         s->lang ? (s->paused    ? "ПАУЗА"
                    : s->archive ? "ВОСПРОИЗВЕДЕНИЕ"
                                 : "ТЕКСТОВАЯ ЗАПИСЬ")
                 : (s->paused    ? "PAUSED"
                    : s->archive ? "PLAYING LOCAL RECORD"
                                 : "TIMED TRANSCRIPT"),
         dim, 1, 38, 1);
}
static void jump_overlay(Surface d, const Scene *s) {
    char value[12];
    snprintf(value, sizeof value, "%02d", s->jump_floor);
    box(d, LV_JUMP_X, LV_JUMP_Y, LV_JUMP_W, LV_JUMP_H, RGB(9, 19, 28));
    box(d, 151, 171, 363, 2, cyan);
    box(d, 151, 363, 363, 2, RGB(47, 72, 89));
    text(d, 170, 187, s->lang ? "ПЕРЕХОД К УРОВНЮ" : "JUMP TO FLOOR", cyan, 1, 29, 1);
    text(d, 308, 235, value, paper, 2, 2, 1);
    line(d, 326, 227, 332, 221, cyan);
    line(d, 332, 221, 338, 227, cyan);
    line(d, 326, 286, 332, 292, cyan);
    line(d, 332, 292, 338, 286, cyan);
    text(d, 170, 324, s->lang ? "O ПОДТВЕРДИТЬ    X ОТМЕНА" : "O CONFIRM       X CANCEL", paper, 1,
         29, 1);
}
static void menu_overlay(Surface d, const Scene *s) {
    const char *items[] = {s->lang ? "ПРОДОЛЖИТЬ" : "CONTINUE",
                           s->lang ? "ЯЗЫК: RU" : "LANGUAGE: EN",
                           s->front_enabled ? (s->lang ? "ПЕРЕДНЯЯ: ВКЛ" : "FRONT TOUCH: ON")
                                            : (s->lang ? "ПЕРЕДНЯЯ: ВЫКЛ" : "FRONT TOUCH: OFF"),
                           s->rear_enabled ? (s->lang ? "ЗАДНЯЯ: ВКЛ" : "REAR TOUCH: ON")
                                           : (s->lang ? "ЗАДНЯЯ: ВЫКЛ" : "REAR TOUCH: OFF"),
                           s->lang ? "К АРХИВУ" : "BACK TO HUB",
                           s->lang ? "СМЕНИТЬ САЙТ" : "CHANGE SITE"};
    const char *system[] = {s->lang ? "ЗАГРУЗИТЬ" : "LOAD",
                            s->lang ? "ОБ ИГРЕ" : "ABOUT",
                            s->lang ? "СМЕНИТЬ САЙТ" : "CHANGE SITE",
                            s->lang ? "СОХРАНИТЬ" : "SAVE",
                            s->lang ? "ВЫХОД" : "EXIT",
                            s->lang ? "НАСТРОЙКИ VITA" : "VITA SETTINGS"};
    const char *settings[] = {items[0], items[1], items[2], items[3],
                              s->subtitle_mode == 2   ? "SUBTITLES: OFF"
                              : s->subtitle_mode == 1 ? "SUBTITLES: RU"
                                                      : "SUBTITLES: EN"};
    const char **labels = s->menu == 2 ? system : s->menu == 3 ? settings : items;
    int rows = s->menu == 3 ? 5 : s->archive ? 6 : 5;
    box(d, 250, 103, 460, 344, RGB(9, 19, 28));
    box(d, 250, 103, 460, 2, cyan);
    box(d, 250, 445, 460, 2, RGB(47, 72, 89));
    text(d, 274, 124,
         s->menu == 2   ? "SYSTEM"
         : s->menu == 3 ? "VITA SETTINGS"
                        : "QA MENU",
         cyan, 1, 26, 1);
    for (int i = 0; i < rows; ++i) {
        int y = 164 + i * (s->archive ? 36 : 42);
        if (i == s->menu_pos) {
            box(d, 273, y, 414, 35, RGB(32, 58, 73));
            box(d, 273, y, 3, 35, cyan);
        }
        text(d, 290, y + 7, labels[i], paper, 1, 34, 1);
    }
    text(d, 274, 401, s->lang ? "O ВЫБРАТЬ      X ЗАКРЫТЬ" : "O SELECT       X CLOSE", dim, 1, 34,
         1);
}
static void change_confirmation(Surface d, const Scene *s) {
    box(d, 243, 151, 474, 219, RGB(11, 22, 32));
    box(d, 243, 151, 474, 2, cyan);
    const char *question = s->change_prompt == 2   ? (s->lang ? "ЗАГРУЗИТЬ?" : "LOAD?")
                           : s->change_prompt == 3 ? (s->lang ? "СОХРАНИТЬ?" : "SAVE?")
                                                   : (s->lang ? "СМЕНИТЬ САЙТ?" : "CHANGE SITE?");
    int left_yes = s->menu == 2;
    text(d, 268, 177, question, paper, 1, 34, 1);
    box(d, (s->prompt_yes == left_yes) ? 268 : 468, 234, 179, 45, RGB(38, 61, 76));
    text(d, 285, 247, left_yes ? (s->lang ? "ДА" : "YES") : (s->lang ? "НЕТ" : "NO"), paper, 1, 10,
         1);
    text(d, 486, 247, left_yes ? (s->lang ? "НЕТ" : "NO") : (s->lang ? "ДА" : "YES"), paper, 1, 10,
         1);
    text(d, 268, 310, s->lang ? "O ВЫБРАТЬ   X ОТМЕНА" : "O CONFIRM   X CANCEL", dim, 1, 34, 1);
}
void render_perf_overlay(uint32_t *fb, int stride, const char *status) {
    if (!fb || stride < LV_WIDTH || !status)
        return;
    Surface d = {fb, stride};
    text(d, 12, 4, status, cyan, 1, 84, 2);
}
void render_readable_label(uint32_t *fb, int stride, const char *label) {
    if (!fb || stride < LV_WIDTH || !label)
        return;
    Surface d = {fb, stride};
    int width = (int)strlen(label) * 22 + 20;
    if (width > LV_WIDTH - 40)
        width = LV_WIDTH - 40;
    box(d, (LV_WIDTH - width) / 2, LV_HEIGHT - 54, width, 50, RGB(10, 21, 31));
    text(d, (LV_WIDTH - width) / 2 + 10, LV_HEIGHT - 52, label, paper, 2, 40, 1);
}

void render_node_labels(uint32_t *fb, int stride, const char *name, const char *title,
                        const char *const *words, int show) {
    Surface d = {fb, stride};
    box(d, 12, LV_HEIGHT - 104, LV_WIDTH - 24, 92, RGB(9, 19, 28));
    text(d, 24, LV_HEIGHT - 100, name ? name : "", cyan, 2, 40, 1);
    text(d, 24, LV_HEIGHT - 55, title ? title : "", paper, 1, 80, 1);
    if (show && words) {
        text(d, 24, LV_HEIGHT - 32, words[0] ? words[0] : "", dim, 1, 24, 1);
        text(d, 330, LV_HEIGHT - 32, words[1] ? words[1] : "", dim, 1, 24, 1);
        text(d, 636, LV_HEIGHT - 32, words[2] ? words[2] : "", dim, 1, 24, 1);
    }
}

void render_startup_paths(uint32_t *fb, int stride, const char *const *lines, unsigned n,
                          const char *detail) {
    if (!fb || stride < LV_WIDTH)
        return;
    Surface d = {fb, stride};
    box(d, 0, 0, LV_WIDTH, LV_HEIGHT, RGB(9, 17, 25));
    text(d, 20, 16, "PRIVATE ARCHIVE PATH CHECK 00.33", cyan, 1, 78, 1);
    text(d, 20, 44, "ROOT: ux0:data/lvportlab   FILE: site.bin", paper, 1, 78, 1);
    text(d, 20, 72, "D=DIR STAT F=FILE STAT N=NATIVE OPEN R=BYTES C=STDIO ERR", dim, 1, 78, 1);
    for (unsigned i = 0; i < n && i < 6; i++)
        text(d, 20, 108 + (int)i * 48, lines[i], paper, 1, 78, 2);
    text(d, 20, 416, detail, orange, 1, 78, 2);
    text(d, 20, 488, "Send a photo of this screen. START+SELECT exits.", cyan, 1, 78, 1);
}

/* Two small immutable native-resolution textures (EN/RU). One alpha
   composite on CPU fallback or one cached native GPU batch, never a
   full-screen redraw/upload. The angled badge leaves the original HUD
   anchors intact. The same bounds govern hit testing. */
#define JUMP_BEVEL 8
static uint32_t jump_button_pixels[2][LV_JUMP_BUTTON_H * LV_JUMP_BUTTON_W];
static int jump_button_ready[2];
int render_jump_button_visible(const Scene *s) {
    return s && s->jump_button && !s->playing && !s->menu && !s->jump && !s->wordlink &&
           !s->change_prompt;
}
void render_jump_button_rect(int *x, int *y) {
    const int right =
        render_fullscreen() ? LV_WIDTH : render_viewport_left() + render_viewport_width();
    if (x)
        *x = right - LV_JUMP_BUTTON_W - 14;
    /* Leave the original two-line notice band at y=494 free. */
    if (y)
        *y = LV_HEIGHT - LV_JUMP_BUTTON_H - 52;
}
static int jump_button_shape(int x, int y) {
    return (unsigned)x < LV_JUMP_BUTTON_W && (unsigned)y < LV_JUMP_BUTTON_H &&
           x + y >= JUMP_BEVEL &&
           (LV_JUMP_BUTTON_W - 1 - x) + (LV_JUMP_BUTTON_H - 1 - y) >= JUMP_BEVEL;
}
int render_jump_button_hit(const Scene *s, int x, int y) {
    if (!render_jump_button_visible(s))
        return 0;
    int bx, by;
    render_jump_button_rect(&bx, &by);
    return jump_button_shape(x - bx, y - by);
}
const uint32_t *render_jump_button_texture(const Scene *s) {
    if (!render_jump_button_visible(s))
        return NULL;
    const int ru = s->lang && s->subtitle_mode != 2;
    uint32_t *pixels = jump_button_pixels[ru];
    if (jump_button_ready[ru])
        return pixels;
    for (int y = 0; y < LV_JUMP_BUTTON_H; y++)
        for (int x = 0; x < LV_JUMP_BUTTON_W; x++)
            if (jump_button_shape(x, y)) {
                const int rim = !jump_button_shape(x - 1, y) || !jump_button_shape(x + 1, y) ||
                                !jump_button_shape(x, y - 1) || !jump_button_shape(x, y + 1);
                pixels[y * LV_JUMP_BUTTON_W + x] = rim ? RGB(104, 210, 226) : 0xc61c140au;
            }
    /* Two small chevrons, like the vertical ring markers. */
    for (int i = 0; i < 6; i++) {
        pixels[(11 + i) * LV_JUMP_BUTTON_W + 21 - i] = cyan;
        pixels[(11 + i) * LV_JUMP_BUTTON_W + 21 + i] = cyan;
        pixels[(32 - i) * LV_JUMP_BUTTON_W + 21 - i] = cyan;
        pixels[(32 - i) * LV_JUMP_BUTTON_W + 21 + i] = cyan;
    }
    const unsigned char *p = (const unsigned char *)(ru ? "Перейти на этаж" : "Jump to Floor");
    unsigned count = 0;
    for (const unsigned char *q = p; *q;) {
        (void)codepoint(&q);
        count++;
    }
    int left = 37 + (LV_JUMP_BUTTON_W - 37 - 10 - (int)count * 11) / 2;
    for (unsigned i = 0; *p; i++) {
        unsigned glyph = glyph_index(codepoint(&p));
        for (int y = 0; y < 20; y++)
            for (int x = 0; x < 11; x++)
                if (glyph_rows[glyph][y] & (1u << x))
                    pixels[(12 + y) * LV_JUMP_BUTTON_W + left + (int)i * 11 + x] = paper;
    }
    jump_button_ready[ru] = 1;
    return pixels;
}
void render_jump_button(uint32_t *fb, int stride, const Scene *s) {
    if (!fb || stride < LV_WIDTH)
        return;
    const uint32_t *src = render_jump_button_texture(s);
    if (!src)
        return;
    int bx, by;
    render_jump_button_rect(&bx, &by);
    for (int y = 0; y < LV_JUMP_BUTTON_H; y++)
        for (int x = 0; x < LV_JUMP_BUTTON_W; x++) {
            uint32_t v = src[y * LV_JUMP_BUTTON_W + x];
            unsigned a = v >> 24;
            if (!a)
                continue;
            uint32_t *d = fb + (size_t)(by + y) * stride + bx + x;
            if (a == 255) {
                *d = v;
                continue;
            }
            unsigned b = 255 - a;
            *d = RGB(((v & 255) * a + (*d & 255) * b + 127) / 255,
                     (((v >> 8) & 255) * a + ((*d >> 8) & 255) * b + 127) / 255,
                     (((v >> 16) & 255) * a + ((*d >> 16) & 255) * b + 127) / 255);
        }
}
void render(uint32_t *abgr, int stride, const Scene *s) {
    if (!abgr || stride < LV_WIDTH || !s)
        return;
    Surface d = {abgr, stride};
    for (int y = 0; y < LV_HEIGHT; ++y) {
        int n = (y >> 4) + (y % 4 == 0);
        box(d, 0, y, LV_WIDTH, 1, RGB(9 + n / 6, 17 + n / 4, 25 + n / 3));
    }
    box(d, 26, 26, 908, 1, RGB(54, 87, 103));
    box(d, 26, 26, 43, 2, cyan);
    text(d, 26, 38, s->archive ? "PRIVATE CATALOG TEST" : "PORT LAB / MEDIA TEST", paper, 2, 22, 1);
    text(d, 788, 53, s->lang ? "ОФЛАЙН / RU" : "OFFLINE / EN", cyan, 1, 14, 1);
    if (s->playing)
        playback(d, s);
    else {
        warp(d, s);
        nav_panel(d, s);
        if (s->jump)
            jump_overlay(d, s);
    }
    if (s->wordlink) {
        box(d, 151, 159, 363, 225, RGB(9, 19, 28));
        box(d, 151, 159, 363, 2, cyan);
        text(d, 170, 174, s->lang ? "СВЯЗАННЫЕ ЗАПИСИ" : "LINKED RECORDS", cyan, 1, 29, 1);
        for (int i = 0; i < 3; ++i) {
            int y = 208 + i * 38;
            if (i == s->word_pos)
                box(d, 169, y, 326, 33, RGB(32, 58, 73));
            text(d, 182, y + 6, s->choices[i] ? s->choices[i] : "-", paper, 1, 27, 1);
        }
        text(d, 170, 339, s->lang ? "O ПЕРЕЙТИ     X ЗАКРЫТЬ" : "O FOLLOW      X CLOSE", dim, 1, 28,
             1);
    }
    if (s->menu)
        menu_overlay(d, s);
    if (s->change_prompt)
        change_confirmation(d, s);
    footer(d, s);
    render_jump_button(abgr, stride, s);
}

void render_hub_overlays(uint32_t *fb, int stride, const Scene *s) {
    if (!fb || stride < LV_WIDTH || !s)
        return;
    Surface d = {fb, stride};
    if (s->jump)
        jump_overlay(d, s);
    if (s->wordlink) {
        box(d, 151, 159, 363, 225, RGB(9, 19, 28));
        text(d, 170, 174, s->lang ? "СВЯЗАННЫЕ ЗАПИСИ" : "LINKED RECORDS", cyan, 1, 29, 1);
        for (int i = 0; i < 3; i++) {
            int y = 208 + i * 38;
            if (i == s->word_pos)
                box(d, 169, y, 326, 33, RGB(32, 58, 73));
            text(d, 182, y + 6, s->choices[i] ? s->choices[i] : "-", paper, 1, 27, 1);
        }
    }
    if (s->menu)
        menu_overlay(d, s);
    if (s->change_prompt)
        change_confirmation(d, s);
    if (s->notice && (!s->menu || s->menu == 2))
        text(d, 160, 494, s->notice, orange, 1, 55, 2);
    render_jump_button(fb, stride, s);
}
int render_hit_slot(const Scene *s, int x, int y) {
    if (render_jump_button_hit(s, x, y))
        return -1;
    if (s && s->native_hub)
        return hub_hit_slot(s, x, y);
    if (!s || s->playing || s->jump || s->menu || s->wordlink || (unsigned)x >= 636 ||
        (unsigned)y >= 476 || y < 80)
        return -1;
    float depth = -100.0f;
    int slot = -1;
    for (int i = 0; i < s->count; ++i) {
        const RenderNode *n = s->nodes + i;
        if (n->floor != s->floor)
            continue;
        Point p = project(turn * (float)(n->slot % 8) / 8.0f - s->yaw, 0, s->tilt,
                          s->archive ? n->slot / 8 : -1);
        int dx = x - (int)p.x, dy = y - (int)p.y;
        int r = 12 + (int)((p.z + 2.3f) * 1.7f);
        if (dx * dx + dy * dy <= r * r && p.z > depth) {
            depth = p.z;
            slot = n->status > 0 ? n->slot : -1;
        }
    }
    return slot;
}
