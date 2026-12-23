#include "nv12.h"
static unsigned clamp8(int v) {
    return (unsigned)(v < 0 ? 0 : v > 255 ? 255 : v);
}
int nv12_abgr(const unsigned char *f, size_t len, unsigned w, unsigned h, unsigned pitch, int bt709,
              uint32_t *out, unsigned stride, unsigned dw, unsigned dh) {
    if (!f || !out || !w || !h || w > 1920 || h > 1080 || (w | h | pitch) & 1u || pitch < w ||
        pitch > 2048 || !dw || !dh || dw > 1920 || dh > 1080 || stride < dw || stride > 4096)
        return 0;
    size_t ysize = (size_t)pitch * h, uvsize = (size_t)pitch * (h / 2);
    if (len < ysize + uvsize)
        return 0;
    unsigned iw = dw, ih = dh;
    if ((uint64_t)dw * h > (uint64_t)dh * w)
        iw = dh * w / h;
    else
        ih = dw * h / w;
    if (!iw || !ih)
        return 0;
    unsigned left = (dw - iw) / 2, top = (dh - ih) / 2;
    const unsigned char *uv = f + ysize;
    for (unsigned py = 0; py < dh; py++)
        for (unsigned px = 0; px < dw; px++) {
            uint32_t p = 0xff000000u;
            if (py >= top && py < top + ih && px >= left && px < left + iw) {
                unsigned x = (px - left) * w / iw, y = (py - top) * h / ih;
                int Y = f[(size_t)y * pitch + x] - 16,
                    U = uv[(size_t)(y / 2) * pitch + (x & ~1u)] - 128,
                    V = uv[(size_t)(y / 2) * pitch + (x & ~1u) + 1] - 128;
                if (Y < 0)
                    Y = 0;
                unsigned r = clamp8((298 * Y + (bt709 ? 459 : 409) * V + 128) >> 8);
                unsigned g =
                    clamp8((298 * Y - (bt709 ? 55 : 100) * U - (bt709 ? 136 : 208) * V + 128) >> 8);
                unsigned b = clamp8((298 * Y + (bt709 ? 541 : 516) * U + 128) >> 8);
                p |= b << 16 | g << 8 | r;
            }
            out[(size_t)py * stride + px] = p;
        }
    return 1;
}
