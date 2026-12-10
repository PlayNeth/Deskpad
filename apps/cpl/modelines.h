/* Video timings for custom resolutions (ported from XControl's, checked there against edid-decode):
 * VESA CVT 1.2 (standard blanking, reduced blanking v1 and v2), GTF, or a modeline typed in. */
#ifndef DESKPAD_MODELINES_H
#define DESKPAD_MODELINES_H

#include <stddef.h>

enum { ML_CVT, ML_CVT_RB, ML_CVT_RB2, ML_GTF, ML_MANUAL };

typedef struct {
	int width, height, clock_khz;
	int hsync_start, hsync_end, htotal, vsync_start, vsync_end, vtotal;
	int hsync_positive, vsync_positive, standard;
	double requested_hz;
} Modeline;

/* 0 when it worked; -1 when the formula gives timings no display can use */
int modeline_generate(int standard, int w, int h, double hz, Modeline *m);
/* 'Modeline "name" 25.175 640 656 752 800 480 490 492 525 -HSync -VSync' (the word and the name optional);
   0 when it's one */
int modeline_parse(const char *text, Modeline *m);
double modeline_refresh(const Modeline *m);
/* its name, unique per timing: "1920x1080_75.00R" */
void modeline_name(const Modeline *m, char *out, size_t n);
/* xrandr --newmode's arguments after the name: "148.500 1920 2008 2052 2200 1080 1084 1089 1125 +hsync +vsync" */
void modeline_args(const Modeline *m, char *out, size_t n);

#endif
