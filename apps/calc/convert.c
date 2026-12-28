/* Calculator's Unit Conversion (View > Unit Conversion..., Ctrl+U), a small window beside the calculator as the Statistics Box is: what
 * kind of measure, a number and its unit, and what it is in another, worked out as it's typed. It starts with the number the
 * calculator shows; the result can be copied, or taken back to go on with. The units chosen last are remembered. */
#define _GNU_SOURCE
#include "calc.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "monitors.h"
#include "ui.h"
#include "units.h"
#include "util.h"

#include <langinfo.h>
#include <limits.h>
#include <math.h>

static UiWindow *win;
static Widget *kind_c, *from_e, *from_c, *to_e, *to_c, *use_b, *copy_b;
static int kind, from, to;
static long double result;
static const ConvertHost *host;

static const char *name_of(const char *s)   /* (a unit's, or a kind's) */
{
	return !strcmp(s, "Time") ? C_("units", "Time") : !strcmp(s, "Power") ? C_("units", "Power") : !strcmp(s, "Volume") ? C_("units", "Volume") :
	       !strcmp(s, "Bars") ? C_("units", "Bars") : _(s);
}

/* a number as the user writes them (no thousands parted: it can be typed, or pasted elsewhere) */
static void localized(long double v, char *out, size_t n)
{
	char t[64];
	unit_show(v, t, sizeof t);
	char *dot = strchr(t, '.');
	if (dot)
		setf(out, n, "%.*s%s%s", (int)(dot - t), t, i18n_radix(), dot + 1);
	else
		setf(out, n, "%s", t);
}

static void work_out(void)
{
	const UnitKind *k = &unit_kinds[kind];
	long double v;
	char t[80] = "";
	result = NAN;
	if (unit_parse(from_e->text, i18n_radix(), i18n_thousands(), &v) == 0) {
		result = unit_convert(&k->units[from], &k->units[to], v);
		localized(result, t, sizeof t);
	}
	ui_set_text(to_e, t);
	use_b->disabled = copy_b->disabled = !*t;
	ui_redraw(win);
}

/* ---------- what's remembered: calc.conf's [conversion] ---------- */

static int unit_by_id(const UnitKind *k, const char *id, int fallback)
{
	for (int i = 0; i < k->n; i++)
		if (!strcmp(k->units[i].id, id))
			return i;
	return fallback;
}

static void key_of_kind(char *out, size_t n, const char *which)
{
	setf(out, n, "%s_%s", unit_kinds[kind].id, which);
}

static void units_recall(const Config *c)   /* (this kind's two; at first metric and the other, by what the user's country uses) */
{
	const UnitKind *k = &unit_kinds[kind];
	const char *m = nl_langinfo(_NL_MEASUREMENT_MEASUREMENT);   /* (1 metric, 2 inches) */
	int inches = m && *m == 2;
	char key[40];
	key_of_kind(key, sizeof key, "from");
	from = unit_by_id(k, config_get(c, "conversion", key, ""), inches ? k->imperial : k->metric);
	key_of_kind(key, sizeof key, "to");
	to = unit_by_id(k, config_get(c, "conversion", key, ""), inches ? k->metric : k->imperial);
}

static void remember(void)
{
	const UnitKind *k = &unit_kinds[kind];
	char path[PATH_MAX], key[40];
	config_path(path, sizeof path, "calc.conf");
	Config *c = config_load(path);
	config_set(c, "conversion", "kind", k->id);
	key_of_kind(key, sizeof key, "from");
	config_set(c, "conversion", key, k->units[from].id);
	key_of_kind(key, sizeof key, "to");
	config_set(c, "conversion", key, k->units[to].id);
	config_save(c, path);
	config_free(c);
}

/* ---------- the window ---------- */

static void show_kind(void)
{
	const UnitKind *k = &unit_kinds[kind];
	const char *names[32];
	int n = imin(k->n, LEN(names));
	for (int i = 0; i < n; i++)
		names[i] = name_of(k->units[i].name);
	ui_set_items(from_c, names, n);
	ui_set_items(to_c, names, n);
	kind_c->value = kind, from_c->value = from, to_c->value = to;
	work_out();
}

static void kind_chosen(Widget *w)
{
	if (w->value < 0 || w->value == kind)
		return;
	kind = w->value;
	char path[PATH_MAX];
	config_path(path, sizeof path, "calc.conf");
	Config *c = config_load(path);
	units_recall(c);
	config_free(c);
	remember();
	show_kind();
}

static void unit_chosen(Widget *w)
{
	if (w->value < 0)
		return;
	*(w == from_c ? &from : &to) = w->value;
	remember();
	work_out();
}

static void typed(Widget *w)
{
	(void)w;
	work_out();
}

static void swap(Widget *w)
{
	(void)w;
	int t = from;
	from = to, to = t;
	from_c->value = from, to_c->value = to;
	remember();
	work_out();
}

static void copy(Widget *w)
{
	(void)w;
	clip_set_text(to_e->text);
}

static void use(Widget *w)   /* (as it's shown: the digits past those are only rounding) */
{
	(void)w;
	char t[64];
	unit_show(result, t, sizeof t);
	if (*t)
		host->use(strtold(t, NULL));
}

static void gone(UiWindow *uw)
{
	(void)uw;
	win = NULL;
}

static int button_w(const char *t)
{
	return imax(75, ui_text_w(t, 0) + 20);
}

/* under the calculator, or beside or over it, where there's room: the number's taken from it, and given back */
static void beside(Window calculator)
{
	enum { BORDER = 8, CAPTION = 30 };   /* (the frames': about) */
	Window r;
	int x, y, bx, by;
	unsigned w, h, border, depth;
	if (!XGetGeometry(ui_display(), calculator, &r, &bx, &by, &w, &h, &border, &depth) || !XTranslateCoordinates(ui_display(), calculator, r, 0, 0, &x, &y, &r))
		return;
	const MonRect m = mon_free(ui_display(), x + (int)w / 2, y + (int)h / 2);
	const int pw = dpx(win->w), ph = dpx(win->h), b = dpx(BORDER), cap = dpx(CAPTION);
	const int in_x = clampi(x - (pw - (int)w) / 2, m.x + b, imax(m.x + b, m.x + m.w - pw - b));
	const struct { int x, y; } at[] = {{in_x, y + (int)h + cap}, {x + (int)w + 2 * b, y}, {x - pw - 2 * b, y}, {in_x, y - cap - ph}};   /* (its inside's) */
	for (int i = 0; i < LEN(at); i++)
		if (at[i].x >= m.x + b && at[i].y >= m.y + cap && at[i].x + pw + b <= m.x + m.w && at[i].y + ph + b <= m.y + m.h) {
			XSizeHints hints = {.flags = USPosition | PPosition | PMinSize | PMaxSize, .x = at[i].x, .y = at[i].y,
			                    .min_width = win->w, .min_height = win->h, .max_width = win->w, .max_height = win->h};
			ui_set_size_hints(win, &hints);
			XMoveWindow(ui_display(), win->xwin, at[i].x, at[i].y);
			return;
		}
}

void convert_open(const ConvertHost *h, Window calculator)
{
	if (win) {
		ui_to_front(win);
		return;
	}
	host = h;
	const char *lk = _("Category:"), *lf = C_("units", "From:"), *lt = C_("units", "To:"), *sw = _("Swap"), *cp = _("Copy"), *us = _("Use in Calculator");
	int lw = imax(imax(ui_text_w(lk, 0), ui_text_w(lf, 0)), ui_text_w(lt, 0)) + 10, bw[3] = {button_w(sw), button_w(cp), button_w(us)};
	const int num_w = 150;
	int unit_w = 0;   /* (as wide as the longest name of all: it stays so from one kind to another) */
	for (int i = 0; i < unit_nkinds; i++)
		for (int j = 0; j < unit_kinds[i].n; j++)
			unit_w = imax(unit_w, ui_text_w(name_of(unit_kinds[i].units[j].name), 0) + 28);
	int w = imax(10 + lw + num_w + 6 + unit_w + 10, 10 + bw[0] + 6 + bw[1] + 6 + bw[2] + 10);
	unit_w = w - 10 - lw - num_w - 6 - 10;
	win = ui_window(_("Unit Conversion"), w, 146, 1);
	if (!win)
		return;
	win->on_destroy = gone;
	ui_window_icon_named(win, "accessories-calculator");
	int x = 10 + lw;
	ui_add(win, UI_LABEL, 10, 15, lw, 16, lk);
	kind_c = ui_add(win, UI_COMBO, x, 12, w - 10 - x, 21, "");
	ui_add(win, UI_LABEL, 10, 48, lw, 16, lf);
	from_e = ui_add(win, UI_EDIT, x, 45, num_w, 21, "");
	from_c = ui_add(win, UI_COMBO, x + num_w + 6, 45, unit_w, 21, "");
	ui_add(win, UI_LABEL, 10, 77, lw, 16, lt);
	to_e = ui_add(win, UI_EDIT, x, 74, num_w, 21, "");
	to_e->read_only = 1;
	to_c = ui_add(win, UI_COMBO, x + num_w + 6, 74, unit_w, 21, "");
	int bx = w - 10 - bw[0] - bw[1] - bw[2] - 12;
	Widget *swap_b = ui_add(win, UI_BUTTON, bx, 111, bw[0], 23, sw);
	copy_b = ui_add(win, UI_BUTTON, bx += bw[0] + 6, 111, bw[1], 23, cp);
	use_b = ui_add(win, UI_BUTTON, bx + bw[1] + 6, 111, bw[2], 23, us);
	kind_c->on_change = kind_chosen, from_c->on_change = to_c->on_change = unit_chosen;
	from_e->on_change = typed, swap_b->on_change = swap, copy_b->on_change = copy, use_b->on_change = use;

	const char *names[32];
	for (int i = 0; i < unit_nkinds; i++)
		names[i] = name_of(unit_kinds[i].name);
	ui_set_items(kind_c, names, unit_nkinds);
	char path[PATH_MAX], t[80];
	config_path(path, sizeof path, "calc.conf");
	Config *c = config_load(path);
	const char *last = config_get(c, "conversion", "kind", "");
	kind = 0;
	for (int i = 0; i < unit_nkinds; i++)
		if (!strcmp(unit_kinds[i].id, last))
			kind = i;
	units_recall(c);
	config_free(c);
	long double v = host->shown();
	localized(v == 0 ? 1 : v, t, sizeof t);
	ui_set_text(from_e, t);
	show_kind();
	win->focus = from_e;
	ui_edit_select(from_e, 0, (int)strlen(from_e->text));
	beside(calculator);
	ui_show(win);
}
