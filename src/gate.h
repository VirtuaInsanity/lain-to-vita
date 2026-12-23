#ifndef LV_GATE_H
#define LV_GATE_H
#include <stdint.h>
#include "hub.h"
typedef struct {
    unsigned w, h;
    const unsigned char *rgba;
} GateArt;
typedef struct {
    unsigned char *storage;
    GateArt art[10];
    float vertices[52][5];
    uint16_t indices[84];
    unsigned level, ready_ms, generation;
    unsigned char *gpu_storage;
    GateArt gpu_side[2], gpu_mirror, gpu_prompt[2];
} Gate;
int gate_load(Gate *, const char *root, unsigned level); /* 0 missing, -1 corrupt, 1 loaded */
void gate_close(Gate *);
int gate_draw(const Gate *, uint32_t ms, uint32_t *fb, int stride);
unsigned gate_ready_ms(void);
int gate_emit_scene(Gate *, uint32_t, const HubGpuCommands *);
#endif
