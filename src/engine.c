#include "engine.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t mix(uint32_t h, unsigned c) {
    return (h ^ c) * UINT32_C(16777619);
}
static int number(const char *s, int min, int max, int *out) {
    unsigned v = 0;
    if (!*s)
        return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > (unsigned)max / 10 + 1)
            return 0;
        v = v * 10 + (unsigned)(*s - '0');
    }
    if (v < (unsigned)min || v > (unsigned)max)
        return 0;
    *out = (int)v;
    return 1;
}
static int tok(const char *s, int kind) {
    size_t i, n = strlen(s);
    if (!n || n > (kind ? 12 : 20) || !strcmp(s, "-"))
        return 0;
    for (i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') ||
              (!kind && ((s[i] >= '0' && s[i] <= '9') || s[i] == '_' || s[i] == '-'))))
            return 0;
    return 1;
}
static int plain(const char *s, size_t max) {
    size_t n = strlen(s), i = 0;
    if (!n || n > max)
        return 0;
    while (i < n) {
        unsigned c = (unsigned char)s[i++];
        if (c < 32 || c == 127)
            return 0;
        if (c < 128)
            continue;
        unsigned cp;
        int k;
        if (c >= 194 && c < 224) {
            cp = c & 31;
            k = 1;
        } else if (c >= 224 && c <= 239) {
            cp = c & 15;
            k = 2;
        } else if (c >= 240 && c <= 244) {
            cp = c & 7;
            k = 3;
        } else
            return 0;
        int z = k;
        while (z--) {
            if (i >= n || ((unsigned char)s[i] & 192) != 128)
                return 0;
            cp = cp * 64 + ((unsigned char)s[i++] & 63);
        }
        if ((k == 2 && cp < 2048) || (k == 3 && cp < 65536) || (cp >= 55296 && cp <= 57343) ||
            cp > 1114111)
            return 0;
    }
    return 1;
}
static int id(const Catalog *c, const char *s) {
    for (int i = 0; i < c->n; i++)
        if (!strcmp(c->nodes[i].id, s))
            return i;
    return -1;
}
static int row(Catalog *c, char *line, int header) {
    if (header)
        return !strcmp(line, "LVCONTENT1");
    char *p[8] = {line};
    int n = 1;
    for (char *t = line; *t; t++)
        if (*t == '\t') {
            *t = 0;
            if (n == 8)
                return 0;
            p[n++] = t + 1;
        }
    if (!strcmp(p[0], "N") && n == 8 && c->n < MAX_NODES) {
        Node *v = c->nodes + c->n;
        if (!tok(p[1], 0) || id(c, p[1]) >= 0 || !number(p[2], 1, 22, &v->floor) ||
            !number(p[3], 0, 7, &v->slot) || !number(p[4], 1, 3600000, &v->duration) ||
            (strcmp(p[5], "-") && !tok(p[5], 0)) || !tok(p[6], 1) || !plain(p[7], 48))
            return 0;
        for (int i = 0; i < c->n; i++)
            if (c->nodes[i].floor == v->floor && c->nodes[i].slot == v->slot)
                return 0;
        strcpy(v->id, p[1]);
        strcpy(v->req, p[5]);
        strcpy(v->kind, p[6]);
        strcpy(v->title, p[7]);
        c->n++;
        return 1;
    }
    if (!strcmp(p[0], "C") && n == 6 && c->c < MAX_CUES) {
        Cue *q = c->cues + c->c;
        q->node = id(c, p[1]);
        q->lang = !strcmp(p[2], "ru");
        if (q->node < 0 || (!q->lang && strcmp(p[2], "en")) || !plain(p[5], 768) ||
            !number(p[3], 0, 3600000, &q->start) ||
            !number(p[4], 1, c->nodes[q->node].duration, &q->end) || q->start >= q->end)
            return 0;
        for (int i = 0; i < c->c; i++) {
            Cue *b = c->cues + i;
            if (b->node == q->node && b->lang == q->lang && b->start < q->end && q->start < b->end)
                return 0;
        }
        strcpy(q->text, p[5]);
        c->c++;
        return 1;
    }
    return 0;
}
int catalog_load(Catalog *c, const char *path) {
    memset(c, 0, sizeof *c);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    unsigned h = 2166136261u;
    int n = 0, rows = 0, b, ok = 1;
    char line[1024];
    while ((b = fgetc(f)) != EOF) {
        h = mix(h, (unsigned)b);
        if (b == '\n') {
            if (n && line[n - 1] == '\r')
                n--;
            line[n] = '\0';
            if (!row(c, line, rows++ == 0)) {
                ok = 0;
                break;
            }
            n = 0;
        } else if (n == 1023 || !b) {
            ok = 0;
            break;
        } else
            line[n++] = (char)b;
    }
    if (n && ok) {
        line[n] = 0;
        ok = row(c, line, rows++ == 0);
    }
    if (ferror(f))
        ok = 0;
    fclose(f);
    if (ok)
        for (int i = 0; i < c->n; i++) {
            Node *v = c->nodes + i;
            v->parent = id(c, v->req);
            if (v->parent < 0 && strcmp(v->req, "-"))
                ok = 0;
        }
    if (ok)
        for (int i = 0; i < c->n; i++) {
            int j = i, k = 0;
            while (j >= 0 && k++ <= c->n)
                j = c->nodes[j].parent;
            if (j >= 0)
                ok = 0;
        }
    if (!ok || !c->n) {
        memset(c, 0, sizeof *c);
        return 0;
    }
    c->fingerprint = h;
    return 1;
}
int open_node(const Catalog *c, const Game *g, int i) {
    int r = c->nodes[i].parent;
    return r < 0 || ((g->seen >> r) & 1u);
}
void game_key(const Catalog *c, Game *g, enum Key k) {
    if (!c->n)
        return;
    if (k == K_TRI) {
        g->lang ^= 1;
        g->dirty = 1;
        return;
    }
    if (g->playing) {
        if (k == K_X)
            g->paused ^= 1;
        if (k == K_O) {
            g->playing = g->paused = g->ms = 0;
        }
        return;
    }
    int old = g->selected;
    const Node *v = c->nodes + old;
    if (k == K_X) {
        if (open_node(c, g, old)) {
            g->playing = 1;
            g->ms = g->paused = 0;
        }
        return;
    }
    if (k == K_LEFT || k == K_RIGHT) {
        int best = 9;
        for (int i = 0; i < c->n; i++) {
            const Node *u = c->nodes + i;
            int delta = ((k == K_RIGHT ? u->slot - v->slot : v->slot - u->slot) + 8) % 8;
            if (u->floor == v->floor && delta && delta < best) {
                best = delta;
                g->selected = i;
            }
        }
    } else if (k == K_UP || k == K_DOWN) {
        int best = 999;
        for (int i = 0; i < c->n; i++) {
            const Node *u = c->nodes + i;
            int f = (u->floor - v->floor) * (k == K_UP ? 1 : -1);
            int d = abs(u->slot - v->slot);
            if (d > 4)
                d = 8 - d;
            if (f > 0 && f * 16 + d < best) {
                g->selected = i;
                best = f * 16 + d;
            }
        }
    }
    if (old != g->selected)
        g->dirty = 1;
}
void game_step(const Catalog *c, Game *g, int dt) {
    if (!c->n || !g->playing || g->paused || dt < 0)
        return;
    int left = c->nodes[g->selected].duration - g->ms;
    if (dt >= left) {
        g->seen |= UINT64_C(1) << g->selected;
        g->dirty = 1;
        g->ms = 0;
        g->playing = g->paused = 0;
    } else
        g->ms += dt;
}
const char *game_caption(const Catalog *c, const Game *g) {
    if (g->playing)
        for (int j = 0; j < c->c; j++) {
            const Cue *q = c->cues + j;
            if (q->node == g->selected && q->lang == g->lang && g->ms >= q->start && g->ms < q->end)
                return q->text;
        }
    return "";
}
static uint32_t get32(const unsigned char *p) {
    uint32_t x = 0;
    for (int i = 3; i >= 0; i--)
        x = x * 256u + p[i];
    return x;
}
static void put32(unsigned char *p, uint32_t x) {
    for (int i = 0; i < 4; i++) {
        p[i] = (unsigned char)x;
        x >>= 8;
    }
}
static uint32_t sum(const unsigned char *p, int n) {
    uint32_t h = 2166136261u;
    while (n--)
        h = mix(h, *p++);
    return h;
}
static int save_path(char *p, size_t n, const char *d, int i, uint32_t corpus) {
    int k = snprintf(p, n, "%s/state-%08lx-%d.bin", d, (unsigned long)corpus, i);
    return k > 0 && (size_t)k < n;
}
static int read_slot(const Catalog *c, Game *g, const char *d, int slot) {
    unsigned char b[28];
    char path[512];
    if (!save_path(path, sizeof path, d, slot, c->fingerprint))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fread(b, 1, sizeof b, f) == sizeof b && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!ok || memcmp(b, "LVS1", 4) || get32(b + 4) != c->fingerprint ||
        get32(b + 24) != sum(b, 24) || b[12] >= c->n || b[13] > 1)
        return 0;
    memset(g, 0, sizeof *g);
    g->gen = get32(b + 8);
    g->selected = b[12];
    g->lang = b[13];
    g->seen = (uint64_t)get32(b + 16) | ((uint64_t)get32(b + 20) << 32);
    return 1;
}
int save_load(const Catalog *c, Game *g, const char *d) {
    Game a, b;
    int x = read_slot(c, &a, d, 0), y = read_slot(c, &b, d, 1);
    if (!x && !y) {
        memset(g, 0, sizeof *g);
        g->lang = 1;
        return 0;
    }
    *g = (!x || (y && (int32_t)(b.gen - a.gen) > 0)) ? b : a;
    return 1;
}
int save_write(const Catalog *c, Game *g, const char *d) {
    uint32_t gen = g->gen + 1u;
    unsigned char b[28] = {0};
    char path[512];
    if (!save_path(path, sizeof path, d, (int)(gen & 1), c->fingerprint))
        return 0;
    memcpy(b, "LVS1", 4);
    put32(b + 4, c->fingerprint);
    put32(b + 8, gen);
    b[12] = (unsigned char)g->selected;
    b[13] = (unsigned char)g->lang;
    put32(b + 16, (uint32_t)g->seen);
    put32(b + 20, (uint32_t)(g->seen >> 32));
    put32(b + 24, sum(b, 24));
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    int ok = fwrite(b, 1, sizeof b, f) == sizeof b;
    if (fclose(f))
        ok = 0;
    if (ok) {
        g->gen = gen;
        g->dirty = 0;
    }
    return ok;
}
