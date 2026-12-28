/* What Calculator's Unit Conversion works out (units.c), apart from its window (convert.c). */
#ifndef DESKPAD_UNITS_H
#define DESKPAD_UNITS_H

#include <stddef.h>

typedef struct {
	const char *id;          /* (as calc.conf has it) */
	const char *name;        /* (N_) */
	long double num, den;    /* how many of its kind's first measure one is: num / den, both exact unless it says otherwise */
	long double zero;        /* temperatures: where the kind's 0 is on its scale */
	int inverse;             /* fuel: the more, the less far (liters per 100 kilometers) */
} Unit;

typedef struct {
	const char *id, *name;
	const Unit *units;
	int n;
	int metric, imperial;    /* (which two it starts with; the other way round where inches are used) */
} UnitKind;

extern const UnitKind unit_kinds[];
extern const int unit_nkinds;

long double unit_convert(const Unit *from, const Unit *to, long double v);
/* a number as somebody writes it, where the decimal point is `radix` and `thousands` parts the thousands: 0 when it's one */
int unit_parse(const char *s, const char *radix, const char *thousands, long double *v);
/* a result, with the digits that mean something (15) and "." for its point; "" when it isn't a number */
void unit_show(long double v, char *out, size_t n);

#endif
