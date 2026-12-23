#include "vita_movie.h"
#include "nv12.h"
#include <stdio.h>
#include <string.h>
#ifdef __vita__
#include <psp2/avplayer.h>
#include <psp2/sysmodule.h>
#include <psp2/kernel/sysmem.h>
#include <malloc.h>
#include <stdlib.h>

/* The public vitaGL video_playback example uses physically contiguous
 * non-cacheable frame buffers and SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC1.
 * We own and track every frame allocation, reject unknown dimensions, and
 * immediately copy only known aligned 320x240 NV12 into CPU display pixels.
 * This is opt-in diagnostics, not proof of a particular firmware ABI. */
static void *cpu_alloc(void *arg, uint32_t align, uint32_t size) {
    (void)arg;
    if (align < sizeof(void *))
        align = sizeof(void *);
    if (align & (align - 1u) || !size || size > 64u * 1024u * 1024u)
        return NULL;
    return memalign(align, size);
}
static void cpu_free(void *arg, void *p) {
    (void)arg;
    free(p);
}
static void *frame_alloc(void *arg, uint32_t align, uint32_t size) {
    VitaMovie *m = arg;
    if (!m || !size || size > 32u * 1024u * 1024u || !align || (align & (align - 1u)) ||
        align > 0x100000u)
        return NULL;
    for (unsigned i = 0; i < 16; i++) {
        VitaFrameSlot *s = &m->frames[i];
        unsigned expected = 0;
        if (!__atomic_compare_exchange_n(&s->claimed, &expected, 1, 0, __ATOMIC_ACQ_REL,
                                         __ATOMIC_ACQUIRE))
            continue;
        unsigned bytes = (size + 0xfffffu) & ~0xfffffu;
        SceUID uid = sceKernelAllocMemBlock(
            "LVAvFrame", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, bytes, NULL);
        void *p = NULL;
        if (uid < 0 || sceKernelGetMemBlockBase(uid, &p) < 0 || !p ||
            ((uintptr_t)p & (align - 1))) {
            if (uid >= 0)
                sceKernelFreeMemBlock(uid);
            __atomic_store_n(&s->claimed, 0, __ATOMIC_RELEASE);
            return NULL;
        }
        s->size = size;
        s->uid = uid;
        __atomic_store_n(&s->base, p, __ATOMIC_RELEASE);
        return p;
    }
    return NULL;
}
static void frame_free(void *arg, void *p) {
    VitaMovie *m = arg;
    if (!m || !p)
        return;
    for (unsigned i = 0; i < 16; i++) {
        VitaFrameSlot *s = &m->frames[i];
        void *expected = p;
        if (__atomic_compare_exchange_n(&s->base, &expected, NULL, 0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE)) {
            sceKernelFreeMemBlock(s->uid);
            s->size = 0;
            __atomic_store_n(&s->claimed, 0, __ATOMIC_RELEASE);
            return;
        }
    }
}
static unsigned frame_bytes(const VitaMovie *m, const unsigned char *p) {
    uintptr_t address = (uintptr_t)p;
    for (unsigned i = 0; i < 16; i++) {
        const VitaFrameSlot *s = &m->frames[i];
        uintptr_t start = (uintptr_t)__atomic_load_n(&s->base, __ATOMIC_ACQUIRE);
        if (start && address >= start && address - start < s->size)
            return s->size - (unsigned)(address - start);
    }
    return 0;
}
void vita_movie_close(VitaMovie *movie) {
    if (!movie)
        return;
    if (movie->opened) {
        sceAvPlayerStop(movie->handle);
        sceAvPlayerClose(movie->handle);
    }
    for (unsigned i = 0; i < 16; i++) {
        void *p = __atomic_load_n(&movie->frames[i].base, __ATOMIC_ACQUIRE);
        if (p)
            frame_free(movie, p);
    }
    if (movie->owns_module)
        sceSysmoduleUnloadModule(SCE_SYSMODULE_AVPLAYER);
    movie->opened = 0;
    movie->owns_module = 0;
}
VitaMovieStatus vita_movie_probe_open(VitaMovie *movie, const char *local_path) {
    if (!movie || !local_path)
        return VM_INVALID_PATH;
    vita_movie_close(movie);
    /* No URL paths or runtime downloading. Restrict the diagnostic to
       unbundled local user content on the application data partition. */
    if (strncmp(local_path, "ux0:data/lvportlab/", 19) || strstr(local_path, "..") ||
        strchr(local_path + 19, ':') || strchr(local_path, '\\'))
        return VM_INVALID_PATH;
    FILE *probe = fopen(local_path, "rb");
    if (!probe)
        return VM_INVALID_PATH;
    fclose(probe);
    movie->system_result = sceSysmoduleIsLoaded(SCE_SYSMODULE_AVPLAYER);
    if (movie->system_result < 0) {
        movie->system_result = sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER);
        if (movie->system_result < 0)
            return VM_SYSTEM_ERROR;
        movie->owns_module = 1;
    }
    SceAvPlayerInitData config = {0};
    config.memoryReplacement.objectPointer = movie;
    config.memoryReplacement.allocate = cpu_alloc;
    config.memoryReplacement.deallocate = cpu_free;
    config.memoryReplacement.allocateTexture = frame_alloc;
    config.memoryReplacement.deallocateTexture = frame_free;
    config.basePriority = 0xa0;
    config.numOutputVideoFrameBuffers = 3;
    config.autoStart = 1;
    movie->handle = sceAvPlayerInit(&config);
    movie->system_result = movie->handle;
    if (movie->handle < 0) {
        vita_movie_close(movie);
        return VM_SYSTEM_ERROR;
    }
    movie->opened = 1;
    movie->system_result = sceAvPlayerAddSource(movie->handle, local_path);
    if (movie->system_result < 0) {
        vita_movie_close(movie);
        return VM_SOURCE_REJECTED;
    }
    return VM_OK;
}
int vita_movie_pause(VitaMovie *movie, int paused) {
    if (!movie || !movie->opened)
        return 0;
    movie->system_result =
        paused ? sceAvPlayerPause(movie->handle) : sceAvPlayerResume(movie->handle);
    return movie->system_result >= 0;
}
int vita_movie_poll(VitaMovie *movie, uint64_t *clock_ms, uint64_t *pts, unsigned *width,
                    unsigned *height) {
    if (!movie || !movie->opened || !clock_ms || !pts || !width || !height)
        return -1;
    if (!sceAvPlayerIsActive(movie->handle))
        return 0;
    *clock_ms = sceAvPlayerCurrentTime(movie->handle);
    SceAvPlayerFrameInfo frame = {0};
    /* Never dereference raw decoder buffers: the public header does not
       identify plane layout, row strides, or the readable allocation. */
    if (!sceAvPlayerGetVideoData(movie->handle, &frame))
        return 1;
    *pts = frame.timeStamp;
    *width = frame.details.video.width;
    *height = frame.details.video.height;
    return 2;
}
int vita_movie_visual(VitaMovie *m, VitaVisualInfo *info, uint32_t *out, unsigned stride,
                      unsigned w, unsigned h, int bt709) {
    if (!m || !m->opened || !info || !out)
        return -1;
    memset(info, 0, sizeof *info);
    if (!sceAvPlayerIsActive(m->handle))
        return 0;
    info->clock = sceAvPlayerCurrentTime(m->handle);
    SceAvPlayerFrameInfo a = {0};
    /* Drain and report decoded PCM metadata only; audio output remains
       intentionally unverified until firmware/format checks are run. */
    if (sceAvPlayerGetAudioData(m->handle, &a)) {
        info->audio_bytes = a.details.audio.size;
        info->audio_rate = a.details.audio.sampleRate;
        info->audio_channels = a.details.audio.channelCount;
    }
    SceAvPlayerFrameInfo frame = {0};
    if (!sceAvPlayerGetVideoData(m->handle, &frame))
        return 1;
    info->pts = frame.timeStamp;
    info->width = frame.details.video.width;
    info->height = frame.details.video.height;
    info->allocation_bytes = frame_bytes(m, frame.pData);
    if (info->width != 320 || info->height != 240 || info->allocation_bytes < 320u * 240u * 3u / 2u)
        return -2;
    return nv12_abgr(frame.pData, info->allocation_bytes, 320, 240, 320, bt709, out, stride, w, h)
               ? 2
               : -2;
}
#else
void vita_movie_close(VitaMovie *movie) {
    if (movie)
        memset(movie, 0, sizeof *movie);
}
VitaMovieStatus vita_movie_probe_open(VitaMovie *movie, const char *local_path) {
    if (!movie || !local_path)
        return VM_INVALID_PATH;
    vita_movie_close(movie);
    return VM_UNAVAILABLE;
}
int vita_movie_pause(VitaMovie *movie, int paused) {
    (void)movie;
    (void)paused;
    return 0;
}
int vita_movie_poll(VitaMovie *movie, uint64_t *clock_ms, uint64_t *pts, unsigned *width,
                    unsigned *height) {
    (void)movie;
    (void)clock_ms;
    (void)pts;
    (void)width;
    (void)height;
    return -1;
}
int vita_movie_visual(VitaMovie *m, VitaVisualInfo *i, uint32_t *out, unsigned stride, unsigned w,
                      unsigned h, int bt709) {
    (void)m;
    (void)i;
    (void)out;
    (void)stride;
    (void)w;
    (void)h;
    (void)bt709;
    return -1;
}
#endif
