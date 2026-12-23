#ifndef LV_SITE_CLOCK_H
#define LV_SITE_CLOCK_H
#include <stdint.h>
/* Original PS1 counters increment in site_run's logical loop, NOT at
   every VBlank. Decoding/GPU/CD waits can consume multiple VBlanks.
   Preserve the existing ~4.188 s web-derived entry duration for now:
   4188000 us / 52 original logical iterations, truncated to 80538 us.
   Hardware recordings can calibrate this compile-time nominal period;
   it is deliberately not described as a measured PS1 frame period. */
#ifndef LV_SITE_LOOP_US
#define LV_SITE_LOOP_US 80538u
#endif
#if LV_SITE_LOOP_US < 1000u || LV_SITE_LOOP_US > 1000000u
#error LV_SITE_LOOP_US must be in the range 1000..1000000 microseconds
#endif
enum {
    LV_SITE_INTRO_PACKET_FRAMES = 50,
    LV_SITE_INTRO_LOOPS = 52,
    LV_SITE_IDLE_EMOTE_FRAMES = 100,
    LV_SITE_IDLE_MEDIA_FRAMES = 500
};
static inline unsigned site_clock_frames(uint32_t elapsed_ms) {
    return (unsigned)(((uint64_t)elapsed_ms * 1000u) / LV_SITE_LOOP_US);
}
static inline uint32_t site_clock_ms(unsigned frames) {
    return (uint32_t)(((uint64_t)frames * LV_SITE_LOOP_US + 999u) / 1000u);
}
/* Source packet54 references: 48×636, 637, 638. The original default
   packet is ID0 while the entry camera completes its final two loops. */
static inline unsigned site_intro_frame_id(uint32_t elapsed_ms) {
    unsigned frame = site_clock_frames(elapsed_ms);
    return frame < 48 ? 636 : frame == 48 ? 637 : frame == 49 ? 638 : 0;
}
#endif
