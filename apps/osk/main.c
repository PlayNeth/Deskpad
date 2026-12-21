/* deskpad-osk: On-Screen Keyboard, as Windows XP's is: the whole keyboard (the function keys, the main block,
 * the keys for moving about) drawn in a window that never takes the keyboard itself, so what's clicked goes to the
 * window being typed in (sent with XTest). The labels are the keyboard layout's own, shifted, with AltGr or with
 * Caps Lock as they'd type; Shift, Ctrl, Alt, AltGr and the Windows key stay down for the next key clicked. The
 * keys are the physical ones (X keycodes), so it's the layout in use that decides what they type. */
#define _GNU_SOURCE
#include "i18n.h"
#include "ui.h"

#include <X11/XKBlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a key: its X keycode, where it is (in key units, from the top left) and how big; a name for the ones whose
   label isn't what they type (as keycaps have it: in English) */
typedef struct { int code; float x, y, w; const char *name; int mod; } Key;
enum { M_NONE, M_SHIFT = 1, M_CTRL = 2, M_ALT = 4, M_ALTGR = 8, M_WIN = 16, M_CAPS = 32 };

#define F 0.0f   /* (the function row) */
#define R1 1.25f
#define R2 2.25f
#define R3 3.25f
#define R4 4.25f
#define R5 5.25f
#define NAV 15.5f

static const Key layout[] = {
	{9, 0, F, 1, "Esc", 0},
	{67, 2, F, 1, "F1", 0}, {68, 3, F, 1, "F2", 0}, {69, 4, F, 1, "F3", 0}, {70, 5, F, 1, "F4", 0},
	{71, 6.5f, F, 1, "F5", 0}, {72, 7.5f, F, 1, "F6", 0}, {73, 8.5f, F, 1, "F7", 0}, {74, 9.5f, F, 1, "F8", 0},
	{75, 11, F, 1, "F9", 0}, {76, 12, F, 1, "F10", 0}, {95, 13, F, 1, "F11", 0}, {96, 14, F, 1, "F12", 0},
	{107, NAV, F, 1, "PrtSc", 0}, {78, NAV + 1, F, 1, "ScrLk", 0}, {127, NAV + 2, F, 1, "Pause", 0},
	{49, 0, R1, 1, NULL, 0}, {10, 1, R1, 1, NULL, 0}, {11, 2, R1, 1, NULL, 0}, {12, 3, R1, 1, NULL, 0},
	{13, 4, R1, 1, NULL, 0}, {14, 5, R1, 1, NULL, 0}, {15, 6, R1, 1, NULL, 0}, {16, 7, R1, 1, NULL, 0},
	{17, 8, R1, 1, NULL, 0}, {18, 9, R1, 1, NULL, 0}, {19, 10, R1, 1, NULL, 0}, {20, 11, R1, 1, NULL, 0},
	{21, 12, R1, 1, NULL, 0}, {22, 13, R1, 2, "Bksp", 0},
	{118, NAV, R1, 1, "Ins", 0}, {110, NAV + 1, R1, 1, "Home", 0}, {112, NAV + 2, R1, 1, "PgUp", 0},
	{23, 0, R2, 1.5f, "Tab", 0}, {24, 1.5f, R2, 1, NULL, 0}, {25, 2.5f, R2, 1, NULL, 0}, {26, 3.5f, R2, 1, NULL, 0},
	{27, 4.5f, R2, 1, NULL, 0}, {28, 5.5f, R2, 1, NULL, 0}, {29, 6.5f, R2, 1, NULL, 0}, {30, 7.5f, R2, 1, NULL, 0},
	{31, 8.5f, R2, 1, NULL, 0}, {32, 9.5f, R2, 1, NULL, 0}, {33, 10.5f, R2, 1, NULL, 0}, {34, 11.5f, R2, 1, NULL, 0},
	{35, 12.5f, R2, 1, NULL, 0}, {51, 13.5f, R2, 1.5f, NULL, 0},
	{119, NAV, R2, 1, "Del", 0}, {115, NAV + 1, R2, 1, "End", 0}, {117, NAV + 2, R2, 1, "PgDn", 0},
	{66, 0, R3, 1.75f, "Caps", M_CAPS}, {38, 1.75f, R3, 1, NULL, 0}, {39, 2.75f, R3, 1, NULL, 0},
	{40, 3.75f, R3, 1, NULL, 0}, {41, 4.75f, R3, 1, NULL, 0}, {42, 5.75f, R3, 1, NULL, 0}, {43, 6.75f, R3, 1, NULL, 0},
	{44, 7.75f, R3, 1, NULL, 0}, {45, 8.75f, R3, 1, NULL, 0}, {46, 9.75f, R3, 1, NULL, 0}, {47, 10.75f, R3, 1, NULL, 0},
	{48, 11.75f, R3, 1, NULL, 0}, {36, 12.75f, R3, 2.25f, "Enter", 0},
	{50, 0, R4, 1.25f, "Shift", M_SHIFT}, {94, 1.25f, R4, 1, NULL, 0}, {52, 2.25f, R4, 1, NULL, 0},
	{53, 3.25f, R4, 1, NULL, 0}, {54, 4.25f, R4, 1, NULL, 0}, {55, 5.25f, R4, 1, NULL, 0}, {56, 6.25f, R4, 1, NULL, 0},
	{57, 7.25f, R4, 1, NULL, 0}, {58, 8.25f, R4, 1, NULL, 0}, {59, 9.25f, R4, 1, NULL, 0}, {60, 10.25f, R4, 1, NULL, 0},
	{61, 11.25f, R4, 1, NULL, 0}, {97, 12.25f, R4, 1, NULL, 0}, {62, 13.25f, R4, 1.75f, "Shift", M_SHIFT},
	{111, NAV + 1, R4, 1, "\xe2\x86\x91", 0},
	{37, 0, R5, 1.5f, "Ctrl", M_CTRL}, {133, 1.5f, R5, 1.25f, "Win", M_WIN}, {64, 2.75f, R5, 1.25f, "Alt", M_ALT},
	{65, 4, R5, 6, "", 0}, {108, 10, R5, 1.25f, "AltGr", M_ALTGR}, {135, 11.25f, R5, 1.25f, "Menu", 0},
	{105, 12.5f, R5, 2.5f, "Ctrl", M_CTRL},
	{113, NAV, R5, 1, "\xe2\x86\x90", 0}, {116, NAV + 1, R5, 1, "\xe2\x86\x93", 0}, {114, NAV + 2, R5, 1, "\xe2\x86\x92", 0},
};
#define NKEYS (int)(sizeof layout / sizeof *layout)
#define COLS 18.5f
#define ROWS 6.25f

static UiWindow *win;
static Widget *board;
static Display *dpy;
static int latched;          /* (the modifiers held for the next key) */
static int pressed = -1;     /* (the key the pointer's down on) */
static char present[NKEYS];  /* (keys the layout has: the extra ones of ISO and ABNT keyboards are left out when not) */

/* a keysym's text, for a label (Latin-1, Unicode keysyms, and the dead keys as the accents they make) */
static int keysym_text(KeySym ks, char *out, size_t n)
{
	static const struct { KeySym ks; const char *t; } dead[] = {
		{XK_dead_grave, "`"}, {XK_dead_acute, "\xc2\xb4"}, {XK_dead_circumflex, "^"}, {XK_dead_tilde, "~"},
		{XK_dead_diaeresis, "\xc2\xa8"}, {XK_dead_cedilla, "\xc2\xb8"}, {XK_dead_abovering, "\xc2\xb0"},
		{XK_dead_macron, "\xc2\xaf"}, {XK_dead_caron, "\xcb\x87"}, {XK_dead_ogonek, "\xcb\x9b"},
	};
	for (size_t i = 0; i < sizeof dead / sizeof *dead; i++)
		if (ks == dead[i].ks) {
			snprintf(out, n, "%s", dead[i].t);
			return 1;
		}
	unsigned long u = 0;
	if ((ks >= 0x20 && ks <= 0x7e) || (ks >= 0xa0 && ks <= 0xff))
		u = ks;
	else if ((ks & 0xff000000) == 0x01000000)
		u = ks & 0xffffff;
	else if (ks == XK_EuroSign)
		u = 0x20ac;
	if (!u || n < 5)
		return 0;
	char *o = out;
	if (u < 0x80)
		*o++ = (char)u;
	else if (u < 0x800)
		*o++ = (char)(0xc0 | u >> 6), *o++ = (char)(0x80 | (u & 63));
	else if (u < 0x10000)
		*o++ = (char)(0xe0 | u >> 12), *o++ = (char)(0x80 | (u >> 6 & 63)), *o++ = (char)(0x80 | (u & 63));
	else
		*o++ = (char)(0xf0 | u >> 18), *o++ = (char)(0x80 | (u >> 12 & 63)), *o++ = (char)(0x80 | (u >> 6 & 63)),
		*o++ = (char)(0x80 | (u & 63));
	*o = 0;
	return 1;
}

static int caps_on(void)
{
	unsigned st = 0;
	XkbGetIndicatorState(dpy, XkbUseCoreKbd, &st);
	return st & 1;
}

static int group(void)
{
	XkbStateRec s;
	return XkbGetState(dpy, XkbUseCoreKbd, &s) == Success ? s.group : 0;
}

/* what a key types now: its keysym at the level Shift, AltGr and Caps Lock make (a letter's case follows Caps) */
static KeySym key_sym(int code, int grp, int caps)
{
	int shift = !!(latched & M_SHIFT), lvl3 = !!(latched & M_ALTGR);
	KeySym base = XkbKeycodeToKeysym(dpy, (KeyCode)code, grp, lvl3 ? 2 : 0);
	KeySym lower, upper;
	XConvertCase(base, &lower, &upper);
	if (caps && lower != upper)   /* (a letter: Caps Lock turns Shift round) */
		shift = !shift;
	KeySym ks = XkbKeycodeToKeysym(dpy, (KeyCode)code, grp, (lvl3 ? 2 : 0) + shift);
	return ks ? ks : base;
}

static void label_of(const Key *k, int grp, int caps, char *out, size_t n)
{
	if (k->name) {
		snprintf(out, n, "%s", k->name);   /* (as keyboards print them, in English) */
		return;
	}
	if (!keysym_text(key_sym(k->code, grp, caps), out, n))
		*out = 0;
}

static void key_rect(const Widget *w, const Key *k, int *x, int *y, int *kw, int *kh)
{
	float u = (float)w->w / COLS, v = (float)w->h / ROWS;
	*x = w->x + (int)(k->x * u + 0.5f), *y = w->y + (int)(k->y * v + 0.5f);
	*kw = (int)((k->x + k->w) * u + 0.5f) - (int)(k->x * u + 0.5f) - 2;
	*kh = (int)((k->y + 1) * v + 0.5f) - (int)(k->y * v + 0.5f) - 2;
}

static void draw_board(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_FACE);
	BFont *f = ui_font(0);
	int grp = group(), caps = caps_on();
	for (int i = 0; i < NKEYS; i++) {
		if (!present[i])
			continue;
		const Key *k = &layout[i];
		int x, y, kw, kh;
		key_rect(w, k, &x, &y, &kw, &kh);
		int down = i == pressed || (k->mod && k->mod != M_CAPS && (latched & k->mod)) || (k->mod == M_CAPS && caps);
		fill(pm, x, y, kw, kh, down ? (RGB){235, 233, 226} : (RGB){248, 248, 246});
		bevel(pm, x, y, kw, kh, down ? BEVEL_SUNKEN : BEVEL_RAISED);
		char t[32];
		label_of(k, grp, caps, t, sizeof t);
		int tw = font_width(f, t, -1);
		if (tw > kw - 4)
			tw = kw - 4;
		draw_clip(s, x + 2, y + 2, kw - 4, kh - 4);
		font_draw(f, s, x + (kw - tw) / 2 + down, y + (kh - font_height(f)) / 2 + font_ascent(f) + down,
		          k->mod && (latched & k->mod) ? C_SELECT : C_TEXT, t, -1);
		draw_unclip(s);
	}
}

/* ---------- typing ---------- */

static const struct { int mod, code; } mod_keys[] = {
	{M_SHIFT, 50}, {M_CTRL, 37}, {M_ALT, 64}, {M_ALTGR, 108}, {M_WIN, 133},
};

static void send(int code, int down)
{
	XTestFakeKeyEvent(dpy, (unsigned)code, down ? True : False, CurrentTime);
}

static void type_key(const Key *k)
{
	if (k->mod == M_CAPS) {   /* (the real Caps Lock: its light, and what the layout makes of it) */
		send(k->code, 1), send(k->code, 0);
	} else if (k->mod) {   /* (held for the next key; clicked again: let go) */
		latched ^= k->mod;
	} else {
		for (size_t i = 0; i < sizeof mod_keys / sizeof *mod_keys; i++)
			if (latched & mod_keys[i].mod)
				send(mod_keys[i].code, 1);
		send(k->code, 1);
		send(k->code, 0);
		for (int i = (int)(sizeof mod_keys / sizeof *mod_keys) - 1; i >= 0; i--)
			if (latched & mod_keys[i].mod)
				send(mod_keys[i].code, 0);
		latched = 0;
	}
	XFlush(dpy);
	ui_damage(board);
}

static int key_at(const Widget *w, int px, int py)
{
	for (int i = 0; i < NKEYS; i++) {
		int x, y, kw, kh;
		if (!present[i])
			continue;
		key_rect(w, &layout[i], &x, &y, &kw, &kh);
		if (px >= x && px < x + kw && py >= y && py < y + kh)
			return i;
	}
	return -1;
}

static void repeat(void *arg);
static int repeat_mods;

static int board_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		pressed = key_at(w, e->xbutton.x, e->xbutton.y);
		if (pressed >= 0 && !layout[pressed].mod) {   /* (held: it repeats, as a key held down does) */
			repeat_mods = latched;
			type_key(&layout[pressed]);
			ui_timer(500, repeat, NULL);
		}
		ui_damage(w);
		return 1;
	}
	if (e->type == ButtonRelease) {
		ui_timer_cancel(repeat, NULL);
		int at = key_at(w, e->xbutton.x, e->xbutton.y);
		if (pressed >= 0 && at == pressed && layout[pressed].mod)
			type_key(&layout[pressed]);
		pressed = -1;
		repeat_mods = 0;
		ui_damage(w);
		return 1;
	}
	return e->type == MotionNotify;
}

static void repeat(void *arg)
{
	(void)arg;
	if (pressed < 0 || layout[pressed].mod)
		return;
	latched = repeat_mods;   /* (the same key again, with the same modifiers) */
	type_key(&layout[pressed]);
	ui_timer(60, repeat, NULL);
}

static void find_present(void)
{
	int grp = group();
	for (int i = 0; i < NKEYS; i++)   /* (a key with nothing on it in this layout isn't shown) */
		present[i] = layout[i].name || XkbKeycodeToKeysym(dpy, (KeyCode)layout[i].code, grp, 0) != NoSymbol;
}

/* the layout changed (Control Panel > Keyboard, or switched with its keys): the labels again */
static int xkb_base = -1;

static int hook(XEvent *e)
{
	if (e->type == xkb_base) {
		XkbEvent *xe = (XkbEvent *)e;
		if (xe->any.xkb_type == XkbStateNotify || xe->any.xkb_type == XkbNewKeyboardNotify ||
		    xe->any.xkb_type == XkbMapNotify || xe->any.xkb_type == XkbIndicatorStateNotify) {
			if (xe->any.xkb_type == XkbMapNotify)
				XkbRefreshKeyboardMapping(&xe->map);
			find_present();
			ui_damage(board);
		}
		return 0;
	}
	return 0;
}

static void layout_win(UiWindow *uw)
{
	board->x = 6, board->y = 6, board->w = uw->w - 12, board->h = uw->h - 12;
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-osk");
	if (ui_init()) {
		fprintf(stderr, "deskpad-osk: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	int ev, err, maj, min;
	if (!XTestQueryExtension(dpy, &ev, &err, &maj, &min)) {
		fprintf(stderr, "deskpad-osk: the X server has no XTest\n");
		return 1;
	}
	int op, major = XkbMajorVersion, minor = XkbMinorVersion;
	if (XkbQueryExtension(dpy, &op, &xkb_base, &err, &major, &minor)) {
		XkbSelectEvents(dpy, XkbUseCoreKbd, XkbNewKeyboardNotifyMask | XkbMapNotifyMask | XkbStateNotifyMask |
		                                    XkbIndicatorStateNotifyMask,
		                XkbNewKeyboardNotifyMask | XkbMapNotifyMask | XkbStateNotifyMask | XkbIndicatorStateNotifyMask);
	}
	find_present();
	int sw, sh;
	ui_screen_size(&sw, &sh);
	int u = sw / 34 < 28 ? 28 : sw / 34;   /* (a key: a 34th of the screen's width, as big as a finger at least) */
	win = ui_window(_("On-Screen Keyboard"), (int)(COLS * u) + 12, (int)(ROWS * u) + 12, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-osk");
	XWMHints *wh = XAllocWMHints();   /* (it never takes the keyboard: what's typed goes where the user was typing) */
	if (wh) {
		wh->flags = InputHint;
		wh->input = False;
		XSetWMHints(dpy, win->xwin, wh);
		XFree(wh);
	}
	Atom above = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
	XChangeProperty(dpy, win->xwin, XInternAtom(dpy, "_NET_WM_STATE", False), XInternAtom(dpy, "ATOM", False), 32,
	                PropModeReplace, (unsigned char *)&above, 1);
	win->on_resize = layout_win;
	board = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	board->draw = draw_board;
	board->event = board_event;
	board->keep_ltr = 1;   /* (a keyboard's keys where they are on the keyboard, in a window laid out right to left) */
	layout_win(win);
	ui_event_hook(hook);
	XMoveWindow(dpy, win->xwin, dpx((sw - win->w) / 2), dpx(sh - win->h - 60));
	ui_show(win);
	ui_run();   /* (nothing's left held down: the modifiers are only pressed around a key) */
	return 0;
}
