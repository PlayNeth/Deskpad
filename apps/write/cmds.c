/* What the menus and buttons do to the text: how letters look, how paragraphs are set, lists, styles, what's put in. */
#include "../../common/i18n.h"
#include "write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- letters ---------- */

static void looked(Look *l, const Change *c)
{
	if (c->what & CH_PLAIN) {   /* (as its style has it) */
		Look s = c->l;
		s.pic = l->pic, s.field = l->field, s.pw = l->pw, s.ph = l->ph, s.link = l->link;
		*l = s;
		return;
	}
	l->flags = (uint16_t)((l->flags & ~c->clear) | c->set);
	if (c->set & L_SUP) l->flags &= (uint16_t)~L_SUB;
	if (c->set & L_SUB) l->flags &= (uint16_t)~L_SUP;
	if (c->what & CH_FONT) look_font(l, c->l.font);
	if (c->what & CH_SIZE) l->size = c->l.size;
	if (c->what & CH_COLOR) l->color = c->l.color;
	if (c->what & CH_BACK) l->back = c->l.back;
	if (c->what & CH_LINK) l->link = c->l.link;
}

/* each paragraph that's chosen, and how much of it */
static int part_of(int i, int *f, int *e)
{
	Pos a = first(), b = last();
	const Para *p = para_at(i);
	if (cells_chosen()) {
		int r0, c0, r1, c1;
		cell_range(&r0, &c0, &r1, &c1);
		*f = 0, *e = p->n;
		return p->row >= r0 && p->row <= r1 && p->col >= c0 && p->col <= c1;
	}
	*f = i == a.p ? a.at : 0, *e = i == b.p ? b.at : p->n;
	return 1;
}

void change_look(Change c, const char *what)
{
	Pos a = first(), b = last();
	if (!chosen()) {   /* (what's typed next; or the word it's in, when it's in the middle of one) */
		const Para *p = para_at(caret.p);
		int inside = caret.at > 0 && caret.at < p->n && !strchr(" \t\n", p->t[caret.at]) && !strchr(" \t\n", p->t[caret.at - 1]);
		if (inside && !(c.what & CH_LINK)) {
			Pos ca = caret, an = anchor;
			choose_word(caret);
			if (pos_cmp(first(), ca) < 0 && pos_cmp(last(), ca) > 0) {
				change_look(c, what);
				caret = ca, anchor = an;
				moved();
				return;
			}
			caret = ca, anchor = an;
		}
		Look l = doc->look[pen()];
		if (c.what & CH_PLAIN)
			c.l = doc->style[set_of(caret.p)->style].look;
		looked(&l, &c);
		pen_set(doc_look(doc, &l));
		if (!p->n) {   /* (an empty paragraph keeps it) */
			edit_begin(doc, what);
			edit_keep(doc, text, caret.p, 1);
			para_at(caret.p)->look = pen();
			edit_end(doc);
		}
		refresh();
		return;
	}
	edit_begin(doc, what);
	for (int i = a.p; i <= b.p; i++) {
		int f, e;
		if (!part_of(i, &f, &e))
			continue;
		edit_keep(doc, text, i, 1);
		Para *p = para_at(i);
		if (c.what & CH_PLAIN)
			c.l = doc->style[set_of(i)->style].look;
		for (int at = f; at < e;) {   /* (each run of it by itself: only what's changed is) */
			int r = 0;
			while (p->run[r].end <= at)
				r++;
			int z = p->run[r].end < e ? p->run[r].end : e;
			Look l = doc->look[p->run[r].look];
			looked(&l, &c);
			para_look(p, at, z, doc_look(doc, &l));
			at = z;
		}
		if (e == p->n) {
			Look l = doc->look[p->look];
			looked(&l, &c);
			l.link = 0, p->look = doc_look(doc, &l);
		}
	}
	edit_end(doc);
	pen_set(0xffff);
	refresh();
}

static int all_have(unsigned flag)
{
	Pos a = first(), b = last();
	int some = 0;
	if (!chosen())
		return (doc->look[pen()].flags & flag) != 0;
	for (int i = a.p; i <= b.p; i++) {
		const Para *p = para_at(i);
		int f, e;
		if (!part_of(i, &f, &e))
			continue;
		for (int r = 0, from = 0; r < p->nrun; from = p->run[r++].end)
			if (p->run[r].end > f && from < e) {
				some = 1;
				if (!(doc->look[p->run[r].look].flags & flag))
					return 0;
			}
	}
	return some;
}

void toggle(unsigned flag, const char *what)
{
	int on = all_have(flag);
	change_look((Change){.set = on ? 0 : flag, .clear = on ? flag : 0}, what);
}

void grow(int by)
{
	static const uint16_t sizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72};
	int s = doc->look[pen()].size, i = 0, n = (int)(sizeof sizes / sizeof *sizes);
	if (by > 0) {
		while (i < n - 1 && sizes[i] * 2 <= s)
			i++;
	} else {
		i = n - 1;
		while (i > 0 && sizes[i] * 2 >= s)
			i--;
	}
	change_look((Change){.what = CH_SIZE, .l = {.size = (uint16_t)(sizes[i] * 2)}}, _("Font Size"));
}

/* ---------- paragraphs ---------- */

void change_set(SetChange f, const void *arg, const char *what)
{
	Pos a = first(), b = last();
	edit_begin(doc, what);
	for (int i = a.p; i <= b.p; i++) {
		int x, y;
		if (!part_of(i, &x, &y))
			continue;
		edit_keep(doc, text, i, 1);
		Set s = *set_of(i);
		f(&s, arg);
		para_at(i)->set = doc_set(doc, &s);
	}
	edit_end(doc);
	lay_out(doc);
	refresh();
}

static void aligned(Set *s, const void *arg) { s->align = *(const uint8_t *)arg; }
void align(int a)
{
	uint8_t v = (uint8_t)a;
	if (set_of(caret.p)->align == a)
		v = A_START;
	change_set(aligned, &v, _("Alignment"));
}

static void indented(Set *s, const void *arg)
{
	int by = *(const int *)arg;
	if (s->list) {   /* (a list's: a level) */
		int lv = s->level + by;
		if (lv < 0 || lv > 8)
			return;
		const ListLevel *v = &doc->list[s->list - 1].lv[lv];
		s->level = (uint8_t)lv, s->left = v->left, s->first = -v->hang;
		return;
	}
	s->left += by * 720;
	s->left = s->left < 0 ? 0 : s->left > 14400 ? 14400 : s->left;
}
void indent(int by) { change_set(indented, &by, _("Indent")); }

static void unlisted(Set *s, const void *arg)
{
	(void)arg;
	if (s->list)
		s->list = 0, s->level = 0, s->left = s->first = 0, s->tight = doc->style[s->style].set.tight;
}

static void listed(Set *s, const void *arg)
{
	const int *l = arg;
	const ListLevel *v;
	int lv = s->list ? s->level : 0;
	v = &doc->list[*l - 1].lv[lv];
	if (!s->list)
		s->tight = 1;
	s->list = (uint16_t)*l, s->level = (uint8_t)lv, s->left = v->left, s->first = -v->hang;
}

static int same_kind(int list, int kind) { return list && list <= doc->nlist && doc->list[list - 1].lv[0].kind == kind; }

void list_toggle(int kind)   /* (-1: none) */
{
	Pos a = first(), b = last();
	int all = 1, l = 0;
	for (int i = a.p; i <= b.p; i++)
		all &= same_kind(set_of(i)->list, kind);
	if (kind < 0 || all) {
		change_set(unlisted, NULL, _("List"));
		return;
	}
	/* one beside it goes on; else another begins */
	if (a.p > 0 && same_kind(set_of(a.p - 1)->list, kind))
		l = set_of(a.p - 1)->list;
	else if (b.p + 1 < cur()->n && same_kind(set_of(b.p + 1)->list, kind))
		l = set_of(b.p + 1)->list;
	else {
		List n;
		list_usual(&n, kind);
		l = doc_list(doc, &n);
	}
	change_set(listed, &l, _("List"));
}

void list_begin(int kind, int from)   /* (what was typed for it goes) */
{
	List n;
	int l;
	edit_begin(doc, _("List"));
	edit_keep(doc, text, caret.p, 1);
	para_cut(para_at(caret.p), 0, caret.at);
	caret.at = 0, anchor = caret;
	if (caret.p > 0 && same_kind(set_of(caret.p - 1)->list, kind))
		l = set_of(caret.p - 1)->list;
	else
		list_usual(&n, kind), n.lv[0].from = from, l = doc_list(doc, &n);
	Set s = *set_of(caret.p);
	listed(&s, &l);
	para_at(caret.p)->set = doc_set(doc, &s);
	edit_end(doc);
}

/* ---------- styles ---------- */

void style_apply(int st)
{
	Pos a = first(), b = last();
	uint16_t k = doc_look(doc, &doc->style[st].look);
	edit_begin(doc, _("Style"));
	for (int i = a.p; i <= b.p; i++) {
		int x, y;
		if (!part_of(i, &x, &y))
			continue;
		edit_keep(doc, text, i, 1);
		Para *p = para_at(i);
		const Look was = doc->style[set_of(i)->style].look;
		Set s = doc->style[st].set;
		s.style = (uint16_t)st, s.breaks = set_of(i)->breaks;
		if (!s.list && !doc->style[st].outline && set_of(i)->list)
			s.list = set_of(i)->list, s.level = set_of(i)->level, s.left = set_of(i)->left, s.first = set_of(i)->first, s.tight = set_of(i)->tight;
		for (int r = 0, f = 0; r < p->nrun; r++) {   /* (what was made to look otherwise than its style within it stays: a word in italics) */
			Look l = doc->look[p->run[r].look], n = doc->style[st].look;
			int whole = f == 0 && p->run[r].end == p->n;
			n.link = l.link, n.pic = l.pic, n.field = l.field, n.pw = l.pw, n.ph = l.ph;
			if (!whole) {
				n.flags = (uint16_t)(n.flags ^ (l.flags ^ was.flags));
				n.back = l.back;
				if (l.color != was.color)
					n.color = l.color;
			}
			f = p->run[r].end;
			p->run[r].look = doc_look(doc, &n);
		}
		p->look = k, p->set = doc_set(doc, &s);
	}
	edit_end(doc);
	pen_set(0xffff);
	moved();
}

void style_from(int st)
{
	Style n = doc->style[st];
	const Set now = *set_of(caret.p);
	Look l = doc->look[pen()];
	l.link = 0, l.pic = l.field = 0, l.pw = l.ph = 0;
	n.look = l, n.set = now, n.set.style = (uint16_t)st, n.set.breaks = 0, n.set.list = 0, n.set.level = 0;
	if (now.list)
		n.set.left = n.set.first = 0;
	Style was = doc->style[st];
	edit_begin(doc, _("Style"));
	edit_style(doc, st);
	doc->style[st] = n;
	for (int t = 0; t < TEXTS; t++)   /* (what's in it, where it was as the style had it, is as it has it now) */
		for (int i = 0; i < doc->text[t].n; i++) {
			Para *p = &doc->text[t].p[i];
			Set s = doc->set[p->set];
			if (s.style != st)
				continue;
			edit_keep(doc, t, i, 1);
			p = &doc->text[t].p[i];
			if (s.align == was.set.align) s.align = n.set.align;
			if (s.left == was.set.left) s.left = n.set.left;
			if (s.right == was.set.right) s.right = n.set.right;
			if (s.first == was.set.first) s.first = n.set.first;
			if (s.before == was.set.before) s.before = n.set.before;
			if (s.after == was.set.after) s.after = n.set.after;
			if (s.line == was.set.line && s.spacing == was.set.spacing) s.line = n.set.line, s.spacing = n.set.spacing;
			p->set = doc_set(doc, &s);
			for (int r = 0; r <= p->nrun; r++) {
				uint16_t *k = r < p->nrun ? &p->run[r].look : &p->look;
				Look q = doc->look[*k];
				if (!strcmp(q.font, was.look.font)) look_font(&q, n.look.font);
				if (q.size == was.look.size) q.size = n.look.size;
				if (q.color == was.look.color) q.color = n.look.color;
				if (q.back == was.look.back) q.back = n.look.back;
				q.flags = (uint16_t)(n.look.flags ^ (q.flags ^ was.look.flags));
				*k = doc_look(doc, &q);
			}
		}
	edit_end(doc);
	moved();
}

/* ---------- put in ---------- */

void insert_break(int page)
{
	(void)page;
	if (text != BODY || in_table())
		return;
	edit_begin(doc, _("Page Break"));
	if (chosen())
		caret = anchor = text_delete(doc, text, first(), last());
	uint16_t k = pen();
	caret = anchor = text_insert(doc, text, caret, "\n", 1, k);
	edit_keep(doc, text, caret.p, 1);
	Set s = *set_of(caret.p);
	s.breaks = 1;
	para_at(caret.p)->set = doc_set(doc, &s);
	edit_end(doc);
	at_end = 0, edit_closed();
	pen_set(k);
	moved();
	pen_set(k);
}

void insert_field(int kind)
{
	Look l = doc->look[pen()];
	uint16_t k = pen();
	l.field = (uint16_t)kind, l.pic = 0, l.link = 0;
	edit_begin(doc, _("Insert"));
	if (chosen())
		caret = anchor = text_delete(doc, text, first(), last());
	caret = anchor = text_insert(doc, text, caret, OBJECT, 3, doc_look(doc, &l));
	para_at(caret.p)->look = k;
	edit_end(doc);
	at_end = 0, edit_closed(), pen_set(k);
	moved();
	pen_set(k);
}

void insert_picture(const void *data, size_t n)
{
	const char *kind;
	int w, h;
	if (!pic_kind(data, n, &kind, &w, &h)) {
		ui_message(_("Deskpad Write"), _("That isn't a picture that can be put in a document. PNG and JPEG are."));
		return;
	}
	Look l = doc->look[pen()];
	uint16_t k = pen();
	double room = lay_width(doc, text, caret.p) * 20 - 20, tall = (doc->page.h - doc->page.top - doc->page.bottom) * 20 - 400, pw = w * 15.0, ph = h * 15.0;
	double f = pw > room ? room / pw : 1;
	f = ph * f > tall ? tall / ph : f;
	l.pic = (uint16_t)doc_pic(doc, data, n, kind, w, h), l.field = 0, l.link = 0, l.pw = (int32_t)(pw * f), l.ph = (int32_t)(ph * f), l.flags = 0, l.back = AUTO_COLOR;
	if (!l.pic)
		return;
	edit_begin(doc, _("Insert Picture"));
	if (chosen())
		caret = anchor = text_delete(doc, text, first(), last());
	Pos a = caret;
	caret = text_insert(doc, text, caret, OBJECT, 3, doc_look(doc, &l));
	para_at(caret.p)->look = k;
	edit_end(doc);
	at_end = 0, edit_closed();
	anchor = a;
	moved();
}

void insert_picture_file(const char *path)
{
	FILE *f = fopen(path, "re");
	Buf b = {0};
	char t[65536];
	size_t n;
	while (f && (n = fread(t, 1, sizeof t, f)) > 0 && b.n < (200u << 20))
		buf_add(&b, t, n);
	if (f)
		fclose(f);
	insert_picture(b.p ? b.p : "", b.n);
	free(b.p);
}

/* a table of contents: the headings, each with its page, as links to nothing but the eye. Its lines have a style of their own,
 * so it's found again when it's to be brought up to date */
static int contents_style(int lv)
{
	char id[32];
	snprintf(id, sizeof id, "TOC%d", lv);
	for (int i = 0; i < doc->nstyle; i++)
		if (!strcmp(doc->style[i].id, id))
			return i;
	if (!(doc->style = realloc(doc->style, (size_t)(doc->nstyle + 1) * sizeof *doc->style)))
		abort();
	Style *s = &doc->style[doc->nstyle];
	*s = doc->style[ST_NORMAL];
	snprintf(s->id, sizeof s->id, "%s", id), snprintf(s->name, sizeof s->name, "toc %d", lv);
	s->set.left = 240 * (lv - 1), s->set.after = 60, s->set.line = 240, s->set.style = (uint16_t)doc->nstyle;
	s->set.ntab = 1, s->set.tab[0] = (TabStop){(int32_t)((doc->page.w - doc->page.left - doc->page.right) * 20), TAB_RIGHT, 1};
	return doc->nstyle++;
}

static int is_contents(int i)
{
	const Set *s = &doc->set[doc->text[BODY].p[i].set];
	const char *id = doc->style[s->style].id;
	return !strncmp(id, "TOC", 3) || !strncmp(id, "Contents_20_", 12);
}

int contents_there(void)
{
	for (int i = 0; i < doc->text[BODY].n; i++)
		if (is_contents(i))
			return i + 1;
	return 0;
}

void insert_contents(void)
{
	Text *b = &doc->text[BODY];
	int at = contents_there() - 1, gone = 0, n = 0;
	if (text != BODY)
		text_go(BODY);
	if (at >= 0)
		while (at + gone < b->n && is_contents(at + gone))
			gone++;
	else {
		if (in_table())
			return;
		at = caret.p + (caret.at > 0);
	}
	for (int i = 0; i < b->n; i++)
		n += doc->style[doc->set[b->p[i].set].style].outline > 0 && doc->style[doc->set[b->p[i].set].style].outline <= 4 && b->p[i].n;
	if (!n) {
		ui_message(_("Deskpad Write"), _("There are no headings to list. Give the titles of the document's parts one of the Heading styles first."));
		return;
	}
	edit_begin(doc, _("Table of Contents"));
	for (int pass = 0; pass < 2; pass++) {   /* (twice: its own length moves the pages) */
		Para *put = calloc((size_t)n + 1, sizeof *put);
		int m = 0;
		if (!put)
			abort();
		lay_out(doc);
		for (int i = 0; i < b->n; i++) {
			const Para *p = &b->p[i];
			int lv = doc->style[doc->set[p->set].style].outline;
			char num[48];
			if (!lv || lv > 4 || !p->n)
				continue;
			int st = contents_style(lv);
			uint16_t k = doc_look(doc, &doc->style[st].look);
			Para q = {.look = k, .set = doc_set(doc, &doc->style[st].set)};
			const Laid *l = b->p[i].laid;
			q = para_copy(&q);
			if (l && *l->label)
				para_add(&q, l->label, (int)strlen(l->label), k), para_add(&q, " ", 1, k);
			for (int c = 0; c < b->p[i].n; c++)
				if (b->p[i].t[c] == '\n' || b->p[i].t[c] == '\t')
					para_add(&q, " ", 1, k);
				else if (!strncmp(b->p[i].t + c, OBJECT, 3))
					c += 2;
				else
					para_add(&q, b->p[i].t + c, 1, k);
			snprintf(num, sizeof num, "\t%d", lay.spot[lay.first[i]].page + 1);
			para_add(&q, num, (int)strlen(num), k);
			put[m++] = q;
		}
		edit_swap(doc, BODY, at, gone, put, m);
		free(put);
		gone = m, doc->edits++;
	}
	edit_end(doc);
	go((Pos){at, 0}, 0);
}

/* ---------- the painter ---------- */

static struct { int on, keep; uint16_t look, set; int whole; } brush;
int painter_on(void) { return brush.on; }

void painter(int keep)   /* (-1: put down) */
{
	if (brush.on || keep < 0)
		brush.on = 0;
	else {
		brush.on = 1, brush.keep = keep, brush.look = pen(), brush.set = para_at(caret.p)->set;
		brush.whole = chosen() && (first().p != last().p || (first().at == 0 && last().at == para_at(last().p)->n));
	}
	refresh();
}

static void brushed(Set *s, const void *arg)
{
	const Set *b = arg;
	uint8_t br = s->breaks;
	*s = *b, s->breaks = br;
}

void painter_used(void)
{
	const Look l = doc->look[brush.look];
	if (!brush.on)
		return;
	if (!chosen())
		choose_word(caret);
	const Set s = doc->set[brush.set];
	int keep = brush.keep;
	edit_begin(doc, _("Format Painter"));
	if (brush.whole)
		change_set(brushed, &s, _("Format Painter"));
	Change c = {.set = l.flags, .clear = 0xffff, .what = CH_FONT | CH_SIZE | CH_COLOR | CH_BACK, .l = l};
	if (chosen())
		change_look(c, _("Format Painter"));
	edit_end(doc);
	brush.on = keep;
	refresh();
}
