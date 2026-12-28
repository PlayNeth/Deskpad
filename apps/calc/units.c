/* The units of Calculator's Unit Conversion. Each is a fraction of its kind's first measure, two whole numbers that a long double
 * holds exactly, so nothing's lost before the one division. All are exact by definition but where a comment says otherwise: the
 * inch is 0.0254 m and the pound 0.45359237 kg (the international yard and pound agreement of 1959), the US gallon 231 cubic
 * inches, the imperial one 4.54609 L (the UK's Weights and Measures Act 1985), the standard gravity 9.80665 m/s2 (1901). */
#include "units.h"
#include "i18n.h"
#include "util.h"

#include <float.h>
#include <math.h>

#define U(id, name, num, den) {id, name, num##L, den##L, 0, 0}

static const Unit length[] = {   /* (meters) */
	U("nm", N_("Nanometers"), 1, 1e9), U("um", N_("Micrometers"), 1, 1e6), U("mm", N_("Millimeters"), 1, 1000.),
	U("cm", N_("Centimeters"), 1, 100.), U("m", N_("Meters"), 1, 1.), U("km", N_("Kilometers"), 1000, 1.),
	U("in", N_("Inches"), 254, 10000.), U("ft", N_("Feet"), 3048, 10000.), U("yd", N_("Yards"), 9144, 10000.),
	U("mi", N_("Miles"), 1609344, 1000.), U("nmi", N_("Nautical miles"), 1852, 1.),
	U("au", N_("Astronomical units"), 149597870700, 1.),   /* (IAU, 2012) */
	U("ly", N_("Light-years"), 9460730472580800, 1.),      /* (365.25 days at 299792458 m/s) */
};

static const Unit area[] = {   /* (square meters) */
	U("mm2", N_("Square millimeters"), 1, 1e6), U("cm2", N_("Square centimeters"), 1, 1e4), U("m2", N_("Square meters"), 1, 1.),
	U("ha", N_("Hectares"), 10000, 1.), U("km2", N_("Square kilometers"), 1000000, 1.), U("in2", N_("Square inches"), 64516, 1e8),
	U("ft2", N_("Square feet"), 9290304, 1e8), U("yd2", N_("Square yards"), 83612736, 1e8), U("ac", N_("Acres"), 40468564224, 1e7),
	U("mi2", N_("Square miles"), 2589988110336, 1e6),
};

static const Unit volume[] = {   /* (liters) */
	U("ml", N_("Milliliters"), 1, 1000.), U("l", N_("Liters"), 1, 1.), U("m3", N_("Cubic meters"), 1000, 1.),
	U("in3", N_("Cubic inches"), 16387064, 1e9), U("ft3", N_("Cubic feet"), 28316846592, 1e9),
	U("tsp", N_("Teaspoons (US)"), 492892159375, 1e14), U("tbsp", N_("Tablespoons (US)"), 1478676478125, 1e14),
	U("floz", N_("Fluid ounces (US)"), 295735295625, 1e13), U("cup", N_("Cups (US)"), 2365882365, 1e10),
	U("pt", N_("Pints (US)"), 473176473, 1e9), U("qt", N_("Quarts (US)"), 946352946, 1e9), U("gal", N_("Gallons (US)"), 3785411784, 1e9),
	U("ukfloz", N_("Fluid ounces (UK)"), 284130625, 1e10), U("ukpt", N_("Pints (UK)"), 56826125, 1e8), U("ukgal", N_("Gallons (UK)"), 454609, 1e5),
};

static const Unit weight[] = {   /* (kilograms) */
	U("mg", N_("Milligrams"), 1, 1e6), U("ct", N_("Carats"), 2, 10000.), U("g", N_("Grams"), 1, 1000.), U("kg", N_("Kilograms"), 1, 1.),
	U("t", N_("Metric tons"), 1000, 1.), U("oz", N_("Ounces"), 45359237, 16e8), U("lb", N_("Pounds"), 45359237, 1e8),
	U("st", N_("Stone"), 635029318, 1e8), U("ton", N_("Short tons (US)"), 90718474, 1e5), U("ukton", N_("Long tons (UK)"), 10160469088, 1e7),
};

static const Unit temperature[] = {   /* (degrees Celsius, from each scale's own place for the ice's melting) */
	U("c", N_("Degrees Celsius"), 1, 1.), {"f", N_("Degrees Fahrenheit"), 5, 9, 32, 0}, {"k", N_("Kelvins"), 1, 1, 273.15L, 0},
};

static const Unit speed[] = {   /* (meters per second) */
	U("ms", N_("Meters per second"), 1, 1.), U("kmh", N_("Kilometers per hour"), 10, 36.), U("fts", N_("Feet per second"), 3048, 1e4),
	U("mph", N_("Miles per hour"), 44704, 1e5), U("kn", N_("Knots"), 1852, 3600.),
};

static const Unit lasting[] = {   /* (seconds) */
	U("us", N_("Microseconds"), 1, 1e6), U("ms", N_("Milliseconds"), 1, 1000.), U("s", N_("Seconds"), 1, 1.), U("min", N_("Minutes"), 60, 1.),
	U("h", N_("Hours"), 3600, 1.), U("d", N_("Days"), 86400, 1.), U("wk", N_("Weeks"), 604800, 1.),
	U("yr", N_("Years"), 31557600, 1.),   /* (365.25 days, as astronomers count them) */
};

static const Unit energy[] = {   /* (joules) */
	U("j", N_("Joules"), 1, 1.), U("kj", N_("Kilojoules"), 1000, 1.),
	U("cal", N_("Calories"), 4184, 1000.), U("kcal", N_("Kilocalories"), 4184, 1.),   /* (the thermochemical one, food's) */
	U("wh", N_("Watt-hours"), 3600, 1.), U("kwh", N_("Kilowatt-hours"), 3600000, 1.),
	U("btu", N_("British thermal units"), 105505585262, 1e8),   /* (the International Table's, ISO 31-4) */
	U("ftlb", N_("Foot-pounds"), 13558179483314004, 1e16),      /* (0.3048 x 0.45359237 x 9.80665) */
	U("ev", N_("Electronvolts"), 1602176634, 1e28),             /* (exact since the SI of 2019) */
};

static const Unit power[] = {   /* (watts) */
	U("w", N_("Watts"), 1, 1.), U("kw", N_("Kilowatts"), 1000, 1.), U("mw", N_("Megawatts"), 1000000, 1.),
	U("hp", N_("Horsepower"), 74569987158227022, 1e14),         /* (550 foot-pounds a second) */
	U("ps", N_("Metric horsepower"), 73549875, 1e5),            /* (75 kilograms' weight lifted a meter a second) */
	U("btuh", N_("BTUs per hour"), 105505585262, 36e10),
};

static const Unit pressure[] = {   /* (pascals) */
	U("pa", N_("Pascals"), 1, 1.), U("hpa", N_("Hectopascals"), 100, 1.), U("kpa", N_("Kilopascals"), 1000, 1.), U("bar", "Bars", 100000, 1.),
	U("atm", N_("Atmospheres"), 101325, 1.),
	U("mmhg", N_("Millimeters of mercury"), 133322387415, 1e9),  /* (13.5951 g/cm3 x the standard gravity: BS 350, NIST SP 811) */
	U("inhg", N_("Inches of mercury"), 3386388640341, 1e9),
	U("psi", N_("Pounds per square inch"), 44482216152605, 64516e5),
};

static const Unit angle[] = {   /* (degrees) */
	U("deg", N_("Degrees"), 1, 1.), {"rad", N_("Radians"), 180, 3.14159265358979323846L, 0, 0},   /* (pi, to a long double's 19 digits) */
	U("grad", N_("Grads"), 9, 10.), U("arcmin", N_("Minutes of arc"), 1, 60.), U("arcsec", N_("Seconds of arc"), 1, 3600.), U("turn", N_("Turns"), 360, 1.),
};

static const Unit data[] = {   /* (bytes; the names of IEC 80000-13) */
	U("bit", N_("Bits"), 1, 8.), U("b", N_("Bytes"), 1, 1.), U("kb", N_("Kilobytes (1000 bytes)"), 1000, 1.),
	U("mb", N_("Megabytes (1000 KB)"), 1000000, 1.), U("gb", N_("Gigabytes (1000 MB)"), 1000000000, 1.), U("tb", N_("Terabytes (1000 GB)"), 1000000000000, 1.),
	U("kib", N_("Kibibytes (1024 bytes)"), 1024, 1.), U("mib", N_("Mebibytes (1024 KiB)"), 1048576, 1.),
	U("gib", N_("Gibibytes (1024 MiB)"), 1073741824, 1.), U("tib", N_("Tebibytes (1024 GiB)"), 1099511627776, 1.),
	U("kbit", N_("Kilobits (1000 bits)"), 125, 1.), U("mbit", N_("Megabits (1000 kilobits)"), 125000, 1.), U("gbit", N_("Gigabits (1000 megabits)"), 125000000, 1.),
};

static const Unit fuel[] = {   /* (kilometers per liter) */
	U("kml", N_("Kilometers per liter"), 1, 1.), {"l100", N_("Liters per 100 kilometers"), 100, 1, 0, 1},
	U("mpg", N_("Miles per gallon (US)"), 1609344000, 3785411784.), U("ukmpg", N_("Miles per gallon (UK)"), 1609344, 4546090.),
};

#define K(id, name, units, metric, imperial) {id, name, units, LEN(units), metric, imperial}
const UnitKind unit_kinds[] = {   /* (the names without N_ mean other things too: convert.c gives them) */
	K("length", N_("Length"), length, 5, 9), K("area", N_("Area"), area, 2, 6), K("volume", "Volume", volume, 1, 11),
	K("weight", N_("Weight and mass"), weight, 3, 6), K("temperature", N_("Temperature"), temperature, 0, 1), K("speed", N_("Speed"), speed, 1, 3),
	K("time", "Time", lasting, 4, 3), K("energy", N_("Energy"), energy, 1, 6), K("power", "Power", power, 1, 3),
	K("pressure", N_("Pressure"), pressure, 3, 7), K("angle", N_("Angle"), angle, 0, 1), K("data", N_("Data size"), data, 4, 8),
	K("fuel", N_("Fuel economy"), fuel, 1, 2),
};
const int unit_nkinds = LEN(unit_kinds);

long double unit_convert(const Unit *from, const Unit *to, long double v)
{
	if (from == to)
		return v;
	/* in the kind's measure it's p / q */
	long double p = from->inverse ? from->num : (v - from->zero) * from->num, q = from->inverse ? v * from->den : from->den;
	long double r = to->inverse ? to->num * q / (to->den * p) : p * to->den / (q * to->num);
	r += to->zero;
	return fabsl(r) < 8 * LDBL_EPSILON * fabsl(to->zero) ? 0 : r;   /* (-459.67 Fahrenheit: 0 kelvins, not what's left of rounding) */
}

int unit_parse(const char *s, const char *radix, const char *thousands, long double *v)
{
	char t[128];
	size_t n = 0;
	int points = 0, commas = 0, last = 0, digits = 0;
	char point = *radix == ',' ? ',' : '.', comma = point == ',' ? '.' : ',';
	while (*s) {
		size_t tl = strlen(thousands), skip = 0;
		/* (what only parts the digits: spaces, thin ones too, and the locale's own) */
		if (*s == ' ' || *s == '\'' || *s == '\t')
			skip = 1;
		else if (!strncmp(s, "\u00a0", 2))
			skip = 2;
		else if (!strncmp(s, "\u202f", 3) || !strncmp(s, "\u2009", 3) || !strncmp(s, "\u2019", 3))
			skip = 3;
		else if (tl > 1 && !strncmp(s, thousands, tl))
			skip = tl;
		if (skip) {
			s += skip;
			continue;
		}
		if (n + 1 >= sizeof t)
			return -1;
		if (!strncmp(s, "\u2212", 3)) {   /* (a real minus) */
			t[n++] = '-', s += 3;
			continue;
		}
		if (*s >= '0' && *s <= '9')
			digits++;
		else if (*s == point || *s == comma) {
			if (last)   /* (after the exponent: no) */
				return -1;
			*(*s == point ? &points : &commas) += 1;
		} else if ((*s == 'e' || *s == 'E') && digits && !last)
			last = 1;
		else if ((*s != '-' && *s != '+') || (n && t[n - 1] != 'e'))
			return -1;
		t[n++] = *s == 'E' ? 'e' : *s;
		s++;
	}
	t[n] = 0;
	if (!digits || points > 1)
		return -1;
	/* the other one parts the thousands when there's a decimal point after it, when there are several, or (a comma only) when
	   three digits come after it; else it's a decimal point typed on another keyboard, as the calculator takes it */
	char *c = strchr(t, comma), *p = strchr(t, point);
	int groups = commas > 1 || p || (c && comma == ',' && c > t && c[1] && strspn(c + 1, "0123456789") == 3);
	if (p && c && strrchr(t, comma) > p)
		return -1;
	if (groups)
		for (char *g = c, *next; g; g = next) {   /* (in threes, or it isn't a number; India's in twos but for the last) */
			size_t in = strspn(g + 1, "0123456789");
			next = strchr(g + 1, comma);
			if ((in != 3 && !(next && in == 2)) || g == t || g[-1] < '0' || g[-1] > '9')
				return -1;
		}
	size_t o = 0;
	for (size_t i = 0; i < n; i++)
		if (!(groups && t[i] == comma))
			t[o++] = t[i] == comma || t[i] == point ? '.' : t[i];
	t[o] = 0;
	char *end;
	*v = strtold(t, &end);
	return *end || !isfinite(*v) ? -1 : 0;
}

void unit_show(long double v, char *out, size_t n)
{
	char b[96];
	long double a = fabsl(v);
	*out = 0;
	if (!isfinite(v) || !n)
		return;
	if (a >= 1e15L && a < 1e18L) {   /* (whole, as far as it can be told) */
		snprintf(out, n, "%.0Lf", v);
		return;
	}
	snprintf(b, sizeof b, "%.15Lg", v);
	char *e = strchr(b, 'e');
	int power = e ? atoi(e + 1) : 0;
	if (e && power >= -9 && power < 0) {   /* (small ones written out) */
		snprintf(b, sizeof b, "%.*Lf", 14 - power, v);
		for (size_t l = strlen(b); l && b[l - 1] == '0';)
			b[--l] = 0;
	} else if (e)
		snprintf(e, sizeof b - (size_t)(e - b), "e%c%d", power < 0 ? '-' : '+', abs(power));
	setf(out, n, "%s", strcmp(b, "-0") ? b : "0");
}
