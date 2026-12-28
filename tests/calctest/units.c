/* units: Unit Conversion's engine (apps/calc/units.c), for calctest.py: "FROM TO NUMBER" lines in (kind.id), what it shows out;
 * "= RADIX THOUSANDS NUMBER" lines: what's read of a number typed so (_ stands for a space) */
#include "units.h"
#include "util.h"

static const Unit *find(char *name, const UnitKind **k)
{
	char *dot = strchr(name, '.');
	for (int i = 0; dot && i < unit_nkinds; i++)
		for (int j = 0; j < unit_kinds[i].n; j++)
			if (!strncmp(unit_kinds[i].id, name, (size_t)(dot - name)) && !unit_kinds[i].id[dot - name] && !strcmp(unit_kinds[i].units[j].id, dot + 1))
				return *k = &unit_kinds[i], &unit_kinds[i].units[j];
	return NULL;
}

int main(int argc, char **argv)
{
	char line[1024], a[64], b[64], c[512], out[64];
	(void)argv;
	if (argc > 1) {   /* (all there are; and which two each kind starts with) */
		for (int i = 0; i < unit_nkinds; i++) {
			const UnitKind *k = &unit_kinds[i];
			if (k->metric >= k->n || k->imperial >= k->n || k->metric == k->imperial || k->n > 32)
				puts("?");
			for (int j = 0; j < k->n; j++)
				printf("%s.%s %s\n", k->id, k->units[j].id, k->units[j].name);
		}
		return 0;
	}
	while (fgets(line, sizeof line, stdin)) {
		long double v;
		const UnitKind *k1, *k2;
		if (sscanf(line, "= %63s %63s %511[^\n]", a, b, c) == 3) {
			for (char *p = c; *p; p++)
				*p = *p == '_' ? ' ' : *p;
			if (unit_parse(c, a, strcmp(b, "-") ? b : "", &v))
				puts("none");
			else
				printf("%.18Lg\n", v);
			continue;
		}
		if (sscanf(line, "%63s %63s %511s", a, b, c) != 3)
			continue;
		const Unit *f = find(a, &k1), *t = find(b, &k2);
		if (!f || !t || k1 != k2 || unit_parse(c, ".", ",", &v)) {
			puts("?");
			continue;
		}
		unit_show(unit_convert(f, t, v), out, sizeof out);
		puts(*out ? out : "none");
	}
	return 0;
}
