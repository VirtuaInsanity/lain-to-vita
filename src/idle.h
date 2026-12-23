#ifndef LV_IDLE_H
#define LV_IDLE_H
#include "media_view.h"
#include "app.h"
typedef struct {
    char id[16];
    int video;
    unsigned site;
} IdleChoice;
typedef struct {
    Clip clip;
    MediaView visual;
    unsigned ms, duration, audio_rate;
    int active, paused, audible;
    IdleChoice choice;
} IdleScene;
IdleChoice idle_pick(unsigned, unsigned, uint32_t *);
int idle_voice_folder(const char *, IdleChoice, char *, size_t);
int idle_video_path(const char *, IdleChoice, char *, size_t);
int idle_open(IdleScene *, const char *, IdleChoice);
void idle_close(IdleScene *);
int idle_tick(IdleScene *, int); /* -1 incomplete audio, 0 running, 1 complete */
int idle_key(IdleScene *, enum Key);
int idle_draw(IdleScene *, uint32_t *, int);
int idle_orb_load(const char *, unsigned char *);
void idle_orb_draw(const unsigned char *, float, float, unsigned, uint32_t *, int);
#endif
