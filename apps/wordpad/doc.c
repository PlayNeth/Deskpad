/* deskpad-wordpad: the document. One run of characters, each with its style's number; a new line ends a
 * paragraph and carries how it's set. Every change goes through doc_replace, which keeps what it took out and
 * what it put in, so anything can be undone: typing, a paste, bold over a selection (the same characters put
 * back in another style), a paragraph centred (its new line put back, set otherwise). */
#include "wordpad.h"

#include <stdlib.h>
#include <string.h>

struct Edit {
	int pos, ndel, nins, group;
	Ch *del, *ins;
	Edit *next;
};

enum { MAX_UNDO = 2000 };

void doc_init(Doc *d)
{
	memset(d, 0, sizeof *d);
	Style plain = {"Liberation Serif", 12, 0, 0};
	doc_style(d, &plain);
	d->cap = 256;
	d->ch = malloc((size_t)d->cap * sizeof *d->ch);
	if (!d->ch)
		abort();
	d->ch[0] = (Ch){'\n', 0, P_LEFT};
	d->n = 1;
}

static void free_edits(Edit **list, int *count)
{
	while (*list) {
		Edit *e = *list;
		*list = e->next;
		free(e->del), free(e->ins), free(e);
	}
	*count = 0;
}

void doc_forget_undo(Doc *d)
{
	free_edits(&d->undo, &d->nundo);
	free_edits(&d->redo, &d->nredo);
}

void doc_free(Doc *d)
{
	doc_forget_undo(d);
	free(d->ch), free(d->styles), free(d->style_slots);
	memset(d, 0, sizeof *d);
}

static unsigned style_hash(const Style *s)
{
	unsigned h = 2166136261u;   /* (FNV-1a) */
	for (const char *c = s->family; *c; c++)
		h = (h ^ (unsigned char)*c) * 16777619u;
	unsigned v[3] = {(unsigned)s->size, s->flags, s->color};
	for (int i = 0; i < 3; i++)
		h = (h ^ v[i]) * 16777619u;
	return h;
}

static int *style_slot(const Doc *d, const Style *s)
{
	for (unsigned i = style_hash(s) & (unsigned)(d->nslots - 1);; i = (i + 1) & (unsigned)(d->nslots - 1)) {
		int k = d->style_slots[i];
		if (k < 0 || (d->styles[k].size == s->size && d->styles[k].flags == s->flags &&
		              d->styles[k].color == s->color && !strcmp(d->styles[k].family, s->family)))
			return &d->style_slots[i];
	}
}

int doc_style(Doc *d, const Style *s)
{
	if (d->nstyles * 2 >= d->nslots) {   /* (looked up by a hash: a file of thousands of styles reads quickly) */
		int n = d->nslots ? d->nslots * 2 : 64;
		int *t = malloc((size_t)n * sizeof *t);
		if (!t)
			abort();
		free(d->style_slots);
		d->style_slots = t, d->nslots = n;
		memset(t, -1, (size_t)n * sizeof *t);
		for (int i = 0; i < d->nstyles; i++)
			*style_slot(d, &d->styles[i]) = i;
	}
	int *slot = style_slot(d, s);
	if (*slot >= 0)
		return *slot;
	if (d->nstyles == 65535)
		return 0;
	if (d->nstyles == d->styles_cap) {
		int cap = d->styles_cap ? d->styles_cap * 2 : 16;
		Style *t = realloc(d->styles, (size_t)cap * sizeof *t);
		if (!t)
			abort();
		d->styles = t, d->styles_cap = cap;
	}
	d->styles[d->nstyles] = *s;
	*slot = d->nstyles;
	return d->nstyles++;
}

/* the characters themselves changed, nothing kept */
static void splice(Doc *d, int pos, int del, const Ch *ins, int nins)
{
	if (d->n - del + nins > d->cap) {
		int cap = d->cap;
		while (cap < d->n - del + nins)
			cap *= 2;
		Ch *t = realloc(d->ch, (size_t)cap * sizeof *t);
		if (!t)
			abort();
		d->ch = t, d->cap = cap;
	}
	memmove(d->ch + pos + nins, d->ch + pos + del, (size_t)(d->n - pos - del) * sizeof *d->ch);
	if (nins)
		memcpy(d->ch + pos, ins, (size_t)nins * sizeof *d->ch);
	d->n += nins - del;
	d->changed = 1;
}

static Ch *copy_of(const Ch *c, int n)
{
	Ch *t = malloc((size_t)(n ? n : 1) * sizeof *t);
	if (!t)
		abort();
	if (n)
		memcpy(t, c, (size_t)n * sizeof *t);
	return t;
}

void doc_group(Doc *d)
{
	d->group++;
}

int doc_replace(Doc *d, int pos, int del, const Ch *ins, int nins)
{
	if (pos < 0 || del < 0 || pos + del > d->n)
		return 0;
	if (pos + del == d->n && !(nins && ins[nins - 1].cp == '\n'))
		return 0;   /* (the last new line isn't taken out; it can be put back set otherwise) */
	if (!del && !nins)
		return 0;
	Edit *e = calloc(1, sizeof *e);
	if (!e)
		abort();
	e->pos = pos, e->ndel = del, e->nins = nins, e->group = d->group;
	e->del = copy_of(d->ch + pos, del);
	e->ins = copy_of(ins, nins);
	e->next = d->undo;
	d->undo = e;
	free_edits(&d->redo, &d->nredo);
	if (++d->nundo > MAX_UNDO) {   /* (the oldest forgotten) */
		Edit **last = &d->undo;
		while ((*last)->next)
			last = &(*last)->next;
		free((*last)->del), free((*last)->ins), free(*last);
		*last = NULL;
		d->nundo--;
	}
	splice(d, pos, del, ins, nins);
	return 1;
}

/* one list's last group moved to the other, each change turned about */
static int step(Doc *d, Edit **from, int *nfrom, Edit **to, int *nto, int undoing)
{
	if (!*from)
		return -1;
	int group = (*from)->group, caret = -1;
	while (*from && (*from)->group == group) {
		Edit *e = *from;
		*from = e->next, (*nfrom)--;
		if (undoing)
			splice(d, e->pos, e->nins, e->del, e->ndel), caret = e->pos + e->ndel;
		else
			splice(d, e->pos, e->ndel, e->ins, e->nins), caret = e->pos + e->nins;
		e->next = *to;
		*to = e, (*nto)++;
	}
	d->group++;
	return caret >= d->n ? d->n - 1 : caret;
}

int doc_undo(Doc *d)
{
	return step(d, &d->undo, &d->nundo, &d->redo, &d->nredo, 1);
}

int doc_redo(Doc *d)
{
	return step(d, &d->redo, &d->nredo, &d->undo, &d->nundo, 0);
}
