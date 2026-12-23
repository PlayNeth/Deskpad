/* XML as a tree, and which kind of file it is (deckfile.h). */
#include "deckfile.h"
#include "../works/put.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void *got(void *p)
{
	if (!p)
		abort();
	return p;
}

void tree_free(Node *n)
{
	while (n) {   /* (down to the last leaf and up again: no depth of nesting is too much for it) */
		if (n->kid) {
			Node *k = n->kid;
			n->kid = NULL;
			k->up = n, n = k;
			continue;
		}
		Node *next = n->next ? n->next : n->up;
		if (n->next)
			n->next->up = n->up;
		for (int i = 0; i < n->nat; i++)
			free(n->at[i].k), free(n->at[i].v);
		free(n->at), free(n->name), free(n->text), free(n);
		n = next;
	}
}

static Node *add(Node *up)
{
	Node *n = got(calloc(1, sizeof *n));
	n->up = up;
	if (up) {
		if (up->last)
			up->last->next = n;
		else
			up->kid = n;
		up->last = n;
	}
	return n;
}

static int broken;                       /* (something of the file being read couldn't be) */
void deckfile_broken(void) { broken = 1; }

Node *tree_read(const Zip *z, const char *part)
{
	ZipIn f;
	Xml x;
	Node *root = NULL, *in = NULL;
	int k;
	long all = 0;
	if (zip_entry(z, part, &f) != 0)
		return NULL;
	if (xml_open(&x, zip_read, &f) != 0) {
		zip_end(&f);
		return NULL;
	}
	while ((k = xml_next(&x)) > 0 && all < 6000000) {
		if (k == XML_START) {
			if (!in && root)
				break;
			Node *n = add(in);
			all++;
			root = root ? root : n;
			n->name = got(strdup(xml_local(x.name)));
			n->at = x.nat ? got(calloc((size_t)x.nat, sizeof *n->at)) : NULL;
			for (int i = 0; i < x.nat; i++) {
				const char *a = x.at[i].k;
				if (!strncmp(a, "xmlns", 5))
					continue;
				n->at[n->nat].k = got(strdup(!strncmp(a, "r:", 2) ? a : xml_local(a))), n->at[n->nat++].v = got(strdup(x.at[i].v));
			}
			in = n;
		} else if (k == XML_END) {
			broken |= !in || strcmp(in->name, xml_local(x.name));
			in = in ? in->up : NULL;
		} else if (k == XML_TEXT && in && x.ntext) {
			Node *n = in->last && !in->last->name ? in->last : add(in);   /* (one that came in pieces) */
			size_t had = n->text ? strlen(n->text) : 0;
			n->text = got(realloc(n->text, had + x.ntext + 1));
			memcpy(n->text + had, x.text, x.ntext), n->text[had + x.ntext] = 0;
			all++;
		}
	}
	broken |= k < 0 || f.bad || in;   /* (cut short: some of it is better than none, but it's said) */
	xml_close(&x), zip_end(&f);
	for (Node *n = root; n; n = n->next)
		n->up = NULL;
	return root;
}

int is(const Node *n, const char *name) { return n && n->name && !strcmp(n->name, name); }

Node *kid(const Node *n, const char *name)
{
	for (Node *k = n ? n->kid : NULL; k; k = k->next)
		if (k->name && !strcmp(k->name, name))
			return k;
	return NULL;
}

Node *kid_at(const Node *n, const char *path)
{
	char t[64];
	while (n && *path) {
		size_t l = strcspn(path, "/");
		l = l < sizeof t ? l : sizeof t - 1;
		memcpy(t, path, l), t[l] = 0;
		n = kid(n, t), path += l + (path[l] == '/');
	}
	return (Node *)n;
}

const char *at(const Node *n, const char *k)
{
	for (int i = 0; n && i < n->nat; i++)
		if (!strcmp(n->at[i].k, k))
			return n->at[i].v;
	return NULL;
}

double at_num(const Node *n, const char *k, double other)
{
	const char *v = at(n, k);
	double r = v && *v ? strtod(v, NULL) : other;
	return isfinite(r) ? r : other;
}

/* ---------- any of them ---------- */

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
	broken = 0;
	if (zip_entry(&z, "ppt/presentation.xml", &in) == 0)
		zip_end(&in), *kind = DECK_PPTX, bad = pptx_load(d, &z);
	else
		*kind = DECK_ODP, bad = odp_load(d, &z);
	zip_close(&z);
	if (bad) {
		deck_free(d);
		return NULL;
	}
	d->lost |= broken ? LOST_DAMAGED : 0;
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
