#ifndef LAIN_SITE_SESSION_H
#define LAIN_SITE_SESSION_H
#include "site.h"

typedef struct {
    uint8_t floor, pos;
} SiteCursor;
typedef struct {
    SiteProgress progress;
    SiteCursor cursor[2];
    uint8_t active_site, name_len, name[8], segment[2], native_nav;
    uint32_t catalog_key;
} SiteSession;

/* 1: checkpoint; 2: legacy LSP1 recovered in memory; 0: defaults. */
void site_session_init(SiteSession *, const SiteCatalog *);
int site_session_load(SiteSession *, const SiteCatalog *, const char *checkpoint,
                      const char *legacy_progress);
/* Save a whole checkpoint. Uses the base path and its .alt sibling. */
int site_session_save(const SiteSession *, const char *checkpoint);
/* Commit only after the actual input/scene completion. On failure, leave state unchanged. */
int site_session_complete(SiteSession *, const SiteNode *, const char *checkpoint);
int site_session_finish_endroll(SiteSession *, const SiteNode *, const char *checkpoint);
/* Caller records each site's cursor as navigation changes it; this toggles only the active site. */
int site_session_change(SiteSession *, const char *checkpoint);
#endif
