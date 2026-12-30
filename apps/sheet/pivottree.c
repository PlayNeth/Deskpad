/* A part of the file as a tree: read, changed here and there, and written; and memory that is given back all at once (pivotjob.h). */
#include "pivotjob.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- memory, all of it given back at once ---------- */

void *take(Heap *h, size_t n)
{
	n = (n + 15) & ~(size_t)15;
	if (!h->c || h->c->cap - h->c->n < n) {
		size_t cap = n > 65536 ? n : 65536;
		Chunk *c = calloc(1, sizeof *c + 16 + cap);
		if (!c)
			abort();
		c->cap = cap;
		if (h->c && n > 65536)   /* (one of its own: what's left of the other goes on being used) */
			c->next = h->c->next, h->c->next = c, c->n = cap;
		else
			c->next = h->c, h->c = c;
		if (c->n)
			return (char *)c + ((sizeof *c + 15) & ~(size_t)15);
	}
	void *p = (char *)h->c + ((sizeof *h->c + 15) & ~(size_t)15) + h->c->n;
	h->c->n += n;
	return p;
}

void heap_free(Heap *h)
{
	for (Chunk *c = h->c, *n; c; c = n)
		n = c->next, free(c);
	h->c = NULL;
}

void *more(Heap *h, void *p, size_t n, size_t size)
{
	if (n & (n - 1))
		return p;
	void *q = take(h, (n ? n * 2 : 1) * size);
	if (n)
		memcpy(q, p, n * size);
	return q;
}

char *kept_text(Heap *h, const char *s, size_t n) { return memcpy(take(h, n + 1), s, n); }

/* ---------- a part of the file as a tree: read, changed here and there, and written ---------- */

Node *node(Heap *h, Node *in, const char *name)
{
	Node *n = take(h, sizeof *n);
	n->name = name;
	if (in)
		in->last = in->kid ? (in->last->next = n) : (in->kid = n);
	return n;
}

void set(Heap *h, Node *n, const char *k, const char *v)
{
	Attr **p = &n->at;
	while (*p && strcmp((*p)->k, k))
		p = &(*p)->next;
	if (!v) {
		if (*p)
			*p = (*p)->next;
		return;
	}
	if (!*p)
		*p = take(h, sizeof **p), (*p)->k = k;
	(*p)->v = kept_text(h, v, strlen(v));
}
void set_num(Heap *h, Node *n, const char *k, long v)
{
	char t[24];
	snprintf(t, sizeof t, "%ld", v), set(h, n, k, t);
}

const char *get(const Node *n, const char *k)
{
	for (const Attr *a = n ? n->at : NULL; a; a = a->next)
		if (!strcmp(a->k, k))
			return a->v;
	return NULL;
}
int get_num(const Node *n, const char *k, int none)
{
	const char *v = get(n, k);
	char *e;
	long l = v ? strtol(v, &e, 10) : none;
	return !v ? none : e == v || l < -1000000000 || l > 2000000000 ? -1000000000 : (int)l;   /* (none that anything has) */
}
int get_on(const Node *n, const char *k, int none)
{
	const char *v = get(n, k);
	return !v ? none : *v == '1' || *v == 't';
}

int is(const Node *n, const char *name) { return n->name && !strcmp(n->name, name); }
Node *kid(const Node *n, const char *name)
{
	Node *k = n ? n->kid : NULL;
	while (k && !is(k, name))
		k = k->next;
	return k;
}

Node *tree(Heap *h, const Keep *f, const char *name)
{
	Node *at[DEEP], *root = NULL;
	int n = 0, k;
	XmlMem m = {(const char *)f->data, f->n};
	Xml x;
	if (xml_open(&x, xml_from_mem, &m) != 0)
		return NULL;
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_START) {
			if (n == DEEP || (!n && root) || x.nat == XML_ATTRS)
				break;
			Node *q = node(h, n ? at[n - 1] : NULL, kept_text(h, x.name, strlen(x.name)));
			Attr **p = &q->at;
			for (int i = 0; i < x.nat; i++, p = &(*p)->next)
				*p = take(h, sizeof **p), (*p)->k = kept_text(h, x.at[i].k, strlen(x.at[i].k)), (*p)->v = kept_text(h, x.at[i].v, strlen(x.at[i].v));
			root = root ? root : q, at[n++] = q;
		} else if (k == XML_END) {
			if (!n || strcmp(at[n - 1]->name, x.name))
				break;
			n--;
		} else if (n) {
			Node *q = node(h, at[n - 1], NULL);
			q->text = kept_text(h, x.text, x.ntext), q->ntext = x.ntext;
		}
	}
	xml_close(&x);
	return k == XML_DONE && !n && root && is(root, name) ? root : NULL;
}

void add(Text *t, const char *s) { text_add(t, s, strlen(s)); }

void put_node(Text *o, const Node *n)
{
	if (!n->name) {
		text_xml(o, n->text, n->ntext);
		return;
	}
	add(o, "<"), add(o, n->name);
	for (const Attr *a = n->at; a; a = a->next)
		add(o, " "), add(o, a->k), add(o, "=\""), text_xml(o, a->v, strlen(a->v)), add(o, "\"");
	if (!n->kid && !n->text) {
		add(o, "/>");
		return;
	}
	add(o, ">");
	if (n->text)
		text_add(o, n->text, n->ntext);
	for (const Node *k = n->text ? NULL : n->kid; k; k = k->next)
		put_node(o, k);
	add(o, "</"), add(o, n->name), add(o, ">");
}

void add_num(Text *t, unsigned v)
{
	char b[12], *p = b + sizeof b;
	do
		*--p = (char)('0' + v % 10);
	while (v /= 10);
	text_add(t, p, (size_t)(b + sizeof b - p));
}
