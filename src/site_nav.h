#ifndef LV_SITE_NAV_H
#define LV_SITE_NAV_H
#include "site.h"
typedef struct {
    int floor, segment, row, col;
} SiteNav;
enum SiteDir { NAV_LEFT, NAV_RIGHT, NAV_UP, NAV_DOWN };
int site_nav_slot(SiteNav);
const SiteNode *site_nav_node(const SiteCatalog *, const SiteProgress *, unsigned, SiteNav);
int site_nav_move(const SiteCatalog *, const SiteProgress *, unsigned, SiteNav *, enum SiteDir,
                  int);
void site_nav_floor(const SiteCatalog *, const SiteProgress *, unsigned, SiteNav *, int);
int site_nav_jump(const SiteCatalog *, const SiteProgress *, unsigned, SiteNav *, int);
int site_nav_focus(SiteNav *, int);
/* Reveal a picked non-front slot before it can be opened. */
int site_nav_focus_touch(SiteNav *, int);
#endif
