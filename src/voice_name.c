#include "voice_name.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define INTRO 3100u
#define OUTRO 3900u
#define SHRINK 2252u
#define MAX_BANK (128u * 1024u * 1024u)
static char err_en[96], err_ru[128];
void voice_clear_error(void) {
    err_en[0] = err_ru[0] = 0;
}
const char *voice_error_en(void) {
    return err_en[0] ? err_en : NULL;
}
const char *voice_error_ru(void) {
    return err_ru[0] ? err_ru : NULL;
}
static void voice_error(const char *en, const char *ru, const char *key) {
    snprintf(err_en, sizeof err_en, "%s%s", en, key ? key : "");
    snprintf(err_ru, sizeof err_ru, "%s%s", ru, key ? key : "");
}
static const char *base[65] = {NULL, NULL, NULL, "WA", "RA", "YA", "MA", "HA", "NA", "TA", "SA",
                               "KA", "A",  NULL, NULL, NULL, NULL, "RI", NULL, "MI", "HI", "NI",
                               "TI", "SI", "KI", "I",  NULL, NULL, NULL, NULL, "RU", "YU", "MU",
                               "HU", "NU", "TU", "SU", "KU", "U",  NULL, NULL, NULL, NULL, "RE",
                               NULL, "ME", "HE", "NE", "TE", "SE", "KE", "E",  NULL, NULL, NULL,
                               "NN", "RO", "YO", "MO", "HO", "NO", "TO", "SO", "KO", "O"};
static char small_y(unsigned c) {
    return c == 1 ? 'A' : c == 27 ? 'U' : c == 53 ? 'O' : 0;
}
static char small_v(unsigned c) {
    return c == 2 ? 'A' : c == 15 ? 'I' : c == 28 ? 'U' : c == 41 ? 'E' : c == 54 ? 'O' : 0;
}
static int append(char *out, size_t cap, size_t *at, const char *s) {
    size_t n = strlen(s);
    if (*at + n >= cap)
        return 0;
    memcpy(out + *at, s, n);
    *at += n;
    out[*at] = 0;
    return 1;
}
int voice_romaji(const unsigned char *c, unsigned n, char *out, size_t cap) {
    if (!c || !out || !cap || !n || n > 8)
        return 0;
    size_t at = 0;
    out[0] = 0;
    char last = 0;
    for (unsigned i = 0; i < n;) {
        unsigned cell, mark;
        if (!voice_cell_decode(c[i++], &cell, &mark))
            return 0;
        if (cell == 0) {
            if (!at || last == '#' || !append(out, cap, &at, "#"))
                return 0;
            last = '#';
            continue;
        }
        if (cell == 52) {
            if (!at || last == '#' || last == 'N' || last == '-' || !append(out, cap, &at, "-"))
                return 0;
            last = '-';
            continue;
        }
        if (!base[cell] || (cell == 55 && !at))
            return 0;
        char s[4] = {0};
        strcpy(s, base[cell]);
        if (!mark && i < n && (c[i] == 26 || c[i] == 39))
            mark = c[i++];
        if (mark) {
            if (mark == 39) {
                if (s[0] != 'H')
                    return 0;
                s[0] = 'P';
            } else if (s[0] == 'K')
                s[0] = 'G';
            else if (s[0] == 'S')
                s[0] = 'Z';
            else if (s[0] == 'T' && (s[1] == 'A' || s[1] == 'E' || s[1] == 'O'))
                s[0] = 'D';
            else if (s[0] == 'H')
                s[0] = 'B';
            else
                return 0;
        }
        if (i < n && small_v(c[i])) {
            char v = small_v(c[i++]);
            if (s[0] == 'H' && s[1] == 'U')
                s[0] = 'F', s[1] = v;
            else if (s[0] == 'D' && s[1] == 'E' && v == 'I')
                s[1] = 'I';
            else if (s[0] == 'D' && s[1] == 'O' && v == 'U')
                s[1] = 'U';
            else
                return 0;
            /* PS1 name_entry_press_cell row 11 accepts a small-Y only after
               an eligible direct kana, never after a small-vowel modifier.
               In particular DE + small I + small YA/YU/YO would incorrectly
               produce DYA/DYU/DYO with no standalone original voice key. */
            if (i < n && small_y(c[i]))
                return 0;
        }
        if (i < n && small_y(c[i])) {
            char v = small_y(c[i++]);
            if (s[1] != 'I' || !strchr("KSTNHMRGZDBP", s[0]))
                return 0;
            s[1] = 'Y';
            s[2] = v;
        }
        if (!append(out, cap, &at, s))
            return 0;
        last = s[strlen(s) - 1];
    }
    return 1;
}
/* Keep the title/UI validator separate from the actual original spoken
   name. 0x80036734 handles voiced kana codes 49..69 only: PA survives,
   while PI/PU/PE/PO (and PI + small YA/YU/YO) disappear. */
int voice_psx_romaji(const unsigned char *c, unsigned n, char *out, size_t cap) {
    char roman[32];
    if (!out || !cap || !voice_romaji(c, n, roman, sizeof roman))
        return 0;
    size_t at = 0;
    out[0] = 0;
    for (size_t i = 0; roman[i];) {
        char syl[4] = {0};
        size_t k = 1;
        syl[0] = roman[i++];
        if (!strchr("AIUEO#-", syl[0])) {
            if (!roman[i])
                return 0;
            syl[k++] = roman[i++];
            if (syl[1] == 'Y' || syl[1] == 'H') {
                if (!roman[i])
                    return 0;
                syl[k++] = roman[i++];
            }
        }
        if (syl[0] == 'P' && strcmp(syl, "PA"))
            continue;
        if (!append(out, cap, &at, syl))
            return 0;
    }
    return 1;
}
int voice_name_append(unsigned char *c, unsigned *n, unsigned cell) {
    if (!c || !n || *n > 8 || cell >= 65)
        return 0;
    unsigned char a[8];
    unsigned count = *n;
    memcpy(a, c, count);
    if (cell == 26 || cell == 39) {
        if (!count || a[count - 1] >= 65)
            return 0;
        a[count - 1] = (unsigned char)((cell == 39 ? 192 : 128) | a[count - 1]);
    } else {
        if (count >= 8)
            return 0;
        a[count++] = (unsigned char)cell;
    }
    char roman[32];
    if (!voice_romaji(a, count, roman, sizeof roman))
        return 0;
    memcpy(c, a, count);
    *n = count;
    return 1;
}
static int find(const VoiceBank *b, const char *k) {
    /* Original NameExists/FindName stop before index 0x27E. The last
       raw directory record is used only as the original fallback index. */
    unsigned limit = b->raw && b->count == 639 ? 638 : b->count;
    for (unsigned i = 0; i < limit; i++)
        if (!strcmp(b->sample[i].key, k))
            return (int)i;
    return -1;
}
int voice_plan(const VoiceBank *b, const char *romaji, VoicePlan *p) {
    if (!b || !romaji || !p || !b->count || b->count > 700)
        return 0;
    memset(p, 0, sizeof *p);
    char prev = 0;
    size_t len = strlen(romaji);
    if (len > 24)
        return 0;
    if (!len)
        return b->raw && b->count == 639;
    for (size_t i = 0; i < len;) {
        char syl[4] = {0}, key[8] = {0};
        char ch = romaji[i++];
        if (strchr("AIUEO#-", ch)) {
            if (ch == '-') {
                if (!prev && !(b->raw && b->count == 639))
                    return 0;
                char v = prev ? prev : (char)92;
                snprintf(key, sizeof key, "%c_%c", v, v);
            } else {
                syl[0] = ch;
                if (prev)
                    snprintf(key, sizeof key, "%c_%c", prev, ch);
                if (!prev || find(b, key) < 0)
                    strcpy(key, syl);
            }
            prev = ch;
        } else {
            if (ch < 'A' || ch > 'Z' || i >= len)
                return 0;
            syl[0] = ch;
            syl[1] = romaji[i++];
            if (syl[1] == 'Y' || syl[1] == 'H') {
                if (i >= len)
                    return 0;
                syl[2] = romaji[i++];
            }
            if (!strchr("AIUEON", syl[strlen(syl) - 1]))
                return 0;
            if (prev)
                snprintf(key, sizeof key, "%c_%s", prev, syl);
            if (!prev || find(b, key) < 0)
                strcpy(key, syl);
            prev = syl[strlen(syl) - 1];
        }
        int ix = find(b, key);
        if (ix < 0 && b->raw && b->count == 639 && !strcmp(b->sample[638].key, "U_ZU"))
            ix = 638;
        if (ix < 0 || p->count >= 24) {
            snprintf(p->missing, sizeof p->missing, "%s", key);
            return 0;
        }
        p->index[p->count++] = (unsigned)ix;
    }
    return p->count > 0;
}
static unsigned rd16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
    return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
static void wr16(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}
static void wr32(unsigned char *p, uint32_t v) {
    wr16(p, v);
    wr16(p + 2, v >> 16);
}
static int bank_read(FILE *f, VoiceBank *b) {
    /* At most 700 entries; the 2048-slot directory stays below 35% load.
       Hash only the exact NUL-terminated name. Collisions still compare
       strings and duplicates are rejected, preserving source validation. */
    enum { KEY_SLOTS = 2048 };
    uint16_t seen[KEY_SLOTS] = {0};
    unsigned char h[16], r[16];
    memset(b, 0, sizeof *b);
    if (fread(h, 1, 16, f) != 16)
        return 0;
    if (!memcmp(h, "LVV2", 4) && rd16(h + 6) == 0x85f)
        b->raw = 1;
    else if (memcmp(h, "LVV1", 4) || rd16(h + 6) != 48000)
        return 0;
    b->count = rd16(h + 4);
    b->first_frames = rd32(h + 8);
    b->last_frames = rd32(h + 12);
    if (!b->count || b->count > 700 || (b->raw && b->count != 639) || !b->first_frames ||
        b->first_frames > 1440000 || !b->last_frames || b->last_frames > OUTRO * 48)
        return 0;
    uint64_t at = 16u + 16u * b->count + 2ull * (b->first_frames + b->last_frames);
    for (unsigned i = 0; i < b->count; i++) {
        if (fread(r, 1, 16, f) != 16 || !r[0] || !memchr(r, 0, 8))
            return 0;
        VoiceSample *s = &b->sample[i];
        memcpy(s->key, r, 8);
        uint32_t hash = 2166136261u;
        for (unsigned j = 0; s->key[j]; j++) {
            if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZ#_-", s->key[j]))
                return 0;
            hash = (hash ^ (unsigned char)s->key[j]) * 16777619u;
        }
        unsigned slot = hash & (KEY_SLOTS - 1);
        while (seen[slot]) {
            if (!strcmp(s->key, b->sample[seen[slot] - 1].key))
                return 0;
            slot = (slot + 1) & (KEY_SLOTS - 1);
        }
        seen[slot] = (uint16_t)(i + 1);
        s->offset = rd32(r + 8);
        s->frames = rd32(r + 12);
        if (!s->frames) {
            if (s->offset)
                return 0;
            continue;
        }
        if (s->offset != at || s->frames > 1440000)
            return 0;
        at += 2ull * s->frames;
        if (at > MAX_BANK)
            return 0;
    }
    return (!b->raw || !strcmp(b->sample[638].key, "U_ZU")) && fseek(f, 0, SEEK_END) == 0 &&
           ftell(f) == (long)at;
}
static int read_pcm(FILE *f, unsigned offset, unsigned frames, unsigned char *out) {
    return fseek(f, (long)offset, SEEK_SET) == 0 && fread(out, 2, frames, f) == frames;
}
/* Original voice_trim_clips and voice_apply_envelope, operating on raw
   16-bit PCM before rate conversion. Active PS1 name pitch is 0x85F, not
   initial 0x2DF: 44100 * 0x85F / 4096 samples per second. SPU ADPCM
   compression/interpolation is not reproduced by this PCM route. */
static unsigned char *raw_name(FILE *f, const VoiceBank *b, const VoicePlan *p,
                               unsigned *out_frames) {
    unsigned head[24] = {0}, tail[24] = {0}, size[24] = {0}, total = 0;
    *out_frames = 0;
    /* An original all-omitted name has no spoken PCM; avoid unsafe
       zero-buffer/last-index arithmetic while retaining silence. */
    if (!p->count)
        return malloc(1);
    for (unsigned i = 0; i < p->count; i++) {
        const VoiceSample *s = &b->sample[p->index[i]];
        if (!s->frames || s->frames > 1440000)
            return NULL;
        head[i] = i != 0;
        tail[i] = 1;
        if (i && !strchr(s->key, '_')) {
            head[i] = 0;
            tail[i - 1] = 0;
        }
    }
    tail[p->count - 1] = 0;
    for (unsigned i = 0; i < p->count; i++) {
        const VoiceSample *s = &b->sample[p->index[i]];
        unsigned bytes = s->frames * 2, pad = bytes * 10 / 45;
        pad = (pad + 1) & ~1u;
        head[i] = head[i] ? pad : 0;
        tail[i] = tail[i] ? pad / 2 : 0;
        if (head[i] + tail[i] >= s->frames)
            return NULL;
        size[i] = s->frames - head[i] - tail[i];
        total += size[i];
        if (total > 5760000)
            return NULL;
    }
    unsigned char *raw = malloc(total * 2u);
    if (!raw)
        return NULL;
    unsigned at = 0;
    for (unsigned i = 0; i < p->count; i++) {
        const VoiceSample *s = &b->sample[p->index[i]];
        if (!read_pcm(f, s->offset + head[i] * 2, size[i], raw + at * 2)) {
            free(raw);
            return NULL;
        }
        at += size[i];
    }
    unsigned mid = total / 2;
    for (unsigned i = 0; i < mid * 2; i++) {
        float t = i < mid ? (float)i / mid : (float)(i - mid) / mid;
        int limit =
            (int)((1.f - t) * (i < mid ? 5000.f : 15000.f) + t * (i < mid ? 15000.f : 5000.f));
        int sample = (int16_t)rd16(raw + 2 * i);
        if (sample > limit)
            sample = limit;
        else if (sample < -limit)
            sample = -limit;
        wr16(raw + 2 * i, (unsigned)sample);
    }
    const uint64_t numer = 44100ull * 0x85full, denom = 4096ull * 48000ull;
    unsigned frames = (unsigned)(((uint64_t)total * denom + numer - 1) / numer);
    if (frames > 5760000) {
        free(raw);
        return NULL;
    }
    unsigned char *pcm = malloc(frames * 2u);
    if (!pcm) {
        free(raw);
        return NULL;
    }
    for (unsigned i = 0; i < frames; i++) {
        uint64_t q = (uint64_t)i * numer;
        unsigned j = (unsigned)(q / denom);
        unsigned k = j + 1 < total ? j + 1 : j;
        int64_t a = (int16_t)rd16(raw + 2 * j), b0 = (int16_t)rd16(raw + 2 * k);
        int64_t rem = (int64_t)(q % denom);
        wr16(pcm + 2 * i, (unsigned)((a * ((int64_t)denom - rem) + b0 * rem) / (int64_t)denom));
    }
    free(raw);
    *out_frames = frames;
    return pcm;
}
/* Rebuild against the validated source bank on every invocation.
   An exact byte match may skip redundant flash writes, not validation.
   Both output files must match, including EOF and all metadata bytes. */
static int file_equal(const char *path, const unsigned char *b, size_t n) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    unsigned char chunk[4096];
    int ok = 1;
    for (size_t at = 0; at < n;) {
        size_t take = n - at < sizeof chunk ? n - at : sizeof chunk;
        if (fread(chunk, 1, take, f) != take || memcmp(chunk, b + at, take)) {
            ok = 0;
            break;
        }
        at += take;
    }
    if (ok && (fgetc(f) != EOF || ferror(f)))
        ok = 0;
    if (fclose(f))
        ok = 0;
    return ok;
}
static int file_write(const char *path, const unsigned char *b, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    int ok = fwrite(b, 1, n, f) == n && fflush(f) == 0;
    if (fclose(f))
        ok = 0;
    if (!ok)
        remove(path);
    return ok;
}
int voice_generate_dialogue(const char *root, const unsigned char *name, unsigned n, char *basepath,
                            size_t cap) {
    voice_clear_error();
    if (!root || strlen(root) > 430 || !basepath || !cap)
        return -1;
    char roman[32], key[17], path[512], meta[512], wav[512], tm[520], tw[520];
    if (!voice_romaji(name, n, roman, sizeof roman)) {
        voice_error("Invalid name phoneme", "Некорректная фонема в имени", NULL);
        return -1;
    }
    for (unsigned i = 0; i < n; i++)
        snprintf(key + 2 * i, 3, "%02x", name[i]);
    int wrote = snprintf(basepath, cap, "%s/special/ending-dynamic-%s", root, key);
    if (wrote < 0 || (size_t)wrote >= cap)
        return -1;
    if (snprintf(meta, sizeof meta, "%s.lvn", basepath) >= (int)sizeof meta ||
        snprintf(wav, sizeof wav, "%s.wav", basepath) >= (int)sizeof wav)
        return -1;
    snprintf(tm, sizeof tm, "%s.tmp", meta);
    snprintf(tw, sizeof tw, "%s.tmp", wav);
    snprintf(path, sizeof path, "%s/special/voice.lvv", root);
    FILE *f = fopen(path, "rb");
    if (!f) {
        voice_error("Original voice bank missing", "Нет исходного банка голоса", NULL);
        return 0;
    }
    VoiceBank b;
    VoicePlan p;
    int state = -1;
    if (!bank_read(f, &b)) {
        voice_error("Invalid original voice bank", "Повреждён банк голоса", NULL);
        goto finish;
    }
    if (b.raw && !voice_psx_romaji(name, n, roman, sizeof roman))
        goto finish;
    if (!voice_plan(&b, roman, &p)) {
        voice_error("Unsupported original voice key: ", "Нет исходной фонемы: ", p.missing);
        goto finish;
    }
    unsigned frames = b.first_frames;
    unsigned char *raw_pcm = NULL;
    unsigned raw_frames = 0;
    for (unsigned i = 0; i < p.count; i++) {
        VoiceSample *s = &b.sample[p.index[i]];
        /* Missing declared transition must fail, not silently fall back. */
        if (!s->frames) {
            state = 0;
            voice_error("Missing original voice sample: ", "Нет исходного звука: ", s->key);
            goto finish;
        }
        if (s->frames > 5760000u - frames)
            goto finish;
        frames += s->frames;
    }
    if (b.raw) {
        raw_pcm = raw_name(f, &b, &p, &raw_frames);
        if (!raw_pcm)
            goto finish;
        frames = b.first_frames + raw_frames;
    }
    unsigned speaking = (frames + 47) / 48, outro = INTRO + speaking;
    if (outro > 120000) {
        free(raw_pcm);
        goto finish;
    }
    unsigned ready = outro + OUTRO + SHRINK, ns = ready * 48, mc = (speaking + 99) / 100;
    unsigned char *audio = calloc(1, 44u + 2u * ns), *m = malloc(16u + mc);
    if (!audio || !m) {
        free(raw_pcm);
        free(audio);
        free(m);
        goto finish;
    }
    unsigned char *pcm = audio + 44, *dst = pcm + INTRO * 96;
    unsigned first = 16 + 16 * b.count;
    if (!read_pcm(f, first, b.first_frames, dst))
        goto cleanup;
    dst += 2 * b.first_frames;
    if (b.raw)
        memcpy(dst, raw_pcm, 2u * raw_frames);
    else
        for (unsigned i = 0; i < p.count; i++) {
            VoiceSample *s = &b.sample[p.index[i]];
            if (!read_pcm(f, s->offset, s->frames, dst))
                goto cleanup;
            dst += 2 * s->frames;
        }
    if (!read_pcm(f, first + 2 * b.first_frames, b.last_frames, pcm + outro * 96))
        goto cleanup;
    memcpy(audio, "RIFF", 4);
    wr32(audio + 4, 36 + 2 * ns);
    memcpy(audio + 8, "WAVEfmt ", 8);
    wr32(audio + 16, 16);
    wr16(audio + 20, 1);
    wr16(audio + 22, 1);
    wr32(audio + 24, 48000);
    wr32(audio + 28, 96000);
    wr16(audio + 32, 2);
    wr16(audio + 34, 16);
    memcpy(audio + 36, "data", 4);
    wr32(audio + 40, 2 * ns);
    memcpy(m, "LVN2", 4);
    wr32(m + 4, outro);
    wr32(m + 8, ready);
    wr32(m + 12, mc);
    for (unsigned i = 0; i < mc; i++) {
        unsigned a = i * 4800, e = (i + 1) * 4800;
        if (e > speaking * 48)
            e = speaking * 48;
        double sum = 0;
        for (unsigned j = a; j < e; j++) {
            double v = 128.0 + (int16_t)rd16(pcm + INTRO * 96 + 2 * j) / 256.0;
            sum += v * v;
        }
        double rms = sqrt(sum / (e - a));
        m[16 + i] = (unsigned char)(rms >= 130 ? 0 : rms >= 129 ? 33 : rms > 128 ? 32 : 31);
    }
    /* Dynamic cache only: never overwrite prepacked ending-name files.
       Regenerate/validate every invocation. Skip writing only if both
       existing files exactly equal the newly generated source bytes. */
    if (file_equal(meta, m, 16u + mc) && file_equal(wav, audio, 44u + 2u * ns))
        state = 1;
    else if (file_write(tw, audio, 44u + 2u * ns) && file_write(tm, m, 16u + mc)) {
        remove(wav);
        remove(meta);
        if (!rename(tw, wav) && !rename(tm, meta))
            state = 1;
    }
    remove(tw);
    remove(tm);
cleanup:
    free(raw_pcm);
    free(audio);
    free(m);
finish:
    fclose(f);
    if (state != 1 && !voice_error_en())
        voice_error("Voice generation failed", "Ошибка сборки голоса", NULL);
    return state;
}
