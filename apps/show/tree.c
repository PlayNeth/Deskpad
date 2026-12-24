/* Which kind of file a presentation is (deckfile.h). */
#include "deckfile.h"
#include "../works/put.h"

#include <stdlib.h>

void deckfile_ends(Deck *d)
{
	if (!d->ndesign)
		deck_usual(d, 0);
	if (!d->n) {
		Slide *s = slide_new(d);
		slide_lay(d, s, LAY_TITLE);
		deck_put(d, 0, s);
	}
	for (int i = 0; i < d->n; i++)
		for (int k = 0; k < d->slide[i]->n; k++)
			shape_settle(d, &d->slide[i]->s[k]);
	deck_forget(d);
	d->changed = 0, d->at = 0;
}

Deck *deckfile_load(const char *path, int *kind)
{
	Zip z;
	ZipIn in;
	if (zip_open(&z, path) != 0)
		return NULL;
	Deck *d = deck_new();
	int bad;
	tree_broken = 0;
	if (zip_entry(&z, "ppt/presentation.xml", &in) == 0)
		zip_end(&in), *kind = DECK_PPTX, bad = pptx_load(d, &z);
	else
		*kind = DECK_ODP, bad = odp_load(d, &z);
	zip_close(&z);
	if (bad) {
		deck_free(d);
		return NULL;
	}
	d->lost |= tree_broken ? LOST_DAMAGED : 0;
	deckfile_ends(d);
	return d;
}

typedef struct { Deck *d; int kind; } Saved;
static int made(const char *tmp, void *arg)
{
	const Saved *s = arg;
	lay.pages = s->d->n;
	return s->kind == DECK_PPTX ? pptx_save(s->d, tmp) : odp_save(s->d, tmp);
}
int deckfile_save(Deck *d, const char *path, int kind) { return put_file(path, made, &(Saved){d, kind}); }
