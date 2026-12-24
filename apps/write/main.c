/* Deskpad Write: documents (.odt, .docx, .rtf, text). Its window: the menus, the toolbars, the ruler and the status bar
 * round the pages; and the files it opens and saves. */
#include "../../common/browse.h"
#include "../../common/clip.h"
#include "../../common/config.h"
#include "../../common/fontpref.h"
#include "../../common/i18n.h"
#include "../../common/image.h"
#include "../../common/proof.h"
#include "../../common/recent.h"
#include "../works/print.h"
#include "../works/recover.h"
#include "util.h"
#include "write.h"
#include "../works/box.h"

#include <X11/keysym.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

Doc *doc;
UiWindow *win;
Widget *view, *ruler, *status;
int zoom = 100, text = BODY, at_end, marks;
Pos caret, anchor;
char path[PATH_MAX];

static Widget *menubar, *bar1, *bar2, *style_c, *font_c, *size_c;
static int kind = FILE_ODT, rulers = 1;
static unsigned accepted;
static int which;                        /* (goes up as each document is opened: a question about one isn't another's to answer) */
static char **families;
static int nfamilies, style_map[512], nstyles;
enum { BAR_H = 20, RULER_H = 22, STATUS_H = 21 };
#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))

static void run(UiWindow *uw, int id);
static void spelling(void);

/* ---------- the buttons and boxes ---------- */

static unsigned tool_state(int id);
static void tool_run(int id, int arrow, int times, int x, int y);
static ToolHost host = {.state = tool_state, .run = tool_run, .tip = status_tip, .fill = {255, 255, 0}, .color = {190, 0, 0}, .money = ""};

static const Tool row1[] = {{W_NEW, 0, N_("New")}, {W_OPEN, 0, N_("Open")}, {W_SAVE, 0, N_("Save")}, {W_SEP, 0, NULL}, {W_PRINT, 0, N_("Print")}, {W_PREVIEW, 0, N_("Print Preview")}, {W_SPELL, 0, N_("Spelling and Grammar")}, {W_FIND, 0, N_("Find")}, {W_SEP, 0, NULL},
	{W_CUT, 0, N_("Cut")}, {W_COPY, 0, N_("Copy")}, {W_PASTE, 0, N_("Paste")}, {W_PAINTER, 0, N_("Format Painter (double-click to keep it)")}, {W_SEP, 0, NULL}, {W_UNDO, 0, N_("Undo")}, {W_REDO, 0, N_("Redo")}, {W_SEP, 0, NULL},
	{W_TABLE, 0, N_("Table")}, {W_PICTURE, 0, N_("Picture")}, {W_LINK, 0, N_("Link")}, {W_SEP, 0, NULL}, {W_MARKS, 0, N_("Show Spaces and Paragraph Ends")}};
static const Tool row2[] = {{W_ROOM, 124, NULL}, {W_ROOM, 150, NULL}, {W_ROOM, 54, NULL}, {W_BOLD, 0, N_("Bold")}, {W_ITALIC, 0, N_("Italic")}, {W_UNDER, 0, N_("Underline")}, {W_SEP, 0, NULL}, {W_LEFT, 0, N_("Align Left")},
	{W_CENTER, 0, N_("Center")}, {W_RIGHT, 0, N_("Align Right")}, {W_JUSTIFY, 0, N_("Justify")}, {W_SEP, 0, NULL}, {W_NUMBERS, 0, N_("Numbered List")}, {W_BULLETS, 0, N_("Bulleted List")}, {W_OUTDENT, 0, N_("Decrease Indent")},
	{W_INDENT, 0, N_("Increase Indent")}, {W_SEP, 0, NULL}, {W_MARKER, 0, N_("Highlight")}, {W_COLOR, 0, N_("Font Color")}};

static unsigned tool_state(int id)
{
	const Look *l = &doc->look[pen()];
	const Set *s = set_of(caret.p);
	int a = s->rtl && s->align == A_START ? A_END : s->rtl && s->align == A_END ? A_START : s->align, k = s->list ? doc->list[s->list - 1].lv[0].kind : -1;
	switch (id) {
	case W_UNDO: return doc->undo ? 0 : TOOL_OFF;
	case W_REDO: return doc->redo ? 0 : TOOL_OFF;
	case W_CUT: case W_COPY: return chosen() ? 0 : TOOL_OFF;
	case W_PAINTER: return painter_on() ? TOOL_ON : 0;
	case W_MARKS: return marks ? TOOL_ON : 0;
	case W_BOLD: return l->flags & L_BOLD ? TOOL_ON : 0;
	case W_ITALIC: return l->flags & L_ITALIC ? TOOL_ON : 0;
	case W_UNDER: return l->flags & L_UNDER ? TOOL_ON : 0;
	case W_LEFT: return a == A_START ? TOOL_ON : 0;
	case W_CENTER: return a == A_CENTER ? TOOL_ON : 0;
	case W_RIGHT: return a == A_END ? TOOL_ON : 0;
	case W_JUSTIFY: return a == A_JUSTIFY ? TOOL_ON : 0;
	case W_BULLETS: return k == N_BULLET ? TOOL_ON : 0;
	case W_NUMBERS: return k > N_BULLET && k < N_NOTHING ? TOOL_ON : 0;
	default: return 0;
	}
}

static char tip_text[128];
void status_tip(const char *t)
{
	setf(tip_text, sizeof tip_text, "%s", t ? t : "");
	ui_damage(status);
}

static void marked(int c)
{
	if (c >= 0)
		host.fill = (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
	change_look((Change){.what = CH_BACK, .l = {.back = c < 0 ? AUTO_COLOR : (uint32_t)c}}, _("Highlight"));
}
static void colored(int c)
{
	if (c >= 0)
		host.color = (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
	change_look((Change){.what = CH_COLOR, .l = {.color = c < 0 ? AUTO_COLOR : (uint32_t)c}}, _("Font Color"));
}
static void shape_filled(int c) { if (drawn_now()) drawn_fill(drawn_now(), c); }
static void shape_lined(int c) { if (drawn_now()) drawn_line(drawn_now(), c); }
static void cell_filled(int c) { table_look(T_FILL, c < 0 ? AUTO_COLOR : (uint32_t)c); }
static void line_colored(int c) { table_look(T_LINE_COLOR, c < 0 ? 0 : (uint32_t)c); }

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVE_AS, M_PDF, M_PAGE, M_PREVIEW, M_PRINT, M_EXIT, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_PASTE_TEXT, M_DELETE, M_ALL, M_FIND, M_NEXT, M_REPLACE, M_RULER, M_MARKS, M_HEADER, M_FOOTER, M_BODY,
       M_BREAK, M_PICTURE, M_LINK, M_UNLINK, M_OPEN_LINK, M_SYMBOL, M_CONTENTS, M_FONT, M_PARA, M_STYLES, M_BULLETS, M_NUMBERS, M_LETTERS, M_ROMANS, M_NO_LIST, M_IN, M_OUT, M_BOLD, M_ITALIC, M_UNDER, M_STRIKE, M_SUP, M_SUB, M_PLAIN,
       M_LEFT, M_CENTER, M_RIGHT, M_JUSTIFY, M_GROW, M_SHRINK, M_COUNT, M_RECORD, M_CHANGE_NEXT, M_CHANGE_LAST, M_ACCEPT, M_REJECT, M_ACCEPT_ALL, M_REJECT_ALL, M_ABOUT, M_FIT,
       M_TABLE, M_ROW_UP, M_ROW_DOWN, M_COL_LEFT, M_COL_RIGHT, M_ROW_OUT, M_COL_OUT, M_TABLE_OUT, M_MERGE, M_SPLIT, M_EVEN, M_HEAD, M_CELL_FILL, M_LINE_COLOR, M_TOP, M_MIDDLE, M_BOTTOM, M_T_LEFT, M_T_CENTER, M_T_RIGHT,
       M_TEXT_BOX, M_S_RECT, M_S_ROUND, M_S_OVAL, M_S_LINE, M_S_ARROW, M_GO_LINE, M_GO_ROUND, M_GO_ABOVE, M_GO_FRONT, M_GO_BEHIND, M_S_FILL, M_S_LINES, M_FOOTNOTE, M_ENDNOTE,
       M_FIELD = 150, M_LINE = 170, M_ZOOM = 200, M_SPACING = 220, M_UNDO_N = 500, M_REDO_N = 700, M_GRID = 1000 };

static void tool_menu(int id, int x, int y)
{
	UiMenuItem m[24] = {{0}};
	int n = 0;
	if (id == W_UNDO || id == W_REDO)
		for (const char *t; n < 20 && (t = doc_undo_name(doc, id == W_REDO, n)); n++)
			m[n] = (UiMenuItem){.label = t, .id = (id == W_UNDO ? M_UNDO_N : M_REDO_N) + n + 1};
	else if (id == W_PASTE)
		m[n++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE}, m[n++] = (UiMenuItem){.label = _("Paste as Plain Text"), .id = M_PASTE_TEXT};
	if (n)
		ui_menu(win, m, n, x, y, run);
}

/* the table's button drops a grid down: as many rows and columns as are swept over */
static struct { int on, x, y, r, c; } sweep;
enum { SW = 18, SR = 8, SC = 10 };
static void sweep_draw(Surface *s)
{
	if (!sweep.on)
		return;
	int w = SC * SW + 8, h = SR * SW + 26;
	char t[48];
	fill(s->pm, sweep.x, sweep.y, w, h, C_FACE), bevel(s->pm, sweep.x, sweep.y, w, h, BEVEL_RAISED);
	for (int r = 0; r < SR; r++)
		for (int c = 0; c < SC; c++) {
			int in = r < sweep.r && c < sweep.c, x = sweep.x + 5 + c * SW, y = sweep.y + 5 + r * SW;
			fill(s->pm, x, y, SW - 2, SW - 2, C_SHADOW), fill(s->pm, x + 1, y + 1, SW - 4, SW - 4, in ? C_SELECT : C_WINDOW);
		}
	if (sweep.r)
		snprintf(t, sizeof t, "%d x %d", sweep.r, sweep.c);
	else
		snprintf(t, sizeof t, "%s", _("Another size..."));
	font_draw(ui_font(0), s, sweep.x + (w - font_width(ui_font(0), t, -1)) / 2, sweep.y + h - 8, C_TEXT, t, -1);
}
static int sweep_event(XEvent *e)
{
	if (!sweep.on || (e->type != MotionNotify && e->type != ButtonPress && e->type != ButtonRelease && e->type != KeyPress))
		return 0;
	if (e->type == KeyPress || e->xany.window != win->xwin) {
		if (e->type == MotionNotify)
			return 0;
		sweep.on = 0, ui_redraw(win);
		return e->type == KeyPress;
	}
	int x = (e->type == MotionNotify ? e->xmotion.x : e->xbutton.x) - sweep.x - 5, y = (e->type == MotionNotify ? e->xmotion.y : e->xbutton.y) - sweep.y - 5, in = x >= -5 && y >= -5 && x < SC * SW + 3 && y < SR * SW + 21;
	int c = in && y < SR * SW && y >= 0 && x >= 0 ? x / SW + 1 : 0, r = c ? y / SW + 1 : 0;
	c = c > SC ? 0 : c, r = c ? r : 0;
	if (r != sweep.r || c != sweep.c)
		sweep.r = r, sweep.c = c, ui_redraw(win);
	if (e->type == ButtonPress || (e->type == ButtonRelease && r)) {
		sweep.on = 0, ui_redraw(win);
		if (r)
			table_insert(r, c);
		else if (in)
			table_box();
	}
	return 1;
}

static void tool_run(int id, int arrow, int times, int x, int y)
{
	static const struct { int tool, menu; } as[] = {{W_NEW, M_NEW}, {W_OPEN, M_OPEN}, {W_SAVE, M_SAVE}, {W_PRINT, M_PRINT}, {W_PREVIEW, M_PREVIEW}, {W_FIND, M_FIND}, {W_CUT, M_CUT}, {W_COPY, M_COPY}, {W_PASTE, M_PASTE}, {W_UNDO, M_UNDO}, {W_REDO, M_REDO},
		{W_PICTURE, M_PICTURE}, {W_LINK, M_LINK}, {W_MARKS, M_MARKS}, {W_BOLD, M_BOLD}, {W_ITALIC, M_ITALIC}, {W_UNDER, M_UNDER}, {W_LEFT, M_LEFT}, {W_CENTER, M_CENTER}, {W_RIGHT, M_RIGHT}, {W_JUSTIFY, M_JUSTIFY},
		{W_BULLETS, M_BULLETS}, {W_NUMBERS, M_NUMBERS}, {W_INDENT, M_IN}, {W_OUTDENT, M_OUT}};
	const Look *l = &doc->look[pen()];
	win->focus = view;
	switch (id) {
	case W_PAINTER: painter(times > 1); return;
	case W_SPELL: spelling(); return;
	case W_TABLE:
		if (!table_fits()) {
			ui_message(_("Deskpad Write"), _("A table can't go inside another."));
			return;
		}
		sweep.on = 1, sweep.r = sweep.c = 0, sweep.x = tools_shown(bar1, 17) ? tools_x(bar1, 17) : win->w - SC * SW - 12, sweep.y = bar1->y + TOOLS_H - 2;
		ui_redraw(win);
		return;
	case W_MARKER:
		if (arrow)
			palette_open(win, tools_x(bar2, 17), bar2->y + TOOLS_H - 2, _("None"), l->back == AUTO_COLOR ? -1 : (int)l->back, marked);
		else
			marked(l->back != AUTO_COLOR && chosen() ? -1 : host.fill.r << 16 | host.fill.g << 8 | host.fill.b);
		return;
	case W_COLOR:
		if (arrow)
			palette_open(win, tools_x(bar2, 18), bar2->y + TOOLS_H - 2, _("Automatic"), l->color == AUTO_COLOR ? -1 : (int)l->color, colored);
		else
			colored(host.color.r << 16 | host.color.g << 8 | host.color.b);
		return;
	default: break;
	}
	if (arrow) {
		tool_menu(id, x, y);
		return;
	}
	for (int i = 0; i < LEN(as); i++)
		if (as[i].tool == id)
			run(win, as[i].menu);
}

static void font_chosen(Widget *w)
{
	win->focus = view;
	if (w->value >= 0) {
		Change c = {.what = CH_FONT};
		look_font(&c.l, w->items[w->value]);
		change_look(c, _("Font"));
	}
}
static void size_chosen(Widget *w)
{
	win->focus = view;
	if (w->value >= 0)
		change_look((Change){.what = CH_SIZE, .l = {.size = (uint16_t)(strtod(w->items[w->value], NULL) * 2 + 0.5)}}, _("Font Size"));
}
static void style_chosen(Widget *w)
{
	win->focus = view;
	if (w->value >= 0 && w->value < nstyles)
		style_apply(style_map[w->value]);
}

static void styles_show(void)
{
	static int seen = -1, had;
	static Doc *of;
	int used = 0, now = set_of(caret.p)->style;
	for (int i = 0; i < doc->nstyle; i++)
		used += doc->style[i].used;
	if (seen != doc->nstyle || had != used || of != doc) {
		const char *it[512];
		nstyles = 0;
		for (int i = 0; i < doc->nstyle && nstyles < 512; i++)
			if (i < ST_OWN || doc->style[i].used)
				style_map[nstyles] = i, it[nstyles++] = i < ST_OWN ? _(doc->style[i].name) : doc->style[i].name;
		ui_set_items(style_c, it, nstyles);
		seen = doc->nstyle, had = used, of = doc;
	}
	int v = -1;
	for (int i = 0; i < nstyles; i++)
		v = style_map[i] == now ? i : v;
	if (style_c->value != v)
		style_c->value = v, ui_damage(style_c);
}

/* ---------- the status bar ---------- */

static long words;                       /* (counted a moment after the typing stops) */
static void count_words(void *arg)
{
	(void)arg;
	long n = 0, letters = 0, plain = 0;
	for (int i = 0; i < doc->text[BODY].n; i++)
		count(&doc->text[BODY].p[i], 0, doc->text[BODY].p[i].n, &n, &letters, &plain);
	int in[500];
	for (int k = other_texts(in, LEN(in)) - 1; k >= 0; k--)
		for (int i = 0; i < doc->text[in[k]].n; i++)
			count(&doc->text[in[k]].p[i], 0, doc->text[in[k]].p[i].n, &n, &letters, &plain);
	if (n != words)
		words = n, ui_damage(status);
}

static void status_draw(Widget *w, Surface *s)
{
	Pixmap d = s->pm;
	BFont *f = ui_font(0);
	char t[3][96], n[32];
	int y = w->y + 2, h = w->h - 3, ty = y + (h - font_height(f)) / 2 + font_ascent(f), x = w->w - 70, pw[2];
	fill(d, w->x, w->y, w->w, w->h, C_FACE);
	bevel(d, x, y, w->w - x - 2, h, BEVEL_THIN_IN);
	snprintf(t[2], sizeof t[2], "%d%%", zoom ? zoom : (int)(scale() * 75 + 0.5));
	font_draw(f, s, x + 8, ty, C_TEXT, t[2], -1);
	for (int j = 0; j < 3; j++)
		fill(d, w->w - 18 + j, y + 7 + j, 5 - 2 * j, 1, C_TEXT);
	snprintf(t[0], sizeof t[0], _("Page %d of %d"), page_now() + 1, lay.pages);
	i18n_number(n, sizeof n, (double)words, 0);
	snprintf(t[1], sizeof t[1], _("Words: %s"), n);
	for (int i = 0; i < 2; i++)
		pw[i] = font_width(f, t[i], -1) + 16, pw[i] = pw[i] < 100 ? 100 : pw[i];
	for (int i = 1; i >= 0; i--) {
		x -= pw[i] + 2;
		bevel(d, x, y, pw[i], h, BEVEL_THIN_IN);
		font_draw(f, s, x + 8, ty, C_TEXT, t[i], -1);
	}
	bevel(d, 2, y, x - 4, h, BEVEL_THIN_IN);
	font_draw_fit(f, s, 8, ty, x - 16, C_TEXT, *tip_text ? tip_text : painter_on() ? _("Choose where these formats go") : is_margin(text) && text & 1 ? _("Header: double-click the page to go back to it") : is_margin(text) ? _("Footer: double-click the page to go back to it") : _("Ready"));
}

static const int zooms[] = {50, 75, 90, 100, 125, 150, 200};
static int zoom_items(UiMenuItem *m)
{
	static char t[7][8];
	for (int i = 0; i < 7; i++) {
		snprintf(t[i], sizeof t[i], "%d%%", zooms[i]);
		m[i] = (UiMenuItem){.label = t[i], .id = M_ZOOM + i, .radio = 1, .checked = zoom == zooms[i]};
	}
	m[7] = (UiMenuItem){.label = _("Page Width"), .id = M_FIT, .radio = 1, .checked = !zoom};
	return 8;
}

static int status_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		if (e->xbutton.x >= w->w - 70) {
			UiMenuItem m[8];
			int n = zoom_items(m), x, y;
			ui_root_off(w, w->w - 70, 0, &x, &y);
			ui_menu(win, m, n, x, y - ui_menu_height(m, n), run);
		} else if (e->xbutton.x > w->w - 180)
			count_box();
	}
	return 1;
}

void set_zoom(int z)
{
	zoom = z ? z < 25 ? 25 : z > 400 ? 400 : z : 0;
	in_sight();
	refresh();
}

/* ---------- the whole of it ---------- */

static const char *base_name(void)
{
	const char *b = strrchr(path, '/');
	return *path ? b ? b + 1 : path : _("Untitled");
}

static void update_title(void)
{
	static char was[PATH_MAX + 64];
	char t[PATH_MAX + 64];
	snprintf(t, sizeof t, "%s%s - Deskpad Write", doc_changed(doc) ? "*" : "", base_name());
	if (strcmp(t, was)) {
		snprintf(was, sizeof was, "%s", t);
		XStoreName(ui_display(), win->xwin, t);
		XChangeProperty(ui_display(), win->xwin, XInternAtom(ui_display(), "_NET_WM_NAME", False), XInternAtom(ui_display(), "UTF8_STRING", False), 8, PropModeReplace, (unsigned char *)t, (int)strlen(t));
	}
}

void state_changed(void)
{
	const Look *l = &doc->look[pen()];
	char b[32];
	static int seen = -1;
	static Doc *of;
	box_shows(font_c, l->font);
	snprintf(b, sizeof b, "%g", l->size / 2.0);
	box_shows(size_c, b);
	styles_show();
	if (seen != doc->edits || of != doc) {
		seen = doc->edits, of = doc, print_preview_again();
		ui_timer_cancel(count_words, NULL), ui_timer(500, count_words, NULL);
	}
	update_title();
	ui_damage(bar1), ui_damage(bar2), ui_damage(status);
	ui_damage(font_c), ui_damage(size_c), ui_damage(style_c);
}

static void layout(UiWindow *u)
{
	int y = BAR_H + 1;
	menubar->x = 0, menubar->y = 0, menubar->w = u->w, menubar->h = BAR_H;
	bar1->y = y, bar1->w = u->w, bar2->y = y + TOOLS_H, bar2->w = u->w;
	y += 2 * TOOLS_H;
	style_c->x = bar2->x + 6, font_c->x = style_c->x + 124, size_c->x = font_c->x + 150;
	style_c->y = font_c->y = size_c->y = bar2->y + 4;
	style_c->hidden = !tools_shown(bar2, 0), font_c->hidden = !tools_shown(bar2, 1), size_c->hidden = !tools_shown(bar2, 2);
	ruler->x = 0, ruler->y = y, ruler->w = u->w, ruler->h = RULER_H, ruler->hidden = !rulers;
	y += rulers ? RULER_H : 0;
	view->x = 0, view->y = y, view->w = u->w, view->h = u->h - y - STATUS_H;
	status->x = 0, status->y = u->h - STATUS_H, status->w = u->w, status->h = STATUS_H;
}

/* ---------- printing ---------- */

static int print_pages(void) { lay_out(doc); return lay.pages; }
static void print_size(int p, double *w, double *h) { (void)p, *w = doc->page.w, *h = doc->page.h; }
static void print_page(Paper *p, int page) { lay_out(doc), lay_draw(p, doc, page, -1); }
static const Prints *prints(void)
{
	static char t[256];
	static Prints p = {t, "Deskpad Write", print_pages, print_size, print_page, page_now, page_box, NULL};
	snprintf(t, sizeof t, "%.250s", *doc->title ? doc->title : base_name());
	return &p;
}

/* ---------- spelling and grammar ---------- */

/* (a place: its paragraph in the upper half, the byte in the lower) */
#define AT(p, a) ((long)((uint64_t)(p) << 32 | (uint32_t)(a)))
/* the page's paragraphs, and after them those of its shapes and notes, one after another: which one the i-th is (more: there's one after it) */
static Para *host_para(int i, int *t, int *p, int *more)
{
	int in[500], n = other_texts(in, LEN(in));
	*t = BODY, *p = i, *more = 1;
	for (int k = 0; *p >= doc->text[*t].n && k < n; k++)
		*p -= doc->text[*t].n, *t = in[k];
	if (*p >= doc->text[*t].n)
		*p = doc->text[*t].n - 1;
	if (*p == doc->text[*t].n - 1)
		*more = n > 0 && *t != in[n - 1];
	return &doc->text[*t].p[*p];
}
static int host_index(void)   /* (the caret's) */
{
	int in[500], n = other_texts(in, LEN(in)), i = 0;
	if (text >= TEXTS) {
		i = doc->text[BODY].n;
		for (int k = 0; k < n && in[k] != text; k++)
			i += doc->text[in[k]].n;
	}
	return i + first().p;
}
static char *host_text(void *arg, long pos, long *start, int *at, long *next, int *n)
{
	int i = pos < 0 ? 0 : (int)(pos >> 32), t, q, more;
	(void)arg;
	const Para *p = host_para(i, &t, &q, &more);
	*at = (int)(pos & 0xffffffff), *at = *at > p->n ? p->n : *at;
	*start = AT(i, 0), *next = more ? AT(i + 1, 0) : -1, *n = p->n;
	return strdup(rev_letters(doc, p));
}
static void host_show(void *arg, long start, int at, int len)
{
	int i, t, more;
	(void)arg, (void)host_para((int)(start >> 32), &t, &i, &more);
	if (text != t)
		text_go(t, -1);
	anchor = (Pos){i, at}, caret = (Pos){i, at + len}, at_end = 0;
	edit_closed(), moved();
}
static long host_replace(void *arg, long start, int at, int len, const char *with)
{
	host_show(arg, start, at, len);
	int i = caret.p;
	uint16_t k = para_look_at(para_at(i), at);
	int was = para_at(i)->n;
	edit_begin(doc, _("Spelling"));
	Pos a = text_delete(doc, text, first(), last());
	caret = anchor = *with ? text_insert(doc, text, a, with, (int)strlen(with), k) : a;
	edit_end(doc);
	moved();
	return para_at(i)->n - was;
}
static long host_caret(void *arg) { (void)arg; return text == BODY || text >= TEXTS ? AT(host_index(), first().at) : 0; }
static ProofHost proofs = {.text = host_text, .show = host_show, .replace = host_replace, .caret = host_caret};
static void spelling(void) { proof_dialog(&proofs); }
static void proof_news(void) { ui_damage(view); }

static void settings_path(char *p, size_t n)
{
	const char *c = getenv("XDG_CONFIG_HOME");
	if (c && *c == '/')
		snprintf(p, n, "%s/deskpad/write.conf", c);
	else
		snprintf(p, n, "%s/.config/deskpad/write.conf", getenv("HOME") ? getenv("HOME") : "/tmp");
}
static void settings_save(int kinds)
{
	char p[PATH_MAX];
	settings_path(p, sizeof p);
	config_make_dirs_for(p, 0755);
	FILE *f = fopen(p, "we");
	if (!f)
		return;
	fprintf(f, "spelling=%d\ngrammar=%d\nruler=%d\nmarks=%d\nzoom=%d\n", (kinds & PROOF_SPELL) != 0, (kinds & PROOF_GRAMMAR) != 0, rulers, marks, zoom);
	fclose(f);
}
static void settings_load(void)
{
	char p[PATH_MAX], l[80];
	int v, k = PROOF_SPELL;
	settings_path(p, sizeof p);
	FILE *f = fopen(p, "re");
	while (f && fgets(l, sizeof l, f)) {
		if (sscanf(l, "spelling=%d", &v) == 1) k = v ? k | PROOF_SPELL : k & ~PROOF_SPELL;
		else if (sscanf(l, "grammar=%d", &v) == 1) k = v ? k | PROOF_GRAMMAR : k & ~PROOF_GRAMMAR;
		else if (sscanf(l, "ruler=%d", &v) == 1) rulers = v != 0;
		else if (sscanf(l, "marks=%d", &v) == 1) marks = v != 0;
		else if (sscanf(l, "zoom=%d", &v) == 1) zoom = v < 0 || v > 400 || (v && v < 25) ? 100 : v;
	}
	if (f)
		fclose(f);
	proof_start(k, proof_news, settings_save);
}

/* ---------- files ---------- */

static void opened(Doc *d)
{
	painter(-1), boxes_closed(), print_closed(), file_browse_close(win), recover_done();
	sweep.on = 0, which++;
	doc_free(doc), lay_free();
	doc = d, accepted = 0, text = BODY, caret = anchor = (Pos){0, 0}, at_end = 0;
	edit_closed(), view_reset();
	lay_fields(*path ? base_name() : "", base_name());
	for (int i = 0; i < doc->text[BODY].n; i++)
		doc->style[doc->set[doc->text[BODY].p[i].set].style].used = 1;
	moved();
}

static void new_doc(void)
{
	Doc *d = doc_new();
	const char *f = "Liberation Sans";
	doc_styles(d, f);
	if (works_inches())
		d->page.w = 612, d->page.h = 792;
	for (int i = 0; i < TEXTS; i++) {
		Set s = d->style[ST_NORMAL].set;
		if (i)
			s.after = 0, s.line = 240;
		d->text[i].p[0].look = doc_look(d, &d->style[ST_NORMAL].look), d->text[i].p[0].set = doc_set(d, &s);
	}
	*path = 0, kind = FILE_ODT;
	opened(d);
}

static void open_path(const char *p)
{
	int k;
	Doc *d = file_load(p, &k);
	if (!d) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be opened."), p);
		ui_message(_("Deskpad Write"), t);
		return;
	}
	snprintf(path, sizeof path, "%s", d->broken ? "" : p);
	kind = k;
	if (!d->broken)
		recent_note(p, "Deskpad Write", "deskpad-write %f");
	opened(d);
	if (d->broken)   /* (not to be saved over what might still be mended) */
		ui_message(_("Deskpad Write"), _("The file is damaged: only what could be read of it is here. Saving asks for a new name, and the file stays as it is."));
}

/* a question that's waiting: which document it's about, and what a yes does */
typedef struct { int of, kind; void (*then)(void); char to[PATH_MAX]; } Asked;
static void ask(const char *t, Asked a, void (*answered)(int yes, void *arg))
{
	Asked *q = malloc(sizeof *q);
	if (!q)
		abort();
	*q = a, q->of = which;
	ui_confirm(_("Deskpad Write"), t, "dialog-warning", _("Yes"), _("No"), answered, q);
}

static void save_now(const char *to, int k)
{
	if (file_save(doc, to, k) != 0) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be saved."), to);
		ui_message(_("Deskpad Write"), t);
		return;
	}
	accepted |= file_loses(doc, k);
	snprintf(path, sizeof path, "%s", to);
	kind = k, doc_saved(doc, 1);
	recover_done();
	lay_fields(base_name(), base_name());
	recent_note(path, "Deskpad Write", "deskpad-write %f");
	refresh();
}
static void save_answered(int yes, void *arg)
{
	Asked *q = arg;
	if (yes && q->of == which)
		save_now(q->to, q->kind);
	free(q);
}

static void save_as_kind(const char *p, int k)
{
	static const struct { unsigned bit; const char *name; } what[] = {{LOST_LOOKS, N_("fonts, colors, pictures and how the text is set")}, {LOST_NOTES, N_("footnotes and endnotes")}, {LOST_COMMENTS, N_("comments")}, {LOST_SECTIONS, N_("columns, and parts with another page or header")},
		{LOST_DRAWN, N_("shapes and text boxes")}, {LOST_SHAPES, N_("charts, diagrams and equations")}, {LOST_CHANGES, N_("the record of changes (they're taken as made)")}, {LOST_FORMAT, N_("the record of changes in how things look (they're taken as made)")}, {LOST_MACROS, N_("macros")}, {LOST_TABLES, N_("tables inside tables (their text is kept)")},
		{LOST_FIELDS, N_("links to other places in it, and what works itself out, as cross-references do (their text is kept)")}};
	Asked q = {.kind = k};
	snprintf(q.to, sizeof q.to, "%s", p);
	unsigned lost = file_loses(doc, k) & ~accepted;
	char t[2000];
	int n = snprintf(t, sizeof t, "%s\n", _("Some of what's in this file can't be saved with it:"));
	int some = 0;
	for (int i = 0; i < LEN(what); i++)
		if (lost & what[i].bit)
			n += snprintf(t + n, sizeof t - (size_t)n, "\n    %s", _(what[i].name)), some = 1;
	if (!some) {
		save_now(q.to, k);
		return;
	}
	snprintf(t + n, sizeof t - (size_t)n, "\n\n%s", _("Save it without them?"));
	ask(t, q, save_answered);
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

static const char *const exts[FILE_KINDS] = {".odt", ".docx", ".rtf", ".txt"};
static int ends(const char *p, const char *e) { size_t n = strlen(p), l = strlen(e); return n >= l && !strcasecmp(p + n - l, e); }

static void save_as(void)
{
	char dir[PATH_MAX], name[NAME_MAX + 8];
	const char *types[FILE_KINDS] = {_("OpenDocument Text (*.odt)"), _("Word Document (*.docx)"), _("Rich Text (*.rtf)"), _("Plain Text (*.txt)")};
	place(dir, sizeof dir);
	if (*path) {
		const char *b = base_name(), *dot = strrchr(b, '.');
		int own = kind == FILE_DOCX && !ends(b, exts[kind]) && dot && dot != b;   /* (a template, or one with macros: what's saved isn't) */
		snprintf(name, sizeof name, "%.*s%s", own ? (int)(dot - b) : 255, b, own ? exts[kind] : "");
	} else {   /* (named after its first line) */
		const Para *p = &doc->text[BODY].p[0];
		int k = 0;
		for (int i = 0, e; i < p->n && k + (e = on_char(p->t, p->n, i, 0)) - i <= 60; i = e)
			if ((unsigned char)p->t[i] >= 32 && !strchr("/\\:*?\"<>|", p->t[i]) && strncmp(p->t + i, OBJECT, 3))
				memcpy(name + k, p->t + i, (size_t)(e - i)), k += e - i;
		while (k && name[k - 1] == ' ')
			k--;
		snprintf(name + k, sizeof name - (size_t)k, "%s%s", k ? "" : _("Document"), exts[kind]);
	}
	file_save_as(win, dir, name, types, exts, FILE_KINDS, kind, saved_as);
}

static void save(void)
{
	if (*path && (kind != FILE_DOCX || !(ends(path, ".docm") || ends(path, ".dotm") || ends(path, ".dotx"))))
		save_as_kind(path, kind);
	else
		save_as();
}

static void answered(int yes, void *arg)
{
	Asked *q = arg;
	if (yes && q->of == which)
		q->then();
	free(q);
}

static void unless_unsaved(void (*then)(void))
{
	if (doc_changed(doc))
		ask(_("The document has changes that haven't been saved. Go on without saving them?"), (Asked){.then = then}, answered);
	else
		then();
}

static void picked(const char *p) { if (p && *p) open_path(p); }
static void open_dialog(void)
{
	static const char *const exts[] = {".odt", ".docx", ".docm", ".rtf", ".txt", NULL};
	char dir[PATH_MAX];
	place(dir, sizeof dir);
	file_browse(win, dir, exts, "x-office-document", picked);
}
static void pic_picked(const char *p) { if (p && *p) insert_picture_file(p); }

/* ---- a copy of what's unsaved, for if we're cut off ---- */

static int keep_copy(const char *to) { return file_save(doc, to, FILE_ODT); }
static unsigned lost_now;
static long unsaved(void)
{
	lost_now = doc->lost;
	return doc_changed(doc) ? (long)doc->edits * 2 + 1 : 0;
}
static char left[PATH_MAX], left_of[PATH_MAX];
static unsigned left_lost;
static void look_left(void);
static void left_open(void)
{
	int k;
	Doc *d = file_load(left, &k);
	if (!d) {   /* (it stays: another go may do better) */
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be opened."), left);
		ui_message(_("Deskpad Write"), t);
		return;
	}
	recover_drop(left);
	snprintf(path, sizeof path, "%s", d->broken ? "" : left_of);
	const char *e = strrchr(left_of, '.');
	kind = !e ? FILE_ODT : !strcasecmp(e, ".docx") || !strcasecmp(e, ".docm") ? FILE_DOCX : !strcasecmp(e, ".rtf") ? FILE_RTF : !strcasecmp(e, ".txt") ? FILE_TXT : FILE_ODT;
	d->lost |= left_lost, doc_saved(d, 0);
	opened(d);
}
static void left_answer(int yes, void *arg)
{
	(void)arg;
	if (yes)
		unless_unsaved(left_open);
	else
		recover_drop(left), look_left();   /* (another, perhaps) */
}
static void look_left(void)
{
	char t[PATH_MAX + 200];
	if (!recover_look(left, sizeof left, left_of, sizeof left_of, &left_lost))
		return;
	const char *b = strrchr(left_of, '/');
	snprintf(t, sizeof t, _("Deskpad Write was cut off before \"%s\" was saved, but a copy of it was kept. Open the copy?"), *left_of ? b ? b + 1 : left_of : _("Untitled"));
	ui_confirm(_("Deskpad Write"), t, "dialog-question", _("Yes"), _("No"), left_answer, NULL);
}

static void quit(void)
{
	recover_done();
	settings_save(proof_kinds());
	proof_forget(win);
	clip_keep();
	ui_close(win);
}
static void closing(UiWindow *u) { (void)u, unless_unsaved(quit); }

/* ---------- the menus ---------- */

static void spaced(Set *s, const void *arg) { s->line = *(const int *)arg, s->spacing = SP_TIMES; }

static void run(UiWindow *uw, int id)
{
	static const int spaces[] = {240, 276, 360, 480};
	(void)uw;
	win->focus = view;
	if (proof_chosen(&proofs, id))
		return;
	if (id >= M_REDO_N) { undo(1, id - M_REDO_N); return; }
	if (id >= M_UNDO_N) { undo(0, id - M_UNDO_N); return; }
	if (id >= M_SPACING) { change_set(spaced, &spaces[id - M_SPACING], _("Line Spacing")); return; }
	if (id >= M_ZOOM) { set_zoom(zooms[id - M_ZOOM]); return; }
	if (id >= M_LINE) { table_look(T_LINE, (uint32_t)(id - M_LINE)); return; }
	if (id >= M_FIELD) { insert_field(id - M_FIELD); return; }
	switch (id) {
	case M_NEW: unless_unsaved(new_doc); break;
	case M_OPEN: unless_unsaved(open_dialog); break;
	case M_SAVE: save(); break;
	case M_SAVE_AS: save_as(); break;
	case M_PDF: {
		char dir[PATH_MAX];
		place(dir, sizeof dir);
		print_pdf(win, prints(), dir, NULL);
		break;
	}
	case M_PAGE: page_box(); break;
	case M_PREVIEW: print_preview(win, prints()); break;
	case M_PRINT: print_dialog(win, prints()); break;
	case M_EXIT: closing(win); break;
	case M_UNDO: undo(0, 1); break;
	case M_REDO: undo(1, 1); break;
	case M_CUT: copy(1); break;
	case M_COPY: copy(0); break;
	case M_PASTE: paste(0); break;
	case M_PASTE_TEXT: paste(1); break;
	case M_DELETE: cut_chosen(_("Delete")); break;
	case M_ALL: anchor = (Pos){0, 0}, caret = (Pos){cur()->n - 1, para_at(cur()->n - 1)->n}, at_end = 0, edit_closed(), refresh(); break;
	case M_FIND: find_box(0); break;
	case M_NEXT: find_next(0); break;
	case M_REPLACE: find_box(1); break;
	case M_RULER: rulers = !rulers, layout(win), ui_redraw(win); break;
	case M_MARKS: marks = !marks, refresh(); break;
	case M_HEADER: text_go(margin_text(doc, HEADER, page_now()), -1); break;
	case M_FOOTER: text_go(margin_text(doc, FOOTER, page_now()), -1); break;
	case M_BODY: text_go(BODY, -1); break;
	case M_BREAK: insert_break(); break;
	case M_PICTURE: {
		char dir[PATH_MAX];
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			place(dir, sizeof dir);
		file_browse(win, dir, image_exts, "image-x-generic", pic_picked);
		break;
	}
	case M_TEXT_BOX: drawn_insert(NULL); break;
	case M_S_RECT: case M_S_ROUND: case M_S_OVAL: case M_S_LINE: case M_S_ARROW: {
		static const char *const of[] = {"rect", "roundRect", "ellipse", "line", "arrow"};
		drawn_insert(of[id - M_S_RECT]);
		break;
	}
	case M_GO_LINE: case M_GO_ROUND: case M_GO_ABOVE: case M_GO_FRONT: case M_GO_BEHIND:
		if (drawn_now())
			drawn_go(drawn_now(), IN_LINE + id - M_GO_LINE);
		break;
	case M_S_FILL: case M_S_LINES: {
		int f = id == M_S_FILL, k = drawn_now();
		if (k)
			palette_open(win, view->x + 40, view->y + 20, f ? _("No Fill") : _("No Line"), f ? drawn_fill_now(k) : drawn_line_now(k), f ? shape_filled : shape_lined);
		break;
	}
	case M_FOOTNOTE: insert_note(0); break;
	case M_ENDNOTE: insert_note(1); break;
	case M_LINK: link_box(); break;
	case M_OPEN_LINK: follow_link(link_here()); break;
	case M_UNLINK: change_look((Change){.what = CH_LINK}, _("Remove Link")); break;
	case M_SYMBOL: symbol_box(); break;
	case M_CONTENTS: insert_contents(); break;
	case M_FONT: font_box(); break;
	case M_PARA: para_box(); break;
	case M_STYLES: style_box(); break;
	case M_BULLETS: list_toggle(N_BULLET); break;
	case M_NUMBERS: list_toggle(N_DECIMAL); break;
	case M_LETTERS: list_toggle(N_LOWER); break;
	case M_ROMANS: list_toggle(N_BIG_ROMAN); break;
	case M_NO_LIST: list_toggle(-1); break;
	case M_IN: indent(1); break;
	case M_OUT: indent(-1); break;
	case M_BOLD: toggle(L_BOLD, _("Bold")); break;
	case M_ITALIC: toggle(L_ITALIC, _("Italic")); break;
	case M_UNDER: toggle(L_UNDER, _("Underline")); break;
	case M_STRIKE: toggle(L_STRIKE, _("Strikethrough")); break;
	case M_SUP: toggle(L_SUP, _("Superscript")); break;
	case M_SUB: toggle(L_SUB, _("Subscript")); break;
	case M_PLAIN: change_look((Change){.what = CH_PLAIN}, _("Plain Text")); break;
	case M_LEFT: align(set_of(caret.p)->rtl ? A_END : A_START); break;
	case M_CENTER: align(A_CENTER); break;
	case M_RIGHT: align(set_of(caret.p)->rtl ? A_START : A_END); break;
	case M_JUSTIFY: align(A_JUSTIFY); break;
	case M_GROW: grow(1); break;
	case M_SHRINK: grow(-1); break;
	case M_COUNT: count_box(); break;
	case M_RECORD: doc->tracking = !doc->tracking, refresh(); break;
	case M_CHANGE_NEXT: case M_CHANGE_LAST:
		if (!rev_go(id == M_CHANGE_NEXT ? 1 : -1))
			ui_message(_("Deskpad Write"), _("There are no changes on record."));
		break;
	case M_ACCEPT: case M_REJECT: rev_do(id == M_ACCEPT); break;
	case M_ACCEPT_ALL: case M_REJECT_ALL: rev_do_all(id == M_ACCEPT_ALL); break;
	case M_FIT: set_zoom(0); break;
	case M_TABLE: table_box(); break;
	case M_ROW_UP: table_rows(-1); break;
	case M_ROW_DOWN: table_rows(1); break;
	case M_COL_LEFT: table_cols(-1); break;
	case M_COL_RIGHT: table_cols(1); break;
	case M_ROW_OUT: table_rows(0); break;
	case M_COL_OUT: table_cols(0); break;
	case M_TABLE_OUT: table_delete(); break;
	case M_MERGE: table_merge(); break;
	case M_SPLIT: table_split(); break;
	case M_EVEN: table_look(T_EVEN, 0); break;
	case M_HEAD: table_look(T_HEAD, 0); break;
	case M_CELL_FILL: case M_LINE_COLOR: {
		int fillc = id == M_CELL_FILL, t = in_table();
		if (t)
			palette_open(win, view->x + 40, view->y + 20, fillc ? _("No Fill") : _("Automatic"), fillc && cell_of(doc->table[t - 1], para_at(caret.p)->row, para_at(caret.p)->col)->fill != AUTO_COLOR ? (int)cell_of(doc->table[t - 1], para_at(caret.p)->row, para_at(caret.p)->col)->fill : -1,
			             fillc ? cell_filled : line_colored);
		break;
	}
	case M_TOP: case M_MIDDLE: case M_BOTTOM: table_look(T_VALIGN, (uint32_t)(id - M_TOP)); break;
	case M_T_LEFT: case M_T_CENTER: case M_T_RIGHT: table_look(T_ALIGN, (uint32_t)(id - M_T_LEFT)); break;
	case M_ABOUT: ui_message(_("About Deskpad Write"), _("Deskpad Write\n\nLetters, reports and other documents, part of Deskpad Works. It opens and saves OpenDocument (.odt), Word (.docx), rich text (.rtf) and plain text.")); break;
	default: break;
	}
}

static int table_items(UiMenuItem *m, int all)
{
	static UiMenuItem ins[4], del[3], va[3], ta[3], li[5];
	int t = in_table(), n = 0;
	const Table *o = t ? doc->table[t - 1] : NULL;
	const CellLook *k = o ? cell_of(o, para_at(caret.p)->row, para_at(caret.p)->col) : NULL;
	const char *const il[] = {_("Rows Above"), _("Rows Below"), _("Columns to the Left"), _("Columns to the Right")}, *const dl[] = {_("Rows"), _("Columns"), _("Table")}, *const vl[] = {_("Top"), _("Middle"), _("Bottom")}, *const tl[] = {_("Left"), _("Center"), _("Right")},
		*const ll[] = {_("None"), _("Thin"), _("Medium"), _("Thick"), _("Color...")};
	static const int lw[] = {0, 4, 8, 18};
	for (int i = 0; i < 4; i++)
		ins[i] = (UiMenuItem){.label = il[i], .id = M_ROW_UP + i};
	for (int i = 0; i < 3; i++) {
		del[i] = (UiMenuItem){.label = dl[i], .id = M_ROW_OUT + i};
		va[i] = (UiMenuItem){.label = vl[i], .id = M_TOP + i, .radio = 1, .checked = k && k->valign == i};
		ta[i] = (UiMenuItem){.label = tl[i], .id = M_T_LEFT + i, .radio = 1, .checked = o && o->align == i};
	}
	for (int i = 0; i < 4; i++)
		li[i] = (UiMenuItem){.label = ll[i], .id = M_LINE + lw[i], .radio = 1, .checked = o && o->line == lw[i]};
	li[4] = (UiMenuItem){.label = ll[4], .id = M_LINE_COLOR};
	if (all)
		m[n++] = (UiMenuItem){.label = _("Insert Table..."), .id = M_TABLE, .disabled = !table_fits()}, m[n++].separator = 1;
	m[n++] = (UiMenuItem){.label = _("Insert"), .sub = ins, .nsub = 4, .disabled = !t}, m[n++] = (UiMenuItem){.label = _("Delete"), .sub = del, .nsub = 3, .disabled = !t};
	m[n++].separator = 1;
	m[n++] = (UiMenuItem){.label = _("Merge Cells"), .id = M_MERGE, .disabled = !table_can_merge()}, m[n++] = (UiMenuItem){.label = _("Split Cells"), .id = M_SPLIT, .disabled = !k || (k->across < 2 && k->down < 2)};
	m[n++] = (UiMenuItem){.label = _("Columns All as Wide"), .id = M_EVEN, .disabled = !t};
	m[n++].separator = 1;
	m[n++] = (UiMenuItem){.label = _("Cell Color..."), .id = M_CELL_FILL, .disabled = !t}, m[n++] = (UiMenuItem){.label = _("Lines"), .sub = li, .nsub = 5, .disabled = !t};
	m[n++] = (UiMenuItem){.label = _("Text in the Cell"), .sub = va, .nsub = 3, .disabled = !t}, m[n++] = (UiMenuItem){.label = _("Table on the Page"), .sub = ta, .nsub = 3, .disabled = !t};
	m[n++] = (UiMenuItem){.label = _("First Row on Every Page"), .id = M_HEAD, .checked = o && o->head, .disabled = !t};
	return n;
}

static void menubar_clicked(Widget *w)
{
	const Look *l = &doc->look[pen()];
	const Set *s = set_of(caret.p);
	int k = s->list ? doc->list[s->list - 1].lv[0].kind : -1, sp = s->spacing == SP_TIMES ? s->line : 0, some = chosen(), a = s->align;
	const UiMenuItem file[] = {{.label = _("New\tCtrl+N"), .id = M_NEW}, {.label = _("Open...\tCtrl+O"), .id = M_OPEN}, {.label = _("Save\tCtrl+S"), .id = M_SAVE}, {.label = _("Save As..."), .id = M_SAVE_AS}, {.label = _("Save as PDF..."), .id = M_PDF},
		{.separator = 1}, {.label = _("Page Setup..."), .id = M_PAGE}, {.label = _("Print Preview"), .id = M_PREVIEW}, {.label = _("Print...\tCtrl+P"), .id = M_PRINT}, {.separator = 1}, {.label = _("Exit"), .id = M_EXIT}};
	const UiMenuItem edit[] = {{.label = _("Undo\tCtrl+Z"), .id = M_UNDO, .disabled = !doc->undo}, {.label = _("Redo\tCtrl+Y"), .id = M_REDO, .disabled = !doc->redo}, {.separator = 1}, {.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !some},
		{.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !some}, {.label = _("Paste\tCtrl+V"), .id = M_PASTE}, {.label = _("Paste as Plain Text\tCtrl+Shift+V"), .id = M_PASTE_TEXT}, {.label = _("Delete\tDel"), .id = M_DELETE, .disabled = !some}, {.separator = 1},
		{.label = _("Select All\tCtrl+A"), .id = M_ALL}, {.separator = 1}, {.label = _("Find...\tCtrl+F"), .id = M_FIND}, {.label = _("Find Next\tF3"), .id = M_NEXT}, {.label = _("Replace...\tCtrl+H"), .id = M_REPLACE}};
	UiMenuItem zm[8];
	int nz = zoom_items(zm);
	const UiMenuItem show[] = {{.label = _("Ruler"), .id = M_RULER, .checked = rulers}, {.label = _("Spaces and Paragraph Ends"), .id = M_MARKS, .checked = marks}, {.separator = 1},
		{.label = _("Page"), .id = M_BODY, .radio = 1, .checked = text == BODY}, {.label = _("Header"), .id = M_HEADER, .radio = 1, .checked = is_margin(text) && text & 1}, {.label = _("Footer"), .id = M_FOOTER, .radio = 1, .checked = is_margin(text) && !(text & 1)}, {.separator = 1}, {.label = _("Zoom"), .sub = zm, .nsub = nz}};
	const UiMenuItem fld[] = {{.label = _("Page Number"), .id = M_FIELD + FIELD_PAGE}, {.label = _("Number of Pages"), .id = M_FIELD + FIELD_PAGES}, {.label = _("Date"), .id = M_FIELD + FIELD_DATE}, {.label = _("Time"), .id = M_FIELD + FIELD_TIME},
		{.label = _("File Name"), .id = M_FIELD + FIELD_FILE}, {.label = _("Title"), .id = M_FIELD + FIELD_TITLE}};
	const UiMenuItem shp[] = {{.label = _("Rectangle"), .id = M_S_RECT}, {.label = _("Rounded Rectangle"), .id = M_S_ROUND}, {.label = _("Ellipse"), .id = M_S_OVAL}, {.label = _("Line"), .id = M_S_LINE}, {.label = _("Arrow"), .id = M_S_ARROW}};
	const UiMenuItem insert[] = {{.label = _("Page Break\tCtrl+Enter"), .id = M_BREAK, .disabled = text != BODY || at_table()}, {.separator = 1}, {.label = _("Picture..."), .id = M_PICTURE}, {.label = _("Text Box"), .id = M_TEXT_BOX, .disabled = text >= TEXTS}, {.label = _("Shape"), .sub = shp, .nsub = LEN(shp), .disabled = text >= TEXTS}, {.label = _("Table..."), .id = M_TABLE, .disabled = !table_fits()},
		{.label = _("Link...\tCtrl+K"), .id = M_LINK}, {.label = _("Symbol..."), .id = M_SYMBOL}, {.label = _("Field"), .sub = fld, .nsub = LEN(fld)}, {.separator = 1},
		{.label = _("Footnote"), .id = M_FOOTNOTE, .disabled = text != BODY}, {.label = _("Endnote"), .id = M_ENDNOTE, .disabled = text != BODY},
		{.label = contents_there() ? _("Bring the Table of Contents Up to Date") : _("Table of Contents"), .id = M_CONTENTS}};
	const UiMenuItem more[] = {{.label = _("Bold\tCtrl+B"), .id = M_BOLD, .checked = (l->flags & L_BOLD) != 0}, {.label = _("Italic\tCtrl+I"), .id = M_ITALIC, .checked = (l->flags & L_ITALIC) != 0}, {.label = _("Underline\tCtrl+U"), .id = M_UNDER, .checked = (l->flags & L_UNDER) != 0},
		{.label = _("Strikethrough"), .id = M_STRIKE, .checked = (l->flags & L_STRIKE) != 0}, {.label = _("Superscript\tCtrl+Shift+P"), .id = M_SUP, .checked = (l->flags & L_SUP) != 0}, {.label = _("Subscript\tCtrl+Shift+B"), .id = M_SUB, .checked = (l->flags & L_SUB) != 0}, {.separator = 1},
		{.label = _("Larger\tCtrl+]"), .id = M_GROW}, {.label = _("Smaller\tCtrl+["), .id = M_SHRINK}, {.separator = 1}, {.label = _("Plain Text\tCtrl+Space"), .id = M_PLAIN}};
	const UiMenuItem al[] = {{.label = _("Left\tCtrl+L"), .id = M_LEFT, .radio = 1, .checked = a == (s->rtl ? A_END : A_START)}, {.label = _("Center\tCtrl+E"), .id = M_CENTER, .radio = 1, .checked = a == A_CENTER}, {.label = _("Right\tCtrl+R"), .id = M_RIGHT, .radio = 1, .checked = a == (s->rtl ? A_START : A_END)},
		{.label = _("Justified\tCtrl+J"), .id = M_JUSTIFY, .radio = 1, .checked = a == A_JUSTIFY}};
	char more_than_one[16];
	snprintf(more_than_one, sizeof more_than_one, "1%s15", i18n_radix());
	const UiMenuItem ls[] = {{.label = _("Single"), .id = M_SPACING, .radio = 1, .checked = sp == 240}, {.label = more_than_one, .id = M_SPACING + 1, .radio = 1, .checked = sp == 276}, {.label = _("One and a half"), .id = M_SPACING + 2, .radio = 1, .checked = sp == 360},
		{.label = _("Double"), .id = M_SPACING + 3, .radio = 1, .checked = sp == 480}};
	const UiMenuItem li[] = {{.label = _("Bullets"), .id = M_BULLETS, .radio = 1, .checked = k == N_BULLET}, {.label = _("1. 2. 3."), .id = M_NUMBERS, .radio = 1, .checked = k == N_DECIMAL}, {.label = _("a) b) c)"), .id = M_LETTERS, .radio = 1, .checked = k == N_LOWER},
		{.label = _("I. II. III."), .id = M_ROMANS, .radio = 1, .checked = k == N_BIG_ROMAN}, {.label = _("None"), .id = M_NO_LIST, .radio = 1, .checked = k < 0}, {.separator = 1}, {.label = _("Increase Indent\tTab"), .id = M_IN}, {.label = _("Decrease Indent\tShift+Tab"), .id = M_OUT}};
	const UiMenuItem format[] = {{.label = _("Font...\tCtrl+D"), .id = M_FONT}, {.label = _("Paragraph..."), .id = M_PARA}, {.label = _("Styles..."), .id = M_STYLES}, {.separator = 1}, {.label = _("Text"), .sub = more, .nsub = LEN(more)}, {.label = _("Align"), .sub = al, .nsub = LEN(al)},
		{.label = _("Line Spacing"), .sub = ls, .nsub = LEN(ls)}, {.label = _("List"), .sub = li, .nsub = LEN(li)}};
	UiMenuItem table[20] = {{0}}, tools[16] = {{0}};
	int nt = table_items(table, 1), np = proof_tools(&proofs, tools);
	char said[160];
	int any = rev_any(doc), one = chosen() || rev_said(said, sizeof said);
	const UiMenuItem rec[] = {{.label = _("Record Changes"), .id = M_RECORD, .checked = doc->tracking}, {.separator = 1}, {.label = _("Next Change"), .id = M_CHANGE_NEXT, .disabled = !any}, {.label = _("Previous Change"), .id = M_CHANGE_LAST, .disabled = !any}, {.separator = 1},
		{.label = _("Accept Change"), .id = M_ACCEPT, .disabled = !any || !one}, {.label = _("Reject Change"), .id = M_REJECT, .disabled = !any || !one}, {.label = _("Accept All Changes"), .id = M_ACCEPT_ALL, .disabled = !any}, {.label = _("Reject All Changes"), .id = M_REJECT_ALL, .disabled = !any}};
	tools[np++].separator = 1, tools[np++] = (UiMenuItem){.label = _("Changes"), .sub = rec, .nsub = LEN(rec)}, tools[np++] = (UiMenuItem){.label = _("Word Count..."), .id = M_COUNT};
	const UiMenuItem help[] = {{.label = _("About Deskpad Write"), .id = M_ABOUT}};
	const struct { const UiMenuItem *m; int n; } all[] = {{file, LEN(file)}, {edit, LEN(edit)}, {show, LEN(show)}, {insert, LEN(insert)}, {format, LEN(format)}, {table, nt}, {tools, np}, {help, LEN(help)}};
	int i = w->value;
	if (i < 0 || i >= LEN(all))
		return;
	ui_menubar_open(w, all[i].m, all[i].n, run);
}

void context_menu(int x, int y)
{
	UiMenuItem m[48] = {{0}};
	int n = (text == BODY || text >= TEXTS) && !cells_chosen() && !drawn_chosen() ? proof_menu(&proofs, AT(host_index(), caret.at), m) : 0, k = drawn_now();
	const char *to = link_here();
	int link = *to != 0;
	m[n++] = (UiMenuItem){.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !chosen()}, m[n++] = (UiMenuItem){.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !chosen()}, m[n++] = (UiMenuItem){.label = _("Paste\tCtrl+V"), .id = M_PASTE};
	m[n++].separator = 1;
	char said[160];
	if (rev_said(said, sizeof said)) {   /* (a change: whose, and what's to become of it) */
		m[n++] = (UiMenuItem){.label = said, .id = 0, .disabled = 1}, m[n++] = (UiMenuItem){.label = _("Accept Change"), .id = M_ACCEPT}, m[n++] = (UiMenuItem){.label = _("Reject Change"), .id = M_REJECT};
		m[n++].separator = 1;
	}
	UiMenuItem go[5];
	if (k && drawn_put(k)) {
		const char *const how[] = {_("In Line with the Text"), _("On Both Sides"), _("Above and Below"), _("Under the Shape"), _("Over the Shape")};
		for (int i = 0; i < 5; i++)
			go[i] = (UiMenuItem){.label = how[i], .id = M_GO_LINE + i, .radio = 1, .checked = doc->drawn[k - 1]->go == i};
		m[n++] = (UiMenuItem){.label = _("Text Around It"), .sub = go, .nsub = 5};
		if (!drawn_is_line(k))
			m[n++] = (UiMenuItem){.label = _("Fill Color"), .id = M_S_FILL};
		m[n++] = (UiMenuItem){.label = _("Line Color"), .id = M_S_LINES};
		m[n++].separator = 1;
	}
	if (in_table()) {
		n += table_items(m + n, 0);
		m[n++].separator = 1;
	}
	m[n++] = (UiMenuItem){.label = _("Font...\tCtrl+D"), .id = M_FONT}, m[n++] = (UiMenuItem){.label = _("Paragraph..."), .id = M_PARA};
	if (link && *to != '#')
		m[n++] = (UiMenuItem){.label = _("Open Link"), .id = M_OPEN_LINK};
	m[n++] = (UiMenuItem){.label = link ? _("Edit Link...") : _("Link...\tCtrl+K"), .id = M_LINK};
	if (link && chosen())
		m[n++] = (UiMenuItem){.label = _("Remove Link"), .id = M_UNLINK};
	ui_menu(win, m, n, x, y, run);
}

static int key(UiWindow *u, KeySym k, unsigned st)
{
	(void)u;
	if (win->focus != view)
		return 0;
	int sh = (st & ShiftMask) != 0;
	if (k == XK_F3 && !(st & (ControlMask | Mod1Mask))) {
		find_next(sh);
		return 1;
	}
	if (k == XK_F7) {
		spelling();
		return 1;
	}
	if (!(st & ControlMask) || (st & Mod1Mask))
		return 0;
	if (k >= XK_A && k <= XK_Z)
		k += XK_a - XK_A;
	static const struct { KeySym k; int id, shifted; } keys[] = {{XK_n, M_NEW, 0}, {XK_o, M_OPEN, 0}, {XK_s, M_SAVE, M_SAVE_AS}, {XK_p, M_PRINT, M_SUP}, {XK_z, M_UNDO, M_REDO}, {XK_y, M_REDO, 0}, {XK_x, M_CUT, 0}, {XK_c, M_COPY, 0}, {XK_v, M_PASTE, M_PASTE_TEXT}, {XK_a, M_ALL, 0},
		{XK_f, M_FIND, 0}, {XK_h, M_REPLACE, 0}, {XK_b, M_BOLD, M_SUB}, {XK_i, M_ITALIC, 0}, {XK_u, M_UNDER, 0}, {XK_d, M_FONT, 0}, {XK_k, M_LINK, 0}, {XK_l, M_LEFT, M_BULLETS}, {XK_e, M_CENTER, 0}, {XK_r, M_RIGHT, 0}, {XK_j, M_JUSTIFY, 0},
		{XK_bracketright, M_GROW, 0}, {XK_bracketleft, M_SHRINK, 0}, {XK_m, M_IN, M_OUT}};
	for (int i = 0; i < LEN(keys); i++)
		if (keys[i].k == k) {
			run(win, sh && keys[i].shifted ? keys[i].shifted : keys[i].id);
			return 1;
		}
	if (k >= XK_0 && k <= XK_4) {   /* (Ctrl+1 to 4: the headings; 0: ordinary) */
		style_apply(k == XK_0 ? ST_NORMAL : ST_H1 + (int)(k - XK_1));
		return 1;
	}
	return 0;
}

static int hook(XEvent *e) { return palette_event(e) || sweep_event(e) || clip_event(e); }
static void overlay(UiWindow *u, Surface *s) { palette_draw(u, s), sweep_draw(s); }

int main(int argc, char **argv)
{
	ui_set_class("deskpad-write");
	if (ui_init()) {
		fprintf(stderr, "deskpad-write: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	lay.edits = -1;
	int w, h;
	ui_screen_size(&w, &h);
	win = ui_window("Deskpad Write", w > 1000 ? 920 : w - 60, h > 840 ? 760 : h - 90, 0);
	if (!win)
		return 1;
	proofs.owner = win;
	settings_load();
	ui_window_icon_named(win, "deskpad-write");
	ui_main_window(win);
	win->on_resize = layout, win->on_close = closing, win->on_key = key, win->on_overlay = overlay;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 10, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Insert"), _("Format"), _("Table"), _("Tools"), _("Help")};
	ui_set_items(menubar, menus, 8);
	menubar->on_change = menubar_clicked;
	bar1 = tools_add(win, 0, row1, LEN(row1), &host), bar2 = tools_add(win, 0, row2, LEN(row2), &host);
	style_c = ui_add(win, UI_COMBO, 0, 0, 120, 21, ""), style_c->on_change = style_chosen;
	font_c = ui_add(win, UI_COMBO, 0, 0, 146, 21, "");
	nfamilies = fontpref_families(&families);
	ui_set_items(font_c, (const char *const *)families, nfamilies), font_c->on_change = font_chosen;
	size_c = ui_add(win, UI_COMBO, 0, 0, 46, 21, "");
	ui_set_items(size_c, font_sizes, LEN(font_sizes)), size_c->on_change = size_chosen;
	ruler = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), ruler->draw = ruler_draw, ruler->event = ruler_event, ruler->keep_ltr = 1;
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = view_draw, view->event = view_event, view->on_text = typed, view->has_caret = 1, view->keep_ltr = 1;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), status->draw = status_draw, status->event = status_event;
	doc = doc_new();
	layout(win);
	win->focus = view;
	new_doc();
	ui_show(win);
	if (argc > 1) {
		char real[PATH_MAX];
		open_path(realpath(argv[1], real) ? real : argv[1]);
	}
	recover_start("write", ".odt", keep_copy, unsaved, path, &lost_now);
	if (argc < 2)
		look_left();
	ui_run();
	boxes_closed();
	doc_free(doc), lay_free();
	return 0;
}
