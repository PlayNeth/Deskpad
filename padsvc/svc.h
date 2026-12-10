/* deskpad-pads, the controller service: what its parts share. The mapping, the gyro and the touchpad's
 * gestures are pure logic (events in, events out), as in XControl, where they came from. */
#ifndef DESKPAD_SVC_H
#define DESKPAD_SVC_H

#include "padcfg.h"

#include <linux/input.h>
#include <stdint.h>

typedef struct { int type, code, value; } Ev;
#define EV_MAX_OUT 128

double now_s(void);   /* (monotonic) */

/* ---------- the buttons: the controller's events in, the Xbox pad's out ---------- */
typedef struct {
	unsigned char map[PS_NSOURCES];
	uint64_t held[XB_NTARGETS];   /* (the sources holding each target down) */
	int trigger[2];               /* the analog L2/R2, 0..255 */
	int analog[2];                /* (they reach LT/RT only while L2/R2 are mapped there) */
	int hat[4];                   /* (left, right, up, down as last reported) */
	int out[32];                  /* (what was last sent, per output: no repeats) */
} Mapper;

void mapper_init(Mapper *m, const unsigned char *map);
/* one event from the gamepad device; the output events (no SYN) added to out[*n] */
void mapper_feed(Mapper *m, int type, int code, int value, Ev *out, int *n);
/* a "button" that's not the gamepad device's: a gesture, the touchpad's click */
void mapper_press(Mapper *m, int source, int down, Ev *out, int *n);

/* ---------- the gyro ---------- */
typedef struct {
	PadGyro s;
	int raw[6];
	uint32_t stamp;
	int have_stamp;
	double dt;
	double bias[3], grav[3], smooth[2], remainder[2], stick[2];
	int button, toggled, calibrated;
	double still_t, still_sum[3], still_first[3];
	int still_n, still_on;
	double manual_left, manual_sum[3];
	int manual_n, manual_on;
} Gyro;

void gyro_init(Gyro *g, const PadGyro *s);
void gyro_set(Gyro *g, const PadGyro *s);
void gyro_press(Gyro *g, int down);
void gyro_calibrate(Gyro *g);
const char *gyro_status(const Gyro *g);
/* a motion sensor event: 1 with *dx, *dy set (mouse counts), 2 when the stick changed, else 0 */
int gyro_feed(Gyro *g, int type, int code, int value, int *dx, int *dy);
int gyro_stick_value(const Gyro *g, int axis, int physical);

/* ---------- the touchpad ---------- */
typedef struct {
	PadTouch s;
	int w, h, x, y, touching, clicked, click_seen, have_start;
	double sx, sy, st;            /* (where and when the finger came down) */
	int pending_src[4];
	double pending_at[4];
	int npending;
	double stick[2];
} Gestures;

enum { G_NONE, G_PRESS, G_STICK };
typedef struct { int kind, source, down; } GAction;

void gestures_init(Gestures *g, const PadTouch *s, int w, int h);
void gestures_set(Gestures *g, const PadTouch *s);
int gestures_feed(Gestures *g, int type, int code, int value, GAction *out);   /* (up to 2) */
int gestures_tick(Gestures *g, GAction *out, int max);
double gestures_next_due(const Gestures *g);   /* seconds, or -1 */

#endif
