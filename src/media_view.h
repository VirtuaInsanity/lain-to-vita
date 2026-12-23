#ifndef LV_MEDIA_VIEW_H
#define LV_MEDIA_VIEW_H
#include "render.h"
#include "clip.h"
#include "hub.h"
typedef struct {
    unsigned w, h;
    const unsigned char *rgba;
} MediaSprite;
typedef struct {
    unsigned char *storage, *node_storage, *black_glyphs;
    unsigned node_generation; /* changes even if allocator reuses slide storage address */
    MediaSprite art[18], slide[3];
    uint16_t glyph[2][95][5];
    float model[18][5];
    uint16_t indices[24];
    unsigned slide_count, spectrum_count;
    const unsigned char *spectrum;
} MediaView;
void media_view_close(MediaView *);
int media_view_load(MediaView *, const char *);
void media_view_node_close(MediaView *);
int media_view_node_load(MediaView *, const char *);
int media_view_draw(const MediaView *, const Scene *, Clip *, unsigned, unsigned,
                    const char *const *, uint32_t *, int);
/* Nonvideo listening only. Fixed 4:3 logical coordinates in hub domain
   (x + 52); native glyph coordinates in Vita pixels. Borrowed static textures
   require GPU cache invalidation on storage/node_generation changes. */
int media_view_emit_video_scene(const MediaView *, const Scene *, Clip *, unsigned, unsigned,
                                const char *const *, const HubGpuCommands *);
int media_view_emit_scene(const MediaView *, const Scene *, unsigned, unsigned, const char *const *,
                          const HubGpuCommands *);
int media_view_emit_idle_scene(const MediaView *, Clip *, unsigned, unsigned,
                               const HubGpuCommands *);
int media_view_idle_draw(const MediaView *, unsigned, unsigned, uint32_t *, int);
#endif
