/* A colour more or less full, lighter or darker (plot.h): as Office's themes count it. */
#include <math.h>
#include <stdint.h>

#include "plot.h"

static double hue(double p, double q, double t)
{
	t = t < 0 ? t + 1 : t > 1 ? t - 1 : t;
	return t < 1.0 / 6 ? p + (q - p) * 6 * t : t < 0.5 ? q : t < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - t) * 6 : p;
}

uint32_t color_lum(uint32_t c, double sm, double lm, double lo)
{
	double r = (c >> 16 & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c & 255) / 255.0, mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), h = 0, s = 0, l = (mx + mn) / 2;
	if (mx > mn) {
		double d = mx - mn;
		s = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
		h = (mx == r ? (g - b) / d + (g < b ? 6 : 0) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4) / 6;
	}
	s = fmin(fmax(s * sm, 0), 1), l = fmin(fmax(l * lm + lo, 0), 1);
	double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
	if (s <= 0)
		r = g = b = l;
	else
		r = hue(p, q, h + 1.0 / 3), g = hue(p, q, h), b = hue(p, q, h - 1.0 / 3);
	return (uint32_t)lround(r * 255) << 16 | (uint32_t)lround(g * 255) << 8 | (uint32_t)lround(b * 255);
}
