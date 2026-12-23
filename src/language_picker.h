#ifndef LV_LANGUAGE_PICKER_H
#define LV_LANGUAGE_PICKER_H
#include "title.h"
#include "hub.h"
int language_picker_emit(const Title *, const Hub *, int, int, uint32_t, const HubGpuCommands *);
void language_picker_draw(const Title *, const Hub *, uint32_t *, int, int, int, uint32_t);
#endif
