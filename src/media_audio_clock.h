#ifndef LV_MEDIA_AUDIO_CLOCK_H
#define LV_MEDIA_AUDIO_CLOCK_H
#include "sound.h"
#include <stdint.h>
/* Real audio clock, called only after successful native start. The host
 * simulation keeps its deterministic wall timeline. Normal EOF requires
 * all accepted genuine PCM drained; hardware lead-in never credits content. */
enum { MEDIA_AUDIO_ERROR = -1, MEDIA_AUDIO_WAIT = 0, MEDIA_AUDIO_DONE = 1 };
static inline int media_audio_advance(const SoundStats *s, unsigned rate, unsigned duration,
                                      int has_video, unsigned dt, unsigned *ms) {
    if (!s || !rate || !duration || !ms || s->failed)
        return MEDIA_AUDIO_ERROR;
    if (s->active) {
        if (!s->started)
            return MEDIA_AUDIO_WAIT;
        uint64_t t = (uint64_t)s->played_frames * 1000u / rate;
        unsigned next = t >= duration ? duration - 1 : (unsigned)t;
        if (next > *ms)
            *ms = next;
        return MEDIA_AUDIO_WAIT;
    }
    if (!s->started || !s->submitted_frames || s->played_frames != s->submitted_frames)
        return MEDIA_AUDIO_ERROR;
    uint64_t t = ((uint64_t)s->played_frames * 1000u + rate - 1u) / rate;
    if (!has_video && t < duration)
        return MEDIA_AUDIO_ERROR;
    if (t > *ms)
        *ms = t > duration ? duration : (unsigned)t;
    if (has_video && *ms < duration) {
        unsigned left = duration - *ms;
        *ms += dt < left ? dt : left;
    }
    return *ms >= duration ? MEDIA_AUDIO_DONE : MEDIA_AUDIO_WAIT;
}
#endif
