#ifndef LV_NV12_H
#define LV_NV12_H
#include <stdint.h>
#include <stddef.h>
/* CPU conversion of a known contiguous NV12 fixture. Reject all unknown layouts. */
int nv12_abgr(const unsigned char *, size_t, unsigned, unsigned, unsigned, int, uint32_t *,
              unsigned, unsigned, unsigned);
#endif
