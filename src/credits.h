#ifndef LV_CREDITS_H
#define LV_CREDITS_H
#include "site.h"
#include <stdint.h>
typedef struct {
    int16_t start, end;
    unsigned show;
} CreditsCue;
typedef struct {
    CreditsCue cue[57];
    unsigned index, shown, frame;
    unsigned char *rgb;
} Credits;
int credits_load(Credits *, const char *, const SiteCatalog *, const SiteProgress *);
void credits_close(Credits *);
int credits_next(Credits *, unsigned);
int credits_draw(const Credits *, uint32_t *, int, int, int);
#endif
