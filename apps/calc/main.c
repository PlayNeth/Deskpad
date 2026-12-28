/* Calculator: Windows 2000's, in its two views. Standard has the four operations, the square root, percent, the
 * inverse and the memory; Scientific adds the functions, parentheses with precedence, hexadecimal, octal and
 * binary over words of 8 to 64 bits, and statistics (their numbers kept in the Statistics Box). Either opens Unit
 * Conversion (convert.c), as Windows 7's did. The keyboard does
 * everything the buttons do, with Windows' keys; Edit > Copy and Paste take the number out, or type what's pasted
 * as if it were keys. */
#define _GNU_SOURCE
#include "calc.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"
#include "version.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the buttons' text colours, as Windows 2000's */
#define BLUE (RGB){0, 0, 255}
#define RED (RGB){255, 0, 0}
#define PURPLE (RGB){128, 0, 128}
#define DKBLUE (RGB){0, 0, 128}

/* buttons that aren't keys of the arithmetic */
enum { B_STA = 1000 };

typedef struct {
	const char *label;
	int key;
	RGB color;
	int col, row;          /* (where, in its view's grid) */
	int wide;              /* (Backspace, CE, C) */
} Spec;

typedef struct {
	const Spec *spec;
	Widget *w;
	int flash;             /* (shown pressed: its key was typed, and may be held still) */
	unsigned code;         /* (that key) */
} Button;

static Calc calc;
static UiWindow *win, *stat_win;
static Widget *menubar, *display, *mem_box, *paren_box, *backdrop[2], *stat_list, *stat_n;
static Widget *base_radio[4], *angle_radio[3], *word_radio[4], *inv_check, *hyp_check;
static Button buttons[2][64];
static int nbuttons[2], sci;
static unsigned typed;      /* (the key pressed last, as the keyboard numbers it) */

/* ---------- the two views ---------- */

#define BW 36
#define BH 29
#define WIDE_W 62
#define PITCH_X 39
#define PITCH_Y 33

static const Spec standard[] = {
	{"Backspace", K_BACK, RED, 0, -1, 1}, {"CE", K_CE, RED, 1, -1, 1}, {"C", K_C, RED, 2, -1, 1},
	{"MC", K_MC, RED, 0, 0, 0}, {"7", 7, BLUE, 1, 0, 0}, {"8", 8, BLUE, 2, 0, 0}, {"9", 9, BLUE, 3, 0, 0},
	{"/", K_DIV, RED, 4, 0, 0}, {"sqrt", K_SQRT, BLUE, 5, 0, 0},
	{"MR", K_MR, RED, 0, 1, 0}, {"4", 4, BLUE, 1, 1, 0}, {"5", 5, BLUE, 2, 1, 0}, {"6", 6, BLUE, 3, 1, 0},
	{"*", K_MUL, RED, 4, 1, 0}, {"%", K_PCT, BLUE, 5, 1, 0},
	{"MS", K_MS, RED, 0, 2, 0}, {"1", 1, BLUE, 1, 2, 0}, {"2", 2, BLUE, 2, 2, 0}, {"3", 3, BLUE, 3, 2, 0},
	{"-", K_SUB, RED, 4, 2, 0}, {"1/x", K_RECIP, BLUE, 5, 2, 0},
	{"M+", K_MPLUS, RED, 0, 3, 0}, {"0", 0, BLUE, 1, 3, 0}, {"+/-", K_NEG, BLUE, 2, 3, 0}, {".", K_DOT, BLUE, 3, 3, 0},
	{"+", K_ADD, RED, 4, 3, 0}, {"=", K_EQ, RED, 5, 3, 0},
};

static const Spec scientific[] = {
	{"Backspace", K_BACK, RED, 0, -1, 1}, {"CE", K_CE, RED, 1, -1, 1}, {"C", K_C, RED, 2, -1, 1},
	{"Sta", B_STA, DKBLUE, 0, 0, 0}, {"F-E", K_FE, PURPLE, 1, 0, 0}, {"(", K_LPAREN, PURPLE, 2, 0, 0},
	{")", K_RPAREN, PURPLE, 3, 0, 0}, {"MC", K_MC, RED, 4, 0, 0}, {"7", 7, BLUE, 5, 0, 0}, {"8", 8, BLUE, 6, 0, 0},
	{"9", 9, BLUE, 7, 0, 0}, {"/", K_DIV, RED, 8, 0, 0}, {"Mod", K_MOD, RED, 9, 0, 0}, {"And", K_AND, RED, 10, 0, 0},
	{"Ave", K_AVE, DKBLUE, 0, 1, 0}, {"dms", K_DMS, PURPLE, 1, 1, 0}, {"Exp", K_EXP, PURPLE, 2, 1, 0},
	{"ln", K_LN, PURPLE, 3, 1, 0}, {"MR", K_MR, RED, 4, 1, 0}, {"4", 4, BLUE, 5, 1, 0}, {"5", 5, BLUE, 6, 1, 0},
	{"6", 6, BLUE, 7, 1, 0}, {"*", K_MUL, RED, 8, 1, 0}, {"Or", K_OR, RED, 9, 1, 0}, {"Xor", K_XOR, RED, 10, 1, 0},
	{"Sum", K_SUM, DKBLUE, 0, 2, 0}, {"sin", K_SIN, PURPLE, 1, 2, 0}, {"x^y", K_POW, PURPLE, 2, 2, 0},
	{"log", K_LOG, PURPLE, 3, 2, 0}, {"MS", K_MS, RED, 4, 2, 0}, {"1", 1, BLUE, 5, 2, 0}, {"2", 2, BLUE, 6, 2, 0},
	{"3", 3, BLUE, 7, 2, 0}, {"-", K_SUB, RED, 8, 2, 0}, {"Lsh", K_LSH, RED, 9, 2, 0}, {"Not", K_NOT, RED, 10, 2, 0},
	{"s", K_S, DKBLUE, 0, 3, 0}, {"cos", K_COS, PURPLE, 1, 3, 0}, {"x^3", K_CUBE, PURPLE, 2, 3, 0},
	{"n!", K_FACT, PURPLE, 3, 3, 0}, {"M+", K_MPLUS, RED, 4, 3, 0}, {"0", 0, BLUE, 5, 3, 0},
	{"+/-", K_NEG, BLUE, 6, 3, 0}, {".", K_DOT, BLUE, 7, 3, 0}, {"+", K_ADD, RED, 8, 3, 0}, {"=", K_EQ, RED, 9, 3, 0},
	{"Int", K_INT, RED, 10, 3, 0},
	{"Dat", K_DAT, DKBLUE, 0, 4, 0}, {"tan", K_TAN, PURPLE, 1, 4, 0}, {"x^2", K_SQR, PURPLE, 2, 4, 0},
	{"1/x", K_RECIP, PURPLE, 3, 4, 0}, {"pi", K_PI, BLUE, 4, 4, 0}, {"A", 10, BLUE, 5, 4, 0}, {"B", 11, BLUE, 6, 4, 0},
	{"C", 12, BLUE, 7, 4, 0}, {"D", 13, BLUE, 8, 4, 0}, {"E", 14, BLUE, 9, 4, 0}, {"F", 15, BLUE, 10, 4, 0},
};

/* each view's size, and where its parts are */
#define STD_W 260
#define STD_H 232
#define SCI_W 464
#define SCI_H 300
#define MENU_H 20

static void button_rect(int view, const Spec *s, int *x, int *y, int *w, int *h)
{
	*h = BH;
	if (s->row < 0) {   /* (Backspace, CE and C: along the top, from the right) */
		Spec last = {.col = view ? 10 : 5};   /* (flush with the grid's right edge) */
		int lx, ly, lw, lh;
		button_rect(view, &last, &lx, &ly, &lw, &lh);
		int right = lx + lw;
		*w = WIDE_W;
		*x = right - (3 - s->col) * (WIDE_W + 4) + 4;
		*y = view ? MENU_H + 72 : MENU_H + 36;
		return;
	}
	*w = BW;
	int col = s->col;
	if (ui_right_to_left()) {   /* (laid out right to left, the digits still read 7 8 9, as a keypad's do: their
	                               columns put the other way round, which the window's mirroring undoes) */
		int a = view ? 5 : 1, b = view ? (s->row == 4 ? 10 : 7) : 3;
		if (col >= a && col <= b)
			col = a + b - col;
	}
	if (!view) {
		*x = 10 + col * PITCH_X + (col ? 7 : 0);   /* (the memory's column apart) */
		*y = MENU_H + 72 + s->row * PITCH_Y;
		return;
	}
	/* Scientific: statistics | functions | memory | digits and operators, with gaps between */
	int gap = col >= 1 ? 8 : 0;
	gap += col >= 4 ? 8 : 0;
	gap += col >= 5 ? 8 : 0;
	*x = 7 + col * PITCH_X + gap;
	*y = MENU_H + 108 + s->row * PITCH_Y;
}

/* ---------- drawing ---------- */

static BFont *font_r(void)
{
	return ui_font(0);
}

static int disabled_key(int key)
{
	int dec = calc.base == 10;
	if (key >= 0 && key < 16)
		return !calc_digit_ok(&calc, key);
	switch (key) {
	case K_DOT: case K_EXP: case K_FE: case K_DMS: case K_SIN: case K_COS: case K_TAN: case K_PI:
		return !dec;
	case K_AVE: case K_SUM: case K_S: case K_DAT:
		return !stat_win;
	}
	return 0;
}

static void draw_button(Widget *w, Surface *s)
{
	Button *b = w->data;
	int down = w->value || b->flash;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x, w->y, w->w, w->h, down ? BEVEL_PRESSED : BEVEL_RAISED);
	BFont *f = font_r();
	const char *t = b->spec->key == K_DOT ? i18n_radix() : b->spec->label;   /* (the decimal point: the user's) */
	int tw = font_width(f, t, -1), d = down ? 1 : 0;
	int tx = w->x + (w->w - tw) / 2 + d, ty = w->y + (w->h - font_height(f)) / 2 + font_ascent(f) + d;
	if (w->disabled) {
		font_draw(f, s, tx + 1, ty + 1, C_HILIGHT, t, -1);
		font_draw(f, s, tx, ty, C_GRAYTEXT, t, -1);
	} else
		font_draw(f, s, tx, ty, b->spec->color, t, -1);
}

static void refresh(void);
static void press(int key);
static void stats_open(void);
static void copy(void);
static void paste(void);

static int button_event(Widget *w, XEvent *e)
{
	if (w->disabled)
		return 1;
	int in = e->xbutton.x >= w->x && e->xbutton.y >= w->y && e->xbutton.x < w->x + w->w && e->xbutton.y < w->y + w->h;
	if (e->type == ButtonPress && e->xbutton.button == Button1)
		w->value = 1;
	else if (e->type == MotionNotify) {
		if (!(e->xmotion.state & Button1Mask))   /* (only passing over it: held, it goes in and out with the pointer) */
			return 1;
		int v = e->xmotion.x >= w->x && e->xmotion.y >= w->y && e->xmotion.x < w->x + w->w && e->xmotion.y < w->y + w->h;
		if (v == w->value)
			return 1;
		w->value = v;
	} else if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		w->value = 0;
		ui_damage(w);
		if (in)
			press(((Button *)w->data)->spec->key);
		return 1;
	} else
		return 1;
	ui_damage(w);
	return 1;
}

static void draw_readout(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	char t[256];
	calc_display(&calc, t, sizeof t);
	BFont *f = font_r();
	int tw = font_width(f, t, -1);
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	font_draw(f, s, w->x + w->w - 6 - tw, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), C_TEXT, t, -1);
	draw_unclip(s);
}

static void draw_box(Widget *w, Surface *s)   /* (the memory's "M", the parentheses' "(=2") */
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	char t[16] = "";
	if (w == mem_box && calc.mem != 0)
		strcpy(t, "M");
	else if (w == paren_box && calc.parens)
		snprintf(t, sizeof t, "(=%d", calc.parens);
	BFont *f = font_r();
	int tw = font_width(f, t, -1);
	font_draw(f, s, w->x + (w->w - tw) / 2, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), C_TEXT, t, -1);
}

/* Scientific's etched frames, round the radio buttons and the check boxes */
static void etched(Pixmap pm, int x, int y, int w, int h)
{
	bevel(pm, x, y, w, h, BEVEL_THIN_IN);
	bevel(pm, x + 1, y + 1, w - 2, h - 2, BEVEL_THIN_OUT);
}

static void draw_backdrop(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	if (w == backdrop[1]) {
		etched(s->pm, 6, MENU_H + 34, 228, 30);
		etched(s->pm, 238, MENU_H + 34, SCI_W - 244, 30);
		etched(s->pm, 6, MENU_H + 70, 110, 32);
	}
}

/* ---------- what's shown follows the state ---------- */

static void refresh(void)
{
	int dec = calc.base == 10;
	for (int v = 0; v < 2; v++)
		for (int i = 0; i < nbuttons[v]; i++) {
			Widget *w = buttons[v][i].w;
			int dis = disabled_key(buttons[v][i].spec->key);
			if (dis != w->disabled) {
				w->disabled = dis;
				ui_damage(w);
			}
		}
	for (int i = 0; i < 4; i++)
		base_radio[i]->value = calc.base == (int[]){16, 10, 8, 2}[i];
	for (int i = 0; i < 3; i++) {
		angle_radio[i]->value = calc.angle == i;
		angle_radio[i]->hidden = !sci || !dec;
	}
	for (int i = 0; i < 4; i++) {
		word_radio[i]->value = calc.bits == (int[]){64, 32, 16, 8}[i];
		word_radio[i]->hidden = !sci || dec;
	}
	inv_check->value = calc.inv;
	hyp_check->value = calc.hyp;
	ui_damage(display);
	ui_damage(mem_box);
	if (sci)
		ui_damage(paren_box);
	ui_redraw(win);
}

static void stats_refresh(void);

static void press(int key)
{
	if (key == B_STA) {
		stats_open();
		return;
	}
	calc_key(&calc, key);
	if (key == K_DAT)
		stats_refresh();
	refresh();
}

/* the button that key has, shown pressed while it's held, and for a moment at least. (The keyboard's asked, not its
   release waited for: that goes elsewhere when a menu's opened or the window's left meanwhile) */
static void unflash(void *arg)
{
	Button *b = arg;
	char down[32];
	XQueryKeymap(ui_display(), down);
	if (b->code && b->code < 256 && down[b->code / 8] >> (b->code % 8) & 1) {
		ui_timer(30, unflash, b);
		return;
	}
	b->flash = 0;
	ui_damage(b->w);
}

static void flash(int key)
{
	for (int i = 0; i < nbuttons[sci]; i++) {
		Button *b = &buttons[sci][i];
		if (b->spec->key == key && !b->w->disabled) {
			ui_timer_cancel(unflash, b);
			b->flash = 1, b->code = typed;
			ui_damage(b->w);
			ui_timer(100, unflash, b);
			return;
		}
	}
}

/* ---------- settings ---------- */

static void save_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "calc.conf");
	Config *c = config_load(path);
	config_set(c, "calculator", "view", sci ? "scientific" : "standard");
	config_set_bool(c, "calculator", "digit_grouping", calc.grouping);
	config_save(c, path);
	config_free(c);
}

static void set_view(int s)
{
	sci = s;
	calc_set_sci(&calc, s);
	int w = s ? SCI_W : STD_W, h = s ? SCI_H : STD_H;
	for (int v = 0; v < 2; v++) {
		for (int i = 0; i < nbuttons[v]; i++)
			buttons[v][i].w->hidden = v != s;
		backdrop[v]->hidden = v != s;
	}
	for (int i = 0; i < 4; i++)
		base_radio[i]->hidden = !s;
	inv_check->hidden = hyp_check->hidden = !s;
	paren_box->hidden = !s;
	display->x = 6, display->y = MENU_H + 6, display->w = w - 12, display->h = 23;
	mem_box->x = s ? 122 : 12, mem_box->y = s ? MENU_H + 72 : MENU_H + 36, mem_box->w = 27, mem_box->h = 26;
	menubar->w = w;
	Display *d = ui_display();
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {
		hints->flags = PMinSize | PMaxSize;
		hints->min_width = hints->max_width = w;
		hints->min_height = hints->max_height = h;
		ui_set_size_hints(win, hints);
		XFree(hints);
	}
	XResizeWindow(d, win->xwin, (unsigned)dpx(w), (unsigned)dpx(h));
	win->w = w, win->h = h;
	refresh();
}

/* ---------- the Statistics Box ---------- */

static int quitting;

static void stats_closed(UiWindow *uw)
{
	(void)uw;
	stat_win = NULL;
	if (!quitting)   /* (not as the calculator itself closes: its window may be gone) */
		refresh();
}

static void stats_refresh(void)
{
	if (!stat_win)
		return;
	char **items = calloc((size_t)(calc.nstats ? calc.nstats : 1), sizeof *items);
	if (!items)
		return;
	Calc shown = calc;   /* (each number as the display would show it) */
	for (int i = 0; i < calc.nstats; i++) {
		char t[256];
		shown.error = NULL, shown.entering = 0, shown.value = calc.stats[i];
		calc_display(&shown, t, sizeof t);
		items[i] = strdup(t);
		if (!items[i]) {   /* (out of memory: the list as it was) */
			for (int k = 0; k < i; k++)
				free(items[k]);
			free(items);
			return;
		}
	}
	ui_set_items(stat_list, (const char *const *)items, calc.nstats);
	for (int i = 0; i < calc.nstats; i++)
		free(items[i]);
	free(items);
	char n[32];
	snprintf(n, sizeof n, "n=%d", calc.nstats);
	ui_set_text(stat_n, n);
	ui_redraw(stat_win);
}

static void stat_ret(Widget *w)
{
	(void)w;
	XRaiseWindow(ui_display(), win->xwin);
	XSetInputFocus(ui_display(), win->xwin, RevertToParent, CurrentTime);
}

static void stat_load(Widget *w)
{
	(void)w;
	int i = stat_list->value;
	if (i >= 0 && i < calc.nstats) {
		calc_set_value(&calc, calc.stats[i]);
		refresh();
	}
}

static void stat_cd(Widget *w)
{
	(void)w;
	int i = stat_list->value;
	if (i < 0 || i >= calc.nstats)
		return;
	memmove(calc.stats + i, calc.stats + i + 1, (size_t)(calc.nstats - i - 1) * sizeof *calc.stats);
	calc.nstats--;
	stats_refresh();
	stat_list->value = i < calc.nstats ? i : calc.nstats - 1;
}

static void stat_cad(Widget *w)
{
	(void)w;
	calc.nstats = 0;
	stats_refresh();
}

static void stats_open(void)
{
	if (stat_win) {
		XRaiseWindow(ui_display(), stat_win->xwin);
		return;
	}
	stat_win = ui_window(_("Statistics Box"), 260, 200, 1);
	if (!stat_win)
		return;
	stat_win->on_destroy = stats_closed;
	stat_list = ui_add(stat_win, UI_LIST, 8, 8, 244, 130, "");
	stat_list->view = UI_VIEW_PLAIN;
	const char *labels[] = {_("RET"), _("LOAD"), _("CD"), _("CAD")};
	void (*cbs[])(Widget *) = {stat_ret, stat_load, stat_cd, stat_cad};
	for (int i = 0; i < 4; i++) {
		Widget *b = ui_add(stat_win, UI_BUTTON, 8 + i * 52, 148, 46, 23, labels[i]);
		b->on_change = cbs[i];
	}
	stat_n = ui_add(stat_win, UI_LABEL, 8 + 4 * 52 + 2, 152, 40, 16, "n=0");
	stats_refresh();
	ui_show(stat_win);
	refresh();
}

/* ---------- Unit Conversion's ---------- */

static long double shown(void)
{
	return calc.error ? 0 : calc_value(&calc);
}

static void use(long double v)   /* (a number as if it had been typed; an error is cleared as by its first digit) */
{
	if (calc.error)
		calc_key(&calc, K_CE);
	calc_set_value(&calc, v);
	refresh();
}

static const ConvertHost convert_host = {shown, use};

/* ---------- the keyboard (Windows' keys) and pasting ---------- */

static int key_of(KeySym sym, unsigned state)
{
	int ctrl = state & ControlMask;
	if (ctrl) {
		switch (sym) {
		case XK_l: case XK_L: return K_MC;
		case XK_r: case XK_R: return K_MR;
		case XK_m: case XK_M: return K_MS;
		case XK_p: case XK_P: return K_MPLUS;
		case XK_s: case XK_S: return sci ? B_STA : -1;
		case XK_a: case XK_A: return sci ? K_AVE : -1;
		case XK_t: case XK_T: return sci ? K_SUM : -1;
		case XK_d: case XK_D: return sci ? K_S : -1;
		}
		return -1;
	}
	if (sym >= XK_0 && sym <= XK_9)
		return (int)(sym - XK_0);
	if (sym >= XK_KP_0 && sym <= XK_KP_9)
		return (int)(sym - XK_KP_0);
	if (sci && calc.base == 16 && sym >= XK_a && sym <= XK_f)
		return 10 + (int)(sym - XK_a);
	if (sci && calc.base == 16 && sym >= XK_A && sym <= XK_F)
		return 10 + (int)(sym - XK_A);
	switch (sym) {
	case XK_period: case XK_comma: case XK_KP_Decimal: case XK_KP_Separator: return K_DOT;
	case XK_plus: case XK_KP_Add: return K_ADD;
	case XK_minus: case XK_KP_Subtract: return K_SUB;
	case XK_asterisk: case XK_KP_Multiply: return K_MUL;
	case XK_slash: case XK_KP_Divide: return K_DIV;
	case XK_Return: case XK_KP_Enter: case XK_equal: return K_EQ;
	case XK_Escape: return K_C;
	case XK_Delete: case XK_KP_Delete: return K_CE;
	case XK_BackSpace: return K_BACK;
	case XK_F9: return K_NEG;
	case XK_r: case XK_R: return K_RECIP;
	case XK_at: return sci ? K_SQR : K_SQRT;
	case XK_percent: return sci ? K_MOD : K_PCT;
	}
	if (!sci)
		return -1;
	switch (sym) {
	case XK_parenleft: return K_LPAREN;
	case XK_parenright: return K_RPAREN;
	case XK_n: return K_LN;
	case XK_l: return K_LOG;
	case XK_s: return K_SIN;
	case XK_o: return K_COS;
	case XK_t: return K_TAN;
	case XK_y: return K_POW;
	case XK_numbersign: return K_CUBE;
	case XK_exclam: return K_FACT;
	case XK_p: return K_PI;
	case XK_x: return K_EXP;
	case XK_e: return calc.base == 10 ? K_EXP : -1;
	case XK_m: return K_DMS;
	case XK_v: return K_FE;
	case XK_ampersand: return K_AND;
	case XK_bar: return K_OR;
	case XK_asciicircum: return K_XOR;
	case XK_less: return K_LSH;
	case XK_asciitilde: return K_NOT;
	case XK_semicolon: return K_INT;
	case XK_Insert: return K_DAT;
	}
	return -1;
}

static void set_base(int base);
static void set_bits(int bits);

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if ((state & Mod1Mask) && ((sym >= XK_a && sym <= XK_z) || (sym >= XK_A && sym <= XK_Z)))
		return 0;   /* (Alt and a letter: the menus' access keys, as Windows' Calculator had them) */
	if ((state & ControlMask) && (sym == XK_c || sym == XK_C || sym == XK_Insert)) {
		copy();
		return 1;
	}
	if (((state & ControlMask) && (sym == XK_v || sym == XK_V)) || ((state & ShiftMask) && sym == XK_Insert)) {
		paste();
		return 1;
	}
	if ((state & ControlMask) && (sym == XK_u || sym == XK_U)) {
		convert_open(&convert_host, win->xwin);
		return 1;
	}
	if (sym >= XK_A && sym <= XK_Z && !(state & ShiftMask))   /* (Caps Lock: the same key) */
		sym += XK_a - XK_A;
	if (sci && !(state & ControlMask)) {   /* (Inv, Hyp, the base, the angle or the word) */
		if (sym == XK_i || sym == XK_h) {
			if (sym == XK_i)
				calc.inv = !calc.inv;
			else
				calc.hyp = !calc.hyp;
			refresh();
			return 1;
		}
		static const KeySym bases[4] = {XK_F5, XK_F6, XK_F7, XK_F8};
		for (int i = 0; i < 4; i++)
			if (sym == bases[i]) {
				set_base((int[]){16, 10, 8, 2}[i]);
				return 1;
			}
		if (calc.base == 10 && sym >= XK_F2 && sym <= XK_F4) {
			calc.angle = (int)(sym - XK_F2);
			refresh();
			return 1;
		}
		if (calc.base != 10 && (sym == XK_F12 || (sym >= XK_F2 && sym <= XK_F4))) {
			set_bits(sym == XK_F12 ? 64 : (int[]){32, 16, 8}[sym - XK_F2]);
			return 1;
		}
	}
	int k = key_of(sym, state);
	if (k < 0 || (k != B_STA && disabled_key(k)))
		return 0;
	flash(k);
	press(k);
	return 1;
}

static void copy(void)
{
	int g = calc.grouping;   /* (the number alone, without its groups) */
	calc.grouping = 0;
	char t[256];
	calc_display(&calc, t, sizeof t);
	calc.grouping = g;
	if (!calc.error)
		clip_set_text(t);
}

/* whether a . pasted where numbers have a comma for their point only parts the thousands: one with a comma after it in the
   same number, or another . (1.234,5 and 1.234.567; 1.234 alone could be either, and is a number typed with a point) */
static int dot_groups(const char *s, size_t len, size_t i)
{
	const char *radix = i18n_radix();
	if (*radix != ',')
		return 0;
	for (size_t k = i + 1; k < len && ((s[k] >= '0' && s[k] <= '9') || s[k] == '.' || s[k] == ','); k++)
		if (s[k] == ',' || s[k] == '.')
			return 1;
	while (i-- && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.'))
		if (s[i] == '.')
			return 1;
	return 0;
}

static int takes_sign(int key)   /* (after it, or first of all, a - is the number's own) */
{
	return key == -1 || key == K_LPAREN || (key >= K_ADD && key <= K_LSH);
}

/* what's pasted is typed: a key for each character (so "12+3=" works out) */
static void pasted(const char *s, size_t len)
{
	if (!s)
		return;
	const char *radix = i18n_radix(), *thou = calc.base == 10 ? i18n_thousands() : "";
	size_t tl = strlen(thou);
	int skip_thou = tl && strcmp(thou, radix) && thou[0] != '.', last = -1, minus = 0;   /* (minus: the number coming is negative) */
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (skip_thou && i + tl <= len && !memcmp(s + i, thou, tl)) {
			i += tl - 1;   /* (a digit group's separator: skipped) */
			continue;
		}
		if (ch == ' ' || ch == '\t' || ch == '\r' || (ch == '.' && calc.base == 10 && dot_groups(s, len, i)))
			continue;
		KeySym sym = ch >= 0x20 && ch < 0x7f ? (KeySym)ch : NoSymbol;
		int k = ch == '\n' ? K_EQ : sym == NoSymbol ? -1 : key_of(sym, 0);
		if (k == -1 && calc.base == 10 && (ch == 'e' || ch == 'E'))
			k = K_EXP;
		if (minus && !(k >= 0 && k <= K_DOT))   /* (that number's done) */
			press(K_NEG), minus = 0;
		if (last == K_EXP && (k == K_ADD || k == K_SUB)) {   /* (1e-5) */
			if (k == K_SUB)
				press(K_NEG);
			last = k;
			continue;
		}
		if (k == K_SUB && takes_sign(last) && i + 1 < len && ((s[i + 1] >= '0' && s[i + 1] <= '9') || s[i + 1] == *radix || s[i + 1] == '.')) {
			minus = 1;
			continue;
		}
		if (k >= 0 && k != B_STA && !disabled_key(k))
			press(k), last = k;
	}
	if (minus)
		press(K_NEG);
}

static void paste(void)
{
	clip_paste_text(pasted);
}

/* ---------- menus ---------- */

enum { M_COPY = 1, M_PASTE, M_STANDARD, M_SCIENTIFIC, M_GROUPING, M_CONVERT, M_ABOUT };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_COPY: copy(); break;
	case M_PASTE: paste(); break;
	case M_STANDARD: case M_SCIENTIFIC:
		if ((id == M_SCIENTIFIC) != sci) {
			if (stat_win && id == M_STANDARD)
				ui_close(stat_win);
			set_view(id == M_SCIENTIFIC);
			save_settings();
		}
		break;
	case M_GROUPING:
		calc.grouping = !calc.grouping;
		save_settings();
		stats_refresh();
		refresh();
		break;
	case M_CONVERT: convert_open(&convert_host, win->xwin); break;
	case M_ABOUT: {
		char t[256];
		snprintf(t, sizeof t, _("Deskpad Calculator\nVersion %s"), DESKPAD_VERSION);
		ui_message(_("About Calculator"), t);
		break;
	}
	}
}

static void menubar_clicked(Widget *w)
{
	switch (w->value) {
	case 0: {
		UiMenuItem m[] = {{.label = _("Copy\tCtrl+C"), .id = M_COPY}, {.label = _("Paste\tCtrl+V"), .id = M_PASTE}};
		ui_menubar_open(w, m, 2, menu_chosen);
		break;
	}
	case 1: {
		UiMenuItem m[] = {{.label = _("Standard"), .id = M_STANDARD, .radio = 1, .checked = !sci},
		                  {.label = _("Scientific"), .id = M_SCIENTIFIC, .radio = 1, .checked = sci},
		                  {.separator = 1},
		                  {.label = _("Digit grouping"), .id = M_GROUPING, .checked = calc.grouping},
		                  {.separator = 1},
		                  {.label = _("Unit Conversion...\tCtrl+U"), .id = M_CONVERT}};
		ui_menubar_open(w, m, LEN(m), menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Calculator"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
	}
}

/* ---------- the radio buttons and check boxes ---------- */

static void set_base(int base)
{
	calc_set_base(&calc, base);
	stats_refresh();
	refresh();
}

static void set_bits(int bits)
{
	calc_set_bits(&calc, bits);
	refresh();
}

static void radio_changed(Widget *w)
{
	for (int i = 0; i < 4; i++)
		if (w == base_radio[i] && w->value)
			set_base((int[]){16, 10, 8, 2}[i]);
	for (int i = 0; i < 3; i++)
		if (w == angle_radio[i] && w->value) {
			calc.angle = i;
			refresh();
		}
	for (int i = 0; i < 4; i++)
		if (w == word_radio[i] && w->value)
			set_bits((int[]){64, 32, 16, 8}[i]);
}

static void check_changed(Widget *w)
{
	if (w == inv_check)
		calc.inv = w->value;
	else
		calc.hyp = w->value;
}

/* ---------- the window ---------- */

static void closed(UiWindow *uw)
{
	(void)uw;
	quitting = 1;
	ui_quit();
}

static int hook(XEvent *e)
{
	if (e->type == KeyPress)
		typed = e->xkey.keycode;
	return clip_event(e);
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-calc");
	if (ui_init()) {
		fprintf(stderr, "deskpad-calc: can't open the display\n");
		return 1;
	}
	calc_init(&calc);
	char path[1024];
	config_path(path, sizeof path, "calc.conf");
	Config *cf = config_load(path);
	int want_sci = !strcmp(config_get(cf, "calculator", "view", "standard"), "scientific");
	calc.grouping = config_bool(cf, "calculator", "digit_grouping", 0);
	config_free(cf);

	win = ui_window(_("Calculator"), STD_W, STD_H, 1);
	if (!win)
		return 1;
	ui_window_icon_named(win, "accessories-calculator");
	win->on_close = closed;
	win->on_key = on_key;
	clip_init(ui_display());
	ui_event_hook(hook);

	for (int v = 0; v < 2; v++) {   /* (first: under everything else) */
		backdrop[v] = ui_add(win, UI_CUSTOM, 0, MENU_H, v ? SCI_W : STD_W, (v ? SCI_H : STD_H) - MENU_H, "");
		backdrop[v]->draw = draw_backdrop;
	}
	menubar = ui_add(win, UI_MENUBAR, 0, 0, STD_W, MENU_H, "");
	const char *const menus[] = {_("Edit"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 3);
	menubar->on_change = menubar_clicked;
	display = ui_add(win, UI_CUSTOM, 6, MENU_H + 6, STD_W - 12, 23, "");
	display->draw = draw_readout;
	display->keep_ltr = 1;   /* (the number at the right, as a calculator's is, in a window laid out right to left too) */
	mem_box = ui_add(win, UI_CUSTOM, 12, MENU_H + 36, 27, 26, "");
	mem_box->draw = draw_box;
	paren_box = ui_add(win, UI_CUSTOM, 158, MENU_H + 72, 34, 26, "");
	paren_box->draw = draw_box;

	static const char *const base_names[4] = {N_("Hex"), N_("Dec"), N_("Oct"), N_("Bin")};
	for (int i = 0; i < 4; i++) {
		base_radio[i] = ui_add(win, UI_RADIO, 14 + i * 54, MENU_H + 40, 52, 18, _(base_names[i]));
		base_radio[i]->group = 1;
		base_radio[i]->on_change = radio_changed;
	}
	static const char *const angle_names[3] = {N_("Degrees"), N_("Radians"), N_("Grads")};
	for (int i = 0; i < 3; i++) {
		angle_radio[i] = ui_add(win, UI_RADIO, 246 + i * 72, MENU_H + 40, 72, 18, _(angle_names[i]));
		angle_radio[i]->group = 2;
		angle_radio[i]->on_change = radio_changed;
	}
	static const char *const word_names[4] = {N_("Qword"), N_("Dword"), N_("Word"), N_("Byte")};
	for (int i = 0; i < 4; i++) {
		word_radio[i] = ui_add(win, UI_RADIO, 246 + i * 53, MENU_H + 40, 52, 18, _(word_names[i]));
		word_radio[i]->group = 3;
		word_radio[i]->on_change = radio_changed;
	}
	inv_check = ui_add(win, UI_CHECK, 14, MENU_H + 77, 46, 18, _("Inv"));
	hyp_check = ui_add(win, UI_CHECK, 64, MENU_H + 77, 46, 18, _("Hyp"));
	inv_check->on_change = hyp_check->on_change = check_changed;

	for (int v = 0; v < 2; v++) {
		const Spec *specs = v ? scientific : standard;
		int n = v ? (int)(sizeof scientific / sizeof *scientific) : (int)(sizeof standard / sizeof *standard);
		for (int i = 0; i < n; i++) {
			int x, y, w, h;
			button_rect(v, &specs[i], &x, &y, &w, &h);
			Button *b = &buttons[v][i];
			b->spec = &specs[i];
			b->w = ui_add(win, UI_CUSTOM, x, y, w, h, "");
			b->w->draw = draw_button;
			b->w->event = button_event;
			b->w->data = b;
		}
		nbuttons[v] = n;
	}
	set_view(want_sci);
	ui_show(win);
	ui_run();
	clip_keep();
	return 0;
}
