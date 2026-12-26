/* Gyro aiming: the motion sensors turned into mouse movement or the right stick.
 *
 * Axes as hid-playstation reports them (the controller flat, face up): gyro ABS_RX pitch (nose up +), ABS_RY
 * yaw (turning left +), ABS_RZ roll, in 1/1024 deg/s; accelerometer ABS_X, ABS_Y (up: +1 g when flat), ABS_Z,
 * in 1/8192 g; MSC_TIMESTAMP in microseconds (wrapping at 2^32). */
#include "svc.h"

#include <math.h>
#include <string.h>

#define GYRO_RES 1024.0
#define ACCEL_RES 8192.0
/* the feel (deg/s): below TIGHTEN, movement shrinks toward nothing (a hand's tremor, drift left over);
   between SMOOTH_LO and SMOOTH_HI it's smoothed less and less; above, it's as it comes */
#define TIGHTEN 1.0
#define SMOOTH_LO 2.0
#define SMOOTH_HI 6.0
#define SMOOTH_TAU 0.06
/* calibrating by itself: this still (deg/s from where it started) for this long (s) */
#define STILL_NOISE 1.2
#define STILL_TIME 1.5
#define STILL_MAX 6.0

void gyro_set(Gyro *g, const PadGyro *s)
{
	if (s->button != g->s.button)
		g->button = 0;   /* (another switch: the old one's release wouldn't be heard) */
	g->s = *s;
}

void gyro_init(Gyro *g, const PadGyro *s)
{
	memset(g, 0, sizeof *g);
	gyro_set(g, s);
	g->raw[ABS_Y] = (int)ACCEL_RES;
	g->grav[1] = 1.0;
	g->dt = -1;
}

void gyro_press(Gyro *g, int down)
{
	if (g->s.mode == GYRO_TOGGLE && down && !g->button)
		g->toggled = !g->toggled;
	g->button = down;
}

static int active(const Gyro *g)
{
	switch (g->s.mode) {
	case GYRO_ALWAYS: return 1;
	case GYRO_HOLD: return g->button;
	case GYRO_HOLD_OFF: return !g->button;
	}
	return g->toggled;
}

void gyro_calibrate(Gyro *g)   /* (it should lie still: what it reads for two seconds is its drift) */
{
	g->manual_on = 1;
	g->manual_left = 2.0;
	g->manual_n = 0;
	memset(g->manual_sum, 0, sizeof g->manual_sum);
}

const char *gyro_status(const Gyro *g)
{
	return g->manual_on ? "calibrating" : g->calibrated ? "calibrated" : "uncalibrated";
}

static void still_restart(Gyro *g, const double *rate)
{
	g->still_on = 1;
	g->still_t = 0;
	g->still_n = 0;
	memset(g->still_sum, 0, sizeof g->still_sum);
	memcpy(g->still_first, rate, sizeof g->still_first);
}

static void calibration(Gyro *g, const double *rate, double dt)
{
	if (g->manual_on) {
		for (int i = 0; i < 3; i++)
			g->manual_sum[i] += rate[i];
		g->manual_n++;
		if ((g->manual_left -= dt) <= 0) {
			for (int i = 0; i < 3; i++)
				g->bias[i] = g->manual_sum[i] / g->manual_n;
			g->calibrated = 1;
			g->manual_on = 0;
		}
		return;
	}
	if (!g->s.auto_cal)
		return;
	/* lying still (no hand holds it that steady): its drift learned from it */
	int moved = !g->still_on;
	for (int i = 0; i < 3 && !moved; i++)
		moved = fabs(rate[i] - g->still_first[i]) > STILL_NOISE || fabs(rate[i]) > STILL_MAX;
	if (moved) {
		still_restart(g, rate);
		return;
	}
	g->still_t += dt;
	for (int i = 0; i < 3; i++)
		g->still_sum[i] += rate[i];
	g->still_n++;
	if (g->still_t >= STILL_TIME) {
		for (int i = 0; i < 3; i++)
			g->bias[i] = g->still_sum[i] / g->still_n;
		g->calibrated = 1;
		still_restart(g, rate);
	}
}

/* (horizontal, vertical) turning in deg/s: + is left and up */
static void axes(const Gyro *g, double pitch, double yaw, double roll, double *h, double *v)
{
	*v = pitch;
	if (g->s.space == SPACE_ROLL)
		*h = -roll;
	else if (g->s.space == SPACE_YAW)
		*h = yaw;
	else {   /* the player's: turning around the real world's up, however it's held */
		double world = g->grav[1] * yaw + g->grav[2] * roll, local = hypot(yaw, roll);
		double mag = fmin(fabs(world) * 1.41, local);
		*h = copysign(mag, world);
	}
}

static void feel(Gyro *g, double *h, double *v, double dt)
{
	double speed = hypot(*h, *v);
	if (speed <= 0) {
		g->smooth[0] = g->smooth[1] = 0;
		*h = *v = 0;
		return;
	}
	double k = fmin(1.0, dt / SMOOTH_TAU);   /* (smoothing only slow movement: quick turns stay quick) */
	g->smooth[0] += (*h - g->smooth[0]) * k;
	g->smooth[1] += (*v - g->smooth[1]) * k;
	double direct = fmin(1.0, fmax(0.0, (speed - SMOOTH_LO) / (SMOOTH_HI - SMOOTH_LO)));
	*h = *h * direct + g->smooth[0] * (1 - direct);
	*v = *v * direct + g->smooth[1] * (1 - direct);
	if (speed < TIGHTEN)
		*h *= speed / TIGHTEN, *v *= speed / TIGHTEN;
}

/* turning speed into the stick (-1..1, x right +, y down +), starting past the game's dead zone */
static void deflect(const Gyro *g, double h, double v, double *out)
{
	if (g->s.stick_speed <= 0) {
		out[0] = out[1] = 0;
		return;
	}
	double x = -h / g->s.stick_speed, y = -v / g->s.stick_speed, mag = hypot(x, y);
	if (mag < 1e-3) {
		out[0] = out[1] = 0;
		return;
	}
	double dz = g->s.stick_dz / 100.0, len = dz + (1 - dz) * fmin(mag, 1.0);
	out[0] = rint(x / mag * len * 10000) / 10000;   /* (to 4 places, as XControl's: ties to even) */
	out[1] = rint(y / mag * len * 10000) / 10000;
}

static int frame(Gyro *g, double dt, int *dx, int *dy)
{
	double rate[3] = {g->raw[ABS_RX] / GYRO_RES, g->raw[ABS_RY] / GYRO_RES, g->raw[ABS_RZ] / GYRO_RES};
	double accel[3] = {g->raw[ABS_X] / ACCEL_RES, g->raw[ABS_Y] / ACCEL_RES, g->raw[ABS_Z] / ACCEL_RES};
	calibration(g, rate, dt);
	double pitch = rate[0] - g->bias[0], yaw = rate[1] - g->bias[1], roll = rate[2] - g->bias[2];
	double n = sqrt(accel[0] * accel[0] + accel[1] * accel[1] + accel[2] * accel[2]);
	if (n > 0.5 && n < 1.5) {   /* (which way is up, slowly: turning doesn't shake it) */
		double k = fmin(1.0, dt / 0.2);
		for (int i = 0; i < 3; i++)
			g->grav[i] += (accel[i] / n - g->grav[i]) * k;
	}
	double h, v;
	axes(g, pitch, yaw, roll, &h, &v);
	if (g->s.invert_x)
		h = -h;
	if (g->s.invert_y)
		v = -v;
	feel(g, &h, &v, dt);
	if (!active(g)) {
		h = v = 0;
		g->remainder[0] = g->remainder[1] = 0;
	}
	if (g->s.output == GYRO_MOUSE) {   /* (turning left moves left; nose up moves up) */
		double mx = -h * dt * g->s.sens + g->remainder[0], my = -v * dt * g->s.sens + g->remainder[1];
		int ix = (int)mx, iy = (int)my;   /* (toward zero: the rest waits for the next report) */
		g->remainder[0] = mx - ix, g->remainder[1] = my - iy;
		*dx = ix, *dy = iy;
		return ix || iy ? 1 : 0;
	}
	if (g->s.output == GYRO_STICK) {
		double s[2];
		deflect(g, h, v, s);
		int changed = s[0] != g->stick[0] || s[1] != g->stick[1];
		g->stick[0] = s[0], g->stick[1] = s[1];
		return changed ? 2 : 0;
	}
	return 0;
}

int gyro_feed(Gyro *g, int type, int code, int value, int *dx, int *dy)
{
	if (type == EV_ABS && code >= 0 && code <= ABS_RZ)
		g->raw[code] = value;
	else if (type == EV_MSC && code == MSC_TIMESTAMP) {
		g->dt = g->have_stamp ? (double)((uint32_t)value - g->stamp) / 1e6 : -1;
		g->stamp = (uint32_t)value;
		g->have_stamp = 1;
	} else if (type == EV_SYN && code == SYN_REPORT) {
		double dt = g->dt;
		g->dt = -1;
		if (dt > 0)
			return frame(g, fmin(dt, 0.05), dx, dy);
	}
	return 0;
}

int gyro_stick_value(const Gyro *g, int axis, int physical)
{
	if (g->s.output != GYRO_STICK)
		return physical;
	double v = physical + g->stick[axis == ABS_RX ? 0 : 1] * 32767;
	return v < -32768 ? -32768 : v > 32767 ? 32767 : (int)lround(v);
}
