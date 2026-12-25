/* A field of every colour, picked from by pointing: all the hues across, from white at the top to black at the foot, and
 * the colour as it is beside it (a UI_CUSTOM widget's draw and event call these). */
#ifndef DESKPAD_COLORFIELD_H
#define DESKPAD_COLORFIELD_H
#include "ui.h"

#include <stdint.h>

void colorfield_draw(Widget *w, Surface *s, const RGB *now);   /* (now NULL: greyed, nothing to pick) */
int colorfield_event(Widget *w, XEvent *e, RGB *picked);       /* 1: one was (a press, or dragged over) */
int color_parse(const char *t, RGB *c);                        /* "#1F5FD0", with its # or without; 0: it isn't one */
/* 0xRRGGBB as hue, saturation and lightness (each 0 to 1), and back */
void rgb_hsl(uint32_t c, double *h, double *s, double *l);
uint32_t hsl_rgb(double h, double s, double l);
#endif
