#ifndef LV_LZ4_FRAME_H
#define LV_LZ4_FRAME_H
#include <stddef.h>
/* Standard independent LZ4 block, exact expected output and bounded source. */
int lz4_frame_decode(const unsigned char *, size_t, unsigned char *, size_t);
#endif
