/* An analog clock, drawn smoothly: the taskbar clock's calendar and Date/Time Properties show it. */
#ifndef DESKPAD_CLOCKFACE_H
#define DESKPAD_CLOCKFACE_H

#include "draw.h"

/* round cx, cy, r to its edge (logical pixels), its hands at that time; right way round in a mirrored window */
void clockface_draw(Surface *s, int cx, int cy, int r, int hour, int min, int sec);

#endif
