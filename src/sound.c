#include "sound.h"
#include <limits.h>
#include <errno.h>
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_SIMD
#include "vendor/dr_flac.h"
#include <string.h>
static unsigned rd16(const unsigned char *p) {
    return (unsigned)p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
bool sound_wave(FILE *file, SoundInfo *info) {
    unsigned char buf[16];
    unsigned channels = 0, rate = 0;
    if (!file || !info || fseek(file, 0, SEEK_END) != 0)
        return false;
    long file_size = ftell(file);
    if (file_size < 12 || fseek(file, 0, SEEK_SET) != 0 || fread(buf, 1, 12, file) != 12 ||
        memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4))
        return false;
    uint64_t end = (uint64_t)rd32(buf + 4) + 8;
    if (end > (uint64_t)file_size)
        return false;
    for (uint64_t pos = 12; pos + 8 <= end;) {
        if (fread(buf, 1, 8, file) != 8)
            return false;
        uint32_t size = rd32(buf + 4);
        pos += 8;
        uint64_t next = pos + size + (size & 1u);
        if (next > end || next > LONG_MAX)
            return false;
        if (!memcmp(buf, "fmt ", 4)) {
            if (channels || size < 16 || fread(buf, 1, 16, file) != 16 || rd16(buf) != 1 ||
                rd16(buf + 14) != 16)
                return false;
            channels = rd16(buf + 2);
            rate = rd32(buf + 4);
            if ((channels != 1 && channels != 2) || (rate != 44100 && rate != 48000) ||
                rd16(buf + 12) != 2 * channels || rd32(buf + 8) != 2 * channels * rate)
                return false;
        } else if (!memcmp(buf, "data", 4)) {
            if (!channels || !size || size % (2 * channels))
                return false;
            *info = (SoundInfo){rate, channels, size / (2 * channels)};
            return true;
        }
        if (fseek(file, (long)next, SEEK_SET) != 0)
            return false;
        pos = next;
    }
    return false;
}
unsigned sound_pcm_fill(FILE *f, long off, size_t frame, uint32_t count, uint32_t *left, bool loop,
                        unsigned char *pcm, unsigned wanted) {
    if (!f || off < 0 || !left || !count || *left > count || !pcm || (frame != 2 && frame != 4) ||
        wanted > 4096)
        return 0;
    unsigned filled = 0;
    while (filled < wanted) {
        if (!*left) {
            if (!loop || fseek(f, off, SEEK_SET))
                break;
            *left = count;
        }
        unsigned n = *left < wanted - filled ? *left : wanted - filled;
        size_t got = fread(pcm + (size_t)filled * frame, frame, n, f);
        *left -= (uint32_t)got;
        filled += (unsigned)got;
        if (got != n)
            break;
    }
    return filled;
}

/* Preflight native FLAC metadata before invoking the general-purpose decoder.
   No unbounded metadata parsing, no Ogg, no unsupported PCM shape. */
static uint32_t big(const unsigned char *p, unsigned n) {
    uint32_t v = 0;
    while (n--)
        v = (v << 8) | *p++;
    return v;
}
static bool flac_metadata(FILE *f, SoundInfo *out) {
    unsigned char h[38];
    if (fseek(f, 0, SEEK_END))
        return false;
    long size = ftell(f);
    if (size < 42 || fseek(f, 0, SEEK_SET) || fread(h, 1, 8, f) != 8 || memcmp(h, "fLaC", 4) ||
        (h[4] & 127) != 0 || big(h + 5, 3) != 34 || fread(h + 4, 1, 34, f) != 34)
        return false;
    unsigned last;
    const unsigned char *p = h + 4;
    unsigned min = big(p, 2), max = big(p + 2, 2);
    uint64_t v = ((uint64_t)big(p + 10, 4) << 32) | big(p + 14, 4);
    unsigned rate = (unsigned)(v >> 44), channels = (unsigned)((v >> 41) & 7) + 1,
             bits = (unsigned)((v >> 36) & 31) + 1;
    uint64_t frames = v & UINT64_C(0xfffffffff);
    if (min < 16 || max < min || max > 16384 || (rate != 44100 && rate != 48000) || channels > 2 ||
        bits != 16 || !frames || frames > 172800000u)
        return false;
    /* Re-read just the first metadata header; consume only declared, bounded blocks. */
    if (fseek(f, 4, SEEK_SET) || fread(h, 1, 4, f) != 4)
        return false;
    last = h[0] & 128;
    unsigned blocks = 1;
    long at = 42;
    if (fseek(f, at, SEEK_SET))
        return false;
    while (!last) {
        if (++blocks > 64 || at > 1048576 - 4 || fread(h, 1, 4, f) != 4)
            return false;
        uint32_t n = big(h + 1, 3);
        last = h[0] & 128;
        if ((h[0] & 127) == 0 || (h[0] & 127) > 6 || n > 1048576u - (unsigned)at - 4 ||
            at + 4 + (long)n >= size)
            return false;
        at += 4 + (long)n;
        if (fseek(f, at, SEEK_SET))
            return false;
    }
    if (at >= size || fseek(f, 0, SEEK_SET))
        return false;
    *out = (SoundInfo){rate, channels, (uint32_t)frames};
    return true;
}
static size_t flac_read(void *u, void *b, size_t n) {
    return fread(b, 1, n, (FILE *)u);
}
static drflac_bool32 flac_seek(void *u, int n, drflac_seek_origin origin) {
    int whence = origin == DRFLAC_SEEK_SET   ? SEEK_SET
                 : origin == DRFLAC_SEEK_CUR ? SEEK_CUR
                                             : SEEK_END;
    return fseek((FILE *)u, n, whence) == 0;
}
static drflac_bool32 flac_tell(void *u, drflac_int64 *p) {
    long n = ftell((FILE *)u);
    if (n < 0)
        return 0;
    *p = n;
    return 1;
}
void sound_reader_close(SoundReader *r) {
    if (!r)
        return;
    if (r->flac)
        drflac_close((drflac *)r->flac);
    if (r->file)
        fclose(r->file);
    memset(r, 0, sizeof *r);
}
int sound_reader_open(SoundReader *r, const char *path) {
    if (!r)
        return -1;
    memset(r, 0, sizeof *r);
    if (!path || !path[0] || strlen(path) >= 640)
        return -1;
    FILE *f = fopen(path, "rb");
    size_t n = strlen(path);
    bool compressed = n >= 5 && !strcmp(path + n - 5, ".flac");
    if (!f) {
        if (errno != ENOENT)
            return -1;
        if (n < 4 || strcmp(path + n - 4, ".wav"))
            return 0;
        char alt[641];
        memcpy(alt, path, n - 4);
        memcpy(alt + n - 4, ".flac", 6);
        f = fopen(alt, "rb");
        if (!f)
            return errno == ENOENT ? 0 : -1;
        compressed = true;
    }
    r->file = f;
    if (compressed) {
        if (!flac_metadata(f, &r->info))
            goto invalid;
        drflac *d = drflac_open(flac_read, flac_seek, flac_tell, f, NULL);
        if (!d)
            goto invalid;
        r->flac = d;
        if (d->sampleRate != r->info.rate || d->channels != r->info.channels ||
            d->bitsPerSample != 16 || d->totalPCMFrameCount != r->info.frames)
            goto invalid;
    } else {
        if (!sound_wave(f, &r->info) || r->info.frames > 172800000u)
            goto invalid;
        r->data_offset = ftell(f);
        if (r->data_offset < 0)
            goto invalid;
    }
    return 1;
invalid:
    sound_reader_close(r);
    return -1;
}
int sound_read_info(const char *path, SoundInfo *info) {
    if (!info)
        return -1;
    SoundReader r;
    int ok = sound_reader_open(&r, path);
    if (ok == 1) {
        *info = r.info;
        sound_reader_close(&r);
    }
    return ok;
}
unsigned sound_reader_read(SoundReader *r, int16_t *out, unsigned wanted) {
    if (!r || !r->file || !out || wanted > 8192 || r->position > r->info.frames)
        return 0;
    unsigned left = r->info.frames - r->position, n = wanted < left ? wanted : left;
    if (!n)
        return 0;
    size_t got = r->flac ? (size_t)drflac_read_pcm_frames_s16((drflac *)r->flac, n, out)
                         : fread(out, 2u * r->info.channels, n, r->file);
    if (got > n)
        return 0;
    r->position += (uint32_t)got;
    return (unsigned)got;
}
bool sound_reader_seek(SoundReader *r, uint32_t frame) {
    if (!r || !r->file || frame > r->info.frames)
        return false;
    bool ok;
    if (r->flac) {
        /* End-position is represented without a decoder seek; next seek
           to a real frame repositions the decoder from any prior position. */
        ok = frame == r->info.frames || drflac_seek_to_pcm_frame((drflac *)r->flac, frame);
    } else {
        uint64_t offset = (uint64_t)r->data_offset + (uint64_t)frame * 2u * r->info.channels;
        ok = offset <= LONG_MAX && fseek(r->file, (long)offset, SEEK_SET) == 0;
    }
    if (ok)
        r->position = frame;
    return ok;
}
unsigned sound_reader_fill(SoundReader *r, bool loop, int16_t *out, unsigned wanted) {
    if (!r || !r->file || !out || wanted > 8192)
        return 0;
    unsigned filled = 0;
    while (filled < wanted) {
        if (r->position == r->info.frames) {
            if (!loop || !sound_reader_seek(r, 0))
                break;
        }
        unsigned n = sound_reader_read(r, out + (size_t)filled * r->info.channels, wanted - filled);
        if (!n)
            break;
        filled += n;
    }
    return filled;
}
#ifdef __vita__
#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
/* File IO/decompression and blocking port submission must not share a
   deadline. 8 x 1024 frames = 171ms of PCM at 48kHz, 32KiB per stereo
   stream; output starts after 4 queued blocks (or all of a short cue).
   Queue indices are monotonic SPSC counters. Only the producer accesses
   reader state; only the consumer submits/releases the audio port. */
#define BLOCK_FRAMES 1024
#define QUEUE_BLOCKS 8
#define PLAY_BUFFERS 4
#define PREBUFFER_BLOCKS QUEUE_BLOCKS
#define COLD_PRIME_BLOCKS 2
#define AUDIO_POLL_US 1000
typedef struct {
    SoundReader reader;
    int port, halt, paused, loop, active;
    int producer_done, decode_failed;
    unsigned write_pos, read_pos;
    unsigned underruns, submitted, highwater;
    unsigned output_calls, output_max_us, last_output_us, late_outputs;
    unsigned rest_min, rest_max, rest_errors;
    unsigned played, prime_frames, startup_delay_us, first_output_us;
    int started;
    uint64_t startup_us;
    int last_output_error;
    int configured_rate, configured_frames, configured_mode;
    unsigned channels;
    const char *error_stage;
    int error_code, error_errno, error_port_primary;
    unsigned error_rate, error_channels;
    int error_flac;
    SceUID decoder, worker;
    int16_t pcm[QUEUE_BLOCKS][2 * BLOCK_FRAMES] __attribute__((aligned(64)));
    unsigned valid[QUEUE_BLOCKS];
    /* AudioOut retains a supplied buffer after accepting it on physical
       devices. Never let the decoder recycle memory still owned by the
       hardware. These four dedicated playback slots rotate independently. */
    int16_t play[PLAY_BUFFERS][2 * BLOCK_FRAMES] __attribute__((aligned(64)));
} Playback;
static Playback foreground = {.decoder = -1, .worker = -1}, theme = {.decoder = -1, .worker = -1};
/* 0 unprimed, 1 first output claims startup, 2 cold path warmed. No
   repeated pre-roll on normal scenes, and no data is changed. */
static int cold_state;
#define GET(p, x) __atomic_load_n(&(p)->x, __ATOMIC_ACQUIRE)
#define PUT(p, x, v) __atomic_store_n(&(p)->x, (v), __ATOMIC_RELEASE)
static unsigned buffered(Playback *p) {
    return GET(p, write_pos) - GET(p, read_pos);
}
static int decode_audio(SceSize size, void *arg) {
    if (size != sizeof(Playback *) || !arg)
        return -1;
    Playback *p = *(Playback **)arg;
    const size_t frame = 4; /* hardware submission is always stereo PCM16 */
    while (!GET(p, halt)) {
        unsigned w = GET(p, write_pos), r = GET(p, read_pos);
        if (w - r >= QUEUE_BLOCKS) {
            sceKernelDelayThread(AUDIO_POLL_US);
            continue;
        }
        unsigned at = w % QUEUE_BLOCKS;
        unsigned n = sound_reader_fill(&p->reader, p->loop, p->pcm[at], BLOCK_FRAMES);
        if (!n) {
            if (p->loop || p->reader.position < p->reader.info.frames)
                PUT(p, decode_failed, 1);
            break;
        }
        if (n < BLOCK_FRAMES && (p->loop || p->reader.position < p->reader.info.frames))
            PUT(p, decode_failed, 1);
        /* Mono originals remain mono content. Duplicate the exact signed
           sample into both stereo channels, from the end to avoid
           overwriting unread mono values. No resampling or time change.
           The hardware port is stereo even for original mono XA; this
           avoids a device-specific MAIN mono allocation/format path. */
        if (p->channels == 1)
            for (unsigned j = n; j > 0; j--) {
                int16_t v = p->pcm[at][j - 1];
                p->pcm[at][2 * j - 2] = v;
                p->pcm[at][2 * j - 1] = v;
            }
        memset((unsigned char *)p->pcm[at] + n * frame, 0, (BLOCK_FRAMES - n) * frame);
        p->valid[at] = n;
        /* Publish completed PCM and valid frame count before the index. */
        PUT(p, write_pos, w + 1);
        unsigned q = w + 1 - r;
        if (q > GET(p, highwater))
            PUT(p, highwater, q);
        if (n < BLOCK_FRAMES)
            break;
    }
    sound_reader_close(&p->reader);
    PUT(p, producer_done, 1);
    return 0;
}
static unsigned elapsed_us(uint64_t start, uint64_t end) {
    uint64_t us = end - start;
    return us > UINT32_MAX ? UINT32_MAX : (unsigned)us;
}
/* Observed device frames are bounded and monotonic; RestSample is a
   point observation of queued output frames, not a precise DAC cursor.
   Source playhead excludes priming silence and final padded zeros. */
static void update_played(Playback *p, int rest) {
    unsigned actual = GET(p, submitted), old = GET(p, played);
    uint64_t accepted = (uint64_t)GET(p, output_calls) * BLOCK_FRAMES + GET(p, prime_frames);
    uint64_t prime = GET(p, prime_frames), used = 0;
    if (rest >= 0 && (uint64_t)rest <= accepted)
        used = accepted - (unsigned)rest;
    else if (accepted >= BLOCK_FRAMES)
        used = accepted - BLOCK_FRAMES;
    uint64_t content = used > prime ? used - prime : 0;
    unsigned frames = content > actual ? actual : (unsigned)content;
    if (frames > old)
        PUT(p, played, frames);
}
static int run_audio(SceSize size, void *arg) {
    if (size != sizeof(Playback *) || !arg)
        return -1;
    Playback *p = *(Playback **)arg;
    int started = 0, starving = 0;
    unsigned play_next = 0;
    uint64_t last_end = 0;
    int cold_owner = 0;
    while (!GET(p, halt)) {
        if (GET(p, paused)) {
            last_end = 0;
            sceKernelDelayThread(AUDIO_POLL_US);
            continue;
        }
        unsigned pending = buffered(p);
        int done = GET(p, producer_done);
        if (!pending && done) {
            /* An acquire of producer_done follows the last PCM publication.
               Reload indices, not stale pending, before concluding EOF. */
            pending = buffered(p);
            if (!pending)
                break;
        }
        if (!started && pending < PREBUFFER_BLOCKS && !done) {
            sceKernelDelayThread(AUDIO_POLL_US);
            continue;
        }
        if (!started && pending) {
            int state = __atomic_load_n(&cold_state, __ATOMIC_ACQUIRE);
            if (state == 0) {
                int expected = 0;
                cold_owner = __atomic_compare_exchange_n(&cold_state, &expected, 1, 0,
                                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
                if (!cold_owner)
                    state = expected;
            }
            if (!cold_owner && state == 1) {
                sceKernelDelayThread(AUDIO_POLL_US);
                continue;
            }
            if (cold_owner) {
                /* Prime the first physical output with zero samples, on
                   the same protected rotating buffers as real audio.
                   This is hardware lead-in, not a source edit: no PCM
                   frames are consumed and the source clock stays at 0.
                   Do not drain between silence and the real first block. */
                for (unsigned i = 0; i < COLD_PRIME_BLOCKS && !GET(p, halt); i++) {
                    int16_t *silence = p->play[play_next];
                    memset(silence, 0, sizeof p->play[0]);
                    int rc = sceAudioOutOutput(p->port, silence);
                    if (rc < 0) {
                        PUT(p, last_output_error, rc);
                        PUT(p, decode_failed, 1);
                        PUT(p, halt, 1);
                        break;
                    }
                    __atomic_add_fetch(&p->prime_frames, BLOCK_FRAMES, __ATOMIC_RELAXED);
                    play_next = (play_next + 1) % PLAY_BUFFERS;
                }
                if (GET(p, halt))
                    break;
                if (GET(p, paused)) {
                    /* A pause while priming must not block the other lane
                       indefinitely. Drain silent lead-in before claiming
                       warmed, and keep source clock at zero. */
                    int rc = sceAudioOutOutput(p->port, NULL);
                    if (rc < 0) {
                        PUT(p, last_output_error, rc);
                        PUT(p, decode_failed, 1);
                        PUT(p, halt, 1);
                        break;
                    }
                    __atomic_store_n(&cold_state, 2, __ATOMIC_RELEASE);
                    cold_owner = 0;
                    continue;
                }
                /* Keep ownership until first real output has been accepted:
                   the second silent block may still be playing now. */
            }
        }
        if (!pending) {
            if (started && !starving) {
                __atomic_add_fetch(&p->underruns, 1, __ATOMIC_RELAXED);
                starving = 1;
            }
            /* Never discard real PCM to conceal a hardware scheduling gap.
               Recover naturally; count a single starvation episode. */
            sceKernelDelayThread(AUDIO_POLL_US);
            continue;
        }
        starving = 0;
        unsigned r = GET(p, read_pos), at = r % QUEUE_BLOCKS;
        unsigned valid = p->valid[at];
        int16_t *output = p->play[play_next];
        memcpy(output, p->pcm[at], sizeof p->play[0]);
        /* Ring can now be reused, but output memory is reserved for three
           more accepted output calls. Physical Vita can retain the PCM
           pointer after sceAudioOutOutput returns; resetting a full
           ring's read index directly after submission corrupted samples. */
        PUT(p, read_pos, r + 1);
        uint64_t before = sceKernelGetProcessTimeWide();
        if (last_end && before - last_end > 40000u)
            __atomic_add_fetch(&p->late_outputs, 1, __ATOMIC_RELAXED);
        int rc = sceAudioOutOutput(p->port, output);
        uint64_t after = sceKernelGetProcessTimeWide();
        last_end = after;
        unsigned elapsed = elapsed_us(before, after);
        PUT(p, last_output_us, elapsed);
        if (elapsed > GET(p, output_max_us))
            PUT(p, output_max_us, elapsed);
        if (rc < 0) {
            PUT(p, last_output_error, rc);
            PUT(p, decode_failed, 1);
            PUT(p, halt, 1);
            break;
        }
        __atomic_add_fetch(&p->submitted, valid, __ATOMIC_RELAXED);
        __atomic_add_fetch(&p->output_calls, 1, __ATOMIC_RELAXED);
        if (!started) {
            started = 1;
            PUT(p, first_output_us, elapsed);
            PUT(p, startup_delay_us, elapsed_us(p->startup_us, after));
            PUT(p, started, 1);
            /* Acceptance of the real block follows the preceding silent
               lead-in; only now may a coincident other lane start. */
            if (cold_owner) {
                __atomic_store_n(&cold_state, 2, __ATOMIC_RELEASE);
                cold_owner = 0;
            }
        }
        /* RestSample is observational only; zero is not proof of an
           audible dropout, and the API itself paces playback. */
        int rest = sceAudioOutGetRestSample(p->port);
        if (rest < 0)
            __atomic_add_fetch(&p->rest_errors, 1, __ATOMIC_RELAXED);
        else {
            if ((unsigned)rest < GET(p, rest_min))
                PUT(p, rest_min, (unsigned)rest);
            if ((unsigned)rest > GET(p, rest_max))
                PUT(p, rest_max, (unsigned)rest);
        }
        update_played(p, rest);
        play_next = (play_next + 1) % PLAY_BUFFERS;
    }
    if (cold_owner)
        __atomic_store_n(&cold_state, 0, __ATOMIC_RELEASE);
    if (!GET(p, halt)) {
        int rc = sceAudioOutOutput(p->port, NULL);
        if (rc >= 0)
            PUT(p, played, GET(p, submitted));
        else {
            PUT(p, last_output_error, rc);
            PUT(p, decode_failed, 1);
        }
    }
    sceAudioOutReleasePort(p->port);
    PUT(p, active, 0);
    return 0;
}
static void join(SceUID *thread) {
    if (*thread < 0)
        return;
    sceKernelWaitThreadEnd(*thread, NULL, NULL);
    sceKernelDeleteThread(*thread);
    *thread = -1;
}
static void stop(Playback *p) {
    PUT(p, halt, 1);
    join(&p->worker);
    join(&p->decoder);
}
/* Dedicated user cores and higher relative priority reduce contention with
   the software renderer. Fallback retains SDK-default settings if firmware
   rejects a requested priority/affinity. Never use the reserved system CPU. */
static SceUID create_worker(const char *name, SceKernelThreadEntry entry, int priority,
                            int affinity) {
    SceUID t = sceKernelCreateThread(name, entry, priority, 0x10000, 0, affinity, NULL);
    if (t < 0)
        t = sceKernelCreateThread(name, entry, 0x10000100, 0x10000, 0, 0, NULL);
    return t;
}
static bool start_failed(Playback *p, const char *stage, int code) {
    p->error_stage = stage;
    p->error_code = code;
    p->error_errno = errno;
    return false;
}
static bool start_play(Playback *p, const char *path, bool loop, bool half) {
    /* Interface effects can be absent in a partial import. Validate/open
       once into an independent reader; only replace the previous effect
       if the new source is valid. Ordinary media/theme preserve their
       stop-before-open behavior. This avoids a duplicate filesystem open
       and FLAC initialization on every cursor/motion cue. */
    bool effect = half && !loop;
    if (!effect)
        stop(p);
    p->error_stage = NULL;
    p->error_code = p->error_errno = p->error_port_primary = 0;
    p->error_rate = p->error_channels = 0;
    p->error_flac = 0;
    errno = 0;
    SoundReader next;
    int opened = sound_reader_open(&next, path);
    if (opened != 1)
        return start_failed(p, "reader", opened);
    if (effect)
        stop(p);
    p->reader = next;
    SoundInfo info = p->reader.info;
    p->error_rate = info.rate;
    p->error_channels = info.channels;
    p->error_flac = p->reader.flac != NULL;
    if (loop && info.rate != 48000) {
        sound_reader_close(&p->reader);
        return start_failed(p, "rate", -1);
    }
    int kind =
        loop || info.rate != 48000 ? SCE_AUDIO_OUT_PORT_TYPE_BGM : SCE_AUDIO_OUT_PORT_TYPE_MAIN;
    int mode = SCE_AUDIO_OUT_MODE_STEREO;
    int port = sceAudioOutOpenPort(kind, BLOCK_FRAMES, (int)info.rate, mode);
    /* MAIN can be exhausted/busy on firmware even though the archive is
       valid. A foreground-only BGM fallback is lossless at the same rate
       and channel mode, but only when the real theme has stopped. */
    if (port < 0 && !loop && kind == SCE_AUDIO_OUT_PORT_TYPE_MAIN && !GET(&theme, active) &&
        ((unsigned)port == 0x80260002u || (unsigned)port == 0x80260005u)) {
        p->error_port_primary = port;
        port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, BLOCK_FRAMES, (int)info.rate, mode);
    }
    if (port < 0) {
        sound_reader_close(&p->reader);
        return start_failed(p, "port", port);
    }
    if (half) {
        int vol[2] = {SCE_AUDIO_OUT_MAX_VOL / 2, SCE_AUDIO_OUT_MAX_VOL / 2};
        int rc = sceAudioOutSetVolume(port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH,
                                      vol);
        if (rc < 0) {
            sceAudioOutReleasePort(port);
            sound_reader_close(&p->reader);
            return start_failed(p, "volume", rc);
        }
    }
    p->port = port;
    p->loop = loop;
    p->channels = info.channels;
    p->configured_frames = sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_LEN);
    p->configured_rate = sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_FREQ);
    p->configured_mode = sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_MODE);
    PUT(p, halt, 0);
    PUT(p, paused, 0);
    PUT(p, producer_done, 0);
    PUT(p, decode_failed, 0);
    PUT(p, write_pos, 0);
    PUT(p, read_pos, 0);
    PUT(p, underruns, 0);
    PUT(p, submitted, 0);
    PUT(p, highwater, 0);
    PUT(p, output_calls, 0);
    PUT(p, output_max_us, 0);
    PUT(p, last_output_us, 0);
    PUT(p, late_outputs, 0);
    PUT(p, rest_min, UINT32_MAX);
    PUT(p, rest_max, 0);
    PUT(p, rest_errors, 0);
    PUT(p, last_output_error, 0);
    PUT(p, started, 0);
    PUT(p, played, 0);
    PUT(p, prime_frames, 0);
    PUT(p, startup_delay_us, 0);
    PUT(p, first_output_us, 0);
    p->startup_us = sceKernelGetProcessTimeWide();
    PUT(p, active, 1);
    p->decoder = create_worker(loop ? "ThemeDecode" : "SoundDecode", decode_audio, 0x100000f0,
                               SCE_KERNEL_CPU_MASK_USER_2);
    if (p->decoder >= 0) {
        Playback *arg = p;
        int rc = sceKernelStartThread(p->decoder, sizeof arg, &arg);
        if (rc >= 0) {
            p->worker = create_worker(loop ? "ThemeOutput" : "SoundOutput", run_audio, 0x100000e0,
                                      SCE_KERNEL_CPU_MASK_USER_1);
            if (p->worker >= 0) {
                rc = sceKernelStartThread(p->worker, sizeof arg, &arg);
                if (rc >= 0)
                    return true;
                (void)start_failed(p, "out-start", rc);
                sceKernelDeleteThread(p->worker);
                p->worker = -1;
            } else
                (void)start_failed(p, "out-create", p->worker);
            PUT(p, halt, 1);
            join(&p->decoder);
        } else {
            (void)start_failed(p, "dec-start", rc);
            sceKernelDeleteThread(p->decoder);
            p->decoder = -1;
            sound_reader_close(&p->reader);
        }
    } else {
        (void)start_failed(p, "dec-create", p->decoder);
        sound_reader_close(&p->reader);
    }
    PUT(p, active, 0);
    sceAudioOutReleasePort(port);
    return false;
}
bool sound_start(const char *path) {
    return start_play(&foreground, path, false, false);
}
bool sound_effect_start(const char *path) {
    return start_play(&foreground, path, false, true);
}
void sound_stop(void) {
    stop(&foreground);
}
void sound_pause(bool pause) {
    PUT(&foreground, paused, pause);
}
bool sound_theme_start(const char *path) {
    return start_play(&theme, path, true, true);
}
void sound_theme_stop(void) {
    stop(&theme);
}
void sound_theme_pause(bool pause) {
    PUT(&theme, paused, pause);
}
int sound_theme_state(void) {
    return !GET(&theme, active) ? 0 : GET(&theme, paused) ? 2 : 1;
}
void sound_last_error(bool background, char *out, size_t cap) {
    if (!out || !cap)
        return;
    Playback *p = background ? &theme : &foreground;
    if (!p->error_stage) {
        out[0] = 0;
        return;
    }
    /* A compact prefix fits the Vita notice renderer. For reader failures
       errno distinguishes a second open/permission/storage failure. */
    snprintf(out, cap, "Audio %s %08X E%d %u/%u->2 %s", p->error_stage, (unsigned)p->error_code,
             p->error_errno, p->error_rate, p->error_channels, p->error_flac ? "FLAC" : "WAV");
}
void sound_stats(bool background, SoundStats *out) {
    if (!out)
        return;
    Playback *p = background ? &theme : &foreground;
    /* Nonblocking diagnostic: occupancy is approximate during concurrent
       slot publication/consumption, clamped to the physical ring. */
    unsigned q = buffered(p);
    if (q > QUEUE_BLOCKS)
        q = QUEUE_BLOCKS;
    *out = (SoundStats){.active = GET(p, active),
                        .paused = GET(p, paused),
                        .failed = GET(p, decode_failed),
                        .underruns = GET(p, underruns),
                        .submitted_frames = GET(p, submitted),
                        .queued_blocks = q,
                        .highwater_blocks = GET(p, highwater),
                        .output_calls = GET(p, output_calls),
                        .output_max_us = GET(p, output_max_us),
                        .last_output_us = GET(p, last_output_us),
                        .late_outputs = GET(p, late_outputs),
                        .rest_min = GET(p, rest_min),
                        .rest_max = GET(p, rest_max),
                        .rest_errors = GET(p, rest_errors),
                        .last_output_error = GET(p, last_output_error),
                        .configured_frames = p->configured_frames,
                        .configured_rate = p->configured_rate,
                        .configured_mode = p->configured_mode,
                        .started = GET(p, started),
                        .played_frames = GET(p, played),
                        .prime_frames = GET(p, prime_frames),
                        .startup_delay_us = GET(p, startup_delay_us),
                        .first_output_us = GET(p, first_output_us)};
}
#else
/* Host tests verify path and lifecycle, not audio output. */
bool sound_start(const char *path) {
    (void)path;
    return false;
}
bool sound_effect_start(const char *path) {
    return sound_start(path);
}
void sound_stop(void) {
}
void sound_pause(bool pause) {
    (void)pause;
}
static int theme_state;
bool sound_theme_start(const char *path) {
    theme_state = 0;
    SoundInfo info;
    bool ok = sound_read_info(path, &info) == 1 && info.rate == 48000;
    if (ok)
        theme_state = 1;
    return ok;
}
void sound_theme_stop(void) {
    theme_state = 0;
}
void sound_theme_pause(bool pause) {
    if (theme_state)
        theme_state = pause ? 2 : 1;
}
int sound_theme_state(void) {
    return theme_state;
}
void sound_stats(bool background, SoundStats *out) {
    if (out) {
        memset(out, 0, sizeof *out);
        out->active = background && theme_state != 0;
        out->paused = background && theme_state == 2;
    }
}
void sound_last_error(bool background, char *out, size_t cap) {
    (void)background;
    if (out && cap)
        out[0] = 0;
}
#endif
void sound_shutdown(void) {
    sound_stop();
    sound_theme_stop();
}
