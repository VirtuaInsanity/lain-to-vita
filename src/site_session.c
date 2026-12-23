#include "site_session.h"
#include "voice_name.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

enum {
    OLD_SIZE = 115,
    REC_SIZE = 124,
    NATIVE_SIZE = 126,
    PROGRESS_AT = 12,
    CURSOR_AT = 106,
    SITE_AT = 110,
    OLD_CHECKSUM_AT = 111,
    NAME_AT = 111,
    CHECKSUM_AT = 120,
    SEGMENT_AT = 120,
    NATIVE_CHECKSUM_AT = 122
};
#define PATH_CAP 512
#define FNV_OFFSET UINT32_C(2166136261)

static uint32_t hash(uint32_t v, const void *data, size_t n) {
    const uint8_t *p = data;
    while (n--)
        v = (v ^ *p++) * UINT32_C(16777619);
    return v;
}
static void put32(uint8_t *p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t get32(const uint8_t *p) {
    uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
        v |= (uint32_t)p[i] << (8 * i);
    return v;
}
static uint32_t key_for(const SiteCatalog *c) {
    if (!c || c->count != SITE_COUNT)
        return 0;
    uint32_t v = FNV_OFFSET;
    for (unsigned i = 0; i < c->count; ++i) {
        const SiteNode *n = &c->nodes[i];
        uint8_t state[] = {n->type,    n->upgrade,           n->final_views,
                           n->trigger, (uint8_t)n->requires, (uint8_t)(n->requires >> 8)};
        v = hash(v, n->id, 5);
        v = hash(v, state, sizeof state);
    }
    return v ? v : 1;
}
static int path_join(char *out, const char *base, const char *suffix) {
    if (!base || !*base)
        return 0;
    int len = snprintf(out, PATH_CAP, "%s%s", base, suffix);
    return len > 0 && len < PATH_CAP;
}
static int progress_valid(const SiteProgress *p) {
    return p->upgrade <= 7 && p->gates <= 4 && p->polytan <= 63 && !(p->viewed[89] & 0xf0);
}
static int valid(const SiteSession *s) {
    if (!s || s->name_len > 8)
        return 0;
    for (unsigned i = 0; i < s->name_len; i++) {
        unsigned base, mark;
        if (!voice_cell_decode(s->name[i], &base, &mark))
            return 0;
    }
    if (s->native_nav) {
        for (unsigned site = 0; site < 2; site++) {
            if (s->segment[site] >= 8)
                return 0;
            unsigned delta = (unsigned)(s->cursor[site].pos % 8 + 8 - s->segment[site]) % 8;
            if (delta != 0 && delta != 3 && delta != 4 && delta != 7)
                return 0;
        }
    }
    return s->catalog_key && s->active_site < 2 && s->cursor[0].floor < 23 &&
           s->cursor[1].floor < 14 && s->cursor[0].pos < 24 && s->cursor[1].pos < 24 &&
           progress_valid(&s->progress) && (s->active_site == 0 || s->progress.gates == 4);
}
void site_session_init(SiteSession *s, const SiteCatalog *c) {
    memset(s, 0, sizeof *s);
    s->catalog_key = key_for(c);
    for (unsigned i = 0; i < 2; ++i) {
        const SiteNode *n = site_start(c, i);
        if (n) {
            s->cursor[i] = (SiteCursor){n->floor, n->pos};
            s->segment[i] = n->pos % 8;
        }
    }
}
/* Return 1 for a valid matching slot, 0 for absent, and -1 for unusable. */
static int read_slot(const char *path, uint32_t key, SiteSession *out, uint32_t *seq) {
    uint8_t r[NATIVE_SIZE];
    FILE *f = fopen(path, "rb");
    if (!f)
        return errno == ENOENT ? 0 : -1;
    size_t used = fread(r, 1, sizeof r, f);
    int ok = fgetc(f) == EOF && !ferror(f);
    if (fclose(f))
        ok = 0;
    int old = used == OLD_SIZE && !memcmp(r, "LSS1", 4);
    int native = used == NATIVE_SIZE && !memcmp(r, "LSS3", 4);
    unsigned check = old ? OLD_CHECKSUM_AT : native ? NATIVE_CHECKSUM_AT : CHECKSUM_AT;
    if (!ok || (!old && !native && (used != REC_SIZE || memcmp(r, "LSS2", 4))) ||
        get32(r + 4) != key || !get32(r + 8) || get32(r + check) != hash(FNV_OFFSET, r, check))
        return -1;

    SiteSession next = {0};
    next.catalog_key = key;
    memcpy(next.progress.viewed, r + PROGRESS_AT, 90);
    next.progress.upgrade = r[102];
    next.progress.gates = r[103];
    next.progress.final_views = r[104];
    next.progress.polytan = r[105];
    next.cursor[0] = (SiteCursor){r[CURSOR_AT], r[CURSOR_AT + 1]};
    next.cursor[1] = (SiteCursor){r[CURSOR_AT + 2], r[CURSOR_AT + 3]};
    next.active_site = r[SITE_AT];
    if (!old) {
        next.name_len = r[NAME_AT];
        memcpy(next.name, r + NAME_AT + 1, 8);
    }
    next.native_nav = native;
    next.segment[0] = native ? r[SEGMENT_AT] : next.cursor[0].pos % 8;
    next.segment[1] = native ? r[SEGMENT_AT + 1] : next.cursor[1].pos % 8;
    if (!valid(&next))
        return -1;
    *out = next;
    *seq = get32(r + 8);
    return 1;
}
int site_session_load(SiteSession *s, const SiteCatalog *c, const char *checkpoint,
                      const char *legacy) {
    site_session_init(s, c);
    char alternate[PATH_CAP];
    if (!s->catalog_key || !path_join(alternate, checkpoint, ".alt"))
        return 0;
    SiteSession a, b;
    uint32_t first = 0, second = 0;
    int ra = read_slot(checkpoint, s->catalog_key, &a, &first);
    int rb = read_slot(alternate, s->catalog_key, &b, &second);
    if (ra == 1 || rb == 1) {
        *s = (ra == 1 && (rb != 1 || first >= second)) ? a : b;
        return 1;
    }
    if (ra == 0 && rb == 0 && legacy && site_load_progress(&s->progress, legacy))
        return 2;
    return 0;
}
int site_session_save(const SiteSession *s, const char *checkpoint) {
    if (!valid(s))
        return 0;
    char alternate[PATH_CAP], temporary[PATH_CAP];
    if (!path_join(alternate, checkpoint, ".alt") || !path_join(temporary, checkpoint, ".tmp"))
        return 0;
    SiteSession ignored;
    uint32_t a = 0, b = 0;
    int ra = read_slot(checkpoint, s->catalog_key, &ignored, &a);
    int rb = read_slot(alternate, s->catalog_key, &ignored, &b);
    /* Preserve the newest matching slot; completely invalid/foreign pairs are not overwritten. */
    if (ra != 1 && rb != 1 && (ra != 0 || rb != 0))
        return 0;
    const char *target = (ra == 1 && (rb != 1 || a >= b)) ? alternate : checkpoint;
    uint32_t max = a > b ? a : b;
    if (max == UINT32_MAX)
        return 0;

    uint8_t r[NATIVE_SIZE] = {0};
    memcpy(r, s->native_nav ? "LSS3" : "LSS2", 4);
    put32(r + 4, s->catalog_key);
    put32(r + 8, max + 1);
    memcpy(r + PROGRESS_AT, s->progress.viewed, 90);
    r[102] = s->progress.upgrade;
    r[103] = s->progress.gates;
    r[104] = s->progress.final_views;
    r[105] = s->progress.polytan;
    r[106] = s->cursor[0].floor;
    r[107] = s->cursor[0].pos;
    r[108] = s->cursor[1].floor;
    r[109] = s->cursor[1].pos;
    r[SITE_AT] = s->active_site;
    r[NAME_AT] = s->name_len;
    memcpy(r + NAME_AT + 1, s->name, s->name_len);
    unsigned check = s->native_nav ? NATIVE_CHECKSUM_AT : CHECKSUM_AT,
             len = s->native_nav ? NATIVE_SIZE : REC_SIZE;
    if (s->native_nav) {
        r[SEGMENT_AT] = s->segment[0];
        r[SEGMENT_AT + 1] = s->segment[1];
    }
    put32(r + check, hash(FNV_OFFSET, r, check));
    FILE *f = fopen(temporary, "wb");
    if (!f)
        return 0;
    int ok = fwrite(r, 1, len, f) == len && fflush(f) == 0;
    if (fclose(f))
        ok = 0;
    if (ok) {
        if (rename(temporary, target) == 0)
            return 1;
        /* Vita can reject overwrite. Only the older slot is ever removed. */
        if (errno == EEXIST && remove(target) == 0 && rename(temporary, target) == 0)
            return 1;
    }
    (void)remove(temporary);
    return 0;
}
static int commit(SiteSession *s, const SiteSession *updated, const char *checkpoint) {
    if (!site_session_save(updated, checkpoint))
        return 0;
    *s = *updated;
    return 1;
}
int site_session_complete(SiteSession *s, const SiteNode *n, const char *checkpoint) {
    if (!valid(s) || !n || n->site != s->active_site || site_viewed(n, &s->progress))
        return 0;
    SiteSession next = *s;
    return site_complete(n, &next.progress) && commit(s, &next, checkpoint);
}
int site_session_finish_endroll(SiteSession *s, const SiteNode *n, const char *checkpoint) {
    if (!valid(s) || !n || n->site != s->active_site)
        return 0;
    SiteSession next = *s;
    if (!site_finish_endroll(n, &next.progress))
        return 0;
    /* At the representable cap the validated epilogue remains playable,
       but there is no progression mutation to persist. */
    if (next.progress.final_views == s->progress.final_views)
        return 1;
    return commit(s, &next, checkpoint);
}
int site_session_change(SiteSession *s, const char *checkpoint) {
    if (!valid(s) || !site_can_change(s->active_site, &s->progress))
        return 0;
    SiteSession next = *s;
    next.active_site ^= 1;
    return commit(s, &next, checkpoint);
}
