#ifndef LV_GPU_BACKEND_H
#define LV_GPU_BACKEND_H
#include "hub.h"
#include "media_view.h"
#include "menu_art.h"
#include "about.h"
#include "title.h"
#include "gate.h"
#include "sskn.h"
#include "end_dialog.h"
#include "idle.h"
#include "credits.h"
int lv_gpu_init(void);
void lv_gpu_shutdown(void);
int lv_gpu_available(void);
void lv_gpu_enable(int enabled);
int lv_gpu_enabled(void);
void lv_gpu_frame_begin(void);
int lv_gpu_hub(const Hub *, const Scene *);
int lv_gpu_menu(const Hub *, const Scene *, const MenuArt *, unsigned, int, int);
int lv_gpu_about(About *);
int lv_gpu_title(const Title *);
int lv_gpu_language(const Title *, const Hub *, int, int, uint32_t);
int lv_gpu_end_dialog(EndDialog *, int tak, const Scene *);
int lv_gpu_idle(IdleScene *, const Scene *);
int lv_gpu_idle_fly(const Hub *, const Scene *, const unsigned char *, float, float, unsigned);
int lv_gpu_special_clip(Clip *, uint32_t, const Scene *);
int lv_gpu_credits(Clip *, uint32_t, const Credits *, const Scene *);
int lv_gpu_sskn(Sskn *, const Scene *);
int lv_gpu_gate(Gate *, uint32_t, const Scene *);
int lv_gpu_media(const MediaView *, const Scene *, Clip *, unsigned, unsigned, const char *const *);
int lv_gpu_media_menu(const MediaView *, const Scene *, Clip *, unsigned, unsigned,
                      const char *const *);
int lv_gpu_present(const uint32_t *cpu, int stride, const char *telemetry);
int lv_gpu_used_hub(void);
unsigned lv_gpu_draw_calls(void);
unsigned lv_gpu_vertices(void);
unsigned lv_gpu_fence_us(void);
int lv_gpu_shader_error(void);
unsigned lv_gpu_motion_uploads(void);
#endif
