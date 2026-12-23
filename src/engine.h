#ifndef LV_ENGINE_H
#define LV_ENGINE_H
#include <stdint.h>
enum { MAX_NODES = 64, MAX_CUES = 512 };
typedef struct {
    char id[21], req[21], kind[13], title[49];
    int floor, slot, duration, parent;
} Node;
typedef struct {
    int node, lang, start, end;
    char text[769];
} Cue;
typedef struct {
    Node nodes[MAX_NODES];
    Cue cues[MAX_CUES];
    int n, c;
    uint32_t fingerprint;
} Catalog;
typedef struct {
    int selected, lang, playing, paused, ms, dirty;
    uint32_t gen;
    uint64_t seen;
} Game;
enum Key { K_LEFT, K_RIGHT, K_UP, K_DOWN, K_X, K_O, K_TRI, K_SKIP_L, K_SKIP_R, K_SQUARE, K_START };
int catalog_load(Catalog *, const char *);
int open_node(const Catalog *, const Game *, int);
void game_key(const Catalog *, Game *, enum Key);
void game_step(const Catalog *, Game *, int);
const char *game_caption(const Catalog *, const Game *);
int save_load(const Catalog *, Game *, const char *dir);
int save_write(const Catalog *, Game *, const char *dir);
#endif
