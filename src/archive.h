#ifndef LV_ARCHIVE_H
#define LV_ARCHIVE_H
#include "app.h"
int archive_init(const char *asset_root, const char *save_dir);
void archive_key(enum Key key);
void archive_extra(enum Extra action);
void archive_tick(int ms);
void archive_cancel_input(void);
void archive_touch(const TouchFrame *frame);
void archive_render(uint32_t *fb, int stride);
void archive_close(void);
int archive_mode(void);
uint32_t archive_caption_revision(void);
int archive_title_status(char *, unsigned);
int archive_upgrade_status(void);
int archive_parts_status(void);
int archive_motion_status(char *, unsigned);
int archive_nav_status(char *, unsigned);
int archive_media_status(char *, unsigned);
int archive_status(char *, unsigned);
#ifndef __vita__
void archive_idle_seed(uint32_t);
void archive_anim_seed(uint32_t);
int archive_anim_status(void);
float archive_camera_tilt(void);
#endif
#endif
