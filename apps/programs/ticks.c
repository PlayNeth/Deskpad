/* The packages ticked in a list of Add/Remove Programs (programs.h). */
#include "programs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int ticks_at(const Ticks *t, const char *name)
{
	for (int i = 0; i < t->n; i++)
		if (!strcmp(t->v[i].name, name))
			return i;
	return -1;
}

void ticks_set(Ticks *t, const char *name, int aur, int on)
{
	int i = ticks_at(t, name);
	if ((i >= 0) == !!on)
		return;
	if (!on) {
		memmove(&t->v[i], &t->v[i + 1], (size_t)(t->n - i - 1) * sizeof *t->v);
		t->n--;
		return;
	}
	if (t->n == t->cap) {
		int c = t->cap ? t->cap * 2 : 16;
		void *v = realloc(t->v, (size_t)c * sizeof *t->v);
		if (!v)
			return;
		t->v = v, t->cap = c;
	}
	snprintf(t->v[t->n].name, sizeof t->v->name, "%s", name);
	t->v[t->n++].aur = aur;
}

void ticks_copy(Ticks *to, const Ticks *from)
{
	to->n = 0;
	for (int i = 0; i < from->n; i++)
		ticks_set(to, from->v[i].name, from->v[i].aur, 1);
}

const char **ticks_names(const Ticks *t, int aur, int *n)
{
	const char **v = malloc((size_t)(t->n + 1) * sizeof *v);
	*n = 0;
	for (int i = 0; v && i < t->n; i++)
		if (aur < 0 || t->v[i].aur == aur)
			v[(*n)++] = t->v[i].name;
	return v;
}

void ticks_say(const Ticks *t, char *out, size_t n)
{
	size_t l = 0;
	*out = 0;
	for (int i = 0; i < t->n && i < 12 && l < n; i++)
		l += (size_t)snprintf(out + l, n - l, "%s%s", i ? ", " : "", t->v[i].name);
	if (t->n > 12 && l < n)
		snprintf(out + l, n - l, _(" and %d more"), t->n - 12);
}
