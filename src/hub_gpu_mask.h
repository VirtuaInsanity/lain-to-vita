#ifndef LV_HUB_GPU_MASK_H
#define LV_HUB_GPU_MASK_H
#include "hub.h"
#include <stddef.h>
/* Alpha classes preserve reference rule: >127 depth write, 1..127 no
   depth write, zero skipped completely. Upper edge is exclusive in texel space. */
typedef struct {
    unsigned x0, y0, x1, y1;
    int write;
} HubMaskRect;
typedef struct {
    HubMaskRect *rects;
    size_t count, capacity;
    unsigned width, height;
} HubMask;
void hub_mask_free(HubMask *);
int hub_mask_build(HubMask *, const HubArt *);
typedef int (*HubMaskEmit)(void *, const HubGpuVertex[3], int write);
/* Clip original projected triangle in object/UV space, reconstruct screen
   coordinates by homogeneous depth weighting. Emit disjoint masked triangles. */
int hub_mask_emit(const HubMask *, const HubGpuVertex[3], void *, HubMaskEmit);
/* Depth-only mask API. SIZE_MAX on output overflow/error, 0 for no >127 coverage. */
typedef HubMask HubGpuMask;
int hub_gpu_mask_build(HubGpuMask *, const HubArt *);
void hub_gpu_mask_free(HubGpuMask *);
size_t hub_gpu_mask_clip(const HubGpuMask *, const HubGpuVertex[3], HubGpuVertex *, size_t);
size_t hub_gpu_mask_clip_view(const HubGpuMask *, const HubGpuVertex[3], HubGpuVertex *, size_t,
                              float left, float top, float right, float bottom);
#endif
