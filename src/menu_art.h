#ifndef LV_MENU_ART_H
#define LV_MENU_ART_H
#include <stdint.h>
#include "hub.h"
/* Original private BIN TIM + EXE tables, optional visual pack. The archive
 * owns actions/save state. Vita-only settings stay in the separate UI. */
typedef struct {
    unsigned char *data;
    unsigned char *gpu_rgba; /* derived from validated local pack, not bundled */
    uint32_t gpu_generation;
    unsigned short gpu_label_width[26];
    unsigned age_ms, row_ms, close_ms;
    int visible, row, previous, closing;
} MenuArt;
int menu_art_load(MenuArt *, const char *asset_root);
void menu_art_free(MenuArt *);
void menu_art_step(MenuArt *, int dt, int menu_open, int row);
int menu_art_busy(const MenuArt *);
int menu_art_draw(const MenuArt *, uint32_t *, int stride, unsigned upgrade, int prompt, int yes);
int menu_art_draw_psx(const MenuArt *, uint32_t *, int, unsigned, int, int);
int menu_art_emit(const MenuArt *, unsigned, int, int, const HubGpuCommands *);
#endif
