/* Notepad's dialogs: Find, Replace (with Replace All), Go To and Font, as Windows has them. Find and Replace stay
 * open beside the text (one of them at a time); what was looked for is kept for F3. */
#define _GNU_SOURCE
#include "notepad.h"
#include "../common/i18n.h"

#include <X11/Xutil.h>
#include <fontconfig/fontconfig.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char what[512], with[512];
static int match_case, whole, wrap = 1, down = 1;

static UiWindow *find_win;
static View *find_view;
static Widget *f_what, *f_with, *f_case, *f_whole, *f_wrap, *f_up, *f_down, *f_next, *f_replace, *f_all;

static void not_found(void)
{
	char t[700];
	snprintf(t, sizeof t, _("Cannot find \"%s\""), what);
	ui_message(_("Notepad"), t);
}

static int search(View *v, int forward)
{
	Doc *d = view_doc(v);
	if (!d || !*what)
		return 0;
	size_t a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor, end;
	long r = text_find(d->text, what, forward ? b : a, forward, match_case, whole, wrap, &end);
	if (r < 0) {
		not_found();
		return 0;
	}
	view_select(v, (size_t)r, end);
	return 1;
}

void find_next(UiWindow *owner, View *v, int forward)
{
	if (!*what) {
		find_dialog(owner, v, 0);
		return;
	}
	search(v, forward);
}

/* ---------- the dialog ---------- */

static void read_fields(void)
{
	snprintf(what, sizeof what, "%s", f_what->text);
	if (f_with)
		snprintf(with, sizeof with, "%s", f_with->text);
	match_case = f_case->value;
	whole = f_whole->value;
	wrap = f_wrap->value;
	if (f_down)
		down = f_down->value;
}

static void fields_changed(Widget *w)
{
	(void)w;
	int none = !*f_what->text;
	f_next->disabled = none;
	if (f_replace)
		f_replace->disabled = f_all->disabled = none;
	ui_redraw(find_win);
}

static void next_clicked(Widget *w)
{
	(void)w;
	read_fields();
	search(find_view, f_down ? down : 1);
}

/* (the selection is what's looked for: it's replaced, then the next found) */
static void replace_clicked(Widget *w)
{
	(void)w;
	read_fields();
	Doc *d = view_doc(find_view);
	size_t a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor, end;
	long r = text_find(d->text, what, a, 1, match_case, whole, 0, &end);
	if (r == (long)a && end == b && a != b)
		view_replace(find_view, with, strlen(with));
	search(find_view, 1);
}

/* every one, as one step to undo: the part from the first to the last made again */
static void all_clicked(Widget *w)
{
	(void)w;
	read_fields();
	Doc *d = view_doc(find_view);
	Text *t = d->text;
	size_t len = text_len(t), wl = strlen(with), pos = 0, end, first = 0, last = 0;
	size_t cap = 4096, n = 0;
	char *o = malloc(cap);
	int count = 0;
	long r;
	while (o && (r = text_find(t, what, pos, 1, match_case, whole, 0, &end)) >= 0) {
		if (!count)
			first = (size_t)r;
		size_t keep = (size_t)r - (count ? pos : first);
		size_t need = n + keep + wl + 1;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			char *no = realloc(o, cap);
			if (!no) {
				free(o);
				o = NULL;
				break;
			}
			o = no;
		}
		char *mid = text_get(t, count ? pos : first, (size_t)r);
		if (mid) {
			memcpy(o + n, mid, keep);
			free(mid);
		}
		n += keep;
		memcpy(o + n, with, wl);
		n += wl;
		pos = last = end > (size_t)r ? end : (size_t)r + 1;   /* (an empty match can't loop) */
		count++;
		if (pos > len)
			break;
	}
	if (!o)
		return;
	if (!count) {
		free(o);
		not_found();
		return;
	}
	view_select(find_view, first, last);
	view_replace(find_view, o, n);
	free(o);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	ui_close(find_win);
}

static void find_gone(UiWindow *uw)
{
	(void)uw;
	find_win = NULL;
	find_view = NULL;
}

void find_dialog(UiWindow *owner, View *v, int replace)
{
	Doc *d = view_doc(v);
	/* (a selection on one line: what to look for) */
	if (d && d->anchor != d->caret) {
		size_t a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor;
		if (b - a < sizeof what) {
			char *s = text_get(d->text, a, b);
			if (s && !strchr(s, '\n'))
				snprintf(what, sizeof what, "%s", s);
			free(s);
		}
	}
	if (find_win)
		ui_close(find_win);
	/* Windows' layout, each part as wide as its words in this language: the labels, the boxes after them, the check
	   boxes below with the direction beside them; the buttons down the right */
	const char *lfind = _("Find what:"), *lwith = _("Replace with:");
	const char *lwhole = _("Match whole word only"), *lcase = _("Match case"), *lwrap = _("Wrap around");
	const char *lup = _("Up"), *ldown = _("Down"), *ldir = _("Direction");
	const char *bnext = _("Find Next"), *brep = _("Replace"), *ball = _("Replace All"), *bcancel = _("Cancel");
	int lw = ui_text_w(lfind, 0) + 6;
	if (replace && ui_text_w(lwith, 0) + 6 > lw)
		lw = ui_text_w(lwith, 0) + 6;
	int cw = 0;
	const char *checks[3] = {lwhole, lcase, lwrap};
	for (int i = 0; i < 3; i++)
		if (ui_text_w(checks[i], 0) + 19 > cw)
			cw = ui_text_w(checks[i], 0) + 19;
	int upw = ui_text_w(lup, 0) + 19, downw = ui_text_w(ldown, 0) + 19;
	int gw = 7 + upw + 4 + downw + 7;
	if (ui_text_w(ldir, 0) + 24 > gw)
		gw = ui_text_w(ldir, 0) + 24;
	int bw = 80;
	const char *buttons[4] = {bnext, brep, ball, bcancel};
	for (int i = 0; i < 4; i++)
		if ((replace || (i != 1 && i != 2)) && ui_text_w(buttons[i], 0) + 16 > bw)
			bw = ui_text_w(buttons[i], 0) + 16;
	int left = replace ? cw : cw + 6 + gw;   /* (what's left of the buttons: the boxes are as wide as that) */
	if (left < lw + 172)
		left = lw + 172;
	int W = 8 + left + 12 + bw + 8, H = replace ? 140 : 108;
	find_win = ui_window(replace ? _("Replace") : _("Find"), W, H, 1);
	if (!find_win)
		return;
	find_view = v;
	find_win->on_destroy = find_gone;
	ui_add(find_win, UI_LABEL, 8, 14, lw, 16, lfind);
	f_what = ui_add(find_win, UI_EDIT, 8 + lw, 10, left - lw, 21, what);
	f_what->on_change = fields_changed;
	f_what->all_selected = 1;
	f_with = NULL, f_up = f_down = NULL, f_replace = f_all = NULL;
	int y = 40;
	if (replace) {
		ui_add(find_win, UI_LABEL, 8, 44, lw, 16, lwith);
		f_with = ui_add(find_win, UI_EDIT, 8 + lw, 40, left - lw, 21, with);
		y = 72;
	}
	f_whole = ui_add(find_win, UI_CHECK, 8, y, cw, 18, lwhole);
	f_case = ui_add(find_win, UI_CHECK, 8, y + 20, cw, 18, lcase);
	f_wrap = ui_add(find_win, UI_CHECK, 8, y + 40, cw, 18, lwrap);
	f_whole->value = whole, f_case->value = match_case, f_wrap->value = wrap;
	if (!replace) {
		int gx = 8 + left - gw;
		ui_add(find_win, UI_GROUP, gx, 34, gw, 46, ldir);
		f_up = ui_add(find_win, UI_RADIO, gx + 7, 54, upw, 18, lup);
		f_down = ui_add(find_win, UI_RADIO, gx + 7 + upw + 4, 54, downw, 18, ldown);
		f_up->group = f_down->group = 1;
		f_up->value = !down, f_down->value = down;
	}
	f_next = ui_add(find_win, UI_BUTTON, W - 8 - bw, 9, bw, 23, bnext);
	f_next->is_default = 1;
	f_next->on_change = next_clicked;
	int by = 37;
	if (replace) {
		f_replace = ui_add(find_win, UI_BUTTON, W - 8 - bw, by, bw, 23, brep);
		f_replace->on_change = replace_clicked;
		f_all = ui_add(find_win, UI_BUTTON, W - 8 - bw, by + 28, bw, 23, ball);
		f_all->on_change = all_clicked;
		by += 56;
	}
	Widget *c = ui_add(find_win, UI_BUTTON, W - 8 - bw, by, bw, 23, bcancel);
	c->is_cancel = 1;
	c->on_change = cancel_clicked;
	fields_changed(NULL);
	find_win->focus = f_what;
	if (owner)
		XSetTransientForHint(ui_display(), find_win->xwin, owner->xwin);
	ui_show(find_win);
}

/* ---------- Go To ---------- */

static UiWindow *goto_win;
static View *goto_view;
static Widget *g_line;

static void goto_ok(Widget *w)
{
	(void)w;
	Doc *d = view_doc(goto_view);
	long n = strtol(g_line->text, NULL, 10);
	if (n < 1 || n > text_lines(d->text)) {
		ui_message(_("Notepad - Goto Line"), _("The line number is beyond the total number of lines"));
		return;
	}
	View *v = goto_view;
	ui_close(goto_win);
	view_goto_line(v, (int)n - 1);
}

static void goto_cancel(Widget *w)
{
	(void)w;
	ui_close(goto_win);
}

static void goto_gone(UiWindow *uw)
{
	(void)uw;
	goto_win = NULL;
}

void goto_dialog(UiWindow *owner, View *v)
{
	if (goto_win)
		ui_close(goto_win);
	Doc *d = view_doc(v);
	goto_win = ui_window(_("Go To Line"), 240, 100, 1);
	if (!goto_win)
		return;
	goto_view = v;
	goto_win->on_destroy = goto_gone;
	ui_add(goto_win, UI_LABEL, 10, 10, 200, 16, _("Line number:"));
	char n[32];
	snprintf(n, sizeof n, "%d", text_line_of(d->text, d->caret) + 1);
	g_line = ui_add(goto_win, UI_EDIT, 10, 28, 220, 21, n);
	g_line->all_selected = 1;
	g_line->on_activate = goto_ok;
	Widget *ok = ui_add(goto_win, UI_BUTTON, 240 - 10 - 75 - 6 - 75, 66, 75, 23, _("Go To"));
	ok->is_default = 1;
	ok->on_change = goto_ok;
	Widget *c = ui_add(goto_win, UI_BUTTON, 240 - 10 - 75, 66, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = goto_cancel;
	goto_win->focus = g_line;
	if (owner)
		XSetTransientForHint(ui_display(), goto_win->xwin, owner->xwin);
	ui_show(goto_win);
}

/* ---------- Font ---------- */

static UiWindow *font_win;
static Widget *fo_family, *fo_style, *fo_size, *fo_name, *fo_sample;
static char **families;
static int nfamilies;
static void (*font_chosen)(const char *, int, int, int);
static BFont *sample_font;
static int font_size_was;   /* (the size it came with: kept when none in the list is chosen) */
static const int sizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72};
#define NSIZES ((int)(sizeof sizes / sizeof *sizes))

static int by_name(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static void list_families(void)
{
	if (families)
		return;
	FcPattern *p = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, NULL);
	FcFontSet *fs = FcFontList(NULL, p, os);
	if (fs) {
		families = calloc((size_t)fs->nfont + 1, sizeof *families);
		for (int i = 0; families && i < fs->nfont; i++) {
			FcChar8 *f;
			if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &f) == FcResultMatch &&
			    (families[nfamilies] = strdup((const char *)f)))
				nfamilies++;
		}
		if (nfamilies)
			qsort(families, (size_t)nfamilies, sizeof *families, by_name);
		int k = 0;   /* (each once) */
		for (int i = 0; i < nfamilies; i++)
			if (!k || strcmp(families[k - 1], families[i]))
				families[k++] = families[i];
			else
				free(families[i]);
		nfamilies = k;
		FcFontSetDestroy(fs);
	}
	FcObjectSetDestroy(os);
	FcPatternDestroy(p);
}

static void sample_update(void)
{
	if (sample_font)
		font_close(sample_font);
	sample_font = NULL;
	int fi = fo_family->value, si = fo_size->value, st = fo_style->value;
	if (fi < 0 || fi >= nfamilies)
		return;
	char pat[512];
	int px = (si >= 0 ? sizes[si] : font_size_was) * 96 / 72;
	snprintf(pat, sizeof pat, "%s:pixelsize=%d%s%s", families[fi], px, st & 2 ? ":bold" : "", st & 1 ? ":italic" : "");
	sample_font = font_open(ui_display(), pat);
	ui_damage(fo_sample);
}

static void draw_sample(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (!sample_font)
		return;
	const char *t = "AaBbYyZz";
	int tw = font_width(sample_font, t, -1);
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	font_draw(sample_font, s, w->x + (w->w - tw) / 2,
	          w->y + (w->h - font_height(sample_font)) / 2 + font_ascent(sample_font), C_TEXT, t, -1);
	draw_unclip(s);
}

static void font_list_changed(Widget *w)
{
	if (w == fo_family && fo_family->value >= 0) {
		ui_set_text(fo_name, families[fo_family->value]);
	}
	sample_update();
	ui_redraw(font_win);
}

static void font_ok(Widget *w)
{
	(void)w;
	int fi = fo_family->value, si = fo_size->value, st = fo_style->value;
	void (*cb)(const char *, int, int, int) = font_chosen;
	char fam[256];
	snprintf(fam, sizeof fam, "%s", fi >= 0 && fi < nfamilies ? families[fi] : "Monospace");
	ui_close(font_win);
	if (cb)
		cb(fam, (st & 2) != 0, (st & 1) != 0, si >= 0 ? sizes[si] : font_size_was);
}

static void font_cancel(Widget *w)
{
	(void)w;
	ui_close(font_win);
}

static void font_gone(UiWindow *uw)
{
	(void)uw;
	font_win = NULL;
	if (sample_font)
		font_close(sample_font);
	sample_font = NULL;
}

/* typing a name: the list goes to the first family it starts */
static void name_typed(Widget *w)
{
	size_t n = strlen(w->text);
	for (int i = 0; n && i < nfamilies; i++)
		if (!strncasecmp(families[i], w->text, n)) {
			fo_family->value = i;
			ui_list_show(fo_family, i);
			sample_update();
			ui_redraw(font_win);
			return;
		}
}

void font_dialog(UiWindow *owner, const char *family, int bold, int italic, int size,
                 void (*chosen)(const char *family, int bold, int italic, int size))
{
	if (font_win) {
		XRaiseWindow(ui_display(), font_win->xwin);
		return;
	}
	list_families();
	font_chosen = chosen;
	font_size_was = size;
	int W = 430, H = 300;
	font_win = ui_window(_("Font"), W, H, 1);
	if (!font_win)
		return;
	font_win->on_destroy = font_gone;
	ui_add(font_win, UI_LABEL, 10, 10, 180, 16, _("Font:"));
	fo_name = ui_add(font_win, UI_EDIT, 10, 28, 180, 21, family);
	fo_name->on_change = name_typed;
	fo_family = ui_add(font_win, UI_LIST, 10, 52, 180, 120, "");
	fo_family->view = UI_VIEW_PLAIN;
	ui_set_items(fo_family, (const char *const *)families, nfamilies);
	fo_family->on_change = font_list_changed;
	for (int i = 0; i < nfamilies; i++)
		if (!strcasecmp(families[i], family))
			fo_family->value = i;
	ui_add(font_win, UI_LABEL, 200, 10, 120, 16, _("Font style:"));
	fo_style = ui_add(font_win, UI_LIST, 200, 28, 120, 144, "");
	fo_style->view = UI_VIEW_PLAIN;
	const char *styles[] = {_("Regular"), _("Italic"), _("Bold"), _("Bold Italic")};
	ui_set_items(fo_style, styles, 4);
	fo_style->value = (bold ? 2 : 0) | (italic ? 1 : 0);
	fo_style->on_change = font_list_changed;
	ui_add(font_win, UI_LABEL, 330, 10, 60, 16, _("Size:"));
	fo_size = ui_add(font_win, UI_LIST, 330, 28, 60, 144, "");
	fo_size->view = UI_VIEW_PLAIN;
	char sz[NSIZES][8];
	const char *szp[NSIZES];
	for (int i = 0; i < NSIZES; i++) {
		snprintf(sz[i], sizeof sz[i], "%d", sizes[i]);
		szp[i] = sz[i];
		if (sizes[i] == size)
			fo_size->value = i;
	}
	ui_set_items(fo_size, szp, NSIZES);
	fo_size->on_change = font_list_changed;
	ui_add(font_win, UI_GROUP, 200, 182, 220, 74, _("Sample"));
	fo_sample = ui_add(font_win, UI_CUSTOM, 210, 200, 200, 46, "");
	fo_sample->draw = draw_sample;
	Widget *ok = ui_add(font_win, UI_BUTTON, W - 10 - 75 - 6 - 75, H - 33, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = font_ok;
	Widget *c = ui_add(font_win, UI_BUTTON, W - 10 - 75, H - 33, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = font_cancel;
	if (fo_family->value >= 0)
		ui_list_show(fo_family, fo_family->value);
	if (fo_size->value >= 0)
		ui_list_show(fo_size, fo_size->value);
	sample_update();
	if (owner)
		XSetTransientForHint(ui_display(), font_win->xwin, owner->xwin);
	ui_show(font_win);
}

/* (a window closing: its dialogs go with it) */
void dialogs_forget(View *v)
{
	if (find_win && find_view == v)
		ui_close(find_win);
	if (goto_win && goto_view == v)
		ui_close(goto_win);
}
