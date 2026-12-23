#ifndef LV_SITE_RENDER_CACHE_H
#define LV_SITE_RENDER_CACHE_H
#include "site.h"
#include "render.h"

/* The archive catalog is immutable during a loaded session. The exact
   progress snapshot includes every field affecting visibility/access.
   Scene consumers receive a const pointer; no geometry or order changes. */
typedef struct {
    SiteProgress progress;
    RenderNode nodes[SITE_COUNT];
    unsigned site, valid;
    int count;
} SiteRenderCache;

static inline void site_render_cache(Scene *s, SiteRenderCache *cache, const SiteCatalog *catalog,
                                     const SiteProgress *progress, unsigned site) {
    if (!cache->valid || cache->site != site ||
        memcmp(&cache->progress, progress, sizeof(*progress))) {
        cache->count = 0;
        for (unsigned i = 0; i < catalog->count; ++i) {
            const SiteNode *n = &catalog->nodes[i];
            if (n->site != site || !site_visible(n, progress))
                continue;
            cache->nodes[cache->count++] = (RenderNode){n->floor, n->pos,
                                                        site_viewed(n, progress)              ? 2
                                                        : site_access(n, progress) == SITE_OK ? 1
                                                                                              : 0,
                                                        n->type};
        }
        memcpy(&cache->progress, progress, sizeof(*progress));
        cache->site = site;
        cache->valid = 1;
    }
    s->nodes = cache->nodes;
    s->count = cache->count;
}
#endif
