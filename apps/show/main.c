/* Deskpad Show: presentations (.odp, .pptx). Its window: the menus, the toolbars and the status bar round the slides; and
 * the files it opens and saves. */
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
#include "show.h"
#include "util.h"
#include "../works/box.h"

#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

Deck *deck;
UiWindow *win;
Widget *view, *panel, *notes, *status;
int zoom;
char path[PATH_MAX];

static Widget *menubar, *bar1, *bar2, *bar3, *font_c, *size_c, *split;
static int kind = DECK_ODP, panel_w = 190, notes_h = 76, panels = 1;
static unsigned accepted;
static char **families;
static int nfamilies;
enum { BAR_H = 20, STATUS_H = 21, SPLIT = 5 };
#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))

static void run(UiWindow *uw, int id);
static void spelling(void);

/* ---------- the buttons and boxes ---------- */

static unsigned tool_state(int id);
static void tool_run(int id, int arrow, int times, int x, int y);
static ToolHost host = {tool_state, tool_run, status_tip, {58, 110, 165}, {190, 0, 0}, {10, 36, 106}, ""};

static const Tool row1[] = {{W_NEW, 0, N_("New")}, {W_OPEN, 0, N_("Open")}, {W_SAVE, 0, N_("Save")}, {W_SEP, 0, NULL}, {W_PRINT, 0, N_("Print")}, {W_PREVIEW, 0, N_("Print Preview")}, {W_SPELL, 0, N_("Spelling and Grammar")}, {W_FIND, 0, N_("Find")}, {W_SEP, 0, NULL},
	{W_CUT, 0, N_("Cut")}, {W_COPY, 0, N_("Copy")}, {W_PASTE, 0, N_("Paste")}, {W_SEP, 0, NULL}, {W_UNDO, 0, N_("Undo")}, {W_REDO, 0, N_("Redo")}, {W_SEP, 0, NULL},
	{W_SLIDE, 0, N_("New Slide")}, {W_DESIGN, 0, N_("Design")}, {W_SEP, 0, NULL}, {W_TABLE, 0, N_("Table")}, {W_CHART, 0, N_("Chart")}, {W_PICTURE, 0, N_("Picture")}, {W_LINK, 0, N_("Link")}, {W_SEP, 0, NULL}, {W_PLAY, 0, N_("Start the show")}};
static const Tool row2[] = {{W_ROOM, 156, NULL}, {W_ROOM, 54, NULL}, {W_GROW, 0, N_("Larger letters")}, {W_SHRINK, 0, N_("Smaller letters")}, {W_BOLD, 0, N_("Bold")}, {W_ITALIC, 0, N_("Italic")}, {W_UNDER, 0, N_("Underline")}, {W_COLOR, 0, N_("Font Color")}, {W_SEP, 0, NULL}, {W_LEFT, 0, N_("Align Left")},
	{W_CENTER, 0, N_("Center")}, {W_RIGHT, 0, N_("Align Right")}, {W_JUSTIFY, 0, N_("Justify")}, {W_SEP, 0, NULL}, {W_NUMBERS, 0, N_("Numbered List")}, {W_BULLETS, 0, N_("Bulleted List")}, {W_OUTDENT, 0, N_("Decrease Indent")}, {W_INDENT, 0, N_("Increase Indent")}};
static const Tool row3[] = {{W_POINTER, 0, N_("Choose shapes")}, {W_SEP, 0, NULL}, {W_LINE, 0, N_("Line")}, {W_ARROW, 0, N_("Arrow")}, {W_BOX, 0, N_("Rectangle")}, {W_OVAL, 0, N_("Ellipse")}, {W_TEXTBOX, 0, N_("Text Box")}, {W_SHAPES, 0, N_("More shapes")}, {W_SEP, 0, NULL},
	{W_FILL, 0, N_("Fill Color")}, {W_PEN, 0, N_("Line Color")}, {W_WEIGHT, 0, N_("Line Style")}, {W_SHADOW, 0, N_("Shadow")}};

static unsigned tool_state(int id)
{
	const Look *l = look_now();
	const Set *s = set_now();
	int a = !s ? -1 : s->rtl && s->align == A_START ? A_END : s->rtl && s->align == A_END ? A_START : s->align, k = s && s->list ? deck->pool->list[s->list - 1].lv[0].kind : -1;
	unsigned none = l ? 0 : TOOL_OFF, some = nsel || in_text != IN_NONE ? 0 : TOOL_OFF, plain = nsel == 1 && shape_at(sel[0])->chart ? TOOL_OFF : 0;   /* (plain: nothing to fill or draw round) */
	switch (id) {
	case W_UNDO: return deck->nundo ? 0 : TOOL_OFF;
	case W_REDO: return deck->nredo ? 0 : TOOL_OFF;
	case W_CUT: case W_COPY: return marked() || (in_text == IN_NONE && nsel) || win->focus == panel ? 0 : TOOL_OFF;
	case W_LINK: return in_text != IN_NONE || (nsel == 1 && shape_at(sel[0])->kind == SH_SHAPE) ? 0 : TOOL_OFF;
	case W_BOLD: return none | (l && l->flags & L_BOLD ? TOOL_ON : 0);
	case W_ITALIC: return none | (l && l->flags & L_ITALIC ? TOOL_ON : 0);
	case W_UNDER: return none | (l && l->flags & L_UNDER ? TOOL_ON : 0);
	case W_GROW: case W_SHRINK: case W_COLOR: return none;
	case W_LEFT: return none | (a == A_START ? TOOL_ON : 0);
	case W_CENTER: return none | (a == A_CENTER ? TOOL_ON : 0);
	case W_RIGHT: return none | (a == A_END ? TOOL_ON : 0);
	case W_JUSTIFY: return none | (a == A_JUSTIFY ? TOOL_ON : 0);
	case W_BULLETS: return none | (in_text == IN_NOTES ? TOOL_OFF : 0) | (k == N_BULLET ? TOOL_ON : 0);
	case W_NUMBERS: return none | (in_text == IN_NOTES ? TOOL_OFF : 0) | (k > N_BULLET && k < N_NOTHING ? TOOL_ON : 0);
	case W_INDENT: case W_OUTDENT: return none;
	case W_POINTER: return stage_armed() < 0 ? TOOL_ON : 0;
	case W_LINE: return stage_armed() == SH_LINE && !strcmp(stage_geom(), "line") ? TOOL_ON : 0;
	case W_ARROW: return stage_armed() == SH_LINE && strcmp(stage_geom(), "line") ? TOOL_ON : 0;
	case W_BOX: return stage_armed() == SH_SHAPE && !strcmp(stage_geom(), "rect") ? TOOL_ON : 0;
	case W_OVAL: return stage_armed() == SH_SHAPE && !strcmp(stage_geom(), "ellipse") ? TOOL_ON : 0;
	case W_TEXTBOX: return stage_armed() == SH_SHAPE && !strcmp(stage_geom(), "text") ? TOOL_ON : 0;
	case W_FILL: case W_PEN: case W_WEIGHT: return some | plain;
	case W_SHADOW: return some | plain | (nsel && shape_at(sel[0])->shadow ? TOOL_ON : 0);
	default: return 0;
	}
}

static char tip_text[128];
void status_tip(const char *t)
{
	setf(tip_text, sizeof tip_text, "%s", t ? t : "");
	ui_damage(status);
}

static RGB rgb(int c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }
static uint32_t num_of(RGB c) { return (uint32_t)(c.r << 16 | c.g << 8 | c.b); }
static const Design *design(void) { return &deck->design[slide()->design]; }

static void colored(int c)
{
	if (c >= 0)
		host.color = rgb(c);
	change_look((Change){.what = CH_COLOR, .l = {.color = c < 0 ? design()->words : (uint32_t)c}}, _("Font Color"));
}
static void filled(int c)
{
	if (c >= 0)
		host.fill = rgb(c);
	fill_with(c < 0 ? (Paint){0} : paint_solid((uint32_t)c));
}
static void penned(int c)
{
	if (c >= 0)
		host.pen = rgb(c);
	line_with(c < 0 ? AUTO_COLOR : (uint32_t)c);
}

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVE_AS, M_PDF, M_PAGE, M_PREVIEW, M_PRINT, M_EXIT, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_PASTE_TEXT, M_DELETE, M_DUP, M_ALL, M_FIND, M_REPLACE, M_PANELS, M_FIT,
       M_TEXTBOX, M_PICTURE, M_TABLE, M_CHART, M_CHART_EDIT, M_LINK, M_OPEN_LINK, M_NUMBER, M_DATE, M_BOLD, M_ITALIC, M_UNDER, M_STRIKE, M_SUP, M_SUB, M_GROW, M_SHRINK, M_LEFT, M_CENTER, M_RIGHT, M_JUSTIFY, M_BULLETS, M_NUMBERS, M_LETTERS, M_ROMANS, M_NO_LIST, M_IN, M_OUT,
       M_TOP, M_MIDDLE, M_BOTTOM, M_FIT_NONE, M_FIT_SHRINK, M_FIT_GROW, M_WRAP, M_FRONT, M_FORWARD, M_BACKWARD, M_BACK, M_AL_LEFT, M_AL_MID, M_AL_RIGHT, M_AL_TOP, M_AL_VMID, M_AL_BOTTOM, M_AL_ACROSS, M_AL_DOWN, M_FLIPX, M_FLIPY, M_PLACE,
       M_S_NEW, M_S_DUP, M_S_DEL, M_S_HIDE, M_S_CUT, M_S_COPY, M_S_PASTE, M_DESIGN, M_BACKGROUND, M_TURN, M_PLAY, M_PLAY_HERE, M_ABOUT,
       M_ROW_UP, M_ROW_DOWN, M_COL_LEFT, M_COL_RIGHT, M_ROW_OUT, M_COL_OUT, M_MERGE, M_SPLIT,
       M_LAYOUT = 150, M_NEW_LAY = 160, M_WEIGHT = 170, M_DASH = 185, M_TIP = 190, M_SPACING = 200, M_ZOOM = 210, M_SHAPE = 300, M_UNDO_N = 500, M_REDO_N = 700 };

static const struct { const char *name, *geom[12]; int line; } groups[] = {
	{N_("Lines"), {"line", "straightConnector1", "bentConnector3", "curvedConnector3"}, 1},
	{N_("Basic Shapes"), {"rect", "roundRect", "ellipse", "triangle", "rtTriangle", "diamond", "parallelogram", "trapezoid", "pentagon", "hexagon", "octagon", "plus"}, 0},
	{N_("Block Arrows"), {"rightArrow", "leftArrow", "upArrow", "downArrow", "leftRightArrow", "upDownArrow", "chevron", "homePlate"}, 0},
	{N_("Stars and Callouts"), {"star4", "star5", "star6", "star8", "star16", "wedgeRectCallout", "wedgeRoundRectCallout", "wedgeEllipseCallout", "cloud"}, 0},
	{N_("Other Shapes"), {"donut", "frame", "can", "cube", "heart", "sun", "moon", "lightningBolt", "smileyFace", "pie", "leftBrace", "rightBrace"}, 0},
};

/* the shapes' button drops them all down, drawn; one's taken, then drawn on the slide */
static struct { int on, x, y, lit; } shelf;
enum { CELL = 26, SHELF_COLS = 12, SHELF_HEAD = 16 };
static int shelf_h(void) { return LEN(groups) * (CELL + SHELF_HEAD) + 8; }
static int shelf_w(void) { return SHELF_COLS * CELL + 8; }

static void shelf_draw(Surface *s)
{
	if (!shelf.on)
		return;
	int x = shelf.x, y = shelf.y, w = shelf_w(), h = shelf_h();
	fill(s->pm, x, y, w, h, C_FACE), bevel(s->pm, x, y, w, h, BEVEL_RAISED);
	for (int g = 0; g < LEN(groups); g++) {
		int gy = y + 4 + g * (CELL + SHELF_HEAD);
		font_draw(ui_font(1), s, x + 7, gy + 12, C_TEXT, _(groups[g].name), -1);
		for (int i = 0; i < SHELF_COLS && groups[g].geom[i]; i++) {
			int cx = x + 4 + i * CELL, cy = gy + SHELF_HEAD;
			if (shelf.lit == g * SHELF_COLS + i)
				fill(s->pm, cx, cy, CELL, CELL, C_SELECT);
			Shape o = shape_new(groups[g].line ? SH_LINE : SH_SHAPE, 0, 0, 16, 14);
			snprintf(o.geom, sizeof o.geom, "%s", groups[g].geom[i]);
			o.fill = groups[g].line || geom_open(o.geom) ? (Paint){0} : paint_solid(shelf.lit == g * SHELF_COLS + i ? 0xffffff : 0xdfe7f5), o.line = shelf.lit == g * SHELF_COLS + i && groups[g].line ? 0xffffff : 0x0a246a, o.line_w = 1;
			if (i == 1 && groups[g].line)
				o.tip1 = TIP_OPEN;
			if (strstr(o.geom, "Callout"))
				o.h = 10;
			draw_upright_begin(s, cx, cy, CELL, CELL);
			Paper *p = paper_screen(s, cx + 5, cy + 6, 1);
			shape_draw(p, deck, &o, 0, 0);
			paper_free(p), draw_upright(s, cx, cy, CELL, CELL);
		}
	}
}

static int shelf_event(XEvent *e)
{
	if (!shelf.on || (e->type != MotionNotify && e->type != ButtonPress && e->type != ButtonRelease && e->type != KeyPress))
		return 0;
	if (e->type == KeyPress || e->xany.window != win->xwin) {
		if (e->type == MotionNotify)
			return 0;
		shelf.on = 0, ui_redraw(win);
		return e->type == KeyPress;
	}
	int x = (e->type == MotionNotify ? e->xmotion.x : e->xbutton.x) - shelf.x - 4, y = (e->type == MotionNotify ? e->xmotion.y : e->xbutton.y) - shelf.y - 4, in = x >= 0 && y >= 0 && x < SHELF_COLS * CELL && y < shelf_h() - 8;
	int g = in ? y / (CELL + SHELF_HEAD) : -1, i = in ? x / CELL : 0, hit = in && g < LEN(groups) && y % (CELL + SHELF_HEAD) >= SHELF_HEAD && groups[g].geom[i] ? g * SHELF_COLS + i : -1;
	if (hit != shelf.lit)
		shelf.lit = hit, ui_redraw(win);
	if (e->type == ButtonPress) {
		if (hit >= 0 || !in)
			shelf.on = 0, ui_redraw(win);
		if (hit >= 0)
			stage_arm(groups[g].line ? SH_LINE : SH_SHAPE, groups[g].geom[i], groups[g].line && i == 1);
	}
	return 1;
}

/* the table's: a grid, as many rows and columns as are swept over */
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
			table_in(r, c);
		else if (in)
			table_box();
	}
	return 1;
}

static const float weights[] = {0.25f, 0.5f, 0.75f, 1, 1.5f, 2.25f, 3, 4.5f, 6};
static int weight_items(UiMenuItem *m)
{
	static char t[9][24];
	const Shape *s = nsel ? shape_at(sel[0]) : NULL;
	const char *const dash[] = {_("Solid"), _("Dashes"), _("Dots")}, *const tip[] = {_("No arrows"), _("Arrow at the end"), _("Arrow at the start"), _("Arrows at both ends")};
	int n = 0;
	for (int i = 0; i < 9; i++) {
		char v[16];
		snprintf(v, sizeof v, "%g", (double)weights[i]);
		if (strchr(v, '.'))
			*strchr(v, '.') = *i18n_radix();
		snprintf(t[i], sizeof t[i], "%s %s", v, _("pt")), m[n++] = (UiMenuItem){.label = t[i], .id = M_WEIGHT + i, .radio = 1, .checked = s && fabsf((s->table ? s->table->line / 8.0f : s->line_w) - weights[i]) < 0.05f};
	}
	m[n++].separator = 1;
	for (int i = 0; i < 3; i++)
		m[n++] = (UiMenuItem){.label = dash[i], .id = M_DASH + i, .radio = 1, .checked = s && s->dash == i};
	if (s && s->kind == SH_LINE) {
		m[n++].separator = 1;
		for (int i = 0; i < 4; i++)
			m[n++] = (UiMenuItem){.label = tip[i], .id = M_TIP + i, .radio = 1, .checked = (s->tip1 != 0) + 2 * (s->tip0 != 0) == i};
	}
	return n;
}

static int layout_items(UiMenuItem *m, int from, int now)
{
	const char *const t[LAY_KINDS] = {_("Title Slide"), _("Title and Text"), _("Title and Two Texts"), _("Title Only"), _("Blank")};
	for (int i = 0; i < LAY_KINDS; i++)
		m[i] = (UiMenuItem){.label = t[i], .id = from + i, .radio = now >= 0, .checked = now == i};
	return LAY_KINDS;
}

static void tool_menu(int id, int x, int y)
{
	UiMenuItem m[24] = {{0}};
	int n = 0;
	if (id == W_UNDO || id == W_REDO) {
		const State *s = id == W_UNDO ? deck->undo : deck->redo;
		int k = id == W_UNDO ? deck->nundo : deck->nredo;
		for (; n < 20 && n < k; n++)
			m[n] = (UiMenuItem){.label = s[k - 1 - n].what, .id = (id == W_UNDO ? M_UNDO_N : M_REDO_N) + n + 1};
	} else if (id == W_PASTE)
		m[n++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE}, m[n++] = (UiMenuItem){.label = _("Paste as Plain Text"), .id = M_PASTE_TEXT};
	else if (id == W_SLIDE)
		n = layout_items(m, M_NEW_LAY, -1);
	else if (id == W_WEIGHT)
		n = weight_items(m);
	if (n)
		ui_menu(win, m, n, x, id == W_WEIGHT ? y - ui_menu_height(m, n) - TOOLS_H : y, run);
}

static void shadowed(Shape *s, const void *arg) { if (s->kind != SH_CHART) s->shadow = *(const uint8_t *)arg; }

static void tool_run(int id, int arrow, int times, int x, int y)
{
	static const struct { int tool, menu; } as[] = {{W_NEW, M_NEW}, {W_OPEN, M_OPEN}, {W_SAVE, M_SAVE}, {W_PRINT, M_PRINT}, {W_PREVIEW, M_PREVIEW}, {W_FIND, M_FIND}, {W_CUT, M_CUT}, {W_COPY, M_COPY}, {W_PASTE, M_PASTE}, {W_UNDO, M_UNDO}, {W_REDO, M_REDO},
		{W_PICTURE, M_PICTURE}, {W_CHART, M_CHART}, {W_LINK, M_LINK}, {W_BOLD, M_BOLD}, {W_ITALIC, M_ITALIC}, {W_UNDER, M_UNDER}, {W_LEFT, M_LEFT}, {W_CENTER, M_CENTER}, {W_RIGHT, M_RIGHT}, {W_JUSTIFY, M_JUSTIFY},
		{W_BULLETS, M_BULLETS}, {W_NUMBERS, M_NUMBERS}, {W_INDENT, M_IN}, {W_OUTDENT, M_OUT}, {W_SLIDE, M_S_NEW}, {W_DESIGN, M_DESIGN}, {W_PLAY, M_PLAY}, {W_GROW, M_GROW}, {W_SHRINK, M_SHRINK}};
	const Look *l = look_now();
	const Shape *s = nsel ? shape_at(sel[0]) : NULL;
	(void)times;
	switch (id) {
	case W_SPELL: spelling(); return;
	case W_TABLE:
		sweep.on = 1, sweep.r = sweep.c = 0, sweep.x = tools_shown(bar1, 19) ? tools_x(bar1, 19) : win->w - SC * SW - 12, sweep.y = bar1->y + TOOLS_H - 2;
		ui_redraw(win);
		return;
	case W_POINTER: stage_arm(-1, NULL, 0); return;
	case W_LINE: stage_arm(SH_LINE, "line", 0); return;
	case W_ARROW: stage_arm(SH_LINE, "straightConnector1", 1); return;
	case W_BOX: stage_arm(SH_SHAPE, "rect", 0); return;
	case W_OVAL: stage_arm(SH_SHAPE, "ellipse", 0); return;
	case W_TEXTBOX: stage_arm(SH_SHAPE, "text", 0); return;
	case W_SHAPES:
		shelf.on = 1, shelf.lit = -1, shelf.x = tools_x(bar3, 7), shelf.y = bar3->y - shelf_h() + 2;
		if (shelf.x + shelf_w() > win->w)
			shelf.x = win->w - shelf_w();
		shelf.x = shelf.x < 0 ? 0 : shelf.x, shelf.y = shelf.y < 0 ? 0 : shelf.y;
		ui_redraw(win);
		return;
	case W_SHADOW: {
		uint8_t on = !(s && s->shadow);
		change_shapes(shadowed, &on, _("Shadow"));
		return;
	}
	case W_COLOR:
		if (arrow)
			palette_open(win, tools_x(bar2, 7), bar2->y + TOOLS_H - 2, _("Automatic"), l ? (int)(l->color & 0xffffff) : -1, colored);
		else
			colored((int)num_of(host.color));
		return;
	case W_FILL:
		if (arrow)
			palette_open(win, tools_x(bar3, 9), bar3->y - 190, _("No Fill"), s && s->fill.kind == PAINT_SOLID ? (int)s->fill.c : -1, filled);
		else
			filled((int)num_of(host.fill));
		return;
	case W_PEN:
		if (arrow)
			palette_open(win, tools_x(bar3, 10), bar3->y - 190, _("No Line"), s && s->line != AUTO_COLOR ? (int)s->line : -1, penned);
		else
			penned((int)num_of(host.pen));
		return;
	case W_WEIGHT: tool_menu(id, x, y); return;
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
	win->focus = in_text == IN_NOTES ? notes : view;
	if (w->value >= 0) {
		Change c = {.what = CH_FONT};
		look_font(&c.l, w->items[w->value]);
		change_look(c, _("Font"));
	}
}
static void size_chosen(Widget *w)
{
	win->focus = in_text == IN_NOTES ? notes : view;
	if (w->value >= 0 && *w->items[w->value])
		change_look((Change){.what = CH_SIZE, .l = {.size = (uint16_t)(strtod(w->items[w->value], NULL) * 2 + 0.5)}}, _("Font Size"));
}

/* ---------- the status bar ---------- */

static void status_draw(Widget *w, Surface *s)
{
	Pixmap d = s->pm;
	BFont *f = ui_font(0);
	char t[2][96];
	int y = w->y + 2, h = w->h - 3, ty = y + (h - font_height(f)) / 2 + font_ascent(f), x = w->w - 70, pw;
	fill(d, w->x, w->y, w->w, w->h, C_FACE);
	bevel(d, x, y, w->w - x - 2, h, BEVEL_THIN_IN);
	snprintf(t[1], sizeof t[1], "%d%%", (int)(stage_scale() * 75 + 0.5));
	font_draw(f, s, x + 8, ty, C_TEXT, t[1], -1);
	for (int j = 0; j < 3; j++)
		fill(d, w->w - 18 + j, y + 7 + j, 5 - 2 * j, 1, C_TEXT);
	snprintf(t[0], sizeof t[0], _("Slide %d of %d"), deck->at + 1, deck->n);
	pw = font_width(f, t[0], -1) + 16, pw = pw < 100 ? 100 : pw, x -= pw + 2;
	bevel(d, x, y, pw, h, BEVEL_THIN_IN), font_draw(f, s, x + 8, ty, C_TEXT, t[0], -1);
	const char *n = design()->name;
	for (int k = 0; k < deck_ndesigns(); k++)
		if (!strcmp(design_name(k), n))
			n = _(design_name(k));
	x -= 132, bevel(d, x, y, 130, h, BEVEL_THIN_IN), font_draw_fit(f, s, x + 8, ty, 116, C_TEXT, n);
	bevel(d, 2, y, x - 4, h, BEVEL_THIN_IN);
	font_draw_fit(f, s, 8, ty, x - 16, C_TEXT, *tip_text ? tip_text : stage_armed() >= 0 ? _("Drag on the slide to draw it, or click") : in_text == IN_NOTES ? _("Notes: seen when they're printed, not in the show") : _("Ready"));
}

static const int zooms[] = {33, 50, 66, 75, 100, 150, 200};
static int zoom_items(UiMenuItem *m)
{
	static char t[7][8];
	for (int i = 0; i < 7; i++) {
		snprintf(t[i], sizeof t[i], "%d%%", zooms[i]);
		m[i] = (UiMenuItem){.label = t[i], .id = M_ZOOM + i, .radio = 1, .checked = zoom == zooms[i]};
	}
	m[7] = (UiMenuItem){.label = _("Fit in the window"), .id = M_FIT, .radio = 1, .checked = !zoom};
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
		}
	}
	return 1;
}

void set_zoom(int z)
{
	zoom = z ? z < 10 ? 10 : z > 400 ? 400 : z : 0;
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
	snprintf(t, sizeof t, "%s%s - Deskpad Show", deck->changed ? "*" : "", base_name());
	if (strcmp(t, was)) {
		snprintf(was, sizeof was, "%s", t);
		XStoreName(ui_display(), win->xwin, t);
		XChangeProperty(ui_display(), win->xwin, XInternAtom(ui_display(), "_NET_WM_NAME", False), XInternAtom(ui_display(), "UTF8_STRING", False), 8, PropModeReplace, (unsigned char *)t, (int)strlen(t));
	}
}

void refresh(void)
{
	static int seen = -1;
	static Deck *of;
	char b[32] = "";
	if (!deck || !deck->n)
		return;
	for (int i = 0; i < nsel; i++)   /* (what's gone isn't chosen) */
		if (sel[i] >= slide()->n)
			sel[i--] = sel[--nsel];
	if (in_text >= slide()->n)
		in_text = IN_NONE;
	const Look *l = look_now();
	if (l) {
		snprintf(b, sizeof b, "%g", l->size / 2.0);
		box_shows(font_c, l->font), box_shows(size_c, b);
	}
	font_c->disabled = size_c->disabled = !l;
	if (seen != deck->serial || of != deck)
		seen = deck->serial, of = deck, print_preview_again();
	update_title();
	ui_damage(view), ui_damage(panel), ui_damage(notes), ui_damage(status), ui_damage(bar1), ui_damage(bar2), ui_damage(bar3), ui_damage(font_c), ui_damage(size_c);
}

static void layout(UiWindow *u)
{
	int y = BAR_H + 1, left = panels ? panel_w : 0, foot = u->h - STATUS_H - TOOLS_H;
	left = left > u->w / 2 ? u->w / 2 : left;
	menubar->x = 0, menubar->y = 0, menubar->w = u->w, menubar->h = BAR_H;
	bar1->y = y, bar1->w = u->w, bar2->y = y + TOOLS_H, bar2->w = u->w, y += 2 * TOOLS_H;
	font_c->x = bar2->x + 6, size_c->x = font_c->x + 156, font_c->y = size_c->y = bar2->y + 4;
	font_c->hidden = !tools_shown(bar2, 0), size_c->hidden = !tools_shown(bar2, 1);
	int nh = panels ? notes_h : 0;
	nh = nh > (foot - y) / 2 ? (foot - y) / 2 : nh;
	panel->x = 0, panel->y = y, panel->w = left, panel->h = foot - y, panel->hidden = !panels;
	view->x = left + (panels ? SPLIT : 0), view->y = y, view->w = u->w - view->x, view->h = foot - y - nh - (panels ? SPLIT : 0);
	notes->x = view->x, notes->y = view->y + view->h + SPLIT, notes->w = view->w, notes->h = nh, notes->hidden = !panels;
	split->x = 0, split->y = y, split->w = u->w, split->h = foot - y, split->hidden = !panels;
	bar3->y = foot, bar3->w = u->w;
	status->x = 0, status->y = u->h - STATUS_H, status->w = u->w, status->h = STATUS_H;
}

/* the bars between the panes: dragged (the widget's under the others: only they show) */
static void split_draw(Widget *w, Surface *s) { fill(s->pm, w->x, w->y, w->w, w->h, C_FACE); }
static int split_event(Widget *w, XEvent *e)
{
	static int held;
	static Cursor c[2];
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y;
	if (!c[0])
		c[0] = XCreateFontCursor(ui_display(), XC_sb_h_double_arrow), c[1] = XCreateFontCursor(ui_display(), XC_sb_v_double_arrow);
	if (e->type == LeaveNotify && !held) {
		XUndefineCursor(ui_display(), win->xwin);
		return 1;
	}
	if (e->type == MotionNotify && !held)
		XDefineCursor(ui_display(), win->xwin, c[x > view->x]);
	if (e->type == ButtonPress && e->xbutton.button == Button1)
		held = x < view->x ? 1 : 2;
	else if (e->type == ButtonRelease)
		held = 0;
	else if (e->type == MotionNotify && held) {
		if (held == 1)
			panel_w = x < 90 ? 90 : x > win->w / 2 ? win->w / 2 : x;
		else
			notes_h = w->y + w->h - y < 28 ? 28 : w->y + w->h - y;
		layout(win), ui_redraw(win);
	}
	return 1;
}

/* ---------- printing ---------- */

static double paper_w(void) { return works_inches() ? 612 : 595.3; }
static double paper_h(void) { return works_inches() ? 792 : 841.9; }

static int print_pages(void) { return paper_kind < 2 ? deck->n : (deck->n + paper_kind - 1) / paper_kind; }
static void print_size(int p, double *w, double *h)
{
	(void)p;
	int across = !paper_kind && deck->w > deck->h;
	*w = across ? paper_h() : paper_w(), *h = across ? paper_w() : paper_h();
}

static void slide_on(Paper *p, int i, double x, double y, double w, double h, int edge)   /* (as big as it goes in there) */
{
	double k = fmin(w / deck->w, h / deck->h), W = deck->w * k, H = deck->h * k;
	x += (w - W) / 2, y += (h - H) / 2;
	paper_push(p, x, y, k, 0, deck->w, deck->h);
	if (!paper_on_screen(p))
		paper_clip(p, 0, 0, deck->w, deck->h);
	slide_draw(p, deck, deck->slide[i], i, 0);
	paper_pop(p);
	if (edge) {
		const double q[] = {x, y, x + W, y, x + W, y + H, x, y + H};
		paper_lines(p, q, 4, 1, 0.5, (RGB){0, 0, 0});
	}
}

static void print_page(Paper *p, int page)
{
	double w, h, m = 28;
	print_size(page, &w, &h);
	if (!paper_kind) {
		slide_on(p, page, m / 2, m / 2, w - m, h - m, 0);
		return;
	}
	if (paper_kind == 1) {
		const Text *x = &deck->slide[page]->notes;
		double sh = fmin((w - 4 * m) * deck->h / deck->w, h * 0.45), y = m * 1.5 + sh + 24, W = w - 4 * m, need = 0, k = 1;
		slide_on(p, page, 2 * m, m * 1.5, W, sh, 1);
		for (int pass = 0; pass < 2; pass++) {
			double at_ = 0;
			for (int i = 0; i < x->n; i++) {
				const Laid *l = lay_alone(deck->pool, &x->p[i], (float)(W / k), page, "");
				for (int j = 0; j < l->nline; at_ += l->line[j++].h)
					if (pass) {
						paper_push(p, 2 * m, y, k, 0, 0, 0);
						lay_line_draw(p, deck->pool, &x->p[i], l, j, 0, (float)at_, page, 0);
						paper_pop(p);
					}
			}
			need = at_;
			if (!pass && need > h - y - m * 2)   /* (too long for the page: smaller) */
				k = fmax((h - y - m * 2) / need, 0.4), k = sqrt(k) > 0.8 ? k : k * 1.1;
		}
	} else {
		int cols = paper_kind == 6 ? 2 : 1, rows = paper_kind == 6 ? 3 : paper_kind;
		double cw = (w - 2 * m) / cols, ch = (h - 3 * m) / rows, sw = paper_kind == 3 ? cw * 0.48 : cw - 16;
		for (int i = 0; i < paper_kind; i++) {
			int n = page * paper_kind + i;
			double x = m + i % cols * cw, y = m + i / cols * ch;
			if (n >= deck->n)
				break;
			slide_on(p, n, x + 8, y + 10, sw, ch - 20, 1);
			for (int j = 0; paper_kind == 3 && j < 7; j++)   /* (room to write beside each) */
				paper_line(p, x + sw + 24, y + 30 + j * (ch - 50) / 7, w - m - 8, y + 30 + j * (ch - 50) / 7, 0.5, LINE_SOLID, (RGB){150, 150, 150});
		}
	}
	char t[16];
	Face *f = face_of("Liberation Sans", 0, 0);
	snprintf(t, sizeof t, "%d", page + 1);
	paper_text(p, f, 9, w - m - face_width(f, 9, t, (int)strlen(t)), h - m / 2 - 2, (RGB){90, 90, 90}, t, -1);
}
static int print_here(void) { return paper_kind < 2 ? deck->at : deck->at / paper_kind; }
static int pdf_pages(void) { return deck->n; }
static void pdf_size(int p, double *w, double *h) { (void)p, *w = deck->w, *h = deck->h; }
static void pdf_page(Paper *p, int page) { slide_draw(p, deck, deck->slide[page], page, 0); }

static const Prints *prints(int pdf)
{
	static char t[256];
	static Prints paper_ = {t, "Deskpad Show", print_pages, print_size, print_page, print_here, page_box, NULL}, file = {t, "Deskpad Show", pdf_pages, pdf_size, pdf_page, print_here, page_box, NULL};
	leave_text();
	snprintf(t, sizeof t, "%.250s", *deck->title ? deck->title : base_name());
	return pdf ? &file : &paper_;
}

/* ---------- spelling and grammar ---------- */

/* (a place: which paragraph of all the slides' in the upper half, the byte in the lower) */
#define AT(p, a) ((long)((uint64_t)(p) << 32 | (uint32_t)(a)))
static const Para *para_of(int n, int *si, int *sh, int *pi)
{
	for (int i = 0; i < deck->n; i++)
		for (int k = 0; k <= deck->slide[i]->n; k++) {
			const Text *t = k < deck->slide[i]->n ? &deck->slide[i]->s[k].text : &deck->slide[i]->notes;
			if (n < t->n) {
				*si = i, *sh = k < deck->slide[i]->n ? k : IN_NOTES, *pi = n;
				return &t->p[n];
			}
			n -= t->n;
		}
	return NULL;
}
static int number_of(int si, int sh, int pi)
{
	int n = 0;
	for (int i = 0; i < deck->n; i++)
		for (int k = 0; k <= deck->slide[i]->n; k++) {
			if (i == si && k == (sh == IN_NOTES ? deck->slide[i]->n : sh))
				return n + pi;
			n += k < deck->slide[i]->n ? deck->slide[i]->s[k].text.n : deck->slide[i]->notes.n;
		}
	return n;
}
static char *host_text(void *arg, long pos, long *start, int *at_, long *next, int *n)
{
	int i = pos < 0 ? 0 : (int)(pos >> 32), a, b, c;
	const Para *p = para_of(i, &a, &b, &c);
	(void)arg;
	if (!p)
		i = 0, p = para_of(0, &a, &b, &c);
	*at_ = (int)(pos & 0xffffffff), *at_ = *at_ > p->n ? p->n : *at_;
	*start = AT(i, 0), *next = para_of(i + 1, &a, &b, &c) ? AT(i + 1, 0) : -1, *n = p->n;
	return strdup(p->t);
}
static void host_show(void *arg, long start, int at_, int len)
{
	int si, sh, pi;
	(void)arg;
	if (!para_of((int)(start >> 32), &si, &sh, &pi))
		return;
	if (si != deck->at)
		slide_go(si);
	if (sh == IN_NOTES) {
		if (in_text != IN_NOTES)
			leave_text(), nsel = 0, in_text = IN_NOTES;
	} else if (in_text != sh)
		enter_text(sh, 0);
	anchor = (Pos){pi, at_}, caret = (Pos){pi, at_ + len}, at_end = 0, pen_set(0xffff);
	refresh();
}
static long host_replace(void *arg, long start, int at_, int len, const char *with)
{
	host_show(arg, start, at_, len);
	if (in_text == IN_NONE)
		return 0;
	int pi = first().p, was = words()->p[pi].n;
	uint16_t k = para_look_at(&words()->p[pi], at_);
	deck_begin(deck, _("Spelling"));
	Pos a = first(), b = last();
	Text *t = words_own();
	caret = anchor = text_out(t, a, b);
	if (*with)
		caret = anchor = text_in(t, caret, with, (int)strlen(with), k);
	deck_end(deck);
	words_changed();
	return words()->p[pi].n - was;
}
static long host_caret(void *arg) { (void)arg; return in_text == IN_NONE ? AT(number_of(deck->at, 0, 0), 0) : AT(number_of(deck->at, in_text, first().p), first().at); }
static ProofHost proofs = {.text = host_text, .show = host_show, .replace = host_replace, .caret = host_caret};
static void spelling(void) { proof_dialog(&proofs); }
static void proof_news(void) { if (deck) ui_damage(view); }

static void settings_path(char *p, size_t n)
{
	const char *c = getenv("XDG_CONFIG_HOME");
	if (c && *c == '/')
		snprintf(p, n, "%s/deskpad/show.conf", c);
	else
		snprintf(p, n, "%s/.config/deskpad/show.conf", getenv("HOME") ? getenv("HOME") : "/tmp");
}
static void settings_save(int kinds)
{
	char p[PATH_MAX];
	settings_path(p, sizeof p);
	config_make_dirs_for(p, 0755);
	FILE *f = fopen(p, "we");
	if (!f)
		return;
	fprintf(f, "spelling=%d\ngrammar=%d\npanels=%d\npanel=%d\nnotes=%d\n", (kinds & PROOF_SPELL) != 0, (kinds & PROOF_GRAMMAR) != 0, panels, panel_w, notes_h);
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
		else if (sscanf(l, "panels=%d", &v) == 1) panels = v != 0;
		else if (sscanf(l, "panel=%d", &v) == 1) panel_w = v < 90 || v > 2000 ? 190 : v;
		else if (sscanf(l, "notes=%d", &v) == 1) notes_h = v < 28 || v > 2000 ? 76 : v;
	}
	if (f)
		fclose(f);
	proof_start(k, proof_news, settings_save);
}

/* ---------- files ---------- */

static int let_go = -1;                  /* (deck->serial when it was said that its changes needn't be saved) */
static int asked;                        /* (goes up with each question about saving, and with each document: an old one's answer is nobody's) */

static void opened(Deck *d)
{
	play_stop(), stage_let_go();
	boxes_closed(), print_closed(), file_browse_close(win), recover_done(), asked++;
	in_text = IN_NONE, nsel = 0;
	copied_forget(), deck_free(deck), panel_forget(), let_go = -1;
	deck = d, accepted = 0;
	lay_fields(*path ? base_name() : "", base_name());
	stage_reset(), panel_only(0), panel_show(0);
	stage_arm(-1, NULL, 0);
	refresh();
}

static void new_deck(void)
{
	Deck *d = deck_new();
	deckfile_ends(d);
	*path = 0, kind = DECK_ODP;
	opened(d);
}

static const struct { unsigned bit; const char *name; } lost_names[] = {{LOST_MOTION, N_("things that move within a slide")}, {LOST_CHARTS, N_("charts and what's from other programs")}, {LOST_MEDIA, N_("sound and video")}, {LOST_SMART, N_("diagrams")}, {LOST_NOTE, N_("comments")}, {LOST_CODE, N_("macros")}, {LOST_OTHER, N_("equations and pictures of a kind that isn't shown")},
	{LOST_HIDDEN, N_("hidden shapes")}, {LOST_LINKS, N_("links on shapes, or to other slides")}, {LOST_CELLS, N_("tables that are too big, or whose lines aren't all alike")}, {LOST_DAMAGED, N_("parts of the file that are damaged")}};

static int lost_list(unsigned lost, char *t, size_t size)
{
	int some = 0;
	size_t n = strlen(t);
	for (int i = 0; i < LEN(lost_names); i++)
		if (lost & lost_names[i].bit)
			n += (size_t)snprintf(t + n, size - n, "\n    %s", _(lost_names[i].name)), some = 1;
	return some;
}

static void open_path(const char *p)
{
	int k;
	Deck *d = deckfile_load(p, &k);
	char t[PATH_MAX + 64];
	if (!d) {
		snprintf(t, sizeof t, _("%s couldn't be opened."), p);
		ui_message(_("Deskpad Show"), t);
		return;
	}
	snprintf(path, sizeof path, "%s", p);
	kind = k;
	recent_note(p, "Deskpad Show", "deskpad-show %f");
	opened(d);
	unsigned unseen = deck->lost & (LOST_CHARTS | LOST_SMART | LOST_MEDIA | LOST_OTHER | LOST_DAMAGED);   /* (what isn't on the slides, though the file has it) */
	if (unseen) {
		snprintf(t, sizeof t, "%s\n", _("Some of what's in this file can't be shown:"));
		if (lost_list(unseen, t, sizeof t))
			ui_message(_("Deskpad Show"), t);
	}
}

static char save_to[PATH_MAX];
static int save_kind;

static void save_now(int yes, void *arg)
{
	if (!yes || (int)(intptr_t)arg != asked)
		return;
	if (deckfile_save(deck, save_to, save_kind) != 0) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be saved."), save_to);
		ui_message(_("Deskpad Show"), t);
		return;
	}
	accepted |= deck->lost;
	snprintf(path, sizeof path, "%s", save_to);
	kind = save_kind, deck->changed = 0;
	recover_done();
	lay_fields(base_name(), base_name());
	recent_note(path, "Deskpad Show", "deskpad-show %f");
	refresh();
}

static void save_as_kind(const char *p, int k)
{
	char t[1500];
	snprintf(save_to, sizeof save_to, "%s", p), save_kind = k, asked++;
	snprintf(t, sizeof t, "%s\n", _("Some of what's in this file can't be saved with it:"));
	if (!lost_list(deck->lost & ~accepted, t, sizeof t)) {
		save_now(1, (void *)(intptr_t)asked);
		return;
	}
	size_t n = strlen(t);
	snprintf(t + n, sizeof t - n, "\n\n%s", _("Save it without them?"));
	ui_confirm(_("Deskpad Show"), t, "dialog-warning", _("Yes"), _("No"), save_now, (void *)(intptr_t)asked);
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
	char dir[PATH_MAX], name[NAME_MAX + 8], words_[256] = "";
	const char *types[DECK_KINDS] = {_("OpenDocument Presentation (*.odp)"), _("PowerPoint Presentation (*.pptx)")};
	static const char *const exts[DECK_KINDS] = {".odp", ".pptx"};
	place(dir, sizeof dir);
	if (*path)
		snprintf(name, sizeof name, "%.255s", base_name());
	else {   /* (named after its first title) */
		int k = 0;
		for (int i = 0; i < deck->slide[0]->n && !*words_; i++)
			shape_words(&deck->slide[0]->s[i], words_, 61);
		for (int i = 0; words_[i]; i++)
			if (!strchr("/\\:*?\"<>|", words_[i]))
				name[k++] = words_[i];
		while (k && name[k - 1] == ' ')
			k--;
		snprintf(name + k, sizeof name - (size_t)k, "%s.odp", k ? "" : _("Presentation"));
	}
	file_save_as(win, dir, name, types, exts, DECK_KINDS, kind, saved_as);
}

static void save(void)
{
	leave_text();
	if (*path)
		save_as_kind(path, kind);
	else
		save_as();
}

static void unless_unsaved(void (*then)(void));

typedef struct { void (*then)(void); int doc, serial; } Question;
static void answered(int yes, void *arg)
{
	Question q = *(Question *)arg;
	free(arg);
	if (yes && q.doc == asked && q.serial == deck->serial)
		let_go = deck->serial, q.then();
	else if (yes)   /* (more was done meanwhile, or it's another document) */
		unless_unsaved(q.then);
}

static void unless_unsaved(void (*then)(void))
{
	if (!deck->changed) {
		then();
		return;
	}
	Question *q = malloc(sizeof *q);
	if (!q)
		abort();
	*q = (Question){then, asked, deck->serial};
	ui_confirm(_("Deskpad Show"), _("The document has changes that haven't been saved. Go on without saving them?"), "dialog-warning", _("Yes"), _("No"), answered, q);
}

static char to_open[PATH_MAX];
static void open_it(void) { open_path(to_open); }
static void picked(const char *p)
{
	if (!p || !*p)
		return;
	snprintf(to_open, sizeof to_open, "%s", p);
	if (let_go == deck->serial)   /* (said before the file was looked for) */
		open_it();
	else
		unless_unsaved(open_it);
}
static void open_dialog(void)
{
	static const char *const exts[] = {".odp", ".otp", ".pptx", ".pptm", ".ppsx", ".potx", NULL};
	char dir[PATH_MAX];
	place(dir, sizeof dir);
	file_browse(win, dir, exts, "x-office-presentation", picked);
}
static void pic_picked(const char *p) { if (p && *p) picture_file(p); }

/* ---- a copy of what's unsaved, for if we're cut off ---- */

static int keep_copy(const char *to) { return deckfile_save(deck, to, DECK_PPTX); }
static unsigned lost_now;
static long unsaved(void)
{
	lost_now = deck->lost;
	return deck->changed ? (long)deck->serial * 2 + 1 : 0;
}
static char left[PATH_MAX], left_of[PATH_MAX];
static unsigned left_lost;
static void look_left(void);
static void open_left(void)
{
	int k;
	Deck *d = deckfile_load(left, &k);
	if (!d) {   /* (kept: it's all there is of it) */
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be opened."), left);
		ui_message(_("Deskpad Show"), t);
		return;
	}
	recover_drop(left);
	snprintf(path, sizeof path, "%s", left_of);
	const char *e = strrchr(path, '.');
	kind = e && !strncasecmp(e, ".pp", 3) ? DECK_PPTX : DECK_ODP;
	d->lost |= left_lost, d->changed = 1;
	opened(d);
}
static void left_answer(int yes, void *arg)
{
	(void)arg;
	if (yes)
		unless_unsaved(open_left);
	else
		recover_drop(left), look_left();
}
static void look_left(void)
{
	char t[PATH_MAX + 200];
	if (!recover_look(left, sizeof left, left_of, sizeof left_of, &left_lost))
		return;
	const char *b = strrchr(left_of, '/');
	snprintf(t, sizeof t, _("Deskpad Show was cut off before \"%s\" was saved, but a copy of it was kept. Open the copy?"), *left_of ? b ? b + 1 : left_of : _("Untitled"));
	ui_confirm(_("Deskpad Show"), t, "dialog-question", _("Yes"), _("No"), left_answer, NULL);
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
static void valigned(Shape *s, const void *arg)
{
	int v = *(const int *)arg;
	s->valign = (uint8_t)v;
	for (int i = 0; s->table && i < s->table->rows * s->table->cols; i++)
		s->table->cell[i].valign = (uint8_t)v;
}
static void fitted(Shape *s, const void *arg) { if (s->kind == SH_SHAPE) s->fit = (uint8_t)*(const int *)arg; }
static void wrapped(Shape *s, const void *arg) { (void)arg; if (s->kind == SH_SHAPE) s->wrap = !s->wrap; }
static void weighed(Shape *s, const void *arg)
{
	float w = *(const float *)arg;
	if (s->table)
		s->table->line = (int16_t)(w * 8);
	else if (s->kind != SH_CHART) {
		s->line_w = w;
		if (s->line == AUTO_COLOR)
			s->line = num_of(host.pen);
	}
}
static void dashed(Shape *s, const void *arg) { s->dash = (uint8_t)*(const int *)arg; }
static void tipped(Shape *s, const void *arg)
{
	int v = *(const int *)arg;
	if (s->kind == SH_LINE)
		s->tip1 = v & 1 ? TIP_ARROW : 0, s->tip0 = v & 2 ? TIP_ARROW : 0;
}
static void flipped(Shape *s, const void *arg) { if (!s->table && !s->chart) *(*(const int *)arg ? &s->flipy : &s->flipx) ^= 1; }

static char *menu_link;                  /* (the link the open menu's for: the pointer's off it by the time it's chosen) */

static void run(UiWindow *uw, int id)
{
	static const int spaces[] = {216, 240, 288, 360, 480};
	int in_panel = win->focus == panel;
	(void)uw;
	if (proof_chosen(&proofs, id))
		return;
	if (id >= M_REDO_N) { undo(1, id - M_REDO_N); return; }
	if (id >= M_UNDO_N) { undo(0, id - M_UNDO_N); return; }
	if (id >= M_ZOOM) { set_zoom(zooms[id - M_ZOOM]); return; }
	if (id >= M_SPACING) { change_set(spaced, &spaces[id - M_SPACING], _("Line Spacing")); return; }
	if (id >= M_TIP) { change_shapes(tipped, &(int){id - M_TIP}, _("Line Style")); return; }
	if (id >= M_DASH) { change_shapes(dashed, &(int){id - M_DASH}, _("Line Style")); return; }
	if (id >= M_WEIGHT) { change_shapes(weighed, &weights[id - M_WEIGHT], _("Line Style")); return; }
	if (id >= M_NEW_LAY) { slides_new(id - M_NEW_LAY); return; }
	if (id >= M_LAYOUT) { slides_layout(id - M_LAYOUT); return; }
	switch (id) {
	case M_NEW: unless_unsaved(new_deck); break;
	case M_OPEN: unless_unsaved(open_dialog); break;
	case M_SAVE: save(); break;
	case M_SAVE_AS: leave_text(), save_as(); break;
	case M_PDF: {
		char dir[PATH_MAX];
		place(dir, sizeof dir);
		print_pdf(win, prints(1), dir, NULL);
		break;
	}
	case M_PAGE: page_box(); break;
	case M_PREVIEW: print_preview(win, prints(0)); break;
	case M_PRINT: print_dialog(win, prints(0)); break;
	case M_EXIT: closing(win); break;
	case M_UNDO: undo(0, 1); break;
	case M_REDO: undo(1, 1); break;
	case M_CUT: in_panel ? slides_copy(1) : copy(1); break;
	case M_COPY: in_panel ? slides_copy(0) : copy(0); break;
	case M_PASTE: paste(0); break;
	case M_PASTE_TEXT: paste(1); break;
	case M_DELETE: in_panel ? slides_delete() : delete_picked(); break;
	case M_DUP: in_panel ? slides_duplicate() : duplicate_picked(); break;
	case M_ALL:
		if (in_panel) {
			memset(chosen_slides, 1, (size_t)deck->n), refresh();
			win->focus = panel;
		} else
			pick_all();
		break;
	case M_FIND: find_box(0); break;
	case M_REPLACE: find_box(1); break;
	case M_PANELS:
		if (in_text == IN_NOTES)
			leave_text();
		win->focus = view, panels = !panels, layout(win), ui_redraw(win);
		break;
	case M_FIT: set_zoom(0); break;
	case M_TEXTBOX: stage_arm(SH_SHAPE, "text", 0); break;
	case M_PICTURE: {
		char dir[PATH_MAX];
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			place(dir, sizeof dir);
		file_browse(win, dir, image_exts, "image-x-generic", pic_picked);
		break;
	}
	case M_TABLE: table_box(); break;
	case M_CHART: chart_insert(); break;
	case M_CHART_EDIT: chart_edit(); break;
	case M_LINK: link_box(); break;
	case M_OPEN_LINK: follow_link(menu_link); break;
	case M_NUMBER: field_put(FIELD_PAGE); break;
	case M_DATE: field_put(FIELD_DATE); break;
	case M_BOLD: toggle(L_BOLD, _("Bold")); break;
	case M_ITALIC: toggle(L_ITALIC, _("Italic")); break;
	case M_UNDER: toggle(L_UNDER, _("Underline")); break;
	case M_STRIKE: toggle(L_STRIKE, _("Strikethrough")); break;
	case M_SUP: toggle(L_SUP, _("Superscript")); break;
	case M_SUB: toggle(L_SUB, _("Subscript")); break;
	case M_GROW: change_look((Change){.what = CH_GROW}, _("Font Size")); break;
	case M_SHRINK: change_look((Change){.what = CH_SHRINK}, _("Font Size")); break;
	case M_LEFT: align(set_now() && set_now()->rtl ? A_END : A_START); break;
	case M_CENTER: align(A_CENTER); break;
	case M_RIGHT: align(set_now() && set_now()->rtl ? A_START : A_END); break;
	case M_JUSTIFY: align(A_JUSTIFY); break;
	case M_BULLETS: list_toggle(N_BULLET); break;
	case M_NUMBERS: list_toggle(N_DECIMAL); break;
	case M_LETTERS: list_toggle(N_LOWER); break;
	case M_ROMANS: list_toggle(N_BIG_ROMAN); break;
	case M_NO_LIST: list_toggle(-1); break;
	case M_IN: indent(1); break;
	case M_OUT: indent(-1); break;
	case M_TOP: case M_MIDDLE: case M_BOTTOM: change_shapes(valigned, &(int){id - M_TOP}, _("Alignment")); break;
	case M_FIT_NONE: case M_FIT_SHRINK: case M_FIT_GROW: change_shapes(fitted, &(int){id - M_FIT_NONE}, _("Text in the Shape")); break;
	case M_WRAP: change_shapes(wrapped, NULL, _("Text in the Shape")); break;
	case M_FRONT: order(2); break;
	case M_FORWARD: order(1); break;
	case M_BACKWARD: order(-1); break;
	case M_BACK: order(-2); break;
	case M_AL_LEFT: case M_AL_MID: case M_AL_RIGHT: case M_AL_TOP: case M_AL_VMID: case M_AL_BOTTOM: case M_AL_ACROSS: case M_AL_DOWN: line_up(id - M_AL_LEFT); break;
	case M_FLIPX: case M_FLIPY: change_shapes(flipped, &(int){id - M_FLIPX}, _("Flip")); break;
	case M_PLACE: place_box(); break;
	case M_S_NEW: slides_new(-1); break;
	case M_S_DUP: slides_duplicate(); break;
	case M_S_DEL: slides_delete(); break;
	case M_S_HIDE: slides_hide(); break;
	case M_S_CUT: slides_copy(1); break;
	case M_S_COPY: slides_copy(0); break;
	case M_S_PASTE: paste(0); break;
	case M_DESIGN: design_box(); break;
	case M_BACKGROUND: back_box(); break;
	case M_TURN: turn_box(); break;
	case M_PLAY: play(0); break;
	case M_PLAY_HERE: play(deck->at); break;
	case M_ROW_UP: table_rows(-1); break;
	case M_ROW_DOWN: table_rows(1); break;
	case M_COL_LEFT: table_cols(-1); break;
	case M_COL_RIGHT: table_cols(1); break;
	case M_ROW_OUT: table_rows(0); break;
	case M_COL_OUT: table_cols(0); break;
	case M_MERGE: table_merge(); break;
	case M_SPLIT: table_split(); break;
	case M_ABOUT: ui_message(_("About Deskpad Show"), _("Deskpad Show\n\nPresentations, part of Deskpad Works. It opens and saves OpenDocument (.odp) and PowerPoint (.pptx).")); break;
	default: break;
	}
}

static int table_items(UiMenuItem *m)
{
	static UiMenuItem ins[4], del[2];
	int r, c, t = table_now(&r, &c), n = 0, in = t >= 0 && r >= 0;
	const CellLook *k = in ? cell_of(shape_at(t)->table, r, c) : NULL;
	const char *const il[] = {_("Rows Above"), _("Rows Below"), _("Columns to the Left"), _("Columns to the Right")}, *const dl[] = {_("Rows"), _("Columns")};
	int several = in && marked() && (words()->p[first().p].row != words()->p[last().p].row || words()->p[first().p].col != words()->p[last().p].col);
	for (int i = 0; i < 4; i++)
		ins[i] = (UiMenuItem){.label = il[i], .id = M_ROW_UP + i};
	for (int i = 0; i < 2; i++)
		del[i] = (UiMenuItem){.label = dl[i], .id = M_ROW_OUT + i};
	m[n++] = (UiMenuItem){.label = _("Insert"), .sub = ins, .nsub = 4, .disabled = !in}, m[n++] = (UiMenuItem){.label = _("Delete"), .sub = del, .nsub = 2, .disabled = !in};
	m[n++] = (UiMenuItem){.label = _("Merge Cells"), .id = M_MERGE, .disabled = !several}, m[n++] = (UiMenuItem){.label = _("Split Cells"), .id = M_SPLIT, .disabled = !k || (k->across < 2 && k->down < 2)};
	return n;
}

static void arrange_items(UiMenuItem *order_, UiMenuItem *al, UiMenuItem *flip)
{
	const char *const ol[] = {_("Bring to Front\tCtrl+Shift+]"), _("Bring Forward\tCtrl+]"), _("Send Backward\tCtrl+["), _("Send to Back\tCtrl+Shift+[")}, *const tl[] = {_("Left edges"), _("Middles, side by side"), _("Right edges"), _("Top edges"), _("Middles, one above another"), _("Bottom edges"), _("Evenly across"), _("Evenly down")}, *const fl[] = {_("Side to side"), _("Upside down")};
	for (int i = 0; i < 4; i++)
		order_[i] = (UiMenuItem){.label = ol[i], .id = M_FRONT + i};
	int n = 0;
	for (int i = 0; i < 8; i++) {
		if (i == 3 || i == 6)
			al[n++] = (UiMenuItem){.separator = 1};
		al[n++] = (UiMenuItem){.label = tl[i], .id = M_AL_LEFT + i, .disabled = i > 5 && nsel < 3};
	}
	for (int i = 0; i < 2; i++)
		flip[i] = (UiMenuItem){.label = fl[i], .id = M_FLIPX + i};
}

static void menubar_clicked(Widget *w)
{
	static UiMenuItem order_[4], al[10], flip[2], wt[20], lays[LAY_KINDS], zm[8];
	memset(wt, 0, sizeof wt), memset(al, 0, sizeof al);
	const Look none = {0}, *l = look_now() ? look_now() : &none;
	const Set *s = set_now();
	const Shape *o = nsel ? shape_at(sel[0]) : NULL;
	int k = s && s->list ? deck->pool->list[s->list - 1].lv[0].kind : -1, some = (in_text != IN_NONE ? marked() : nsel) || win->focus == panel, a = s ? s->align : -1, rtl = s && s->rtl, off = !look_now(), sp = s && s->spacing == SP_TIMES ? s->line : 0, shape = nsel > 0;
	arrange_items(order_, al, flip);
	int nw = weight_items(wt);
	layout_items(lays, M_LAYOUT, slide()->layout), zoom_items(zm);
	const UiMenuItem file[] = {{.label = _("New\tCtrl+N"), .id = M_NEW}, {.label = _("Open...\tCtrl+O"), .id = M_OPEN}, {.label = _("Save\tCtrl+S"), .id = M_SAVE}, {.label = _("Save As..."), .id = M_SAVE_AS}, {.label = _("Save as PDF..."), .id = M_PDF},
		{.separator = 1}, {.label = _("Page Setup..."), .id = M_PAGE}, {.label = _("Print Preview"), .id = M_PREVIEW}, {.label = _("Print...\tCtrl+P"), .id = M_PRINT}, {.separator = 1}, {.label = _("Exit"), .id = M_EXIT}};
	const UiMenuItem edit[] = {{.label = _("Undo\tCtrl+Z"), .id = M_UNDO, .disabled = !deck->nundo}, {.label = _("Redo\tCtrl+Y"), .id = M_REDO, .disabled = !deck->nredo}, {.separator = 1}, {.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !some},
		{.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !some}, {.label = _("Paste\tCtrl+V"), .id = M_PASTE}, {.label = _("Paste as Plain Text\tCtrl+Shift+V"), .id = M_PASTE_TEXT}, {.label = _("Duplicate\tCtrl+D"), .id = M_DUP, .disabled = !nsel && win->focus != panel}, {.label = _("Delete\tDel"), .id = M_DELETE, .disabled = !some}, {.separator = 1},
		{.label = _("Select All\tCtrl+A"), .id = M_ALL}, {.separator = 1}, {.label = _("Find...\tCtrl+F"), .id = M_FIND}, {.label = _("Replace...\tCtrl+H"), .id = M_REPLACE}};
	const UiMenuItem show_[] = {{.label = _("Slides and Notes"), .id = M_PANELS, .checked = panels}, {.label = _("Zoom"), .sub = zm, .nsub = 8}};
	const UiMenuItem fld[] = {{.label = _("Slide Number"), .id = M_NUMBER}, {.label = _("Date"), .id = M_DATE}};
	const UiMenuItem insert[] = {{.label = _("New Slide\tCtrl+M"), .id = M_S_NEW}, {.separator = 1}, {.label = _("Text Box"), .id = M_TEXTBOX}, {.label = _("Picture..."), .id = M_PICTURE}, {.label = _("Table..."), .id = M_TABLE}, {.label = _("Chart..."), .id = M_CHART}, {.label = _("Link...\tCtrl+K"), .id = M_LINK, .disabled = off}, {.label = _("Field"), .sub = fld, .nsub = 2, .disabled = off}};
	const UiMenuItem more[] = {{.label = _("Bold\tCtrl+B"), .id = M_BOLD, .checked = (l->flags & L_BOLD) != 0}, {.label = _("Italic\tCtrl+I"), .id = M_ITALIC, .checked = (l->flags & L_ITALIC) != 0}, {.label = _("Underline\tCtrl+U"), .id = M_UNDER, .checked = (l->flags & L_UNDER) != 0},
		{.label = _("Strikethrough"), .id = M_STRIKE, .checked = (l->flags & L_STRIKE) != 0}, {.label = _("Superscript"), .id = M_SUP, .checked = (l->flags & L_SUP) != 0}, {.label = _("Subscript"), .id = M_SUB, .checked = (l->flags & L_SUB) != 0}, {.separator = 1}, {.label = _("Larger letters"), .id = M_GROW}, {.label = _("Smaller letters"), .id = M_SHRINK}};
	const UiMenuItem at_[] = {{.label = _("Left\tCtrl+L"), .id = M_LEFT, .radio = 1, .checked = a == (rtl ? A_END : A_START)}, {.label = _("Center\tCtrl+E"), .id = M_CENTER, .radio = 1, .checked = a == A_CENTER}, {.label = _("Right\tCtrl+R"), .id = M_RIGHT, .radio = 1, .checked = a == (rtl ? A_START : A_END)}, {.label = _("Justified\tCtrl+J"), .id = M_JUSTIFY, .radio = 1, .checked = a == A_JUSTIFY},
		{.separator = 1}, {.label = _("Top"), .id = M_TOP, .radio = 1, .checked = o && !o->valign, .disabled = !shape}, {.label = _("Middle"), .id = M_MIDDLE, .radio = 1, .checked = o && o->valign == 1, .disabled = !shape}, {.label = _("Bottom"), .id = M_BOTTOM, .radio = 1, .checked = o && o->valign == 2, .disabled = !shape}};
	char half[4][16];
	static const char *const halves[] = {"0%s9", "1%s0", "1%s2", "1%s5"};
	for (int i = 0; i < 4; i++)
		snprintf(half[i], sizeof half[i], halves[i], i18n_radix());
	const UiMenuItem ls[] = {{.label = half[0], .id = M_SPACING, .radio = 1, .checked = sp == 216}, {.label = half[1], .id = M_SPACING + 1, .radio = 1, .checked = sp == 240}, {.label = half[2], .id = M_SPACING + 2, .radio = 1, .checked = sp == 288}, {.label = half[3], .id = M_SPACING + 3, .radio = 1, .checked = sp == 360}, {.label = _("Double"), .id = M_SPACING + 4, .radio = 1, .checked = sp == 480}};
	const UiMenuItem li[] = {{.label = _("Bullets"), .id = M_BULLETS, .radio = 1, .checked = k == N_BULLET}, {.label = _("1. 2. 3."), .id = M_NUMBERS, .radio = 1, .checked = k == N_DECIMAL}, {.label = _("a) b) c)"), .id = M_LETTERS, .radio = 1, .checked = k == N_LOWER},
		{.label = _("I. II. III."), .id = M_ROMANS, .radio = 1, .checked = k == N_BIG_ROMAN}, {.label = _("None"), .id = M_NO_LIST, .radio = 1, .checked = k < 0}, {.separator = 1}, {.label = _("Increase Indent\tTab"), .id = M_IN}, {.label = _("Decrease Indent\tShift+Tab"), .id = M_OUT}};
	const UiMenuItem ft[] = {{.label = _("Wrapped at its edges"), .id = M_WRAP, .checked = o && o->wrap}, {.separator = 1}, {.label = _("As it is, even past the edges"), .id = M_FIT_NONE, .radio = 1, .checked = o && o->fit == FIT_NONE}, {.label = _("Smaller, to go in"), .id = M_FIT_SHRINK, .radio = 1, .checked = o && o->fit == FIT_SHRINK}, {.label = _("The shape as tall as its text"), .id = M_FIT_GROW, .radio = 1, .checked = o && o->fit == FIT_GROW}};
	const UiMenuItem format[] = {{.label = _("Text"), .sub = more, .nsub = LEN(more), .disabled = off}, {.label = _("Align"), .sub = at_, .nsub = LEN(at_), .disabled = off}, {.label = _("Line Spacing"), .sub = ls, .nsub = LEN(ls), .disabled = off}, {.label = _("List"), .sub = li, .nsub = LEN(li), .disabled = off || in_text == IN_NOTES}, {.label = _("Text in the Shape"), .sub = ft, .nsub = LEN(ft), .disabled = !shape || (o && o->kind != SH_SHAPE)},
		{.separator = 1}, {.label = _("Line Style"), .sub = wt, .nsub = nw, .disabled = !shape}, {.label = _("Order"), .sub = order_, .nsub = 4, .disabled = !shape}, {.label = _("Line Up"), .sub = al, .nsub = 10, .disabled = !shape}, {.label = _("Flip"), .sub = flip, .nsub = 2, .disabled = !shape}, {.label = _("Size and Place..."), .id = M_PLACE, .disabled = nsel != 1}};
	const UiMenuItem slides[] = {{.label = _("New Slide\tCtrl+M"), .id = M_S_NEW}, {.label = _("Duplicate"), .id = M_S_DUP}, {.label = _("Delete"), .id = M_S_DEL}, {.label = _("Hidden in the Show"), .id = M_S_HIDE, .checked = slide()->hidden}, {.separator = 1}, {.label = _("Layout"), .sub = lays, .nsub = LAY_KINDS}, {.label = _("Design..."), .id = M_DESIGN}, {.label = _("Background..."), .id = M_BACKGROUND}};
	const UiMenuItem run_[] = {{.label = _("From the First Slide\tF5"), .id = M_PLAY}, {.label = _("From This Slide\tShift+F5"), .id = M_PLAY_HERE}, {.separator = 1}, {.label = _("Transition..."), .id = M_TURN}};
	UiMenuItem tools[12] = {{0}};
	int np = proof_tools(&proofs, tools);
	const UiMenuItem help[] = {{.label = _("About Deskpad Show"), .id = M_ABOUT}};
	const struct { const UiMenuItem *m; int n; } all[] = {{file, LEN(file)}, {edit, LEN(edit)}, {show_, LEN(show_)}, {insert, LEN(insert)}, {format, LEN(format)}, {slides, LEN(slides)}, {run_, LEN(run_)}, {tools, np}, {help, LEN(help)}};
	int i = w->value;
	if (i < 0 || i >= LEN(all))
		return;
	ui_menubar_open(w, all[i].m, all[i].n, run);
}

void context_menu(int x, int y)
{
	static UiMenuItem order_[4], al[10], flip[2], lays[LAY_KINDS];
	UiMenuItem m[48] = {{0}};
	memset(al, 0, sizeof al);
	int n = in_text != IN_NONE ? proof_menu(&proofs, AT(number_of(deck->at, in_text, caret.p), caret.at), m) : 0;
	arrange_items(order_, al, flip), layout_items(lays, M_LAYOUT, slide()->layout);
	int some = marked() || (in_text == IN_NONE && nsel), r, c;
	m[n++] = (UiMenuItem){.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !some}, m[n++] = (UiMenuItem){.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !some}, m[n++] = (UiMenuItem){.label = _("Paste\tCtrl+V"), .id = M_PASTE};
	m[n++].separator = 1;
	if (table_now(&r, &c) >= 0) {
		n += table_items(m + n);
		m[n++].separator = 1;
	}
	if (chart_now() >= 0)
		m[n++] = (UiMenuItem){.label = _("Edit Chart..."), .id = M_CHART_EDIT, .bold = 1}, m[n++].separator = 1;
	free(menu_link);
	if (!(menu_link = strdup(link_here())))
		abort();
	if (*menu_link && *menu_link != '#')
		m[n++] = (UiMenuItem){.label = _("Open Link"), .id = M_OPEN_LINK};
	if (in_text != IN_NONE)
		m[n++] = (UiMenuItem){.label = _("Link...\tCtrl+K"), .id = M_LINK};
	if (nsel) {
		m[n++] = (UiMenuItem){.label = _("Order"), .sub = order_, .nsub = 4}, m[n++] = (UiMenuItem){.label = _("Line Up"), .sub = al, .nsub = 10}, m[n++] = (UiMenuItem){.label = _("Flip"), .sub = flip, .nsub = 2};
		m[n++] = (UiMenuItem){.label = _("Size and Place..."), .id = M_PLACE, .disabled = nsel != 1};
		if (in_text == IN_NONE)
			m[n++] = (UiMenuItem){.label = _("Duplicate\tCtrl+D"), .id = M_DUP}, m[n++] = (UiMenuItem){.label = _("Delete\tDel"), .id = M_DELETE};
	} else if (in_text == IN_NONE)
		m[n++] = (UiMenuItem){.label = _("Layout"), .sub = lays, .nsub = LAY_KINDS}, m[n++] = (UiMenuItem){.label = _("Design..."), .id = M_DESIGN}, m[n++] = (UiMenuItem){.label = _("Background..."), .id = M_BACKGROUND}, m[n++] = (UiMenuItem){.label = _("Transition..."), .id = M_TURN};
	while (n && m[n - 1].separator)
		n--;
	ui_menu(win, m, n, x, y, run);
}

void slide_menu(int x, int y)
{
	static UiMenuItem lays[LAY_KINDS];
	layout_items(lays, M_LAYOUT, slide()->layout);
	const UiMenuItem m[] = {{.label = _("Cut\tCtrl+X"), .id = M_S_CUT}, {.label = _("Copy\tCtrl+C"), .id = M_S_COPY}, {.label = _("Paste\tCtrl+V"), .id = M_S_PASTE}, {.separator = 1}, {.label = _("New Slide\tCtrl+M"), .id = M_S_NEW}, {.label = _("Duplicate\tCtrl+D"), .id = M_S_DUP}, {.label = _("Delete\tDel"), .id = M_S_DEL}, {.label = _("Hidden in the Show"), .id = M_S_HIDE, .checked = slide()->hidden},
		{.separator = 1}, {.label = _("Layout"), .sub = lays, .nsub = LAY_KINDS}, {.label = _("Design..."), .id = M_DESIGN}, {.label = _("Background..."), .id = M_BACKGROUND}, {.label = _("Transition..."), .id = M_TURN}, {.separator = 1}, {.label = _("From This Slide\tShift+F5"), .id = M_PLAY_HERE}};
	ui_menu(win, m, LEN(m), x, y, run);
}

static int key(UiWindow *u, KeySym k, unsigned st)
{
	(void)u;
	int sh = (st & ShiftMask) != 0;
	if (stage_dragging())   /* (nothing changes under what's held) */
		return 1;
	if ((win->focus == font_c || win->focus == size_c) && !(st & ControlMask) && k != XK_F5 && k != XK_F7)
		return 0;
	if (k == XK_F5 && !(st & (ControlMask | Mod1Mask))) {
		play(sh ? deck->at : 0);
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
		{XK_f, M_FIND, 0}, {XK_h, M_REPLACE, 0}, {XK_b, M_BOLD, M_SUB}, {XK_i, M_ITALIC, 0}, {XK_u, M_UNDER, 0}, {XK_d, M_DUP, 0}, {XK_k, M_LINK, 0}, {XK_l, M_LEFT, 0}, {XK_e, M_CENTER, 0}, {XK_r, M_RIGHT, 0}, {XK_j, M_JUSTIFY, 0}, {XK_m, M_S_NEW, 0},
		{XK_bracketright, M_FORWARD, M_FRONT}, {XK_bracketleft, M_BACKWARD, M_BACK}, {XK_braceright, M_FRONT, M_FRONT}, {XK_braceleft, M_BACK, M_BACK}, {XK_greater, M_GROW, M_GROW}, {XK_less, M_SHRINK, M_SHRINK}, {XK_period, M_GROW, M_GROW}, {XK_comma, M_SHRINK, M_SHRINK}};
	for (int i = 0; i < LEN(keys); i++)
		if (keys[i].k == k) {
			run(win, sh && keys[i].shifted ? keys[i].shifted : keys[i].id);
			return 1;
		}
	if (k == XK_0) {
		set_zoom(0);
		return 1;
	}
	return 0;
}

static int hook(XEvent *e) { return palette_event(e) || sweep_event(e) || shelf_event(e) || clip_event(e); }
static void overlay(UiWindow *u, Surface *s) { palette_draw(u, s), sweep_draw(s), shelf_draw(s); }

int main(int argc, char **argv)
{
	int start = argc > 2 && !strcmp(argv[1], "--show");   /* (the show at once: "deskpad-show --show file.odp") */
	ui_set_class("deskpad-show");
	if (ui_init()) {
		fprintf(stderr, "deskpad-show: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	int w, h;
	ui_screen_size(&w, &h);
	win = ui_window("Deskpad Show", w > 1080 ? 1000 : w - 60, h > 840 ? 740 : h - 90, 0);
	if (!win)
		return 1;
	proofs.owner = win;
	ui_window_icon_named(win, "deskpad-show");
	ui_main_window(win);
	win->on_resize = layout, win->on_close = closing, win->on_key = key, win->on_overlay = overlay;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 10, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Insert"), _("Format"), _("Slides"), _("Slide Show"), _("Tools"), _("Help")};
	ui_set_items(menubar, menus, 9);
	menubar->on_change = menubar_clicked;
	split = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), split->draw = split_draw, split->event = split_event;
	bar1 = tools_add(win, 0, row1, LEN(row1), &host), bar2 = tools_add(win, 0, row2, LEN(row2), &host), bar3 = tools_add(win, 0, row3, LEN(row3), &host);
	font_c = ui_add(win, UI_COMBO, 0, 0, 152, 21, "");
	nfamilies = fontpref_families(&families);
	ui_set_items(font_c, (const char *const *)families, nfamilies), font_c->on_change = font_chosen;
	size_c = ui_add(win, UI_COMBO, 0, 0, 46, 21, "");
	static const char *const sizes[] = {"10", "12", "14", "16", "18", "20", "24", "28", "32", "36", "40", "44", "48", "54", "60", "72", "96"};
	ui_set_items(size_c, sizes, LEN(sizes)), size_c->on_change = size_chosen;
	panel = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), panel->draw = panel_draw, panel->event = panel_event, panel->on_text = panel_key, panel->keep_ltr = 1;
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = stage_draw, view->event = stage_event, view->on_text = stage_key, view->has_caret = 1, view->keep_ltr = 1;
	notes = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	notes->draw = notes_draw, notes->event = notes_event, notes->on_text = stage_key, notes->has_caret = 1, notes->keep_ltr = 1;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), status->draw = status_draw, status->event = status_event;
	deck = deck_new();
	deckfile_ends(deck);
	settings_load();
	layout(win);
	win->focus = view;
	new_deck();
	ui_show(win);
	if (argc > 1 + start) {
		char real[PATH_MAX];
		open_path(realpath(argv[1 + start], real) ? real : argv[1 + start]);
		if (start)
			play(0);
	}
	recover_start("show", ".pptx", keep_copy, unsaved, path, &lost_now);
	if (argc < 2)
		look_left();
	ui_run();
	win = NULL;
	play_stop();
	deck_free(deck), lay_free();
	return 0;
}
