#ifndef LV_VOICE_NAME_H
#define LV_VOICE_NAME_H
#include <stdint.h>
#include <stddef.h>
/* Convert existing saved title-cell codes to original PS1-style romaji.
   Returns 1 only for valid complete name; no unrecognized modifier is dropped. */
/* Original voiced/semivoiced marks modify the preceding glyph in place.
   Raw 0..64 older saves remain readable; tagged bytes store one composed glyph. */
static inline int voice_cell_decode(unsigned v, unsigned *base, unsigned *mark) {
    if (v < 65) {
        *base = v;
        *mark = 0;
        return 1;
    }
    if (v < 128)
        return 0;
    unsigned b = v & 63u, m = v >= 192 ? 39u : 26u;
    if (m == 39) {
        if (!(b == 7 || b == 20 || b == 33 || b == 46 || b == 59))
            return 0;
    } else if (!(b == 7 || b == 20 || b == 33 || b == 46 || b == 59 || b == 11 || b == 24 ||
                 b == 37 || b == 50 || b == 63 || b == 10 || b == 23 || b == 36 || b == 49 ||
                 b == 62 || b == 9 || b == 48 || b == 61))
        return 0;
    *base = b;
    *mark = m;
    return 1;
}
int voice_name_append(unsigned char *, unsigned *, unsigned);
int voice_romaji(const unsigned char *, unsigned, char *, size_t);
/* Original PS1 spoken name: name_entry_to_romaji omits handakuten
   PI/PU/PE/PO and their small-Y forms. Empty is a valid spoken result. */
int voice_psx_romaji(const unsigned char *, unsigned, char *, size_t);
typedef struct {
    char key[8];
    uint32_t offset, frames;
} VoiceSample;
typedef struct {
    VoiceSample sample[700];
    unsigned count, first_frames, last_frames, raw;
} VoiceBank;
typedef struct {
    unsigned index[24], count;
    char missing[8];
} VoicePlan;
int voice_plan(const VoiceBank *, const char *, VoicePlan *);
/* Build the exact requested name's cached dialogue files using locally imported
   original web samples and declared sample-name table. 0 missing, -1 invalid. */
void voice_clear_error(void);
const char *voice_error_en(void);
const char *voice_error_ru(void);
int voice_generate_dialogue(const char *, const unsigned char *, unsigned, char *, size_t);
#endif
