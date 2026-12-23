#include "site.h"
#include <stdio.h>
#include <errno.h>
#include <string.h>

static unsigned floors(unsigned site) {
    return site == 0 ? 23u : site == 1 ? 14u : 0u;
}
static uint16_t little16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}
static int textfield(const uint8_t *p, unsigned cap) {
    unsigned end = 0;
    while (end < cap && p[end]) {
        if (p[end] < 32 || p[end] == 127)
            return 0;
        ++end;
    }
    if (end == cap)
        return 0;
    while (end < cap)
        if (p[end++])
            return 0;
    return 1;
}
static char load_error[96];
const char *site_load_error(void) {
    return load_error;
}
#define SITE_FAIL(...)                                                                             \
    do {                                                                                           \
        snprintf(load_error, sizeof load_error, __VA_ARGS__);                                      \
        goto fail;                                                                                 \
    } while (0)
int site_load(SiteCatalog *c, const char *path) {
    load_error[0] = 0;
    uint8_t h[6], r[170];
    unsigned counts[2] = {0, 0}, last = 0;
    FILE *f = fopen(path, "rb");
    c->count = 0;
    c->format_version = 0;
    if (!f) {
        snprintf(load_error, sizeof load_error, "site.bin open errno %d", errno);
        return 0;
    }
    memset(c->cells, 0xff, sizeof c->cells);
    size_t got = fread(h, 1, sizeof h, f);
    if (got != sizeof h)
        SITE_FAIL("site.bin header bytes %u", (unsigned)got);
    if (memcmp(h, "LST", 3) || (h[3] != '1' && h[3] != '2'))
        SITE_FAIL("Bad magic %02X %02X %02X %02X", (unsigned)h[0], (unsigned)h[1], (unsigned)h[2],
                  (unsigned)h[3]);
    if (little16(h + 4) != SITE_COUNT)
        SITE_FAIL("Bad node count %u", little16(h + 4));
    size_t record_size = h[3] == '1' ? 122u : sizeof r;
    memset(r, 0, sizeof r);
    for (unsigned i = 0; i < SITE_COUNT; ++i) {
        if (fread(r, 1, record_size, f) != record_size)
            SITE_FAIL("Short record %u of 716", i);
        unsigned s = r[0], floor = r[1], pos = r[2], key = s * 552 + floor * 24 + pos;
        uint16_t req = little16(r + 8);
        if (floor >= floors(s) || pos >= 24 || (i && key <= last) || r[3] == 1 || r[3] > 9 ||
            r[4] > 6 || r[5] > 5 || r[6] > 1 || r[7] > 1 ||
            (req != SITE_NO_INDEX && (req >= SITE_COUNT || req == i)) || !r[10] ||
            !textfield(r + 10, 16))
            SITE_FAIL("Invalid record %u fields", i);
        for (unsigned w = 0; w < 3; ++w)
            if (!textfield(r + 26 + w * 32, 32))
                SITE_FAIL("Bad record %u keyword %u", i, w);
        for (unsigned w = 0; w < 3; ++w)
            if (!textfield(r + 122 + w * 16, 16))
                SITE_FAIL("Bad record %u protocol %u", i, w);
        SiteNode *n = &c->nodes[i];
        n->id[0] = (char)('0' + floor / 10);
        n->id[1] = (char)('0' + floor % 10);
        n->id[2] = (char)('0' + pos / 10);
        n->id[3] = (char)('0' + pos % 10);
        n->id[4] = (char)('a' + s);
        n->id[5] = 0;
        memcpy(n->name, r + 10, 16);
        memcpy(n->words, r + 26, 96);
        memcpy(n->protocol_lines, r + 122, 48);
        n->site = r[0];
        n->floor = r[1];
        n->pos = r[2];
        n->type = r[3];
        n->upgrade = r[4];
        n->final_views = r[5];
        n->trigger = r[6];
        n->audio = r[7];
        n->requires = req;
        n->index = (uint16_t)i;
        c->cells[s][floor][pos] = (uint16_t)i;
        ++counts[s];
        last = key;
    }
    if (counts[0] != 453 || counts[1] != 263)
        SITE_FAIL("Bad Site counts %u/%u", counts[0], counts[1]);
    if (fgetc(f) != EOF)
        SITE_FAIL("Extra bytes after 716 records");
    if (ferror(f))
        SITE_FAIL("Read EOF error %d", errno);
    if (fclose(f)) {
        snprintf(load_error, sizeof load_error, "site.bin close error %d", errno);
        return 0;
    }
    c->count = SITE_COUNT;
    c->format_version = (unsigned)(h[3] - '0');
    return 1;
fail:
    fclose(f);
    return 0;
}
#undef SITE_FAIL
const SiteNode *site_at(const SiteCatalog *c, unsigned s, unsigned f, unsigned p) {
    if (!c || f >= floors(s) || p >= 24)
        return NULL;
    uint16_t i = c->cells[s][f][p];
    return i < c->count && i < SITE_COUNT ? &c->nodes[i] : NULL;
}
const SiteNode *site_find(const SiteCatalog *c, const char *id) {
    if (!id || strlen(id) != 5 || id[4] < 'a' || id[4] > 'b')
        return NULL;
    for (unsigned i = 0; i < 4; ++i)
        if (id[i] < '0' || id[i] > '9')
            return NULL;
    return site_at(c, (unsigned)(id[4] - 'a'), (unsigned)((id[0] - '0') * 10 + id[1] - '0'),
                   (unsigned)((id[2] - '0') * 10 + id[3] - '0'));
}
static int marked(unsigned i, const SiteProgress *p) {
    return i < SITE_COUNT && (p->viewed[i / 8] & (1u << (i % 8))) != 0;
}
int site_viewed(const SiteNode *n, const SiteProgress *p) {
    return n && p && marked(n->index, p);
}
int site_visible(const SiteNode *n, const SiteProgress *p) {
    if (!n || !p || n->index >= SITE_COUNT || n->floor == 0)
        return 0;
    /* The ten Env records have original map cell 0: keep their media IDs for
       idle scenes but never place/select them on the PS1 node grid. */
    /* Matching PS1 node_is_displayable: no extra ending depth at zero;
       after an ending, the following depth is visible but not accessible. */
    unsigned display_depth = p->final_views ? (unsigned)p->final_views + 1 : 0;
    if (n->type == 7 && n->upgrade < p->upgrade)
        return 0;
    if (n->type >= 7)
        return !site_viewed(n, p) && n->final_views <= display_depth;
    return (n->requires == SITE_NO_INDEX || marked(n->requires, p)) &&
           n->final_views <= display_depth;
}
SiteAccess site_access(const SiteNode *n, const SiteProgress *p) {
    if (!n || !p)
        return SITE_HIDDEN;
    if (!site_visible(n, p))
        return SITE_HIDDEN;
    if (n->final_views > p->final_views)
        return SITE_NEED_ENDROLL;
    return n->upgrade > p->upgrade ? SITE_NEED_UPGRADE : SITE_OK;
}
/* Exact g_node_table order from SLPS_016.03/04 (716 records).  Name
   order within each prefix is monotonic; group order is not lexical.
   This preserves existing LST2 and checkpoint record IDs. */
static unsigned word_group(const char *name) {
    static const char *const prefix[] = {"Dc",  "Cou", "Dia", "Eda",  "Ekm", "Env", "Ere",
                                         "Lda", "Tda", "TaK", "GaTE", "P2-", "SSkn"};
    for (unsigned i = 0; i < sizeof prefix / sizeof *prefix; ++i)
        if (!strncmp(name, prefix[i], strlen(prefix[i])))
            return i;
    return sizeof prefix / sizeof *prefix;
}
static int word_order(const SiteNode *a, const SiteNode *b) {
    unsigned x = word_group(a->name), y = word_group(b->name);
    return x != y ? (x < y ? -1 : 1) : strcmp(a->name, b->name);
}
const SiteNode *site_word(const SiteCatalog *c, const SiteNode *n, unsigned slot,
                          const SiteProgress *p) {
    if (!c || !n || !p || slot >= 3 || !n->words[slot][0])
        return NULL;
    const SiteNode *first = NULL, *next = NULL;
    for (unsigned i = 0; i < c->count; ++i) {
        const SiteNode *v = &c->nodes[i];
        /* PS1 searches forward in the original table, wraps, skips the
           source node itself, hidden/removed nodes and the opposite grid. */
        if (v == n || v->site != n->site || !site_visible(v, p))
            continue;
        unsigned w = 0;
        while (w < 3 && strcmp(v->words[w], n->words[slot]))
            ++w;
        if (w == 3)
            continue;
        if (!first || word_order(v, first) < 0)
            first = v;
        if (word_order(v, n) > 0 && (!next || word_order(v, next) < 0))
            next = v;
    }
    return next ? next : first;
}
const SiteNode *site_start(const SiteCatalog *c, unsigned s) {
    return site_at(c, s, s == 0 ? 4u : 1u, s == 0 ? 14u : 5u);
}
int site_can_change(unsigned s, const SiteProgress *p) {
    return s < 2 && p && p->gates >= 4;
}
int site_complete(const SiteNode *n, SiteProgress *p) {
    if (site_access(n, p) != SITE_OK)
        return 0;
    if (n->type == 7 && p->upgrade < 6)
        ++p->upgrade;
    if (n->type == 8 && p->gates < 4)
        ++p->gates;
    if (n->type == 9 && strlen(n->name) == 5 && n->name[4] >= '1' && n->name[4] <= '6')
        p->polytan |= (uint8_t)(1u << (n->name[4] - '1'));
    p->viewed[n->index / 8] |= (uint8_t)(1u << (n->index % 8));
    return 1;
}
int site_finish_endroll(const SiteNode *n, SiteProgress *p) {
    if (!n || !n->trigger || !site_viewed(n, p) || site_access(n, p) != SITE_OK)
        return 0;
    /* LSS3 stores one byte. Like the PS1's larger cap (9999), saturation
       must not prevent completing the ending and reaching End/Continue. */
    if (p->final_views < 255)
        ++p->final_views;
    return 1;
}
static int valid_progress(const SiteProgress *p) {
    return p->upgrade <= 7 && p->gates <= 4 && p->polytan <= 63 && (p->viewed[89] & 0xf0) == 0;
}
static int sibling(char *out, size_t cap, const char *path, const char *suffix) {
    int len = snprintf(out, cap, "%s%s", path, suffix);
    return len >= 0 && (size_t)len < cap;
}
int site_save_progress(const SiteProgress *p, const char *path) {
    char tmp[512], bak[512];
    if (!valid_progress(p) || !sibling(tmp, sizeof tmp, path, ".tmp") ||
        !sibling(bak, sizeof bak, path, ".bak"))
        return 0;
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return 0;
    uint8_t flags[] = {p->upgrade, p->gates, p->final_views, p->polytan};
    int ok = fwrite("LSP1", 1, 4, f) == 4 && fwrite(p->viewed, 1, 90, f) == 90 &&
             fwrite(flags, 1, 4, f) == 4 && fflush(f) == 0;
    if (fclose(f))
        ok = 0;
    if (ok) {
        if (rename(tmp, path) == 0)
            return 1;
        /* On Vita, the native filesystem can reject replacing a file. */
        if (errno == EEXIST) {
            if ((remove(bak) == 0 || errno == ENOENT) && rename(path, bak) == 0) {
                if (rename(tmp, path) == 0)
                    return 1;
                (void)rename(bak, path);
            }
        }
    }
    remove(tmp);
    return 0;
}
static int read_progress(SiteProgress *p, const char *path) {
    uint8_t h[4], flags[4];
    SiteProgress next = {0};
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fread(h, 1, 4, f) == 4 && !memcmp(h, "LSP1", 4) &&
             fread(next.viewed, 1, 90, f) == 90 && fread(flags, 1, 4, f) == 4 && fgetc(f) == EOF &&
             !ferror(f);
    if (fclose(f))
        ok = 0;
    if (!ok)
        return 0;
    next.upgrade = flags[0];
    next.gates = flags[1];
    next.final_views = flags[2];
    next.polytan = flags[3];
    if (!valid_progress(&next))
        return 0;
    *p = next;
    return 1;
}

int site_load_progress(SiteProgress *p, const char *path) {
    char bak[512];
    return read_progress(p, path) ||
           (sibling(bak, sizeof bak, path, ".bak") && read_progress(p, bak));
}
