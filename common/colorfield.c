/* A field of every colour (see colorfield.h). */
#include "colorfield.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define SWATCH 34

/* its colour at x, y of w x h */
static RGB at(int x, int y, int w, int h)
{
	double hue = 6.0 * x / (w > 1 ? w - 1 : 1), v = (double)y / (h > 1 ? h - 1 : 1);
	double c[3] = {fabs(hue - 3) - 1, 2 - fabs(hue - 2), 2 - fabs(hue - 4)};
	unsigned char o[3];
	for (int i = 0; i < 3; i++) {
		double k = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
		k = v < 0.5 ? 1 - (1 - k) * v * 2 : k * (1 - v) * 2;
		o[i] = (unsigned char)(k * 255 + 0.5);
	}
	return (RGB){o[0], o[1], o[2]};
}

void colorfield_draw(Widget *w, Surface *s, const RGB *now)
{
	int fw = w->w - SWATCH - 10;
	const int cell = 4;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x, w->y, fw, w->h, BEVEL_SUNKEN), bevel(s->pm, w->x + fw + 10, w->y, SWATCH, SWATCH, BEVEL_SUNKEN);
	if (!now)
		return;
	for (int y = 2; y < w->h - 2; y += cell)
		for (int x = 2; x < fw - 2; x += cell)
			fill(s->pm, w->x + x, w->y + y, x + cell > fw - 2 ? fw - 2 - x : cell, y + cell > w->h - 2 ? w->h - 2 - y : cell, at(x - 2, y - 2, fw - 4, w->h - 4));
	fill(s->pm, w->x + fw + 12, w->y + 2, SWATCH - 4, SWATCH - 4, *now);
}

int colorfield_event(Widget *w, XEvent *e, RGB *picked)
{
	int x, y, fw = w->w - SWATCH - 10;
	if (e->type == ButtonPress && e->xbutton.button == Button1)
		x = e->xbutton.x, y = e->xbutton.y;
	else if (e->type == MotionNotify && e->xmotion.state & Button1Mask)
		x = e->xmotion.x, y = e->xmotion.y;
	else
		return 0;
	if (w->disabled || (e->type == ButtonPress && x - w->x >= fw))
		return 0;
	x -= w->x + 2, y -= w->y + 2;
	x = x < 0 ? 0 : x > fw - 5 ? fw - 5 : x, y = y < 0 ? 0 : y > w->h - 5 ? w->h - 5 : y;
	*picked = at(x, y, fw - 4, w->h - 4);
	return 1;
}

int color_parse(const char *t, RGB *c)
{
	unsigned r, g, b;
	t += *t == '#';
	if (strlen(t) != 6 || strspn(t, "0123456789abcdefABCDEF") != 6 || sscanf(t, "%2x%2x%2x", &r, &g, &b) != 3)
		return 0;
	*c = (RGB){(unsigned char)r, (unsigned char)g, (unsigned char)b};
	return 1;
}

uint32_t hsl_rgb(double h, double s, double l)
{
	double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q, c[3];
	double t[3] = {h + 1.0 / 3, h, h - 1.0 / 3};
	for (int i = 0; i < 3; i++) {
		double x = t[i] < 0 ? t[i] + 1 : t[i] > 1 ? t[i] - 1 : t[i];
		c[i] = x < 1.0 / 6 ? p + (q - p) * 6 * x : x < 0.5 ? q : x < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - x) * 6 : p;
	}
	return (uint32_t)(c[0] * 255 + 0.5) << 16 | (uint32_t)(c[1] * 255 + 0.5) << 8 | (uint32_t)(c[2] * 255 + 0.5);
}

void rgb_hsl(uint32_t c, double *h, double *s, double *l)
{
	double r = (c >> 16 & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c & 255) / 255.0;
	double mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
	*l = (mx + mn) / 2;
	if (mx == mn) {
		*h = *s = 0;
		return;
	}
	double d = mx - mn;
	*s = *l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
	*h = mx == r ? (g - b) / d + (g < b ? 6 : 0) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
	*h /= 6;
}
