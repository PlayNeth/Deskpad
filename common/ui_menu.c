/* The toolkit's popup menus: a menu and the submenu open beside it, drawn, moved through and chosen from. */
#include "monitors.h"
#include "ui_internal.h"

#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "i18n.h"
#include "util.h"

/* Help Topics: every program's Help menu has it first, put there here (a menu bar's menu named "Help" gets it by
 * itself), and under it Keyboard Shortcuts, where Help has a page of the program's. They open Deskpad's Help at the
 * topic about the program and at that page, which are found by the program's name. */
enum { HELP_TOPICS_ID = 0x7e1f0000, HELP_KEYS_ID };

static const struct { const char *prog, *topic, *keys; } help_about[] = {
	{"deskpad-explorer", "explorer", NULL},       {"deskpad-taskmgr", "task-manager", NULL},
	{"deskpad-archive", "archives", NULL},        {"deskpad-screenrec", "screen-recorder", NULL},
	{"deskpad-cmd", "command-prompt", NULL},      {"deskpad-fonts", "fonts", NULL},
	{"deskpad-control", "control-panel", NULL},   {"deskpad-programs", "install-programs", NULL},
	{"deskpad-disks", "admin-tools", NULL},       {"deskpad-devices", "admin-tools", NULL},
	{"deskpad-services", "admin-tools", NULL},    {"deskpad-events", "admin-tools", NULL},
	{"deskpad-sysinfo", "admin-tools", NULL},     {"deskpad-defrag", "admin-tools", NULL},
	{"deskpad-cleanup", "admin-tools", NULL},     {"deskpad-screenshot", "screenshots", NULL},
	{"deskpad-clipboard", "clipboard", NULL},     {"deskpad-paint", "programs", "paint-keys"},
	{"deskpad-moviemaker", "movie-maker", "movie-maker-keys"}};

static const char *help_topic(int keys)
{
	for (size_t i = 0; i < sizeof help_about / sizeof *help_about; i++)
		if (!strcmp(ui_class(), help_about[i].prog))
			return keys ? help_about[i].keys : help_about[i].topic;
	return keys ? NULL : "programs";
}

void ui_help(const char *topic)
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			unsetenv("DESKPAD_UNSCALED");   /* (a program that isn't scaled says so for itself: Help is) */
			execlp("deskpad-help", "deskpad-help", topic, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

#define MENU_ROW menu_row()   /* (as tall as the menus' font asks: 19 for Tahoma 8) */
#define MENU_SEP 9

static int menu_row(void)
{
	int h = font_height(ui_menu_plain) + 6;
	return h < 19 ? 19 : h;
}

struct UiPmenu ui_pmenu = {.sub_of = -1};

void ui_drawn_under_menus(UiWindow *uw, Drawable src, int sx, int sy, int w, int h, int x, int y)
{
	if (!uw || (!ui_pmenu.m[0].win && !ui_pmenu.m[1].win))
		return;
	int rx, ry;
	Window child;
	if (!XTranslateCoordinates(ui_dpy, uw->xwin, DefaultRootWindow(ui_dpy), dpx(x), dpx(y), &rx, &ry, &child))
		return;
	for (int i = 0; i < 2; i++)   /* (the effects work in the screen's pixels) */
		if (ui_pmenu.m[i].win)
			fx_under_changed(&ui_pmenu.m[i].fx, src, dpx(sx), dpx(sy), dpw(sx, w), dpw(sy, h), rx, ry);
}

int ui_menus_over(int begin)
{
	if (!begin)
		fx_own_end(ui_dpy);
	return begin && (ui_pmenu.m[0].win || ui_pmenu.m[1].win) && fx_own_begin(ui_dpy);
}

static int pmenu_row_y(const Menu *m, int i)
{
	int y = 3;
	for (int k = 0; k < i; k++)
		y += m->items[k].separator ? MENU_SEP : MENU_ROW;
	return y;
}

static int pmenu_at(const Menu *m, int x, int y)
{
	if (x < 0 || x >= m->w)
		return -1;
	for (int i = 0; i < m->n; i++) {
		int ry = pmenu_row_y(m, i), rh = m->items[i].separator ? MENU_SEP : MENU_ROW;
		if (y >= ry && y < ry + rh)
			return m->items[i].separator || m->items[i].disabled ? -1 : i;
	}
	return -1;
}

static void menu_draw(Menu *m);

static void menu_fx_tick(void *arg)   /* (a frame of its fade) */
{
	Menu *m = arg;
	if (m->win && fx_animating(&m->fx)) {
		Surface *show = ui_rtl ? &m->phys : &m->buf;
		int t = fx_present(&m->fx, m->win, show->pic, draw_gc(), show->pm);
		if (t >= 0)
			ui_timer(t, menu_fx_tick, m);
	}
}

void ui_pmenu_fx_flush(void *arg)   /* (live shadow updates for open popup menus) */
{
	(void)arg;
	ui_timer_cancel(ui_pmenu_fx_flush, NULL);
	int t = fx_tick();
	if (t >= 0)
		ui_timer(t, ui_pmenu_fx_flush, NULL);
}

static void menu_draw(Menu *m)
{
	surface_ensure(&m->buf, m->w, m->h);
	m->buf.mirror = ui_rtl;   /* (right to left: drawn as usual, its text flipped, the whole flipped to the screen) */
	Pixmap pm = m->buf.pm;
	fill(pm, 0, 0, m->w, m->h, C_FACE);
	bevel(pm, 0, 0, m->w, m->h, BEVEL_WINDOW);
	for (int i = 0; i < m->n; i++) {
		const UiMenuItem *it = &m->items[i];
		int y = pmenu_row_y(m, i);
		if (it->separator) {
			line(pm, 3, y + 3, m->w - 4, y + 3, C_SHADOW);
			line(pm, 3, y + 4, m->w - 4, y + 4, C_HILIGHT);
			continue;
		}
		int hot = i == m->hover && !it->disabled;
		if (hot)
			fill(pm, 3, y, m->w - 6, MENU_ROW, C_SELECT);
		RGB c = hot ? C_SELTEXT : C_TEXT;
		if (it->checked) {   /* a check mark, or a dot for one-of-several */
			if (it->radio) {
				XSetForeground(ui_dpy, draw_gc(), pixel(it->disabled ? C_GRAYTEXT : c));
				darc(pm, draw_gc(), 8, y + MENU_ROW / 2 - 3, 6, 6, 0, 360 * 64, 1);
			} else
				ui_check_mark(pm, 7, y + MENU_ROW / 2 - 3, it->disabled ? C_GRAYTEXT : c);
		}
		if (it->sub)   /* the arrow: there's a menu beside it */
			for (int k = 0; k < 4; k++)
				line(pm, m->w - 13 + k, y + MENU_ROW / 2 - 3 + k, m->w - 13 + k, y + MENU_ROW / 2 + 3 - k,
				     it->disabled ? C_GRAYTEXT : c);
		BFont *f = it->bold ? ui_menu_bold : ui_menu_plain;
		int base = y + (MENU_ROW - font_height(f)) / 2 + font_ascent(f);
		const char *tab = strchr(m->labels[i], '\t');
		int len = tab ? (int)(tab - m->labels[i]) : -1;
		for (int part = 0; part < (tab ? 2 : 1); part++) {   /* (the label, then its shortcut in their column) */
			const char *t = part ? tab + 1 : m->labels[i];
			int tx = part ? m->acc_x : 20, tl = part ? -1 : len;
			if (it->disabled) {
				font_draw(f, &m->buf, tx + 1, base + 1, C_HILIGHT, t, tl);
				font_draw(f, &m->buf, tx, base, C_GRAYTEXT, t, tl);
			} else
				font_draw(f, &m->buf, tx, base, c, t, tl);
			int ka = m->key_at[i] - 1;
			if (!part && !it->disabled && m->cues && ka >= 0 && (tl < 0 || ka < tl))
				font_underline(f, &m->buf, tx, base, c, t, tl, ka);
		}
	}
	ui_timer_cancel(menu_fx_tick, m);
	Surface *show = &m->buf;
	if (ui_rtl) {   /* (flipped into a second picture, the one shown) */
		surface_ensure(&m->phys, m->w, m->h);
		draw_flipped(&m->phys, m->buf.pic, 0, 0, dpx(m->w), dpx(m->h));   /* (the menu's opaque: all of it replaced) */
		show = &m->phys;
	}
	int t = fx_present(&m->fx, m->win, show->pic, draw_gc(), show->pm);
	if (t >= 0)
		ui_timer(t, menu_fx_tick, m);
}

static void menu_free(Menu *m)
{
	ui_timer_cancel(menu_fx_tick, m);
	ui_uncovering(1);
	fx_close(&m->fx);
	if (m->win)
		XDestroyWindow(ui_dpy, m->win);
	ui_uncovering(0);
	m->win = None;
	if (!ui_pmenu.m[0].win && !ui_pmenu.m[1].win)
		ui_timer_cancel(ui_pmenu_fx_flush, NULL);
	surface_free(&m->buf);
	surface_free(&m->phys);
	for (int i = 0; i < m->n; i++) {
		free(m->labels[i]);
		if (m->subs[i]) {
			for (int k = 0; k < m->items[i].nsub; k++)
				free((char *)m->subs[i][k].label);
			free(m->subs[i]);
			m->subs[i] = NULL;
		}
	}
	m->n = 0;
}

/* a menu's window at (x, y) on the screen (kept on its monitor: flipped to the other side when it would go off) */
static void menu_place(Menu *m, const UiMenuItem *items, int n, int x, int y, int flip_x)
{
	if (n > MENU_MAX)
		n = MENU_MAX;
	int w = 100, h = 6, left_w = 0, acc_w = 0;
	for (int i = 0; i < n; i++) {
		m->items[i] = items[i];
		m->labels[i] = strdup(items[i].label ? items[i].label : "");
		m->items[i].label = m->labels[i];
		m->subs[i] = NULL;
		int ns = items[i].sub && items[i].nsub > 0 ? (items[i].nsub < MENU_MAX ? items[i].nsub : MENU_MAX) : 0;
		if (ns && (m->subs[i] = calloc((size_t)ns, sizeof *m->subs[i])))
			for (int k = 0; k < ns; k++) {
				m->subs[i][k] = items[i].sub[k];
				m->subs[i][k].sub = NULL;   /* (one level deep) */
				m->subs[i][k].label = strdup(items[i].sub[k].label ? items[i].sub[k].label : "");
			}
		m->items[i].sub = m->subs[i];
		m->items[i].nsub = m->subs[i] ? ns : 0;
		if (!items[i].separator) {
			BFont *f = items[i].bold ? ui_menu_bold : ui_menu_plain;
			const char *tab = strchr(m->labels[i], '\t');
			int lw = font_width(f, m->labels[i], tab ? (int)(tab - m->labels[i]) : -1);
			if (lw > left_w)
				left_w = lw;
			if (tab && font_width(f, tab + 1, -1) > acc_w)
				acc_w = font_width(f, tab + 1, -1);
			int tw = lw + 44 + (items[i].sub ? 12 : 0);
			if (tw > w)
				w = tw;
		}
		h += items[i].separator ? MENU_SEP : MENU_ROW;
	}
	const char *texts[MENU_MAX] = {0};   /* (the access keys: among the labels, without their shortcuts) */
	int lens[MENU_MAX] = {0};
	for (int i = 0; i < n; i++) {
		const char *tab = strchr(m->labels[i], '\t');
		texts[i] = items[i].separator ? NULL : m->labels[i];
		lens[i] = tab ? (int)(tab - m->labels[i]) : (int)strlen(m->labels[i]);
	}
	ui_keys_assign(texts, lens, n, m->key_at);
	if (acc_w && left_w + 44 + 24 + acc_w > w)   /* (shortcuts: a column of their own, a gap from the labels) */
		w = left_w + 44 + 24 + acc_w;
	m->acc_x = 20 + left_w + 24;
	m->n = n;
	m->hover = -1;
	m->w = w;
	m->h = h;
	MonRect mon = mon_at(ui_dpy, dpx(ui_rtl ? x - 1 : x), dpx(y));   /* (all of it on the monitor it's opened on) */
	int left = dlx(mon.x), top = dlx(mon.y), sw = dlw(mon.x + mon.w), sh = dlw(mon.y + mon.h);
	if (ui_rtl) {   /* (right to left: x is where its right edge goes; it opens leftwards, else rightwards from flip_x) */
		m->x = x - w;
		if (m->x < left)
			m->x = flip_x ? flip_x : x;
	} else
		m->x = x + w > sw ? (flip_x ? flip_x : x) - w : x;
	m->y = y + h > sh ? (flip_x ? sh - h : y - h) : y;
	if (m->x < left)
		m->x = left;
	if (m->y < top)
		m->y = top;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	a.event_mask = ExposureMask;
	m->win = XCreateWindow(ui_dpy, RootWindow(ui_dpy, ui_scr), dpx(m->x), dpx(m->y), (unsigned)dpx(w), (unsigned)dpx(h), 0,
	                       CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWSaveUnder | CWEventMask, &a);
	fx_open(&m->fx, ui_dpy, m->win, dpx(m->x), dpx(m->y), dpx(w), dpx(h), 0);   /* (the screen under it, before it's there) */
	XMapRaised(ui_dpy, m->win);
	menu_draw(m);
}

void ui_pmenu_draw(Window w)   /* (an Expose) */
{
	for (int k = 0; k < 2; k++)
		if (ui_pmenu.m[k].win && ui_pmenu.m[k].win == w)
			menu_draw(&ui_pmenu.m[k]);
}

static void sub_close(void)
{
	if (!ui_pmenu.m[1].win)
		return;
	menu_free(&ui_pmenu.m[1]);
	ui_pmenu.sub_of = -1;
}

/* item i of the menu opens its submenu, beside it */
static void sub_open(int i)
{
	Menu *m = &ui_pmenu.m[0];
	if (ui_pmenu.sub_of == i)
		return;
	sub_close();
	const UiMenuItem *it = &m->items[i];
	if (!it->sub || it->disabled || it->nsub <= 0)
		return;
	ui_pmenu.m[1].cues = m->cues;
	if (ui_rtl)   /* (to its left) */
		menu_place(&ui_pmenu.m[1], it->sub, it->nsub, m->x + 3, m->y + pmenu_row_y(m, i) - 3, m->x + m->w - 3);
	else
		menu_place(&ui_pmenu.m[1], it->sub, it->nsub, m->x + m->w - 3, m->y + pmenu_row_y(m, i) - 3, m->x + 3);
	ui_pmenu.sub_of = i;
}

void ui_pmenu_close(void)
{
	if (!ui_pmenu.m[0].win)
		return;
	XUngrabPointer(ui_dpy, CurrentTime);
	XUngrabKeyboard(ui_dpy, CurrentTime);
	sub_close();
	menu_free(&ui_pmenu.m[0]);
	if (ui_pmenu.bar) {   /* (its menu bar item stops looking pressed) */
		ui_pmenu.bar->anchor = -1;
		if (ui_window_alive(ui_pmenu.owner))
			ui_refresh(ui_pmenu.owner);
		ui_pmenu.bar = NULL;
	}
}

static void pmenu_choose(Menu *m, int i)
{
	if (m == &ui_pmenu.m[0] && m->items[i].sub) {   /* (a submenu's item: opens it, chooses nothing) */
		sub_open(i);
		return;
	}
	UiWindow *uw = ui_pmenu.owner;
	void (*cb)(UiWindow *, int) = ui_pmenu.cb;
	int id = m->items[i].id;
	ui_pmenu_close();
	if (id == HELP_TOPICS_ID || id == HELP_KEYS_ID)
		ui_help(help_topic(id == HELP_KEYS_ID));
	else if (cb && ui_window_alive(uw)) {
		cb(uw, id);
		if (ui_window_alive(uw))
			ui_refresh(uw);
	}
}

static int menu_inside(const Menu *m, int rx, int ry)
{
	return m->win && rx >= m->x && ry >= m->y && rx < m->x + m->w && ry < m->y + m->h;
}

static void first_lit(Menu *m)
{
	for (int k = 0; k < m->n; k++)
		if (!m->items[k].separator && !m->items[k].disabled) {
			m->hover = k;
			break;
		}
	menu_draw(m);
}

/* a letter typed in a menu: the item it's the access key of chosen, as Windows has it (no Alt needed); 1 if one was */
static int menu_letter(Menu *m, XKeyEvent *e)
{
	char latin[16], chars[32];
	int ln = XLookupString(e, latin, sizeof latin, NULL, NULL), n = 0;
	for (int i = 0; i < ln && n < 24; i++)
		n += utf8_put((unsigned char)latin[i], chars + n);
	unsigned want[UI_KEYS_CHARS];
	int nw = ui_keys_event_chars(e, chars, n, want);
	for (int w = 0; w < nw; w++)
		for (int i = 0; i < m->n; i++) {
			const UiMenuItem *it = &m->items[i];
			if (it->separator || it->disabled || !m->key_at[i] || ui_keys_char(m->labels[i], m->key_at[i]) != want[w])
				continue;
			m->hover = i;
			if (m == &ui_pmenu.m[0] && it->sub) {   /* (its submenu, its first item lit) */
				menu_draw(m);
				sub_open(i);
				if (ui_pmenu.m[1].win)
					first_lit(&ui_pmenu.m[1]);
			} else
				pmenu_choose(m, i);
			return 1;
		}
	return 0;
}

void ui_pmenu_event(XEvent *e)
{
	Menu *top = &ui_pmenu.m[0], *sub = &ui_pmenu.m[1];
	if (e->type == KeyPress) {
		KeySym sym = ui_key_sym(&e->xkey);
		if (ui_rtl && (sym == XK_Left || sym == XK_Right))   /* (the submenus open leftwards) */
			sym = sym == XK_Left ? XK_Right : XK_Left;
		Menu *m = sub->win ? sub : top;
		if (sym == XK_Escape || (sym == XK_Left && m == sub)) {
			if (m == sub) {   /* (back to the menu it came from) */
				sub_close();
				menu_draw(top);
			} else
				ui_pmenu_close();
		} else if ((sym == XK_Return || sym == XK_KP_Enter || (sym == XK_Right && m == top)) && m->hover >= 0) {
			if (m == top && top->items[m->hover].sub) {
				sub_open(m->hover);
				if (sub->win)
					first_lit(sub);
			} else if (sym != XK_Right)
				pmenu_choose(m, m->hover);
		} else if (sym == XK_Up || sym == XK_Down) {
			int d = sym == XK_Up ? -1 : 1, h = m->hover < 0 && d < 0 ? 0 : m->hover;   /* (from none: up is to the last) */
			for (int k = 0; k < m->n; k++) {
				h = (h + d + m->n) % m->n;
				if (!m->items[h].separator && !m->items[h].disabled) {
					m->hover = h;
					break;
				}
			}
			menu_draw(m);
		} else if (sym == XK_Alt_L || sym == XK_Alt_R || sym == XK_Meta_L || sym == XK_Meta_R) {
			for (int k = 0; k < 2; k++)   /* (their access keys' lines shown) */
				if (ui_pmenu.m[k].win && !ui_pmenu.m[k].cues) {
					ui_pmenu.m[k].cues = 1;
					menu_draw(&ui_pmenu.m[k]);
				}
		} else if (!(e->xkey.state & (ControlMask | Mod4Mask)))
			menu_letter(m, &e->xkey);
		return;
	}
	int rx = e->type == MotionNotify ? e->xmotion.x_root : e->xbutton.x_root;
	int ry = e->type == MotionNotify ? e->xmotion.y_root : e->xbutton.y_root;
	Menu *m = menu_inside(sub, rx, ry) ? sub : top;   /* (the submenu lies over the menu where they meet) */
	int lx = ui_rtl ? m->w - 1 - (rx - m->x) : rx - m->x;   /* (right to left: across it from its right) */
	int inside = menu_inside(m, rx, ry), i = inside ? pmenu_at(m, lx, ry - m->y) : -1;
	/* (the button that opened it let go of where it was pressed: a menu with no room beside the pointer lies under it, and
	   nothing in it has been chosen) */
	int still = abs(rx - ui_pmenu.from_x) <= 4 && abs(ry - ui_pmenu.from_y) <= 4;
	int opening = ui_pmenu.held && still && e->type == ButtonRelease;
	if (!still || e->type != MotionNotify)
		ui_pmenu.held = 0;
	if (e->type == MotionNotify) {
		if (!inside)   /* (off both: what's lit stays, as Windows' did, except in the submenu) */
			i = -1, m = sub->win ? sub : top;
		if (i != m->hover && (inside || m->hover >= 0)) {
			m->hover = i;
			menu_draw(m);
		}
		if (inside && m == top) {   /* over the menu: its item's submenu opens, any other one closes */
			if (i >= 0 && top->items[i].sub)
				sub_open(i);
			else if (i != ui_pmenu.sub_of && sub->win) {
				sub_close();
				menu_draw(top);
			}
		}
	} else if (e->type == ButtonPress && !inside)
		ui_pmenu_close();   /* (outside: just closes; the click on the menu bar item that opened it too) */
	else if (e->type == ButtonRelease && e->xbutton.button <= Button3 && inside && i >= 0 && !opening)   /* (the wheel turned over it chooses nothing) */
		pmenu_choose(m, i);
}

void ui_menu(UiWindow *uw, const UiMenuItem *items, int n, int x_root, int y_root, void (*cb)(UiWindow *uw, int id))
{
	ui_pmenu_close();
	ui_pmenu.owner = uw;
	ui_pmenu.cb = cb;
	ui_pmenu.sub_of = -1;
	Window r, c;
	int px = 0, py = 0, wx, wy;
	unsigned mask = 0;
	XQueryPointer(ui_dpy, DefaultRootWindow(ui_dpy), &r, &c, &px, &py, &wx, &wy, &mask);
	ui_pmenu.held = (mask & (Button1Mask | Button2Mask | Button3Mask)) != 0;
	ui_pmenu.from_x = dlx(px), ui_pmenu.from_y = dlx(py);
	/* (the letters underlined when it's opened by a key, or from a window where Alt's been used) */
	ui_pmenu.m[0].cues = !ui_keys_hide || ui_keys_by_key || (uw && uw->cues);
	menu_place(&ui_pmenu.m[0], items, n, x_root, y_root, 0);
	XGrabPointer(ui_dpy, ui_pmenu.m[0].win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	XGrabKeyboard(ui_dpy, ui_pmenu.m[0].win, False, GrabModeAsync, GrabModeAsync, CurrentTime);
}

int ui_menu_height(const UiMenuItem *items, int n)
{
	int h = 6;
	for (int i = 0; i < n && i < MENU_MAX; i++)
		h += items[i].separator ? MENU_SEP : MENU_ROW;
	return h;
}

void ui_root_point(UiWindow *uw, int x, int y, int *rx, int *ry)
{
	Window child;
	if (uw->buf.mirror)   /* (a mirrored window's point: as far from its right as it is from the left) */
		x = uw->w - x;
	XTranslateCoordinates(ui_dpy, uw->xwin, RootWindow(ui_dpy, ui_scr), dpx(x), dpx(y), rx, ry, &child);
	*rx = dlx(*rx), *ry = dlx(*ry);
}

void ui_root_pos(Widget *wd, int *x, int *y)
{
	ui_root_point(wd->win, wd->x, wd->y, x, y);
}

void ui_root_off(Widget *wd, int dx, int dy, int *x, int *y)
{
	if (wd->win->buf.mirror)
		ui_root_point(wd->win, wd->x + dx, wd->y + dy, x, y);
	else {   /* (the widget's corner on the screen, then the offset: as it always was, to the pixel at any text size) */
		ui_root_pos(wd, x, y);
		*x += dx, *y += dy;
	}
}

void ui_menubar_open(Widget *bar, const UiMenuItem *items, int n, void (*cb)(UiWindow *uw, int id))
{
	static UiMenuItem with_help[67];
	if (bar->value >= 0 && bar->value < bar->nitems && !strcmp(bar->items[bar->value], _("Help")) && n <= 64) {
		int k = 0;
		with_help[k++] = (UiMenuItem){.label = _("Help Topics"), .id = HELP_TOPICS_ID};
		if (help_topic(1))
			with_help[k++] = (UiMenuItem){.label = _("Keyboard Shortcuts"), .id = HELP_KEYS_ID};
		with_help[k++] = (UiMenuItem){.separator = 1};
		memcpy(with_help + k, items, (size_t)n * sizeof *items);
		items = with_help;
		n += k;
	}
	int ix = bar->x + 2;
	for (int i = 0; i < bar->value && i < bar->nitems; i++)
		ix += font_width(ui_bar_font(bar), bar->items[i], -1) + 14;
	int rx, ry;   /* (under its item: from its left, or right to left from its right) */
	ui_root_off(bar, ix - bar->x, bar->h, &rx, &ry);
	ui_menu(bar->win, items, n, rx, ry, cb);
	ui_pmenu.bar = bar;
	if (ui_keys_by_key && ui_pmenu.m[0].win)   /* (opened by Alt and its letter: its first item lit, as in Windows) */
		first_lit(&ui_pmenu.m[0]);
	bar->anchor = bar->value;
	ui_refresh(bar->win);
}
