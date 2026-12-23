#include "subtitle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
enum {
    HEADER = 24,
    INDEX = 28,
    CUE = 12,
    MAX_BYTES = 16 * 1024 * 1024,
    MAX_TRACKS = 4096,
    MAX_CUES = 200000
};
static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
void subtitle_close(SubtitlePack *s) {
    if (s) {
        free(s->bytes);
        memset(s, 0, sizeof *s);
    }
}
static int valid_name(const unsigned char *p) {
    unsigned n = 0;
    while (n < 16 && p[n]) {
        unsigned c = p[n++];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '#' || c == '_' || c == '-'))
            return 0;
    }
    if (!n || n == 16)
        return 0;
    while (n < 16)
        if (p[n++])
            return 0;
    return 1;
}
static int utf8_valid(const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned a = p[i++], extra = 0;
        uint32_t code = 0;
        if (a < 128) {
            if (a < 32 && a != '\n')
                return 0;
            continue;
        }
        if (a >= 0xc2 && a <= 0xdf) {
            extra = 1;
            code = a & 31;
        } else if (a >= 0xe0 && a <= 0xef) {
            extra = 2;
            code = a & 15;
        } else if (a >= 0xf0 && a <= 0xf4) {
            extra = 3;
            code = a & 7;
        } else
            return 0;
        if (extra > n - i)
            return 0;
        for (unsigned j = 0; j < extra; j++) {
            unsigned b = p[i++];
            if ((b & 0xc0) != 0x80)
                return 0;
            code = (code << 6) | (b & 63);
        }
        if ((extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) || code > 0x10ffff ||
            (code >= 0xd800 && code <= 0xdfff))
            return 0;
    }
    return 1;
}
int subtitle_load(SubtitlePack *s, const char *path) {
    if (!s || !path)
        return -1;
    subtitle_close(s);
    FILE *f = fopen(path, "rb");
    if (!f)
        return errno == ENOENT ? 0 : -1;
    int ok = fseek(f, 0, SEEK_END) == 0;
    long length = ok ? ftell(f) : -1;
    if (length < HEADER || length > MAX_BYTES || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return -1;
    }
    unsigned char *b = malloc((size_t)length);
    if (!b) {
        fclose(f);
        return -1;
    }
    ok = fread(b, 1, (size_t)length, f) == (size_t)length;
    if (fclose(f))
        ok = 0;
    if (!ok || memcmp(b, "LVSUB1\0\0", 8) || rd32(b + 20)) {
        free(b);
        return -1;
    }
    uint32_t ec = rd32(b + 8), cc = rd32(b + 12), tb = rd32(b + 16);
    if (!ec || ec > MAX_TRACKS || !cc || cc > MAX_CUES || !tb ||
        (uint64_t)HEADER + (uint64_t)ec * INDEX + (uint64_t)cc * CUE + tb != (uint64_t)length) {
        free(b);
        return -1;
    }
    const unsigned char *ix = b + HEADER, *cu = ix + (size_t)ec * INDEX,
                        *tx = cu + (size_t)cc * CUE;
    uint32_t expect = 0, textoff = 0;
    for (uint32_t i = 0; i < ec; i++) {
        const unsigned char *e = ix + (size_t)i * INDEX;
        uint32_t first = rd32(e + 20), count = rd32(e + 24);
        if (!valid_name(e) || e[16] > 1 || e[17] || e[18] || e[19] || !count || first != expect ||
            count > cc - first)
            goto bad;
        if (i) {
            const unsigned char *prev = e - INDEX;
            int cmp = strcmp((const char *)prev, (const char *)e);
            if (cmp > 0 || (cmp == 0 && prev[16] >= e[16]))
                goto bad;
        }
        uint32_t last = 0;
        for (uint32_t j = 0; j < count; j++) {
            const unsigned char *c = cu + (size_t)(first + j) * CUE;
            uint32_t a = rd32(c), end = rd32(c + 4), off = rd32(c + 8);
            if ((j && a < last) || a >= end || end > 3600000 || off != textoff || off >= tb)
                goto bad;
            size_t cap = tb - off;
            if (cap > 4096)
                cap = 4096;
            const unsigned char *z = memchr(tx + off, 0, cap);
            if (!z || z == tx + off || !utf8_valid(tx + off, (size_t)(z - (tx + off))))
                goto bad;
            textoff = (uint32_t)(z - tx) + 1;
            last = a;
        }
        expect += count;
    }
    if (expect != cc || textoff != tb)
        goto bad;
    *s = (SubtitlePack){b, ix, cu, tx, ec, cc, tb};
    return 1;
bad:
    free(b);
    return -1;
}
static const unsigned char *find(const SubtitlePack *s, const char *key, int lang) {
    if (!s || !s->bytes || !key || !*key || lang < 0 || lang > 1)
        return NULL;
    uint32_t lo = 0, hi = s->entries;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const unsigned char *e = s->index + (size_t)mid * INDEX;
        int cmp = strcmp(key, (const char *)e);
        if (!cmp)
            cmp = lang - (int)e[16];
        if (cmp == 0)
            return e;
        if (cmp < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return NULL;
}
int subtitle_has(const SubtitlePack *s, const char *key, int lang) {
    return find(s, key, lang) != NULL;
}
SubtitleCue subtitle_at(const SubtitlePack *s, const char *key, int lang, uint32_t ms) {
    SubtitleCue none = {0};
    if (lang == SUB_OFF)
        return none;
    const unsigned char *e = find(s, key, lang);
    if (!e && lang == SUB_RU) {
        lang = SUB_EN;
        e = find(s, key, lang);
    }
    if (!e)
        return none;
    uint32_t first = rd32(e + 20), count = rd32(e + 24);
    /* Per-track cue counts small; first active cue matches WebVTT player
    behavior even for the single source overlapping interval. No disk I/O. */
    for (uint32_t j = 0; j < count; j++) {
        const unsigned char *c = s->cues + (size_t)(first + j) * CUE;
        uint32_t start = rd32(c), end = rd32(c + 4);
        if (ms < start)
            break;
        if (ms < end)
            return (SubtitleCue){(const char *)(s->text + rd32(c + 8)), start, end, first + j + 1,
                                 lang};
    }
    return none;
}
