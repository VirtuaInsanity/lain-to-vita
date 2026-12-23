#ifndef LAIN_SITE_H
#define LAIN_SITE_H
#include <stdint.h>
#define SITE_COUNT 716u
#define SITE_NO_INDEX UINT16_MAX
typedef enum { SITE_OK, SITE_HIDDEN, SITE_NEED_UPGRADE, SITE_NEED_ENDROLL } SiteAccess;
typedef struct {
    char id[6], name[16], words[3][32], protocol_lines[3][16];
    uint8_t site, floor, pos, type, upgrade, final_views, trigger, audio;
    uint16_t index,
        requires;
} SiteNode;
typedef struct {
    unsigned count, format_version;
    uint16_t cells[2][23][24];
    SiteNode nodes[SITE_COUNT];
} SiteCatalog;
typedef struct {
    uint8_t viewed[90], upgrade, gates, final_views, polytan;
} SiteProgress;
int site_load(SiteCatalog *, const char *);
const char *site_load_error(void);
const SiteNode *site_at(const SiteCatalog *, unsigned site, unsigned floor, unsigned pos);
const SiteNode *site_find(const SiteCatalog *, const char *id);
int site_viewed(const SiteNode *, const SiteProgress *);
int site_visible(const SiteNode *, const SiteProgress *);
SiteAccess site_access(const SiteNode *, const SiteProgress *);
const SiteNode *site_word(const SiteCatalog *, const SiteNode *, unsigned slot,
                          const SiteProgress *);
const SiteNode *site_start(const SiteCatalog *, unsigned site);
int site_can_change(unsigned from_site, const SiteProgress *);
int site_complete(const SiteNode *, SiteProgress *);
int site_finish_endroll(const SiteNode *, SiteProgress *);
int site_save_progress(const SiteProgress *, const char *);
int site_load_progress(SiteProgress *, const char *);
#endif
