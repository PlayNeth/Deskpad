/* Filters: which rows of a table are shown, chosen from its headings' arrows; and rows and columns hidden by hand. */
#include "../../common/i18n.h"
#include "../../common/monitors.h"
#include "sheet.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { W = 312, H = 432 };
typedef struct { char *t; Val v; int on; } Value;

static UiWindow *box;
static Widget *list, *look_e, *all_r, *these_r, *want_r, *op_c[2], *want_e[2], *both_r, *either_r;
static Value *val;               /* (what's in the column, each once; the empty cells last) */
static int nval, *at, nat;       /* (at: the ones listed, those with what's looked for in them) */
static char *ticks;
static int slot, col;            /* (the column, within the filter) */

static const struct { const char *name, *op, *pre, *post; } ops[] = {{N_("is"), "=", "", ""}, {N_("isn't"), "<>", "", ""}, {N_("is more than"), ">", "", ""}, {N_("is at least"), ">=", "", ""},
	{N_("is less than"), "<", "", ""}, {N_("is at most"), "<=", "", ""}, {N_("contains"), "=", "*", "*"}, {N_("doesn't contain"), "<>", "*", "*"}, {N_("begins with"), "=", "", "*"}, {N_("ends with"), "=", "*", ""}};
enum { OPS = sizeof ops / sizeof *ops };

/* ---------- what's in the column ---------- */

static int by_val(const void *a, const void *b)
{
	const Value *p = a, *q = b;
	if (p->v.t != q->v.t)
		return !p->v.t ? 1 : !q->v.t ? -1 : p->v.t - q->v.t;
	return p->v.t == T_NUM && p->v.d != q->v.d ? p->v.d < q->v.d ? -1 : 1 : i18n_natural(p->t, q->t);
}

static void values_free(void)
{
	for (int i = 0; i < nval; i++)
		free(val[i].t);
	free(val), free(at), free(ticks);
	val = NULL, at = NULL, ticks = NULL, nval = nat = 0;
}

static int by_name(const void *a, const void *b)
{
	const Value *p = a, *q = b;
	int c = strcasecmp(p->t, q->t);
	return c ? c : by_val(a, b);
}

static int by_text(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

/* the values of the rows the other columns' filters leave: each once, as it's shown */
static void values_find(Tab *t)
{
	int cap = 0, n = 0;
	FilterCol *mine = filter_col(t, col, 0), was = {0};
	if (mine)   /* (as if this one weren't there) */
		was = *mine, *mine = (FilterCol){.c = -1, .want = {"<>\1", NULL}};
	uint16_t *hid = t->hid;
	int nhid = t->nhid;
	t->hid = NULL, t->nhid = 0;
	if (mine)
		mine->c = col;
	filter_run(book, slot);
	for (int r = t->filter.r0 + 1; r <= t->filter.r1; r++) {
		char s[1024];
		if (row_hidden(t, r))
			continue;
		Cell k = book_get(book, GC(slot, t->filter.c0 + col), r);
		if (k.v.t)
			fmt_value(book, k.v, book->fmt[book->style[k.st].fmt], s, sizeof s, NULL);
		else
			*s = 0;
		if (!*s)
			k.v.t = T_EMPTY;
		if (n && !strcmp(val[n - 1].t, s))
			continue;
		if (n == cap && !(val = realloc(val, (size_t)(cap = cap ? cap * 2 : 256) * sizeof *val)))
			abort();
		val[n++] = (Value){strdup(s), k.v, 1};
	}
	free(t->hid);
	t->hid = hid, t->nhid = nhid, book->hid_changed = 0;
	if (mine)
		*mine = was;
	if (n)
		qsort(val, (size_t)n, sizeof *val, by_name);
	nval = 0;
	for (int i = 0; i < n; i++)
		if (nval && !strcasecmp(val[nval - 1].t, val[i].t))
			free(val[i].t);
		else
			val[nval++] = val[i];
	if (mine && !mine->want[0]) {   /* (both in the same order: gone down side by side) */
		if (mine->n)
			qsort(mine->v, (size_t)mine->n, sizeof *mine->v, by_text);
		for (int i = 0, j = 0; i < nval; i++) {
			while (j < mine->n && strcasecmp(mine->v[j], val[i].t) < 0)
				j++;
			val[i].on = *val[i].t ? j < mine->n && !strcasecmp(mine->v[j], val[i].t) : mine->blanks;
		}
	}
	if (nval)
		qsort(val, (size_t)nval, sizeof *val, by_val);
	at = calloc((size_t)nval + 1, sizeof *at), ticks = calloc((size_t)nval + 2, 1);
}

/* ---------- the box ---------- */

static void ticked(void)
{
	int all = 1;
	for (int i = 0; i < nat; i++)
		ticks[i + 1] = (char)val[at[i]].on, all &= val[at[i]].on;
	ticks[0] = (char)(all && nat);
	ui_damage(list);
}

static void listed(void)   /* (those with what's looked for in them) */
{
	char want[256], has[2048];
	const char **t = calloc((size_t)nval + 1, sizeof *t);
	i18n_fold(look_e->text, want, sizeof want);
	nat = 0;
	t[0] = _("(All)");
	for (int i = 0; i < nval; i++) {
		i18n_fold(val[i].t, has, sizeof has);
		if (!*want || strstr(has, want))
			t[nat + 1] = *val[i].t ? val[i].t : _("(Empty)"), at[nat++] = i;
	}
	ui_set_items(list, t, nat + 1);
	list->checks = ticks, list->scroll = 0;
	free(t);
	ticked();
}

static void kind_shows(void) { ui_redraw(box); }

static void check(Widget *w, int i)
{
	(void)w;
	int on = !ticks[i];
	if (!i)
		for (int k = 0; k < nat; k++)
			val[at[k]].on = on;
	else
		val[at[i - 1]].on = on;
	all_r->value = want_r->value = 0, these_r->value = 1;
	ticked(), kind_shows();
}

static void looked_for(Widget *w) { (void)w, listed(); }
static void kind(Widget *w) { (void)w, kind_shows(); }
static void wanted(Widget *w)
{
	(void)w;
	if (!want_r->value)
		all_r->value = these_r->value = 0, want_r->value = 1, kind_shows();
}

static void gone(UiWindow *w)
{
	(void)w;
	box = NULL;
	values_free();
}
static void no(Widget *w) { ui_close(w->win); }

/* what the box says to meet, as it's kept: NULL when nothing's typed */
static char *want_of(int i)
{
	int o = op_c[i]->value;
	char t[700];
	if (o < 0 || (!*want_e[i]->text && (o > 1 || i)))
		return NULL;
	snprintf(t, sizeof t, "%s%s%.500s%s", ops[o].op, ops[o].pre, want_e[i]->text, ops[o].post);
	return strdup(t);
}

static void done(Widget *w)
{
	(void)w;
	Tab *t = book->tab[slot];
	if (!t || !t->filtered || col > t->filter.c1 - t->filter.c0) {
		ui_close(box);
		return;
	}
	int any = 0, all = 1;
	for (int i = 0; i < nval; i++)
		any |= val[i].on, all &= val[i].on;
	if (these_r->value && !any) {
		ui_message(_("Filter"), _("Choose at least one value to show."));
		return;
	}
	edit_begin(book, _("Filter"));
	edit_hidden(book, slot);
	filter_col_clear(t, col);
	if (these_r->value && !all) {
		FilterCol *k = filter_col(t, col, 1);
		for (int i = 0; i < nval; i++)
			if (val[i].on)
				*val[i].t ? filter_col_value(k, val[i].t, strlen(val[i].t)) : (void)(k->blanks = 1);
	} else if (want_r->value) {
		char *a = want_of(0), *b = want_of(1);
		if (a || b) {
			FilterCol *k = filter_col(t, col, 1);
			k->want[0] = a ? a : b, k->want[1] = a ? b : NULL, k->either = either_r->value;
		}
	}
	filter_run(book, slot);
	edit_end(book);
	ui_close(box);
	refresh();
}

static void sorted(int down)
{
	Tab *t = book->tab[slot];
	if (!t || !t->filtered || slot != book->active)
		return;
	int c = t->filter.c0 + col;
	ui_close(box);
	choose(t->filter.r0 + 1 <= t->filter.r1 ? t->filter.r0 + 1 : t->filter.r0, c, 0);
	cmd_sort(down);
}
static void up(Widget *w) { (void)w, sorted(0); }
static void down(Widget *w) { (void)w, sorted(1); }

/* (as they're kept, "<>*text*", to the choice in the box and what's typed after it) */
static void want_shows(int i, const char *want)
{
	char v[700];
	int best = -1;
	size_t l = want ? strlen(want) : 0;
	for (int o = 0; want && o < OPS; o++) {
		size_t a = strlen(ops[o].op), p = strlen(ops[o].pre), z = strlen(ops[o].post);
		if (strncmp(want, ops[o].op, a) || (a == 1 && *want != '=' && want[1] == '=') || (*want == '<' && want[1] == '>' && a == 1) || l < a + p + z)
			continue;
		if (strncmp(want + a, ops[o].pre, p) || strcmp(want + l - z, ops[o].post) || (best >= 0 && strlen(ops[best].pre) + strlen(ops[best].post) >= p + z))
			continue;
		best = o;
		snprintf(v, sizeof v, "%.*s", (int)(l - a - p - z), want + a + p);
	}
	op_c[i]->value = best < 0 ? 0 : best;
	ui_set_text(want_e[i], best < 0 ? "" : v);
}

void filter_open(int c)
{
	Tab *t = cur();
	if (!edit_commit() || !t->filtered || c < t->filter.c0 || c > t->filter.c1)
		return;
	if (box)
		ui_close(box);
	slot = book->active, col = c - t->filter.c0;
	values_find(t);
	char title[256], head[160], cell[16];
	Cell k = book_get(book, gcol(c), t->filter.r0);
	int n = fmt_value(book, k.v, book->fmt[book->style[k.st].fmt], head, sizeof head, NULL);
	cell_name(cell, sizeof cell, 0, c), cell[strlen(cell) - 1] = 0;
	snprintf(title, sizeof title, _("Filter: %s"), n ? head : cell);
	if (!(box = ui_window(title, W, H, 1))) {
		values_free();
		return;
	}
	box->on_destroy = gone;
	ui_window_icon_named(box, "deskpad-sheet");
	int lw = ui_text_w(_("Sort:"), 0) + 8, half = (W - 24 - lw - 6) / 2;
	ui_add(box, UI_LABEL, 12, 16, lw, 16, _("Sort:"));
	Widget *b = ui_add(box, UI_BUTTON, 12 + lw, 12, half, 23, _("Ascending"));
	b->on_change = up;
	b = ui_add(box, UI_BUTTON, 12 + lw + half + 6, 12, half, 23, _("Descending"));
	b->on_change = down;
	all_r = ui_add(box, UI_RADIO, 12, 44, W - 24, 18, _("Show every row"));
	these_r = ui_add(box, UI_RADIO, 12, 64, W - 24, 18, _("Show the rows with these values:"));
	look_e = ui_add(box, UI_EDIT, 30, 86, W - 42, 21, "");
	look_e->hint = _("Look for a value"), look_e->lead = 20, look_e->on_change = looked_for;
	snprintf(look_e->icon_name, sizeof look_e->icon_name, "edit-find");
	list = ui_add(box, UI_LIST, 30, 110, W - 42, 166, "");
	list->view = UI_VIEW_PLAIN, list->on_check = check;
	want_r = ui_add(box, UI_RADIO, 12, 284, W - 24, 18, _("Show the rows where the value:"));
	const char *names[OPS];
	for (int i = 0; i < OPS; i++)
		names[i] = _(ops[i].name);
	for (int i = 0; i < 2; i++) {
		int y = 306 + i * 48;
		op_c[i] = ui_add(box, UI_COMBO, 30, y, 126, 21, "");
		ui_set_items(op_c[i], names, OPS);
		want_e[i] = ui_add(box, UI_EDIT, 162, y, W - 162 - 12, 21, "");
		op_c[i]->on_change = want_e[i]->on_change = wanted;
	}
	int bw = ui_text_w(_("and"), 0) + 28;
	both_r = ui_add(box, UI_RADIO, 34, 331, bw, 18, _("and"));
	either_r = ui_add(box, UI_RADIO, 34 + bw + 10, 331, 90, 18, _("or"));
	all_r->group = these_r->group = want_r->group = 1, both_r->group = either_r->group = 2;
	both_r->on_change = either_r->on_change = wanted;
	all_r->on_change = these_r->on_change = want_r->on_change = kind;
	const FilterCol *f = filter_col(t, col, 0);
	*(f ? f->want[0] ? &want_r->value : &these_r->value : &all_r->value) = 1;
	*(f && f->either ? &either_r->value : &both_r->value) = 1;
	want_shows(0, f ? f->want[0] : NULL), want_shows(1, f ? f->want[1] : NULL);
	b = ui_add(box, UI_BUTTON, W - 12 - 75 * 2 - 6, H - 35, 75, 23, _("OK"));
	b->on_change = done, b->is_default = 1;
	b = ui_add(box, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	b->on_change = no, b->is_cancel = 1;
	listed();
	box->focus = look_e;
	XSetTransientForHint(ui_display(), box->xwin, win->xwin);
	int x, y, cw, ch, rx, ry;   /* (beneath its heading, where there's room) */
	cell_rect((Rect){t->filter.r0, c, t->filter.r0, c}, &x, &y, &cw, &ch);
	ui_root_point(win, x + cw - W, y + ch, &rx, &ry);
	MonRect m = mon_at(ui_display(), dpx(rx + W), dpx(ry));
	int left = dlx(m.x) + 4, top = dlx(m.y), right = dlx(m.x + m.w) - W, foot = dlx(m.y + m.h);
	XSizeHints h = {.flags = USPosition | PMinSize | PMaxSize, .min_width = W, .max_width = W, .min_height = H, .max_height = H};
	rx = rx > right ? right : rx, rx = rx < left ? left : rx, ry = ry + H + 30 > foot ? foot - H - 60 : ry, ry = ry < top + 24 ? top + 24 : ry;
	rx = dpx(rx), ry = dpx(ry);
	h.x = rx, h.y = ry;
	ui_set_size_hints(box, &h);
	XMoveWindow(ui_display(), box->xwin, rx, ry);
	ui_show(box);
}

/* ---------- from the menus ---------- */

void cmd_filter(void)   /* (arrows on the headings of what's chosen, or of the table the cell's in; again: off) */
{
	Tab *t = cur();
	if (!edit_commit())
		return;
	if (box)
		ui_close(box);
	Rect q = chosen();
	if (!t->filtered) {
		const Table *k = table_in(t, q.r0, q.c0);
		q = k && k->head ? (Rect){k->q.r0, k->q.c0, k->q.r1 - k->total, k->q.c1} : q.r0 == q.r1 && q.c0 == q.c1 ? table_at(q.r0, q.c0) : q;
		q.r1 = q.r1 > t->maxrow ? t->maxrow : q.r1, q.c1 = q.c1 > t->maxcol ? t->maxcol : q.c1;
		if (q.r1 <= q.r0 || q.c1 < q.c0) {
			ui_message(_("Filter"), _("Choose a cell in the table to be filtered, or all of it with its headings."));
			return;
		}
	}
	edit_begin(book, _("Filter"));
	edit_hidden(book, book->active);
	if (t->filtered) {
		while (t->nfc)
			filter_col_clear(t, t->fc[0].c);
		filter_run(book, book->active);
		t->filtered = 0;
	} else
		t->filter = q, t->filtered = 1;
	edit_end(book);
	refresh();
}

void filter_again(int all)   /* (the rows chosen once more, now what's in them has changed; all: every one of them shown) */
{
	Tab *t = cur();
	if (!edit_commit() || !t->filtered)
		return;
	edit_begin(book, all ? _("Show All") : _("Filter"));
	edit_hidden(book, book->active);
	while (all && t->nfc)
		filter_col_clear(t, t->fc[0].c);
	for (int more = 1; more && t->filter.r1 < t->maxrow;) {   /* (rows added beneath it are its own) */
		more = 0;
		for (int c = t->filter.c0; c <= t->filter.c1 && !more; c++)
			more = book_val(book, gcol(c), t->filter.r1 + 1).t != T_EMPTY;
		t->filter.r1 += more;
	}
	filter_run(book, book->active);
	edit_end(book);
	refresh();
}

/* the rows chosen, or the columns, hidden; or those among them shown again */
void cmd_hide(int rows, int show)
{
	Tab *t = cur();
	if (!edit_commit())
		return;
	Rect q = chosen();
	if (rows ? !show && q.r1 == ROWS - 1 : !show && q.c1 == COLS - 1)
		return;
	edit_begin(book, rows ? show ? _("Show Rows") : _("Hide Rows") : show ? _("Show Columns") : _("Hide Columns"));
	if (rows) {
		edit_hidden(book, book->active);
		int r0 = show && q.r0 ? q.r0 - 1 : q.r0, r1 = show ? q.r1 + 1 < t->nhid ? q.r1 + 1 : t->nhid - 1 : q.r1;
		if (show && q.r0 != q.r1)   /* (only what's between those chosen) */
			r0 = q.r0, r1 = r1 > q.r1 ? q.r1 : r1;
		else if (show) {   /* (one alone: the hidden ones on either side) */
			while (r0 > 0 && row_hidden(t, r0 - 1) & HID_HAND) r0--;
			while (r1 + 1 < t->nhid && row_hidden(t, r1 + 1) & HID_HAND) r1++;
		}
		for (int r = r0; r <= r1; r++)
			hide_row(t, r, HID_HAND, !show);
	} else {
		int c0 = q.c0, c1 = q.c1;
		if (show && c0 == c1) {
			while (c0 > 0 && col_hidden(t, c0 - 1)) c0--;
			while (col_hidden(t, c1 + 1)) c1++;
		}
		for (int c = c0; c <= c1 && (!show || c < t->ncw); c++)
			if (col_hidden(t, c) == show)
				edit_width(book, book->active, c, col_own(t, c) | (show ? 0 : COL_HID));
	}
	edit_end(book);
	if (!show) {   /* (on to the next that's seen) */
		int r = q.r1, c = q.c1;
		if (rows)
			while (r < ROWS - 1 && row_hidden(t, r)) r++;
		else
			while (c < COLS - 1 && !col_width(c)) c++;
		choose(rows ? r : q.r0, rows ? q.c0 : c, 0);
	} else
		refresh();
}

void filter_closed(void)
{
	if (box)
		ui_close(box);
}
