#include "clip.h"
#include "lz4_frame.h"
#include <stdlib.h>
#include <string.h>
static uint32_t clip_generation;
void clip_close(Clip *c) {
    if (c->file)
        fclose(c->file);
    c->file = NULL;
    free(c->offsets);
    free(c->packed);
    free(c->delta);
    c->offsets = NULL;
    c->packed = NULL;
    c->delta = NULL;
    c->packed_cap = 0;
    c->key_interval = 0;
    c->current = UINT32_MAX;
    c->read_offset = UINT32_MAX;
}
static unsigned le16(const unsigned char *p) {
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t le32(const unsigned char *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
int clip_open(Clip *c, const char *path) {
    unsigned char h[24];
    clip_close(c);
    c->file = fopen(path, "rb");
    if (!c->file)
        return 0;
    if (fread(h, 1, 12, c->file) != 12)
        goto reject;
    if (!memcmp(h, "LVC1", 4)) {
        c->width = h[4];
        c->height = h[5];
        c->fps = h[6];
        c->fps_den = 1;
        c->frames = le32(h + 8);
        c->pixel_size = 2;
        c->header_size = 12;
        if (h[7] || c->width > 160 || c->height > 90 || c->fps > 20)
            goto reject;
    } else if (!memcmp(h, "LVC2", 4) || !memcmp(h, "LVC3", 4) || !memcmp(h, "LVC4", 4)) {
        if (fread(h + 12, 1, 8, c->file) != 8)
            goto reject;
        c->width = le16(h + 4);
        c->height = le16(h + 6);
        c->fps = le32(h + 8);
        c->fps_den = le32(h + 12);
        c->frames = le32(h + 16);
        c->pixel_size = 3;
        c->header_size = 20;
        if (h[3] == '3' || h[3] == '4') {
            if (fread(h + 20, 1, 4, c->file) != 4 || le32(h + 20) != (h[3] == '4' ? 15u : 0u))
                goto reject;
            c->key_interval = le32(h + 20);
            c->header_size = 24;
        }
        if (c->width > 320 || c->height > 240 || c->fps_den > 100000 ||
            c->fps > (uint64_t)c->fps_den * 60)
            goto reject;
    } else
        goto reject;
    uint64_t frame_size = (uint64_t)c->width * c->height * c->pixel_size;
    uint64_t length = c->header_size + (uint64_t)c->frames * frame_size;
    if (!c->width || !c->height || !c->fps || !c->fps_den || !c->frames || c->frames > 12000 ||
        frame_size > sizeof c->pixels)
        goto reject;
    /* All clip consumers limit videos to one hour. Reject the metadata
       before converting the duration to a 32-bit millisecond counter. */
    if ((uint64_t)c->frames * 1000u * c->fps_den > (uint64_t)3600000u * c->fps)
        goto reject;
    if (c->header_size == 24) {
        c->packed_cap = (unsigned)frame_size + 1;
        c->offsets = malloc((c->frames + 1) * sizeof *c->offsets);
        c->packed = malloc(c->packed_cap);
        if (c->key_interval)
            c->delta = malloc((size_t)frame_size);
        if (!c->offsets || !c->packed || (c->key_interval && !c->delta))
            goto reject;
        uint64_t at = 24 + 4ull * (c->frames + 1);
        /* Read the bounded offset table in bulk; validate every decoded
           little-endian entry exactly as before. */
        if (fread(c->offsets, 4, (size_t)c->frames + 1, c->file) != (size_t)c->frames + 1)
            goto reject;
        for (unsigned i = 0; i <= c->frames; i++) {
            uint32_t off = le32((const unsigned char *)&c->offsets[i]);
            if (i == 0 ? off != at
                       : (off <= c->offsets[i - 1] || off - c->offsets[i - 1] > c->packed_cap))
                goto reject;
            c->offsets[i] = off;
        }
        length = c->offsets[c->frames];
    }
    if (length > 2147483647u || fseek(c->file, 0, SEEK_END) || ftell(c->file) != (long)length)
        goto reject;
    /* Check each mandatory key marker upfront; other block modes validated at decode. */
    if (c->key_interval)
        for (unsigned i = 0; i < c->frames; i += c->key_interval) {
            if (fseek(c->file, (long)c->offsets[i], SEEK_SET) || fread(h, 1, 1, c->file) != 1 ||
                !(h[0] == 0 || h[0] == 1 || h[0] == 4 || h[0] == 5))
                goto reject;
        }
    c->current = UINT32_MAX;
    if (++clip_generation == 0)
        ++clip_generation;
    c->generation = clip_generation;
    return 1;
reject:
    clip_close(c);
    return 0;
}
/* Sequential frames occupy contiguous bytes. Skipping redundant fseek
   preserves stdio read-ahead across adjacent frames and delta chains.
   Mark position unknown on every failure so a retry must seek explicitly. */
static int clip_read_at(Clip *c, uint32_t pos, unsigned char *out, unsigned bytes) {
    if (c->read_offset != pos && fseek(c->file, (long)pos, SEEK_SET)) {
        c->read_offset = UINT32_MAX;
        return 0;
    }
    if (fread(out, 1, bytes, c->file) != bytes) {
        c->read_offset = UINT32_MAX;
        return 0;
    }
    c->read_offset = pos + bytes;
    return 1;
}
static int packed_frame(Clip *c, uint32_t frame, unsigned size) {
    unsigned bytes = c->offsets[frame + 1] - c->offsets[frame];
    if (!bytes || bytes > c->packed_cap || !clip_read_at(c, c->offsets[frame], c->packed, bytes))
        return 0;
    unsigned mode = c->packed[0];
    if (mode == 0) {
        if (bytes != size + 1)
            return 0;
        memcpy(c->pixels, c->packed + 1, size);
        return 1;
    }
    if (!c->key_interval)
        return mode == 1 && lz4_frame_decode(c->packed + 1, bytes - 1, c->pixels, size);
    if (mode > 6 || ((mode == 2 || mode == 3 || mode == 6) && frame % c->key_interval == 0))
        return 0;
    if (mode == 1)
        return lz4_frame_decode(c->packed + 1, bytes - 1, c->pixels, size);
    if (!lz4_frame_decode(c->packed + 1, bytes - 1, c->delta, size))
        return 0;
    unsigned char *d = c->delta, *p = c->pixels;
    if (mode == 2)
        for (unsigned i = 0; i < size; i++)
            p[i] ^= d[i];
    else if (mode == 3)
        for (unsigned i = 0; i < size; i++)
            p[i] = (unsigned char)(p[i] + d[i]);
    else {
        unsigned plane = size / 3;
        if (mode == 5) {
            for (unsigned ch = 0; ch < 3; ch++)
                for (unsigned y = 0; y < c->height; y++) {
                    unsigned at = ch * plane + y * c->width;
                    for (unsigned x = 1; x < c->width; x++)
                        d[at + x] = (unsigned char)(d[at + x] + d[at + x - 1]);
                }
        }
        if (mode == 6)
            for (unsigned i = 0; i < plane; i++)
                for (unsigned ch = 0; ch < 3; ch++)
                    p[i * 3 + ch] = (unsigned char)(p[i * 3 + ch] + d[ch * plane + i]);
        else
            for (unsigned i = 0; i < plane; i++)
                for (unsigned ch = 0; ch < 3; ch++)
                    p[i * 3 + ch] = d[ch * plane + i];
    }
    return 1;
}
int clip_decode_frame(Clip *c, uint32_t frame) {
    if (!c || !c->file || frame >= c->frames)
        return 0;
    if (frame == c->current)
        return 1;
    unsigned size = c->width * c->height * c->pixel_size;
    uint32_t start = frame;
    if (c->key_interval) {
        start = frame - frame % c->key_interval;
        if (c->current != UINT32_MAX && c->current >= start && c->current < frame)
            start = c->current + 1;
    }
    c->current = UINT32_MAX;
    if (c->offsets) {
        for (uint32_t i = start; i <= frame; i++)
            if (!packed_frame(c, i, size))
                return 0;
    } else if (!clip_read_at(c, c->header_size + frame * size, c->pixels, size))
        return 0;
    c->current = frame;
    return 1;
}
uint32_t clip_frame_at_ms(const Clip *c, uint32_t ms) {
    if (!c || !c->file || !c->frames || !c->fps_den)
        return UINT32_MAX;
    uint64_t frame = (uint64_t)ms * c->fps / (1000u * c->fps_den);
    return frame >= c->frames ? c->frames - 1 : (uint32_t)frame;
}
int clip_draw(Clip *c, uint32_t *abgr, int stride, int x, int y, int w, int h, uint32_t ms) {
    if (!c->file || !abgr || x < 0 || y < 0 || y > 4096 || w <= 0 || h <= 0 || h > 4096 ||
        stride <= 0 || stride > 4096 || x >= stride || w > stride - x)
        return 0;
    uint32_t frame = clip_frame_at_ms(c, ms);
    if (!clip_decode_frame(c, frame))
        return 0;
    int out_w = w, out_h = h;
    if (c->pixel_size == 3) {
        if (w * (int)c->height > h * (int)c->width)
            out_w = h * (int)c->width / (int)c->height;
        else
            out_h = w * (int)c->height / (int)c->width;
        if (out_w < 1)
            out_w = 1;
        if (out_h < 1)
            out_h = 1;
    }
    int left = (w - out_w) / 2, top = (h - out_h) / 2;
    /* Compute source x offsets once, and copy repeated nearest-neighbor rows.
       Black bars and RGB565 expansion retain the original exact arithmetic. */
    uint16_t xmap[4096];
    for (int i = 0; i < out_w; i++)
        xmap[i] = (uint16_t)((unsigned)i * c->width / (unsigned)out_w * c->pixel_size);
    unsigned previous = UINT32_MAX;
    uint32_t *last = NULL;
    for (int j = 0; j < h; j++) {
        uint32_t *out = abgr + (y + j) * stride + x;
        if (j < top || j >= top + out_h) {
            for (int i = 0; i < w; i++)
                out[i] = 0xff000000u;
            continue;
        }
        unsigned row = (unsigned)(j - top) * c->height / (unsigned)out_h;
        if (row == previous) {
            memcpy(out, last, (size_t)w * sizeof *out);
            continue;
        }
        previous = row;
        last = out;
        const unsigned char *line = c->pixels + row * c->width * c->pixel_size;
        for (int i = 0; i < left; i++)
            out[i] = 0xff000000u;
        if (c->pixel_size == 3)
            for (int i = 0; i < out_w; i++) {
                const unsigned char *p = line + xmap[i];
                out[left + i] = 0xff000000u | (unsigned)p[2] << 16 | (unsigned)p[1] << 8 | p[0];
            }
        else
            for (int i = 0; i < out_w; i++) {
                const unsigned char *p = line + xmap[i];
                unsigned q = p[0] | (unsigned)p[1] << 8;
                unsigned r = q >> 11, g = (q >> 5) & 63, b = q & 31;
                out[left + i] = 0xff000000u | ((b << 3 | b >> 2) << 16) | ((g << 2 | g >> 4) << 8) |
                                (r << 3 | r >> 2);
            }
        for (int i = left + out_w; i < w; i++)
            out[i] = 0xff000000u;
    }
    return 1;
}
