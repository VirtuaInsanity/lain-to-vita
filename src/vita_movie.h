#ifndef LV_VITA_MOVIE_H
#define LV_VITA_MOVIE_H
#include <stdint.h>
typedef enum {
    VM_OK = 0,
    VM_UNAVAILABLE,
    VM_INVALID_PATH,
    VM_SYSTEM_ERROR,
    VM_SOURCE_REJECTED
} VitaMovieStatus;
typedef struct {
    void *base;
    unsigned size;
    int uid;
    unsigned claimed;
} VitaFrameSlot;
typedef struct {
    int handle, opened, owns_module;
    int system_result;
    VitaFrameSlot frames[16];
} VitaMovie;
/* Decoder diagnostic only; use a zero-initialized object, one instance.
   Preserves LVC as the application playback path. */
VitaMovieStatus vita_movie_probe_open(VitaMovie *movie, const char *local_path);
void vita_movie_close(VitaMovie *movie);
int vita_movie_pause(VitaMovie *movie, int paused);
typedef struct {
    uint64_t clock, pts;
    unsigned width, height, allocation_bytes, audio_bytes, audio_rate, audio_channels;
} VitaVisualInfo;
/* Experimental fixed 320x240 output only; 2=new converted frame, 1=waiting,
   0=stopped, -2=unrecognized/unowned layout; never assumes a generic buffer. */
int vita_movie_visual(VitaMovie *, VitaVisualInfo *, uint32_t *, unsigned, unsigned, unsigned, int);
int vita_movie_poll(VitaMovie *movie, uint64_t *clock_ms, uint64_t *frame_pts_ms, unsigned *width,
                    unsigned *height);
#endif
