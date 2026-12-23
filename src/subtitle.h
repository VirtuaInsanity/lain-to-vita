#ifndef LV_SUBTITLE_H
#define LV_SUBTITLE_H
#include <stdint.h>
#include <stddef.h>
enum { SUB_EN = 0, SUB_RU = 1, SUB_OFF = 2 };
typedef struct {
    unsigned char *bytes;
    const unsigned char *index, *cues, *text;
    uint32_t entries, cue_count, text_bytes;
} SubtitlePack;
typedef struct {
    const char *text;
    uint32_t start, end, identity;
    int language;
} SubtitleCue;
int subtitle_load(SubtitlePack *, const char *path);
void subtitle_close(SubtitlePack *);
SubtitleCue subtitle_at(const SubtitlePack *, const char *track, int language, uint32_t ms);
int subtitle_has(const SubtitlePack *, const char *track, int language);
#endif
