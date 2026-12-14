/* The taskbar: Start, Quick Launch (pinned programs), a button per window, and the notification area
 * with the tray icons and the clock. */
#include "deskpad.h"
#include "applets.h"
#include "recent.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>

#define START_W start_width()
#define TASK_MAX_W 160
#define TASK_H 22
#define TOP_PAD 4                /* the taskbar's raised top edge plus the gap above its buttons */
#define QL_W 23                  /* a Quick Launch button */
#define MAX_PINNED 32
#define TIP_DELAY 500            /* ms over a button before its tooltip shows */
#define DESK_W 10                /* the show desktop button, at the far right (as in Windows 7 and later) */

static Window bar;
static Surface buf;
static int start_down;           /* Start menu open (the button stays pressed) */
static int tb_hidden;            /* auto_hide: collapsed to 2px edge strip */
static long hide_due = -1;       /* ms when auto-hide collapses after pointer leave */
static char shown_clock[40];
static int clock_x0 = -1, clock_x1 = -1, area_right;   /* (where the clock is on the bar: a click there opens its calendar) */
static int pager_x0 = -1, pager_x1 = -1, pager_y0 = -1, pager_y1 = -1;   /* virtual desktop buttons */

typedef struct {
	Window w;
	Surface buf;
	int mon, x, y, bw, bh;
	Client *t[64];
	int tx[64], tw[64], nt;
} SubBar;
static SubBar sub_bars[8];
static int nsub_bars;

static struct { Client *c; int x, y, w, h, cut; } tasks[256];   /* cut: the title didn't fit */
static int ntasks;
static Client *pressed_task;     /* held down, not yet released */

static char *pinned[MAX_PINNED]; /* desktop file ids, in order */
static int npinned, ql_x;        /* ql_x: where the first Quick Launch button starts */
static int ql_hover = -1, ql_pressed = -1;

/* show desktop: the windows it minimized, to bring back on the next click */
static Client *hidden_by_desk[256];
static int nhidden, desk_pressed, desk_hover;

/* the tooltip: a pale yellow box above the pointer, as in Windows */
static Window tip;
static Surface tip_buf;
static char tip_text[256];
static int tip_x;
static long tip_due = -1;        /* when the pending tooltip shows (ms), -1: none */
static const void *tip_owner;    /* what it's for: a change of button restarts it */

/* the Start button: 54 pixels as in Windows, wider when its (translated) caption needs it */
static int start_width(void)
{
	static int w;
	if (!w) {
		w = 25 + font_width(font_bold, _("Start"), -1) + 7;
		if (w < 54)
			w = 54;
	}
	return w;
}

static long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

Window taskbar_window(void)
{
	return bar;
}

int taskbar_is_window(Window w)
{
	if (!w)
		return 0;
	if (w == bar)
		return 1;
	for (int i = 0; i < nsub_bars; i++)
		if (sub_bars[i].w == w)
			return 1;
	return 0;
}

static int is_vertical(void)
{
	return settings.tb_edge == EDGE_LEFT || settings.tb_edge == EDGE_RIGHT;
}

static void bar_rect(int *x, int *y, int *w, int *h)
{
	int hid = settings.auto_hide && tb_hidden;
	int t = hid ? 2 : TASKBAR_H;
	int s = hid ? 2 : TASKBAR_SIDE_W;
	switch (settings.tb_edge) {
	case EDGE_TOP:    *x = 0; *y = 0; *w = sw; *h = t; break;
	case EDGE_LEFT:   *x = 0; *y = 0; *w = s; *h = sh; break;
	case EDGE_RIGHT:  *x = sw - s; *y = 0; *w = s; *h = sh; break;
	default:          *x = 0; *y = sh - t; *w = sw; *h = t; break;
	}
}

static void bar_place(void)
{
	if (!bar)
		return;
	int x, y, w, h;
	bar_rect(&x, &y, &w, &h);
	XMoveResizeWindow(dpy, bar, x, y, (unsigned)w, (unsigned)h);
	if (settings.always_on_top || (settings.auto_hide && !tb_hidden))
		XRaiseWindow(dpy, bar);
}

static void sub_bars_destroy(void)
{
	for (int i = 0; i < nsub_bars; i++) {
		if (sub_bars[i].w)
			XDestroyWindow(dpy, sub_bars[i].w);
		surface_free(&sub_bars[i].buf);
	}
	nsub_bars = 0;
}

static void sub_bars_rebuild(void)
{
	sub_bars_destroy();
	if (!settings.multi_monitor || monitor_count() <= 1)
		return;
	int nm = monitor_count();
	for (int m = 1; m < nm && nsub_bars < 8; m++) {
		int mx, my, mw, mh;
		monitor_rect(m, &mx, &my, &mw, &mh);
		SubBar *sb = &sub_bars[nsub_bars++];
		memset(sb, 0, sizeof *sb);
		sb->mon = m;
		sb->x = mx;
		sb->bw = mw;
		sb->bh = TASKBAR_H;
		sb->y = settings.tb_edge == EDGE_TOP ? my : my + mh - TASKBAR_H;
		XSetWindowAttributes a = {0};
		a.override_redirect = True;
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask;
		sb->w = XCreateWindow(dpy, root, sb->x, sb->y, (unsigned)sb->bw, (unsigned)sb->bh, 0, CopyFromParent,
		                      InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
		XMapRaised(dpy, sb->w);
	}
}

void taskbar_enter(Window w)
{
	if (w != bar)
		return;
	hide_due = -1;
	if (settings.auto_hide && tb_hidden) {
		tb_hidden = 0;
		bar_place();
		taskbar_draw();
	}
}

void taskbar_apply_settings(void)
{
	if (!settings.auto_hide) {
		tb_hidden = 0;
		hide_due = -1;
	}
	bar_place();
	sub_bars_rebuild();
	taskbar_draw();
}

static void open_run(const MenuItem *it)
{
	(void)it;
	run_open();
}

static void start_closed(void)
{
	start_down = 0;
	clients_restack();   /* (opened over a full-screen game: the game comes back over the taskbar) */
	taskbar_draw();
}

/* ---- pinned programs: ~/.config/deskpad/pinned, one desktop file id a line. The modern taskbar's
 * pinned buttons, the classic one's Quick Launch: the same list ---- */

static int vis_idx[MAX_PINNED], nvis = -1;   /* the installed pins, worked out once per app list */
static int pin_press_x = -1, pin_dragging;   /* a pin held: where; dragged along the bar to reorder it */
static unsigned vis_gen;

static void ql_path(char *out, size_t n)
{
	config_path(out, n, "pinned");
}

static void ql_load(void)
{
	char p[1024], line[512];
	ql_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) {   /* (from before: the Quick Launch list) */
		config_path(p, sizeof p, "quicklaunch");
		f = fopen(p, "r");
	}
	nvis = -1;
	if (!f)
		return;
	while (npinned < MAX_PINNED && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (*line && !quicklaunch_has(line) && (pinned[npinned] = strdup(line)))
			npinned++;
	}
	fclose(f);
}

static void ql_save(void)
{
	char p[1024];
	ql_path(p, sizeof p);
	config_save_lines(p, pinned, npinned);
}

int quicklaunch_has(const char *id)
{
	for (int i = 0; i < npinned; i++)
		if (!strcmp(pinned[i], id))
			return 1;
	return 0;
}

void quicklaunch_add(const char *id)
{
	if (quicklaunch_has(id) || npinned == MAX_PINNED)
		return;
	char *s = strdup(id);
	if (!s)
		return;
	pinned[npinned++] = s;
	nvis = -1;
	ql_save();
	taskbar_draw();
}

void quicklaunch_remove(const char *id)
{
	for (int i = 0; i < npinned; i++)
		if (!strcmp(pinned[i], id)) {
			free(pinned[i]);
			memmove(pinned + i, pinned + i + 1, (size_t)(npinned - i - 1) * sizeof *pinned);
			npinned--;
			nvis = -1;
			ql_hover = ql_pressed = -1;
			ql_save();
			taskbar_draw();
			return;
		}
}

/* the pinned apps that are still installed, in order: their index in pinned[] */
static int ql_visible(int *idx)
{
	if (nvis < 0 || vis_gen != apps_generation()) {
		const char *name, *cmd, *icon;
		nvis = 0;
		vis_gen = apps_generation();
		for (int i = 0; i < npinned; i++)
			if (apps_find(pinned[i], &name, &cmd, &icon))
				vis_idx[nvis++] = i;
	}
	memcpy(idx, vis_idx, (size_t)nvis * sizeof *idx);
	return nvis;
}

/* a pin dragged from visible place a to b: moved in the list (the hidden ones keep their places) */
static void pin_move(int a, int b)
{
	int idx[MAX_PINNED], n = ql_visible(idx);
	if (a == b || a < 0 || b < 0 || a >= n || b >= n)
		return;
	int ia = idx[a], ib = idx[b];
	char *x = pinned[ia];
	if (ia < ib)
		memmove(pinned + ia, pinned + ia + 1, (size_t)(ib - ia) * sizeof *pinned);
	else
		memmove(pinned + ib + 1, pinned + ib, (size_t)(ia - ib) * sizeof *pinned);
	pinned[ib] = x;
	nvis = -1;
}

/* where a dragged pin goes, for the pointer at x: a visible place (the pins only) */
static int pin_slot(int x, int first_x, int w)
{
	int idx[MAX_PINNED], n = ql_visible(idx), i = (x - first_x) / w;
	return i < 0 ? 0 : i >= n ? n - 1 : i;
}

/* ---- the modern taskbar: a button per program, pinned ones first; flat until running ---- */

#define GROUP_W 32
#define MAX_GROUPS 64
#define GROUP_WINS 32

typedef struct {
	const char *key;             /* the app id, or "class:..." (the first window's; valid until the next draw) */
	const char *id;              /* its desktop file id, or NULL */
	int pinned, x, nwin;
	Client *win[GROUP_WINS];     /* oldest first */
} Group;

static Group groups[MAX_GROUPS];
static int ngroups, g_hover = -1, g_pressed = -1, g_button;

static void build_groups(void)
{
	ngroups = 0;
	int idx[MAX_PINNED], np = ql_visible(idx);
	for (int i = 0; i < np && ngroups < MAX_GROUPS; i++)
		groups[ngroups++] = (Group){.key = pinned[idx[i]], .id = pinned[idx[i]], .pinned = 1};
	for (Client *c = clients; c; c = c->next) {   /* (oldest first: new programs join at the end) */
		if (!client_on_desktop(c, cur_desktop))
			continue;
		client_app(c);
		Group *g = NULL;
		for (int i = 0; i < ngroups && !g; i++)
			if (!strcmp(groups[i].key, c->group_key))
				g = &groups[i];
		if (!g) {
			if (ngroups == MAX_GROUPS)
				continue;
			g = &groups[ngroups++];
			*g = (Group){.key = c->group_key, .id = c->app_id};
		}
		if (g->nwin < GROUP_WINS)
			g->win[g->nwin++] = c;
	}
}

static int group_at(int x, int y)
{
	int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;
	if (y < by || y >= by + TASK_H)
		return -1;
	for (int i = 0; i < ngroups; i++)
		if (x >= groups[i].x && x < groups[i].x + GROUP_W - 2)
			return i;
	return -1;
}

static const char *group_name(const Group *g)
{
	const char *name, *cmd, *icon;
	if (g->id && apps_find(g->id, &name, &cmd, &icon))
		return name;
	return g->nwin ? g->win[0]->title : "";
}

static void group_launch(const Group *g)
{
	const char *name, *cmd, *icon;
	if (g->id && apps_find(g->id, &name, &cmd, &icon))
		spawn(cmd);
}

static int group_active(const Group *g)
{
	for (int i = 0; i < g->nwin; i++)
		if (g->win[i] == active && !g->win[i]->iconic)
			return 1;
	return 0;
}

static int ql_at(int x, int y)   /* the visible position under (x, y), or -1 */
{
	int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;
	if (!npinned || !settings.show_quick_launch || y < by || y >= by + TASK_H || x < ql_x)
		return -1;
	int idx[MAX_PINNED], n = ql_visible(idx), i = (x - ql_x) / QL_W;
	return i < n ? i : -1;
}

/* ---- show desktop ---- */

static void minimize_shown(void)
{
	nhidden = 0;
	/* (top of the stack first, so they come back in the same order) */
	for (int i = 0; i < nstack && nhidden < 256; i++)
		if (!stack[i]->iconic && client_on_desktop(stack[i], cur_desktop))
			hidden_by_desk[nhidden++] = stack[i];
	for (int i = 0; i < nhidden; i++)
		client_iconify(hidden_by_desk[i]);
}

static void restore_hidden(void)
{
	for (int i = nhidden - 1; i >= 0; i--) {   /* (bottom first: the top one ends up on top again) */
		Client *c = hidden_by_desk[i];
		int alive = 0;
		for (Client *k = clients; k; k = k->next)
			alive |= k == c;
		if (alive && c->iconic)
			client_activate(c);
	}
	nhidden = 0;
}

/* everything shown gets minimized; a second press (with nothing shown since) brings those back */
void taskbar_show_desktop(void)
{
	int shown = 0;
	for (Client *c = clients; c; c = c->next)
		shown += !c->iconic && client_on_desktop(c, cur_desktop);
	if (shown)
		minimize_shown();
	else
		restore_hidden();
}

/* Win+M minimizes all shown windows; Win+Shift+M restores them */
void taskbar_minimize_all(int restore)
{
	if (restore) {
		restore_hidden();
		return;
	}
	int shown = 0;
	for (Client *c = clients; c; c = c->next)
		shown += !c->iconic && client_on_desktop(c, cur_desktop);
	if (shown)
		minimize_shown();
}

static int desk_at(int x, int y)
{
	return x >= sw - DESK_W && y >= TOP_PAD - 2;
}

/* ---- context menus ---- */

static char ctx_id[512];         /* the app the open context menu is about */

static void ctx_pin(const MenuItem *it)
{
	(void)it;
	quicklaunch_add(ctx_id);
}

static void ctx_unpin(const MenuItem *it)
{
	(void)it;
	quicklaunch_remove(ctx_id);
}

static int alive(Client *c)
{
	for (Client *k = clients; k; k = k->next)
		if (k == c)
			return 1;
	return 0;
}

static const char *pin_label(int pinned_now)
{
	if (settings.modern)
		return pinned_now ? _("Unpin from taskbar") : _("Pin to taskbar");
	return pinned_now ? _("Remove from Quick Launch") : _("Add to Quick Launch");
}

/* a right-click on an app (in Programs, or a Quick Launch button): open it, or pin/unpin it */
/* Send To > Desktop (create shortcut): the program's launcher copied to the desktop, trusted (it's the user's own
   doing), named as its file is ("firefox.desktop"; "firefox (2).desktop" when there's one) */
static void ctx_send_desktop(const MenuItem *it)
{
	(void)it;
	const char *src = apps_file(ctx_id);
	char desk[4096], to[4400];
	if (!src || !config_user_dir("DESKTOP", "Desktop", desk, sizeof desk))
		return;
	mkdir(desk, 0755);
	const char *base = strrchr(src, '/');
	base = base ? base + 1 : src;
	int stem = (int)(strlen(base) > 8 ? strlen(base) - 8 : strlen(base));   /* (without ".desktop") */
	snprintf(to, sizeof to, "%s/%s", desk, base);
	for (int k = 2; access(to, F_OK) == 0 && k < 100; k++)
		snprintf(to, sizeof to, "%s/%.*s (%d).desktop", desk, stem, base, k);
	FILE *in = fopen(src, "r");
	int fd = in ? open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0755) : -1;
	FILE *out = fd >= 0 ? fdopen(fd, "w") : NULL;
	char buf[8192];
	size_t n;
	int ok = in && out;
	while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
		ok = fwrite(buf, 1, n, out) == n;
	if (in)
		fclose(in);
	if (out)
		ok &= fclose(out) == 0;
	else if (fd >= 0)
		close(fd);
	if (!ok && fd >= 0)
		unlink(to);
	else if (ok)
		chmod(to, 0755);   /* (trusted: opening it doesn't ask) */
}

static void app_context(const char *id, const char *command, int x, int y)
{
	static MenuItem items[5], send[1];
	static char cmd[4096];
	snprintf(ctx_id, sizeof ctx_id, "%s", id);
	snprintf(cmd, sizeof cmd, "%s", command ? command : "");
	int pin = quicklaunch_has(id);
	send[0] = (MenuItem){.label = _("Desktop (create shortcut)"), .action = ctx_send_desktop, .icon_name = "user-desktop"};
	items[0] = (MenuItem){.label = _("Open"), .command = cmd};
	items[1] = (MenuItem){.label = _("Send To"), .sub = send, .nsub = 1, .disabled = !apps_file(id)};
	items[2] = (MenuItem){.separator = 1};
	items[3] = (MenuItem){.label = pin_label(pin), .action = pin ? ctx_unpin : ctx_pin,
	                      .disabled = !pin && npinned == MAX_PINNED};
	menu_popup(items, 4, x, y);
}

/* ---- the modern taskbar's menus ---- */

static char ctx_key[300];        /* the group the open menu is about */

static void pick_window(const MenuItem *it)
{
	Client *c = (Client *)it->data;
	if (alive(c))
		client_activate(c);
}

/* a program with several windows: a list of them (Windows 7 showed thumbnails; this is the list) */
static MenuItem wl_items[GROUP_WINS];
static int wl_n;

/* a window's icon going away: the open list of windows stops drawing it */
void taskbar_forget_icon(Picture p)
{
	for (int i = 0; p && i < wl_n; i++)
		if (wl_items[i].icon_pic == p)
			wl_items[i].icon_pic = 0;
}

/* a row's X: that window closed; its row gray until it's gone (it may ask to save first) */
static void close_window(const MenuItem *it)
{
	Client *c = (Client *)it->data;
	for (int i = 0; i < wl_n; i++)
		if (&wl_items[i] == it)
			wl_items[i].disabled = 1;
	if (alive(c))
		client_close(c);
}

static void window_list(const Group *g, int x)
{
	MenuItem *items = wl_items;
	static char titles[GROUP_WINS][256];   /* (copies: a window closing while the menu is open takes its title) */
	int n = 0;
	for (int i = 0; i < g->nwin; i++) {
		Client *c = g->win[i];
		snprintf(titles[n], sizeof titles[n], "%s", c->title);
		items[n] = (MenuItem){.label = titles[n], .action = pick_window, .data = c, .close = close_window,
		                      .icon_pic = c->icon ? c->icon : c->theme_icon, .icon = MENU_ICON_APP};
		n++;
	}
	wl_n = n;
	menu_popup(items, n, x, settings.tb_edge == EDGE_TOP ? TASKBAR_H : sh - TASKBAR_H);
}

static void ctx_launch(const MenuItem *it)
{
	(void)it;
	const char *name, *cmd, *icon;
	if (apps_find(ctx_id, &name, &cmd, &icon))
		spawn(cmd);
}

static void ctx_close_all(const MenuItem *it)
{
	(void)it;
	for (Client *c = clients, *nx; c; c = nx) {   /* (closing may take a client away: the next one first) */
		nx = c->next;
		if (c->group_key && !strcmp(c->group_key, ctx_key))
			client_close(c);
	}
}

/* its process ended (each one once: a program's windows mostly share it) */
static void ctx_end_all(const MenuItem *it)
{
	(void)it;
	long done[GROUP_WINS];
	int nd = 0;
	for (Client *c = clients, *nx; c; c = nx) {
		nx = c->next;
		if (!c->group_key || strcmp(c->group_key, ctx_key))
			continue;
		long pid = 0;
		int seen = 0;
		if (client_pid(c, &pid))
			for (int i = 0; i < nd; i++)
				seen |= done[i] == pid;
		if (seen)
			continue;
		if (pid && nd < GROUP_WINS)
			done[nd++] = pid;
		client_end_process(c);
	}
}

/* the one of its windows used last (highest in the focus order) */
static Client *group_last_used(const Group *g)
{
	for (int i = 0; i < nstack; i++)
		for (int k = 0; k < g->nwin; k++)
			if (stack[i] == g->win[k])
				return stack[i];
	return g->win[g->nwin - 1];
}

/* right-click on a program's button: open another, pin or unpin, end its process, close its windows */
static void group_context(const Group *g, int x)
{
	static MenuItem items[7];
	static char title[300];
	snprintf(ctx_key, sizeof ctx_key, "%s", g->key);
	snprintf(ctx_id, sizeof ctx_id, "%s", g->id ? g->id : "");
	snprintf(title, sizeof title, "%s", group_name(g));
	const char *name, *cmd, *icon = NULL;
	int installed = g->id && apps_find(g->id, &name, &cmd, &icon);
	int n = 0;
	if (installed) {
		items[n++] = (MenuItem){.label = title, .action = ctx_launch, .icon_name = icon, .icon = MENU_ICON_APP};
		int pin = quicklaunch_has(g->id);
		items[n++] = (MenuItem){.label = pin_label(pin), .action = pin ? ctx_unpin : ctx_pin,
		                        .disabled = !pin && npinned == MAX_PINNED};
	}
	if (g->nwin) {
		if (n)
			items[n++] = (MenuItem){.separator = 1};
		items[n++] = (MenuItem){.label = _("End Process"), .action = ctx_end_all};
		items[n++] = (MenuItem){.label = g->nwin > 1 ? _("Close all windows") : _("Close window"), .action = ctx_close_all};
	}
	if (n)
		menu_popup(items, n, x, settings.tb_edge == EDGE_TOP ? TASKBAR_H : sh - TASKBAR_H);
}

static void task_icon(Client *c, int x, int y);

/* draws the program buttons from x up to `limit` */
static void draw_groups(Pixmap pm, int x, int limit, int by)
{
	build_groups();
	for (int i = 0; i < ngroups; i++) {
		Group *g = &groups[i];
		if (x + GROUP_W > limit) {   /* (more than fit: the rest wait for room) */
			for (int k = i; k < ngroups; k++)
				groups[k].x = -1000;
			break;
		}
		g->x = x;
		int w = GROUP_W - 2, down = i == g_pressed && i == g_hover, lit = group_active(g);
		if (!g->nwin) {   /* pinned, not running: flat, like a toolbar button */
			if (down)
				bevel(pm, x, by, w, TASK_H, BEVEL_THIN_IN);
			else if (i == g_hover)
				bevel(pm, x, by, w, TASK_H, BEVEL_THIN_OUT);
		} else {          /* running: a raised button (pressed when it has the active window) */
			int bw = w;
			if (g->nwin > 1) {   /* several windows: stacked, a second button showing behind */
				bevel(pm, x + 4, by, w - 4, TASK_H, BEVEL_RAISED);
				bw = w - 4;
			}
			fill(pm, x, by, bw, TASK_H, C_FACE);
			if (lit && !down)
				dither(pm, x, by, bw, TASK_H);
			bevel(pm, x, by, bw, TASK_H, lit || down ? BEVEL_PRESSED : BEVEL_RAISED);
			down = lit || down;
		}
		/* the icon: the program's own, else its window's */
		const char *name, *cmd, *icon = NULL;
		Picture p = 0;
		if (g->id && apps_find(g->id, &name, &cmd, &icon) && icon)
			p = icons_lookup(icon, 16);
		if (!p && g->nwin)
			p = g->win[0]->icon ? g->win[0]->icon : g->win[0]->theme_icon;
		int iw = g->nwin > 1 ? w - 4 : w;
		int ix = x + (iw - 16) / 2 + down, iy = by + (TASK_H - 16) / 2 + down;
		if (p)
			icons_draw(&buf, p, ix, iy, 16);
		else if (g->nwin)
			task_icon(g->win[0], ix, iy);
		else {
			MenuItem it = {.icon = MENU_ICON_APP};
			menu_draw_icon(&it, pm, &buf, ix, iy);
		}
		x += GROUP_W;
	}
}

static void menu_context(const MenuItem *it, int x, int y)   /* (from the Start menu's items) */
{
	if (it->data && it->command)   /* (apps carry their desktop id; folders and the rest don't) */
		app_context(it->data, it->command, x, y);
}

/* the bar's own menu (a right-click on no button), as Windows had it */
static void bar_show_desktop(const MenuItem *it)
{
	(void)it;
	taskbar_show_desktop();
}

static void bar_menu(int x, int y)
{
	static MenuItem items[4];
	items[0] = (MenuItem){.label = _("Show the Desktop"), .action = bar_show_desktop};
	items[1] = (MenuItem){.separator = 1};
	items[2] = (MenuItem){.label = _("Task Manager"), .command = "exec deskpad-taskmgr"};
	items[3] = (MenuItem){.label = _("Properties"), .command = "exec deskpad-control taskbar"};
	menu_popup(items, 4, x, y);
}

/* ---- the Start menu ---- */


#define MAX_RECENT 15
static MenuItem doc_items[MAX_RECENT + 3];
static char doc_label[MAX_RECENT][128], doc_cmd[MAX_RECENT + 1][8600];

/* Documents: My Documents, then what was opened lately (recently-used.xbel, newest first) */
static int build_documents(void)
{
	char docs[2048], q[4200];
	config_user_dir("DOCUMENTS", "Documents", docs, sizeof docs);   /* (set to the home folder: that, then) */
	shell_quote(q, sizeof q, docs);
	snprintf(doc_cmd[MAX_RECENT], sizeof doc_cmd[0],
	         "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer %s; else exec xdg-open %s; fi", q, q);
	int n = 0;
	doc_items[n++] = (MenuItem){.label = _("My Documents"), .command = doc_cmd[MAX_RECENT], .icon = MENU_ICON_FOLDER,
	                            .icon_name = "folder-documents"};
	Recent found[MAX_RECENT];
	int nf = recent_list(found, MAX_RECENT);
	if (nf)
		doc_items[n++] = (MenuItem){.separator = 1};
	for (int i = 0; i < nf; i++) {
		const char *base = strrchr(found[i].path, '/');
		snprintf(doc_label[i], sizeof doc_label[i], "%.120s", base ? base + 1 : found[i].path);
		shell_quote(q, sizeof q, found[i].path);
		snprintf(doc_cmd[i], sizeof doc_cmd[i], "exec xdg-open %s", q);
		doc_items[n++] = (MenuItem){.label = doc_label[i], .command = doc_cmd[i], .icon = MENU_ICON_APP,
		                            .icon_name = "text-x-generic"};
	}
	return n;
}

static void ask_log_off(const MenuItem *it)
{
	(void)it;
	spawn("exec deskpad-control logoff");
}

static void ask_shut_down(const MenuItem *it)
{
	(void)it;
	spawn("exec deskpad-control shutdown");
}

/* ---- the Start menu's search: programs, then Control Panel's applets, then what was opened lately ---- */

#define FOUND_EACH 8
static MenuItem found_items[3 * (FOUND_EACH + 1) + 4];
static char applet_cmd[32][48];

/* how well a name answers what's typed: 0 it starts with it, 1 a word in it does, 2 it's somewhere in it;
   -1 not at all */
static int match_rank(const char *label, const char *q)
{
	char low[512];
	i18n_fold(label, low, sizeof low);
	const char *at = strstr(low, q);
	if (!at)
		return -1;
	if (at == low)
		return 0;
	for (const char *p = low; (p = strstr(p, q)); p++)
		if (p > low && (p[-1] == ' ' || p[-1] == '-' || p[-1] == '_' || p[-1] == '.' || p[-1] == '('))
			return 1;
	return 2;
}

typedef struct { const MenuItem *it; int rank; } Hit;

static int by_rank(const void *a, const void *b)
{
	const Hit *x = a, *y = b;
	return x->rank != y->rank ? x->rank - y->rank : i18n_collate(x->it->label, y->it->label);
}

/* the programs, through the folders of Programs (each once, by its name) */
static void collect_programs(const MenuItem *items, int n, const char *q, Hit *hits, int *nh, int max)
{
	for (int i = 0; i < n && *nh < max; i++) {
		const MenuItem *it = &items[i];
		if (it->sub) {
			collect_programs(it->sub, it->nsub, q, hits, nh, max);
			continue;
		}
		if (it->separator || !it->label || (!it->command && !it->action))
			continue;
		int r = match_rank(it->label, q), dup = 0;
		for (int k = 0; k < *nh && !dup; k++)
			dup = !strcmp(hits[k].it->label, it->label);
		if (r >= 0 && !dup)
			hits[(*nh)++] = (Hit){it, r};
	}
}

/* a section: its heading (grayed, as Windows 7 had "Programs"), then the best of what it found */
static int add_section(int n, const char *heading, Hit *hits, int nh)
{
	if (!nh)
		return n;
	qsort(hits, (size_t)nh, sizeof *hits, by_rank);
	found_items[n++] = (MenuItem){.label = heading, .disabled = 1};
	for (int i = 0; i < nh && i < FOUND_EACH; i++)
		found_items[n++] = *hits[i].it;
	return n;
}

static int start_search(const char *query, const MenuItem **out)
{
	static char shown[160];
	char q[256];
	i18n_fold(query, q, sizeof q);
	int n = 0;
	Hit hits[512];
	int nh = 0, nprog;
	const MenuItem *prog = apps_programs(&nprog);
	collect_programs(prog, nprog, q, hits, &nh, 512);
	n = add_section(n, _("Programs"), hits, nh);
	/* Control Panel's applets, by their names (in the user's language) */
	static MenuItem applet_items[32];
	struct { const char *name, *id, *icon; } applets[] = {
#define APPLET(name, id, desc, glyph, open, icon) {name, id, icon},
	    DESKPAD_APPLETS(APPLET)
#undef APPLET
	};
	nh = 0;
	for (size_t i = 0; i < sizeof applets / sizeof *applets && i < 32; i++) {
		snprintf(applet_cmd[i], sizeof applet_cmd[i], "exec deskpad-control %s", applets[i].id);
		applet_items[i] = (MenuItem){.label = _(applets[i].name), .command = applet_cmd[i], .icon = MENU_ICON_APP,
		                             .icon_name = applets[i].icon};
		int r = match_rank(applet_items[i].label, q);
		if (r >= 0)
			hits[nh++] = (Hit){&applet_items[i], r};
	}
	n = add_section(n, _("Control Panel"), hits, nh);
	/* what was opened lately */
	int ndocs = build_documents();
	nh = 0;
	for (int i = 1; i < ndocs; i++)   /* (past My Documents) */
		if (!doc_items[i].separator && doc_items[i].label) {
			int r = match_rank(doc_items[i].label, q);
			if (r >= 0)
				hits[nh++] = (Hit){&doc_items[i], r};
		}
	n = add_section(n, _("Documents"), hits, nh);
	if (!n)
		found_items[n++] = (MenuItem){.label = _("No items match your search."), .disabled = 1};
	found_items[n++] = (MenuItem){.separator = 1};
	snprintf(shown, sizeof shown, "%s", query);
	found_items[n++] = (MenuItem){.label = shown, .field = 1, .icon_name = "system-search"};
	*out = found_items;
	return n;
}

void taskbar_start_menu(void)
{
	if (menu_is_open()) {
		menu_close();
		return;
	}
	static MenuItem items[14];
	static char term_cmd[256], logoff_label[160];
	snprintf(term_cmd, sizeof term_cmd, "exec %s", terminal_command());
	const char *user = getenv("USER");
	if (!user || !*user) {
		struct passwd *pw = getpwuid(getuid());
		user = pw ? pw->pw_name : "";
	}
	snprintf(logoff_label, sizeof logoff_label, _("Log Off %s..."), user && *user ? user : "");
	int nprog;
	const MenuItem *prog = apps_programs(&nprog);   /* (only rebuilt here, while no menu is open) */
	static MenuItem settings_items[3];
	settings_items[0] = (MenuItem){.label = _("Control Panel"), .command = "exec deskpad-control", .icon = MENU_ICON_FOLDER,
	                               .icon_name = "preferences-system"};
	settings_items[1] = (MenuItem){.label = _("Power Options"), .command = "exec deskpad-control power", .icon = MENU_ICON_APP,
	                               .icon_name = "preferences-system-power"};
	settings_items[2] = (MenuItem){.label = _("Taskbar and Start Menu..."), .command = "exec deskpad-control taskbar",
	                               .icon = MENU_ICON_APP};
	int ndocs = build_documents();
	/* as Windows 2000 had it: what's been put on the menu itself at the top, then Programs, Documents,
	 * Settings, Run, and the ways out */
	int n = 0;
	items[n++] = (MenuItem){.label = _("Files"), .command = "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer; else exec xdg-open \"$HOME\"; fi", .icon = MENU_ICON_FOLDER,
	                        .icon_name = "system-file-manager"};
	items[n++] = (MenuItem){.label = _("Terminal"), .command = term_cmd, .icon = MENU_ICON_APP,
	                        .icon_name = "utilities-terminal"};
	items[n++] = (MenuItem){.separator = 1};
	items[n++] = (MenuItem){.label = _("Programs"), .sub = prog, .nsub = nprog, .disabled = !nprog,
	                        .icon = MENU_ICON_FOLDER};
	items[n++] = (MenuItem){.label = _("Documents"), .sub = doc_items, .nsub = ndocs, .icon = MENU_ICON_FOLDER,
	                        .icon_name = "folder-documents"};
	items[n++] = (MenuItem){.label = _("Settings"), .sub = settings_items, .nsub = 3, .icon = MENU_ICON_FOLDER};
	if (settings.show_run)
		items[n++] = (MenuItem){.label = _("Run..."), .action = open_run, .icon = MENU_ICON_APP, .icon_name = "system-run"};
	items[n++] = (MenuItem){.separator = 1};
	if (settings.show_log_off)
		items[n++] = (MenuItem){.label = logoff_label, .action = ask_log_off, .icon = MENU_ICON_APP,
		                        .icon_name = "system-log-out"};
	items[n++] = (MenuItem){.label = _("Shut Down..."), .action = ask_shut_down, .icon = MENU_ICON_APP,
	                        .icon_name = "system-shutdown"};
	start_down = 1;
	if (settings.auto_hide && tb_hidden) {
		tb_hidden = 0;
		hide_due = -1;
		bar_place();
	}
	XRaiseWindow(dpy, bar);   /* (a taskbar windows may cover comes up with its Start menu) */
	taskbar_draw();
	int mx = 2, my = sh - TASKBAR_H + 2;
	if (settings.tb_edge == EDGE_TOP)
		menu_popup(items, n, 2, TASKBAR_H);
	else if (settings.tb_edge == EDGE_LEFT)
		menu_popup(items, n, TASKBAR_SIDE_W, 2);
	else if (settings.tb_edge == EDGE_RIGHT)
		menu_open(items, n, sw - TASKBAR_SIDE_W - 220, sh - 4, start_closed);
	else
		menu_open(items, n, mx, my, start_closed);
	if (settings.tb_edge == EDGE_TOP || settings.tb_edge == EDGE_LEFT) {
		start_down = 0;
		taskbar_draw();
	}
}

/* ---- the tooltip ---- */

static void tip_hide(void)
{
	tip_due = -1;
	tip_owner = NULL;
	if (tip) {
		XDestroyWindow(dpy, tip);
		tip = None;
	}
}

/* over a button with something to say: show it after the delay (now, if one is already showing) */
static void tip_want(const void *owner, const char *text, int x)
{
	if (owner == tip_owner)
		return;
	int showing = tip != None;
	tip_hide();
	if (!owner)
		return;
	tip_owner = owner;
	snprintf(tip_text, sizeof tip_text, "%s", text);
	tip_x = x;
	tip_due = showing ? 0 : now_ms() + TIP_DELAY;
}

static void tip_show(void)
{
	tip_due = -1;
	int w = font_width(font, tip_text, -1) + 8, h = font_height(font) + 6;
	int x = tip_x;
	int y = settings.tb_edge == EDGE_TOP ? TASKBAR_H + 2 : sh - TASKBAR_H - h - 2;
	if (x + w > sw)
		x = sw - w;
	if (x < 0)
		x = 0;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	tip = XCreateWindow(dpy, root, x, y, (unsigned)w, (unsigned)h, 0, CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWSaveUnder, &a);
	XMapRaised(dpy, tip);
	surface_ensure(&tip_buf, w, h);
	const RGB info = {255, 255, 225};
	fill(tip_buf.pm, 0, 0, w, h, info);
	fill(tip_buf.pm, 0, 0, w, 1, C_TEXT);
	fill(tip_buf.pm, 0, h - 1, w, 1, C_TEXT);
	fill(tip_buf.pm, 0, 0, 1, h, C_TEXT);
	fill(tip_buf.pm, w - 1, 0, 1, h, C_TEXT);
	font_draw(font, &tip_buf, 4, 3 + font_ascent(font), C_TEXT, tip_text, -1);
	XCopyArea(dpy, tip_buf.pm, tip, draw_gc(), 0, 0, (unsigned)w, (unsigned)h, 0, 0);
}

/* ---- drawing ---- */

void taskbar_on_top(void)
{
	if (settings.always_on_top) {
		XRaiseWindow(dpy, bar);
		for (int i = 0; i < nsub_bars; i++)
			if (sub_bars[i].w)
				XRaiseWindow(dpy, sub_bars[i].w);
	}
}

void taskbar_resize(void)
{
	tip_hide();
	bar_place();
	sub_bars_rebuild();
	taskbar_on_top();
	taskbar_draw();
}

void taskbar_init(void)
{
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.background_pixel = pixel(C_FACE);
	a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask;
	int x, y, w, h;
	bar_rect(&x, &y, &w, &h);
	bar = XCreateWindow(dpy, root, x, y, (unsigned)w, (unsigned)h, 0, CopyFromParent, InputOutput,
	                    CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
	XMapRaised(dpy, bar);
	sub_bars_rebuild();
	menu_set_context(menu_context);
	menu_set_search(start_search);
	int n;
	apps_programs(&n);   /* (the apps, for the pinned ones' names and icons) */
	ql_load();
}

/* Deskpad's mark: a yellow legal pad, ruled, with its binding and a red margin */
static void logo(Drawable d, int x, int y)
{
	const RGB paper = {255, 230, 110}, rule = {110, 140, 200}, margin = {200, 40, 40}, edge = {150, 120, 30};
	fill(d, x + 1, y + 2, 13, 13, paper);
	line(d, x + 14, y + 3, x + 14, y + 15, edge);
	line(d, x + 2, y + 15, x + 14, y + 15, edge);
	for (int i = 0; i < 4; i++)
		line(d, x + 2, y + 6 + i * 2 + i, x + 13, y + 6 + i * 2 + i, rule);
	line(d, x + 4, y + 3, x + 4, y + 14, margin);
	fill(d, x, y, 15, 3, C_DKSHADOW);   /* the binding */
	line(d, x + 1, y, x + 13, y, C_SHADOW);
}

static void clock_text(char *out, size_t n)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	i18n_clock(out, n, &tm, settings.clock_24h);
}

/* a toolbar's start: an etched line, then the raised grip */
static int grip(Pixmap pm, int x, int by)
{
	line(pm, x, by + 1, x, by + TASK_H - 2, C_SHADOW);
	line(pm, x + 1, by + 1, x + 1, by + TASK_H - 2, C_HILIGHT);
	bevel(pm, x + 3, by + 2, 3, TASK_H - 4, BEVEL_THIN_OUT);
	return x + 9;
}

/* a window's taskbar icon: its own, the theme's, else a little window */
static void task_icon(Client *c, int x, int y)
{
	Picture p = c->icon ? c->icon : c->theme_icon;
	if (p) {
		icons_draw(&buf, p, x, y, 16);
		return;
	}
	fill(buf.pm, x, y, 16, 16, C_WINDOW);
	bevel(buf.pm, x, y, 16, 16, BEVEL_THIN_OUT);
	fill(buf.pm, x + 1, y + 1, 14, 3, c == active ? C_ACTIVE1 : C_INACTIVE1);
}

static void draw_sub_bars(void)
{
	for (int s = 0; s < nsub_bars; s++) {
		SubBar *sb = &sub_bars[s];
		if (!sb->w)
			continue;
		surface_ensure(&sb->buf, sb->bw, sb->bh);
		Pixmap pm = sb->buf.pm;
		fill(pm, 0, 0, sb->bw, sb->bh, C_FACE);
		line(pm, 0, 0, sb->bw - 1, 0, C_LIGHT);
		line(pm, 0, 1, sb->bw - 1, 1, C_HILIGHT);
		int n = 0;
		for (Client *c = clients; c; c = c->next)
			if (client_on_desktop(c, cur_desktop) && monitor_of(c) == sb->mon)
				n++;
		int x = 4, avail = sb->bw - 8, bw = n ? avail / n : 0;
		if (bw > TASK_MAX_W)
			bw = TASK_MAX_W;
		sb->nt = 0;
		for (Client *c = clients; c && sb->nt < 64 && bw >= 24; c = c->next) {
			if (!client_on_desktop(c, cur_desktop) || monitor_of(c) != sb->mon)
				continue;
			int down = (c == active && !c->iconic);
			int w = bw - 3;
			if (down) {
				dither(pm, x, TOP_PAD, w, TASK_H);
				bevel(pm, x, TOP_PAD, w, TASK_H, BEVEL_PRESSED);
			} else
				bevel(pm, x, TOP_PAD, w, TASK_H, BEVEL_RAISED);
			Picture p = c->icon ? c->icon : c->theme_icon;
			if (p)
				icons_draw(&sb->buf, p, x + 4 + down, TOP_PAD + 3 + down, 16);
			BFont *tf = down ? font_bold : font;
			font_draw_fit(tf, &sb->buf, x + 24 + down, TOP_PAD + (TASK_H - font_height(tf)) / 2 + font_ascent(tf) + down,
			              w - 30, C_TEXT, c->title);
			sb->t[sb->nt] = c;
			sb->tx[sb->nt] = x;
			sb->tw[sb->nt] = w;
			sb->nt++;
			x += bw;
		}
		XCopyArea(dpy, pm, sb->w, draw_gc(), 0, 0, (unsigned)sb->bw, (unsigned)sb->bh, 0, 0);
	}
}

static void draw_vertical(void)
{
	int bw = TASKBAR_SIDE_W, bh = sh;
	surface_ensure(&buf, bw, bh);
	Pixmap pm = buf.pm;
	fill(pm, 0, 0, bw, bh, C_FACE);
	if (settings.tb_edge == EDGE_LEFT) {
		line(pm, bw - 2, 0, bw - 2, bh - 1, C_SHADOW);
		line(pm, bw - 1, 0, bw - 1, bh - 1, C_DKSHADOW);
	} else {
		line(pm, 0, 0, 0, bh - 1, C_LIGHT);
		line(pm, 1, 0, 1, bh - 1, C_HILIGHT);
	}
	int y = 4, ix = 4, iw = bw - 8;
	bevel(pm, ix, y, iw, TASK_H, start_down ? BEVEL_PRESSED : BEVEL_RAISED);
	logo(pm, ix + 4 + start_down, y + 4 + start_down);
	font_draw_fit(font_bold, &buf, ix + 22 + start_down, y + (TASK_H - font_height(font_bold)) / 2 + font_ascent(font_bold) + start_down,
	              iw - 24, C_TEXT, _("Start"));
	y += TASK_H + 6;
	pager_x0 = pager_x1 = pager_y0 = pager_y1 = -1;
	if (num_desktops > 1) {
		pager_x0 = ix;
		pager_x1 = ix + iw;
		pager_y0 = y;
		int pw = iw / num_desktops;
		if (pw < 14)
			pw = 14;
		for (int d = 0; d < num_desktops && ix + d * pw + pw <= bw - 2; d++) {
			int down = d == cur_desktop;
			int px = ix + d * pw;
			if (down)
				dither(pm, px, y, pw - 1, 18);
			bevel(pm, px, y, pw - 1, 18, down ? BEVEL_PRESSED : BEVEL_RAISED);
			char num[16];
			snprintf(num, sizeof num, "%d", d + 1);
			int tw = font_width(down ? font_bold : font, num, -1);
			font_draw(down ? font_bold : font, &buf, px + (pw - 1 - tw) / 2 + down,
			          y + (18 - font_height(font)) / 2 + font_ascent(font) + down, C_TEXT, num, -1);
		}
		pager_y1 = y + 18;
		y += 24;
	}
	char clk[40];
	clock_text(clk, sizeof clk);
	snprintf(shown_clock, sizeof shown_clock, "%s", clk);
	int bot = bh - 4;
	if (settings.show_clock) {
		bot -= 22;
		bevel(pm, ix, bot, iw, 20, BEVEL_THIN_IN);
		int tw = font_width(font, clk, -1);
		font_draw_fit(font, &buf, ix + (iw - tw > 4 ? (iw - tw) / 2 : 4),
		              bot + (20 - font_height(font)) / 2 + font_ascent(font), iw - 8, C_TEXT, clk);
		clock_x0 = ix, clock_x1 = ix + iw;
		bot -= 4;
	} else
		clock_x0 = clock_x1 = -1;
	ngroups = 0;
	ntasks = 0;
	for (Client *c = clients; c && ntasks < 256 && y + TASK_H <= bot; c = c->next) {
		if (!client_on_desktop(c, cur_desktop))
			continue;
		int down = (c == active && !c->iconic) || c == pressed_task;
		if (down) {
			if (c == active && !c->iconic && c != pressed_task)
				dither(pm, ix, y, iw, TASK_H);
			bevel(pm, ix, y, iw, TASK_H, BEVEL_PRESSED);
		} else
			bevel(pm, ix, y, iw, TASK_H, BEVEL_RAISED);
		task_icon(c, ix + 3 + down, y + 3 + down);
		BFont *tf = (c == active && !c->iconic) ? font_bold : font;
		int tw = iw - 24;
		font_draw_fit(tf, &buf, ix + 22 + down, y + (TASK_H - font_height(tf)) / 2 + font_ascent(tf) + down, tw, C_TEXT,
		              c->title);
		tasks[ntasks].c = c;
		tasks[ntasks].x = ix, tasks[ntasks].y = y, tasks[ntasks].w = iw, tasks[ntasks].h = TASK_H;
		tasks[ntasks].cut = font_width(tf, c->title, -1) > tw;
		ntasks++;
		y += TASK_H + 3;
	}
	XCopyArea(dpy, pm, bar, draw_gc(), 0, 0, (unsigned)bw, (unsigned)bh, 0, 0);
	draw_sub_bars();
}

void taskbar_draw(void)
{
	if (!bar)
		return;
	if (settings.auto_hide && tb_hidden) {
		int x, y, w, h;
		bar_rect(&x, &y, &w, &h);
		surface_ensure(&buf, w, h);
		fill(buf.pm, 0, 0, w, h, C_SHADOW);
		XCopyArea(dpy, buf.pm, bar, draw_gc(), 0, 0, (unsigned)w, (unsigned)h, 0, 0);
		draw_sub_bars();
		return;
	}
	if (is_vertical()) {
		draw_vertical();
		return;
	}
	surface_ensure(&buf, sw, TASKBAR_H);
	Pixmap pm = buf.pm;
	fill(pm, 0, 0, sw, TASKBAR_H, C_FACE);
	if (settings.tb_edge == EDGE_TOP) {
		line(pm, 0, TASKBAR_H - 2, sw - 1, TASKBAR_H - 2, C_SHADOW);
		line(pm, 0, TASKBAR_H - 1, sw - 1, TASKBAR_H - 1, C_DKSHADOW);
	} else {
		line(pm, 0, 0, sw - 1, 0, C_LIGHT);
		line(pm, 0, 1, sw - 1, 1, C_HILIGHT);
	}
	int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;

	/* Start */
	bevel(pm, 2, by, START_W, TASK_H, start_down ? BEVEL_PRESSED : BEVEL_RAISED);
	logo(pm, 6 + start_down, by + 4 + start_down);
	font_draw(font_bold, &buf, 25 + start_down, by + (TASK_H - font_height(font_bold)) / 2 + font_ascent(font_bold) + start_down,
	          C_TEXT, _("Start"), -1);

	/* the notification area: sunken, tray icons, the clock, then the Action Center's icon */
	char clk[40];
	clock_text(clk, sizeof clk);
	snprintf(shown_clock, sizeof shown_clock, "%s", clk);
	int clock_w = settings.show_clock ? font_width(font, clk, -1) + 22 : 0, icons_w = tray_width();
	int tail_w = tray_tail_width() ? tray_tail_width() + (clock_w ? 4 : 8) : 0;
	int area_w = clock_w + tail_w + (icons_w ? icons_w + (clock_w ? 4 : 8) : 0);
	int right = sw - DESK_W - 2;   /* (the show desktop button takes the far right) */
	int area_x = right - area_w, clock_r = right - tail_w;
	area_right = right;
	clock_x0 = clock_w ? clock_r - clock_w : -1, clock_x1 = clock_r;
	if (area_w) {   /* (no clock and no icons: no notification area at all) */
		bevel(pm, area_x, by, area_w, TASK_H, BEVEL_THIN_IN);
		if (clock_w)
			font_draw(font, &buf, clock_r - clock_w + 11, by + (TASK_H - font_height(font)) / 2 + font_ascent(font),
			          C_TEXT, clk, -1);
	} else
		area_x = right;

	/* virtual desktop pager (shown when > 1 desktop) */
	pager_x0 = pager_x1 = pager_y0 = pager_y1 = -1;
	int tasks_end = area_x - 4;
	if (num_desktops > 1) {
		int pw = 20, total_pw = num_desktops * pw + 2;
		pager_x0 = area_x - 6 - total_pw;
		pager_x1 = area_x - 6;
		pager_y0 = by;
		pager_y1 = by + TASK_H;
		tasks_end = pager_x0 - 4;
		for (int d = 0; d < num_desktops; d++) {
			int px = pager_x0 + d * pw, down = d == cur_desktop;
			if (down)
				dither(pm, px, by, pw - 2, TASK_H);
			bevel(pm, px, by, pw - 2, TASK_H, down ? BEVEL_PRESSED : BEVEL_RAISED);
			char num[16];
			snprintf(num, sizeof num, "%d", d + 1);
			BFont *pf = down ? font_bold : font;
			int tw = font_width(pf, num, -1);
			font_draw(pf, &buf, px + (pw - 2 - tw) / 2 + down,
			          by + (TASK_H - font_height(pf)) / 2 + font_ascent(pf) + down, C_TEXT, num, -1);
		}
	}

	/* show desktop: a narrow button against the right edge, split from the clock by an etched line */
	int dx = sw - DESK_W;
	line(pm, dx - 1, by, dx - 1, by + TASK_H - 1, C_SHADOW);
	line(pm, dx, by, dx, by + TASK_H - 1, C_HILIGHT);
	if (desk_pressed && desk_hover)
		bevel(pm, dx + 1, by, DESK_W - 1, TASK_H, BEVEL_THIN_IN);
	else if (desk_hover)
		bevel(pm, dx + 1, by, DESK_W - 1, TASK_H, BEVEL_THIN_OUT);
	tray_place(area_x + (clock_w || !tail_w ? 4 : 6), by + 3, right - tail_w + (clock_w ? 0 : 4));

	if (settings.modern) {   /* a button per program, pinned ones first */
		ntasks = 0;
		draw_groups(pm, 2 + START_W + 8, tasks_end, by);
		XCopyArea(dpy, pm, bar, draw_gc(), 0, 0, (unsigned)sw, TASKBAR_H, 0, 0);
		draw_sub_bars();
		return;
	}

	/* classic: Quick Launch, its own toolbar after Start, when anything is pinned */
	ngroups = 0;
	int x = grip(pm, 2 + START_W + 4, by);
	int idx[MAX_PINNED], nql = npinned && settings.show_quick_launch ? ql_visible(idx) : 0;
	ql_x = x;
	for (int i = 0; i < nql; i++) {
		const char *name = NULL, *cmd = NULL, *icon = NULL;
		apps_find(pinned[idx[i]], &name, &cmd, &icon);
		int down = i == ql_pressed && i == ql_hover;
		if (down)
			bevel(pm, x, by, QL_W, TASK_H, BEVEL_THIN_IN);
		else if (i == ql_hover)   /* flat until the pointer is over it, as Windows' toolbars */
			bevel(pm, x, by, QL_W, TASK_H, BEVEL_THIN_OUT);
		MenuItem it = {.icon_name = icon, .icon = MENU_ICON_APP};
		menu_draw_icon(&it, pm, &buf, x + (QL_W - 16) / 2 + down, by + (TASK_H - 16) / 2 + down);
		x += QL_W;
	}
	if (nql)
		x = grip(pm, x + 3, by);

	/* one button per window on the current desktop, as wide as fits (up to 160) */
	int n = 0;
	for (Client *c = clients; c; c = c->next)
		if (client_on_desktop(c, cur_desktop))
			n++;
	int avail = tasks_end - x;
	int bw = n ? avail / n : 0;
	if (bw > TASK_MAX_W)
		bw = TASK_MAX_W;
	ntasks = 0;
	for (Client *c = clients; c && ntasks < 256 && bw >= 24; c = c->next) {
		if (!client_on_desktop(c, cur_desktop))
			continue;
		int down = (c == active && !c->iconic) || c == pressed_task;
		int w = bw - 3;
		if (down) {
			if (c == active && !c->iconic && c != pressed_task)
				dither(pm, x, by, w, TASK_H);
			bevel(pm, x, by, w, TASK_H, BEVEL_PRESSED);
		} else {
			bevel(pm, x, by, w, TASK_H, BEVEL_RAISED);
		}
		task_icon(c, x + 4 + down, by + 3 + down);
		BFont *tf = (c == active && !c->iconic) ? font_bold : font;
		int tw = w - 30;
		font_draw_fit(tf, &buf, x + 24 + down, by + (TASK_H - font_height(tf)) / 2 + font_ascent(tf) + down, tw,
		              C_TEXT, c->title);
		tasks[ntasks].c = c;
		tasks[ntasks].x = x, tasks[ntasks].y = by, tasks[ntasks].w = w, tasks[ntasks].h = TASK_H;
		tasks[ntasks].cut = font_width(tf, c->title, -1) > tw;
		ntasks++;
		x += bw;
	}
	XCopyArea(dpy, pm, bar, draw_gc(), 0, 0, (unsigned)sw, TASKBAR_H, 0, 0);
	draw_sub_bars();
}

/* ---- input ---- */

static int task_index(int x, int y)
{
	for (int i = 0; i < ntasks; i++)
		if (x >= tasks[i].x && x < tasks[i].x + tasks[i].w && y >= tasks[i].y && y < tasks[i].y + tasks[i].h)
			return i;
	return -1;
}

static Client *task_at(int x, int y)
{
	int i = task_index(x, y);
	return i >= 0 ? tasks[i].c : NULL;
}

/* the wheel over a program's button with several windows: from one to the next (down) or back (up), each
   brought to the front in turn */
static void group_wheel(int g, int down)
{
	Group *gr = &groups[g];
	if (gr->nwin < 2)
		return;
	int at = -1;
	for (int i = 0; i < gr->nwin; i++)
		if (gr->win[i] == active)
			at = i;
	int to = at < 0 ? (down ? 0 : gr->nwin - 1) : (at + (down ? 1 : gr->nwin - 1)) % gr->nwin;
	client_activate(gr->win[to]);
	taskbar_draw();
}

void taskbar_press(XButtonEvent *e)
{
	for (int s = 0; s < nsub_bars; s++) {
		if (sub_bars[s].w == e->window) {
			SubBar *sb = &sub_bars[s];
			for (int i = 0; i < sb->nt; i++)
				if (e->x >= sb->tx[i] && e->x < sb->tx[i] + sb->tw[i]) {
					Client *c = sb->t[i];
					if (e->button == Button1) {
						if (c == active && !c->iconic)
							client_iconify(c);
						else
							client_activate(c);
					} else if (e->button == Button3)
						winmenu_open(c, e->x_root, e->y_root, 1);
					taskbar_draw();
					return;
				}
			return;
		}
	}
	if (settings.auto_hide && tb_hidden) {
		taskbar_enter(bar);
		return;
	}
	tip_hide();
	if (!is_vertical() && settings.modern && (e->button == Button4 || e->button == Button5)) {
		int g = group_at(e->x, e->y);
		if (g >= 0)
			group_wheel(g, e->button == Button5);
		return;
	}
	if (!is_vertical() && settings.modern && e->button == Button2) {   /* (middle-click: a new window of that program) */
		if ((g_pressed = group_at(e->x, e->y)) >= 0) {
			g_hover = g_pressed;
			g_button = Button2;
		}
		return;
	}
	if (e->button != Button1)
		return;   /* (a right-click acts on release, below) */
	if (is_vertical()) {
		if (e->x >= 4 && e->x < TASKBAR_SIDE_W - 4 && e->y >= 4 && e->y < 4 + TASK_H) {
			taskbar_start_menu();
			return;
		}
	} else {
		int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;
		if (e->x >= 2 && e->x < 2 + START_W && e->y >= by && e->y < by + TASK_H) {
			taskbar_start_menu();
			return;
		}
	}
	if (pager_x0 >= 0 && e->x >= pager_x0 && e->x < pager_x1 && e->y >= pager_y0 && e->y < pager_y1) {
		int pw = is_vertical() ? (pager_x1 - pager_x0) / num_desktops : 20;
		if (is_vertical() && pw < 14)
			pw = 14;
		if (pw < 1)
			pw = 1;
		int d = (e->x - pager_x0) / pw;
		if (d >= 0 && d < num_desktops)
			desktop_switch(d);
		return;
	}
	if (!is_vertical() && clock_x0 >= 0 && e->x >= clock_x0 && e->x < clock_x1) {
		calendar_toggle(area_right + 2, settings.tb_edge == EDGE_TOP ? TASKBAR_H + 220 : sh - TASKBAR_H);
		return;
	}
	if (!is_vertical() && desk_at(e->x, e->y)) {
		desk_pressed = desk_hover = 1;
		taskbar_draw();
		return;
	}
	if (!is_vertical() && settings.modern) {
		if ((g_pressed = group_at(e->x, e->y)) >= 0) {
			g_hover = g_pressed;
			g_button = (int)e->button;
			pin_press_x = groups[g_pressed].pinned ? e->x : -1;
			pin_dragging = 0;
			taskbar_draw();
		}
		return;
	}
	if (!is_vertical() && (ql_pressed = ql_at(e->x, e->y)) >= 0) {
		ql_hover = ql_pressed;
		pin_press_x = e->x;
		pin_dragging = 0;
		taskbar_draw();
		return;
	}
	pressed_task = task_at(e->x, e->y);
	if (pressed_task)
		taskbar_draw();
}

/* the modern buttons: a click opens the program (nothing running), shows or minimizes its window
 * (one), or lists its windows (several); middle- or Shift+click opens another one */
static void group_release(XButtonEvent *e)
{
	int g = group_at(e->x, e->y), was = g_pressed;
	g_pressed = -1;
	pin_press_x = -1;
	if (pin_dragging) {   /* (a pin dragged to its new place: kept there) */
		pin_dragging = 0;
		ql_save();
		taskbar_draw();
		return;
	}
	if (e->button == Button3) {   /* (Shift+right-click: the window's own menu, as Windows 7 had it) */
		if (g >= 0 && (e->state & ShiftMask) && groups[g].nwin)
			winmenu_open(groups[g].win[groups[g].nwin - 1], e->x_root, e->y_root, 1);
		else if (g >= 0)
			group_context(&groups[g], e->x_root);
		else if (e->x >= 2 + START_W)
			bar_menu(e->x_root, e->y_root);
		return;
	}
	if (g < 0 || g != was || (int)e->button != g_button) {
		taskbar_draw();
		return;
	}
	Group *gr = &groups[g];
	if (e->button == Button2 || (e->state & ShiftMask) || !gr->nwin)
		group_launch(gr);
	else if (gr->nwin == 1) {
		Client *c = gr->win[0];
		if (c == active && !c->iconic)
			client_iconify(c);
		else
			client_activate(c);
	} else
		window_list(gr, gr->x);   /* (x: its bar-relative left is its screen left: the bar starts at 0) */
	taskbar_draw();
}

/* Super+1..9, 0: the program on the taskbar's nth button (the classic taskbar: Quick Launch's nth icon), as
   Windows 7 had it: opened when it isn't running; its window brought up, or minimized when it's in front; with
   several, the last one used, then the next at each press. With Shift: another one opened. */
int taskbar_number_key(int n, int shift)
{
	if (!settings.modern) {
		int idx[MAX_PINNED], np = ql_visible(idx);
		const char *name, *cmd, *icon;
		if (n >= np || !settings.show_quick_launch || !apps_find(pinned[idx[n]], &name, &cmd, &icon))
			return 0;
		spawn(cmd);
		return 1;
	}
	build_groups();
	if (n >= ngroups)
		return 0;
	Group *g = &groups[n];
	if (shift || !g->nwin)
		group_launch(g);
	else if (g->nwin == 1 && g->win[0] == active && !active->iconic)
		client_iconify(active);
	else if (group_active(g))
		group_wheel(n, 1);
	else
		client_activate(group_last_used(g));
	taskbar_draw();
	return 1;
}

void taskbar_release(XButtonEvent *e)
{
	if (e->window != bar)
		return;
	if (!is_vertical() && settings.modern && !desk_pressed && (e->button == Button3 || g_pressed >= 0)) {
		group_release(e);
		return;
	}
	if (e->button == Button3) {   /* right-click: a Quick Launch button's or a window's menu */
		int q = is_vertical() ? -1 : ql_at(e->x, e->y), idx[MAX_PINNED];
		Client *c = task_at(e->x, e->y);
		if (q >= 0 && q < ql_visible(idx)) {
			const char *name, *cmd, *icon;
			if (apps_find(pinned[idx[q]], &name, &cmd, &icon))
				app_context(pinned[idx[q]], cmd, e->x_root, e->y_root);
		} else if (c)
			winmenu_open(c, e->x_root, e->y_root, 1);
		else if (is_vertical() ? e->y >= 4 + TASK_H : e->x >= 2 + START_W)
			bar_menu(e->x_root, e->y_root);
		return;
	}
	if (e->button != Button1)
		return;
	if (desk_pressed) {
		desk_pressed = 0;
		if (desk_at(e->x, e->y))
			taskbar_show_desktop();
		taskbar_draw();
		return;
	}
	if (ql_pressed >= 0) {
		int q = ql_pressed, idx[MAX_PINNED], n = ql_visible(idx);
		ql_pressed = -1;
		pin_press_x = -1;
		if (pin_dragging) {
			pin_dragging = 0;
			ql_save();
			taskbar_draw();
			return;
		}
		if (ql_at(e->x, e->y) == q && q < n) {
			const char *name, *cmd, *icon;
			if (apps_find(pinned[idx[q]], &name, &cmd, &icon))
				spawn(cmd);
		}
		taskbar_draw();
		return;
	}
	Client *c = pressed_task;
	pressed_task = NULL;
	if (!c)
		return;
	/* the window may have closed while the button was held */
	if (alive(c) && task_at(e->x, e->y) == c) {
		if (c == active && !c->iconic)
			client_iconify(c);   /* clicking the active window's button minimizes it */
		else
			client_activate(c);
	}
	taskbar_draw();
}

void taskbar_motion(XMotionEvent *e)
{
	if (e->window != bar)
		return;
	/* a pin held and moved: dragged along to a new place (Quick Launch's, or the pinned programs') */
	if (!is_vertical() && pin_press_x >= 0 && (e->state & Button1Mask) && (pin_dragging || abs(e->x - pin_press_x) > 5)) {
		int from = settings.modern ? g_pressed : ql_pressed;
		if (!pin_dragging)
			tip_hide();
		pin_dragging = 1;
		if (from >= 0) {
			int to = settings.modern ? pin_slot(e->x, ngroups ? groups[0].x : 0, GROUP_W) : pin_slot(e->x, ql_x, QL_W);
			if (to != from) {
				pin_move(from, to);
				if (settings.modern)
					g_pressed = g_hover = to;
				else
					ql_pressed = ql_hover = to;
				taskbar_draw();
			}
		}
		return;
	}
	int d = is_vertical() ? 0 : desk_at(e->x, e->y);
	if (d != desk_hover) {
		desk_hover = d;
		taskbar_draw();
	}
	if (d) {
		static const char desk_tip[] = N_("Show desktop");   /* (its address is the tooltip's owner) */
		tip_want(desk_tip, _(desk_tip), e->x_root);
		return;
	}
	if (!is_vertical() && settings.modern) {
		int g = group_at(e->x, e->y);
		if (g != g_hover) {
			g_hover = g;
			taskbar_draw();
		}
		if (g < 0) {
			tip_want(NULL, "", 0);
			return;
		}
		/* the tooltip: the program, its window's title, or how many windows it has */
		static char tip[300];
		const Group *gr = &groups[g];
		if (gr->nwin == 1)
			snprintf(tip, sizeof tip, "%s", gr->win[0]->title);
		else if (gr->nwin > 1)
			snprintf(tip, sizeof tip, P_("%s (%d window)", "%s (%d windows)", gr->nwin), group_name(gr), gr->nwin);
		else
			snprintf(tip, sizeof tip, "%s", group_name(gr));
		tip_want(gr->key, tip, e->x_root);
		return;
	}
	int q = is_vertical() ? -1 : ql_at(e->x, e->y);
	if (q != ql_hover) {
		ql_hover = q;
		taskbar_draw();
	}
	if (q >= 0) {   /* the app's name */
		int idx[MAX_PINNED];
		ql_visible(idx);
		const char *name, *cmd, *icon;
		if (apps_find(pinned[idx[q]], &name, &cmd, &icon))
			tip_want(pinned[idx[q]], name, e->x_root);
		return;
	}
	int t = task_index(e->x, e->y);
	if (t >= 0 && tasks[t].cut)   /* a title that didn't fit, whole */
		tip_want(tasks[t].c, tasks[t].c->title, e->x_root);
	else
		tip_want(NULL, "", 0);
}

void taskbar_leave(void)
{
	if (desk_hover && !desk_pressed) {
		desk_hover = 0;
		taskbar_draw();
	}
	if (ql_hover >= 0 && ql_pressed < 0) {
		ql_hover = -1;
		taskbar_draw();
	}
	if (g_hover >= 0 && g_pressed < 0) {
		g_hover = -1;
		taskbar_draw();
	}
	tip_hide();
	if (settings.auto_hide && !tb_hidden && !menu_is_open() && !calendar_is_open())
		hide_due = now_ms() + 450;
}

int taskbar_tick(void)
{
	char clk[40];
	clock_text(clk, sizeof clk);
	if (strcmp(clk, shown_clock) != 0)
		taskbar_draw();
	time_t t = time(NULL);
	int next = (int)(60 - t % 60) * 1000 + 50;
	if (hide_due >= 0) {
		long left = hide_due - now_ms();
		if (left <= 0) {
			hide_due = -1;
			if (settings.auto_hide && !menu_is_open() && !calendar_is_open()) {
				tb_hidden = 1;
				bar_place();
				taskbar_draw();
			}
		} else if (left < next)
			next = (int)left;
	}
	if (tip_due >= 0) {
		long left = tip_due - now_ms();
		if (left <= 0)
			tip_show();
		else if (left < next)
			next = (int)left;
	}
	return next;
}
