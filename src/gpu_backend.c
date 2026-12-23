/* Direct GXM renderer with triple-buffered vertices and fragment fences. */
#include "gpu_backend.h"
#include "language_picker.h"
#include "alpha_discard_gxp.h"
#include "vita2d.h"
#include "shared.h"
#include "utils.h"
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define GW 424
#define GH 240
#define CACHE_N 160
#define CAPTION_H LV_CAPTION_HEIGHT
#define TV_CAP 24000
#define CV_CAP 8000
#define BATCH_CAP 4096
#define SLOT_COUNT 3
#define DBG_H 48
#define MOTION_W 353
#define MOTION_H 368
#define SLOT_BYTES                                                                                 \
    (TV_CAP * sizeof(vita2d_texture_vertex) + CV_CAP * sizeof(vita2d_color_vertex) + 64)
extern const SceGxmProgram texture_v_gxp_start;
extern int lv_vita2d_begin_checked(void);
extern int lv_vita2d_swap_checked(void);
extern int lv_vita2d_clear_checked(void);
extern int lv_vita2d_end_notify(const SceGxmNotification *);
typedef struct {
    const unsigned char *key;
    unsigned w, h, dynamic, slot, epoch, all_write, has_fringe, token, category;
    vita2d_texture *t;
} Cached;
typedef struct {
    int archive, menu, menu_pos, lang, front, rear, subtitle, wordlink, word_pos, prompt, yes;
    char choices[3][32];
} PanelKey;
typedef struct {
    void *mem;
    SceUID uid;
    SceGxmNotification done;
    unsigned seq;
    int pending;
    vita2d_texture *cpu, *dbg, *caption;
    Cached motion;
    char debug[192];
    uint32_t caption_key;
    unsigned caption_kind;
    int jump_valid, jump_floor, jump_lang;
    int panel_valid;
    PanelKey panel_key;
    uint32_t special_clip_generation, special_clip_frame;
} Slot;
typedef enum { TEX_STOCK, TEX_CUT, TEX_DEPTH, TEX_ADD, COLOR_LINE } Mode;
typedef struct {
    Cached *tex;
    Mode mode;
    unsigned first, n;
    float gain, alpha;
    int depth, write, native;
} Batch;
static Cached cached[CACHE_N];
/* Consecutive faces usually share the same texture. */
static Cached *last_static;
static Slot slots[SLOT_COUNT];
static Slot *current;
static SceGxmFragmentProgram *cut_program, *mask_program;
static SceGxmShaderPatcherId cut_id;
static const SceGxmProgramParameter *cut_param, *tint_param;
static int cut_registered, initialized, enabled, rendered_hub, failed, shader_error;
static unsigned epoch, slot_index, calls, vertices, fence_us, motion_uploads;
static const void *scene_storage, *media_storage;
static unsigned media_generation, cache_category, gate_cache_generation, sskn_cache_generation,
    menu_generation;
static unsigned end_generation, idle_generation;
static const void *idle_orb_source;
static unsigned char idle_orb_alpha[64 * 64 * 4];
static unsigned title_cache_generation;
static int title_used_this_frame;
static const MediaView *media_capture;
static vita2d_texture_vertex tv[TV_CAP];
static vita2d_color_vertex cv[CV_CAP];
static Batch batch[BATCH_CAP];
static unsigned nt, nc, nb;
static uint32_t debug_pixels[LV_WIDTH * DBG_H];
static float saved_ortho[16];
static int wide_frame;
/* Row-vector matrix maps camera d to homogeneous W. Hardware perspective
   interpolation is the same 1/d formula as the reference renderer. */
static const float projective[16] = {1, 0, 0,         0, 0, 1, 0,           0,
                                     0, 0, 1.000003f, 1, 0, 0, -.03000009f, 0};
static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
static void depth_state(int test, int write) {
    SceGxmContext *c = vita2d_get_context();
    SceGxmDepthFunc f = test ? SCE_GXM_DEPTH_FUNC_LESS : SCE_GXM_DEPTH_FUNC_ALWAYS;
    SceGxmDepthWriteMode b = write ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED;
    sceGxmSetFrontDepthFunc(c, f);
    sceGxmSetBackDepthFunc(c, f);
    sceGxmSetFrontDepthWriteEnable(c, b);
    sceGxmSetBackDepthWriteEnable(c, b);
}
static void viewport(int native) {
    SceGxmContext *c = vita2d_get_context();
    int iw = (native || wide_frame) ? LV_WIDTH : LV_HEIGHT * 4 / 3, left = (LV_WIDTH - iw) / 2;
    sceGxmSetViewport(c, left + iw * .5f, iw * .5f, LV_HEIGHT * .5f, -LV_HEIGHT * .5f, 0, 1);
}
static float nx(float x, int native) {
    if (native)
        return 2.f * x / LV_WIDTH - 1.f;
    return wide_frame ? 2.f * x / GW - 1.f : 2.f * (x - (GW - 320) * .5f) / 320.f - 1.f;
}
static float ny(float y, int native) {
    return 1.f - 2.f * y / (native ? LV_HEIGHT : GH);
}
static int add_batch(Cached *tex, Mode mode, unsigned first, unsigned n, float gain, float alpha,
                     int depth, int write, int native) {
    if (nb) {
        Batch *b = batch + nb - 1;
        if (b->tex == tex && b->mode == mode && b->first + b->n == first && b->gain == gain &&
            b->alpha == alpha && b->depth == depth && b->write == write && b->native == native &&
            b->n + n < 64000u) {
            b->n += n;
            return 1;
        }
    }
    if (nb >= BATCH_CAP)
        return 0;
    batch[nb++] = (Batch){tex, mode, first, n, gain, alpha, depth, write, native};
    return 1;
}
static int append_tri(Cached *tex, Mode mode, const HubGpuVertex v[3], float gain, float alpha,
                      int depth, int write, int native) {
    if (nt + 3 > TV_CAP || !add_batch(tex, mode, nt, 3, gain, alpha, depth, write, native))
        return 0;
    for (unsigned i = 0; i < 3; i++) {
        float d = native ? 1.f : v[i].d;
        tv[nt++] =
            (vita2d_texture_vertex){nx(v[i].x, native) * d, ny(v[i].y, native) * d, d,
                                    v[i].u * (tex->dynamic ? (float)tex->w / MOTION_W : 1.f),
                                    v[i].v * (tex->dynamic ? (float)tex->h / MOTION_H : 1.f)};
    }
    return 1;
}
static void clear_cache(void) {
    last_static = NULL;
    for (unsigned i = 0; i < CACHE_N; i++)
        if (cached[i].t) {
            vita2d_free_texture(cached[i].t);
            memset(cached + i, 0, sizeof cached[i]);
        }
}
static void clear_category(unsigned category) {
    last_static = NULL;
    for (unsigned i = 0; i < CACHE_N; i++)
        if (cached[i].t && cached[i].category == category) {
            vita2d_free_texture(cached[i].t);
            memset(cached + i, 0, sizeof cached[i]);
        }
}
static int upload(Cached *c, const HubArt *a, int dynamic) {
    if (!c->t) {
        c->t = vita2d_create_empty_texture(a->w, a->h);
        if (!c->t)
            return 0;
        vita2d_texture_set_filters(c->t, SCE_GXM_TEXTURE_FILTER_POINT,
                                   SCE_GXM_TEXTURE_FILTER_POINT);
    }
    void *dst = vita2d_texture_get_datap(c->t);
    unsigned stride = vita2d_texture_get_stride(c->t);
    if (!dst || stride < a->w * 4)
        return 0;
    for (unsigned y = 0; y < a->h; y++)
        memcpy((uint8_t *)dst + (size_t)y * stride, a->rgba + (size_t)y * a->w * 4, a->w * 4);
    c->all_write = 1;
    c->has_fringe = 0;
    if (dynamic) { /* Dynamic Lain can have antialiased pixels. Safe exact mixed pass. */
        c->all_write = 0;
        c->has_fringe = 1;
    } else
        for (size_t i = 0; i < (size_t)a->w * a->h; i++) {
            unsigned al = a->rgba[i * 4 + 3];
            if (al <= 127)
                c->all_write = 0;
            if (al && al <= 127)
                c->has_fringe = 1;
        }
    c->key = a->rgba;
    c->w = a->w;
    c->h = a->h;
    c->dynamic = (unsigned)dynamic;
    c->slot = slot_index;
    c->epoch = epoch;
    return 1;
}
static Cached *texture(const HubArt *a, int dynamic) {
    if (dynamic) {
        /* One immutable-dimension surface per fenced slot. Frames retain
           source crop UVs; copy the edge texel for exact point-clamped
           sampling. No allocator/driver churn or redundant 60 Hz uploads. */
        Cached *c = &current->motion;
        if (!c->t || a->w >= MOTION_W || a->h >= MOTION_H)
            return NULL;
        if (c->token == (unsigned)dynamic)
            return c;
        uint8_t *dst = vita2d_texture_get_datap(c->t);
        unsigned stride = vita2d_texture_get_stride(c->t);
        if (!dst || stride < MOTION_W * 4)
            return NULL;
        for (unsigned y = 0; y < a->h; y++) {
            uint8_t *row = dst + y * stride;
            memcpy(row, a->rgba + (size_t)y * a->w * 4, a->w * 4);
            memcpy(row + a->w * 4, row + (a->w - 1) * 4, 4);
        }
        memcpy(dst + a->h * stride, dst + (a->h - 1) * stride, (a->w + 1) * 4);
        motion_uploads++;
        c->w = a->w;
        c->h = a->h;
        c->token = (unsigned)dynamic;
        c->all_write = 0;
        c->has_fringe = 1;
        c->dynamic = 1;
        return c;
    }
    unsigned category = cache_category;
    if (media_capture)
        for (unsigned j = 0; j < media_capture->slide_count; j++)
            if (media_capture->slide[j].rgba == a->rgba) {
                category = 2;
                break;
            }
    Cached *c = last_static;
    if (c && c->t && c->category == category && c->key == a->rgba && c->w == a->w && c->h == a->h) {
        c->epoch = epoch;
        return c;
    }
    Cached *empty = NULL;
    for (unsigned i = 0; i < CACHE_N; i++) {
        c = cached + i;
        if (!c->t) {
            if (!empty)
                empty = c;
            continue;
        }
        if (c->category == category && c->key == a->rgba && c->w == a->w && c->h == a->h) {
            c->epoch = epoch;
            return last_static = c;
        }
    }
    /* New native mode assets share a bounded cache. Never recycle a descriptor
       already recorded by this frame. Wait once before freeing old GPU-backed
       textures still potentially referenced by previous submissions. */
    int waited = 0;
    for (;;) {
        if (empty) {
            if (upload(empty, a, 0)) {
                empty->category = category;
                return last_static = empty;
            }
            if (empty->t)
                vita2d_free_texture(empty->t);
            memset(empty, 0, sizeof *empty);
        }
        Cached *victim = NULL;
        unsigned oldest = 0;
        for (unsigned i = 0; i < CACHE_N; i++) {
            c = cached + i;
            unsigned age = epoch - c->epoch;
            if (c->t && age > oldest) {
                oldest = age;
                victim = c;
            }
        }
        if (!victim)
            return NULL; /* current frame alone exceeds cache or VRAM */
        if (!waited) {
            vita2d_wait_rendering_done();
            waited = 1;
        }
        if (last_static == victim)
            last_static = NULL;
        vita2d_free_texture(victim->t);
        memset(victim, 0, sizeof *victim);
        empty = victim;
    }
}
static int callback_tri(void *ctx, const HubArt *a, const HubGpuVertex v[3], float gain,
                        float alpha, int depth, int write, int dynamic) {
    (void)ctx;
    if (failed || !a || !a->rgba || !a->w || !a->h)
        return 0;
    Cached *t = texture(a, dynamic);
    if (!t)
        return 0;
    if (!write || t->all_write)
        return append_tri(t, TEX_STOCK, v, gain, alpha, depth, write, 0);
    if (!t->has_fringe)
        return append_tri(t, TEX_CUT, v, gain, alpha, depth, 1, 0);
    /* Exact original order: blend color using existing depth, then only
       texels alpha>127 write depth. No geometry expansion whatsoever. */
    return append_tri(t, TEX_STOCK, v, gain, alpha, depth, 0, 0) &&
           append_tri(t, TEX_DEPTH, v, 1, 1, depth, 1, 0);
}
static int callback_line(void *ctx, const HubGpuVertex *a, const HubGpuVertex *b, uint32_t color) {
    (void)ctx;
    if (nc + 2 > CV_CAP || !add_batch(NULL, COLOR_LINE, nc, 2, 1, 1, 0, 0, 0))
        return 0;
    cv[nc++] = (vita2d_color_vertex){nx(a->x, 0), ny(a->y, 0), .5f, color};
    cv[nc++] = (vita2d_color_vertex){nx(b->x, 0), ny(b->y, 0), .5f, color};
    return 1;
}
static int callback_native(void *ctx, const HubArt *a, const HubGpuVertex v[3]) {
    (void)ctx;
    Cached *t = texture(a, 0);
    return t && append_tri(t, TEX_STOCK, v, 1, 1, 0, 0, 1);
}
static int register_cut(void) {
    const SceGxmProgram *g = (const SceGxmProgram *)lv_alpha_discard_gxp;
    SceGxmShaderPatcher *p = vita2d_get_shader_patcher();
    int rc = sceGxmProgramCheck(g);
    if (rc < 0)
        return rc;
    cut_param = sceGxmProgramFindParameterByName(g, "uCut");
    tint_param = sceGxmProgramFindParameterByName(g, "uTintColor");
    if (!cut_param || !tint_param)
        return -101;
    rc = sceGxmShaderPatcherRegisterProgram(p, g, &cut_id);
    if (rc < 0)
        return rc;
    cut_registered = 1;
    const SceGxmBlendInfo blend = {.colorFunc = SCE_GXM_BLEND_FUNC_ADD,
                                   .alphaFunc = SCE_GXM_BLEND_FUNC_ADD,
                                   .colorSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA,
                                   .colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                   .alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA,
                                   .alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                   .colorMask = SCE_GXM_COLOR_MASK_ALL};
    rc = sceGxmShaderPatcherCreateFragmentProgram(p, cut_id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                  SCE_GXM_MULTISAMPLE_NONE, &blend,
                                                  &texture_v_gxp_start, &cut_program);
    if (rc < 0 || !cut_program)
        return rc < 0 ? rc : -102;
    SceGxmBlendInfo mask = blend;
    mask.colorMask = SCE_GXM_COLOR_MASK_NONE;
    rc = sceGxmShaderPatcherCreateFragmentProgram(p, cut_id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                  SCE_GXM_MULTISAMPLE_NONE, &mask,
                                                  &texture_v_gxp_start, &mask_program);
    return rc < 0 ? rc : mask_program ? 0 : -103;
}
static void release_cut(void) {
    SceGxmShaderPatcher *p = vita2d_get_shader_patcher();
    if (cut_program)
        sceGxmShaderPatcherReleaseFragmentProgram(p, cut_program);
    if (mask_program)
        sceGxmShaderPatcherReleaseFragmentProgram(p, mask_program);
    if (cut_registered)
        sceGxmShaderPatcherUnregisterProgram(p, cut_id);
    cut_program = mask_program = NULL;
    cut_registered = 0;
}
int lv_gpu_init(void) {
    if (initialized)
        return 1;
    if (vita2d_init_advanced(1024 * 1024) != 1)
        return 0;
    if (!vita2d_get_context() || !vita2d_get_shader_patcher()) {
        vita2d_fini();
        return 0;
    }
    volatile unsigned *notifications = sceGxmGetNotificationRegion();
    if (!notifications) {
        vita2d_fini();
        return 0;
    }
    shader_error = register_cut();
    for (unsigned i = 0; i < SLOT_COUNT; i++) {
        Slot *s = slots + i;
        s->mem = gpu_alloc(SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SLOT_BYTES, 64,
                           SCE_GXM_MEMORY_ATTRIB_READ, &s->uid);
        s->done.address = notifications + i;
        s->seq = 0;
        s->pending = 0;
        s->cpu = vita2d_create_empty_texture(LV_WIDTH, LV_HEIGHT);
        s->dbg = vita2d_create_empty_texture(LV_WIDTH, DBG_H);
        s->motion.t = vita2d_create_empty_texture(MOTION_W, MOTION_H);
        s->caption = vita2d_create_empty_texture(LV_WIDTH, CAPTION_H);
        if (!s->mem || !s->cpu || !s->dbg || !s->motion.t || !s->caption)
            goto error;
        vita2d_texture_set_filters(s->cpu, SCE_GXM_TEXTURE_FILTER_POINT,
                                   SCE_GXM_TEXTURE_FILTER_POINT);
        vita2d_texture_set_filters(s->dbg, SCE_GXM_TEXTURE_FILTER_POINT,
                                   SCE_GXM_TEXTURE_FILTER_POINT);
        vita2d_texture_set_filters(s->motion.t, SCE_GXM_TEXTURE_FILTER_POINT,
                                   SCE_GXM_TEXTURE_FILTER_POINT);
        vita2d_texture_set_filters(s->caption, SCE_GXM_TEXTURE_FILTER_POINT,
                                   SCE_GXM_TEXTURE_FILTER_POINT);
    }
    memcpy(saved_ortho, _vita2d_ortho_matrix, sizeof saved_ortho);
    vita2d_set_clear_color(0xff000000u);
    vita2d_set_vblank_wait(1);
    enabled = shader_error == 0;
    initialized = 1;
    return 1;
error:
    for (unsigned i = 0; i < SLOT_COUNT; i++) {
        Slot *s = slots + i;
        if (s->mem)
            gpu_free(s->uid);
        if (s->cpu)
            vita2d_free_texture(s->cpu);
        if (s->dbg)
            vita2d_free_texture(s->dbg);
        if (s->motion.t)
            vita2d_free_texture(s->motion.t);
        if (s->caption)
            vita2d_free_texture(s->caption);
        memset(s, 0, sizeof *s);
    }
    release_cut();
    vita2d_fini();
    return 0;
}
void lv_gpu_shutdown(void) {
    if (!initialized)
        return;
    vita2d_wait_rendering_done();
    clear_cache();
    release_cut();
    for (unsigned i = 0; i < SLOT_COUNT; i++) {
        Slot *s = slots + i;
        if (s->mem)
            gpu_free(s->uid);
        if (s->cpu)
            vita2d_free_texture(s->cpu);
        if (s->dbg)
            vita2d_free_texture(s->dbg);
        if (s->motion.t)
            vita2d_free_texture(s->motion.t);
        if (s->caption)
            vita2d_free_texture(s->caption);
        memset(s, 0, sizeof *s);
    }
    vita2d_fini();
    initialized = enabled = 0;
    title_cache_generation = 0;
}
int lv_gpu_available(void) {
    return initialized;
}
void lv_gpu_enable(int on) {
    enabled = on && initialized && shader_error == 0;
}
int lv_gpu_enabled(void) {
    return enabled;
}
void lv_gpu_frame_begin(void) {
    rendered_hub = failed = calls = vertices = fence_us = motion_uploads = nt = nc = nb = 0;
    title_used_this_frame = 0;
    epoch++;
    if (!initialized)
        return;
    slot_index = epoch % SLOT_COUNT;
    current = slots + slot_index;
    if (current->pending) {
        uint64_t t = sceKernelGetProcessTimeWide();
        if (sceGxmNotificationWait(&current->done) <
            0) { /* Driver fallback, never reuse in-flight memory. */
            vita2d_wait_rendering_done();
            enabled = 0;
        }
        fence_us = (unsigned)(sceKernelGetProcessTimeWide() - t);
        current->pending = 0;
    }
}
static int append_hub_notice(const Scene *s);
static int append_jump(const Scene *s);
static int append_jump_button(const Scene *s);
static void release_gate_cache(void) {
    if (gate_cache_generation || sskn_cache_generation) {
        vita2d_wait_rendering_done();
        clear_category(3);
        clear_category(4);
        gate_cache_generation = sskn_cache_generation = 0;
    }
}
int lv_gpu_hub(const Hub *h, const Scene *s) {
    if (!enabled || !initialized || !h || !s)
        return 0;
    release_gate_cache();
    if (scene_storage != h->storage) { /* rare catalog replacement, not per-frame */
        vita2d_wait_rendering_done();
        clear_category(0);
        scene_storage = h->storage;
    }
    cache_category = 0;
    media_capture = NULL;
    wide_frame = render_fullscreen();
    const HubGpuCommands cmds = {
        .ctx = NULL, .tri = callback_tri, .line = callback_line, .native_tri = callback_native};
    int ok = hub_emit_scene(h, s, &cmds);
    if (!ok) {
        nt = nc = nb = 0;
        return 0;
    } /* per-scene fallback, retry GPU next frame */
    if (!h->intro && (!append_jump(s) || !append_hub_notice(s) || !append_jump_button(s))) {
        nt = nc = nb = 0;
        return 0;
    }
    rendered_hub = 1;
    return 1;
}
/* Imported title/chooser art owns its own cache category. The title
   generation guards allocator address reuse on a fresh load. Retire at
   scene exit only after previous submissions have finished. */
static void title_cache_begin(const Title *t) {
    if (title_cache_generation != t->render_generation) {
        if (title_cache_generation) {
            vita2d_wait_rendering_done();
            clear_category(6);
        }
        title_cache_generation = t->render_generation;
    }
    cache_category = 6;
    media_capture = NULL;
}
int lv_gpu_title(const Title *t) {
    if (!enabled || !initialized || !t || !t->storage)
        return 0;
    title_cache_begin(t);
    wide_frame = render_fullscreen() && t->phase != TITLE_SPLASH && t->phase != TITLE_LOADING;
    const HubGpuCommands cmds = {
        .ctx = NULL, .tri = callback_tri, .line = callback_line, .native_tri = callback_native};
    int ok = title_emit_scene(t, wide_frame, &cmds);
    cache_category = 0;
    if (!ok) {
        nt = nc = nb = 0;
        return 0;
    }
    title_used_this_frame = 1;
    rendered_hub = 4;
    return 1;
}
int lv_gpu_language(const Title *t, const Hub *h, int selected, int available, uint32_t ms) {
    if (!enabled || !initialized || !t || !t->storage || !h || !h->storage)
        return 0;
    title_cache_begin(t);
    wide_frame = 1;
    const HubGpuCommands cmds = {
        .ctx = NULL, .tri = callback_tri, .line = callback_line, .native_tri = callback_native};
    int ok = language_picker_emit(t, h, selected, available, ms, &cmds);
    cache_category = 0;
    if (!ok) {
        nt = nc = nb = 0;
        return 0;
    }
    title_used_this_frame = 1;
    rendered_hub = 4;
    return 1;
}
static int upload_pixels(vita2d_texture *t, const uint32_t *cpu, unsigned w, unsigned h,
                         unsigned stride) {
    unsigned pitch = vita2d_texture_get_stride(t);
    uint8_t *dst = vita2d_texture_get_datap(t);
    if (!dst || pitch < w * 4u)
        return 0;
    for (unsigned y = 0; y < h; y++)
        memcpy(dst + (size_t)y * pitch, cpu + (size_t)y * stride, w * 4u);
    return 1;
}
static Cached cpu_art, debug_art, caption_art, jump_art, panel_art;
static int native_uv_rect(Cached *tex, float x, float y, float w, float h, float u0, float v0,
                          float u1, float v1) {
    HubGpuVertex a = {x, y, 1, u0, v0}, b = {x + w, y, 1, u1, v0}, c = {x + w, y + h, 1, u1, v1},
                 d = {x, y + h, 1, u0, v1};
    const HubGpuVertex face[6] = {a, b, c, a, c, d};
    return append_tri(tex, TEX_STOCK, face, 1, 1, 0, 0, 1) &&
           append_tri(tex, TEX_STOCK, face + 3, 1, 1, 0, 0, 1);
}
static int native_rect(Cached *tex, float x, float y, float w, float h) {
    return native_uv_rect(tex, x, y, w, h, 0, 0, 1, 1);
}
/* About's RGB555 blend is evaluated exactly at original pixel size and
   written directly to the current fence-safe CPU presentation texture.
   GXM then presents one 4:3 quad; do not touch motion/video textures. */
static Cached about_art;
int lv_gpu_about(About *a) {
    if (!enabled || !initialized || !current || !a || !a->pack)
        return 0;
    unsigned pitch = vita2d_texture_get_stride(current->cpu);
    uint32_t *dst = vita2d_texture_get_datap(current->cpu);
    if (!dst || pitch < LV_WIDTH * 4u || (pitch & 3u))
        return 0;
    current->jump_valid = current->panel_valid = 0; /* this slot no longer contains cached panels */
    if (!about_gpu_pixels(a, dst, (int)(pitch / 4u)))
        return 0;
    about_art.t = current->cpu;
    int iw = render_viewport_width(), left = render_viewport_left();
    /* Match reference floor(x*320/iw), not an unspecific centre rescale.
       Positive sub-texel epsilon avoids a representational integer tie. */
    const float sw = ABOUT_WIDTH / (float)LV_WIDTH, sh = ABOUT_HEIGHT / (float)LV_HEIGHT;
    const float u = -.5f * sw / iw + 1.f / (LV_WIDTH * 4096.f);
    const float v = -.5f * sh / LV_HEIGHT + 1.f / (LV_HEIGHT * 4096.f);
    if (!native_uv_rect(&about_art, (float)left, 0, (float)iw, LV_HEIGHT, u, v, sw + u, sh + v)) {
        nt = nc = nb = 0;
        return 0;
    }
    a->presented = 1;
    rendered_hub = 4;
    return 1;
}
static int append_jump(const Scene *s) {
    if (!s->jump)
        return 1;
    /* Reuse the already allocated, fence-protected CPU presentation
       texture. Only the opaque panel is written and sampled; never copy
       or rasterize the hub. The reference 960x544 panel exists unchanged. */
    if (!current->jump_valid || current->jump_floor != s->jump_floor ||
        current->jump_lang != s->lang) {
        unsigned pitch = vita2d_texture_get_stride(current->cpu);
        uint32_t *dst = vita2d_texture_get_datap(current->cpu);
        if (!dst || pitch < LV_WIDTH * 4u || (pitch & 3u))
            return 0;
        current->panel_valid = 0;
        Scene panel = {.jump = 1, .jump_floor = s->jump_floor, .lang = s->lang};
        render_hub_overlays(dst, (int)(pitch / 4u), &panel);
        current->jump_valid = 1;
        current->jump_floor = s->jump_floor;
        current->jump_lang = s->lang;
    }
    jump_art.t = current->cpu;
    return native_uv_rect(&jump_art, LV_JUMP_X, LV_JUMP_Y, LV_JUMP_W, LV_JUMP_H,
                          LV_JUMP_X / (float)LV_WIDTH, LV_JUMP_Y / (float)LV_HEIGHT,
                          (LV_JUMP_X + LV_JUMP_W) / (float)LV_WIDTH,
                          (LV_JUMP_Y + LV_JUMP_H) / (float)LV_HEIGHT);
}
static int append_jump_button(const Scene *s) {
    const uint32_t *rgba = render_jump_button_texture(s);
    if (!rgba)
        return 1;
    HubArt art = {LV_JUMP_BUTTON_W, LV_JUMP_BUTTON_H, (const unsigned char *)rgba};
    Cached *c = texture(&art, 0);
    if (!c)
        return 0;
    int x, y;
    render_jump_button_rect(&x, &y);
    return native_rect(c, (float)x, (float)y, LV_JUMP_BUTTON_W, LV_JUMP_BUTTON_H);
}
static int append_hub_notice(const Scene *s) {
    if (!s->notice || !*s->notice)
        return 1;
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)s->notice; *p; p++)
        hash = (hash ^ *p) * 16777619u;
    if (hash != current->caption_key || current->caption_kind != 2) {
        const uint32_t *band = render_hub_notice_texture(s->notice);
        if (!upload_pixels(current->caption, band, LV_WIDTH, CAPTION_H, LV_WIDTH))
            return 0;
        current->caption_key = hash;
        current->caption_kind = 2;
    }
    caption_art.t = current->caption;
    return native_rect(&caption_art, 0, LV_HEIGHT - CAPTION_H, LV_WIDTH, CAPTION_H);
}
static int special_finish(const Scene *s) {
    if (s->subtitle && *s->subtitle) {
        uint32_t hash = render_media_caption_revision(s);
        if (hash != current->caption_key || current->caption_kind != 1) {
            const uint32_t *band = render_media_caption_texture(s);
            if (!band || !upload_pixels(current->caption, band, LV_WIDTH, CAPTION_H, LV_WIDTH)) {
                nt = nc = nb = 0;
                return 0;
            }
            current->caption_key = hash;
            current->caption_kind = 1;
        }
        caption_art.t = current->caption;
        if (!native_rect(&caption_art, 0, LV_HEIGHT - CAPTION_H, LV_WIDTH, CAPTION_H)) {
            nt = nc = nb = 0;
            return 0;
        }
    }
    rendered_hub = 4;
    return 1;
}
int lv_gpu_gate(Gate *g, uint32_t ms, const Scene *s) {
    if (!enabled || !initialized || !g || !g->storage || !s)
        return 0;
    if (gate_cache_generation != g->generation) {
        release_gate_cache();
        gate_cache_generation = g->generation;
    }
    wide_frame = 0;
    cache_category = 3;
    media_capture = NULL;
    const HubGpuCommands cmds = {
        .ctx = NULL, .tri = callback_tri, .line = callback_line, .native_tri = callback_native};
    int ok = gate_emit_scene(g, ms, &cmds);
    cache_category = 0;
    if (!ok) {
        nt = nc = nb = 0;
        return 0;
    }
    return special_finish(s);
}
int lv_gpu_sskn(Sskn *v, const Scene *s) {
    if (!enabled || !initialized || !v || !v->storage || !s)
        return 0;
    if (sskn_cache_generation != v->generation) {
        release_gate_cache();
        sskn_cache_generation = v->generation;
    }
    wide_frame = 0;
    cache_category = 4;
    media_capture = NULL;
    const HubGpuCommands cmds = {
        .ctx = NULL, .tri = callback_tri, .line = callback_line, .native_tri = callback_native};
    int previous = v->ready_presented;
    int ok = sskn_emit_scene(v, &cmds);
    cache_category = 0;
    if (!ok || !special_finish(s)) {
        v->ready_presented = previous;
        nt = nc = nb = 0;
        return 0;
    }
    return 1;
}
int lv_gpu_special_clip(Clip *c, uint32_t ms, const Scene *s) {
    if (!enabled || !initialized || !c || !c->file || !s || !c->width || !c->height ||
        c->width >= MOTION_W || c->height >= MOTION_H)
        return 0;
    release_gate_cache();
    uint32_t frame = clip_frame_at_ms(c, ms);
    if (frame == UINT32_MAX)
        return 0;
    Cached *tex = &current->motion;
    if (tex->token || current->special_clip_generation != c->generation ||
        current->special_clip_frame != frame) {
        tex->token = 0;
        current->special_clip_generation = 0;
        uint8_t *dst = vita2d_texture_get_datap(tex->t);
        unsigned pitch = vita2d_texture_get_stride(tex->t);
        if (!dst || pitch < MOTION_W * 4u || (pitch & 3u))
            return 0;
        /* Exact RGB24/RGB565 decode into existing per-slot fenced native
           texture. No 960x544 CPU nearest-neighbor expansion/copy. */
        if (!clip_draw(c, (uint32_t *)dst, (int)pitch / 4, 0, 0, (int)c->width, (int)c->height, ms))
            return 0;
        for (unsigned y = 0; y < c->height; y++)
            memcpy(dst + (size_t)y * pitch + c->width * 4,
                   dst + (size_t)y * pitch + (c->width - 1) * 4, 4);
        memcpy(dst + (size_t)c->height * pitch, dst + (size_t)(c->height - 1) * pitch,
               (c->width + 1) * 4);
        tex->w = c->width;
        tex->h = c->height;
        tex->dynamic = 1;
        tex->all_write = 1;
        tex->has_fringe = 0;
        current->special_clip_generation = c->generation;
        current->special_clip_frame = frame;
        motion_uploads++;
    }
    int out_w = LV_WIDTH, out_h = LV_HEIGHT;
    if (c->pixel_size == 3) {
        if (LV_WIDTH * c->height > LV_HEIGHT * c->width)
            out_w = LV_HEIGHT * c->width / c->height;
        else
            out_h = LV_WIDTH * c->height / c->width;
    }
    if (out_w < 1 || out_h < 1)
        return 0;
    int left = (LV_WIDTH - out_w) / 2, top = (LV_HEIGHT - out_h) / 2;
    /* CPU samples floor(pixel*source/output). Match that original phase
       at native pixel centres instead of ordinary half-pixel resampling.
       Tiny texel bias avoids a floating-point tie at integer boundaries. */
    float u = -.5f / out_w + .0001f / c->width, v = -.5f / out_h + .0001f / c->height;
    wide_frame = 1;
    if (!native_uv_rect(tex, (float)left, (float)top, (float)out_w, (float)out_h, u, v, 1 + u,
                        1 + v)) {
        nt = nc = nb = 0;
        return 0;
    }
    return special_finish(s);
}
int lv_gpu_credits(Clip *c, uint32_t ms, const Credits *card, const Scene *s) {
    if (!card)
        return lv_gpu_special_clip(c, ms, s);
    /* Decode/validate even when original unlocked cast card replaces video.
       Nothing can skip corrupted video or grant an unseen completion. */
    Scene blank = {0};
    if (!lv_gpu_special_clip(c, ms, &blank))
        return 0;
    nt = nc = nb = rendered_hub = 0;
    unsigned pitch = vita2d_texture_get_stride(current->cpu);
    uint32_t *dst = vita2d_texture_get_datap(current->cpu);
    if (!dst || pitch < LV_WIDTH * 4u || (pitch & 3u))
        return 0;
    current->jump_valid = current->panel_valid = 0;
    if (!credits_draw(card, dst, (int)(pitch / 4u), 320, 240))
        return 0;
    static Cached credit_art;
    credit_art.t = current->cpu;
    int iw = LV_HEIGHT * 320 / 240, left = (LV_WIDTH - iw) / 2;
    float sw = 320.f / LV_WIDTH, sh = 240.f / LV_HEIGHT;
    float u = -.5f * sw / iw + 1.f / (LV_WIDTH * 4096.f),
          v = -.5f * sh / LV_HEIGHT + 1.f / (LV_HEIGHT * 4096.f);
    if (!native_uv_rect(&credit_art, (float)left, 0, (float)iw, LV_HEIGHT, u, v, sw + u, sh + v)) {
        nt = nc = nb = 0;
        return 0;
    }
    return special_finish(s);
}
/* Small legacy/settings/word-link panel remains the exact native-pixel
   reference drawing, cached in one bounded transparent rect on the
   existing fence-owned presentation texture. The hub remains GPU. */
static int append_generic_panel(const Scene *s) {
    if (!s->menu && !s->wordlink && !s->change_prompt)
        return 1;
    if (s->jump)
        return 0;
    enum { X = 151, Y = 103, W = 566, H = 344 };
    PanelKey key = {.archive = s->archive,
                    .menu = s->menu,
                    .menu_pos = s->menu_pos,
                    .lang = s->lang,
                    .front = s->front_enabled,
                    .rear = s->rear_enabled,
                    .subtitle = s->subtitle_mode,
                    .wordlink = s->wordlink,
                    .word_pos = s->word_pos,
                    .prompt = s->change_prompt,
                    .yes = s->prompt_yes};
    if (s->wordlink)
        for (unsigned i = 0; i < 3; i++)
            if (s->choices[i])
                snprintf(key.choices[i], sizeof key.choices[i], "%s", s->choices[i]);
    if (!current->panel_valid || memcmp(&current->panel_key, &key, sizeof key)) {
        unsigned pitch = vita2d_texture_get_stride(current->cpu);
        uint32_t *dst = vita2d_texture_get_datap(current->cpu);
        if (!dst || pitch < LV_WIDTH * 4u || (pitch & 3u))
            return 0;
        current->jump_valid = 0;
        for (int y = Y; y < Y + H; y++)
            memset(dst + (size_t)y * (pitch / 4u) + X, 0, W * 4u);
        Scene panel = *s;
        panel.notice = NULL;
        panel.jump = 0;
        render_hub_overlays(dst, (int)(pitch / 4u), &panel);
        current->panel_key = key;
        current->panel_valid = 1;
    }
    panel_art.t = current->cpu;
    return native_uv_rect(&panel_art, X, Y, W, H, X / (float)LV_WIDTH, Y / (float)LV_HEIGHT,
                          (X + W) / (float)LV_WIDTH, (Y + H) / (float)LV_HEIGHT);
}
static int overlay_failed(void) {
    rendered_hub = 0;
    nt = nc = nb = 0;
    return 0;
}
int lv_gpu_menu(const Hub *h, const Scene *s, const MenuArt *m, unsigned upgrade, int prompt,
                int yes) {
    if (!enabled || !initialized || !h || !s)
        return 0;
    const int original = m && m->visible;
    if (original && !m->gpu_rgba)
        return 0;
    Scene overlay = *s;
    if (original)
        overlay.menu = overlay.change_prompt = 0;
    if (overlay.menu && overlay.menu != 2)
        overlay.notice = NULL;
    if (!lv_gpu_hub(h, &overlay))
        return 0;
    if (!append_generic_panel(&overlay))
        return overlay_failed();
    if (original) {
        if (menu_generation != m->gpu_generation) {
            vita2d_wait_rendering_done();
            clear_category(5);
            menu_generation = m->gpu_generation;
        }
        cache_category = 5;
        const HubGpuCommands cmd = {.ctx = NULL, .native_tri = callback_native};
        int ok = menu_art_emit(m, upgrade, prompt, yes, &cmd);
        cache_category = 0;
        if (!ok)
            return overlay_failed();
    }
    return 1;
}
int lv_gpu_media(const MediaView *m, const Scene *s, Clip *clip, unsigned ms, unsigned duration,
                 const char *const *words) {
    if (!enabled || !initialized || !m || !s)
        return 0;
    release_gate_cache();
    if (media_storage != m->storage || media_generation != m->node_generation) {
        vita2d_wait_rendering_done();
        if (media_storage != m->storage)
            clear_category(1);
        clear_category(2);
        media_storage = m->storage;
        media_generation = m->node_generation;
    }
    wide_frame = 0;
    cache_category = 1;
    media_capture = m;
    const HubGpuCommands cmds = {
        .ctx = NULL, .tri = callback_tri, .line = callback_line, .native_tri = callback_native};
    int ok = media_view_emit_video_scene(m, s, clip, ms, duration, words, &cmds);
    media_capture = NULL;
    cache_category = 0;
    if (!ok) {
        nt = nc = nb = 0;
        return 0;
    }
    if (s->media_started && s->subtitle && *s->subtitle) {
        /* Exact reference caption glyphs on independent transparent band.
           Never redraw the native scene or sample the CPU framebuffer. */
        uint32_t hash = render_media_caption_revision(s);
        if (hash != current->caption_key || current->caption_kind != 1) {
            const uint32_t *band = render_media_caption_texture(s);
            if (!band) {
                nt = nc = nb = 0;
                return 0;
            }
            if (!upload_pixels(current->caption, band, LV_WIDTH, CAPTION_H, LV_WIDTH)) {
                nt = nc = nb = 0;
                return 0;
            }
            current->caption_key = hash;
            current->caption_kind = 1;
        }
        caption_art.t = current->caption;
        if (!native_rect(&caption_art, 0, LV_HEIGHT - CAPTION_H, LV_WIDTH, CAPTION_H)) {
            nt = nc = nb = 0;
            return 0;
        }
    }
    rendered_hub = clip && clip->file ? 3 : 2;
    return 1;
}
int lv_gpu_media_menu(const MediaView *m, const Scene *s, Clip *clip, unsigned ms,
                      unsigned duration, const char *const *words) {
    /* Legacy controls inside a paused native recording: keep its actual
       GPU background instead of drawing the generic CPU playback screen.
       Existing native menu text/state are unchanged; error falls back. */
    if (!s || !s->menu || !lv_gpu_media(m, s, clip, ms, duration, words))
        return 0;
    if (!append_generic_panel(s))
        return overlay_failed();
    return 1;
}

static int special_render_fail(void) {
    nt = nc = nb = rendered_hub = 0;
    cache_category = 0;
    media_capture = NULL;
    return 0;
}
static int append_special_caption(const Scene *s) {
    if (!s || !s->subtitle || !*s->subtitle)
        return 1;
    uint32_t hash = render_media_caption_revision(s);
    if (hash != current->caption_key || current->caption_kind != 1) {
        const uint32_t *band = render_media_caption_texture(s);
        if (!band || !upload_pixels(current->caption, band, LV_WIDTH, CAPTION_H, LV_WIDTH))
            return 0;
        current->caption_key = hash;
        current->caption_kind = 1;
    }
    caption_art.t = current->caption;
    return native_rect(&caption_art, 0, LV_HEIGHT - CAPTION_H, LV_WIDTH, CAPTION_H);
}
static int special_add_tri(void *ctx, const HubArt *a, const HubGpuVertex v[3], float alpha) {
    (void)ctx;
    Cached *t = texture(a, 0);
    return t && append_tri(t, TEX_ADD, v, 1, alpha, 0, 0, 0);
}
int lv_gpu_end_dialog(EndDialog *d, int tak, const Scene *s) {
    if (!enabled || !initialized || !d || !d->storage)
        return 0;
    if (end_generation != d->gpu_generation) {
        vita2d_wait_rendering_done();
        clear_category(8);
        end_generation = d->gpu_generation;
    }
    cache_category = 8;
    media_capture = NULL;
    wide_frame = 0;
    const HubGpuCommands cmds = {.tri = callback_tri};
    if (!end_dialog_emit_gpu(d, tak, &cmds, special_add_tri) || !append_special_caption(s))
        return special_render_fail();
    cache_category = 0;
    rendered_hub = 1;
    return 1;
}
int lv_gpu_idle(IdleScene *i, const Scene *s) {
    if (!enabled || !initialized || !i || !i->active)
        return 0;
    if (idle_generation != i->visual.node_generation) {
        vita2d_wait_rendering_done();
        clear_category(9);
        idle_generation = i->visual.node_generation;
    }
    wide_frame = 0;
    cache_category = 9;
    media_capture = NULL;
    const HubGpuCommands cmds = {.tri = callback_tri};
    if (!media_view_emit_idle_scene(&i->visual, i->choice.video ? &i->clip : NULL, i->ms,
                                    i->duration, &cmds) ||
        !append_special_caption(s))
        return special_render_fail();
    cache_category = 0;
    rendered_hub = i->choice.video ? 3 : 1;
    return 1;
}
int lv_gpu_idle_fly(const Hub *h, const Scene *s, const unsigned char *rgba, float cx, float cy,
                    unsigned ms) {
    if (!rgba || !lv_gpu_hub(h, s))
        return 0;
    /* Original CPU orb adds RGB*min(255,1.5*alpha) to the hub. Bake only
       the 64x64 alpha adjustment once; preserve source texture/colors. */
    if (idle_orb_source != rgba || ms == 0) {
        vita2d_wait_rendering_done();
        clear_category(10);
        idle_orb_source = rgba;
        for (unsigned i = 0; i < 64 * 64; i++) {
            memcpy(idle_orb_alpha + 4 * i, rgba + 4 * i, 4);
            unsigned a = rgba[4 * i + 3] * 3 / 2;
            idle_orb_alpha[4 * i + 3] = a > 255 ? 255 : a;
        }
    }
    cache_category = 10;
    HubArt art = {64, 64, idle_orb_alpha};
    Cached *tex = texture(&art, 0);
    if (!tex)
        return special_render_fail();
    float t = fminf(1, ms / 600.f), r = 55 * (1 + 3 * t), x = LV_WIDTH * .5f + cx * (1 - t),
          y = LV_HEIGHT * .5f + cy * (1 - t);
    HubGpuVertex a = {x - r, y - r, 1, 0, 0}, b = {x + r, y - r, 1, 1, 0},
                 c = {x + r, y + r, 1, 1, 1}, d = {x - r, y + r, 1, 0, 1};
    const HubGpuVertex v[6] = {a, b, c, a, c, d};
    if (!append_tri(tex, TEX_ADD, v, 1, 1, 0, 0, 1) ||
        !append_tri(tex, TEX_ADD, v + 3, 1, 1, 0, 0, 1))
        return special_render_fail();
    cache_category = 0;
    return 1;
}
static int submit(const vita2d_texture_vertex *gpu_tv, const vita2d_color_vertex *gpu_cv) {
    SceGxmContext *c = vita2d_get_context();
    int lastnative = -1, lastdepth = -1, lastwrite = -1;
    const SceGxmVertexProgram *lastvertex = NULL;
    const SceGxmFragmentProgram *lastfragment = NULL;
    const SceGxmTexture *lasttexture = NULL;
    vita2d_set_blend_mode_add(0);
    const SceGxmFragmentProgram *stock_fragment = _vita2d_textureTintFragmentProgram;
    vita2d_set_blend_mode_add(1);
    const SceGxmFragmentProgram *add_fragment = _vita2d_textureTintFragmentProgram;
    vita2d_set_blend_mode_add(0);
    /* The clear pass precedes submit(), so its state is unknown. Rebind
       everything at the first relevant draw; omit only identical state
       writes within this scene. Draw order and per-draw uniforms/streams
       are unchanged. A new fragment program always rebinds its texture. */
    for (unsigned i = 0; i < nb; i++) {
        const Batch *b = batch + i;
        if (lastnative != b->native) {
            viewport(b->native);
            lastnative = b->native;
        }
        if (lastdepth != b->depth) {
            SceGxmDepthFunc f = b->depth ? SCE_GXM_DEPTH_FUNC_LESS : SCE_GXM_DEPTH_FUNC_ALWAYS;
            sceGxmSetFrontDepthFunc(c, f);
            sceGxmSetBackDepthFunc(c, f);
            lastdepth = b->depth;
        }
        if (lastwrite != b->write) {
            SceGxmDepthWriteMode w =
                b->write ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED;
            sceGxmSetFrontDepthWriteEnable(c, w);
            sceGxmSetBackDepthWriteEnable(c, w);
            lastwrite = b->write;
        }
        const int line = b->mode == COLOR_LINE;
        const SceGxmVertexProgram *v =
            line ? _vita2d_colorVertexProgram : _vita2d_textureVertexProgram;
        const SceGxmFragmentProgram *f = line                   ? _vita2d_colorFragmentProgram
                                         : b->mode == TEX_CUT   ? cut_program
                                         : b->mode == TEX_DEPTH ? mask_program
                                         : b->mode == TEX_ADD   ? add_fragment
                                                                : stock_fragment;
        if (lastvertex != v) {
            sceGxmSetVertexProgram(c, v);
            lastvertex = v;
        }
        if (lastfragment != f) {
            sceGxmSetFragmentProgram(c, f);
            lastfragment = f;
            lasttexture = NULL;
        }
        void *u = NULL;
        if (line) {
            if (sceGxmReserveVertexDefaultUniformBuffer(c, &u) < 0 || !u)
                return 0;
            if (sceGxmSetUniformDataF(u, _vita2d_colorWvpParam, 0, 16, identity) < 0)
                return 0;
            if (sceGxmSetVertexStream(c, 0, gpu_cv + b->first) < 0)
                return 0;
            if (sceGxmDraw(c, SCE_GXM_PRIMITIVE_LINES, SCE_GXM_INDEX_FORMAT_U16,
                           vita2d_get_linear_indices(), b->n) < 0)
                return 0;
        } else {
            const int custom = b->mode == TEX_CUT || b->mode == TEX_DEPTH;
            if (sceGxmReserveVertexDefaultUniformBuffer(c, &u) < 0 || !u)
                return 0;
            if (sceGxmSetUniformDataF(u, _vita2d_textureWvpParam, 0, 16, projective) < 0)
                return 0;
            if (sceGxmReserveFragmentDefaultUniformBuffer(c, &u) < 0 || !u)
                return 0;
            const float tint[4] = {b->gain, b->gain, b->gain, b->alpha}, cut = .5f;
            if (custom && sceGxmSetUniformDataF(u, cut_param, 0, 1, &cut) < 0)
                return 0;
            if (sceGxmSetUniformDataF(u, custom ? tint_param : _vita2d_textureTintColorParam, 0, 4,
                                      tint) < 0)
                return 0;
            const SceGxmTexture *tex = &b->tex->t->gxm_tex;
            if (lasttexture != tex) {
                if (sceGxmSetFragmentTexture(c, 0, tex) < 0)
                    return 0;
                lasttexture = tex;
            }
            if (sceGxmSetVertexStream(c, 0, gpu_tv + b->first) < 0)
                return 0;
            if (sceGxmDraw(c, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                           vita2d_get_linear_indices(), b->n) < 0)
                return 0;
        }
        calls++;
    }
    return 1;
}
int lv_gpu_present(const uint32_t *cpu, int stride, const char *telemetry) {
    if (!initialized || !current || !cpu || stride < LV_WIDTH)
        return 0;
    if (title_cache_generation && !title_used_this_frame) {
        vita2d_wait_rendering_done();
        clear_category(6);
        title_cache_generation = 0;
    }
    if (!rendered_hub) {
        nt = nc = nb = 0;
        wide_frame = 1;
        current->jump_valid = current->panel_valid =
            0; /* Full CPU fallback overwrites cached panels. */
        if (!upload_pixels(current->cpu, cpu, LV_WIDTH, LV_HEIGHT, (unsigned)stride))
            return 0;
        cpu_art.t = current->cpu;
        if (!native_rect(&cpu_art, 0, 0, LV_WIDTH, LV_HEIGHT))
            return 0;
    } else if (telemetry && *telemetry) {
        /* Tiny transparent debug glyph surface, update at telemetry cadence,
           not a 960x544 CPU overlay. No rectangular label background. */
        if (strcmp(current->debug, telemetry)) {
            memset(debug_pixels, 0, sizeof debug_pixels);
            render_perf_overlay(debug_pixels, LV_WIDTH, telemetry);
            if (!upload_pixels(current->dbg, debug_pixels, LV_WIDTH, DBG_H, LV_WIDTH))
                return 0;
            snprintf(current->debug, sizeof current->debug, "%s", telemetry);
        }
        debug_art.t = current->dbg;
        if (!native_rect(&debug_art, 0, 0, LV_WIDTH, DBG_H))
            return 0;
    }
    size_t tvb = (size_t)nt * sizeof(tv[0]), cvb = (size_t)nc * sizeof(cv[0]),
           off = (tvb + 63u) & ~63u;
    if (off + cvb > SLOT_BYTES)
        return 0;
    vita2d_texture_vertex *g_tv = current->mem;
    vita2d_color_vertex *g_cv = (void *)((uint8_t *)current->mem + off);
    if (tvb)
        memcpy(g_tv, tv, tvb);
    if (cvb)
        memcpy(g_cv, cv, cvb);
    vertices = nt + nc;
    if (lv_vita2d_begin_checked() < 0)
        return 0;
    SceGxmContext *c = vita2d_get_context();
    viewport(1);
    sceGxmSetCullMode(c, SCE_GXM_CULL_NONE);
    depth_state(0, 1);
    int ok = lv_vita2d_clear_checked() >= 0 && submit(g_tv, g_cv);
    if (++current->seq == 0)
        current->seq = 1;
    current->done.value = current->seq;
    int end = lv_vita2d_end_notify(&current->done);
    if (end >= 0)
        current->pending = 1;
    if (!ok || end < 0) {
        vita2d_wait_rendering_done();
        return 0;
    }
    return lv_vita2d_swap_checked() >= 0;
}
int lv_gpu_used_hub(void) {
    return rendered_hub;
}
unsigned lv_gpu_draw_calls(void) {
    return calls;
}
unsigned lv_gpu_vertices(void) {
    return vertices;
}
unsigned lv_gpu_fence_us(void) {
    return fence_us;
}
int lv_gpu_shader_error(void) {
    return shader_error;
}

unsigned lv_gpu_motion_uploads(void) {
    return motion_uploads;
}
