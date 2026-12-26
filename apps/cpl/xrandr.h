/* The displays as `xrandr --query` lists them: the connected ones, each with its modes and their refresh rates;
 * for Display Properties and Advanced Display Properties. */
#ifndef DESKPAD_CPL_XRANDR_H
#define DESKPAD_CPL_XRANDR_H

#define MAX_OUTPUTS 8
#define MAX_MODES 64
#define MAX_RATES 16

typedef struct {
	int w, h, nrates;
	double rates[MAX_RATES];     /* fastest first */
	char names[MAX_RATES][48];   /* (each rate's mode name: "1920x1080", or a custom one's "1920x1080_75.00R") */
} Mode;
typedef struct {
	char name[64];
	int connected, active, primary;
	int cur_w, cur_h;            /* (the mode's own, however it's rotated) */
	double cur_rate;
	char cur_mode[48];
	Mode modes[MAX_MODES];       /* smallest first (Display's slider: Less to More) */
	int nmodes;
} Output;

/* the connected displays (whose names are safe to put in a command line); how many */
int xrandr_query(Output *outs, int max);
/* an output's or a mode's name, before it goes into a command line: letters, digits, - _ . only */
int xrandr_safe_name(const char *s);

#endif
