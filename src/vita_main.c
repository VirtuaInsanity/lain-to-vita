#include "gpu_backend.h"
#include "app.h"
#include "render.h"
#include "vita_touch.h"
#include "pad_map.h"
#include "startup_probe.h"
#include "sound.h"
#include "view_reserved_controls.h"
#include "view_look.h"
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/power.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
/* Two 256 KiB-aligned, uncached CDRAM framebuffers, each 2 MiB. */
#define HALF 0x200000
#define ROOT "ux0:data/lvportlab"
#define CANONICAL_ROOT "ux0:/data/lvportlab"
int lv_fullscreen = 1;
static uint32_t cached_frame[LV_WIDTH * LV_HEIGHT] __attribute__((aligned(64)));
static const char *archive_roots[] = {ROOT,
                                      CANONICAL_ROOT,
                                      "uma0:data/lvportlab",
                                      "uma0:/data/lvportlab",
                                      "imc0:data/lvportlab",
                                      "imc0:/data/lvportlab"};
static int reserved_hub_mode(int mode) {
    return mode == 0 || mode == 2 || mode == 3 || mode == 5 || mode == 8 || mode == 11 ||
           mode == 12;
}
static int look_hub_mode(int mode) {
    return mode == 0 || mode == 8;
}
int main(void) {
    /* CPU direct display buffers are reserved only on GXM fallback.
       Normal GPU play no longer occupies another 4 MiB of CDRAM. */
    SceUID block = -1;
    void *base = NULL;
    /* Probe exact paths before creating anything. A different mount is
       read-only during discovery; do not relocate or copy the user's files. */
    FILE *fixture = fopen("app0:/data/content.tsv", "rb");
    int qa = fixture != NULL;
    if (fixture)
        fclose(fixture);
    StartupProbe probes[6];
    char path_lines[6][180];
    const char *line_ptrs[6];
    const char *data = qa ? "app0:/data" : ROOT;
    const char *save_root = ROOT;
    int initialized = 0;
    if (!qa) {
        for (int i = 0; i < 6; i++) {
            startup_probe(archive_roots[i], &probes[i]);
            startup_probe_line(path_lines[i], sizeof path_lines[i], archive_roots[i], &probes[i]);
            line_ptrs[i] = path_lines[i];
        }
        int chosen = startup_probe_choose(probes, 6);
        if (chosen >= 0)
            data = archive_roots[chosen];
        /* The slash alias still names ux0; alternative data mounts never
           silently move progress saves to another filesystem. */
        if (chosen == 1 || (chosen >= 2 && probes[0].dir_stat < 0 && probes[1].dir_stat >= 0))
            save_root = CANONICAL_ROOT;
    }
    char save_dir[80];
    snprintf(save_dir, sizeof save_dir, "%s/save", save_root);
    if (qa || startup_probe_choose(probes, 6) >= 0) {
        sceIoMkdir(save_root, 0777);
        sceIoMkdir(save_dir, 0777);
        initialized = app_init(data, save_dir);
    }
    char path_detail[160];
    if (!initialized)
        snprintf(path_detail, sizeof path_detail, "Selected root: %s. %s", data,
                 app_startup_error()[0] ? app_startup_error()
                                        : "No readable valid LST header. Check D/F/N/C above.");
    /* Process-session only, supported standard clock API. Restore on exit;
       failures are harmless, and the overlay reports actual clocks. */
    int initial_arm = scePowerGetArmClockFrequency(), initial_bus = scePowerGetBusClockFrequency();
    int boosted = 1;
    (void)scePowerSetArmClockFrequency(444);
    (void)scePowerSetBusClockFrequency(222);
    /* Debug HUD is opt-in (SELECT+SQUARE), not part of the original art. */
    int report_perf = 0;
    uint64_t perf_start = sceKernelGetProcessTimeWide(), perf_tick = 0, perf_draw = 0,
             perf_copy = 0, perf_wait = 0, perf_fence = 0;
    unsigned perf_frames = 0;
    char perf_line[192] = "PERFORMANCE MEASURING...";
    int gpu_ok = lv_gpu_init();
    ViewReservedControls reserved_controls = {0};
    ViewLook look = {0};
    vita_touch_init();
    int analog_ok = sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG) >= 0;
    SceDisplayFrameBuf frame;
    memset(&frame, 0, sizeof frame);
    frame.size = sizeof frame;
    frame.pitch = LV_WIDTH;
    frame.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    frame.width = LV_WIDTH;
    frame.height = LV_HEIGHT;
    PadGate pad_gate = {.gate = 1};
    int index = 0, quit = 0, select_chord = 0;
    uint64_t last = sceKernelGetProcessTimeWide(), carry = 0;
    while (!quit) {
        uint64_t now = sceKernelGetProcessTimeWide(), elapsed = now - last + carry;
        last = now;
        carry = elapsed % 1000;
        /* Preserve elapsed time preceding a button edge rather than skipping into a newly opened file. */
        app_tick(elapsed > 2000000u ? 2000 : (int)(elapsed / 1000));
        SceCtrlData pad = {0};
        int buttons_changed = 0;
        int valid = sceCtrlPeekBufferPositive(0, &pad, 1) > 0;
        PadEdges edges = pad_edges(&pad_gate, pad.buttons, valid, elapsed > 1000000u);
        if (edges.blocked) {
            buttons_changed = 1;
            select_chord = 1;
            reserved_controls.held = 0;
            view_look_reset(&look);
        } else {
            uint32_t buttons = pad.buttons, down = edges.down, up = edges.up;
            int key = pad_effective_key(&pad_gate, buttons, edges);
            int look_action = view_look_input(&look, buttons, edges,
                                              initialized && look_hub_mode(app_mode()) &&
                                                  !reserved_controls.held);
            int reserved =
                look.lockout || look_action == VIEW_LOOK_CONSUME
                    ? 0
                    : view_reserved_controls(&reserved_controls, buttons, down,
                                             initialized && reserved_hub_mode(app_mode()));
            if (look_action == VIEW_LOOK_SKIP_L)
                key = K_SKIP_L;
            else if (look_action == VIEW_LOOK_SKIP_R)
                key = K_SKIP_R;
            /* Keep explicit Vita-only chords without opening the menu first. */
            if (down & SCE_CTRL_SELECT)
                select_chord = 0;
            if ((buttons & (SCE_CTRL_START | SCE_CTRL_SELECT)) ==
                    (SCE_CTRL_START | SCE_CTRL_SELECT) &&
                (down & (SCE_CTRL_START | SCE_CTRL_SELECT)))
                quit = 1;
            else if (look_action == VIEW_LOOK_CONSUME) {
                buttons_changed = 1;
                select_chord = 1;
            } else if (reserved) {
                buttons_changed = 1;
                select_chord = 1;
            } else if ((buttons & SCE_CTRL_SELECT) && (down & (SCE_CTRL_SQUARE | SCE_CTRL_TRIANGLE |
                                                               SCE_CTRL_CROSS | SCE_CTRL_CIRCLE))) {
                select_chord = 1;
                buttons_changed = 1;
                if (down & SCE_CTRL_SQUARE)
                    report_perf = !report_perf;
                else if (down & SCE_CTRL_TRIANGLE)
                    lv_fullscreen = !lv_fullscreen;
                else if (down & SCE_CTRL_CIRCLE)
                    lv_gpu_enable(!lv_gpu_enabled());
                else {
                    boosted = !boosted;
                    if (boosted) {
                        (void)scePowerSetArmClockFrequency(444);
                        (void)scePowerSetBusClockFrequency(222);
                    } else {
                        if (initial_arm > 0)
                            (void)scePowerSetArmClockFrequency(initial_arm);
                        if (initial_bus > 0)
                            (void)scePowerSetBusClockFrequency(initial_bus);
                    }
                }
            } else if (app_mode() == 14 || app_mode() == 6 || app_mode() == 4 || app_mode() == 9 ||
                       app_mode() == 10 || app_mode() == 11 || app_mode() == 12) {
                if (key >= 0) {
                    app_key((enum Key)key);
                    buttons_changed = 1;
                }
                if (buttons & SCE_CTRL_SELECT)
                    select_chord = 1;
            } else if ((buttons & SCE_CTRL_SELECT) &&
                       (down & (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER))) {
                if (down & SCE_CTRL_LTRIGGER)
                    app_extra(EX_FRONT);
                else
                    app_extra(EX_REAR);
                select_chord = 1;
                buttons_changed = 1;
            } else if ((buttons & SCE_CTRL_START) &&
                       (down & (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER))) {
                if (down & SCE_CTRL_LTRIGGER)
                    app_extra(EX_JUMP);
                /* START+R remains a no-op; never leak an R skip. */
                buttons_changed = 1;
            } else if ((up & SCE_CTRL_SELECT) && !select_chord && key < 0) {
                app_extra(EX_MENU);
                buttons_changed = 1;
            } else if (key >= 0) {
                if (key == K_TRI && !(buttons & SCE_CTRL_TRIANGLE)) {
                    /* SELECT-only invokes the menu on release, allowing
                       the shoulder adapter chord to take precedence. */
                } else if (key == K_TRI) {
                    app_extra(EX_MENU);
                    buttons_changed = 1;
                } else {
                    app_key((enum Key)key);
                    buttons_changed = 1;
                    if (buttons & SCE_CTRL_SELECT)
                        select_chord = 1;
                }
            }
        }
        /* User-controlled camera only; neutral outside L+R and its
           bounded return. Publish before picking and drawing. */
        ViewAngles manual_view =
            view_look_update(&look, analog_ok ? pad.rx : 128, analog_ok ? pad.ry : 128,
                             analog_ok ? pad.lx : 128, analog_ok ? pad.ly : 128, pad.buttons,
                             (unsigned)(elapsed > 2000000u ? 2000 : elapsed / 1000u),
                             initialized && look_hub_mode(app_mode()) && !edges.blocked && !quit);
        hub_set_view_motion(manual_view);
        hub_set_view_manual_hold(look.active);
        TouchFrame input;
        vita_touch_poll(&input, (uint32_t)(now / 1000u));
        if (buttons_changed)
            app_cancel_input();
        else
            app_touch(&input);
        uint64_t before_gpu = sceKernelGetProcessTimeWide();
        if (gpu_ok) {
            lv_gpu_frame_begin();
            perf_fence += lv_gpu_fence_us();
        }
        uint64_t render_start = sceKernelGetProcessTimeWide();
        perf_tick += before_gpu - now;
        if (!initialized && !qa)
            render_startup_paths(cached_frame, LV_WIDTH, line_ptrs, 6, path_detail);
        else
            app_render(cached_frame, LV_WIDTH);
        uint64_t rendered = sceKernelGetProcessTimeWide();
        perf_draw += rendered - render_start;
        if (report_perf && initialized && (!gpu_ok || !lv_gpu_used_hub()))
            render_perf_overlay(cached_frame, LV_WIDTH, perf_line);
        if (gpu_ok && !lv_gpu_present(cached_frame, LV_WIDTH,
                                      report_perf && initialized ? perf_line : NULL)) {
            /* If presentation fails, disable GXM and regenerate complete
               CPU frame before submitting the known-good display path. */
            lv_gpu_shutdown();
            gpu_ok = 0;
            if (initialized)
                app_render(cached_frame, LV_WIDTH);
        }
        if (!gpu_ok) {
            if (!base) {
                block = sceKernelAllocMemBlock(
                    "MediaLabFrames", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 2 * HALF, NULL);
                if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0 || !base)
                    break;
            }
            frame.base = (uint8_t *)base + (index ? HALF : 0);
            memcpy(frame.base, cached_frame, sizeof cached_frame);
            if (sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0)
                break;
            index ^= 1;
        }
        uint64_t copied = sceKernelGetProcessTimeWide();
        perf_copy += copied - rendered;
        sceDisplayWaitVblankStart();
        uint64_t done = sceKernelGetProcessTimeWide();
        perf_wait += done - copied;
        perf_frames++;
        if (done - perf_start >= 1000000u && perf_frames) {
            unsigned fps10 = (unsigned)((uint64_t)perf_frames * 10000000u / (done - perf_start));
            unsigned r = (unsigned)(perf_draw / ((uint64_t)perf_frames * 100u));
            unsigned c = (unsigned)(perf_copy / ((uint64_t)perf_frames * 100u));
            unsigned t = (unsigned)(perf_tick / ((uint64_t)perf_frames * 100u));
            unsigned v = (unsigned)(perf_wait / ((uint64_t)perf_frames * 100u));
            unsigned f = (unsigned)(perf_fence / ((uint64_t)perf_frames * 100u));

            SoundStats fg = {0}, bg = {0};
            if (report_perf) {
                sound_stats(false, &fg);
                sound_stats(true, &bg);
            }
            snprintf(perf_line, sizeof perf_line,
                     "M%d %s FPS %u.%u R%u.%u C%u.%u F%u.%u T%u.%u V%u.%u D%u N%u\nU%u S%08X "
                     "AU%u/%u AQ%u/%u AD%u/%u ms",
                     app_mode(),
                     gpu_ok ? (lv_gpu_used_hub() == 3   ? "MOV"
                               : lv_gpu_used_hub() == 2 ? "MED"
                               : lv_gpu_used_hub()      ? "GPU"
                                                        : "BLIT")
                            : "CPU",
                     fps10 / 10, fps10 % 10, r / 10, r % 10, c / 10, c % 10, f / 10, f % 10, t / 10,
                     t % 10, v / 10, v % 10, lv_gpu_draw_calls(), lv_gpu_vertices(),
                     lv_gpu_motion_uploads(), (unsigned)lv_gpu_shader_error(), fg.underruns,
                     bg.underruns, fg.queued_blocks, bg.queued_blocks, fg.startup_delay_us / 1000,
                     bg.startup_delay_us / 1000);
            perf_start = done;
            perf_frames = 0;
            perf_tick = perf_draw = perf_copy = perf_wait = perf_fence = 0;
        }
    }
    hub_set_view_motion((ViewAngles){0});
    hub_set_view_manual_hold(0);
    app_close();
    if (gpu_ok)
        lv_gpu_shutdown();
    if (initial_arm > 0)
        (void)scePowerSetArmClockFrequency(initial_arm);
    if (initial_bus > 0)
        (void)scePowerSetBusClockFrequency(initial_bus);
    sceDisplaySetFrameBuf(NULL, SCE_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();
    if (block >= 0)
        sceKernelFreeMemBlock(block);
    sceKernelExitProcess(0);
    return 0;
}
