/* The Run dialog: type a program, folder or address and Deskpad opens it. A real window, managed
 * like any other (frame, taskbar button, focus), drawn by Deskpad. Up/Down go through the history. */
#define _GNU_SOURCE
#include "deskpad.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define W 347
#define H 136
#define FIELD_X 56
#define FIELD_Y 64
#define FIELD_W (W - FIELD_X - 12)
#define FIELD_H 21
#define BTN_Y (H - 35)
#define BTN_WID 75
#define BTN_HGT 23
#define MAX_HISTORY 20

enum { B_NONE, B_OK, B_CANCEL, B_BROWSE };

static Window win;
static Surface buf, field;
static char text[1024];
static int len, caret, all_selected, scroll;
static int pressed, pressed_inside;
static char *history[MAX_HISTORY];
static int nhistory, hpos = -1, history_loaded;

static int btn_x(int b)
{
	return W - 12 - (B_BROWSE - b + 1) * BTN_WID - (B_BROWSE - b) * 6;
}

static int btn_at(int x, int y)
{
	for (int b = B_OK; b <= B_BROWSE; b++)
		if (x >= btn_x(b) && x < btn_x(b) + BTN_WID && y >= BTN_Y && y < BTN_Y + BTN_HGT)
			return b;
	return B_NONE;
}

/* ~/.local/state/deskpad/run-history, newest first */
static void history_path(char *out, size_t n)
{
	const char *st = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	if (st && *st)
		snprintf(out, n, "%s/deskpad/run-history", st);
	else
		snprintf(out, n, "%s/.local/state/deskpad/run-history", home ? home : "/tmp");
}

static void history_load(void)
{
	history_loaded = 1;
	char p[1024];
	history_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f)
		return;
	char line[1024];
	while (nhistory < MAX_HISTORY && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (*line && (history[nhistory] = strdup(line)))
			nhistory++;
	}
	fclose(f);
}

static void history_add(const char *cmd)
{
	int at = -1;
	for (int i = 0; i < nhistory; i++)
		if (!strcmp(history[i], cmd))
			at = i;
	char *s = at >= 0 ? history[at] : strdup(cmd);
	if (!s)
		return;
	if (at < 0) {
		if (nhistory == MAX_HISTORY)
			free(history[--nhistory]);
		at = nhistory++;
	}
	memmove(history + 1, history, (size_t)at * sizeof *history);
	history[0] = s;
	char p[1024];
	history_path(p, sizeof p);
	config_save_lines(p, history, nhistory);
}

static void set_text(const char *s)
{
	snprintf(text, sizeof text, "%s", s);
	len = caret = (int)strlen(text);
	scroll = 0;
}

/* the 32px icon: a little program window with a go-arrow */
static void icon(Drawable d, int x, int y)
{
	fill(d, x + 2, y + 4, 28, 22, C_WINDOW);
	bevel(d, x + 2, y + 4, 28, 22, BEVEL_THIN_OUT);
	line(d, x + 2, y + 25, x + 29, y + 25, C_DKSHADOW);
	line(d, x + 29, y + 4, x + 29, y + 25, C_DKSHADOW);
	gradient(&buf, x + 3, y + 5, 26, 4, C_ACTIVE1, C_ACTIVE2, 0);
	fill(d, x + 9, y + 15, 10, 3, C_TEXT);   /* the arrow */
	for (int k = 0; k < 5; k++)
		line(d, x + 19 + k, y + 12 + k, x + 19 + k, y + 20 - k, C_TEXT);
}

/* draws `s` word-wrapped from (x, y); returns the y after the last line */
static int wrap(int x, int y, int maxw, const char *s)
{
	char ln[256];
	while (*s) {
		int take = 0, last_space = -1;
		while (s[take] && take < (int)sizeof ln - 1) {
			if (s[take] == ' ' || font_break_before(s, take))   /* (or between Chinese/Japanese characters) */
				last_space = take;
			if (font_width(font, s, take + 1) > maxw)
				break;
			take++;
		}
		if (s[take] && last_space > 0)
			take = last_space;
		snprintf(ln, sizeof ln, "%.*s", take, s);
		font_draw(font, &buf, x, y, C_TEXT, ln, -1);
		y += font_height(font) + 2;
		s += take;
		while (*s == ' ')
			s++;
	}
	return y;
}

/* where byte i of what's typed falls across the field (fw wide), from the text's start at *tx, which it scrolls so the
   caret stays in view: as far as the text before it is wide; for text typed right to left (Arabic, Hebrew), from its
   right end, which sits at the field's right while it fits (as the toolkit's edit boxes place it) */
static int vis(int i, int fw, int *tx)
{
	int rtl = font_text_rtl(text, len), w = rtl ? font_width(font, text, len) : 0;
	int x = font_width(font, text, i), c = font_width(font, text, caret), v = rtl ? w - x : x, vc = rtl ? w - c : c;
	if (rtl && w <= fw - 4) {
		scroll = 0;
		*tx = fw - 2 - w;
		return v;
	}
	if (vc - scroll > fw - 3)   /* keep the caret in view */
		scroll = vc - (fw - 3);
	if (vc < scroll)
		scroll = vc;
	*tx = 2 - scroll;
	return v;
}

static void draw_field(void)
{
	int fw = FIELD_W - 4, fh = FIELD_H - 4, tx;
	surface_ensure(&field, fw, fh);
	field.mirror = 0;   /* (drawn the right way round; flipped into the mirrored dialog below, so it comes out so) */
	fill(field.pm, 0, 0, fw, fh, C_WINDOW);
	int cx = vis(caret, fw, &tx);
	int base = (fh - font_height(font)) / 2 + font_ascent(font);
	if (all_selected && len) {
		int tw = font_width(font, text, len);
		fill(field.pm, tx, 1, tw, fh - 2, C_SELECT);
		font_draw(font, &field, tx, base, C_SELTEXT, text, len);
	} else {
		font_draw(font, &field, tx, base, C_TEXT, text, len);
		fill(field.pm, tx + cx, 1, 1, fh - 2, C_TEXT);   /* the caret */
	}
	if (buf.mirror)
		draw_flipped(&buf, field.pic, dpX(FIELD_X + 2), dpY(FIELD_Y + 2), dpx(fw), dpx(fh));
	else
		dcopy(field.pm, buf.pm, draw_gc(), 0, 0, fw, fh, FIELD_X + 2, FIELD_Y + 2);
}

static void button(int b, const char *label, int is_default, int disabled)
{
	int x = btn_x(b), y = BTN_Y;
	int down = pressed == b && pressed_inside;
	fill(buf.pm, x, y, BTN_WID, BTN_HGT, C_FACE);
	if (is_default) {   /* the default button's black outline */
		fill(buf.pm, x, y, BTN_WID, 1, C_TEXT);
		fill(buf.pm, x, y + BTN_HGT - 1, BTN_WID, 1, C_TEXT);
		fill(buf.pm, x, y, 1, BTN_HGT, C_TEXT);
		fill(buf.pm, x + BTN_WID - 1, y, 1, BTN_HGT, C_TEXT);
		if (down)
			bevel(buf.pm, x + 1, y + 1, BTN_WID - 2, BTN_HGT - 2, BEVEL_THIN_IN);
		else
			bevel(buf.pm, x + 1, y + 1, BTN_WID - 2, BTN_HGT - 2, BEVEL_RAISED);
	} else
		bevel(buf.pm, x, y, BTN_WID, BTN_HGT, down ? BEVEL_PRESSED : BEVEL_RAISED);
	int tw = font_width(font, label, -1);
	int tx = x + (BTN_WID - tw) / 2 + down, ty = y + (BTN_HGT - font_height(font)) / 2 + font_ascent(font) + down;
	if (disabled) {
		font_draw(font, &buf, tx + 1, ty + 1, C_HILIGHT, label, -1);
		font_draw(font, &buf, tx, ty, C_GRAYTEXT, label, -1);
	} else
		font_draw(font, &buf, tx, ty, C_TEXT, label, -1);
}

static void draw(void)
{
	if (!win)
		return;
	draw_at(0, 0, wm_pct);   /* (logical pixels: the text size's) */
	surface_ensure(&buf, W, H);
	buf.mirror = wm_rtl;   /* (right to left: mirrored, as Arabic Windows' dialogs are) */
	fill(buf.pm, 0, 0, W, H, C_FACE);
	icon(buf.pm, 12, 14);
	wrap(FIELD_X, 26, W - FIELD_X - 12,
	     _("Type the name of a program, folder, document, or Internet address, and Deskpad will open it for you."));
	font_draw(font, &buf, 12, FIELD_Y + (FIELD_H - font_height(font)) / 2 + font_ascent(font), C_TEXT, _("Open:"), -1);
	bevel(buf.pm, FIELD_X, FIELD_Y, FIELD_W, FIELD_H, BEVEL_SUNKEN);
	draw_field();
	button(B_OK, _("OK"), 1, 0);
	button(B_CANCEL, _("Cancel"), 0, 0);
	button(B_BROWSE, _("Browse..."), 0, 0);
	draw_at_end();
	wm_present(&buf, win, wm_px(W), wm_px(H));
}

static int browse_fd = -1;
static char browse_buf[1024];
static size_t browse_len;

static void browse_stop(void)
{
	if (browse_fd >= 0) {
		close(browse_fd);
		browse_fd = -1;
	}
	browse_len = 0;
}

static void start_browse(void)
{
	if (browse_fd >= 0)
		return;
	int p[2];
	if (pipe2(p, O_CLOEXEC) != 0)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		close(p[0]);
		if (dpy)
			close(ConnectionNumber(dpy));
		dup2(p[1], 1);
		if (p[1] > 2)
			close(p[1]);
		setsid();
		signal(SIGCHLD, SIG_DFL);
		execlp("deskpad-explorer", "deskpad-explorer", "--pick-file", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return;
	}
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	browse_fd = p[0];
	browse_len = 0;
}

int run_fd(void)
{
	return browse_fd;
}

void run_read(void)
{
	if (browse_fd < 0)
		return;
	ssize_t r;
	while ((r = read(browse_fd, browse_buf + browse_len, sizeof browse_buf - 1 - browse_len)) > 0)
		browse_len += (size_t)r;
	if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
		browse_buf[browse_len] = 0;
		browse_buf[strcspn(browse_buf, "\r\n")] = 0;
		browse_stop();
		if (*browse_buf && win) {
			set_text(browse_buf);
			all_selected = 0;
			draw();
			Client *c = find_client(win);
			if (c)
				client_activate(c);
		}
	}
}

static void run_close(void)
{
	if (!win)
		return;
	browse_stop();
	Window w = win;
	win = None;
	pressed = B_NONE;
	surface_free(&buf);
	surface_free(&field);
	XDestroyWindow(dpy, w);   /* (Deskpad lets go of it on the DestroyNotify, like any window) */
}

static void quote(char *out, size_t n, const char *s)   /* single-quoted for sh */
{
	size_t o = 0;
	out[o++] = '\'';
	for (; *s && o + 6 < n; s++) {
		if (*s == '\'') {
			memcpy(out + o, "'\\''", 4);
			o += 4;
		} else
			out[o++] = *s;
	}
	out[o++] = '\'';
	out[o] = 0;
}

static void expand_home(char *out, size_t n, const char *s)   /* a leading ~ */
{
	const char *home = getenv("HOME");
	if (s[0] == '~' && (s[1] == '/' || !s[1]))
		snprintf(out, n, "%s%s", home ? home : "", s + 1);
	else
		snprintf(out, n, "%s", s);
}

/* what was typed, opened: an address, folder or document with xdg-open, a program with sh (admin: via pkexec) */
static int launch(const char *s, int admin)
{
	while (*s == ' ')
		s++;
	if (!*s)
		return 0;
	char cmd[4608], first[1024], path[1024], whole[1024], q[2100];
	snprintf(first, sizeof first, "%.*s", (int)strcspn(s, " \t"), s);
	expand_home(path, sizeof path, first);
	expand_home(whole, sizeof whole, s);
	struct stat st;
	if (strstr(first, "://") || !strncmp(first, "mailto:", 7)) {
		quote(q, sizeof q, s);
		snprintf(cmd, sizeof cmd, "exec xdg-open %s", q);
	} else if (strchr(whole, '/') && stat(whole, &st) == 0) {
		/* the whole line is a path (spaces and all): a folder or document opens, a program runs */
		quote(q, sizeof q, whole);
		if (S_ISDIR(st.st_mode))   /* (Deskpad's explorer, when it's installed) */
			snprintf(cmd, sizeof cmd, "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer %s; "
			                          "else exec xdg-open %s; fi", q, q);
		else
			snprintf(cmd, sizeof cmd, "exec %s%s", access(whole, X_OK) != 0 ? "xdg-open " : "", q);
	} else if (strchr(path, '/') ? access(path, X_OK) == 0 : in_path(path)) {
		snprintf(cmd, sizeof cmd, "%s", s);   /* a program and its arguments, as typed */
	} else
		return 0;   /* nothing by that name */
	if (admin) {
		char qc[9216], qd[512] = "", qx[2100] = "", ecmd[12288];
		quote(qc, sizeof qc, cmd);
		const char *disp = getenv("DISPLAY"), *xauth = getenv("XAUTHORITY");
		size_t o = (size_t)snprintf(ecmd, sizeof ecmd, "exec pkexec env");
		if (disp && *disp) {
			quote(qd, sizeof qd, disp);
			o += (size_t)snprintf(ecmd + o, o < sizeof ecmd ? sizeof ecmd - o : 0, " DISPLAY=%s", qd);
		}
		if (xauth && *xauth) {
			quote(qx, sizeof qx, xauth);
			o += (size_t)snprintf(ecmd + o, o < sizeof ecmd ? sizeof ecmd - o : 0, " XAUTHORITY=%s", qx);
		}
		snprintf(ecmd + o, o < sizeof ecmd ? sizeof ecmd - o : 0, " /bin/sh -c %s", qc);
		spawn(ecmd);
		return 1;
	}
	spawn(cmd);
	return 1;
}

static void ok(int admin)
{
	if (launch(text, admin)) {
		history_add(text);
		run_close();
	} else {   /* (Windows says it can't find it: a beep, and the text selected to type over) */
		XBell(dpy, 0);
		all_selected = 1;
		draw();
	}
}

void run_open(void)
{
	if (win) {
		client_activate(find_client(win));
		return;
	}
	if (!history_loaded)
		history_load();
	set_text(nhistory ? history[0] : "");
	all_selected = 1;   /* (the last command, selected: Enter runs it again, typing replaces it) */
	hpos = nhistory ? 0 : -1;
	/* bottom left, just above Start, as in Windows (right to left, bottom right, where Start is) */
	int x = wm_rtl ? sw - BORDER - 4 - wm_px(W) : BORDER + 4, y = sh - TASKBAR_H - 4 - BORDER - wm_px(H);
	win = XCreateSimpleWindow(dpy, root, x, y, (unsigned)wm_px(W), (unsigned)wm_px(H), 0, 0, pixel(C_FACE));
	const char *title = _("Run");
	XStoreName(dpy, win, title);
	XChangeProperty(dpy, win, atoms[NET_WM_NAME], atoms[UTF8_STRING], 8, PropModeReplace, (const unsigned char *)title,
	                (int)strlen(title));
	XClassHint ch = {"deskpad-run", "Deskpad"};
	XSetClassHint(dpy, win, &ch);
	Atom del = atoms[WM_DELETE_WINDOW];
	XSetWMProtocols(dpy, win, &del, 1);
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {
		hints->flags = PPosition | USPosition | PMinSize | PMaxSize;
		hints->x = x, hints->y = y;
		hints->min_width = hints->max_width = wm_px(W);
		hints->min_height = hints->max_height = wm_px(H);
		XSetWMNormalHints(dpy, win, hints);
		XFree(hints);
	}
	Atom dialog = atoms[NET_WM_WINDOW_TYPE_DIALOG];
	XChangeProperty(dpy, win, atoms[NET_WM_WINDOW_TYPE], XA_ATOM, 32, PropModeReplace, (unsigned char *)&dialog, 1);
	XWindowAttributes wa;
	XGetWindowAttributes(dpy, win, &wa);
	/* our own window's map isn't redirected to us: take it on directly */
	if (!manage(win, &wa)) {
		XDestroyWindow(dpy, win);
		win = None;
		return;
	}
	/* (manage set the mask it needs on the window; add ours to it) */
	XSelectInput(dpy, win, PropertyChangeMask | FocusChangeMask | ExposureMask | KeyPressMask | ButtonPressMask |
	                           ButtonReleaseMask | PointerMotionMask);
	draw();
}

static void utf8_append(char *out, int *n, unsigned cp)
{
	if (cp < 0x80)
		out[(*n)++] = (char)cp;
	else {   /* XLookupString gives Latin-1: two bytes each in UTF-8 */
		out[(*n)++] = (char)(0xc0 | (cp >> 6));
		out[(*n)++] = (char)(0x80 | (cp & 0x3f));
	}
}

static void insert(const char *s, int n)
{
	if (all_selected) {
		len = caret = 0;
		text[0] = 0;
		all_selected = 0;
	}
	if (len + n >= (int)sizeof text)
		return;
	memmove(text + caret + n, text + caret, (size_t)(len - caret + 1));
	memcpy(text + caret, s, (size_t)n);
	len += n;
	caret += n;
}

static int prev_char(int i)
{
	while (i > 0 && ((unsigned char)text[--i] & 0xc0) == 0x80)
		;
	return i;
}

static int next_char(int i)
{
	if (i < len)
		i++;
	while (i < len && ((unsigned char)text[i] & 0xc0) == 0x80)
		i++;
	return i;
}

static void key(XKeyEvent *e)
{
	char chars[16];
	KeySym sym;
	int n = XLookupString(e, chars, sizeof chars, &sym, NULL);
	int ctrl = e->state & ControlMask, shift = e->state & ShiftMask;
	if (sym == XK_Return || sym == XK_KP_Enter) {
		ok(ctrl && shift);
		return;
	}
	if (sym == XK_Escape) {
		run_close();
		return;
	}
	if (ctrl && (sym == XK_a || sym == XK_A))
		all_selected = 1;
	else if (sym == XK_BackSpace || sym == XK_Delete || sym == XK_KP_Delete) {
		if (all_selected) {
			insert("", 0);
		} else if (sym == XK_BackSpace && caret > 0) {
			int p = prev_char(caret);
			memmove(text + p, text + caret, (size_t)(len - caret + 1));
			len -= caret - p;
			caret = p;
		} else if (sym != XK_BackSpace && caret < len) {
			int nx = next_char(caret);
			memmove(text + caret, text + nx, (size_t)(len - nx + 1));
			len -= nx - caret;
		}
	} else if (sym == XK_Left || sym == XK_KP_Left) {
		caret = all_selected ? 0 : prev_char(caret);
		all_selected = 0;
	} else if (sym == XK_Right || sym == XK_KP_Right) {
		caret = all_selected ? len : next_char(caret);
		all_selected = 0;
	} else if (sym == XK_Home || sym == XK_KP_Home) {
		caret = 0;
		all_selected = 0;
	} else if (sym == XK_End || sym == XK_KP_End) {
		caret = len;
		all_selected = 0;
	} else if (sym == XK_Up || sym == XK_Down) {   /* through the history */
		if (!nhistory)
			return;
		hpos += sym == XK_Up ? 1 : -1;
		if (hpos >= nhistory)
			hpos = nhistory - 1;
		if (hpos < 0)
			hpos = 0;
		set_text(history[hpos]);
		all_selected = 1;
	} else if (n > 0 && !ctrl) {
		char u[64];
		int un = 0;
		for (int i = 0; i < n && un < (int)sizeof u - 2; i++)
			if ((unsigned char)chars[i] >= 0x20 && (unsigned char)chars[i] != 0x7f)
				utf8_append(u, &un, (unsigned char)chars[i]);
		if (!un)
			return;
		insert(u, un);
	} else
		return;
	draw();
}

/* the byte offset nearest a click in the field */
static int offset_at(int x)
{
	int fw = FIELD_W - 4, tx;
	if (wm_rtl || font_text_rtl(text, len)) {   /* (the field's drawn the right way round in a mirrored dialog, its
		                                          text maybe from the right: the place nearest, whichever way) */
		int fx = x - (FIELD_X + 2), best = 0, bd = 1 << 30;
		if (wm_rtl)
			fx = fw - 1 - fx;
		for (int i = 0;;) {
			int v = vis(i, fw, &tx), d = abs(tx + v - fx);
			if (d < bd)
				bd = d, best = i;
			if (i >= len)
				break;
			i = next_char(i);
		}
		return best;
	}
	int target = x - FIELD_X - 4 + scroll, best = 0, i = 0;
	while (i < len) {
		int nx = next_char(i);
		int mid = (font_width(font, text, i) + font_width(font, text, nx)) / 2;
		if (target < mid)
			break;
		best = i = nx;
	}
	return best;
}

int run_handle(XEvent *e)
{
	if (!win)
		return 0;
	switch (e->type) {
	case Expose:
		if (e->xexpose.window != win)
			return 0;
		if (!e->xexpose.count)
			draw();
		return 1;
	case KeyPress:
		if (e->xkey.window != win)
			return 0;
		key(&e->xkey);
		return 1;
	case ButtonPress: {
		if (e->xbutton.window != win || active != find_client(win))
			return 0;   /* the first click on it while it's in the background only brings it forward */
		if (e->xbutton.button != Button1)
			return 1;
		int x = wm_lx(wm_flip(e->xbutton.x, wm_px(W))), y = wm_lx(e->xbutton.y);   /* (logical, as it's drawn) */
		pressed = btn_at(x, y);
		pressed_inside = pressed != B_NONE;
		if (x >= FIELD_X && x < FIELD_X + FIELD_W && y >= FIELD_Y && y < FIELD_Y + FIELD_H) {
			caret = offset_at(x);
			all_selected = 0;
		}
		draw();
		return 1;
	}
	case MotionNotify:
		if (e->xmotion.window != win)
			return 0;
		if (pressed) {
			int in = btn_at(wm_lx(wm_flip(e->xmotion.x, wm_px(W))), wm_lx(e->xmotion.y)) == pressed;
			if (in != pressed_inside) {
				pressed_inside = in;
				draw();
			}
		}
		return 1;
	case ButtonRelease:
		if (e->xbutton.window != win)
			return 0;
		if (pressed) {
			int b = pressed, go = pressed_inside;
			pressed = B_NONE;
			draw();
			if (go && b == B_OK)
				ok((e->xbutton.state & ControlMask) && (e->xbutton.state & ShiftMask));
			else if (go && b == B_CANCEL)
				run_close();
			else if (go && b == B_BROWSE)
				start_browse();
		}
		return 1;
	case ClientMessage:
		if (e->xclient.window != win || e->xclient.message_type != atoms[WM_PROTOCOLS] ||
		    (Atom)e->xclient.data.l[0] != atoms[WM_DELETE_WINDOW])
			return 0;
		run_close();   /* its close button or Alt+F4 */
		return 1;
	case DestroyNotify:   /* (gone some other way: forget it; Deskpad still sees the event) */
		if (e->xdestroywindow.window == win) {
			browse_stop();
			pressed = B_NONE;
			win = None;
			surface_free(&buf);
			surface_free(&field);
		}
		return 0;
	}
	return 0;
}
