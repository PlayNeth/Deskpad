/* The buttons: a PlayStation controller's events (hid-playstation's codes) into an Xbox 360 controller's
 * (xpad's), each button sent where the layout says. */
#include "svc.h"

#include <limits.h>
#include <string.h>

/* the gamepad device's code for each real button (the d-pad comes as a hat; the touchpad's click comes from
   the touchpad device; the DualSense Edge's Fn buttons are BTN_TRIGGER_HAPPY1 and 2, its paddles 3 and 4) */
static const int source_code[PS_NBUTTONS] = {
    BTN_SOUTH, BTN_EAST, BTN_WEST, BTN_NORTH, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_THUMBL, BTN_THUMBR, BTN_SELECT,
    BTN_START, BTN_MODE, BTN_LEFT, 0, 0, 0, 0, BTN_TRIGGER_HAPPY3, BTN_TRIGGER_HAPPY4, BTN_TRIGGER_HAPPY1, BTN_TRIGGER_HAPPY2};

/* the Xbox pad's buttons (its X is BTN_NORTH, its Y BTN_WEST), in the order they're sent */
static const struct { int target, code; } buttons[] = {
    {XB_A, BTN_SOUTH}, {XB_B, BTN_EAST}, {XB_X, BTN_NORTH}, {XB_Y, BTN_WEST}, {XB_LB, BTN_TL}, {XB_RB, BTN_TR},
    {XB_BACK, BTN_SELECT}, {XB_START, BTN_START}, {XB_GUIDE, BTN_MODE}, {XB_LS, BTN_THUMBL}, {XB_RS, BTN_THUMBR}};
#define NBUTTONS 11
enum { OUT_Z = NBUTTONS, OUT_RZ, OUT_HX, OUT_HY, OUT_STICK };   /* (then the four stick axes) */

void mapper_init(Mapper *m, const unsigned char *map)
{
	memset(m, 0, sizeof *m);
	memcpy(m->map, map, sizeof m->map);
	m->analog[0] = map[PS_L2] == XB_LT;
	m->analog[1] = map[PS_R2] == XB_RT;
	for (int i = 0; i < 32; i++)
		m->out[i] = INT_MIN;
}

static void press(Mapper *m, int source, int down)
{
	int t = m->map[source];
	if (t >= XB_NONE)
		return;
	if (down)
		m->held[t] |= 1ull << source;
	else
		m->held[t] &= ~(1ull << source);
}

static int value(const Mapper *m, int t)
{
	int on = m->held[t] != 0;
	if (t == XB_LT || t == XB_RT) {   /* (L2/R2's own pull, unless something else holds it all the way) */
		int k = t == XB_RT, src = k ? PS_R2 : PS_L2;
		int analog = m->analog[k] && m->map[src] == t ? m->trigger[k] : 0;
		int others = (m->held[t] & ~(1ull << src)) != 0 || (on && !m->analog[k]);
		return others ? 255 : analog;
	}
	return on;
}

static void emit(Mapper *m, int slot, int type, int code, int v, Ev *out, int *n)
{
	if (m->out[slot] == v || *n >= EV_MAX_OUT)
		return;
	m->out[slot] = v;
	out[(*n)++] = (Ev){type, code, v};
}

static void changes(Mapper *m, Ev *out, int *n)
{
	for (int i = 0; i < NBUTTONS; i++)
		emit(m, i, EV_KEY, buttons[i].code, value(m, buttons[i].target), out, n);
	emit(m, OUT_Z, EV_ABS, ABS_Z, value(m, XB_LT), out, n);
	emit(m, OUT_RZ, EV_ABS, ABS_RZ, value(m, XB_RT), out, n);
	emit(m, OUT_HX, EV_ABS, ABS_HAT0X, value(m, XB_DPAD_RIGHT) - value(m, XB_DPAD_LEFT), out, n);
	emit(m, OUT_HY, EV_ABS, ABS_HAT0Y, value(m, XB_DPAD_DOWN) - value(m, XB_DPAD_UP), out, n);
}

static void hat(Mapper *m, int k, int source, int down)
{
	if (m->hat[k] == down)
		return;
	m->hat[k] = down;
	press(m, source, down);
}

/* 0..255 (with 128 the middle) to -32768..32767 */
static int stick(int v)
{
	int d = v - 128;
	long out = d >= 0 ? ((long)d * 32767 + 63) / 127 : (long)d * 256;
	return out < -32768 ? -32768 : out > 32767 ? 32767 : (int)out;
}

void mapper_feed(Mapper *m, int type, int code, int value_, Ev *out, int *n)
{
	if (type == EV_KEY) {
		for (int s = 0; s < PS_NBUTTONS; s++)
			if (source_code[s] && source_code[s] == code)
				press(m, s, value_ != 0);
		changes(m, out, n);
	} else if (type == EV_ABS) {
		switch (code) {
		case ABS_X: case ABS_Y: case ABS_RX: case ABS_RY: {
			int slot = OUT_STICK + (code == ABS_X ? 0 : code == ABS_Y ? 1 : code == ABS_RX ? 2 : 3);
			emit(m, slot, EV_ABS, code, stick(value_), out, n);
			break;
		}
		case ABS_Z: case ABS_RZ:
			m->trigger[code == ABS_RZ] = value_;
			changes(m, out, n);
			break;
		case ABS_HAT0X:
			hat(m, 0, PS_DPAD_LEFT, value_ < 0);
			hat(m, 1, PS_DPAD_RIGHT, value_ > 0);
			changes(m, out, n);
			break;
		case ABS_HAT0Y:
			hat(m, 2, PS_DPAD_UP, value_ < 0);
			hat(m, 3, PS_DPAD_DOWN, value_ > 0);
			changes(m, out, n);
			break;
		}
	}
}

void mapper_press(Mapper *m, int source, int down, Ev *out, int *n)
{
	if (source >= 0 && source < PS_NSOURCES)
		press(m, source, down);
	changes(m, out, n);
}
