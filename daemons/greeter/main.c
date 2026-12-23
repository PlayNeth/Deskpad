/* deskpad-greeter: Deskpad's own login screen, a LightDM greeter (lightdm.conf: greeter-session=deskpad-greeter).
 *   deskpad-greeter               run by LightDM, on the X server it starts for the login screen
 *   deskpad-greeter --test-mode   (or DESKPAD_GREETER_TEST=1) without LightDM, for trying it and screenshots: the
 *                                 users from the password file (DESKPAD_GREETER_PASSWD: another file in its form),
 *                                 the password "test" lets any of them in, Shut Down and the others only say what
 *                                 they'd do; DESKPAD_GREETER_MANUAL=1 adds Other User (a name typed in)
 *
 * The screen is Windows 2000's colours in the shape of the welcome screen that came after it: a band along the top
 * and the bottom, Deskpad's name on the left, the users on the right, each with their picture (~/.face, or
 * AccountsService's); the one chosen asks for the password under its name. Along the bottom: Shut Down...,
 * Accessibility, the session and the keyboard layout (when there's more than one to choose), and a note.
 * Every monitor shows the background; the main one shows the rest.
 * Its settings: /etc/deskpad/greeter.conf (DESKPAD_GREETER_CONF: another file), each key explained in it. */
#define _GNU_SOURCE
#include "greeter.h"
#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "image.h"
#include "ui.h"

#include <X11/XKBlib.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef SYSCONFDIR
#define SYSCONFDIR "/etc"
#endif

#define BAND 78   /* (the bands' height, each with a 2-pixel line on its inner edge) */

static const RGB white = {255, 255, 255}, rule_lit = {166, 202, 240}, rule_dark = {42, 86, 132},
                 band_end = {40, 82, 143};   /* (the bands' gradient: #0a246a towards the desktop's blue) */

enum { ROW_USER, ROW_GUEST, ROW_OTHER };
typedef struct {
	int kind;
	char login[64], title[128], session[128];
	Pixmap face[2];   /* (its picture: 46 pixels, and 56 for the one chosen) */
	int has_face;
} Row;

static int test;
static Display *dpy;
static UiWindow *win;
static Widget *canvas, *pw, *go, *shut, *acc, *sess_combo, *kb_combo;
static BFont *f_title, *f_big, *f_name;
static int scr_w, scr_h, mx, my, mw, mh;   /* (the screen; the main monitor in it) */

static Row *rows;
static int nrows, sel = -1;
static int row_y[512], row_h[512], list_x, list_y, list_w, list_h, total_h, scroll;
static UiBar bar;
static GSession *sessions;
static int nsessions;
static GLayout *layouts;
static int nlayouts;

/* what's being asked and said */
static char prompt[256], msg[512], pam_err[512];
static int secret = 1, prompted, waiting, nsecret, asked_name, msg_err, checking, caps, autologin;

/* the settings */
static RGB bg_color = {58, 110, 165};
static char bg_path[1024], title[128], note[512], want_layouts[256];
static int bg_fit = FIT_FILL, accessibility = 1;
static Image bg_img;
static int bg_loaded;
static Pixmap bg_pm;
static int bg_w, bg_h;
static int xkb_event = -1, rr_event = -1;
static Cursor arrow;

/* the helpers Accessibility starts (stopped when someone logs on) */
static pid_t helpers[2];
static const char *const helper_cmd[2] = {"deskpad-osk", "deskpad-magnifier"};

static void place(void);

/* ---- small drawings: each as the mockup has it ---- */

static void thick(int w)
{
	XSetLineAttributes(dpy, draw_gc(), (unsigned)w, LineSolid, CapButt, JoinMiter);
}

/* The pictures are the icon theme's (Deskpad's, or its classic one: greeter.conf's icons), each drawn by hand below
   when the theme hasn't got it or isn't installed. */
static int themed(Surface *s, const char *name, int x, int y, int size)
{
	return icons_show(s, name, x, y, size);
}

/* Deskpad's mark, 40 x 48: a legal pad, its shadow, the rules, the red margin and the binding's rings */
static void draw_logo(Drawable d, int x, int y)
{
	fill(d, x + 6, y + 7, 31, 39, (RGB){26, 26, 26});
	fill(d, x + 2, y + 3, 33, 42, (RGB){58, 58, 58});
	fill(d, x + 4, y + 5, 29, 38, (RGB){255, 246, 216});
	for (int i = 0; i < 5; i++)
		fill(d, x + 5, y + 14 + i * 6, 27, 2, (RGB){107, 143, 214});
	fill(d, x + 9, y + 5, 2, 38, (RGB){216, 58, 58});
	for (int i = 0; i < 4; i++)
		fill(d, x + 7 + i * 7, y + 1, 3, 7, (RGB){74, 74, 74});
}

/* the gray head and shoulders of a user without a picture (32 x 32) */
static void draw_nobody(Drawable d, int x, int y)
{
	GC gc = draw_gc();
	XSetForeground(dpy, gc, pixel(C_SHADOW));
	darc(d, gc, x + 10, y + 5, 12, 12, 0, 360 * 64, 1);
	darc(d, gc, x + 4, y + 19, 24, 22, 0, 180 * 64, 1);
}

/* Shut Down's: a red square with the white power sign (16 x 16) */
static void icon_power(Drawable d, int x, int y)
{
	fill(d, x + 1, y + 1, 14, 14, C_TEXT);
	fill(d, x + 2, y + 2, 12, 12, (RGB){192, 0, 0});
	GC gc = draw_gc();
	XSetForeground(dpy, gc, pixel(white));
	thick(2);
	darc(d, gc, x + 4, y + 5, 7, 7, 135 * 64, 270 * 64, 0);
	thick(0);
	fill(d, x + 6, y + 5, 4, 2, (RGB){192, 0, 0});   /* (open at the top, clear of its line) */
	fill(d, x + 7, y + 3, 2, 5, white);
}

/* Accessibility's: a little figure, arms out (16 x 16) */
static void icon_access(Drawable d, int x, int y)
{
	const RGB navy = C_ACTIVE1;
	GC gc = draw_gc();
	XSetForeground(dpy, gc, pixel(navy));
	darc(d, gc, x + 6, y + 1, 4, 4, 0, 360 * 64, 1);
	fill(d, x + 3, y + 6, 10, 2, navy);
	fill(d, x + 7, y + 6, 2, 5, navy);
	for (int i = 0; i < 4; i++) {   /* (its legs) */
		int out = (i + 1) / 2;
		fill(d, x + 6 - out, y + 11 + i, 2, 1, navy);
		fill(d, x + 8 + out, y + 11 + i, 2, 1, navy);
	}
}

/* the log-on button's arrow (14 x 12) */
static void icon_arrow(Drawable d, int x, int y)
{
	fill(d, x + 1, y + 5, 10, 2, C_TEXT);
	for (int i = 0; i < 5; i++) {
		fill(d, x + 10 - i, y + 5 - i, 2, 1, C_TEXT);
		fill(d, x + 10 - i, y + 6 + i, 2, 1, C_TEXT);
	}
}

/* the yellow warning sign (Caps Lock), and the red circle with a cross (what went wrong): 16 x 16 */
static void icon_warn(Drawable d, int x, int y)
{
	for (int i = 0; i < 15; i++) {   /* (row by row, an even number of pixels: its mark's two are in the middle) */
		int half = i / 2;
		fill(d, x + 7 - half, y + 1 + i, 2 * half + 2, 1, C_TEXT);
		if (i < 14)
			fill(d, x + 8 - half, y + 1 + i, 2 * half, 1, (RGB){255, 215, 0});
	}
	fill(d, x + 7, y + 6, 2, 4, C_TEXT);
	fill(d, x + 7, y + 11, 2, 2, C_TEXT);
}

static void icon_error(Drawable d, int x, int y)
{
	GC gc = draw_gc();
	XSetForeground(dpy, gc, pixel((RGB){120, 0, 0}));
	darc(d, gc, x + 1, y + 1, 14, 14, 0, 360 * 64, 1);
	XSetForeground(dpy, gc, pixel((RGB){220, 30, 30}));
	darc(d, gc, x + 2, y + 2, 12, 12, 0, 360 * 64, 1);
	for (int i = 0; i < 8; i++) {   /* (the cross: 8 x 8, its ends cut) */
		int a = i > 0 ? i - 1 : 0, b = i < 7 ? i + 1 : 7;
		fill(d, x + 4 + a, y + 4 + i, b - a + 1, 1, white);
		fill(d, x + 11 - b, y + 4 + i, b - a + 1, 1, white);
	}
}

/* the chosen user's band: dark blue fading out to the right, over whatever is behind */
static void fade(Surface *s, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	XLinearGradient lg = {{XDoubleToFixed(0), 0}, {XDoubleToFixed(w), 0}};
	XFixed stops[2] = {0, XDoubleToFixed(1)};
	XRenderColor cols[2] = {{10 * 257, 36 * 257, 106 * 257, 0xffff}, {10 * 257, 36 * 257, 106 * 257, 0}};
	Picture g = XRenderCreateLinearGradient(dpy, &lg, stops, cols, 2);
	XRenderComposite(dpy, PictOpOver, g, None, s->pic, 0, 0, 0, 0, x, y, (unsigned)w, (unsigned)h);
	XRenderFreePicture(dpy, g);
}

/* a text's lines that fit in w (at most max), into buf (NUL-separated) */
static int wrap(BFont *f, const char *t, int w, char *buf, size_t n, const char **lines, int max)
{
	snprintf(buf, n, "%s", t);
	int k = 0;
	char *p = buf;
	while (*p && k < max) {
		char *brk = NULL, *q = p;
		while (*q && *q != '\n') {
			char *e = q + strcspn(q, " \n");
			if (font_width(f, p, (int)(e - p)) > w && brk)
				break;
			brk = e;
			q = *e == ' ' ? e + 1 : e;
		}
		char *end = brk ? brk : q;
		lines[k++] = p;
		p = *end ? end + 1 : end;
		*end = 0;
	}
	return k;
}

/* ---- the screen ---- */

static void draw_background(Surface *s)
{
	if (*bg_path && !bg_loaded)
		bg_loaded = image_load(bg_path, &bg_img) == 0 ? 1 : -1;
	if (bg_loaded != 1) {
		fill(s->pm, 0, 0, scr_w, scr_h, bg_color);
		return;
	}
	if (bg_pm && (bg_w != scr_w || bg_h != scr_h)) {
		XFreePixmap(dpy, bg_pm);
		bg_pm = None;
	}
	if (!bg_pm) {   /* (drawn once for the screen's size: the picture on each monitor, as the desktop has it) */
		bg_pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)scr_w, (unsigned)scr_h,
		                      (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
		bg_w = scr_w, bg_h = scr_h;
		draw_scratch_begin();
		fill(bg_pm, 0, 0, scr_w, scr_h, bg_color);
		draw_scratch_end();
		int nm = 0;
		XRRMonitorInfo *mons = XRRGetMonitors(dpy, DefaultRootWindow(dpy), True, &nm);
		if (mons && nm > 0)
			for (int i = 0; i < nm; i++)
				image_draw(dpy, bg_pm, &bg_img, bg_fit, mons[i].x, mons[i].y, mons[i].width, mons[i].height);
		else
			image_draw(dpy, bg_pm, &bg_img, bg_fit, 0, 0, scr_w, scr_h);
		if (mons)
			XRRFreeMonitors(mons);
	}
	if (s->mirror) {   /* (laid out right to left: flipped in, so the picture's on the screen as it is) */
		static Picture pic;
		static Pixmap pic_of;
		if (pic_of != bg_pm) {
			if (pic)
				XRenderFreePicture(dpy, pic);
			pic = XRenderCreatePicture(dpy, bg_pm, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, DefaultScreen(dpy))), 0, NULL);
			pic_of = bg_pm;
		}
		draw_flipped(s, pic, 0, 0, scr_w, scr_h);
	} else
		XCopyArea(dpy, bg_pm, s->pm, draw_gc(), 0, 0, (unsigned)scr_w, (unsigned)scr_h, 0, 0);
}

static int fields_shown(void)   /* (the chosen one is asked something: not the guest, who needs no password) */
{
	return sel >= 0 && rows[sel].kind != ROW_GUEST;
}

static int guest_chosen(void)   /* (then the arrow alone, under the name: clicked, or Enter, logs on) */
{
	return sel >= 0 && rows[sel].kind == ROW_GUEST;
}

static int caps_shown(void)
{
	return caps && fields_shown() && secret;
}

/* the chosen user's lines: the message under the password box, and its height */
static int msg_lines(const char **lines, char *buf, size_t n)
{
	if (!*msg)
		return 0;
	int w = list_w - 90 - 22 - 24;   /* (clear of the scroll bar, when there is one) */
	if (w < 100)
		w = 100;
	return wrap(ui_font(0), msg, w, buf, n, lines, 6);
}

static int chosen_height(void)
{
	int nh = font_height(f_name), lh = font_height(ui_font(0)), h = 10 + nh;
	if (fields_shown())
		h += 6 + lh + 6 + 22;
	else if (guest_chosen())
		h += 6 + 22;
	const char *lines[6];
	char buf[600];
	int k = msg_lines(lines, buf, sizeof buf);
	if (k)
		h += 6 + (k * (lh + 1) > 16 ? k * (lh + 1) : 16);
	if (caps_shown())
		h += 6 + 16;
	h += 10;
	return h < 82 ? 82 : h;
}

static void draw_list(Surface *s)
{
	Pixmap pm = s->pm;
	BFont *f = ui_font(0);
	int lh = font_height(f), nh = font_height(f_name), barw = total_h > list_h ? UI_SCROLL_W + 2 : 0;
	draw_clip(s, list_x, list_y, list_w, list_h);
	for (int i = 0; i < nrows; i++) {
		int ry = list_y - scroll + row_y[i], rh = row_h[i];
		if (ry + rh < list_y || ry > list_y + list_h)
			continue;
		int big = i == sel, box = big ? 62 : 52, bx = list_x + 14, by = ry + 10, tx = bx + box + 14;
		if (big)
			fade(s, list_x, ry, list_w - barw, rh);
		fill(pm, bx, by, box, box, C_FACE);
		bevel(pm, bx, by, box, box, BEVEL_SUNKEN);
		if (rows[i].has_face) {
			draw_upright_begin(s, bx + 3, by + 3, box - 6, box - 6);
			XCopyArea(dpy, rows[i].face[big], pm, draw_gc(), 0, 0, (unsigned)(box - 6), (unsigned)(box - 6), bx + 3, by + 3);
			draw_upright(s, bx + 3, by + 3, box - 6, box - 6);   /* (the picture the right way round) */
		} else if (!themed(s, "avatar-default", bx + 3, by + 3, box - 6))
			draw_nobody(pm, bx + (box - 32) / 2, by + (box - 32) / 2);
		if (!big) {
			font_draw_fit(f_big, s, tx, by + box / 2 - font_height(f_big) / 2 + font_ascent(f_big), list_w - barw - (tx - list_x),
			              white, rows[i].title);
			continue;
		}
		int y = by;
		font_draw_fit(f_name, s, tx, y + font_ascent(f_name), list_w - barw - (tx - list_x) - 8, white, rows[i].title);
		y += nh;
		if (fields_shown()) {
			font_draw_fit(f, s, tx, y + 6 + font_ascent(f), list_w - (tx - list_x) - 14, white, prompt);
			y += 6 + lh + 6 + 22;
		} else if (guest_chosen())
			y += 6 + 22;
		const char *lines[6];
		char buf[600];
		int k = msg_lines(lines, buf, sizeof buf);
		if (k) {
			y += 6;
			int mx0 = tx;
			if (msg_err) {
				if (!themed(s, "dialog-error", tx, y, 16))
					icon_error(pm, tx, y);
				mx0 += 22;
			}
			int ty = y + (k == 1 ? (16 - lh) / 2 : 0);
			for (int j = 0; j < k; j++)
				font_draw(f, s, mx0, ty + j * (lh + 1) + font_ascent(f), white, lines[j], -1);
			y += k * (lh + 1) > 16 ? k * (lh + 1) : 16;
		}
		if (caps_shown()) {
			y += 6;
			if (!themed(s, "dialog-warning", tx, y, 16))
				icon_warn(pm, tx, y);
			font_draw(f, s, tx + 22, y + (16 - lh) / 2 + font_ascent(f), white, _("Caps Lock is on."), -1);
		}
	}
	draw_unclip(s);
	if (barw)
		ui_scrollbar(pm, list_x + list_w - UI_SCROLL_W, list_y, list_h, scroll, list_h, total_h);
}

static void draw_canvas(Widget *wd, Surface *s)
{
	(void)wd;
	if (bar.first != scroll) {   /* (scrolled by its bar, which redraws the whole canvas: the box follows the row) */
		scroll = bar.first;
		place();
	}
	Pixmap pm = s->pm;
	draw_background(s);
	gradient(s, mx, my, mw, BAND, C_ACTIVE1, band_end, 0);
	fill(pm, mx, my + BAND, mw, 2, rule_lit);
	fill(pm, mx, my + mh - BAND - 2, mw, 2, rule_lit);
	gradient(s, mx, my + mh - BAND, mw, BAND, C_ACTIVE1, band_end, 0);
	int cx = mx + mw / 2, cy = my + mh / 2;
	int dh = mh - 298 < 600 ? mh - 298 : 600;
	if (dh > 0) {   /* (the line between the name and the users: lit on its left, shaded on its right) */
		fill(pm, cx - 1, cy - dh / 2, 1, dh, rule_lit);
		fill(pm, cx, cy - dh / 2, 1, dh, rule_dark);
	}
	/* Deskpad's mark and name, and what to do, against the line's left */
	int right = cx - 36, top = cy - 84, th = font_height(f_title), tw = font_width(f_title, title, -1);
	int rowh = th > 48 ? th : 48;
	if (!themed(s, "deskpad", right - tw - 12 - 48, top + (rowh - 48) / 2, 48))
		draw_logo(pm, right - tw - 12 - 40, top + (rowh - 48) / 2);
	font_draw(f_title, s, right - tw, top + (rowh - th) / 2 + font_ascent(f_title), white, title, -1);
	const char *begin = _("To begin, click your user name");
	font_draw(f_big, s, right - font_width(f_big, begin, -1), top + rowh + 18 + font_ascent(f_big), white, begin, -1);
	draw_list(s);
	/* along the bottom: the combo boxes' names, and the note on the right */
	BFont *f = ui_font(0);
	int mid = my + mh - BAND / 2, base = mid - font_height(f) / 2 + font_ascent(f);
	if (!sess_combo->hidden)
		font_draw(f, s, sess_combo->x - 10 - font_width(f, _("Session:"), -1), base, white, _("Session:"), -1);
	if (!kb_combo->hidden)
		font_draw(f, s, kb_combo->x - 10 - font_width(f, _("Keyboard:"), -1), base, white, _("Keyboard:"), -1);
	if (*note && wd->value) {   /* (value: there's room for it) */
		const char *lines[4];
		char buf[600];
		int k = wrap(f, note, 240, buf, sizeof buf, lines, 4), y = mid - k * 15 / 2;
		for (int i = 0; i < k; i++)
			font_draw(f, s, mx + mw - 28 - font_width(f, lines[i], -1), y + i * 15 + (15 - font_height(f)) / 2 + font_ascent(f),
			          white, lines[i], -1);
	}
}

/* a button with a picture before its words: the toolkit's button underneath (pressed, focused, clicked), this
   drawn over it with the picture and the words, moved with it when it's held down */
static void draw_button_face(Widget *wd, Surface *s)
{
	Widget *b = wd->data;
	if (b->hidden)
		return;
	int down = win->pressed == b && win->pressed_inside;
	void (*icon)(Drawable, int, int) = b == shut ? icon_power : b == acc ? icon_access : NULL;
	if (!icon) {   /* (the log-on arrow alone) */
		if (!themed(s, "go-next", b->x + (b->w - 16) / 2 + down, b->y + (b->h - 16) / 2 + down, 16))
			icon_arrow(s->pm, b->x + (b->w - 14) / 2 + down, b->y + (b->h - 12) / 2 + down);
		return;
	}
	BFont *f = ui_font(0);
	if (!themed(s, b == shut ? "system-shutdown" : "preferences-desktop-accessibility", b->x + 10 + down,
	            b->y + (b->h - 16) / 2 + down, 16))
		icon(s->pm, b->x + 10 + down, b->y + (b->h - 16) / 2 + down);
	font_draw(f, s, b->x + 32 + down, b->y + (b->h - font_height(f)) / 2 + font_ascent(f) + down,
	          b->disabled ? C_GRAYTEXT : C_TEXT, wd->text, -1);
}

static Widget *face_over(Widget *b, const char *label)
{
	Widget *f = ui_add(win, UI_ICON, b->x, b->y, b->w, b->h, label);
	snprintf(f->icon_name, sizeof f->icon_name, "#deskpad-greeter-none");   /* (no picture of the theme's: draw) */
	f->draw = draw_button_face;
	f->data = b;
	return f;
}

static Widget *shut_face, *acc_face, *go_face;

/* where everything goes: the rows, the boxes in the chosen one, the bottom band */
static void place(void)
{
	int cx = mx + mw / 2, cy = my + mh / 2;
	/* (440 wide, from a little above the middle: less on a small screen, clear of the bands) */
	list_x = cx + 24, list_y = cy - 170;
	if (list_y < my + BAND + 2 + 12)
		list_y = my + BAND + 2 + 12;
	list_w = mx + mw - 12 - list_x < 440 ? mx + mw - 12 - list_x : 440;
	list_h = my + mh - BAND - 2 - 16 - list_y;
	if (list_h < 82)
		list_h = 82;
	total_h = 0;
	for (int i = 0; i < nrows && i < 512; i++) {
		row_h[i] = i == sel ? chosen_height() : 72;
		row_y[i] = total_h;
		total_h += row_h[i] + 10;
	}
	if (total_h)
		total_h -= 10;
	bar.owner = canvas;
	bar.total = total_h, bar.vis = list_h, bar.line = 82;
	bar.first = scroll;
	ui_bar_clamp(&bar);
	scroll = bar.first;

	/* the password box and its button, in the chosen row (hidden when it's scrolled out of the list) */
	int nh = font_height(f_name), lh = font_height(ui_font(0));
	int hide = !fields_shown() && !guest_chosen();
	if (sel >= 0 && sel < 512) {
		int ry = list_y - scroll + row_y[sel];
		int room = list_w - 90 - 6 - 28 - 8 - (total_h > list_h ? UI_SCROLL_W + 2 : 0);
		pw->w = room < 180 ? room : 180;   /* (narrower on a small screen) */
		if (pw->w < 60)
			pw->w = 60;
		pw->x = list_x + 90, pw->y = ry + 10 + nh + 6 + lh + 6;
		go->x = pw->x + pw->w + 6, go->y = pw->y;
		if (guest_chosen())
			go->x = pw->x, go->y = ry + 10 + nh + 6;
		hide |= go->y < list_y || go->y + 22 > list_y + list_h;
	}
	pw->hidden = hide || !fields_shown();
	go->hidden = go_face->hidden = hide;
	go_face->x = go->x, go_face->y = go->y;

	/* the bottom band: the buttons on the left, the note on the right, the combo boxes between */
	BFont *f = ui_font(0);
	int mid = my + mh - BAND / 2;
	shut->x = mx + 28, shut->y = mid - 12;
	shut->w = 42 + font_width(f, shut_face->text, -1);
	acc->x = shut->x + shut->w + 8, acc->y = shut->y;
	acc->w = 42 + font_width(f, acc_face->text, -1);
	acc->hidden = acc_face->hidden = !accessibility;
	shut_face->x = shut->x, shut_face->y = shut->y, shut_face->w = shut->w;
	acc_face->x = acc->x, acc_face->y = acc->y, acc_face->w = acc->w;
	int left = accessibility ? acc->x + acc->w : shut->x + shut->w, right = mx + mw - 28 - 240;
	sess_combo->w = 140, kb_combo->w = 130;
	int sw = sess_combo->hidden ? 0 : font_width(f, _("Session:"), -1) + 10 + sess_combo->w;
	int kw = kb_combo->hidden ? 0 : font_width(f, _("Keyboard:"), -1) + 10 + kb_combo->w;
	int gw = sw + kw + (sw && kw ? 10 : 0);
	canvas->value = right - left >= gw + 40;   /* (room for the note: else it goes, the choices count more) */
	if (!canvas->value)
		right = mx + mw - 28;
	int over = gw + 24 - (right - left);
	if (over > 0 && gw) {   /* (still too little room: the boxes narrower, each by its share) */
		int n = !sess_combo->hidden + !kb_combo->hidden, cut = (over + n - 1) / n;
		if (sw) {
			sess_combo->w = sess_combo->w - cut > 70 ? sess_combo->w - cut : 70;
			sw = font_width(f, _("Session:"), -1) + 10 + sess_combo->w;
		}
		if (kw) {
			kb_combo->w = kb_combo->w - cut > 70 ? kb_combo->w - cut : 70;
			kw = font_width(f, _("Keyboard:"), -1) + 10 + kb_combo->w;
		}
		gw = sw + kw + (sw && kw ? 10 : 0);
	}
	int gx = left + (right - left - gw) / 2;
	if (sw) {
		sess_combo->x = gx + sw - sess_combo->w, sess_combo->y = mid - 10;
		gx += sw + 10;
	}
	if (kw)
		kb_combo->x = gx + kw - kb_combo->w, kb_combo->y = mid - 10;
}

static void redraw(void)
{
	place();
	ui_redraw(win);
}

static void show_chosen(void);

/* something about the chosen user changed (what's asked, a message): its row in view again, whole */
static void redraw_chosen(void)
{
	show_chosen();
	ui_redraw(win);
}

/* the chosen row in view, whole */
static void show_chosen(void)
{
	place();
	if (sel < 0)
		return;
	if (row_y[sel] < scroll)
		scroll = row_y[sel];
	else if (row_y[sel] + row_h[sel] > scroll + list_h)
		scroll = row_y[sel] + row_h[sel] - list_h;
	place();
}

/* ---- the users ---- */

static void load_face(Row *r, const GUser *u)
{
	char paths[3][1100];
	snprintf(paths[0], sizeof paths[0], "%s", u->face);
	snprintf(paths[1], sizeof paths[1], "%s/.face", u->home);
	snprintf(paths[2], sizeof paths[2], "%s/.face.icon", u->home);
	Image img;
	for (int k = 0; k < 3 && !r->has_face; k++) {
		if (!*paths[k] || (k && !*u->home) || image_load(paths[k], &img) != 0)
			continue;
		for (int b = 0; b < 2; b++) {
			int size = b ? 56 : 46;
			r->face[b] = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)size, (unsigned)size,
			                           (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
			draw_scratch_begin();
			fill(r->face[b], 0, 0, size, size, C_WINDOW);
			draw_scratch_end();
			image_draw(dpy, r->face[b], &img, FIT_FILL, 0, 0, size, size);
		}
		free(img.px);
		r->has_face = 1;
	}
}

static void free_rows(void)
{
	for (int i = 0; i < nrows; i++)
		for (int b = 0; b < 2; b++)
			if (rows[i].face[b])
				XFreePixmap(dpy, rows[i].face[b]);
	free(rows);
	rows = NULL;
	nrows = 0;
}

static int by_title(const void *a, const void *b)   /* (as people read them: "user2" before "user10") */
{
	return i18n_natural(((const Row *)a)->title, ((const Row *)b)->title);
}

static void build_rows(void)
{
	free_rows();
	GUser *u = NULL;
	int n = be_hide_users() ? 0 : be_users(&u);
	rows = calloc((size_t)n + 2, sizeof *rows);
	if (!rows) {
		free(u);
		return;
	}
	for (int i = 0; i < n && nrows < 510; i++) {
		Row *r = &rows[nrows++];
		r->kind = ROW_USER;
		snprintf(r->login, sizeof r->login, "%s", u[i].name);
		snprintf(r->title, sizeof r->title, "%s", u[i].title);
		snprintf(r->session, sizeof r->session, "%s", u[i].session);
		load_face(r, &u[i]);
	}
	free(u);
	qsort(rows, (size_t)nrows, sizeof *rows, by_title);
	if (be_has_guest()) {
		rows[nrows].kind = ROW_GUEST;
		snprintf(rows[nrows++].title, sizeof rows[0].title, "%s", _("Guest"));
	}
	if (be_manual_login() || !nrows) {
		rows[nrows].kind = ROW_OTHER;
		snprintf(rows[nrows++].title, sizeof rows[0].title, "%s", _("Other User"));
	}
}

static void sync_session(void)
{
	if (sel < 0 || sess_combo->hidden)
		return;
	const char *want[3] = {rows[sel].session, be_default_session(), "deskpad"};
	for (int k = 0; k < 3; k++)
		for (int i = 0; want[k] && *want[k] && i < nsessions; i++)
			if (!strcmp(sessions[i].key, want[k])) {
				sess_combo->value = i;
				return;
			}
	sess_combo->value = 0;
}

/* LightDM asked to let the chosen one in: the questions come (on_prompt), then the answer (on_complete). The guest
   only once the arrow's clicked: there's nothing to ask, the session would start as soon as it's chosen */
static void ask_again(void)
{
	nsecret = asked_name = 0;
	*pam_err = 0;
	Row *r = &rows[sel];
	if (r->kind == ROW_GUEST) {
		prompted = 1, waiting = 0;
		win->focus = go;
		return;
	}
	prompted = 0, waiting = 1;
	be_authenticate(r->kind == ROW_USER ? r->login : NULL, 0);
}

static void choose(int i)
{
	if (i < 0 || i >= nrows || i == sel)
		return;
	sel = i;
	*msg = 0;
	msg_err = checking = autologin = 0;
	snprintf(prompt, sizeof prompt, "%s", _("Type your password"));
	secret = pw->password = 1;
	explicit_bzero(pw->text, sizeof pw->text);
	ui_set_text(pw, "");
	pw->disabled = go->disabled = 0;
	win->focus = pw;
	sync_session();
	ask_again();
	redraw_chosen();
}

/* ---- what LightDM says ---- */

void on_prompt(const char *text, int is_secret)
{
	if (sel < 0)
		return;
	secret = is_secret;
	if (is_secret && !nsecret++)   /* (the password: in the screen's own words, whatever PAM's are) */
		snprintf(prompt, sizeof prompt, "%s", _("Type your password"));
	else if (!is_secret && rows[sel].kind == ROW_OTHER && !asked_name++)
		snprintf(prompt, sizeof prompt, "%s", _("User name:"));
	else   /* (anything further: a new password asked for, a code...) */
		snprintf(prompt, sizeof prompt, "%s", text);
	pw->password = is_secret;
	ui_set_text(pw, "");
	pw->disabled = go->disabled = 0;
	prompted = 1, waiting = 0;
	if (checking)
		*msg = 0, checking = 0;
	win->focus = pw;
	redraw_chosen();
}

void on_message(const char *text, int error)
{
	snprintf(msg, sizeof msg, "%s", text);
	msg_err = error, checking = 0;
	if (error)
		snprintf(pam_err, sizeof pam_err, "%s", text);
	redraw_chosen();
}

static void stop_helpers(void)
{
	for (int i = 0; i < 2; i++)
		if (helpers[i] > 0) {
			kill(helpers[i], SIGTERM);
			while (waitpid(helpers[i], NULL, 0) < 0 && errno == EINTR)
				;
			helpers[i] = 0;
		}
}

/* the last one to log on, chosen first next time (the greeter's own: $HOME is LightDM's) */
static void state_path(char *out, size_t n)
{
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	if (cache && *cache == '/')
		snprintf(out, n, "%s/deskpad-greeter/state", cache);
	else
		snprintf(out, n, "%s/.cache/deskpad-greeter/state", home ? home : "/tmp");
}

static void remember(void)
{
	if (sel < 0 || rows[sel].kind != ROW_USER)
		return;
	char path[1024];
	state_path(path, sizeof path);
	Config *c = config_load(path);
	config_set(c, "last", "user", rows[sel].login);
	config_save(c, path);
	config_free(c);
}

void on_complete(int ok)
{
	if (sel < 0)
		return;
	waiting = 1;
	checking = 0;
	if (!ok) {
		snprintf(msg, sizeof msg, "%s", *pam_err ? pam_err
		         : _("The password is incorrect. Letters in passwords must be typed using the correct case."));
		msg_err = 1;
		explicit_bzero(pw->text, sizeof pw->text);
		ui_set_text(pw, "");
		pw->disabled = go->disabled = 0;
		ask_again();
		redraw_chosen();
		return;
	}
	snprintf(msg, sizeof msg, "%s", _("Logging on..."));
	msg_err = 0;
	pw->disabled = go->disabled = 1;
	redraw_chosen();
	XSync(dpy, False);
	remember();
	stop_helpers();
	/* the root the background's colour, so there's no black between this screen and the desktop */
	XSetWindowBackground(dpy, DefaultRootWindow(dpy), pixel(bg_color));
	XClearWindow(dpy, DefaultRootWindow(dpy));
	const char *key = autologin || sess_combo->hidden || sess_combo->value < 0 ? NULL : sessions[sess_combo->value].key;
	char err[512] = "";
	if (be_start_session(key, err, sizeof err) == 0) {
		if (test)
			ui_quit();
		return;   /* (LightDM ends this program as the session starts) */
	}
	snprintf(msg, sizeof msg, "%s", *err ? err : _("The session couldn't be started."));
	msg_err = 1;
	pw->disabled = go->disabled = 0;
	ask_again();
	redraw_chosen();
}

void on_users_changed(void)
{
	char was[64] = "";
	int kind = sel >= 0 ? rows[sel].kind : -1;
	if (sel >= 0)
		snprintf(was, sizeof was, "%s", rows[sel].login);
	build_rows();
	sel = -1;
	for (int i = 0; i < nrows && sel < 0; i++)
		if (rows[i].kind == kind && !strcmp(rows[i].login, was))
			sel = i;   /* (still there: still being asked for, nothing begun again) */
	if (sel < 0 && nrows) {
		sel = -1;
		choose(0);
		return;
	}
	redraw();
}

void on_autologin(void)
{
	autologin = 1;
	be_autologin();
}

/* ---- the controls ---- */

static void submit(Widget *w)
{
	(void)w;
	if (!prompted || waiting || go->disabled || sel < 0)
		return;
	if (guest_chosen()) {
		waiting = 1;
		go->disabled = 1;
		be_authenticate(NULL, 1);
		redraw_chosen();
		return;
	}
	be_respond(pw->text);
	explicit_bzero(pw->text, sizeof pw->text);
	ui_set_text(pw, "");
	waiting = 1;
	pw->disabled = go->disabled = 1;
	if (secret) {
		snprintf(msg, sizeof msg, "%s", _("Checking the password..."));
		msg_err = 0, checking = 1;
	}
	redraw_chosen();
}

static void pw_escape(Widget *w)
{
	explicit_bzero(w->text, sizeof w->text);
	ui_set_text(w, "");
}

static void power_chosen(UiWindow *uw, int id)
{
	(void)uw;
	char err[512] = "";
	if (be_power(id - 1, err, sizeof err) != 0 && *err)
		on_message(err, 1);
}

static void shut_clicked(Widget *w)
{
	UiMenuItem items[4];
	int n = 0;
	static const int what[4] = {POWER_SHUTDOWN, POWER_RESTART, POWER_SUSPEND, POWER_HIBERNATE};
	const char *label[4] = {_("Shut down"), _("Restart"), _("Stand by"), _("Hibernate")};
	for (int i = 0; i < 4; i++)
		if (be_can(what[i]))
			items[n++] = (UiMenuItem){.label = label[i], .id = what[i] + 1};
	if (!n)
		return;
	int x, y;
	ui_root_pos(w, &x, &y);
	ui_menu(win, items, n, x, y - ui_menu_height(items, n), power_chosen);   /* (above the button) */
}

static int helper_running(int i)
{
	if (helpers[i] <= 0)
		return 0;
	if (waitpid(helpers[i], NULL, WNOHANG) == 0)
		return 1;
	helpers[i] = 0;   /* (closed by itself) */
	return 0;
}

extern char **environ;

static void access_chosen(UiWindow *uw, int id)
{
	(void)uw;
	int i = id - 1;
	if (i < 0 || i > 1)
		return;
	if (helper_running(i)) {
		kill(helpers[i], SIGTERM);
		while (waitpid(helpers[i], NULL, 0) < 0 && errno == EINTR)
			;
		helpers[i] = 0;
		return;
	}
	/* (spawned, not forked: LightDM's library has a thread of its own; in a session of its own, and none of this
	   program's descriptors, LightDM's pipes among them) */
	posix_spawnattr_t at;
	posix_spawn_file_actions_t fa;
	posix_spawnattr_init(&at);
	posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSID);
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addclosefrom_np(&fa, 3);
	char *argv[] = {(char *)helper_cmd[i], NULL};
	pid_t p;
	if (posix_spawnp(&p, helper_cmd[i], &fa, &at, argv, environ) != 0)
		p = 0;
	posix_spawn_file_actions_destroy(&fa);
	posix_spawnattr_destroy(&at);
	helpers[i] = p;
}

static void acc_clicked(Widget *w)
{
	UiMenuItem items[2] = {
		{.label = _("On-Screen Keyboard"), .id = 1, .checked = helper_running(0), .disabled = !config_in_path(helper_cmd[0])},
		{.label = _("Magnifier"), .id = 2, .checked = helper_running(1), .disabled = !config_in_path(helper_cmd[1])},
	};
	int x, y;
	ui_root_pos(w, &x, &y);
	ui_menu(win, items, 2, x, y - ui_menu_height(items, 2), access_chosen);
}

static void session_changed(Widget *w)
{
	if (sel >= 0 && w->value >= 0 && w->value < nsessions)
		snprintf(rows[sel].session, sizeof rows[sel].session, "%s", sessions[w->value].key);
}

static void layout_changed(Widget *w)
{
	be_set_layout(w->value);
}

/* the users' rows: a click chooses one; the wheel and the scroll bar scroll them */
static int canvas_event(Widget *wd, XEvent *e)
{
	int barx = list_x + list_w - UI_SCROLL_W, has_bar = total_h > list_h;
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		if (has_bar) {
			scroll += e->xbutton.button == Button4 ? -72 : 72;
			redraw();
		}
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int x = e->xbutton.x, y = e->xbutton.y;
		if (has_bar && x >= barx && x < barx + UI_SCROLL_W && y >= list_y && y < list_y + list_h) {
			ui_bar_press(&bar, y - list_y, list_h);
			return 1;
		}
		if (x < list_x || x >= list_x + list_w || y < list_y || y >= list_y + list_h)
			return 1;
		for (int i = 0; i < nrows; i++) {
			int ry = list_y - scroll + row_y[i];
			if (y >= ry && y < ry + row_h[i]) {   /* (once: choosing lays the rows out again) */
				choose(i);
				break;
			}
		}
		return 1;
	}
	if (e->type == MotionNotify && bar.held) {
		ui_bar_motion(&bar, e->xmotion.y - list_y);
		return 1;
	}
	if (e->type == ButtonRelease && bar.held) {
		ui_bar_release(&bar);
		return 1;
	}
	(void)wd;
	return 0;
}

/* Up and Down choose the user before or after (but not in a combo box: they choose there) */
static int win_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)state;
	if ((sym == XK_Up || sym == XK_Down) && (!uw->focus || uw->focus->type != UI_COMBO) && sel >= 0) {
		choose(sel + (sym == XK_Up ? -1 : 1));
		return 1;
	}
	return 0;
}

static void stays(UiWindow *uw)   /* (nothing closes the login screen but logging on) */
{
	(void)uw;
}

/* ---- the screen's size, and X's news ---- */

static void measure(void)
{
	ui_screen_size(&scr_w, &scr_h);
	mx = my = 0, mw = scr_w, mh = scr_h;
	int nm = 0;
	XRRMonitorInfo *mons = XRRGetMonitors(dpy, DefaultRootWindow(dpy), True, &nm);
	for (int i = 0; mons && i < nm; i++)
		if (i == 0 || mons[i].primary)
			mx = mons[i].x, my = mons[i].y, mw = mons[i].width, mh = mons[i].height;
	if (mons)
		XRRFreeMonitors(mons);
	if (ui_right_to_left())   /* (the screen laid out right to left: the main monitor's place from its right) */
		mx = scr_w - mx - mw;
}

static int hook(XEvent *e)
{
	if (xkb_event >= 0 && e->type == xkb_event) {
		XkbEvent *k = (XkbEvent *)e;
		if (k->any.xkb_type == XkbStateNotify) {
			int on = (k->state.locked_mods & LockMask) != 0;
			if (on != caps) {
				caps = on;
				redraw();
			}
		}
		return 1;
	}
	if (rr_event >= 0 && e->type == rr_event + RRScreenChangeNotify) {
		XRRUpdateConfiguration(e);
		measure();
		XMoveResizeWindow(dpy, win->xwin, 0, 0, (unsigned)scr_w, (unsigned)scr_h);
		canvas->w = scr_w, canvas->h = scr_h;
		redraw();
		return 1;
	}
	return 0;
}

/* ---- the settings ---- */

static void load_settings(void)
{
	const char *path = getenv("DESKPAD_GREETER_CONF");
	Config *c = config_load(path && *path ? path : SYSCONFDIR "/deskpad/greeter.conf");
	unsigned r, g, b;
	if (sscanf(config_get(c, "greeter", "color", ""), "#%2x%2x%2x", &r, &g, &b) == 3)
		bg_color = (RGB){(unsigned char)r, (unsigned char)g, (unsigned char)b};
	if (!strcmp(config_get(c, "greeter", "background", "color"), "picture")) {
		snprintf(bg_path, sizeof bg_path, "%s", config_get(c, "greeter", "picture", ""));
		for (int i = 0; i < 5; i++)
			if (!strcmp(config_get(c, "greeter", "fit", "fill"), image_fits[i]))
				bg_fit = i;
	}
	snprintf(title, sizeof title, "%s", config_get(c, "greeter", "title", "Deskpad"));
	const char *n = config_get(c, "greeter", "note", NULL);
	snprintf(note, sizeof note, "%s",
	         n ? n : _("After you log on, you can add or change accounts in Control Panel, Users and Passwords."));
	snprintf(want_layouts, sizeof want_layouts, "%s", config_get(c, "greeter", "layouts", ""));
	accessibility = config_bool(c, "greeter", "accessibility", 1);
	/* (the pictures: Deskpad's smooth ones, or the ones drawn pixel by pixel; Display > Appearance writes it) */
	icons_use_theme(!strcmp(config_get(c, "greeter", "icons", "smooth"), "classic") ? "deskpad-classic" : "deskpad");
	config_free(c);
}

/* the user chosen first: LightDM's hint, else the last one to log on, else the first */
static int first_choice(void)
{
	const char *hint = be_select_user();
	char path[1024], last[64] = "";
	state_path(path, sizeof path);
	Config *c = config_load(path);
	snprintf(last, sizeof last, "%s", config_get(c, "last", "user", ""));
	config_free(c);
	for (int i = 0; i < nrows; i++)
		if (be_select_guest() && rows[i].kind == ROW_GUEST)
			return i;
	for (int k = 0; k < 2; k++)
		for (int i = 0; i < nrows; i++)
			if (rows[i].kind == ROW_USER && !strcmp(rows[i].login, k ? last : hint ? hint : ""))
				return i;
	return 0;
}

int main(int argc, char **argv)
{
	const char *t = getenv("DESKPAD_GREETER_TEST");
	test = t && *t && strcmp(t, "0");
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--test-mode"))
			test = 1;
		else {
			fprintf(stderr, "usage: deskpad-greeter [--test-mode]\n");
			return 2;
		}
	}
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-greeter");
	setenv("DESKPAD_UNSCALED", "1", 1);   /* (the whole screen, in its own pixels: no text size before anyone logs on) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-greeter: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	load_settings();
	if (be_init(test))
		return 1;
	f_title = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=44:bold");
	f_big = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=19");
	f_name = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=21:bold");
	if (!f_title || !f_big || !f_name) {
		fprintf(stderr, "deskpad-greeter: no font\n");
		return 1;
	}

	measure();
	win = ui_window("deskpad-greeter", scr_w, scr_h, 1);
	if (!win)
		return 1;
	/* (over everything, no frame: there's no window manager, and in test mode there may be one) */
	XSetWindowAttributes a = {.override_redirect = True, .background_pixel = pixel(bg_color)};
	XChangeWindowAttributes(dpy, win->xwin, CWOverrideRedirect | CWBackPixel, &a);
	arrow = XCreateFontCursor(dpy, XC_left_ptr);
	XDefineCursor(dpy, win->xwin, arrow);
	XDefineCursor(dpy, DefaultRootWindow(dpy), arrow);   /* (the bare server's X otherwise, between screens) */
	win->on_close = stays;
	win->on_key = win_key;
	canvas = ui_add(win, UI_CUSTOM, 0, 0, scr_w, scr_h, "");
	canvas->draw = draw_canvas;
	canvas->event = canvas_event;
	pw = ui_add(win, UI_EDIT, 0, 0, 180, 21, "");
	pw->password = 1;
	pw->on_activate = submit;
	pw->on_escape = pw_escape;
	go = ui_add(win, UI_BUTTON, 0, 0, 28, 22, "");
	go->on_change = submit;
	go_face = face_over(go, "");
	shut = ui_add(win, UI_BUTTON, 0, 0, 100, 23, "");
	shut->on_change = shut_clicked;
	shut_face = face_over(shut, _("Shut Down..."));
	acc = ui_add(win, UI_BUTTON, 0, 0, 100, 23, "");
	acc->on_change = acc_clicked;
	acc_face = face_over(acc, _("Accessibility"));
	sess_combo = ui_add(win, UI_COMBO, 0, 0, 140, 21, "");
	sess_combo->on_change = session_changed;
	kb_combo = ui_add(win, UI_COMBO, 0, 0, 130, 21, "");
	kb_combo->on_change = layout_changed;

	nsessions = be_sessions(&sessions);
	const char **names = calloc((size_t)nsessions + 1, sizeof *names);
	for (int i = 0; names && i < nsessions; i++)
		names[i] = sessions[i].name;
	if (names)
		ui_set_items(sess_combo, names, nsessions);
	free(names);
	sess_combo->hidden = nsessions < 2;   /* (one: nothing to choose) */
	int cur = -1;
	nlayouts = strcmp(want_layouts, "none") ? be_layouts(dpy, want_layouts, &layouts, &cur) : 0;
	names = calloc((size_t)nlayouts + 1, sizeof *names);
	for (int i = 0; names && i < nlayouts; i++)
		names[i] = layouts[i].desc;
	if (names)
		ui_set_items(kb_combo, names, nlayouts);
	free(names);
	kb_combo->value = cur;
	kb_combo->hidden = nlayouts < 2;

	build_rows();
	snprintf(prompt, sizeof prompt, "%s", _("Type your password"));
	int xkb_op, xkb_err, maj = XkbMajorVersion, min = XkbMinorVersion;
	if (XkbQueryExtension(dpy, &xkb_op, &xkb_event, &xkb_err, &maj, &min)) {
		XkbSelectEventDetails(dpy, XkbUseCoreKbd, XkbStateNotify, XkbModifierLockMask, XkbModifierLockMask);
		XkbStateRec st;
		if (XkbGetState(dpy, XkbUseCoreKbd, &st) == Success)
			caps = (st.locked_mods & LockMask) != 0;
	} else
		xkb_event = -1;
	int rr_err;
	if (XRRQueryExtension(dpy, &rr_event, &rr_err))
		XRRSelectInput(dpy, DefaultRootWindow(dpy), RRScreenChangeNotifyMask);
	else
		rr_event = -1;
	ui_event_hook(hook);
	XSetWindowBackground(dpy, DefaultRootWindow(dpy), pixel(bg_color));
	XClearWindow(dpy, DefaultRootWindow(dpy));

	place();
	if (nrows)
		choose(first_choice());
	ui_show(win);
	XSetInputFocus(dpy, win->xwin, RevertToParent, CurrentTime);
	ui_run();

	stop_helpers();
	be_cancel();
	if (win && ui_display())
		ui_close(win);
	free_rows();
	free(sessions);
	free(layouts);
	free(bg_img.px);
	if (bg_pm)
		XFreePixmap(dpy, bg_pm);
	font_close(f_title);
	font_close(f_big);
	font_close(f_name);
	return 0;
}
