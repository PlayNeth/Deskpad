/* Deskpad Sheet: spreadsheets (.ods, .xlsx, .csv). Its window: the menus, the toolbars, the formula bar and the status
 * bar round the cells; and the files it opens and saves. */
#include "../../common/browse.h"
#include "../../common/clip.h"
#include "../../common/config.h"
#include "../../common/fontpref.h"
#include "../../common/i18n.h"
#include "../../common/recent.h"
#include "../works/print.h"
#include "../works/recover.h"
#include "sheet.h"
#include "util.h"
#include "../works/box.h"

#include <X11/keysym.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

Book *book;
UiWindow *win;
Widget *grid, *fbar, *status, *namebox;
int zoom = 100;

static Widget *menubar, *bar1, *bar2, *font_c, *size_c, *fmt_c;
char path[PATH_MAX];
static int kind = FILE_ODS;
static unsigned accepted;   /* (what's been said to be lost, and saved all the same) */
static void (*after_ask)(void);
static char **families;
static int nfamilies;
enum { BAR_H = 20, FBAR_H = 27, STATUS_H = 21 };

static void run(UiWindow *uw, int id);
const Prints *sheet_prints(void);

/* ---------- the buttons and boxes ---------- */

static unsigned tool_state(int id);
static void tool_run(int id, int arrow, int times, int x, int y);
static void tool_tip(const char *t);
static ToolHost host = {.state = tool_state, .run = tool_run, .tip = tool_tip, .fill = {255, 255, 0}, .color = {190, 0, 0}, .money = "$"};

static const Tool row1[] = {{W_NEW, 0, N_("New")}, {W_OPEN, 0, N_("Open")}, {W_SAVE, 0, N_("Save")}, {W_SEP, 0, NULL}, {W_PRINT, 0, N_("Print")}, {W_PREVIEW, 0, N_("Print Preview")}, {W_SEP, 0, NULL}, {W_FIND, 0, N_("Find")}, {W_SEP, 0, NULL}, {W_CUT, 0, N_("Cut")},
	{W_COPY, 0, N_("Copy")}, {W_PASTE, 0, N_("Paste")}, {W_PAINTER, 0, N_("Format Painter (double-click to keep it)")}, {W_SEP, 0, NULL}, {W_UNDO, 0, N_("Undo")}, {W_REDO, 0, N_("Redo")}, {W_SEP, 0, NULL},
	{W_SUM, 0, N_("Sum")}, {W_SORT_UP, 0, N_("Sort Ascending")}, {W_SORT_DOWN, 0, N_("Sort Descending")}, {W_FILTER, 0, N_("Filter")}, {W_SEP, 0, NULL}, {W_FREEZE, 0, N_("Freeze Panes")}, {W_CHART, 0, N_("Chart")}};
static const Tool row2[] = {{W_ROOM, 150, NULL}, {W_ROOM, 54, NULL}, {W_BOLD, 0, N_("Bold")}, {W_ITALIC, 0, N_("Italic")}, {W_UNDER, 0, N_("Underline")}, {W_SEP, 0, NULL}, {W_LEFT, 0, N_("Align Left")},
	{W_CENTER, 0, N_("Center")}, {W_RIGHT, 0, N_("Align Right")}, {W_VALIGN, 0, N_("Vertical Alignment")}, {W_SEP, 0, NULL}, {W_WRAP, 0, N_("Wrap Text")}, {W_MERGE, 0, N_("Merge Cells")}, {W_SEP, 0, NULL},
	{W_ROOM, 118, NULL}, {W_MONEY, 0, N_("Currency")}, {W_PERCENT, 0, N_("Percent")}, {W_THOUSANDS, 0, N_("Thousands Separator")}, {W_MORE_DEC, 0, N_("More Decimal Places")},
	{W_LESS_DEC, 0, N_("Fewer Decimal Places")}, {W_SEP, 0, NULL}, {W_BORDERS, 0, N_("Borders")}, {W_FILL, 0, N_("Fill Color")}, {W_COLOR, 0, N_("Font Color")}};

static const char *format_of(int i)
{
	static char dt[40];
	snprintf(dt, sizeof dt, "%s hh:mm", loc_date());
	const char *const f[FMT_KINDS] = {"", "#,##0.00", loc_money(), "0.00%", loc_date(), "hh:mm:ss", dt, "0.00E+00", "# ?/?", "@"};
	return f[i];
}

int format_kind(const char *f)
{
	if (!*f) return FMT_GENERAL;
	if (!strcmp(f, "@")) return FMT_TEXT;
	int d = fmt_is_date(f);
	if (d) return d == 3 ? FMT_DATETIME : d == 1 ? FMT_DATE : FMT_TIME;
	if (strstr(f, "[$") || strstr(f, "R$") || strchr(f, '$')) return FMT_MONEY;
	if (strchr(f, '%')) return FMT_PERCENT;
	if (strstr(f, "E+")) return FMT_SCIENCE;
	if (strchr(f, '/')) return FMT_FRACTION;
	return strpbrk(f, "0#") ? FMT_NUMBER : -1;
}

static const Style *now_style(void) { return own_style(cur()->r, cur()->c); }

static unsigned tool_state(int id)
{
	const Style *s = now_style();
	const char *f = book->fmt[s->fmt];
	switch (id) {
	case W_UNDO: return book->undo || ed.mode ? 0 : TOOL_OFF;
	case W_REDO: return book->redo && !ed.mode ? 0 : TOOL_OFF;
	case W_PAINTER: return painter_on() ? TOOL_ON : 0;
	case W_FILTER: return cur()->filtered ? TOOL_ON : 0;
	case W_FREEZE: return cur()->frow || cur()->fcol ? TOOL_ON : 0;
	case W_BOLD: return s->flags & S_BOLD ? TOOL_ON : 0;
	case W_ITALIC: return s->flags & S_ITALIC ? TOOL_ON : 0;
	case W_UNDER: return s->flags & S_UNDER ? TOOL_ON : 0;
	case W_LEFT: return s->h == H_LEFT ? TOOL_ON : 0;
	case W_CENTER: return s->h == H_CENTER ? TOOL_ON : 0;
	case W_RIGHT: return s->h == H_RIGHT ? TOOL_ON : 0;
	case W_WRAP: return s->flags & S_WRAP ? TOOL_ON : 0;
	case W_MERGE: {
		Rect q = chosen(), m = merged(q.r0, q.c0);
		return m.r1 > m.r0 || m.c1 > m.c0 ? TOOL_ON : q.r0 == q.r1 && q.c0 == q.c1 ? TOOL_OFF : 0;
	}
	case W_MONEY: return format_kind(f) == FMT_MONEY ? TOOL_ON : 0;
	case W_PERCENT: return format_kind(f) == FMT_PERCENT ? TOOL_ON : 0;
	case W_THOUSANDS: return !strncmp(f, "#,##0", 5) && format_kind(f) == FMT_NUMBER ? TOOL_ON : 0;
	default: return 0;
	}
}

static char tip_text[128];
static void tool_tip(const char *t)
{
	setf(tip_text, sizeof tip_text, "%s", t ? t : "");
	ui_damage(status);
}

static void set_format(const char *f)
{
	look((Look){.what = LOOK_FMT, .s = {.fmt = book_fmt(book, f)}}, _("Number Format"));
}

static void toggle(int flag, const char *what)
{
	int on = now_style()->flags & flag;
	look((Look){.set = on ? 0 : (unsigned)flag, .clear = on ? (unsigned)flag : 0}, what);
}

static void align(int h) { look((Look){.what = LOOK_H, .s = {.h = (uint8_t)(now_style()->h == h ? H_AUTO : h)}}, _("Alignment")); }

static void filled_with(int c)
{
	if (c >= 0)
		host.fill = (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
	look((Look){.set = c < 0 ? 0 : S_FILL, .clear = c < 0 ? S_FILL : 0, .what = LOOK_FILL, .s = {.fill = (uint32_t)(c < 0 ? 0 : c)}}, _("Fill Color"));
}

static void colored(int c)
{
	if (c >= 0)
		host.color = (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
	look((Look){.set = c < 0 ? 0 : S_COLOR, .clear = c < 0 ? S_COLOR : 0, .what = LOOK_COLOR, .s = {.color = (uint32_t)(c < 0 ? 0 : c)}}, _("Font Color"));
}

static void undo(int redo, int times)
{
	if (ed.mode) {
		edit_cancel();
		return;
	}
	int slot = -1, s = -1;
	Rect q = {0}, w;
	while (times-- > 0 && book_undo(book, redo, &s, &w))
		slot = s, q = w;
	ants_off();
	if (!book->tab[book->active] || book->tab[book->active]->hidden) {
		book->active = book->order[0];
		for (int i = 0; i < book->ntab; i++)
			if (!book->tab[book->order[i]]->hidden) {
				book->active = book->order[i];
				break;
			}
	}
	int there = 0;
	for (int i = 0; i < book->ntab; i++)
		there |= book->order[i] == slot;
	if (there && slot != book->active && !book->tab[slot]->hidden)
		sheet_go(slot);
	if (there && slot == book->active && q.r1 >= q.r0)
		choose_rect(q);
	refresh();
}

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVE_AS, M_EXIT, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_PASTE_VALUES, M_PASTE_LOOKS, M_PASTE_TURNED, M_FILL_DOWN, M_FILL_RIGHT, M_CLEAR, M_CLEAR_LOOKS,
       M_DEL_ROWS, M_DEL_COLS, M_ALL, M_FIND, M_REPLACE, M_GRID, M_FREEZE, M_INS_ROWS, M_INS_COLS, M_SHEET, M_BOLD, M_ITALIC, M_UNDER, M_STRIKE, M_LEFT, M_CENTER, M_RIGHT, M_TOP, M_MIDDLE, M_BOTTOM,
       M_WRAP, M_MERGE, M_FIT, M_SORT_UP, M_SORT_DOWN, M_CALC, M_REFRESH, M_REFRESH_ALL, M_ABOUT, M_FILTER, M_REFILTER, M_SHOW_ALL, M_HIDE_ROWS, M_SHOW_ROWS, M_HIDE_COLS, M_SHOW_COLS, M_PRINT, M_PREVIEW, M_PAGE, M_PDF, M_AREA, M_NO_AREA, M_CELLS, M_COND, M_CHART, M_CHART_EDIT, M_CHART_DEL, M_PICTURE, M_ZOOM = 200, M_FORMAT = 400, M_BORDER = 450, M_UNDO_N = 500, M_REDO_N = 700, M_FN = 900 };

static const char *const sum_fn[] = {"SUM", "AVERAGE", "COUNT", "MAX", "MIN"};
static const char *const sum_name[] = {N_("Sum"), N_("Average"), N_("Count"), N_("Maximum"), N_("Minimum")};

static void tool_menu(int id, int x, int y)
{
	UiMenuItem m[24] = {{0}};
	int n = 0;
	if (id == W_UNDO || id == W_REDO)
		for (const char *t; n < 20 && (t = book_undo_name(book, id == W_REDO, n)); n++)
			m[n] = (UiMenuItem){.label = t, .id = (id == W_UNDO ? M_UNDO_N : M_REDO_N) + n + 1};
	else if (id == W_SUM)
		for (; n < 5; n++)
			m[n] = (UiMenuItem){.label = _(sum_name[n]), .id = M_FN + n};
	else if (id == W_VALIGN) {
		static const char *const v[] = {N_("Bottom"), N_("Middle"), N_("Top")};
		static const int as[] = {M_BOTTOM, M_MIDDLE, M_TOP};
		for (int k = 2; k >= 0; k--)
			m[n++] = (UiMenuItem){.label = _(v[k]), .id = as[k], .radio = 1, .checked = now_style()->v == k};
	} else if (id == W_BORDERS) {
		static const char *const b[] = {N_("None"), N_("All"), N_("Outline"), N_("Thick Outline"), N_("Left"), N_("Top"), N_("Right"), N_("Bottom"), N_("Double Bottom"), N_("Top and Thick Bottom")};
		for (; n < 10; n++)
			m[n] = (UiMenuItem){.label = _(b[n]), .id = M_BORDER + n};
	} else if (id == W_PASTE) {
		m[n++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE}, m[n++] = (UiMenuItem){.label = _("Paste Values"), .id = M_PASTE_VALUES};
		m[n++] = (UiMenuItem){.label = _("Paste Formats"), .id = M_PASTE_LOOKS}, m[n++] = (UiMenuItem){.label = _("Paste Transposed"), .id = M_PASTE_TURNED};
	}
	if (n)
		ui_menu(win, m, n, x, y, run);
}

static void tool_run(int id, int arrow, int times, int x, int y)
{
	static const struct { int tool, menu; } as[] = {{W_NEW, M_NEW}, {W_OPEN, M_OPEN}, {W_SAVE, M_SAVE}, {W_PRINT, M_PRINT}, {W_PREVIEW, M_PREVIEW}, {W_FIND, M_FIND}, {W_CUT, M_CUT}, {W_COPY, M_COPY}, {W_PASTE, M_PASTE}, {W_UNDO, M_UNDO},
		{W_REDO, M_REDO}, {W_SORT_UP, M_SORT_UP}, {W_SORT_DOWN, M_SORT_DOWN}, {W_FREEZE, M_FREEZE}, {W_FILTER, M_FILTER}, {W_CHART, M_CHART}, {W_BOLD, M_BOLD}, {W_ITALIC, M_ITALIC}, {W_UNDER, M_UNDER}, {W_LEFT, M_LEFT}, {W_CENTER, M_CENTER},
		{W_RIGHT, M_RIGHT}, {W_WRAP, M_WRAP}, {W_MERGE, M_MERGE}, {W_MONEY, M_FORMAT + FMT_MONEY}, {W_PERCENT, M_FORMAT + FMT_PERCENT}, {W_THOUSANDS, M_FORMAT + FMT_NUMBER}, {W_SUM, M_FN}};
	win->focus = grid;
	if (arrow && id != W_FILL && id != W_COLOR) {
		tool_menu(id, x, y);
		return;
	}
	const Style *s = now_style();
	switch (id) {
	case W_PAINTER: cmd_painter(times > 1); return;
	case W_VALIGN: look((Look){.what = LOOK_V, .s = {.v = (uint8_t)((s->v + 1) % 3)}}, _("Alignment")); return;
	case W_BORDERS: look_borders(s->border[B_BOTTOM] ? 0 : 7); return;
	case W_MORE_DEC: case W_LESS_DEC: look_decimals(id == W_MORE_DEC ? 1 : -1); return;
	case W_FILL:
		if (arrow)
			palette_open(win, tools_x(bar2, 21), bar2->y + TOOLS_H - 2, _("No Fill"), s->flags & S_FILL ? (int)s->fill : -1, filled_with);
		else
			filled_with(host.fill.r << 16 | host.fill.g << 8 | host.fill.b);
		return;
	case W_COLOR:
		if (arrow)
			palette_open(win, tools_x(bar2, 22), bar2->y + TOOLS_H - 2, _("Automatic"), s->flags & S_COLOR ? (int)s->color : -1, colored);
		else
			colored(host.color.r << 16 | host.color.g << 8 | host.color.b);
		return;
	default: break;
	}
	for (size_t i = 0; i < sizeof as / sizeof *as; i++)
		if (as[i].tool == id)
			run(win, as[i].menu);
}

static void font_chosen(Widget *w)
{
	win->focus = grid;
	if (w->value >= 0) {
		Look l = {.what = LOOK_FONT};
		snprintf(l.s.font, sizeof l.s.font, "%s", strcmp(w->items[w->value], book->font) ? w->items[w->value] : "");
		look(l, _("Font"));
	}
}

static void size_chosen(Widget *w)
{
	win->focus = grid;
	if (w->value >= 0) {
		int v = (int)(strtod(w->items[w->value], NULL) * 2 + 0.5);
		look((Look){.what = LOOK_SIZE, .s = {.size = (uint16_t)(v == book->size ? 0 : v)}}, _("Font Size"));
	}
}

static void fmt_chosen(Widget *w)
{
	win->focus = grid;
	if (w->value >= 0 && w->value < FMT_KINDS)
		set_format(format_of(w->value));
}

/* ---------- the status bar ---------- */

/* the numbers chosen: how many, their sum, the least and the most */
static long tally(double *sum, double *lo, double *hi, long *all, uint16_t *first)
{
	Rect q = chosen();
	const Tab *t = cur();
	long n = 0;
	*sum = 0, *lo = INFINITY, *hi = -INFINITY, *all = 0;
	for (int c = q.c0; c <= q.c1 && c < t->ncol; c++)
		for (int i = q.r0 >> 8; i <= q.r1 >> 8 && i < t->col[c].nb; i++) {
			const Block *b = t->col[c].b[i];
			if (!b)
				continue;
			int a = i == q.r0 >> 8 ? q.r0 & 255 : 0, z = i == q.r1 >> 8 ? q.r1 & 255 : 255;
			for (int k = a; k <= z; k++) {
				*all += b->t[k] != T_EMPTY;
				if (b->t[k] == T_NUM && !n)
					*first = book_get(book, gcol(c), i << 8 | k).st;
				if (b->t[k] == T_NUM)
					n++, *sum += b->v[k], *lo = b->v[k] < *lo ? b->v[k] : *lo, *hi = b->v[k] > *hi ? b->v[k] : *hi;
			}
		}
	return n;
}

static int pane_x(int i) { return i ? status->w - 76 : status->w - 76 - (status->w > 700 ? 340 : status->w / 2); }

static void status_draw(Widget *w, Surface *s)
{
	Pixmap d = s->pm;
	int y = w->y + 2, h = w->h - 3, x1 = pane_x(0), x2 = pane_x(1), ty = y + (h - font_height(ui_font(0))) / 2 + font_ascent(ui_font(0));
	fill(d, w->x, w->y, w->w, w->h, C_FACE);
	bevel(d, 2, y, x1 - 4, h, BEVEL_THIN_IN), bevel(d, x1, y, x2 - x1 - 2, h, BEVEL_THIN_IN), bevel(d, x2, y, w->w - x2 - 2, h, BEVEL_THIN_IN);
	const char *t = *tip_text ? tip_text : ed.mode == ED_EDIT ? _("Edit") : ed.mode ? edit_points() && ed.from >= 0 ? _("Point") : _("Typing") : painter_on() ? _("Choose where these formats go") : _("Ready");
	char some[128];
	const Tab *f = cur();
	if (!*tip_text && !ed.mode && f->filtered && f->nfc) {
		int n = 0, all = f->filter.r1 - f->filter.r0;
		for (int r = f->filter.r0 + 1; r <= f->filter.r1; r++)
			n += !(row_hidden(f, r) & HID_FILTER);
		snprintf(some, sizeof some, _("%d of %d rows shown"), n, all), t = some;
	}
	font_draw_fit(ui_font(0), s, 8, ty, x1 - 16, C_TEXT, t);
	double sum, lo, hi;
	uint16_t first = 0;   /* (the first number's look: theirs) */
	long all, n = ed.mode ? 0 : tally(&sum, &lo, &hi, &all, &first);
	if (!ed.mode && all > 1) {
		char b[256], a[80], z[80];
		if (n) {
			const char *f = book->fmt[book->style[first].fmt];
			if (fmt_is_date(f) || strchr(f, '@'))
				f = "";
			fmt_value(book, val_num(sum / (double)n), f, a, sizeof a, NULL), fmt_value(book, val_num(sum), f, z, sizeof z, NULL);
			snprintf(b, sizeof b, _("Average: %s   Count: %ld   Sum: %s"), a, all, z);
		} else
			snprintf(b, sizeof b, _("Count: %ld"), all);
		int tw = font_width(ui_font(0), b, -1), room = x2 - x1 - 12;
		font_draw_fit(ui_font(0), s, tw < room ? x1 + (x2 - x1 - tw) / 2 : x1 + 5, ty, room, C_TEXT, b);
	}
	char z[16];
	snprintf(z, sizeof z, "%d%%", zoom);
	font_draw(ui_font(0), s, x2 + 10, ty, C_TEXT, z, -1);
	for (int j = 0; j < 3; j++)
		fill(d, w->w - 18 + j, y + 7 + j, 5 - 2 * j, 1, C_TEXT);
}

static const int zooms[] = {50, 75, 90, 100, 125, 150, 200};
static int zoom_items(UiMenuItem *m)
{
	static char t[7][8];
	for (int i = 0; i < 7; i++) {
		snprintf(t[i], sizeof t[i], "%d%%", zooms[i]);
		m[i] = (UiMenuItem){.label = t[i], .id = M_ZOOM + i, .radio = 1, .checked = zoom == zooms[i]};
	}
	return 7;
}

static int status_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress)
		return 1;
	if (e->xbutton.x >= pane_x(1) && e->xbutton.button == Button1) {
		UiMenuItem m[7];
		int n = zoom_items(m), x, y;
		ui_root_off(w, pane_x(1), 0, &x, &y);
		ui_menu(win, m, n, x, y - ui_menu_height(m, n), run);
	}
	return 1;
}

void set_zoom(int p)
{
	zoom = p < 30 ? 30 : p > 400 ? 400 : p;
	refresh();
}

/* ---------- the whole of it ---------- */

static void update_title(void)
{
	static char was[PATH_MAX + 64];
	char t[PATH_MAX + 64];
	const char *b = strrchr(path, '/');
	snprintf(t, sizeof t, "%s%s - Deskpad Sheet", book_changed(book) ? "*" : "", *path ? b ? b + 1 : path : _("Untitled"));
	if (strcmp(t, was)) {
		snprintf(was, sizeof was, "%s", t);
		XStoreName(ui_display(), win->xwin, t);
		XChangeProperty(ui_display(), win->xwin, XInternAtom(ui_display(), "_NET_WM_NAME", False), XInternAtom(ui_display(), "UTF8_STRING", False), 8, PropModeReplace, (unsigned char *)t, (int)strlen(t));
	}
}

void state_changed(void)
{
	char b[80], a[16], z[16];
	const Style *s = now_style();
	box_shows(font_c, *s->font ? s->font : book->font);
	snprintf(b, sizeof b, "%g", (s->size ? s->size : book->size) / 2.0);
	box_shows(size_c, b);
	int k = format_kind(book->fmt[s->fmt]);
	if (fmt_c->value != k)
		fmt_c->value = k, ui_damage(fmt_c);
	Rect q = chosen(), m = merged(q.r0, q.c0);
	cell_name(a, sizeof a, q.r0, q.c0), cell_name(z, sizeof z, q.r1, q.c1);
	if (ed.mode)
		cell_name(b, sizeof b, ed.r, ed.c);
	else if (q.r0 == 0 && q.r1 == ROWS - 1)
		a[strlen(a) - 1] = 0, z[strcspn(z, "0123456789")] = 0, snprintf(b, sizeof b, "%s:%s", a, z);
	else if (q.c0 == 0 && q.c1 == COLS - 1)
		snprintf(b, sizeof b, "%d:%d", q.r0 + 1, q.r1 + 1);
	else if (!memcmp(&m, &q, sizeof q))
		snprintf(b, sizeof b, "%s", a);
	else
		snprintf(b, sizeof b, "%s:%s", a, z);
	if (win->focus != namebox && strcmp(namebox->text, b))
		ui_set_text(namebox, b);
	static long seen;
	static int seen_slot;
	if (seen != book->serial || seen_slot != book->active)   /* (a preview that's open follows) */
		seen = book->serial, seen_slot = book->active, print_preview_again(), conds_follow();
	update_title();
	ui_damage(bar1), ui_damage(bar2), ui_damage(status);
	ui_damage(font_c), ui_damage(size_c), ui_damage(fmt_c);
}

static void layout(UiWindow *uw)
{
	int y = BAR_H + 1;
	menubar->x = 0, menubar->y = 0, menubar->w = uw->w, menubar->h = BAR_H;
	bar1->y = y, bar1->w = uw->w, bar2->y = y + TOOLS_H, bar2->w = uw->w;
	y += 2 * TOOLS_H;
	font_c->x = bar2->x + 6, size_c->x = font_c->x + 150, fmt_c->x = tools_x(bar2, 14);
	font_c->y = size_c->y = fmt_c->y = bar2->y + 4;
	fmt_c->hidden = !tools_shown(bar2, 14), size_c->hidden = !tools_shown(bar2, 1);
	fbar->x = 0, fbar->y = y, fbar->w = uw->w, fbar->h = FBAR_H;
	namebox->x = 4, namebox->y = y + 3;
	y += FBAR_H;
	grid->x = 0, grid->y = y, grid->w = uw->w, grid->h = uw->h - y - STATUS_H;
	status->x = 0, status->y = uw->h - STATUS_H, status->w = uw->w, status->h = STATUS_H;
}

static void named(Widget *w)   /* (gone to: B7, B2:D9, C:C, a name, another sheet's) */
{
	char t[600];
	snprintf(t, sizeof t, "%s", w->text);
	win->focus = grid;
	Rect q;
	int slot;
	if (place_parse(book, t, gcol(0), D_LOCAL, &slot, &q) && book->tab[slot] && edit_commit()) {
		if (slot != book->active)
			sheet_go(slot);
		choose_rect(q);
		return;
	}
	refresh();
}

/* ---------- files ---------- */

static void opened(Book *b)
{
	cmds_closed(), charts_closed(), format_closed(), conds_closed(), page_setup_closed(), print_closed(), file_browse_close(win);
	ed.mode = ED_NONE;
	book_free(book);
	recover_done();
	book = b, accepted = 0;
	if (!book->tab[book->active] || book->tab[book->active]->hidden)
		book->active = book->order[0];
	for (int i = 0; i < book->nslot; i++) {
		Tab *t = book->tab[i];
		t->ar = t->r, t->ac = t->c, t->top = t->frow, t->left = t->fcol;
	}
	sheet_go(book->active);
	choose(cur()->r, cur()->c, 0);
}

static void new_doc(void)
{
	char n[32];
	Book *b = book_new();
	snprintf(n, sizeof n, "%s1", _("Sheet"));
	book_add_tab(b, n, -1);
	*path = 0, kind = FILE_ODS;
	opened(b);
}

static void open_path(const char *p)
{
	int k;
	Book *b = file_load(p, &k);
	if (!b) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be opened."), p);
		ui_message(_("Deskpad Sheet"), t);
		return;
	}
	snprintf(path, sizeof path, "%s", p);
	kind = k;
	recent_note(p, "Deskpad Sheet", "deskpad-sheet %f");
	opened(b);
	if (b->lost & LOST_ROWS)
		ui_message(_("Deskpad Sheet"), _("This file has more rows or columns than a sheet can hold. What's past them isn't shown, and it's lost if the file is saved."));
}

static char save_to[PATH_MAX];
static int save_kind;

static void save_now(int yes, void *arg)   /* (arg: the book it was asked about) */
{
	if (!yes || (intptr_t)arg != book->id)
		return;
	if (file_save(book, save_to, save_kind) != 0) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be saved."), save_to);
		ui_message(_("Deskpad Sheet"), t);
		return;
	}
	accepted |= file_loses(book, save_kind);
	snprintf(path, sizeof path, "%s", save_to);
	kind = save_kind, book_saved(book);
	recover_done();
	recent_note(path, "Deskpad Sheet", "deskpad-sheet %f");
	refresh();
}

static void save_as_kind(const char *p, int k)
{
	static const struct { unsigned bit; const char *name; } what[] = {{LOSE_SHEETS, N_("the other sheets")}, {LOSE_LOOK, N_("fonts, colors and borders")}, {LOSE_FORMULAS, N_("formulas (their results are kept)")},
		{LOST_CHART, N_("charts")}, {LOST_PICTURE, N_("pictures")}, {LOST_SHAPE, N_("shapes and text boxes")}, {LOST_NOTE, N_("notes")}, {LOST_COND, N_("conditional formats")}, {LOST_VALID, N_("rules for what can be typed")}, {LOST_PIVOT, N_("pivot tables")},
		{LOST_MACRO, N_("macros")}, {LOST_FORMULA, N_("some formulas (their results are kept)")}, {LOST_TABLE, N_("tables (their cells are kept)")}, {LOST_LINK, N_("links")}, {LOST_LETTERS, N_("fonts and colors of only part of a cell")},
		{LOST_GROUP, N_("groups of rows and columns")}, {LOST_PROTECT, N_("protection")}, {LOST_ROWS, N_("rows or columns past what a sheet can hold")}};
	snprintf(save_to, sizeof save_to, "%s", p), save_kind = k;
	unsigned lost = file_loses(book, k) & ~accepted;
	if (!lost) {
		save_now(1, (void *)(intptr_t)book->id);
		return;
	}
	char t[2500];
	int n = snprintf(t, sizeof t, "%s\n", _("Some of what's in this file can't be saved with it:"));
	for (size_t i = 0; i < sizeof what / sizeof *what; i++)
		if (lost & what[i].bit)
			n += snprintf(t + n, sizeof t - (size_t)n, "\n    %s", _(what[i].name));
	snprintf(t + n, sizeof t - (size_t)n, "\n\n%s", _("Save it without them?"));
	ui_confirm(_("Deskpad Sheet"), t, "dialog-warning", _("Yes"), _("No"), save_now, (void *)(intptr_t)book->id);
}

static void saved_as(const char *p, int k)
{
	if (p && *p)
		save_as_kind(p, k);
}

static void place(char *dir, size_t n)
{
	if (*path)
		snprintf(dir, n, "%s", path);
	else if (!config_user_dir("DOCUMENTS", "Documents", dir, n))
		snprintf(dir, n, "%s", getenv("HOME") ? getenv("HOME") : "/");
}

static void save_as(void)
{
	char dir[PATH_MAX], name[NAME_MAX + 8];
	const char *types[FILE_KINDS] = {_("OpenDocument Spreadsheet (*.ods)"), _("Excel Workbook (*.xlsx)"), _("Text with Separators (*.csv)")};
	static const char *const exts[FILE_KINDS] = {".ods", ".xlsx", ".csv"};
	const char *b = strrchr(path, '/');
	place(dir, sizeof dir);
	if (*path)
		snprintf(name, sizeof name, "%.255s", b ? b + 1 : path);
	else
		snprintf(name, sizeof name, "%s.ods", _("Spreadsheet"));
	file_save_as(win, dir, name, types, exts, FILE_KINDS, kind, saved_as);
}

static void save(void)
{
	if (!edit_commit())
		return;
	if (*path)
		save_as_kind(path, kind);
	else
		save_as();
}

static void unless_unsaved(void (*then)(void));
static void answered(int yes, void *arg)   /* (arg: how the book was when it was asked) */
{
	void (*then)(void) = after_ask;
	after_ask = NULL;
	if (!yes || !then)
		return;
	(intptr_t)arg == book->serial && !ed.mode ? then() : unless_unsaved(then);
}

static void unless_unsaved(void (*then)(void))
{
	if (!edit_commit())
		return;
	if (!book_changed(book)) {
		then();
		return;
	}
	after_ask = then;
	ui_confirm(_("Deskpad Sheet"), _("The document has changes that haven't been saved. Go on without saving them?"), "dialog-warning", _("Yes"), _("No"), answered, (void *)(intptr_t)book->serial);
}

static char to_open[PATH_MAX];
static long opening;   /* (how the book was when a file to open was asked for: it can be typed in meanwhile) */
static void open_it(void) { open_path(to_open); }
static void picked(const char *p)
{
	if (!p || !*p)
		return;
	snprintf(to_open, sizeof to_open, "%s", p);
	opening == book->serial && !ed.mode ? open_it() : unless_unsaved(open_it);
}

static void open_dialog(void)
{
	static const char *const exts[] = {".ods", ".xlsx", ".xlsm", ".csv", ".tsv", NULL};
	char dir[PATH_MAX];
	place(dir, sizeof dir);
	opening = book->serial;
	file_browse(win, dir, exts, "x-office-spreadsheet", picked);
}

/* ---- a copy of what's unsaved, for if we're cut off ---- */

static int keep_copy(const char *to) { return file_save(book, to, FILE_ODS); }
static unsigned lost_now;
static long unsaved(void)
{
	lost_now = book->lost;
	return book_changed(book) ? book->serial : 0;
}
static char left[PATH_MAX], left_of[PATH_MAX];
static unsigned left_lost;
static void look_left(void);

static void open_left(void)
{
	int k;
	Book *b = file_load(left, &k);
	if (!b) {   /* (kept, all the same: it's all there is of it) */
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be opened."), left);
		ui_message(_("Deskpad Sheet"), t);
		return;
	}
	recover_drop(left);
	snprintf(path, sizeof path, "%s", left_of);
	const char *e = strrchr(path, '.');
	kind = !e ? FILE_ODS : !strcasecmp(e, ".xlsx") || !strcasecmp(e, ".xlsm") ? FILE_XLSX : !strcasecmp(e, ".csv") || !strcasecmp(e, ".tsv") ? FILE_CSV : FILE_ODS;
	b->lost |= left_lost, book_touched(b);
	opened(b);
}

static void left_answer(int yes, void *arg)
{
	(void)arg;
	if (yes) {
		unless_unsaved(open_left);
		return;
	}
	recover_drop(left);
	look_left();   /* (another, perhaps) */
}

static void look_left(void)
{
	char t[PATH_MAX + 200];
	const char *b;
	if (!recover_look(left, sizeof left, left_of, sizeof left_of, &left_lost))
		return;
	b = strrchr(left_of, '/');
	snprintf(t, sizeof t, _("Deskpad Sheet was cut off before \"%s\" was saved, but a copy of it was kept. Open the copy?"), *left_of ? b ? b + 1 : left_of : _("Untitled"));
	ui_confirm(_("Deskpad Sheet"), t, "dialog-question", _("Yes"), _("No"), left_answer, NULL);
}

static void quit(void)
{
	recover_done();
	clip_keep();
	ui_close(win);
}

static void closing(UiWindow *uw)
{
	(void)uw;
	unless_unsaved(quit);
}

/* ---------- the menus ---------- */

static void run(UiWindow *uw, int id)
{
	(void)uw;
	win->focus = grid;
	const Style *s = now_style();
	if (id >= M_FN) { cmd_sum(sum_fn[id - M_FN]); return; }
	if (id >= M_REDO_N) { undo(1, id - M_REDO_N); return; }
	if (id >= M_UNDO_N) { undo(0, id - M_UNDO_N); return; }
	if (id >= M_BORDER) { look_borders(id - M_BORDER); return; }
	if (id >= M_FORMAT) {
		int k = id - M_FORMAT;
		set_format(format_kind(book->fmt[s->fmt]) == k && k != FMT_GENERAL ? "" : format_of(k));
		return;
	}
	if (id >= M_ZOOM) { set_zoom(zooms[id - M_ZOOM]); return; }
	switch (id) {
	case M_NEW: unless_unsaved(new_doc); break;
	case M_OPEN: unless_unsaved(open_dialog); break;
	case M_SAVE: save(); break;
	case M_SAVE_AS: if (edit_commit()) save_as(); break;
	case M_PRINT: if (edit_commit()) print_dialog(win, sheet_prints()); break;
	case M_PREVIEW: if (edit_commit()) print_preview(win, sheet_prints()); break;
	case M_PAGE: page_setup(); break;
	case M_COND: cond_box(); break;
	case M_PDF:
		if (edit_commit()) {
			char dir[PATH_MAX];
			place(dir, sizeof dir);
			print_pdf(win, sheet_prints(), dir, NULL);
		}
		break;
	case M_AREA: case M_NO_AREA:
		if (!edit_commit())
			break;
		edit_begin(book, _("Print Area"));
		edit_page(book, book->active);
		cur()->page.area = id == M_AREA ? chosen() : (Rect){0, 0, -1, -1};
		if (cur()->page.area.r1 == ROWS - 1)
			cur()->page.area.r1 = cur()->maxrow < 0 ? 0 : cur()->maxrow;
		if (cur()->page.area.c1 == COLS - 1)
			cur()->page.area.c1 = cur()->maxcol < 0 ? 0 : cur()->maxcol;
		edit_end(book);
		refresh(), print_preview_again();
		break;
	case M_EXIT: closing(win); break;
	case M_UNDO: undo(0, 1); break;
	case M_REDO: undo(1, 1); break;
	case M_CUT: case M_COPY:
		if (ed.mode) {   /* (what's chosen in the text being typed) */
			int a = ed.caret < ed.anch ? ed.caret : ed.anch, z = ed.caret < ed.anch ? ed.anch : ed.caret;
			if (a == z)
				break;
			char *t = strndup(ed.t + a, (size_t)(z - a));
			clip_set_text(t);
			free(t);
			if (id == M_CUT)
				edit_insert_text("", 0);
		} else if (!over_copy(id == M_CUT))
			cmd_copy(id == M_CUT);
		break;
	case M_PASTE: cmd_paste(0); break;
	case M_PASTE_VALUES: cmd_paste(1); break;
	case M_PASTE_LOOKS: cmd_paste(2); break;
	case M_PASTE_TURNED: cmd_paste(3); break;
	case M_FILL_DOWN: cmd_fill_way(0); break;
	case M_FILL_RIGHT: cmd_fill_way(1); break;
	case M_CLEAR: cmd_clear(0); break;
	case M_CLEAR_LOOKS: cmd_clear(1); break;
	case M_DEL_ROWS: cmd_insert(1, 1); break;
	case M_DEL_COLS: cmd_insert(0, 1); break;
	case M_INS_ROWS: cmd_insert(1, 0); break;
	case M_INS_COLS: cmd_insert(0, 0); break;
	case M_ALL: if (edit_commit()) { Tab *t = cur(); t->r = t->c = 0, t->ar = ROWS - 1, t->ac = COLS - 1; refresh(); } break;
	case M_FIND: cmd_find(0); break;
	case M_REPLACE: cmd_find(1); break;
	case M_GRID: cur()->nogrid = !cur()->nogrid, book_touched(book); refresh(); break;
	case M_FREEZE: cmd_freeze(); break;
	case M_SHEET: if (edit_commit()) tab_add(); break;
	case M_BOLD: toggle(S_BOLD, _("Bold")); break;
	case M_ITALIC: toggle(S_ITALIC, _("Italic")); break;
	case M_UNDER: toggle(S_UNDER, _("Underline")); break;
	case M_STRIKE: toggle(S_STRIKE, _("Strikethrough")); break;
	case M_LEFT: align(H_LEFT); break;
	case M_CENTER: align(H_CENTER); break;
	case M_RIGHT: align(H_RIGHT); break;
	case M_TOP: case M_MIDDLE: case M_BOTTOM: look((Look){.what = LOOK_V, .s = {.v = (uint8_t)(id == M_TOP ? V_TOP : id == M_MIDDLE ? V_MIDDLE : V_BOTTOM)}}, _("Alignment")); break;
	case M_WRAP: toggle(S_WRAP, _("Wrap Text")); break;
	case M_MERGE: cmd_merge(); break;
	case M_FIT: {
		Rect q = chosen();
		edit_begin(book, _("Column Width"));
		for (int c = q.c0; c <= q.c1 && c <= cur()->maxcol; c++) {
			int w = fit_column(c);
			if (w)
				edit_width(book, book->active, c, w);
		}
		edit_end(book);
		refresh();
		break;
	}
	case M_SORT_UP: cmd_sort(0); break;
	case M_SORT_DOWN: cmd_sort(1); break;
	case M_CELLS: format_cells(0); break;
	case M_CHART: chart_insert(); break;
	case M_CHART_EDIT: chart_edit(); break;
	case M_CHART_DEL: charts_key(XK_Delete); break;
	case M_PICTURE: {
		char dir[PATH_MAX];
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			place(dir, sizeof dir);
		picture_insert(dir);
		break;
	}
	case M_FILTER: cmd_filter(); break;
	case M_REFILTER: filter_again(0); break;
	case M_SHOW_ALL: filter_again(1); break;
	case M_HIDE_ROWS: case M_SHOW_ROWS: cmd_hide(1, id == M_SHOW_ROWS); break;
	case M_HIDE_COLS: case M_SHOW_COLS: cmd_hide(0, id == M_SHOW_COLS); break;
	case M_REFRESH: case M_REFRESH_ALL: cmd_refresh(id == M_REFRESH_ALL); break;
	case M_CALC: book_recalc_all(book); refresh(); break;
	case M_ABOUT: ui_message(_("About Deskpad Sheet"), _("Deskpad Sheet\n\nSpreadsheets with formulas, part of Deskpad Works. It opens and saves OpenDocument (.ods), Excel (.xlsx) and .csv files.")); break;
	default: break;
	}
}

#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))
static void menubar_clicked(Widget *w)
{
	const Style *s = now_style();
	Rect q = chosen(), m = merged(q.r0, q.c0);
	int joined = m.r1 > m.r0 || m.c1 > m.c0, k = format_kind(book->fmt[s->fmt]);
	const UiMenuItem area[] = {{.label = _("Print Only What's Chosen"), .id = M_AREA}, {.label = _("Print Everything"), .id = M_NO_AREA, .disabled = cur()->page.area.r1 < cur()->page.area.r0}};
	const UiMenuItem file[] = {{.label = _("New\tCtrl+N"), .id = M_NEW}, {.label = _("Open...\tCtrl+O"), .id = M_OPEN}, {.label = _("Save\tCtrl+S"), .id = M_SAVE}, {.label = _("Save As..."), .id = M_SAVE_AS},
		{.label = _("Save as PDF..."), .id = M_PDF}, {.separator = 1}, {.label = _("Page Setup..."), .id = M_PAGE}, {.label = _("Print Area"), .sub = area, .nsub = LEN(area)},
		{.label = _("Print Preview"), .id = M_PREVIEW}, {.label = _("Print...\tCtrl+P"), .id = M_PRINT}, {.separator = 1}, {.label = _("Exit"), .id = M_EXIT}};
	const UiMenuItem special[] = {{.label = _("Paste Values"), .id = M_PASTE_VALUES}, {.label = _("Paste Formats"), .id = M_PASTE_LOOKS}, {.label = _("Paste Transposed"), .id = M_PASTE_TURNED}};
	const UiMenuItem edit[] = {{.label = _("Undo\tCtrl+Z"), .id = M_UNDO, .disabled = !book->undo && !ed.mode}, {.label = _("Redo\tCtrl+Y"), .id = M_REDO, .disabled = !book->redo || ed.mode}, {.separator = 1},
		{.label = _("Cut\tCtrl+X"), .id = M_CUT}, {.label = _("Copy\tCtrl+C"), .id = M_COPY}, {.label = _("Paste\tCtrl+V"), .id = M_PASTE}, {.label = _("Paste Special"), .sub = special, .nsub = LEN(special)}, {.separator = 1},
		{.label = _("Fill Down\tCtrl+D"), .id = M_FILL_DOWN}, {.label = _("Fill Right\tCtrl+R"), .id = M_FILL_RIGHT}, {.label = _("Clear\tDel"), .id = M_CLEAR}, {.label = _("Clear Formats"), .id = M_CLEAR_LOOKS},
		{.label = _("Delete Rows"), .id = M_DEL_ROWS}, {.label = _("Delete Columns"), .id = M_DEL_COLS}, {.separator = 1},
		{.label = _("Select All\tCtrl+A"), .id = M_ALL}, {.label = _("Find...\tCtrl+F"), .id = M_FIND}, {.label = _("Replace...\tCtrl+H"), .id = M_REPLACE}};
	UiMenuItem zoom_m[7];
	int nz = zoom_items(zoom_m);
	const UiMenuItem view[] = {{.label = _("Gridlines"), .id = M_GRID, .checked = !cur()->nogrid}, {.label = _("Freeze Panes"), .id = M_FREEZE, .checked = cur()->frow || cur()->fcol}, {.separator = 1},
		{.label = _("Zoom"), .sub = zoom_m, .nsub = nz}};
	UiMenuItem fns[5];
	for (int i = 0; i < 5; i++)
		fns[i] = (UiMenuItem){.label = _(sum_name[i]), .id = M_FN + i};
	const UiMenuItem insert[] = {{.label = _("Rows"), .id = M_INS_ROWS}, {.label = _("Columns"), .id = M_INS_COLS}, {.label = _("Sheet"), .id = M_SHEET}, {.separator = 1}, {.label = _("Chart..."), .id = M_CHART}, {.label = _("Picture..."), .id = M_PICTURE}, {.label = _("Function"), .sub = fns, .nsub = 5}};
	static const char *const kinds[FMT_KINDS] = {N_("General"), N_("Number"), N_("Currency"), N_("Percentage"), N_("Date"), N_("Time"), N_("Date and Time"), N_("Scientific"), N_("Fraction"), N_("Text")};
	UiMenuItem num[FMT_KINDS];
	for (int i = 0; i < FMT_KINDS; i++)
		num[i] = (UiMenuItem){.label = _(kinds[i]), .id = M_FORMAT + i, .radio = 1, .checked = i == k};
	const UiMenuItem al[] = {{.label = _("Left"), .id = M_LEFT, .radio = 1, .checked = s->h == H_LEFT}, {.label = _("Center"), .id = M_CENTER, .radio = 1, .checked = s->h == H_CENTER},
		{.label = _("Right"), .id = M_RIGHT, .radio = 1, .checked = s->h == H_RIGHT}, {.separator = 1}, {.label = _("Top"), .id = M_TOP, .radio = 1, .checked = s->v == V_TOP},
		{.label = _("Middle"), .id = M_MIDDLE, .radio = 1, .checked = s->v == V_MIDDLE}, {.label = _("Bottom"), .id = M_BOTTOM, .radio = 1, .checked = s->v == V_BOTTOM}};
	const UiMenuItem sizes[] = {{.label = _("Fit Columns to Contents"), .id = M_FIT}, {.separator = 1}, {.label = _("Hide Rows"), .id = M_HIDE_ROWS}, {.label = _("Show Hidden Rows"), .id = M_SHOW_ROWS},
		{.label = _("Hide Columns"), .id = M_HIDE_COLS}, {.label = _("Show Hidden Columns"), .id = M_SHOW_COLS}};
	const UiMenuItem format[] = {{.label = _("Cells...\tCtrl+1"), .id = M_CELLS}, {.separator = 1}, {.label = _("Number"), .sub = num, .nsub = FMT_KINDS}, {.label = _("Alignment"), .sub = al, .nsub = LEN(al)}, {.separator = 1},
		{.label = _("Bold\tCtrl+B"), .id = M_BOLD, .checked = (s->flags & S_BOLD) != 0}, {.label = _("Italic\tCtrl+I"), .id = M_ITALIC, .checked = (s->flags & S_ITALIC) != 0},
		{.label = _("Underline\tCtrl+U"), .id = M_UNDER, .checked = (s->flags & S_UNDER) != 0}, {.label = _("Strikethrough"), .id = M_STRIKE, .checked = (s->flags & S_STRIKE) != 0}, {.separator = 1},
		{.label = _("Wrap Text"), .id = M_WRAP, .checked = (s->flags & S_WRAP) != 0}, {.label = _("Merge Cells"), .id = M_MERGE, .checked = joined, .disabled = !joined && q.r0 == q.r1 && q.c0 == q.c1},
		{.separator = 1}, {.label = _("Conditional Formatting..."), .id = M_COND}, {.label = _("Rows and Columns"), .sub = sizes, .nsub = LEN(sizes)}};
	const UiMenuItem data[] = {{.label = _("Sort Ascending"), .id = M_SORT_UP}, {.label = _("Sort Descending"), .id = M_SORT_DOWN}, {.separator = 1},
		{.label = _("Filter\tCtrl+Shift+L"), .id = M_FILTER, .checked = cur()->filtered}, {.label = _("Filter Again"), .id = M_REFILTER, .disabled = !cur()->nfc},
		{.label = _("Show All"), .id = M_SHOW_ALL, .disabled = !cur()->nfc}, {.separator = 1}, {.label = _("Refresh Pivot Table\tAlt+F5"), .id = M_REFRESH, .disabled = pivot_at(book, book->active, cur()->r, cur()->c) < 0},
		{.label = _("Refresh All"), .id = M_REFRESH_ALL, .disabled = !pivots_here(book)}, {.label = _("Calculate Again\tF9"), .id = M_CALC}};
	const UiMenuItem help[] = {{.label = _("About Deskpad Sheet"), .id = M_ABOUT}};
	const struct { const UiMenuItem *m; int n; } all[] = {{file, LEN(file)}, {edit, LEN(edit)}, {view, LEN(view)}, {insert, LEN(insert)}, {format, LEN(format)}, {data, LEN(data)}, {help, 1}};
	if (w->value >= 0 && w->value < LEN(all))
		ui_menubar_open(w, all[w->value].m, all[w->value].n, run);
}

void context_menu(int what, int x, int y)
{
	if (what == 3) {   /* (a chart's, or a picture's) */
		const UiMenuItem c[] = {{.label = _("Edit Chart..."), .id = M_CHART_EDIT, .bold = 1}, {.separator = 1}, {.label = _("Cut"), .id = M_CUT}, {.label = _("Copy"), .id = M_COPY}, {.separator = 1}, {.label = _("Delete"), .id = M_CHART_DEL}};
		int pic = cur()->chart[chart_on].pic ? 2 : 0;   /* (nothing to edit) */
		ui_menu(win, c + pic, LEN(c) - pic, x, y, run);
		return;
	}
	const UiMenuItem m[] = {{.label = _("Cut"), .id = M_CUT}, {.label = _("Copy"), .id = M_COPY}, {.label = _("Paste"), .id = M_PASTE}, {.label = _("Paste Values"), .id = M_PASTE_VALUES}, {.separator = 1},
		{.label = _("Insert Rows"), .id = M_INS_ROWS}, {.label = _("Insert Columns"), .id = M_INS_COLS}, {.label = _("Delete Rows"), .id = M_DEL_ROWS}, {.label = _("Delete Columns"), .id = M_DEL_COLS}, {.separator = 1},
		{.label = _("Clear"), .id = M_CLEAR}, {.label = _("Clear Formats"), .id = M_CLEAR_LOOKS}, {.label = _("Format Cells..."), .id = M_CELLS}, {.label = _("Hide Rows"), .id = M_HIDE_ROWS}, {.label = _("Show Hidden Rows"), .id = M_SHOW_ROWS}, {.label = _("Hide Columns"), .id = M_HIDE_COLS},
		{.label = _("Show Hidden Columns"), .id = M_SHOW_COLS}, {.label = _("Fit Columns to Contents"), .id = M_FIT}, {.separator = 1}, {.label = _("Refresh"), .id = M_REFRESH}};
	UiMenuItem o[LEN(m)];
	int n = 0, pivot = !what && pivot_at(book, book->active, cur()->r, cur()->c) >= 0;
	for (int i = 0; i < LEN(m) - (pivot ? 0 : 2); i++) {   /* (what's for columns only on their headings, what's for rows on theirs) */
		int id = m[i].id, cols = id == M_FIT || id == M_HIDE_COLS || id == M_SHOW_COLS, rows = id == M_HIDE_ROWS || id == M_SHOW_ROWS;
		if (!((what == 1 && (rows || id == M_INS_ROWS || id == M_DEL_ROWS)) || (what == 2 && (cols || id == M_INS_COLS || id == M_DEL_COLS)) || (!what && (rows || cols))))
			o[n++] = m[i];
	}
	ui_menu(win, o, n, x, y, run);
}

/* ---------- keys ---------- */

static int key(UiWindow *uw, KeySym k, unsigned st)
{
	(void)uw;
	if (win->focus != grid)
		return 0;
	int sh = (st & ShiftMask) != 0;
	if (k == XK_F9) {
		run(win, M_CALC);
		return 1;
	}
	if (k == XK_F5 && (st & (ControlMask | Mod1Mask)) == Mod1Mask) {   /* (Excel's Ctrl+Alt+F5, for all of them, is the X server's: it goes to another console) */
		run(win, M_REFRESH);
		return 1;
	}
	if (k == XK_F3 && !(st & (ControlMask | Mod1Mask))) {
		cmd_find_next();
		return 1;
	}
	if (!(st & ControlMask) || (st & Mod1Mask))
		return 0;
	static const struct { KeySym k; int id; } keys[] = {{XK_n, M_NEW}, {XK_o, M_OPEN}, {XK_s, M_SAVE}, {XK_p, M_PRINT}, {XK_1, M_CELLS}, {XK_f, M_FIND}, {XK_h, M_REPLACE}, {XK_z, M_UNDO}, {XK_y, M_REDO}, {XK_x, M_CUT}, {XK_c, M_COPY},
		{XK_v, M_PASTE}, {XK_b, M_BOLD}, {XK_i, M_ITALIC}, {XK_u, M_UNDER}, {XK_d, M_FILL_DOWN}, {XK_r, M_FILL_RIGHT}, {XK_l, M_LEFT}, {XK_e, M_CENTER}, {XK_Insert, M_COPY}};
	if (k >= XK_A && k <= XK_Z)
		k += XK_a - XK_A;
	for (int i = 0; i < LEN(keys); i++)
		if (keys[i].k == k) {
			if (ed.mode && (k == XK_d || k == XK_r || k == XK_l || k == XK_e))
				return 1;
			run(win, sh && k == XK_l ? M_FILTER : sh && k == XK_z ? M_REDO : sh && k == XK_v ? M_PASTE_VALUES : sh && k == XK_s ? M_SAVE_AS : keys[i].id);
			return 1;
		}
	if (k == XK_Prior || k == XK_Next) {   /* (the sheet before, or after) */
		int at = 0, d = k == XK_Next ? 1 : -1;
		for (int i = 0; i < book->ntab; i++)
			at = book->order[i] == book->active ? i : at;
		for (at += d; at >= 0 && at < book->ntab && book->tab[book->order[at]]->hidden; at += d)
			;
		if (at >= 0 && at < book->ntab && ((ed.mode && edit_points()) || edit_commit()))
			sheet_go(book->order[at]);
		return 1;
	}
	return 0;
}

static int typed(Widget *w, KeySym k, const char *s, int n, unsigned st)
{
	(void)w;
	Tab *t = cur();
	int ctrl = (st & ControlMask) != 0, sh = (st & ShiftMask) != 0, r, c;
	if (ed.mode)
		return edit_key(k, s, n, st);
	if (chart_on >= 0 && charts_key(k))
		return 1;
	int pad = k >= XK_KP_Space && k <= XK_KP_9 && n > 0 && (unsigned char)*s >= 32;
	if (!pad)
		switch (k) {
		case XK_Up: case XK_KP_Up: step(-1, 0, ctrl, sh, &r, &c), choose(r, c, sh); return 1;
		case XK_Down: case XK_KP_Down: step(1, 0, ctrl, sh, &r, &c), choose(r, c, sh); return 1;
		case XK_Left: case XK_KP_Left: step(0, -1, ctrl, sh, &r, &c), choose(r, c, sh); return 1;
		case XK_Right: case XK_KP_Right: step(0, 1, ctrl, sh, &r, &c), choose(r, c, sh); return 1;
		case XK_Tab: step(0, sh ? -1 : 1, 0, 0, &r, &c), choose(r, c, 0); return 1;
		case XK_ISO_Left_Tab: step(0, -1, 0, 0, &r, &c), choose(r, c, 0); return 1;
		case XK_Return: case XK_KP_Enter: step(sh ? -1 : 1, 0, 0, 0, &r, &c), choose(r, c, 0); return 1;
		case XK_Home: case XK_KP_Home: choose(ctrl ? t->frow : sh ? t->ar : t->r, ctrl ? t->fcol : 0, sh); return 1;
		case XK_End: case XK_KP_End:
			if (ctrl)
				choose(t->maxrow < 0 ? 0 : t->maxrow, t->maxcol < 0 ? 0 : t->maxcol, sh);
			else {
				int row = sh ? t->ar : t->r, last = t->maxcol;
				while (last > 0 && !book_val(book, gcol(last), row).t)
					last--;
				choose(row, last < 0 ? 0 : last, sh);
			}
			return 1;
		case XK_Prior: case XK_KP_Prior: case XK_Next: case XK_KP_Next: {
			int page = 0, room = grid->h - 60, d = k == XK_Prior || k == XK_KP_Prior ? -1 : 1, at = t->top;
			while (room > 0 && page < 500)
				room -= row_height(at + page < ROWS ? at + page : ROWS - 1), page++;
			page = page > 2 ? page - 1 : 1;
			t->top = t->top + d * page < t->frow ? t->frow : t->top + d * page >= ROWS ? ROWS - 1 : t->top + d * page;
			choose((sh ? t->ar : t->r) + d * page, sh ? t->ac : t->c, sh);
			return 1;
		}
		case XK_Delete: case XK_KP_Delete: cmd_clear(0); return 1;
		case XK_BackSpace: edit_begin_typing("", 0); return 1;
		case XK_F2: edit_open(0); return 1;
		case XK_Escape: ants_off(); if (painter_on()) cmd_painter(0); refresh(); return 1;
		default: break;
		}
	if (k == XK_space && (ctrl || sh)) {   /* (all of its column, or its row) */
		if (ctrl)
			t->ar = ROWS - 1, t->ac = chosen().c1, t->c = chosen().c0, t->r = 0;
		else
			t->ac = COLS - 1, t->ar = chosen().r1, t->r = chosen().r0, t->c = 0;
		refresh();
		return 1;
	}
	if (ctrl && (k == XK_a || k == XK_A)) {
		run(win, M_ALL);
		return 1;
	}
	if (ctrl && (k == XK_semicolon || k == XK_colon)) {   /* (today; now) */
		char b[64];
		int64_t f = formula_compile(book, "NOW()", 0, gcol(0), D_XLSX);
		int need = 0;
		Val v = f < 0 ? (Val){0} : formula_eval(book, &book->f[f], 0, gcol(0), &need);
		fmt_value(book, v, k == XK_colon || sh ? "hh:mm" : loc_date(), b, sizeof b, NULL);
		edit_begin_typing(b, (int)strlen(b));
		return 1;
	}
	if (ctrl || st & Mod1Mask || n <= 0 || (unsigned char)*s < 32 || *s == 127)
		return 0;
	if (k == XK_KP_Decimal || k == XK_KP_Separator) {   /* (the keypad's: the user's own decimal mark) */
		char d = loc_dec();
		edit_begin_typing(&d, 1);
	} else
		edit_begin_typing(s, n);
	return 1;
}

static int hook(XEvent *e)
{
	return palette_event(e) || edit_pop_event(e) || clip_event(e);
}

static void overlay(UiWindow *uw, Surface *s) { palette_draw(uw, s); }

int main(int argc, char **argv)
{
	ui_set_class("deskpad-sheet");
	if (ui_init()) {
		fprintf(stderr, "deskpad-sheet: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	int w, h;
	ui_screen_size(&w, &h);
	win = ui_window("Deskpad Sheet", w > 1040 ? 980 : w - 60, h > 780 ? 680 : h - 110, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-sheet");
	ui_main_window(win);
	win->on_resize = layout, win->on_close = closing, win->on_key = key, win->on_overlay = overlay;
	const struct lconv *lc = localeconv();
	snprintf(host.money, sizeof host.money, "%s", *lc->currency_symbol ? lc->currency_symbol : "$");

	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 10, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Insert"), _("Format"), _("Data"), _("Help")};
	ui_set_items(menubar, menus, 7);
	menubar->on_change = menubar_clicked;
	bar1 = tools_add(win, 0, row1, LEN(row1), &host), bar2 = tools_add(win, 0, row2, LEN(row2), &host);
	font_c = ui_add(win, UI_COMBO, 0, 0, 146, 21, "");
	nfamilies = fontpref_families(&families);
	ui_set_items(font_c, (const char *const *)families, nfamilies);
	font_c->on_change = font_chosen;
	size_c = ui_add(win, UI_COMBO, 0, 0, 46, 21, "");
	static const char *const sizes[] = {"8", "9", "10", "11", "12", "14", "16", "18", "20", "22", "24", "28", "36", "48", "72"};
	ui_set_items(size_c, sizes, LEN(sizes));
	size_c->on_change = size_chosen;
	fmt_c = ui_add(win, UI_COMBO, 0, 0, 112, 21, "");
	const char *const kinds[FMT_KINDS] = {_("General"), _("Number"), _("Currency"), _("Percentage"), _("Date"), _("Time"), _("Date and Time"), _("Scientific"), _("Fraction"), _("Text")};
	ui_set_items(fmt_c, kinds, FMT_KINDS);
	fmt_c->on_change = fmt_chosen;
	fbar = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	fbar->draw = fbar_draw, fbar->event = fbar_event;
	namebox = ui_add(win, UI_EDIT, 4, 0, 94, 21, "");
	namebox->on_activate = named;
	grid = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	grid->draw = grid_draw, grid->event = grid_event, grid->on_text = typed, grid->has_caret = 1, grid->keep_ltr = 1;
	grid_start();
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = status_draw, status->event = status_event;
	layout(win);
	win->focus = grid;
	new_doc();
	ui_show(win);
	if (argc > 1) {
		char real[PATH_MAX];
		open_path(realpath(argv[1], real) ? real : argv[1]);
	}
	recover_start("sheet", ".ods", keep_copy, unsaved, path, &lost_now);
	if (argc < 2)
		look_left();
	ui_run();
	cmds_closed();
	book_free(book);
	return 0;
}
