/* XML as a tree (art.h). */
#include "art.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

int tree_broken;

static Node *begun(const Xml *x, Node *up)   /* (the element x is at) */
{
	Node *n = add(up);
	n->name = got(strdup(xml_local(x->name)));
	n->at = x->nat ? got(calloc((size_t)x->nat, sizeof *n->at)) : NULL;
	for (int i = 0; i < x->nat; i++) {
		const char *a = x->at[i].k;
		if (!strncmp(a, "xmlns", 5))
			continue;
		n->at[n->nat].k = got(strdup(!strncmp(a, "r:", 2) ? a : xml_local(a))), n->at[n->nat++].v = got(strdup(x->at[i].v));
	}
	return n;
}

static void words(const Xml *x, Node *in)
{
	Node *n = in->last && !in->last->name ? in->last : add(in);   /* (one that came in pieces) */
	size_t had = n->text ? strlen(n->text) : 0;
	n->text = got(realloc(n->text, had + x->ntext + 1));
	memcpy(n->text + had, x->text, x->ntext), n->text[had + x->ntext] = 0;
}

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
			in = begun(&x, in), all++;
			root = root ? root : in;
		} else if (k == XML_END) {
			tree_broken |= !in || strcmp(in->name, xml_local(x.name));
			in = in ? in->up : NULL;
		} else if (k == XML_TEXT && in && x.ntext)
			words(&x, in), all++;
	}
	tree_broken |= k < 0 || f.bad || in;   /* (cut short: some of it is better than none, but it's said) */
	xml_close(&x), zip_end(&f);
	for (Node *n = root; n; n = n->next)
		n->up = NULL;
	return root;
}

Node *tree_from(Xml *x, int (*take)(void *arg, Xml *x), void *arg)
{
	Node *root = begun(x, NULL), *in = root;
	int k, over = 0;
	long all = 0;
	while (in && (k = xml_next(x)) > 0)
		if (over || (k == XML_START && all > 1000000))   /* (more than there'd ever be: passed over) */
			over += k == XML_START ? 1 : k == XML_END ? -1 : 0;
		else if (k == XML_START) {
			Node *n = begun(x, in);
			all++;
			if (!take || !(n->took = take(arg, x)))
				in = n;
		} else if (k == XML_END)
			in = in->up;
		else if (x->ntext)
			words(x, in), all++;
	return root;
}

int is(const Node *n, const char *name) { return n && n->name && !strcmp(n->name, name); }

const char *tree_type(const Node *types, const char *part)
{
	const char *ext = strrchr(part, '.'), *usual = "application/octet-stream";
	for (const Node *n = types ? types->kid : NULL; n; n = n->next) {
		const char *p = at(n, "PartName"), *e = at(n, "Extension"), *t = at(n, "ContentType");
		if (t && p && !strcasecmp(p + (*p == '/'), part))
			return t;
		if (t && e && ext && !strcasecmp(e, ext + 1))
			usual = t;
	}
	return usual;
}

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
