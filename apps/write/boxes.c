/* Write's boxes: Font, Paragraph, Insert Table, Link, Find and Replace, Page Setup, Styles, Symbol, Word Count. */
#include "../../common/fontpref.h"
#include "../../common/i18n.h"
#include "../works/print.h"
#include "write.h"
#include "util.h"
#include "../works/box.h"

#include <ctype.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

static double len_unit(void) { return works_inches() ? 1440 : 566.929; }   /* (twips) */

const char *const font_sizes[15] = {"8", "9", "10", "11", "12", "14", "16", "18", "20", "22", "24", "28", "36", "48", "72"};

/* ---------- the font ---------- */

static UiSheet *fbox;
static Widget *fam_li, *size_li, *size_e, *flag_c[8], *col_b, *back_b, *sample;
static char **families;
static int nfamilies, filling;
static Look now;
static unsigned touched, flags_touched;
static const unsigned flag_of[8] = {L_BOLD, L_ITALIC, L_UNDER, L_STRIKE, L_SUP, L_SUB, L_CAPS, L_SMALL};

static void f_touch(unsigned what)
{
	if (filling)
		return;
	touched |= what;
	ui_sheet_changed(fbox);
	ui_damage(sample);
}

static void family_chosen(Widget *w) { if (w->value >= 0) look_font(&now, families[w->value]), f_touch(CH_FONT); }
static void size_typed(Widget *w)
{
	double v = num(w->text);
	if (v >= 1 && v <= 500)
		now.size = (uint16_t)(v * 2 + 0.5), f_touch(CH_SIZE);
}
static void size_chosen(Widget *w)
{
	if (w->value >= 0)
		ui_set_text(size_e, w->items[w->value]), size_typed(size_e);
}
static void flag_chosen(Widget *w)
{
	for (int i = 0; i < 8; i++)
		if (flag_c[i] == w) {
			now.flags = (uint16_t)(w->value ? now.flags | flag_of[i] : now.flags & ~flag_of[i]), flags_touched |= flag_of[i];
			if (w->value && (flag_of[i] == L_SUP || flag_of[i] == L_SUB)) {
				int o = flag_of[i] == L_SUP ? 5 : 4;
				flag_c[o]->value = 0, now.flags = (uint16_t)(now.flags & ~flag_of[o]), flags_touched |= flag_of[o];
				ui_damage(flag_c[o]);
			}
		}
	f_touch(0);
}
static void color_chosen(int c) { now.color = c < 0 ? AUTO_COLOR : (uint32_t)c, f_touch(CH_COLOR), ui_damage(col_b); }
static void back_chosen(int c) { now.back = c < 0 ? AUTO_COLOR : (uint32_t)c, f_touch(CH_BACK), ui_damage(back_b); }

static void swatch_draw(Widget *w, Surface *s)
{
	uint32_t c = w == col_b ? now.color : now.back;
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_RAISED);
	fill(s->pm, w->x + 5, w->y + 5, w->w - 22, w->h - 10, c == AUTO_COLOR ? w == col_b ? C_TEXT : C_WINDOW : rgb(c));
	for (int j = 0; j < 3; j++)
		fill(s->pm, w->x + w->w - 13 + j, w->y + w->h / 2 - 1 + j, 5 - 2 * j, 1, C_TEXT);
}
static int swatch_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1)
		palette_open(w->win, w->x, w->y + w->h, w == col_b ? _("Automatic") : _("None"), w == col_b ? now.color == AUTO_COLOR ? -1 : (int)now.color : now.back == AUTO_COLOR ? -1 : (int)now.back, w == col_b ? color_chosen : back_chosen);
	return 1;
}

static void sample_draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	Face *f;
	double size, rise;
	char up[128];
	const char *t = _("AaBbYyZz 123");
	look_face(&now, &f, &size, &rise);
	double k = 96.0 / 72, tw = look_width(&now, t, (int)strlen(t)) * k, th = face_height(f, size) * k;
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	double x = w->x + (w->w - tw) / 2, y = w->y + (w->h - th) / 2;
	x = x < w->x + 6 ? w->x + 6 : x;
	if (now.back != AUTO_COLOR)
		fill(s->pm, (int)x, (int)y, (int)tw, (int)th, rgb(now.back));
	Paper *p = paper_screen(s, x, y, k);
	RGB c = now.color == AUTO_COLOR ? (RGB){0, 0, 0} : rgb(now.color);
	int n = look_text(&now, t, (int)strlen(t), up, sizeof up);
	double base = face_ascent(f, size);
	paper_text(p, f, size, 0, base - rise, c, n < 0 ? t : up, n < 0 ? (int)strlen(t) : n);
	if (now.flags & L_UNDER)
		paper_fill(p, 0, base - rise + now.size / 20.0, tw / k, now.size / 32.0, c);
	if (now.flags & L_STRIKE)
		paper_fill(p, 0, base - rise - now.size * 0.135, tw / k, now.size / 32.0, c);
	paper_free(p);
	draw_unclip(s);
}

static void font_apply(UiWindow *u)
{
	(void)u;
	if (!touched && !flags_touched)
		return;
	change_look((Change){.set = now.flags & flags_touched, .clear = flags_touched & ~now.flags, .what = touched, .l = now}, _("Font"));
	touched = flags_touched = 0;
}
static void font_gone(UiWindow *u) { (void)u, fbox = NULL; }
static void font_over(UiWindow *u, Surface *s) { palette_draw(u, s); }

void font_box(void)
{
	const char *const tab[] = {_("Font")}, *const flag[8] = {_("Bold"), _("Italic"), _("Underline"), _("Strikethrough"), _("Superscript"), _("Subscript"), _("Capitals"), _("Small capitals")};
	int x, y, w, h;
	char t[32];
	if (fbox) {
		XRaiseWindow(ui_display(), fbox->win->xwin);
		return;
	}
	if (!(fbox = ui_sheet(_("Font"), tab, 1, 430, 420, font_apply)))
		return;
	UiWindow *u = fbox->win;
	u->on_destroy = font_gone, u->on_overlay = font_over;
	ui_window_icon_named(u, "preferences-desktop-font");
	now = *pen_look(), touched = flags_touched = 0, filling = 1;
	if (!nfamilies)
		nfamilies = fontpref_families(&families);
	ui_sheet_page_rect(fbox, &x, &y, &w, &h);
	ui_add(u, UI_LABEL, x, y, 214, 16, _("Font:"));
	fam_li = ui_add(u, UI_LIST, x, y + 18, 214, 150, "");
	fam_li->view = UI_VIEW_PLAIN, ui_set_items(fam_li, (const char *const *)families, nfamilies), fam_li->value = -1;
	for (int i = 0; i < nfamilies; i++)
		if (!strcmp(families[i], now.font))
			fam_li->value = i;
	fam_li->on_change = family_chosen;
	ui_add(u, UI_LABEL, x + 224, y, 64, 16, _("Size:"));
	snprintf(t, sizeof t, "%g", now.size / 2.0);
	size_e = ui_add(u, UI_EDIT, x + 224, y + 18, 64, 21, t);
	size_li = ui_add(u, UI_LIST, x + 224, y + 41, 64, 127, "");
	size_li->view = UI_VIEW_PLAIN, ui_set_items(size_li, font_sizes, 15), size_li->value = -1;
	for (int i = 0; i < 15; i++)
		if (!strcmp(font_sizes[i], t))
			size_li->value = i;
	size_li->on_change = size_chosen, size_e->on_change = size_typed;
	for (int i = 0; i < 8; i++) {
		flag_c[i] = ui_add(u, UI_CHECK, x + 298, y + 18 + i * 19, w - 298, 18, flag[i]);
		flag_c[i]->value = (now.flags & flag_of[i]) != 0, flag_c[i]->on_change = flag_chosen;
	}
	const char *const lab[] = {_("Color:"), _("Highlight:")};
	int lw = widest(lab, 2) + 8;
	ui_add(u, UI_LABEL, x, y + 184, lw, 16, lab[0]), ui_add(u, UI_LABEL, x + lw + 80, y + 184, lw, 16, lab[1]);
	col_b = ui_add(u, UI_CUSTOM, x + lw, y + 180, 56, 23, ""), back_b = ui_add(u, UI_CUSTOM, x + 2 * lw + 80, y + 180, 56, 23, "");
	col_b->draw = back_b->draw = swatch_draw, col_b->event = back_b->event = swatch_event;
	sample = ui_add(u, UI_CUSTOM, x, y + 214, w, h - 214, "");
	sample->draw = sample_draw;
	ui_show(u);
	ui_list_show(fam_li, fam_li->value < 0 ? 0 : fam_li->value);
	filling = 0;
}

/* ---------- the paragraph ---------- */

static UiSheet *pbox;
static Widget *al_c, *dir_c, *ind_e[3], *first_c, *sp_e[2], *line_c, *line_e, *keep_c[4], *tab_li, *tab_e, *tab_k, *tab_d;
static unsigned ptouched;
enum { PA = 1, PD = 2, PL = 4, PR = 8, PF = 16, PB = 32, PE = 64, PS = 128, PT = 256, PK = 512 };   /* (PK: the first of the four of Lines and Pages) */
static Set pset;

static void p_touch(unsigned w)
{
	if (filling)
		return;
	ptouched |= w;
	ui_sheet_changed(pbox);
}

static void para_changed(Widget *w)
{
	unsigned t = 0;
	for (int i = 0; i < 4; i++)
		t = w == keep_c[i] ? (unsigned)PK << i : t;
	t = t ? t : w == al_c ? PA : w == dir_c ? PD : w == ind_e[0] ? PL : w == ind_e[1] ? PR : w == ind_e[2] || w == first_c ? PF : w == sp_e[0] ? PB : w == sp_e[1] ? PE : PS;
	if (w == first_c)
		ind_e[2]->disabled = !first_c->value, ui_damage(ind_e[2]);
	if (w == line_c && !filling)
		line_e->disabled = line_c->value < 3, ui_set_text(line_e, line_c->value == 3 ? "1" : line_c->value > 3 ? "12" : ""), ui_damage(line_e);
	p_touch(t);
}

static void para_put_in(Set *s, const void *arg)
{
	const Set *n = arg;
	if (ptouched & PA) s->align = n->align;
	if (ptouched & PD) s->rtl = n->rtl;
	if (ptouched & PL) s->left = n->left;
	if (ptouched & PR) s->right = n->right;
	if (ptouched & PF) s->first = n->first;
	if (ptouched & PB) s->before = n->before;
	if (ptouched & PE) s->after = n->after;
	if (ptouched & PS) s->line = n->line, s->spacing = n->spacing;
	if (ptouched & PK) s->keep = n->keep;
	if (ptouched & PK << 1) s->whole = n->whole;
	if (ptouched & PK << 2) s->breaks = n->breaks;
	if (ptouched & PK << 3) s->tight = n->tight;
	if (ptouched & PT) s->ntab = n->ntab, memcpy(s->tab, n->tab, sizeof s->tab);
}

static void para_apply(UiWindow *u)
{
	(void)u;
	double k = len_unit(), v;
	pset.align = (uint8_t)(al_c->value < 0 ? 0 : al_c->value), pset.rtl = dir_c->value == 1;
	v = num(ind_e[0]->text) * k, pset.left = (int32_t)(v < -1440 ? -1440 : v > 14400 ? 14400 : v + 0.5);
	v = num(ind_e[1]->text) * k, pset.right = (int32_t)(v < -1440 ? -1440 : v > 14400 ? 14400 : v + 0.5);
	v = num(ind_e[2]->text) * k, v = v < 0 ? -v : v > 14400 ? 14400 : v;
	pset.first = first_c->value == 0 ? 0 : first_c->value == 1 ? (int32_t)(v + 0.5) : -(int32_t)(v + 0.5);
	for (int i = 0; i < 2; i++)
		v = num(sp_e[i]->text) * 20, *(i ? &pset.after : &pset.before) = (int32_t)(v < 0 ? 0 : v > 31680 ? 31680 : v + 0.5);
	v = num(line_e->text);
	switch (line_c->value) {
	case 1: pset.line = 360, pset.spacing = SP_TIMES; break;
	case 2: pset.line = 480, pset.spacing = SP_TIMES; break;
	case 3: pset.line = (int32_t)((v < 0.1 ? 1 : v > 20 ? 20 : v) * 240 + 0.5), pset.spacing = SP_TIMES; break;
	case 4: case 5: pset.line = (int32_t)((v < 1 ? 12 : v > 1000 ? 1000 : v) * 20 + 0.5), pset.spacing = line_c->value == 4 ? SP_EXACT : SP_LEAST; break;
	default: pset.line = 240, pset.spacing = SP_TIMES; break;
	}
	pset.keep = keep_c[0]->value != 0, pset.whole = keep_c[1]->value != 0, pset.breaks = keep_c[2]->value != 0, pset.tight = keep_c[3]->value != 0;
	if (ptouched)
		change_set(para_put_in, &pset, _("Paragraph"));
	ptouched = 0;
}
static void para_gone(UiWindow *u) { (void)u, pbox = NULL; }

static void tabs_show(void)
{
	static char t[MAX_TABS][64];
	const char *it[MAX_TABS];
	const char *const kind[] = {_("Left"), _("Center"), _("Right"), _("Decimal")};
	char n[24];
	for (int i = 0; i < pset.ntab; i++)
		say(n, sizeof n, pset.tab[i].at / len_unit()), snprintf(t[i], sizeof t[i], "%s - %s%s", n, kind[pset.tab[i].kind & 3], pset.tab[i].dots ? " ....." : ""), it[i] = t[i];
	ui_set_items(tab_li, it, pset.ntab), tab_li->value = -1, ui_damage(tab_li);
}

static void tab_add(Widget *w)
{
	(void)w;
	int32_t at = (int32_t)(num(tab_e->text) * len_unit() + 0.5);
	int n = 0;
	if (at <= 0 || at > 31000)
		return;
	while (n < pset.ntab && pset.tab[n].at < at)
		n++;
	if (n < pset.ntab && abs(pset.tab[n].at - at) < 3)
		;
	else if (pset.ntab < MAX_TABS)
		memmove(&pset.tab[n + 1], &pset.tab[n], (size_t)(pset.ntab++ - n) * sizeof *pset.tab);
	else
		return;
	pset.tab[n] = (TabStop){at, (uint8_t)(tab_k->value < 0 ? 0 : tab_k->value), tab_d->value != 0};
	tabs_show(), ui_set_text(tab_e, ""), p_touch(PT);
}
static void tab_out(Widget *w)
{
	(void)w;
	int i = tab_li->value;
	if (i < 0 || i >= pset.ntab)
		return;
	memmove(&pset.tab[i], &pset.tab[i + 1], (size_t)(--pset.ntab - i) * sizeof *pset.tab);
	tabs_show(), p_touch(PT);
}

void para_box(void)
{
	const char *const tabs[] = {_("Indents and Spacing"), _("Tabs"), _("Lines and Pages")};
	int x, y, w, h;
	char t[32];
	if (pbox) {
		XRaiseWindow(ui_display(), pbox->win->xwin);
		return;
	}
	if (!(pbox = ui_sheet(_("Paragraph"), tabs, 3, 420, 350, para_apply)))
		return;
	UiWindow *u = pbox->win;
	u->on_destroy = para_gone, filling = 1, ptouched = 0;
	ui_window_icon_named(u, "deskpad-write");
	pset = *set_of(caret.p);
	ui_sheet_page_rect(pbox, &x, &y, &w, &h);
#define ON(n, q) ui_on_page((q), pbox->tabs, n)
	const char *un = works_inches() ? _("in") : _("cm"), *const al[] = {_("At the start"), _("Center"), _("At the end"), _("Justified")}, *const dir[] = {_("Left to right"), _("Right to left")};
	const char *const lab[] = {_("Alignment:"), _("Direction:"), _("Before text:"), _("After text:"), _("First line:"), _("Above:"), _("Below:"), _("Between lines:")};
	int lw = widest(lab, 8) + 10;
	ON(0, ui_add(u, UI_LABEL, x, y + 4, lw, 16, lab[0])), ON(0, ui_add(u, UI_LABEL, x, y + 32, lw, 16, lab[1]));
	ON(0, al_c = ui_add(u, UI_COMBO, x + lw, y, 150, 21, "")), ON(0, dir_c = ui_add(u, UI_COMBO, x + lw, y + 28, 150, 21, ""));
	ui_set_items(al_c, al, 4), al_c->value = pset.align, ui_set_items(dir_c, dir, 2), dir_c->value = pset.rtl;
	double v[3] = {pset.left / len_unit(), pset.right / len_unit(), abs(pset.first) / len_unit()};
	for (int i = 0; i < 3; i++) {
		int yy = y + 64 + i * 27, ex = x + lw + (i == 2 ? 126 : 0);
		say(t, sizeof t, v[i]);
		ON(0, ui_add(u, UI_LABEL, x, yy + 3, lw, 16, lab[2 + i]));
		ON(0, ind_e[i] = ui_add(u, UI_EDIT, ex, yy, 54, 21, t)), ON(0, ui_add(u, UI_LABEL, ex + 60, yy + 3, 30, 16, un));
	}
	const char *const fi[] = {_("None"), _("Indented"), _("Hanging")};
	ON(0, first_c = ui_add(u, UI_COMBO, x + lw, y + 118, 120, 21, "")), ui_set_items(first_c, fi, 3), first_c->value = pset.first > 0 ? 1 : pset.first < 0 ? 2 : 0;
	ind_e[2]->disabled = !first_c->value;
	for (int i = 0; i < 2; i++) {
		int yy = y + 154 + i * 27;
		say(t, sizeof t, (i ? pset.after : pset.before) / 20.0);
		ON(0, ui_add(u, UI_LABEL, x, yy + 3, lw, 16, lab[5 + i]));
		ON(0, sp_e[i] = ui_add(u, UI_EDIT, x + lw, yy, 54, 21, t)), ON(0, ui_add(u, UI_LABEL, x + lw + 60, yy + 3, 30, 16, _("pt")));
	}
	const char *const li[] = {_("Single"), _("One and a half"), _("Double"), _("Multiple"), _("Exactly"), _("At least")};
	ON(0, ui_add(u, UI_LABEL, x, y + 211, lw, 16, lab[7]));
	ON(0, line_c = ui_add(u, UI_COMBO, x + lw, y + 208, 120, 21, "")), ui_set_items(line_c, li, 6);
	line_c->value = pset.spacing == SP_EXACT ? 4 : pset.spacing == SP_LEAST ? 5 : pset.line == 240 ? 0 : pset.line == 360 ? 1 : pset.line == 480 ? 2 : 3;
	*t = 0;
	if (line_c->value >= 3)
		say(t, sizeof t, pset.spacing == SP_TIMES ? pset.line / 240.0 : pset.line / 20.0);
	ON(0, line_e = ui_add(u, UI_EDIT, x + lw + 126, y + 208, 54, 21, t)), line_e->disabled = line_c->value < 3;
	/* the stops */
	const char *const kind[] = {_("Left"), _("Center"), _("Right"), _("Decimal")};
	ON(1, ui_add(u, UI_LABEL, x, y + 4, 60, 16, _("At:"))), ON(1, tab_e = ui_add(u, UI_EDIT, x + 62, y, 60, 21, "")), ON(1, ui_add(u, UI_LABEL, x + 128, y + 4, 30, 16, un));
	ON(1, ui_add(u, UI_LABEL, x, y + 32, 60, 16, _("Kind:"))), ON(1, tab_k = ui_add(u, UI_COMBO, x + 62, y + 28, 120, 21, "")), ui_set_items(tab_k, kind, 4), tab_k->value = 0;
	ON(1, tab_d = ui_add(u, UI_CHECK, x + 62, y + 54, w - 62, 18, _("Dots up to it")));
	const char *const bt[] = {_("Add"), _("Remove")};
	int bw = widest(bt, 2) + 24;
	bw = bw < 75 ? 75 : bw;
	Widget *b;
	ON(1, b = ui_add(u, UI_BUTTON, x + w - bw, y - 1, bw, 23, bt[0])), b->on_change = tab_add;
	ON(1, b = ui_add(u, UI_BUTTON, x + w - bw, y + 82, bw, 23, bt[1])), b->on_change = tab_out;
	ON(1, tab_li = ui_add(u, UI_LIST, x, y + 82, w - bw - 8, h - 82, "")), tab_li->view = UI_VIEW_PLAIN;
	tabs_show();
	const char *const kp[] = {_("Keep on the same page as the next paragraph"), _("Keep all its lines on one page"), _("Begin on a new page"), _("No room between paragraphs of the same style")};
	const int kv[] = {pset.keep, pset.whole, pset.breaks, pset.tight};
	for (int i = 0; i < 4; i++)
		ON(2, keep_c[i] = ui_add(u, UI_CHECK, x, y + i * 24, w, 18, kp[i])), keep_c[i]->value = kv[i], keep_c[i]->on_change = para_changed;
#undef ON
	Widget *all[] = {al_c, dir_c, ind_e[0], ind_e[1], ind_e[2], first_c, sp_e[0], sp_e[1], line_c, line_e};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		all[i]->on_change = para_changed;
	ui_show(u);
	filling = 0;
}

/* ---------- small ones ---------- */

static Widget *a_e, *b_e, *c_c;
static void table_ok(Widget *w)
{
	int r = atoi(a_e->text), c = atoi(b_e->text), head = c_c->value;
	ui_close(w->win);
	if (r < 1 || c < 1)
		return;
	table_insert(r > 500 ? 500 : r, c > 30 ? 30 : c);
	if (head && in_table())
		table_look(T_HEAD, 1);
}

void table_box(void)
{
	const char *const lab[] = {_("Rows:"), _("Columns:")}, *hd = _("The first row again on every page");
	int lw = widest(lab, 2) + 10, w = lw + 80 + 24;
	w = ui_text_w(hd, 0) + 48 > w ? ui_text_w(hd, 0) + 48 : w;
	w = w < 200 ? 200 : w;
	if (!table_fits() || !small_open(win, _("Insert Table"), w, 134))
		return;
	ui_add(small, UI_LABEL, 12, 15, lw, 16, lab[0]), a_e = ui_add(small, UI_EDIT, 12 + lw, 12, 54, 21, "3");
	ui_add(small, UI_LABEL, 12, 42, lw, 16, lab[1]), b_e = ui_add(small, UI_EDIT, 12 + lw, 39, 54, 21, "3");
	c_c = ui_add(small, UI_CHECK, 12, 68, w - 24, 18, hd);
	ok_cancel(small, table_ok);
	small->focus = a_e, a_e->all_selected = 1;
	ui_show(small);
}

static uint32_t link_was;                /* (the address the box began with: 0 none) */
static void link_ok(Widget *w)
{
	char to[512], t[512];
	const int same = link_was && !strncmp(a_e->text, doc->word[link_was], sizeof a_e->text - 1);   /* (left as it was: it may be longer than the box holds) */
	setf(to, sizeof to, "%s", a_e->text), setf(t, sizeof t, "%s", b_e ? b_e->text : "");
	ui_close(w->win);
	if (*to && !same && !strstr(to, "://") && strncmp(to, "mailto:", 7) && *to != '#') {   /* (as it's said: an address, or somebody's) */
		char o[600];
		snprintf(o, sizeof o, "%s%s", strchr(to, '@') && !strchr(to, '/') ? "mailto:" : "https://", to);
		setf(to, sizeof to, "%.511s", o);
	}
	Look l = {.link = same ? link_was : *to ? doc_word(doc, to) : 0};
	if (!chosen()) {
		if (!*to)
			return;
		Look k = *pen_look();
		uint16_t was = pen();
		const char *say_ = *t ? t : to;
		k.link = l.link;
		edit_begin(doc, _("Insert Link"));
		caret = anchor = text_insert(doc, text, caret, say_, (int)strlen(say_), doc_look(doc, &k));
		edit_end(doc);
		pen_set(was), moved();
	} else
		change_look((Change){.what = CH_LINK, .l = l}, *to ? _("Insert Link") : _("Remove Link"));
}

static int link_there(Pos *a, Pos *b)   /* (the one the caret's in, whole) */
{
	const Para *p = para_at(caret.p);
	if (!p->n)
		return 0;
	int at = caret.at < p->n ? caret.at : p->n - 1, r = 0, from = 0;
	while (r < p->nrun && p->run[r].end <= at)
		from = p->run[r++].end;
	uint32_t k = r < p->nrun ? doc->look[p->run[r].look].link : 0;
	if (!k)
		return 0;
	int e = p->run[r].end, q = r;
	while (q > 0 && doc->look[p->run[q - 1].look].link == k)
		q--, from = q ? p->run[q - 1].end : 0;
	while (r + 1 < p->nrun && doc->look[p->run[r + 1].look].link == k)
		e = p->run[++r].end;
	*a = (Pos){caret.p, from}, *b = (Pos){caret.p, e};
	return (int)k;
}

void link_box(void)
{
	Pos a, b;
	const char *const lab[] = {_("Address:"), _("Text:")};
	int k = link_there(&a, &b), lw = widest(lab, 2) + 10;
	if (k && !chosen())
		anchor = a, caret = b, at_end = 0, moved();
	if (!small_open(win, k ? _("Edit Link") : _("Insert Link"), 360, chosen() ? 84 : 111))
		return;
	b_e = NULL, link_was = (uint32_t)k;
	ui_add(small, UI_LABEL, 12, 15, lw, 16, lab[0]), a_e = ui_add(small, UI_EDIT, 12 + lw, 12, 336 - lw, 21, k ? doc->word[k] : "");
	if (!chosen())
		ui_add(small, UI_LABEL, 12, 42, lw, 16, lab[1]), b_e = ui_add(small, UI_EDIT, 12 + lw, 39, 336 - lw, 21, "");
	ok_cancel(small, link_ok);
	small->focus = a_e;
	ui_show(small);
}

/* ---------- found and replaced ---------- */

static UiWindow *fwin;
static Widget *what_e, *with_e, *case_c, *word_c;
static char what_last[512], with_last[512];
static int case_last, word_last;

static void find_keep(void)
{
	if (!fwin)
		return;
	setf(what_last, sizeof what_last, "%s", what_e->text);
	if (with_e)
		setf(with_last, sizeof with_last, "%s", with_e->text);
	case_last = case_c->value, word_last = word_c->value;
}

static int letter_at(const char *t, int n, int at)
{
	int l;
	return at >= 0 && at < n && iswalnum((wint_t)utf8_get(t + at, n - at, &l));
}

/* it in a paragraph, from `at` on (back: the last before it): where, and how long it is there */
static int found_in(const Para *q, int at, int back, int *len)   /* (not in what was taken out) */
{
	const struct { const char *t; int n; } in = {rev_letters(doc, q), q->n}, *p = &in;
	int l = (int)strlen(what_last), best = -1;
	char w[600];
	if (!l || l > 500)
		return -1;
	i18n_fold(what_last, w, sizeof w);
	for (int i = back ? 0 : at; i < p->n && (!back || i < at); i = on_char(p->t, p->n, i, 0)) {
		int e = i;
		if (case_last) {
			if (p->n - i < l || memcmp(p->t + i, what_last, (size_t)l))
				continue;
			e = i + l;
		} else {   /* (as many letters as make the same, whatever their case) */
			int k = 0;
			for (; e < p->n && k <= l + 8; e = on_char(p->t, p->n, e, 0)) {
				char one[32], f[64];
				int m = on_char(p->t, p->n, e, 0) - e;
				snprintf(one, sizeof one, "%.*s", m > 24 ? 24 : m, p->t + e);
				i18n_fold(one, f, sizeof f);
				size_t fl = strlen(f);
				if (strncmp(w + k, f, fl))
					break;
				k += (int)fl;
				if (!w[k]) {
					e = on_char(p->t, p->n, e, 0);
					break;
				}
			}
			if (w[k])
				continue;
		}
		if (word_last && i > 0 && letter_at(p->t, p->n, on_char(p->t, p->n, i, 1)))
			continue;
		if (word_last && letter_at(p->t, p->n, e))
			continue;
		best = i, *len = e - i;
		if (!back)
			return best;
	}
	return best;
}

enum { MOST_TEXTS = 2000 };
static int find_show(int i, int at, int len)
{
	anchor = (Pos){i, at}, caret = (Pos){i, at + len}, at_end = 0;
	edit_closed();
	moved();
	if (fwin) {
		int x, y, h;
		caret_shown_at(&x, &y, &h), works_aside(fwin, win, x - 80, y, 80, h);
	}
	return 1;
}

/* where it's looked for: the header, or the footer; or the page, and what's written in its shapes and notes. at: the one that's typed in */
static int find_texts(int *t, int *at)
{
	int n = 1, all = text == BODY || text >= TEXTS;
	t[0] = all ? BODY : text, *at = 0;
	n += all ? other_texts(t + 1, MOST_TEXTS - 1) : 0;
	for (int i = 0; i < n; i++)
		*at = t[i] == text ? i : *at;
	return n;
}

static int find_go(int back)
{
	static int in[MOST_TEXTS];
	Pos from = back ? first() : last();
	int n = cur()->n, len, now, texts = find_texts(in, &now);
	for (int j = 0; j < texts; j++) {   /* (the rest of this one, then the others in turn; and last, this one's beginning) */
		int k0 = ((now + (back ? -j : j)) % texts + texts) % texts;
		const Text *b = &doc->text[in[k0]];
		for (int k = 0; k < b->n && texts > 1; k++) {
			int i = back ? b->n - 1 - k : k;
			if (!j && (back ? i > from.p : i < from.p))
				continue;
			const Para *p = &b->p[i];
			int at = found_in(p, !j && i == from.p ? from.at : back ? p->n + 1 : 0, back, &len);
			if (at >= 0) {
				if (in[k0] != text)
					text_go(in[k0], -1);
				return find_show(i, at, len);
			}
		}
	}
	for (int k = 0; k <= n; k++) {   /* (to the end, and round from the start) */
		int i = ((from.p + (back ? -k : k)) % n + n) % n;
		const Para *p = para_at(i);
		int at = found_in(p, k ? back ? p->n + 1 : 0 : from.at, back, &len);
		if (at >= 0) {
			return find_show(i, at, len);
		}
	}
	return 0;
}

void find_next(int back)
{
	find_keep();
	if (!*what_last)
		find_box(0);
	else if (!find_go(back))
		ui_message(_("Deskpad Write"), _("The text wasn't found."));
}

static void put_with(void)   /* (what's found, chosen, becomes the other) */
{
	Pos a = first(), b = last();
	uint16_t k = para_look_at(para_at(a.p), a.at);
	a = text_delete(doc, text, a, b);
	caret = anchor = *with_last ? text_insert(doc, text, a, with_last, (int)strlen(with_last), k) : a;
}

static int is_found(void)
{
	int len;
	Pos a = first(), b = last();
	return chosen() && a.p == b.p && found_in(para_at(a.p), a.at, 0, &len) == a.at && b.at - a.at == len;
}

static void find_click(Widget *w) { (void)w, find_next(0); }
static void replace_click(Widget *w)
{
	(void)w;
	find_keep();
	if (is_found()) {
		edit_begin(doc, _("Replace"));
		put_with();
		edit_end(doc);
		moved();
	}
	find_next(0);
}
static void replace_all(Widget *w)
{
	(void)w;
	int n = 0, len;
	char t[128];
	find_keep();
	if (!*what_last)
		return;
	static int in[MOST_TEXTS];
	int now, texts = find_texts(in, &now), was = text;
	edit_begin(doc, _("Replace All"));
	for (int k = 0; k < texts; k++) {
		text = in[k];
		for (int i = 0; i < cur()->n; i++)
			for (int at = 0; (at = found_in(para_at(i), at, 0, &len)) >= 0; n++) {
				anchor = (Pos){i, at}, caret = (Pos){i, at + len};
				put_with();
				at = caret.at;
			}
		if (text != was && k + 1 == texts)
			anchor = caret = (Pos){0, 0};
	}
	text = was;
	edit_end(doc);
	caret.p = caret.p >= cur()->n ? cur()->n - 1 : caret.p, caret.at = caret.at > para_at(caret.p)->n ? para_at(caret.p)->n : caret.at, anchor = caret;
	at_end = 0, moved();
	snprintf(t, sizeof t, P_("%d was replaced.", "%d were replaced.", n), n);
	ui_message(_("Deskpad Write"), n ? t : _("The text wasn't found."));
}
static void find_gone(UiWindow *u) { (void)u, find_keep(), fwin = NULL, what_e = with_e = case_c = word_c = NULL; }

void find_box(int rep)
{
	if (fwin)
		ui_close(fwin);
	const char *const lab[2] = {_("Find what:"), _("Replace with:")}, *const but[3] = {_("Find Next"), _("Replace"), _("Replace All")}, *const opt[2] = {_("Match case"), _("Whole word")};
	int lw = widest(lab, rep + 1), bw = widest(but, rep ? 3 : 1) + 16, w;
	bw = bw < 75 ? 75 : bw, w = 12 + lw + 8 + 220 + 12 + bw + 12;
	Pos a = first(), b = last();
	if (chosen() && a.p == b.p && b.at - a.at < 200)
		setf(what_last, sizeof what_last, "%.*s", b.at - a.at, para_at(a.p)->t + a.at);
	if (!(fwin = ui_window(rep ? _("Replace") : _("Find"), w, (rep ? 66 : 40) + 46, 1)))
		return;
	fwin->on_destroy = find_gone;
	XSetTransientForHint(ui_display(), fwin->xwin, win->xwin);
	ui_add(fwin, UI_LABEL, 12, 15, lw + 4, 16, lab[0]);
	what_e = ui_add(fwin, UI_EDIT, 20 + lw, 12, 220, 21, what_last), what_e->on_activate = find_click, what_e->all_selected = 1;
	if (rep)
		ui_add(fwin, UI_LABEL, 12, 41, lw + 4, 16, lab[1]), with_e = ui_add(fwin, UI_EDIT, 20 + lw, 38, 220, 21, with_last);
	case_c = ui_add(fwin, UI_CHECK, 20 + lw, rep ? 66 : 40, 220, 18, opt[0]), case_c->value = case_last;
	word_c = ui_add(fwin, UI_CHECK, 20 + lw, rep ? 86 : 60, 220, 18, opt[1]), word_c->value = word_last;
	void (*const run[3])(Widget *) = {find_click, replace_click, replace_all};
	for (int i = 0; i < (rep ? 3 : 1); i++) {
		Widget *q = ui_add(fwin, UI_BUTTON, w - bw - 12, 11 + i * 27, bw, 23, but[i]);
		q->on_change = run[i], q->is_default = !i;
	}
	fwin->focus = what_e;
	ui_show(fwin);
}

/* ---------- the page ---------- */

static UiSheet *gbox;
static Widget *of_c, *ev_c;
static void page_apply(UiWindow *u)
{
	(void)u;
	PageShape s;
	if (!shape_read(&s))
		return;
	edit_begin(doc, _("Page Setup"));
	edit_page(doc);
	doc->page = (Sheet){s.w, s.h, s.left, s.right, s.top, s.bottom, s.head, s.foot, s.across, of_c->value, ev_c->value};
	if (s.across != (s.w > s.h))
		doc->page.w = s.h, doc->page.h = s.w;
	edit_end(doc);
	if (is_margin(text) && margin_first(text) < 0)   /* (no page has it now) */
		text_go(BODY, -1);
	moved(), print_preview_again();
}
static void page_gone(UiWindow *u) { (void)u, gbox = NULL; }

void page_box(void)
{
	const char *const tabs[] = {_("Page")};
	int x, y, w, h;
	const Sheet *p = &doc->page;
	if (gbox) {
		XRaiseWindow(ui_display(), gbox->win->xwin);
		return;
	}
	if (!(gbox = ui_sheet(_("Page Setup"), tabs, 1, 430, 350, page_apply)))
		return;
	gbox->win->on_destroy = page_gone;
	ui_window_icon_named(gbox->win, "document-print");
	int across = p->w > p->h;
	shape_page(gbox, 0, &(PageShape){across ? p->h : p->w, across ? p->w : p->h, p->left, p->right, p->top, p->bottom, p->head, p->foot, across}, 1);
	ui_sheet_page_rect(gbox, &x, &y, &w, &h);
	of_c = ui_add(gbox->win, UI_CHECK, x, y + 214, w, 18, _("Another header and footer on the first page"));
	ev_c = ui_add(gbox->win, UI_CHECK, x, y + 234, w, 18, _("Another header and footer on the even pages"));
	of_c->value = p->other_first, of_c->on_change = NULL, ev_c->value = p->other_even, ev_c->on_change = NULL;
	ui_show(gbox->win);
	ui_sheet_changed(gbox);
}

/* ---------- words counted ---------- */

void count(const Para *p, int a, int b, long *w, long *c, long *plain)
{
	int in = 0, l;
	for (int i = a; i < b; i += l) {
		uint32_t k = utf8_get(p->t + i, b - i, &l);
		if (doc->nrev && rev_gone(doc, doc->look[para_look_at(p, i)].rev))
			continue;
		int sp = k == ' ' || k == '\t' || k == '\n' || k == 0xa0, cjk = (k >= 0x3040 && k < 0x3100) || (k >= 0x3400 && k < 0xa000);
		if (k == 0xfffc)
			continue;
		++*c, *plain += !sp;
		if (cjk)   /* (each is as good as one) */
			++*w, in = 0;
		else if (sp)
			in = 0;
		else if (!in)
			++*w, in = 1;
	}
}

void count_box(void)
{
	long w[2] = {0}, c[2] = {0}, q[2] = {0}, paras = 0, lines = 0;
	char t[900], n[8][32];
	const Text *b = &doc->text[BODY];
	lay_out(doc);
	for (int i = 0; i < b->n; i++)
		count(&b->p[i], 0, b->p[i].n, &w[0], &c[0], &q[0]), paras += b->p[i].n > 0;
	static int in[MOST_TEXTS];
	for (int k = other_texts(in, MOST_TEXTS) - 1; k >= 0; k--)   /* (and what's in its shapes and notes) */
		for (int i = 0; i < doc->text[in[k]].n; i++) {
			const Para *p = &doc->text[in[k]].p[i];
			count(p, 0, p->n, &w[0], &c[0], &q[0]), paras += p->n > 0;
		}
	for (int i = 0; i < lay.body.nspot; i++)
		lines += !lay.body.spot[i].copy;
	const Range g = range_now();
	for (int i = g.a.p; chosen() && i <= g.b.p; i++)
		if (in_range(&g, para_at(i)))
			count(para_at(i), !g.cells && i == g.a.p ? g.a.at : 0, !g.cells && i == g.b.p ? g.b.at : para_at(i)->n, &w[1], &c[1], &q[1]);
	const long v[8] = {lay.pages, w[0], c[0], q[0], paras, lines, w[1], c[1]};
	for (int i = 0; i < 8; i++)
		i18n_number(n[i], sizeof n[i], (double)v[i], 0);
	int k = snprintf(t, sizeof t, _("Pages: %s\nWords: %s\nCharacters: %s\nCharacters without spaces: %s\nParagraphs: %s\nLines: %s"), n[0], n[1], n[2], n[3], n[4], n[5]);
	if (chosen() && k < (int)sizeof t)
		snprintf(t + k, sizeof t - (size_t)k, "\n\n"), k += 2, snprintf(t + k, sizeof t - (size_t)k, _("In what's chosen: %s words, %s characters"), n[6], n[7]);
	ui_message(_("Word Count"), t);
}

/* ---------- styles ---------- */

static UiWindow *swin;
static Widget *st_li;
static int st_map[512], nst;
static void styles_fill(void)
{
	const char *it[512];
	int at = -1;
	nst = 0;
	for (int i = 0; i < doc->nstyle && nst < 512; i++)
		if (i < ST_OWN || doc->style[i].used || !strncmp(doc->style[i].id, "Own", 3))
			st_map[nst] = i, at = i == set_of(caret.p)->style ? nst : at, it[nst++] = i < ST_OWN ? _(doc->style[i].name) : doc->style[i].name;
	ui_set_items(st_li, it, nst), st_li->value = at, ui_damage(st_li);
}
static void st_apply(Widget *w) { (void)w; if (st_li->value >= 0) style_apply(st_map[st_li->value]); }
static void st_match(Widget *w) { (void)w; if (st_li->value >= 0) style_from(st_map[st_li->value]); }
static Widget *st_new;
static void st_add(Widget *w)
{
	(void)w;
	if (!*st_new->text || doc->nstyle >= 500)
		return;
	for (int i = 0; i < doc->nstyle; i++)
		if (!strcasecmp(doc->style[i].name, st_new->text) || (i < ST_OWN && !strcasecmp(_(doc->style[i].name), st_new->text))) {
			ui_message(_("Styles"), _("There's a style with that name already."));
			return;
		}
	int i = doc->nstyle;
	char id[16];
	for (int n = i, k = 0; k < doc->nstyle; k++)   /* (one no other has: a file's may have come with some of ours) */
		if (snprintf(id, sizeof id, "Own%d", n), !strcmp(doc->style[k].id, id))
			n++, k = -1;
	Style *n = doc_style(doc, st_new->text, id);
	const Style *of = &doc->style[set_of(caret.p)->style];
	n->look = of->look, n->set = of->set, n->used = 1, n->set.style = (uint16_t)i;
	style_from(i);
	style_apply(i);
	ui_set_text(st_new, ""), styles_fill();
}
static void st_gone(UiWindow *u) { (void)u, swin = NULL; }

void style_box(void)
{
	if (swin) {
		XRaiseWindow(ui_display(), swin->xwin);
		return;
	}
	const char *const bt[] = {_("Apply"), _("Match What's Chosen"), _("Close"), _("New")};
	int bw = widest(bt, 3) + 20, nw = ui_text_w(bt[3], 0) + 24, w = 12 + 190 + 10 + bw + 12;
	nw = nw < 60 ? 60 : nw;
	if (!(swin = ui_window(_("Styles"), w, 270, 1)))
		return;
	swin->on_destroy = st_gone;
	XSetTransientForHint(ui_display(), swin->xwin, win->xwin);
	st_li = ui_add(swin, UI_LIST, 12, 12, 190, 210, "");
	st_li->view = UI_VIEW_PLAIN, st_li->on_activate = st_apply;
	void (*const run[])(Widget *) = {st_apply, st_match, shut};
	for (int i = 0; i < 3; i++) {
		Widget *b = ui_add(swin, UI_BUTTON, 212, i == 2 ? 199 : 12 + i * 28, bw, 23, bt[i]);
		b->on_change = run[i], b->is_default = !i, b->is_cancel = i == 2;
	}
	st_new = ui_add(swin, UI_EDIT, 12, 234, 190, 21, "");
	st_new->hint = _("A new style's name");
	Widget *b = ui_add(swin, UI_BUTTON, 212, 233, nw, 23, bt[3]);
	b->on_change = st_add;
	styles_fill();
	ui_show(swin);
}

/* ---------- symbols ---------- */

static UiWindow *ywin;
static Widget *sym_w;
static int sym_lit = -1;
enum { CW = 26, CCOLS = 16, CROWS = 11 };
static const uint16_t syms[CCOLS * CROWS] = {
	0xa9, 0xae, 0x2122, 0xb0, 0xb1, 0xd7, 0xf7, 0x2212, 0x2260, 0x2248, 0x2264, 0x2265, 0x221e, 0x221a, 0x2211, 0x220f, 0xbc, 0xbd, 0xbe, 0x2153, 0x2154, 0xb9, 0xb2, 0xb3, 0x2070, 0x2074, 0x207f, 0x2080, 0x2081, 0x2082, 0x2083, 0x2030,
	0x20ac, 0xa3, 0xa5, 0xa2, 0x20bf, 0xa7, 0xb6, 0x2020, 0x2021, 0x2022, 0x2026, 0x2013, 0x2014, 0xaa, 0xba, 0x2116, 0x201c, 0x201d, 0x2018, 0x2019, 0xab, 0xbb, 0x201e, 0x201a, 0xbf, 0xa1, 0x2190, 0x2191, 0x2192, 0x2193, 0x2194, 0x21d2,
	0x3b1, 0x3b2, 0x3b3, 0x3b4, 0x3b5, 0x3b6, 0x3b7, 0x3b8, 0x3b9, 0x3ba, 0x3bb, 0x3bc, 0x3bd, 0x3be, 0x3c0, 0x3c1, 0x3c3, 0x3c4, 0x3c5, 0x3c6, 0x3c7, 0x3c8, 0x3c9, 0x393, 0x394, 0x398, 0x39b, 0x39e, 0x3a0, 0x3a3, 0x3a6, 0x3a9,
	0x2208, 0x2209, 0x2282, 0x2286, 0x222a, 0x2229, 0x2205, 0x2200, 0x2203, 0x2227, 0x2228, 0xac, 0x222b, 0x2202, 0x2207, 0x2261, 0x25a0, 0x25a1, 0x25b2, 0x25b3, 0x25bc, 0x25cf, 0x25cb, 0x25c6, 0x2605, 0x2606, 0x2713, 0x2717, 0x2610, 0x2611, 0x2660, 0x2665,
	0xe1, 0xe0, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe9, 0xea, 0xed, 0xf1, 0xf3, 0xf4, 0xf5, 0xf6};

static void sym_draw(Widget *w, Surface *s)
{
	BFont *f = works_font(pen_look()->font, 16, 0, 0);
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	for (int i = 0; i < CCOLS * CROWS && syms[i]; i++) {
		char t[5];
		int x = w->x + i % CCOLS * CW, y = w->y + i / CCOLS * CW, n = utf8_put(syms[i], t);
		if (i == sym_lit)
			fill(s->pm, x + 1, y + 1, CW - 1, CW - 1, C_SELECT);
		font_draw(f, s, x + (CW - font_width(f, t, n)) / 2, y + (CW - font_height(f)) / 2 + font_ascent(f), i == sym_lit ? C_SELTEXT : C_TEXT, t, n);
	}
	for (int i = 0; i <= CCOLS; i++)
		fill(s->pm, w->x + i * CW, w->y, 1, w->h, C_LIGHT);
	for (int i = 0; i <= CROWS; i++)
		fill(s->pm, w->x, w->y + i * CW, w->w, 1, C_LIGHT);
	bevel(s->pm, w->x - 2, w->y - 2, w->w + 4, w->h + 4, BEVEL_SUNKEN);
}
static int sym_event(Widget *w, XEvent *e)
{
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y, i = -1;
	if (e->type != LeaveNotify && x >= w->x && y >= w->y && x < w->x + w->w - 1 && y < w->y + w->h - 1)
		i = (y - w->y) / CW * CCOLS + (x - w->x) / CW;
	i = i >= 0 && i < CCOLS * CROWS && syms[i] ? i : -1;
	if (i != sym_lit)
		sym_lit = i, ui_damage(w);
	if (e->type == ButtonPress && e->xbutton.button == Button1 && i >= 0) {
		char t[5];
		type_text(t, utf8_put(syms[i], t));
	}
	return 1;
}
static void sym_gone(UiWindow *u) { (void)u, ywin = NULL, sym_lit = -1; }

void symbol_box(void)
{
	if (ywin) {
		XRaiseWindow(ui_display(), ywin->xwin);
		return;
	}
	if (!(ywin = ui_window(_("Symbol"), CCOLS * CW + 1 + 24, CROWS * CW + 1 + 24 + 35, 1)))
		return;
	ywin->on_destroy = sym_gone;
	XSetTransientForHint(ui_display(), ywin->xwin, win->xwin);
	sym_w = ui_add(ywin, UI_CUSTOM, 12, 12, CCOLS * CW + 1, CROWS * CW + 1, "");
	sym_w->draw = sym_draw, sym_w->event = sym_event;
	Widget *b = ui_add(ywin, UI_BUTTON, ywin->w - 87, ywin->h - 35, 75, 23, _("Close"));
	b->on_change = shut, b->is_cancel = b->is_default = 1;
	ui_show(ywin);
}

void boxes_closed(void)
{
	UiWindow *all[] = {fbox ? fbox->win : NULL, pbox ? pbox->win : NULL, gbox ? gbox->win : NULL, small, fwin, swin, ywin};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		if (all[i])
			ui_close(all[i]);
}
