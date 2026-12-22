/* The touchpad: its click in halves or corners, swipes, and the touchpad as a stick. Swipes are short
 * presses: the release comes a moment later (gestures_tick), so games that look once a frame see them. */
#include "svc.h"
#include "util.h"

#include <math.h>
#include <string.h>

#define SWIPE_MIN 0.25      /* of the touchpad's width */
#define SWIPE_TIME 0.6      /* seconds, at most */
#define PRESS_TIME 0.08     /* how long a swipe's press lasts */
#define STICK_RADIUS 0.2    /* of the width: the finger this far is the stick all the way */

void gestures_set(Gestures *g, const PadTouch *s)
{
	g->s = *s;
}

void gestures_init(Gestures *g, const PadTouch *s, int w, int h)
{
	memset(g, 0, sizeof *g);
	g->w = w > 1 ? w : 1, g->h = h > 1 ? h : 1;
	g->clicked = -1;
	gestures_set(g, s);
}

/* the click "button" under the finger */
static int area(const Gestures *g)
{
	if (g->s.click == CLICK_WHOLE)
		return PS_TOUCHPAD;
	int left = g->x < g->w / 2, top = g->y < g->h / 2;
	if (g->s.click == CLICK_HALVES)
		return left ? PS_TOUCH_LEFT : PS_TOUCH_RIGHT;
	return top ? (left ? PS_TOUCH_TL : PS_TOUCH_TR) : (left ? PS_TOUCH_BL : PS_TOUCH_BR);
}

static int stick(Gestures *g, GAction *out)
{
	double s[2] = {0, 0};
	if (g->touching && g->have_start) {
		double r = STICK_RADIUS * g->w, dx = (g->x - g->sx) / r, dy = (g->y - g->sy) / r, mag = hypot(dx, dy);
		if (mag > 1)
			dx /= mag, dy /= mag;
		s[0] = rint(dx * 10000) / 10000, s[1] = rint(dy * 10000) / 10000;
	}
	if (s[0] == g->stick[0] && s[1] == g->stick[1])
		return 0;
	g->stick[0] = s[0], g->stick[1] = s[1];
	*out = (GAction){G_STICK, 0, 0};
	return 1;
}

static int lift(Gestures *g, GAction *out)
{
	if (g->s.stick != TSTICK_OFF) {   /* (a stick then: no swipes) */
		g->stick[0] = g->stick[1] = 0;
		*out = (GAction){G_STICK, 0, 0};
		return 1;
	}
	if (!g->s.swipes || g->click_seen || !g->have_start || g->npending == 4)
		return 0;
	double dx = g->x - g->sx, dy = g->y - g->sy, t = now_s();
	if (t - g->st > SWIPE_TIME || hypot(dx, dy) < SWIPE_MIN * g->w)
		return 0;
	int src = fabs(dx) >= fabs(dy) ? (dx > 0 ? PS_SWIPE_RIGHT : PS_SWIPE_LEFT) : (dy > 0 ? PS_SWIPE_DOWN : PS_SWIPE_UP);
	g->pending_src[g->npending] = src;
	g->pending_at[g->npending++] = t + PRESS_TIME;
	*out = (GAction){G_PRESS, src, 1};
	return 1;
}

int gestures_feed(Gestures *g, int type, int code, int value, GAction *out)
{
	if (type == EV_ABS && code == ABS_X)
		g->x = value;
	else if (type == EV_ABS && code == ABS_Y)
		g->y = value;
	else if (type == EV_KEY && code == BTN_TOUCH) {
		if (value && !g->touching) {
			g->touching = 1, g->click_seen = 0;
			g->have_start = 0;   /* (taken at this touch's first position: its report's end) */
		} else if (!value && g->touching) {
			g->touching = 0;
			return lift(g, out);
		}
	} else if (type == EV_KEY && code == BTN_LEFT) {
		if (value && g->clicked < 0) {
			g->clicked = area(g), g->click_seen = 1;
			*out = (GAction){G_PRESS, g->clicked, 1};
			return 1;
		}
		if (!value && g->clicked >= 0) {
			*out = (GAction){G_PRESS, g->clicked, 0};
			g->clicked = -1;
			return 1;
		}
	} else if (type == EV_SYN && code == SYN_REPORT) {
		if (g->touching && !g->have_start) {
			g->sx = g->x, g->sy = g->y, g->st = now_s();
			g->have_start = 1;
		}
		if (g->s.stick != TSTICK_OFF)
			return stick(g, out);
	}
	return 0;
}

int gestures_tick(Gestures *g, GAction *out, int max)
{
	double t = now_s();
	int n = 0;
	for (int i = 0; i < g->npending; i++)   /* (in the order they came) */
		if (g->pending_at[i] <= t && n < max) {
			out[n++] = (GAction){G_PRESS, g->pending_src[i], 0};
			g->npending--;
			memmove(g->pending_src + i, g->pending_src + i + 1, sizeof *g->pending_src * (size_t)(g->npending - i));
			memmove(g->pending_at + i, g->pending_at + i + 1, sizeof *g->pending_at * (size_t)(g->npending - i));
			i--;
		}
	return n;
}

double gestures_next_due(const Gestures *g)
{
	double due = -1, t = now_s();
	for (int i = 0; i < g->npending; i++) {
		double d = g->pending_at[i] - t;
		if (d < 0)
			d = 0;
		if (due < 0 || d < due)
			due = d;
	}
	return due;
}
