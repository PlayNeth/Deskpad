/* deskpad-emoji: Emoji (Win+., as in Windows): every emoji the emoji font has, by group, the lately used first, found by what's typed, in
 * the user's language or in English. The one chosen is typed into the window that had the keyboard (send.c), and this
 * one goes; clicked away from, or its keys pressed again, it goes as a menu would. A skin tone chosen holds for all of them. */
#define _GNU_SOURCE
#include "clip.h"
#include "config.h"
#include "emoji.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COLS 9
#define CELL 34
#define HEAD 20         /* (a group's name, over its emoji) */
#define ROWS_SEEN 7
#define GRID_H (ROWS_SEEN * CELL + HEAD)
#define W (COLS * CELL + UI_SCROLL_W + 4 + 16)
#define TAB 30
#define LATELY 27       /* (lately used, kept) */
#define FOOT 44
#define H (8 + 23 + 6 + TAB + GRID_H + 4 + 6 + FOOT)

typedef struct { int y, first, n, group; } Row;   /* (group: -2 a row of emoji; else that group's name, -1 the lately used) */

static Display *dpy;
static UiWindow *win;
static Widget *query, *tabs, *grid, *foot;
static BFont *cell_font, *big_font, *tab_font;
static Emoji *all;
static int nall;
static int *cells, ncells;     /* (what's shown, in order: places in all) */
static Row *rows;
static int nrows, sel = -1, hot_tab = -1, pressed = -1, on_bar, tone;
static UiBar bar;              /* (in pixels) */
static char lately[LATELY][EMOJI_MAX];
static int nlately;
static Atom a_me, a_away;
static char going[EMOJI_MAX];  /* (the one chosen, on its way) */
static long long went;

static const char *const group_names[GROUPS] = {N_("Smileys and Emotions"), N_("People and Body"), N_("Animals and Nature"), N_("Food and Drink"),
	N_("Travel and Places"), N_("Activities"), N_("Objects"), N_("Symbols"), N_("Flags")};
static const char *const group_marks[GROUPS + 1] = {"\xf0\x9f\x95\x98", "\xf0\x9f\x98\x80", "\xf0\x9f\x91\x8b", "\xf0\x9f\x90\xbb", "\xf0\x9f\x8d\x94", "\xf0\x9f\x9a\x97",
	"\xe2\x9a\xbd", "\xf0\x9f\x92\xa1", "\xe2\x9d\xa4\xef\xb8\x8f", "\xf0\x9f\x9a\xa9"};   /* (a clock, for the lately used; then one of each) */
static const char *group_name(int g) { return g < 0 ? C_("emoji", "Recently Used") : _(group_names[g]); }

static const char *tone_name(int t)
{
	const char *const names[TONES + 1] = {_("No Skin Tone"), C_("a skin tone", "Light"), C_("a skin tone", "Medium-Light"), C_("a skin tone", "Medium"),
		C_("a skin tone", "Medium-Dark"), C_("a skin tone", "Dark")};
	return names[t];
}

/* ---------- what's remembered: the skin tone, and the lately used ---------- */

static void state_load(void)
{
	char path[PATH_MAX], line[256];
	config_state_path(path, sizeof path, "emoji");
	FILE *f = fopen(path, "r");
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, "tone ", 5))
			tone = clampi(atoi(line + 5), 0, TONES);
		else if (nlately < LATELY && *line && strlen(line) < EMOJI_MAX)
			snprintf(lately[nlately++], EMOJI_MAX, "%.*s", EMOJI_MAX - 1, line);
	}
	if (f)
		fclose(f);
}

static void state_save(void)
{
	char path[PATH_MAX], t[16];
	char *lines[LATELY + 1];
	snprintf(t, sizeof t, "tone %d", tone);
	lines[0] = t;
	for (int i = 0; i < nlately; i++)
		lines[1 + i] = lately[i];
	config_state_path(path, sizeof path, "emoji");
	config_save_lines(path, lines, nlately + 1);
}

static void note(const char *e)
{
	int i = 0;
	char one[EMOJI_MAX];
	snprintf(one, sizeof one, "%s", e);
	while (i < nlately && strcmp(lately[i], one))
		i++;
	if (i == nlately)
		i = nlately < LATELY ? nlately++ : LATELY - 1;
	memmove(lately[1], lately[0], sizeof *lately * (size_t)i);
	memcpy(lately[0], one, sizeof one);
	state_save();
}

/* ---------- what's shown ---------- */

static void row_add(int *y, int first, int n, int group)
{
	rows = grown(rows, sizeof *rows * (size_t)(nrows + 1));
	rows[nrows++] = (Row){*y, first, n, group};
	*y += group == -2 ? CELL : HEAD;
}

static void group_add(int *y, int first, int group)   /* (cells from first on) */
{
	if (first == ncells)
		return;
	if (group >= -1)
		row_add(y, 0, 0, group);
	for (int i = first; i < ncells; i += COLS)
		row_add(y, i, ncells - i < COLS ? ncells - i : COLS, -2);
}

/* the lately used, in a tone of their own (cells: -1 - their place) */
static int lately_of(int cell) { return cell < 0 ? -1 - cell : -1; }

static const Emoji *emoji_of(int cell)   /* (NULL: a lately used one that isn't in the table any more) */
{
	if (cell >= 0)
		return &all[cell];
	const char *t = lately[lately_of(cell)];
	char s[EMOJI_MAX];
	for (int i = 0; i < nall; i++)
		for (int k = 0; k <= (all[i].tones[0] ? TONES : 0); k++) {
			emoji_toned(&all[i], k, s);
			if (!strcmp(s, t))
				return &all[i];
		}
	return NULL;
}

static void text_of(int cell, char *out)
{
	if (cell < 0)
		snprintf(out, EMOJI_MAX, "%s", lately[lately_of(cell)]);
	else
		emoji_toned(&all[cell], tone, out);
}

static void fill_grid(void)
{
	int y = 0;
	nrows = ncells = 0;
	if (query->text[strspn(query->text, " ")]) {
		ncells = emoji_search(all, nall, query->text, cells);
		group_add(&y, 0, -2);
	} else {
		for (int i = 0; i < nlately && nall; i++)
			cells[ncells++] = -1 - i;
		group_add(&y, 0, -1);
		for (int g = 0, i = 0; g < GROUPS; g++) {
			int first = ncells;
			for (; i < nall && all[i].group == g; i++)
				cells[ncells++] = i;
			group_add(&y, first, g);
		}
	}
	bar.total = y, bar.first = 0;
	sel = ncells ? 0 : -1;
	ui_bar_clamp(&bar);
}

static int row_of(int i)
{
	for (int r = 0; r < nrows; r++)
		if (rows[r].group == -2 && i >= rows[r].first && i < rows[r].first + rows[r].n)
			return r;
	return -1;
}

static int group_at(void)   /* (the one at the top of what's seen; -2: found ones, no group) */
{
	int g = -2;
	for (int r = 0; r < nrows && rows[r].y <= bar.first; r++)
		if (rows[r].group != -2)
			g = rows[r].group;
	return g;
}

static void redraw(void)
{
	ui_damage(tabs);
	ui_damage(grid);
	ui_damage(foot);
}

static void select_at(int i)
{
	if (!ncells)
		return;
	sel = clampi(i, 0, ncells - 1);
	int r = row_of(sel);
	int top = r > 0 && rows[r - 1].group != -2 ? rows[r - 1].y : r >= 0 ? rows[r].y : 0;   /* (a group's name with its first row) */
	if (top < bar.first)
		bar.first = top;
	if (r >= 0 && rows[r].y + CELL > bar.first + bar.vis)
		bar.first = rows[r].y + CELL - bar.vis;
	ui_bar_clamp(&bar);
	redraw();
}

static void move_rows(int d)   /* (up or down, in the same column, over the groups' names) */
{
	int r = row_of(sel), col = r < 0 ? 0 : sel - rows[r].first, step = d < 0 ? -1 : 1, to = r;
	for (int k = r + step; k >= 0 && k < nrows && d; k += step)
		if (rows[k].group == -2)
			to = k, d -= step;
	if (to >= 0)
		select_at(rows[to].first + (col < rows[to].n ? col : rows[to].n - 1));
}

static void go_group(int g)
{
	if (*query->text) {
		ui_set_text(query, "");
		fill_grid();
	}
	for (int r = 0; r + 1 < nrows; r++)
		if (rows[r].group == g) {
			sel = rows[r + 1].first;
			bar.first = rows[r].y;
			ui_bar_clamp(&bar);
		}
	ui_redraw(win);
}

/* ---------- chosen ---------- */

static void gone(void *arg)
{
	(void)arg;
	send_done(dpy);
	ui_quit();
}

static void put(void *arg)
{
	(void)arg;
	/* (Enter let go of, so it isn't the program's too, and the Windows key and the like; a second at most) */
	if (!send_idle(dpy) && now_ms() - went < 1000) {
		ui_timer(20, put, NULL);
		return;
	}
	if (!send_ready(dpy) || send_text(dpy, going) != 0)   /* (it can't be done here: there to be pasted, then) */
		clip_set_text(going);
	ui_timer(1500, gone, NULL);   /* (what it was typed into looks its keys up when it comes to them, not before) */
}

static void away(void)
{
	XSetSelectionOwner(dpy, a_me, None, CurrentTime);   /* (its keys pressed again: another opens) */
	XWithdrawWindow(dpy, win->xwin, DefaultScreen(dpy));
	XFlush(dpy);
}

static void choose(int i)
{
	if (i < 0 || i >= ncells || *going)
		return;
	text_of(cells[i], going);
	note(going);
	away();
	went = now_ms();
	ui_timer(150, put, NULL);   /* (once the window it's for has the keyboard again) */
}

static void leave(void)
{
	if (*going)
		return;
	away();
	ui_quit();
}

enum { M_INSERT = 1, M_COPY, M_TONE };

static void grid_chosen(UiWindow *uw, int id)
{
	(void)uw;
	char t[EMOJI_MAX];
	if (sel < 0)
		return;
	if (id == M_INSERT)
		choose(sel);
	else if (id == M_COPY) {
		text_of(cells[sel], t);
		clip_set_text(t);
	}
}

static void tone_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id < M_TONE)
		return;
	tone = id - M_TONE;
	state_save();
	redraw();
}

/* ---------- drawing ---------- */

static void draw_one(BFont *f, Surface *s, const char *t, int x, int y, int w, int h)   /* (in the middle) */
{
	font_draw(f, s, x + (w - font_width(f, t, -1)) / 2, y + (h - font_height(f)) / 2 + font_ascent(f), C_TEXT, t, -1);
}

static void draw_tabs(Widget *wd, Surface *s)
{
	int now = group_at();
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	for (int i = 0; i <= GROUPS; i++) {
		int x = wd->x + i * wd->w / (GROUPS + 1), w = wd->x + (i + 1) * wd->w / (GROUPS + 1) - x, on = i - 1 == now;
		if (on)
			fill(s->pm, x, wd->y, w, wd->h - 4, C_HILIGHT);
		if (on || i == hot_tab)
			bevel(s->pm, x, wd->y, w, wd->h - 4, on ? BEVEL_THIN_IN : BEVEL_THIN_OUT);
		draw_one(tab_font, s, group_marks[i], x, wd->y, w, wd->h - 4);
	}
}

static void draw_grid(Widget *wd, Surface *s)
{
	int x0 = wd->x + 2, y0 = wd->y + 2, h = wd->h - 4;
	char t[EMOJI_MAX];
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	draw_clip(s, x0, y0, wd->w - 4 - UI_SCROLL_W, h);
	for (int r = 0; r < nrows; r++) {
		int y = y0 + rows[r].y - bar.first;
		if (y + CELL <= y0 || y >= y0 + h)
			continue;
		if (rows[r].group != -2) {
			font_draw(ui_font(1), s, x0 + 5, y + (HEAD - font_height(ui_font(1))) / 2 + font_ascent(ui_font(1)), C_TEXT, group_name(rows[r].group), -1);
			continue;
		}
		for (int i = 0; i < rows[r].n; i++) {
			int x = x0 + i * CELL, me = rows[r].first + i;
			if (me == sel)
				fill(s->pm, x, y, CELL, CELL, C_SELECT);
			text_of(cells[me], t);
			draw_one(cell_font, s, t, x, y, CELL, CELL);
		}
	}
	if (!ncells) {
		const char *none = nall ? _("No emoji found.") : _("There is no color emoji font. Install one, such as noto-fonts-emoji.");
		int y = y0 + 40;
		for (const char *p = none; *p;) {
			int n = font_line(ui_font(0), p, -1, wd->w - UI_SCROLL_W - 40);
			font_draw(ui_font(0), s, x0 + (wd->w - UI_SCROLL_W - 4 - font_width(ui_font(0), p, n)) / 2, y, C_GRAYTEXT, p, n);
			y += font_height(ui_font(0)) + 2;
			for (p += n; *p == ' ';)
				p++;
		}
	}
	draw_unclip(s);
	ui_scrollbar(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, y0, h, bar.first, bar.vis, bar.total);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
}

#define TONE_W 40

static void draw_foot(Widget *wd, Surface *s)   /* (the one selected, bigger, and its name; at the end the skin tone) */
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	int tx = wd->x + wd->w - TONE_W;
	if (nall) {
		char hand[EMOJI_MAX];
		emoji_toned(&(Emoji){.text = "\xe2\x9c\x8b", .tones = {1}}, tone, hand);
		bevel(s->pm, tx, wd->y + 6, TONE_W, 30, BEVEL_RAISED);
		draw_one(tab_font, s, hand, tx, wd->y + 6, TONE_W - 10, 30);
		ui_arrow_down(s->pm, tx + TONE_W - 10, wd->y + 21, C_TEXT);
	}
	if (sel < 0)
		return;
	char t[EMOJI_MAX];
	const Emoji *e = emoji_of(cells[sel]);
	text_of(cells[sel], t);
	draw_one(big_font, s, t, wd->x, wd->y, 44, wd->h - 2);
	if (!e)
		return;
	int x = wd->x + 52, w = tx - 8 - x, fh = font_height(ui_font(0));
	int n = font_line(ui_font(0), e->name, -1, w), two = e->name[n] != 0;   /* (two lines at most) */
	int y = wd->y + (wd->h - 2 - fh * (1 + two)) / 2 + font_ascent(ui_font(0));
	font_draw(ui_font(0), s, x, y, C_TEXT, e->name, n);
	if (two)
		font_draw_fit(ui_font(0), s, x, y + fh, w, C_TEXT, e->name + n + strspn(e->name + n, " "));
}

/* ---------- the pointer ---------- */

static int cell_at(const Widget *wd, int px, int py)
{
	int x = px - wd->x - 2, y = py - wd->y - 2;
	if (x < 0 || y < 0 || x >= COLS * CELL || y >= wd->h - 4)
		return -1;
	y += bar.first;
	for (int r = 0; r < nrows; r++)
		if (rows[r].group == -2 && y >= rows[r].y && y < rows[r].y + CELL)
			return x / CELL < rows[r].n ? rows[r].first + x / CELL : -1;
	return -1;
}

static int grid_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify) {
		if (on_bar) {
			ui_bar_motion(&bar, e->xmotion.y - wd->y - 2);
			ui_damage(tabs);
			return 1;
		}
		int i = cell_at(wd, e->xmotion.x, e->xmotion.y);
		if (i >= 0 && i != sel) {
			sel = i;
			ui_damage(wd);
			ui_damage(foot);
		}
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (on_bar)
			ui_bar_release(&bar);
		else if (e->xbutton.button == Button1 && pressed >= 0 && cell_at(wd, e->xbutton.x, e->xbutton.y) == pressed)
			choose(pressed);
		on_bar = 0, pressed = -1;
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	int b = (int)e->xbutton.button;
	if (b == Button4 || b == Button5) {
		bar.first += b == Button4 ? -2 * CELL : 2 * CELL;
		ui_bar_clamp(&bar);
		int i = cell_at(wd, e->xbutton.x, e->xbutton.y);
		sel = i >= 0 ? i : sel;
		redraw();
		return 1;
	}
	if (e->xbutton.x >= wd->x + wd->w - 2 - UI_SCROLL_W) {
		if (b == Button1) {
			on_bar = 1;
			ui_bar_press(&bar, e->xbutton.y - wd->y - 2, wd->h - 4);
			ui_damage(tabs);
		}
		return 1;
	}
	int i = cell_at(wd, e->xbutton.x, e->xbutton.y);
	if (i < 0)
		return 1;
	sel = i;
	redraw();
	if (b == Button1)
		pressed = i;
	else if (b == Button3) {
		const UiMenuItem m[] = {{.label = _("Insert"), .id = M_INSERT, .bold = 1}, {.label = _("Copy"), .id = M_COPY}};
		ui_menu(win, m, 2, e->xbutton.x_root, e->xbutton.y_root, grid_chosen);
	}
	return 1;
}

static int tabs_event(Widget *wd, XEvent *e)
{
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, i = (x - wd->x) * (GROUPS + 1) / wd->w;
	if (i < 0 || i > GROUPS)
		i = -1;
	if (e->type == MotionNotify && i != hot_tab) {
		hot_tab = i;
		ui_damage(wd);
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1 && i >= 0)
		go_group(i - 1);
	return e->type == MotionNotify || e->type == ButtonPress;
}

static int foot_event(Widget *wd, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1 || !nall || e->xbutton.x < wd->x + wd->w - TONE_W)
		return e->type == ButtonPress;
	static char label[TONES + 1][96];
	UiMenuItem m[TONES + 1];
	int x, y;
	for (int i = 0; i <= TONES; i++) {
		char hand[EMOJI_MAX];
		emoji_toned(&(Emoji){.text = "\xe2\x9c\x8b", .tones = {1}}, i, hand);
		setf(label[i], sizeof label[i], "%s  %s", hand, tone_name(i));
		m[i] = (UiMenuItem){.label = label[i], .id = M_TONE + i, .radio = 1, .checked = i == tone};
	}
	ui_root_off(wd, wd->w - TONE_W, 6, &x, &y);
	ui_menu(win, m, TONES + 1, x, y - ui_menu_height(m, TONES + 1), tone_chosen);
	return 1;
}

/* ---------- the keyboard ---------- */

static void typed(Widget *w)
{
	(void)w;
	fill_grid();
	redraw();
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	int ltr = uw->buf.mirror ? -1 : 1;
	if (state & (Mod1Mask | Mod4Mask))
		return 0;
	switch (sym) {
	case XK_Escape:
		if (*query->text) {   /* (what's typed first) */
			ui_set_text(query, "");
			typed(query);
		} else
			leave();
		return 1;
	case XK_Return:
	case XK_KP_Enter: choose(sel); return 1;
	case XK_Left:
	case XK_KP_Left: select_at(sel - ltr); return 1;
	case XK_Right:
	case XK_KP_Right: select_at(sel + ltr); return 1;
	case XK_Up:
	case XK_KP_Up: move_rows(-1); return 1;
	case XK_Down:
	case XK_KP_Down: move_rows(1); return 1;
	case XK_Page_Up:
	case XK_KP_Page_Up: move_rows(-ROWS_SEEN); return 1;
	case XK_Page_Down:
	case XK_KP_Page_Down: move_rows(ROWS_SEEN); return 1;
	case XK_Tab:
	case XK_ISO_Left_Tab: {   /* (the next group, and the one before) */
		int back = sym == XK_ISO_Left_Tab || (state & ShiftMask), g = group_at() + 1, n = GROUPS + 1;
		g = g < 0 ? back ? 0 : n - 1 : g;
		do
			g = (g + (back ? n - 1 : 1)) % n;
		while (!g && !nlately);
		go_group(g - 1);
		return 1;
	}
	case XK_c:
	case XK_C:
		if (!(state & ControlMask) || sel < 0)
			return 0;
		grid_chosen(uw, M_COPY);
		return 1;
	}
	return 0;
}

static int hook(XEvent *e)
{
	if (e->type == ClientMessage && e->xclient.message_type == a_away) {
		leave();
		return 1;
	}
	/* (the keyboard gone elsewhere: it goes, as a menu would) */
	if (!*going && ui_left(win->xwin, e)) {
		leave();
		return 1;
	}
	return clip_event(e);
}

static void closed(UiWindow *uw)
{
	(void)uw;
	leave();
}

static BFont *text_font(int px)
{
	char pat[64];
	snprintf(pat, sizeof pat, "sans:pixelsize=%d", px);
	return font_open(dpy, pat);
}

int main(void)
{
	ui_set_class("deskpad-emoji");
	if (ui_init()) {
		fprintf(stderr, "deskpad-emoji: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	a_me = XInternAtom(dpy, "_DESKPAD_EMOJI", False);
	a_away = XInternAtom(dpy, "_DESKPAD_EMOJI_AWAY", False);
	Window open = XGetSelectionOwner(dpy, a_me);
	if (open != None) {   /* (its keys pressed again: it goes) */
		XEvent e = {.xclient = {.type = ClientMessage, .window = open, .message_type = a_away, .format = 32}};
		XSendEvent(dpy, open, False, NoEventMask, &e);
		XSync(dpy, False);
		return 0;
	}
	cell_font = text_font(24), big_font = text_font(32), tab_font = text_font(18);
	win = ui_window(_("Emoji"), W, H, 1);
	if (!win || !cell_font || !big_font || !tab_font)
		return 1;
	ui_window_icon_named(win, "deskpad-emoji");
	win->on_close = closed;
	win->on_key = on_key;
	XSetSelectionOwner(dpy, a_me, win->xwin, CurrentTime);
	nall = emoji_load(cell_font, &all);
	cells = grown(NULL, sizeof *cells * (size_t)(nall + LATELY));
	state_load();
	query = ui_add(win, UI_EDIT, 8, 8, W - 16, 23, "");
	query->hint = _("Search emoji");
	query->lead = 20;
	snprintf(query->icon_name, sizeof query->icon_name, "system-search");
	query->on_change = typed;
	tabs = ui_add(win, UI_CUSTOM, 8, 37, W - 16, TAB, "");
	tabs->draw = draw_tabs, tabs->event = tabs_event;
	grid = ui_add(win, UI_CUSTOM, 8, 37 + TAB, W - 16, GRID_H + 4, "");
	grid->draw = draw_grid, grid->event = grid_event;
	bar.owner = grid, bar.vis = GRID_H, bar.line = CELL;
	foot = ui_add(win, UI_CUSTOM, 8, 37 + TAB + GRID_H + 4 + 6, W - 16, FOOT, "");
	foot->draw = draw_foot, foot->event = foot_event;
	win->focus = query;
	fill_grid();
	clip_init(dpy);
	ui_event_hook(hook);
	ui_show_by_pointer(win);
	ui_run();
	send_done(dpy);
	clip_keep();
	return 0;
}
