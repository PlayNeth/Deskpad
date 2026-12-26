/* Small pieces the connection dialogs share: a dialog of a few labelled boxes (an address and its mask, a peer,
 * a password), and a list with Add, Edit and Remove (and Up and Down) whose items are edited in one. */
#define _GNU_SOURCE
#include "conn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- the form ---------- */

typedef struct Form {
	UiWindow *win, *owner;
	Widget *edit[FORM_MAX], *check;
	int n;
	int (*done)(char (*values)[FORM_LEN], int checked, void *arg);
	void (*cancelled)(void *arg);
	void *arg;
	int answered;
	struct Form *next;
} Form;

static Form *forms;   /* (open ones: closed with their owner) */

static int le_done(char (*v)[FORM_LEN], int checked, void *arg);

static void form_gone(UiWindow *uw)
{
	Form *f = uw->data;
	if (!f->answered && f->cancelled)   /* (closed without OK: Cancel, Escape, its close button) */
		f->cancelled(f->arg);
	for (Form **pp = &forms; *pp; pp = &(*pp)->next)
		if (*pp == f) {
			*pp = f->next;
			break;
		}
	if (f->done == le_done)   /* (a list's item: that list may open another) */
		((ListEd *)f->arg)->form_win = NULL;
	for (int i = 0; i < f->n; i++)
		if (f->edit[i]->data)
			explicit_bzero(f->edit[i]->text, sizeof f->edit[i]->text);
	free(f);
}

static void form_ok(Widget *w)
{
	Form *f = w->win->data;
	char v[FORM_MAX][FORM_LEN];
	for (int i = 0; i < f->n; i++) {
		snprintf(v[i], sizeof v[i], "%s", f->edit[i]->text);
		/* (spaces around what's typed: dropped, except in a password) */
		if (!f->edit[i]->data) {
			char *s = v[i];
			while (*s == ' ')
				s++;
			memmove(v[i], s, strlen(s) + 1);
			size_t n = strlen(v[i]);
			while (n && v[i][n - 1] == ' ')
				v[i][--n] = 0;
		}
	}
	int keep = f->done ? f->done(v, f->check ? f->check->value : 0, f->arg) : 0;
	explicit_bzero(v, sizeof v);
	if (!keep) {   /* (kept open: what was typed was wrong, and the callback said why) */
		f->answered = 1;
		ui_close(f->win);
	}
}

static void form_cancel(Widget *w)
{
	ui_close(w->win);
}

static void form_show_typing(Widget *w)
{
	Form *f = w->win->data;
	for (int i = 0; i < f->n; i++)
		if (f->edit[i]->data)   /* (the password boxes) */
			f->edit[i]->password = !w->value;
	ui_redraw(w->win);
}

UiWindow *form_open(UiWindow *owner, const FormSpec *spec, int (*done)(char (*values)[FORM_LEN], int checked, void *arg),
                    void *arg)
{
	Form *f = calloc(1, sizeof *f);
	if (!f)
		return NULL;
	int n = spec->n > FORM_MAX ? FORM_MAX : spec->n;
	BFont *font = ui_font(0);
	int lw = 0;
	for (int i = 0; i < n; i++) {
		int w = font_width(font, spec->labels[i], -1);
		lw = w > lw ? w : lw;
	}
	int W = spec->width ? spec->width : 340, intro_h = spec->intro ? spec->intro_h ? spec->intro_h : 32 : 0;
	int y0 = 12 + (intro_h ? intro_h + 8 : 0), H = y0 + n * 28 + (spec->check ? 26 : 0) + (spec->show ? 26 : 0) + 50;
	f->win = ui_window(spec->title, W, H, 1);
	if (!f->win) {
		free(f);
		return NULL;
	}
	f->win->data = f;
	f->win->on_destroy = form_gone;
	f->n = n, f->done = done, f->arg = arg, f->cancelled = spec->cancelled, f->owner = owner;
	if (spec->intro)
		ui_add(f->win, UI_LABEL, 12, 12, W - 24, intro_h, spec->intro);
	int ex = 12 + lw + 10, y = y0;
	for (int i = 0; i < n; i++, y += 28) {
		ui_add(f->win, UI_LABEL, 12, y + 4, lw + 4, 16, spec->labels[i]);
		f->edit[i] = ui_add(f->win, UI_EDIT, ex, y, W - 12 - ex, 21, spec->values && spec->values[i] ? spec->values[i] : "");
		if (spec->secret & (1u << i))
			f->edit[i]->password = 1, f->edit[i]->data = f;
		f->edit[i]->on_activate = form_ok;
	}
	if (spec->show) {
		Widget *s = ui_add(f->win, UI_CHECK, ex, y, W - 12 - ex, 18, _("Show characters"));
		s->on_change = form_show_typing;
		y += 26;
	}
	if (spec->check) {
		f->check = ui_add(f->win, UI_CHECK, ex, y, W - 12 - ex, 18, spec->check);
		f->check->value = spec->check_on;
	}
	Widget *ok = ui_add(f->win, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, spec->ok ? spec->ok : _("OK"));
	ok->is_default = 1;
	ok->on_change = form_ok;
	Widget *c = ui_add(f->win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = form_cancel;
	f->win->focus = n ? f->edit[spec->focus < n ? spec->focus : 0] : ok;
	if (owner)
		XSetTransientForHint(ui_display(), f->win->xwin, owner->xwin);
	f->next = forms;
	forms = f;
	ui_show(f->win);
	return f->win;
}

void form_close_owned(UiWindow *owner)
{
	for (Form *f = forms; owner && f;)
		if (f->owner == owner) {
			ui_close(f->win);
			f = forms;   /* (the list changed under it) */
		} else
			f = f->next;
}

/* ---------- the list editor ---------- */

void list_refill(Widget *list, const char *const *items, int n)
{
	int down = list->scroll, across = list->hscroll;
	ui_set_items(list, items, n);
	list->scroll = down, list->hscroll = across;   /* (no further than there is: seen to as it's drawn) */
}

static void le_fill(ListEd *le)
{
	char rows[LE_MAX][LE_LEN];
	const char *items[LE_MAX];
	for (int i = 0; i < le->n; i++) {
		if (le->row)
			le->row(le, le->items[i], rows[i], sizeof rows[i]);
		else
			snprintf(rows[i], sizeof rows[i], "%s", le->items[i]);
		items[i] = rows[i];
	}
	int keep = le->list->value;
	list_refill(le->list, items, le->n);
	le->list->value = keep < le->n ? keep : le->n - 1;
	int sel = le->list->value >= 0;
	if (le->edit)
		le->edit->disabled = !sel || le->locked;
	if (le->remove)
		le->remove->disabled = !sel || le->locked;
	if (le->add)
		le->add->disabled = le->n >= le->max || le->locked;
	if (le->up)
		le->up->disabled = !sel || le->list->value == 0 || le->locked;
	if (le->down)
		le->down->disabled = !sel || le->list->value >= le->n - 1 || le->locked;
	ui_redraw(le->list->win);
}

static void le_changed(ListEd *le)
{
	le->touched = 1;
	le_fill(le);
	if (le->changed)
		le->changed(le);
}

static int le_done(char (*v)[FORM_LEN], int checked, void *arg)
{
	ListEd *le = arg;
	char item[LE_LEN];
	const char *err = le->make(le, v, checked, item, sizeof item);
	if (err) {
		ui_message(le->title, err);
		return 1;
	}
	if (le->editing >= 0 && le->editing < le->n)
		snprintf(le->items[le->editing], LE_LEN, "%s", item);
	else if (le->n < le->max) {
		snprintf(le->items[le->n], LE_LEN, "%s", item);
		le->list->value = le->n++;
	}
	explicit_bzero(item, sizeof item);
	le_changed(le);
	return 0;
}

/* an item's form is open: it's shown, and the list stays as it is till it's done (it says which item it's editing) */
static int le_busy(const ListEd *le)
{
	if (le->form_win)
		XRaiseWindow(ui_display(), le->form_win->xwin);
	return le->form_win != NULL;
}

static void le_open(ListEd *le, int i)
{
	char vals[FORM_MAX][FORM_LEN] = {{0}};
	const char *vp[FORM_MAX];
	int checked = le->check_default;
	if (le_busy(le))
		return;
	le->editing = i;
	if (i >= 0 && le->split)
		le->split(le, le->items[i], vals, &checked);
	for (int k = 0; k < FORM_MAX; k++)
		vp[k] = vals[k];
	FormSpec spec = le->form;
	spec.values = vp;
	spec.check_on = checked;
	spec.title = le->title;
	le->form_win = form_open(le->list->win, &spec, le_done, le);
	explicit_bzero(vals, sizeof vals);
}

static void le_add(Widget *w)
{
	le_open(w->data, -1);
}

static void le_edit(Widget *w)
{
	ListEd *le = w->data;
	if (le->list->value >= 0 && !le->locked)
		le_open(le, le->list->value);
}

static void le_remove(Widget *w)
{
	ListEd *le = w->data;
	int i = le->list->value;
	if (i < 0 || i >= le->n || le_busy(le))
		return;
	memmove(le->items[i], le->items[i + 1], (size_t)(le->n - i - 1) * LE_LEN);
	explicit_bzero(le->items[--le->n], LE_LEN);   /* (a secret's, moved up or gone) */
	le_changed(le);
}

static void le_move(ListEd *le, int by)
{
	int i = le->list->value, j = i + by;
	if (i < 0 || j < 0 || j >= le->n || le_busy(le))
		return;
	char t[LE_LEN];
	memcpy(t, le->items[i], LE_LEN);
	memcpy(le->items[i], le->items[j], LE_LEN);
	memcpy(le->items[j], t, LE_LEN);
	le->list->value = j;
	le_changed(le);
}

static void le_up(Widget *w)
{
	le_move(w->data, -1);
}

static void le_down(Widget *w)
{
	le_move(w->data, 1);
}

static void le_picked(Widget *w)
{
	le_fill(w->data);
}

const char *listed_opt(const ListEd *le, const char *key, const char *def)
{
	size_t kl = strlen(key);
	for (int i = 0; i < le->n; i++)
		if (!strncmp(le->items[i], key, kl) && le->items[i][kl] == '=')
			return le->items[i] + kl + 1;
	return def;
}

void listed_opt_set(ListEd *le, const char *key, const char *value)
{
	size_t kl = strlen(key);
	for (int i = 0; i < le->n; i++)
		if (!strncmp(le->items[i], key, kl) && le->items[i][kl] == '=') {
			if (value)
				snprintf(le->items[i], LE_LEN, "%s=%s", key, value);
			else {
				memmove(le->items[i], le->items[i + 1], (size_t)(--le->n - i) * LE_LEN);
				explicit_bzero(le->items[le->n], LE_LEN);
			}
			return;
		}
	if (value && le->n < LE_MAX)
		snprintf(le->items[le->n++], LE_LEN, "%s=%s", key, value);
}

void listed_add(ListEd *le, UiWindow *uw, Widget *tabs, int page, int x, int y, int w, int h, int updown)
{
	int bw = 75, by = y + h + 6;
	le->list = ui_add(uw, UI_LIST, x, y, w, h, "");
	le->list->view = UI_VIEW_DETAILS;
	le->list->full_row = 1;
	le->list->sort_col = -1;
	le->list->data = le;
	le->list->on_change = le_picked;
	le->list->on_activate = le_edit;
	if (le->ncols)
		ui_list_columns(le->list, le->cols, le->col_w, (const int[8]){0}, le->ncols);
	int bx = x + w - (bw * 3 + 12);
	le->add = ui_add(uw, UI_BUTTON, bx, by, bw, 23, _("Add..."));
	le->edit = ui_add(uw, UI_BUTTON, bx + bw + 6, by, bw, 23, _("Edit..."));
	le->remove = ui_add(uw, UI_BUTTON, bx + 2 * (bw + 6), by, bw, 23, _("Remove"));
	le->add->data = le->edit->data = le->remove->data = le;
	le->add->on_change = le_add;
	le->edit->on_change = le_edit;
	le->remove->on_change = le_remove;
	Widget *all[6] = {le->list, le->add, le->edit, le->remove};
	int k = 4;
	if (updown) {   /* (beside the list: the order matters) */
		le->list->w -= 62;
		le->up = ui_add(uw, UI_BUTTON, x + w - 56, y, 56, 23, _("Up"));
		le->down = ui_add(uw, UI_BUTTON, x + w - 56, y + 28, 56, 23, _("Down"));
		le->up->data = le->down->data = le;
		le->up->on_change = le_up;
		le->down->on_change = le_down;
		all[k++] = le->up;
		all[k++] = le->down;
	}
	if (tabs)
		for (int i = 0; i < k; i++)
			ui_on_page(all[i], tabs, page);
	le->editing = -1;
	le->form_win = NULL;
	if (!le->max || le->max > LE_MAX)
		le->max = LE_MAX;
	le_fill(le);
}
