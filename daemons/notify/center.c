/* The Action Center, as Windows 10's: an icon by the clock (a balloon; filled, with how many, when some came in
 * since it was last opened), and a click on it slides the panel up beside the taskbar:
 *   the notifications kept (the last 50, newest first: kept between sessions too), each to dismiss, or to click
 *   (its program's own action, while the program still listens for it); Clear All
 *   the quick actions: Wi-Fi, Bluetooth, Mute, Do Not Disturb (balloons kept here instead of shown, but for the
 *   urgent ones), Keep Awake, Network, Screenshot, Settings; and the screen's brightness, when it has a backlight.
 * Wi-Fi through NetworkManager, Bluetooth through BlueZ, brightness through logind (no password for any), Mute
 * through pactl. */
#define _GNU_SOURCE
#include "notify.h"
#include "bus.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "hotkeys.h"
#include "i18n.h"
#include "icons.h"
#include "ui.h"
#include "sys.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ICON 16
#define PANEL_W 360
#define MAX_HIST 50
#define PAD 10
#define CARD_GAP 6
#define TILE_W 80
#define TILE_H 56
#define TILE_GAP 6
#define BODY_LINES 3

typedef struct {
	uint32_t id;   /* (the live balloon's, while it's still there to answer a click; 0 when not) */
	time_t when;
	char app[64], title[256], body[512], icon[256];
} Hist;

enum { T_WIFI, T_BT, T_MUTE, T_DND, T_AWAKE, T_NET, T_SHOT, T_SETTINGS, NTILES };

static Display *dpy;
static Window root, tray_win, panel;
static Atom a_tray_sel, a_manager, a_xembed_info, a_workarea, a_shot_taken;
static int shot_wait;   /* (a screenshot asked for from the panel: it closes once that's read the screen) */
static Surface tbuf, pbuf;
static Hist hist[MAX_HIST];
static int nhist, unread, dnd, clock_24h;
static int px, py, pw, ph, scroll, list_h, content_h;
static int hover_card = -1, hover_x = -1, hover_tile = -1, pressed_tile = -1, dragging_bright;
static int pressed_card = -1, pressed_x, pressed_clear;   /* (what the left button went down on, as a tile is) */
static int tile_on[NTILES], tile_ok[NTILES];
static int bright_cur, bright_max = -1;
static char bright_name[64];
static int (*invoke_live)(uint32_t id);   /* (main.c: the balloon's default action, if it's still there) */

/* ---------- the notifications kept ---------- */

static void state_path(char *out, size_t n) { config_state_path(out, n, "notifications"); }

static void put_escaped(FILE *f, const char *s)   /* (a field on a line: tabs, line feeds and backslashes escaped) */
{
	for (; *s; s++)
		if (*s == '\t')
			fputs("\\t", f);
		else if (*s == '\n')
			fputs("\\n", f);
		else if (*s == '\\')
			fputs("\\\\", f);
		else
			fputc(*s, f);
}

static void unescape_field(const char *in, size_t len, char *out, size_t n)
{
	size_t k = 0;
	for (size_t i = 0; i < len && k + 1 < n; i++) {
		if (in[i] == '\\' && i + 1 < len) {
			char c = in[++i];
			out[k++] = c == 't' ? '\t' : c == 'n' ? '\n' : c;
		} else
			out[k++] = in[i];
	}
	out[k] = 0;
}

static void save(void)
{
	char path[PATH_MAX], tmp[PATH_MAX + 8];
	state_path(path, sizeof path);
	config_make_dirs_for(path, 0700);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	fchmod(fileno(f), 0600);   /* (what people wrote to the user: the user's alone) */
	fprintf(f, "unread\t%d\n", unread);
	for (int i = nhist - 1; i >= 0; i--) {   /* (oldest first: read back in that order) */
		fprintf(f, "%lld\t", (long long)hist[i].when);
		put_escaped(f, hist[i].app);
		fputc('\t', f);
		put_escaped(f, hist[i].title);
		fputc('\t', f);
		put_escaped(f, hist[i].body);
		fputc('\t', f);
		put_escaped(f, hist[i].icon[0] == '#' ? "" : hist[i].icon);   /* (a picture sent with it isn't kept) */
		fputc('\n', f);
	}
	int bad = ferror(f);
	if (fclose(f) != 0 || bad || rename(tmp, path) != 0)
		unlink(tmp);
}

static void drop_card(int i)   /* (and the picture sent with it, unless its balloon has it still) */
{
	char icon[sizeof hist->icon];
	snprintf(icon, sizeof icon, "%s", hist[i].icon);
	if (pressed_card >= i)   /* (the one held down, wherever it's gone) */
		pressed_card = pressed_card == i ? -1 : pressed_card - 1;
	memmove(hist + i, hist + i + 1, sizeof *hist * (size_t)(nhist - i - 1));
	nhist--;
	notify_picture_unused(icon);
}

static int save_due;   /* (notifications coming in: written once for all that came within a second) */

static void save_later(void *arg)
{
	(void)arg;
	save_due = 0;
	save();
}

static void add(uint32_t id, time_t when, const char *app, const char *title, const char *body, const char *icon)
{
	if (nhist == MAX_HIST)   /* (the oldest go) */
		drop_card(nhist - 1);
	memmove(hist + 1, hist, sizeof *hist * (size_t)nhist);
	Hist *h = &hist[0];
	memset(h, 0, sizeof *h);
	h->id = id, h->when = when;
	snprintf(h->app, sizeof h->app, "%s", app ? app : "");
	snprintf(h->title, sizeof h->title, "%s", title ? title : "");
	snprintf(h->body, sizeof h->body, "%s", body ? body : "");
	snprintf(h->icon, sizeof h->icon, "%s", icon ? icon : "");
	nhist++;
	if (pressed_card >= 0)
		pressed_card++;
}

static void load(void)
{
	char path[PATH_MAX], line[4096];
	state_path(path, sizeof path);
	FILE *f = fopen(path, "r");
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, "unread\t", 7)) {
			unread = atoi(line + 7);
			if (unread < 0)
				unread = 0;
			continue;
		}
		char *field[5];
		int k = 0;
		field[k++] = line;
		for (char *p = line; *p && k < 5; p++)
			if (*p == '\\' && p[1])
				p++;
			else if (*p == '\t') {
				*p = 0;
				field[k++] = p + 1;
			}
		if (k < 5)
			continue;
		char app[64], title[256], body[512], icon[256];
		unescape_field(field[1], strlen(field[1]), app, sizeof app);
		unescape_field(field[2], strlen(field[2]), title, sizeof title);
		unescape_field(field[3], strlen(field[3]), body, sizeof body);
		unescape_field(field[4], strlen(field[4]), icon, sizeof icon);
		add(0, (time_t)atoll(field[0]), app, title, body, icon);
	}
	if (f)
		fclose(f);
	if (unread > nhist)
		unread = nhist;
}

/* ---------- the tray icon: a balloon, filled when something came in ---------- */

static void tray_draw(void)
{
	if (!tray_win)
		return;
	surface_ensure(&tbuf, ICON, ICON);
	fill(tbuf.pm, 0, 0, ICON, ICON, C_FACE);
	icons_show(&tbuf, unread ? "deskpad-notify-new" : dnd ? "deskpad-notify-quiet" : "deskpad-notify", 0, 0, ICON);
	if (unread) {   /* (how many: up to 9, then "+") */
		char t[4];
		snprintf(t, sizeof t, "%s", unread > 9 ? "+" : (char[]){(char)('0' + unread), 0});
		BFont *f = ui_font(1);
		font_draw(f, &tbuf, 8 - font_width(f, t, -1) / 2, 7 - font_height(f) / 2 + font_ascent(f), (RGB){0, 0, 0}, t, -1);
	}
	dcopy(tbuf.pm, tray_win, draw_gc(), 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, 0);
}

static void dock(void) { ui_tray_dock(tray_win); }

/* ---------- what the quick actions act on ---------- */

static void launch(const char *const argv[])
{
	sys_spawn((char *const *)argv);
}


/* whether the sound's muted, asked of pactl without waiting for it (a sound server that hangs would hang the panel) */
static int mute_fd = -1;
static pid_t mute_pid;
static char mute_out[64];
static size_t mute_got;

static void panel_draw(void);

static void mute_read(void *arg)
{
	(void)arg;
	ssize_t r = read(mute_fd, mute_out + mute_got, sizeof mute_out - 1 - mute_got);
	if (r > 0)
		mute_got += (size_t)r;
	if ((r < 0 && (errno == EINTR || errno == EAGAIN)) || (r > 0 && mute_got < sizeof mute_out - 1))
		return;
	ui_unwatch(mute_fd);
	close(mute_fd);
	mute_fd = -1;
	mute_out[mute_got] = 0;
	int status = 0;
	while (waitpid(mute_pid, &status, 0) < 0 && errno == EINTR)
		;
	tile_ok[T_MUTE] = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	tile_on[T_MUTE] = tile_ok[T_MUTE] && strstr(mute_out, "yes") != NULL;
	panel_draw();
}

static void mute_ask(void)
{
	int fd[2];
	if (mute_fd >= 0 || pipe2(fd, O_CLOEXEC | O_NONBLOCK) != 0)
		return;
	pid_t p = fork();
	if (p == 0) {
		dup2(fd[1], 1);
		int nul = open("/dev/null", O_WRONLY);
		if (nul >= 0) {
			dup2(nul, 2);
			if (nul > 2)
				close(nul);
		}
		setenv("LC_ALL", "C", 1);
		execlp("pactl", "pactl", "get-sink-mute", "@DEFAULT_SINK@", (char *)NULL);
		_exit(127);
	}
	close(fd[1]);
	if (p < 0) {
		close(fd[0]);
		return;
	}
	mute_fd = fd[0], mute_pid = p, mute_got = 0;
	ui_watch(mute_fd, mute_read, NULL);
}

static void read_backlight(void)
{
	bright_max = -1;
	DIR *d = opendir("/sys/class/backlight");
	struct dirent *de;
	while (d && (de = readdir(d)) && bright_max <= 0) {
		if (de->d_name[0] == '.')
			continue;
		char p[600];
		snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", de->d_name);
		int m = sys_read_int(p);
		if (m > 0) {
			snprintf(bright_name, sizeof bright_name, "%.63s", de->d_name);
			bright_max = m;
			snprintf(p, sizeof p, "/sys/class/backlight/%s/brightness", de->d_name);
			bright_cur = sys_read_int(p);
		}
	}
	if (d)
		closedir(d);
}

/* the Wi-Fi's and Bluetooth's states, as their answers come (a service that hangs doesn't hang the panel) */
enum { Q_WIFI_HW, Q_WIFI };
static int wifi_hw, wifi_on;
static char bt_path[128];   /* (the first Bluetooth adapter: hci0, but another number once it's been unplugged and back) */

/* BlueZ's objects: the first adapter among them, and whether it's on */
static int got_adapter(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	int on = 0;
	*bt_path = 0;
	if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}") > 0)
		while (!*bt_path && sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0) {
			const char *path, *iface, *key;
			if (sd_bus_message_read(m, "o", &path) < 0 || sd_bus_message_enter_container(m, 'a', "{sa{sv}}") < 0)
				break;
			while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
				if (sd_bus_message_read(m, "s", &iface) < 0)
					break;
				if (*bt_path || strcmp(iface, "org.bluez.Adapter1"))
					sd_bus_message_skip(m, "a{sv}");
				else {
					snprintf(bt_path, sizeof bt_path, "%s", path);
					sd_bus_message_enter_container(m, 'a', "{sv}");
					while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
						if (sd_bus_message_read(m, "s", &key) < 0)
							break;
						if (strcmp(key, "Powered") || sd_bus_message_read(m, "v", "b", &on) < 0)
							sd_bus_message_skip(m, "v");
						sd_bus_message_exit_container(m);
					}
					sd_bus_message_exit_container(m);
				}
				sd_bus_message_exit_container(m);
			}
			sd_bus_message_exit_container(m);
			sd_bus_message_exit_container(m);
		}
	tile_ok[T_BT] = *bt_path != 0, tile_on[T_BT] = on;
	panel_draw();
	return 1;
}

static int got_state(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)err;
	int q = (int)(intptr_t)ud, v = 0;
	int ok = !sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "v", "b", &v) > 0;
	if (q == Q_WIFI_HW)
		wifi_hw = ok && v;
	else
		wifi_on = ok && v;
	tile_ok[T_WIFI] = wifi_hw, tile_on[T_WIFI] = wifi_hw && wifi_on;
	panel_draw();
	return 1;
}

static void ask_state(int q, const char *dest, const char *path, const char *iface, const char *prop)
{
	sd_bus *b = bus_system();
	if (b && sd_bus_call_method_async(b, NULL, dest, path, "org.freedesktop.DBus.Properties", "Get", got_state,
	                                  (void *)(intptr_t)q, "ss", iface, prop) >= 0)
		bus_kick();
}

static void read_states(void)
{
	ask_state(Q_WIFI_HW, "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
	          "org.freedesktop.NetworkManager", "WirelessHardwareEnabled");
	ask_state(Q_WIFI, "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
	          "org.freedesktop.NetworkManager", "WirelessEnabled");
	sd_bus *b = bus_system();
	if (b && sd_bus_call_method_async(b, NULL, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects",
	                                  got_adapter, NULL, "") >= 0)
		bus_kick();
	mute_ask();
	tile_ok[T_DND] = tile_ok[T_AWAKE] = tile_ok[T_NET] = tile_ok[T_SHOT] = tile_ok[T_SETTINGS] = 1;
	tile_on[T_DND] = dnd;
	tile_on[T_AWAKE] = keepawake_on();
	read_backlight();
}

static void set_done(const char *error, void *arg)
{
	(void)arg;
	if (error && panel)   /* (it wasn't changed: the tiles as things are) */
		read_states();
}

static void dnd_save(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "notifications", "do_not_disturb", dnd);
	config_save(c, path);
	config_free(c);
}

static void panel_close(void);

static void tile_clicked(int t)
{
	switch (t) {
	case T_WIFI:   /* (NetworkManager asks polkit; the user's own session is allowed it) */
		tile_on[t] = !tile_on[t];
		bus_call_async("org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager", "org.freedesktop.DBus.Properties",
		               "Set", set_done, NULL, "ssv", "org.freedesktop.NetworkManager", "WirelessEnabled", "b", tile_on[t]);
		break;
	case T_BT:
		tile_on[t] = !tile_on[t];
		bus_call_async("org.bluez", bt_path, "org.freedesktop.DBus.Properties", "Set", set_done, NULL, "ssv",
		               "org.bluez.Adapter1", "Powered", "b", tile_on[t]);
		break;
	case T_MUTE: {
		tile_on[t] = !tile_on[t];
		const char *const argv[] = {"pactl", "set-sink-mute", "@DEFAULT_SINK@", tile_on[t] ? "1" : "0", NULL};
		launch(argv);
		break;
	}
	case T_DND:
		dnd = tile_on[t] = !tile_on[t];
		dnd_save();
		tray_draw();
		break;
	case T_AWAKE:
		keepawake_set(!tile_on[t], 0);
		break;
	case T_NET: {
		const char *const argv[] = {"deskpad-connections", "network", NULL};
		panel_close();
		launch(argv);
		break;
	}
	case T_SHOT: {
		const char *const argv[] = {"deskpad-screenshot", "--full", NULL};
		panel_close();
		launch(argv);
		break;
	}
	case T_SETTINGS: {
		const char *const argv[] = {"deskpad-control", NULL};
		panel_close();
		launch(argv);
		break;
	}
	}
}

static void set_brightness(int v)
{
	if (bright_max <= 0)
		return;
	v = v < bright_max / 20 ? bright_max / 20 : v > bright_max ? bright_max : v;   /* (never all the way dark) */
	if (v == bright_cur)
		return;
	bright_cur = v;
	bus_call_async("org.freedesktop.login1", "/org/freedesktop/login1/session/auto", "org.freedesktop.login1.Session",
	               "SetBrightness", set_done, NULL, "ssu", "backlight", bright_name, (uint32_t)v);
}

/* ---------- the panel ---------- */

static const char *tile_label(int t)
{
	static const char *const labels[NTILES] = {N_("Wi-Fi"), N_("Bluetooth"), N_("Mute"), N_("Do Not Disturb"),
	                                           N_("Keep Awake"), N_("Network"), N_("Screenshot"), N_("All Settings")};
	return _(labels[t]);
}

static const char *tile_icon(int t)
{
	static const char *const icons[NTILES] = {"network-wireless", "bluetooth", "audio-volume-muted", "notifications-disabled",
	                                          "deskpad-awake", "preferences-system-network", "camera-photo", "preferences-system"};
	return icons[t];
}

/* where things are, panel-relative: the list's area, the tiles, the brightness bar */
static int tiles_rows(void)
{
	return (NTILES + 3) / 4;
}

static int quick_h(void)
{
	return 22 + tiles_rows() * (TILE_H + TILE_GAP) + (bright_max > 0 ? 34 : 0) + PAD;
}

static void tile_rect(int t, int *x, int *y)
{
	int top = ph - quick_h() + 22;
	*x = PAD + (t % 4) * (TILE_W + TILE_GAP);
	*y = top + (t / 4) * (TILE_H + TILE_GAP);
}

static void bright_rect(int *x, int *y, int *w)
{
	*x = PAD + 26, *y = ph - PAD - 24, *w = pw - 2 * PAD - 26;
}

static int body_lines(const char *s, int maxw, BFont *f, int max, const char **starts, int *lens)
{
	int n = 0;
	const char *p = s;
	while (*p && n < max) {
		int fit = 0, last_sp = -1, len = (int)strcspn(p, "\n");
		for (int k = 1; k <= len; k++) {
			if (k < len && (p[k] & 0xc0) == 0x80)   /* (inside a character) */
				continue;
			if (font_width(f, p, k) > maxw)
				break;
			fit = k;
			if (p[k - 1] == ' ' || font_break_before(p, k))   /* (or between Chinese/Japanese characters) */
				last_sp = k;
		}
		if (!fit && len) {   /* (not even one letter fits: it goes alone) */
			fit = 1;
			while (fit < len && (p[fit] & 0xc0) == 0x80)
				fit++;
		}
		int take = fit < len && last_sp > 0 ? last_sp : fit;
		starts[n] = p, lens[n] = take;
		n++;
		p += take;
		while (*p == ' ' || *p == '\n')
			p++;
	}
	return n;
}

/* a card's text: beside the icon, short of the X (and of the time, on its first line) */
static int text_w(void)
{
	return pw - 2 * PAD - 2 * CARD_GAP - 48 - 26;
}

static int card_h(const Hist *h)
{
	BFont *f = ui_font(0);
	const char *st[BODY_LINES];
	int ln[BODY_LINES], n = *h->body ? body_lines(h->body, text_w(), f, BODY_LINES, st, ln) : 0;
	return 8 + 14 + 16 + n * font_height(f) + 8;
}

static void time_text(time_t t, char *out, size_t n)
{
	struct tm tm, now;
	time_t nw = time(NULL);
	localtime_r(&t, &tm);
	localtime_r(&nw, &now);
	if (tm.tm_year == now.tm_year && tm.tm_yday == now.tm_yday)
		i18n_clock(out, n, &tm, clock_24h);   /* (as the taskbar's clock has it) */
	else
		strftime(out, n, "%x", &tm);
}

static void panel_draw(void)
{
	if (!panel)
		return;
	surface_ensure(&pbuf, pw, ph);
	Pixmap d = pbuf.pm;
	BFont *f = ui_font(0), *b = ui_font(1);
	fill(d, 0, 0, pw, ph, C_FACE);
	bevel(d, 0, 0, pw, ph, BEVEL_WINDOW);
	/* the heading */
	font_draw(b, &pbuf, PAD, PAD + font_ascent(b), C_TEXT, _("Notifications"), -1);
	const char *clear = _("Clear All");
	int cw = font_width(f, clear, -1);
	font_draw(f, &pbuf, pw - PAD - cw, PAD + font_ascent(f), nhist ? (RGB){0, 0, 200} : C_GRAYTEXT, clear, -1);
	if (nhist)
		line(d, pw - PAD - cw, PAD + font_ascent(f) + 2, pw - PAD, PAD + font_ascent(f) + 2, (RGB){0, 0, 200});
	/* the list */
	int lx = PAD, ly = PAD + 24, lw = pw - 2 * PAD;
	list_h = ph - quick_h() - ly - 8;
	fill(d, lx, ly, lw, list_h, C_FACE);
	bevel(d, lx - 2, ly - 2, lw + 4, list_h + 4, BEVEL_SUNKEN);
	draw_clip(&pbuf, lx, ly, lw, list_h);
	fill(d, lx, ly, lw, list_h, (RGB){128, 128, 128});
	content_h = CARD_GAP;
	for (int i = 0; i < nhist; i++)
		content_h += card_h(&hist[i]) + CARD_GAP;
	if (scroll > content_h - list_h)
		scroll = content_h - list_h > 0 ? content_h - list_h : 0;
	if (!nhist) {
		const char *t = _("No new notifications");
		font_draw(f, &pbuf, lx + (lw - font_width(f, t, -1)) / 2, ly + 30, C_HILIGHT, t, -1);
	}
	int y = ly + CARD_GAP - scroll;
	for (int i = 0; i < nhist; i++) {
		const Hist *h = &hist[i];
		int ch = card_h(h), cx = lx + CARD_GAP, cwid = lw - 2 * CARD_GAP;
		if (y + ch >= ly && y < ly + list_h) {
			fill(d, cx, y, cwid, ch, i == hover_card ? (RGB){255, 255, 225} : C_WINDOW);
			XSetForeground(dpy, draw_gc(), pixel(C_SHADOW));
			drect(d, draw_gc(), cx, y, cwid - 1, ch - 1);
			Picture p = *h->icon ? icons_lookup(h->icon, 32) : 0;
			if (!p)
				p = icons_lookup("dialog-information", 32);
			if (p)
				icons_draw(&pbuf, p, cx + 8, y + 8, 32);
			int tx = cx + 48, tw = text_w();
			char when[32];
			time_text(h->when, when, sizeof when);
			int ww = font_width(f, when, -1);
			font_draw_fit(f, &pbuf, tx, y + 8 + font_ascent(f), tw - ww - 8, C_GRAYTEXT, *h->app ? h->app : _("Notification"));
			font_draw(f, &pbuf, cx + cwid - 26 - ww, y + 8 + font_ascent(f), C_GRAYTEXT, when, -1);
			font_draw_fit(b, &pbuf, tx, y + 8 + 14 + font_ascent(b), tw, C_TEXT, h->title);
			const char *st[BODY_LINES];
			int ln[BODY_LINES], n = *h->body ? body_lines(h->body, tw, f, BODY_LINES, st, ln) : 0;
			for (int k = 0; k < n; k++)
				font_draw(f, &pbuf, tx, y + 8 + 30 + k * font_height(f) + font_ascent(f), C_TEXT, st[k], ln[k]);
			/* its X */
			RGB xc = i == hover_card && hover_x ? C_TEXT : C_SHADOW;
			int xx = cx + cwid - 16, xy = y + 8;
			line(d, xx, xy, xx + 7, xy + 7, xc), line(d, xx + 1, xy, xx + 8, xy + 7, xc);
			line(d, xx + 7, xy, xx, xy + 7, xc), line(d, xx + 8, xy, xx + 1, xy + 7, xc);
		}
		y += ch + CARD_GAP;
	}
	draw_unclip(&pbuf);
	/* the quick actions */
	int qy = ph - quick_h();
	line(d, PAD, qy, pw - PAD, qy, C_SHADOW);
	line(d, PAD, qy + 1, pw - PAD, qy + 1, C_HILIGHT);
	font_draw(b, &pbuf, PAD, qy + 6 + font_ascent(b), C_TEXT, _("Quick actions"), -1);
	for (int t = 0; t < NTILES; t++) {
		int x, ty;
		tile_rect(t, &x, &ty);
		int on = tile_on[t] && t <= T_AWAKE, down = pressed_tile == t && hover_tile == t;
		fill(d, x, ty, TILE_W, TILE_H, on ? C_SELECT : C_FACE);
		bevel(d, x, ty, TILE_W, TILE_H, on || down ? BEVEL_PRESSED : BEVEL_RAISED);
		const char *l = tile_label(t);
		int lw2 = font_width(f, l, -1), cut = -1;
		if (lw2 > TILE_W - 6)   /* (too wide: two lines, broken at the last space that fits) */
			for (const char *sp = l; (sp = strchr(sp, ' ')); sp++)
				if (font_width(f, l, (int)(sp - l)) <= TILE_W - 6)
					cut = (int)(sp - l);
		Picture p = icons_lookup(tile_icon(t), 24);
		int off = down ? 1 : 0, two = cut > 0 ? 6 : 0;
		if (p)
			icons_draw(&pbuf, p, x + (TILE_W - 24) / 2 + off, ty + 7 - two / 2 + off, 24);
		RGB tc = !tile_ok[t] ? C_GRAYTEXT : on ? C_SELTEXT : C_TEXT;
		if (cut > 0) {
			int w1 = font_width(f, l, cut);
			font_draw(f, &pbuf, x + (TILE_W - w1) / 2 + off, ty + TILE_H - 8 + two / 2 - font_height(f) + off, tc, l, cut);
			l += cut + 1;
			lw2 = font_width(f, l, -1);
		}
		font_draw_fit(f, &pbuf, x + (lw2 < TILE_W - 6 ? (TILE_W - lw2) / 2 : 3) + off, ty + TILE_H - 8 + two / 2 + off,
		              TILE_W - 6, tc, l);
	}
	if (bright_max > 0) {   /* the brightness: a sun, then the bar */
		int bx, by, bw;
		bright_rect(&bx, &by, &bw);
		Picture p = icons_lookup("display-brightness", 16);
		if (p)
			icons_draw(&pbuf, p, PAD, by + 2, 16);
		else {
			XSetForeground(dpy, draw_gc(), pixel((RGB){230, 180, 0}));
			darc(d, draw_gc(), PAD + 3, by + 5, 10, 10, 0, 360 * 64, 1);
		}
		fill(d, bx, by + 9, bw, 4, C_WINDOW);
		bevel(d, bx, by + 8, bw, 6, BEVEL_SUNKEN);
		int kx = bx + (int)((long long)(bw - 11) * bright_cur / bright_max);
		fill(d, kx, by, 11, 22, C_FACE);
		bevel(d, kx, by, 11, 22, BEVEL_RAISED);
	}
	dcopy(d, panel, draw_gc(), 0, 0, pw, ph, 0, 0);
}

/* the work area's bottom (the taskbar's top), and right */
static void work_area(int *right, int *bottom)
{
	int sw, sh;
	ui_screen_size(&sw, &sh);
	*right = sw, *bottom = sh - 30;
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, root, a_workarea, 0, 4, False, XA_CARDINAL, &type, &fmt, &n, &after, &data) == Success &&
	    data && fmt == 32 && n >= 4) {
		long *v = (long *)data;
		*right = dlx((int)(v[0] + v[2])), *bottom = dlx((int)(v[1] + v[3]));
	}
	if (data)
		XFree(data);
}

static void read_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	dnd = config_bool(c, "notifications", "do_not_disturb", 0);
	clock_24h = config_bool(c, "taskbar", "clock_24h", 1);
	config_free(c);
}

static void panel_open(void)
{
	read_settings();   /* (the clock's may have changed since) */
	read_states();
	int right, bottom;
	work_area(&right, &bottom);
	pw = PANEL_W;
	ph = bottom;
	px = right - pw, py = 0;
	scroll = 0;
	hover_card = hover_tile = pressed_tile = pressed_card = -1;
	pressed_clear = 0;
	dragging_bright = 0;   /* (closed by Escape while it was held: let go of) */
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask;
	panel = XCreateWindow(dpy, root, dpx(px), dpx(py), (unsigned)dpx(pw), (unsigned)dpx(ph), 0, CopyFromParent, InputOutput, CopyFromParent,
	                      CWOverrideRedirect | CWEventMask, &a);
	XClassHint ch = {"deskpad-actioncenter", "Deskpad"};
	XSetClassHint(dpy, panel, &ch);
	XMapRaised(dpy, panel);
	/* (as a menu does: a click anywhere else closes it, and keys come here) */
	XGrabPointer(dpy, panel, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
	             None, None, CurrentTime);
	XGrabKeyboard(dpy, panel, False, GrabModeAsync, GrabModeAsync, CurrentTime);
	if (unread) {
		unread = 0;
		save();
		tray_draw();
	}
	panel_draw();
}

static void panel_close(void)
{
	shot_wait = 0;
	if (!panel)
		return;
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	XDestroyWindow(dpy, panel);
	panel = None;
	surface_free(&pbuf);
	XFlush(dpy);
}

/* what's at (x, y), panel-relative: a card (and whether its X), a tile, the brightness bar, Clear All */
enum { AT_NONE, AT_CARD, AT_TILE, AT_BRIGHT, AT_CLEAR };

static int at(int x, int y, int *which, int *on_x)
{
	*which = -1, *on_x = 0;
	BFont *f = ui_font(0);
	int cw = font_width(f, _("Clear All"), -1);
	if (y >= PAD - 2 && y < PAD + font_height(f) + 2 && x >= pw - PAD - cw && x < pw - PAD)
		return AT_CLEAR;
	int lx = PAD, ly = PAD + 24, lw = pw - 2 * PAD;
	if (x >= lx && x < lx + lw && y >= ly && y < ly + list_h) {
		int cy = ly + CARD_GAP - scroll;
		for (int i = 0; i < nhist; i++) {
			int ch = card_h(&hist[i]);
			if (y >= cy && y < cy + ch && x >= lx + CARD_GAP && x < lx + lw - CARD_GAP) {
				*which = i;
				*on_x = x >= lx + lw - CARD_GAP - 22 && y < cy + 22;
				return AT_CARD;
			}
			cy += ch + CARD_GAP;
		}
		return AT_NONE;
	}
	for (int t = 0; t < NTILES; t++) {
		int tx, ty;
		tile_rect(t, &tx, &ty);
		if (x >= tx && x < tx + TILE_W && y >= ty && y < ty + TILE_H) {
			*which = t;
			return AT_TILE;
		}
	}
	if (bright_max > 0) {
		int bx, by, bw;
		bright_rect(&bx, &by, &bw);
		if (x >= bx - 6 && x < bx + bw + 6 && y >= by && y < by + 22)
			return AT_BRIGHT;
	}
	return AT_NONE;
}

static void bright_to(int x)
{
	int bx, by, bw;
	bright_rect(&bx, &by, &bw);
	set_brightness((int)((long long)(x - bx - 5) * bright_max / (bw - 11 > 0 ? bw - 11 : 1)));
	panel_draw();
}

static void remove_card(int i)
{
	if (i < 0 || i >= nhist)
		return;
	drop_card(i);
	save();
}

static int panel_event(XEvent *e)
{
	switch (e->type) {
	case Expose:
		if (e->xexpose.window == panel && !e->xexpose.count)
			panel_draw();
		return 1;
	case KeyPress: {
		if (XLookupKeysym(&e->xkey, 0) == XK_Escape) {
			panel_close();
			return 1;
		}
		/* a screenshot's keys (the panel has them all while it's open): the panel kept up for it, its grabs given
		   up so the screenshot can take its own; it closes once the screen's been read */
		HotKey hk[HK_MAX];
		const HotKey *h = hotkey_find(hk, hotkeys_load(hk, HK_MAX), &e->xkey);
		if (h && hotkey_is_screenshot(h->action)) {
			const char *argv[5] = {"deskpad-screenshot", NULL, NULL, NULL, NULL};
			int argc = 1;
			if (h->action == HK_SHOT_SAVE) {
				argv[argc++] = "--full";
				argv[argc++] = "--save";
				argv[argc++] = "--copy";
			} else if (h->action == HK_SHOT_COPY) {
				argv[argc++] = "--full";
				argv[argc++] = "--copy";
			} else if (h->action == HK_SHOT_FULL) {
				argv[argc++] = "--full";
			} else if (h->action == HK_SHOT_WINDOW) {
				argv[argc++] = "--window";
			} else {
				argv[argc++] = "--region";
			}
			XUngrabPointer(dpy, CurrentTime);
			XUngrabKeyboard(dpy, CurrentTime);
			shot_wait = 1;
			launch(argv);
		}
		return 1;
	}
	case MotionNotify: {
		int x = e->xmotion.x_root - px, y = e->xmotion.y_root - py, which, onx;
		if (dragging_bright) {
			bright_to(x);
			return 1;
		}
		int what = at(x, y, &which, &onx);
		int hc = what == AT_CARD ? which : -1, hx = what == AT_CARD && onx, ht = what == AT_TILE ? which : -1;
		if (hc != hover_card || hx != hover_x || ht != hover_tile) {
			hover_card = hc, hover_x = hx, hover_tile = ht;
			panel_draw();
		}
		return 1;
	}
	case ButtonPress: {
		int x = e->xbutton.x_root - px, y = e->xbutton.y_root - py, which, onx;
		if (x < 0 || y < 0 || x >= pw || y >= ph) {   /* (outside: closed, as a menu is) */
			panel_close();
			return 1;
		}
		if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {
			scroll += e->xbutton.button == Button4 ? -40 : 40;
			scroll = scroll < 0 ? 0 : scroll;
			panel_draw();
			return 1;
		}
		int what = at(x, y, &which, &onx);
		if (e->xbutton.button != Button1)   /* (nothing's pressed by the others: the right one's work is done as it's let go) */
			return 1;
		if (what == AT_TILE && tile_ok[which])
			pressed_tile = which;
		else if (what == AT_CARD)
			pressed_card = which, pressed_x = onx;
		else if (what == AT_CLEAR)
			pressed_clear = 1;
		else if (what == AT_BRIGHT) {
			dragging_bright = 1;
			bright_to(x);
		}
		panel_draw();
		return 1;
	}
	case ButtonRelease: {
		int x = e->xbutton.x_root - px, y = e->xbutton.y_root - py, which, onx;
		if (dragging_bright) {   /* (the wheel's and the others': not what let go of it) */
			dragging_bright = e->xbutton.button != Button1;
			return 1;
		}
		if (e->xbutton.button != Button1) {
			int what = e->xbutton.button == Button3 ? at(x, y, &which, &onx) : AT_NONE;
			if (what == AT_CARD) {   /* (a right-click on a notification: it goes) */
				remove_card(which);
				hover_card = -1;
				panel_draw();
			} else if (what == AT_TILE && which == T_AWAKE) {   /* (for how long: a menu, in the panel's place) */
				panel_close();
				keepawake_menu(e->xbutton.x_root, e->xbutton.y_root);
			}
			return 1;
		}
		int what = at(x, y, &which, &onx), was = pressed_tile, card = pressed_card, clear = pressed_clear;
		pressed_tile = pressed_card = -1, pressed_clear = 0;
		if (what == AT_CLEAR && clear) {
			while (nhist)
				drop_card(nhist - 1);
			save();
		} else if (what == AT_CARD && which == card && onx == pressed_x) {
			uint32_t id = hist[which].id;
			remove_card(which);   /* (clicked: it's been seen to; its program's action, if it still listens) */
			hover_card = -1;
			if (!onx && id && invoke_live && invoke_live(id) == 0) {
				panel_close();
				return 1;
			}
		} else if (what == AT_TILE && which == was) {
			tile_clicked(which);
			if (!panel)
				return 1;
		}
		panel_draw();
		return 1;
	}
	}
	return 1;
}

/* ---------- main.c's side ---------- */

void center_start(int (*invoke)(uint32_t id))
{
	dpy = ui_display();
	root = DefaultRootWindow(dpy);
	invoke_live = invoke;
	char name[40];
	snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
	a_tray_sel = XInternAtom(dpy, name, False);
	a_manager = XInternAtom(dpy, "MANAGER", False);
	a_xembed_info = XInternAtom(dpy, "_XEMBED_INFO", False);
	a_workarea = XInternAtom(dpy, "_NET_WORKAREA", False);
	read_settings();
	load();
	XSetWindowAttributes a = {0};
	a.background_pixel = pixel(C_FACE);
	a.event_mask = ExposureMask | ButtonPressMask | StructureNotifyMask;
	tray_win = XCreateWindow(dpy, root, 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, CopyFromParent, InputOutput, CopyFromParent,
	                         CWBackPixel | CWEventMask, &a);
	long info[2] = {0, 1};   /* (XEmbed version 0, mapped) */
	XChangeProperty(dpy, tray_win, a_xembed_info, a_xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);
	XClassHint ch = {"deskpad-actioncenter", "Deskpad"};   /* (by the clock: the taskbar knows it by this) */
	XSetClassHint(dpy, tray_win, &ch);
	XStoreName(dpy, tray_win, _("Action Center"));
	/* (a tray coming along announces itself on the root; a screenshot taken, there too) */
	XWindowAttributes ra;   /* (added to what the battery's icon asked for: one connection, one mask) */
	XGetWindowAttributes(dpy, root, &ra);
	XSelectInput(dpy, root, ra.your_event_mask | StructureNotifyMask | PropertyChangeMask);
	a_shot_taken = XInternAtom(dpy, SCREENSHOT_TAKEN, False);
	dock();
}

int center_dnd(void)
{
	return dnd;
}

void center_add(uint32_t id, const char *app, const char *title, const char *body, const char *icon)
{
	int again = 0;   /* (an update of one not seen yet: counted already) */
	for (int i = 0; id && i < nhist; i++)   /* (one that replaces another: in its place, at the top) */
		if (hist[i].id == id) {
			drop_card(i);
			again = i < unread;   /* (the unread ones: the newest, at the top) */
			break;
		}
	add(id, time(NULL), app, title, body, icon);
	if (!panel && !again) {
		unread = unread < MAX_HIST ? unread + 1 : unread;
		tray_draw();
	}
	if (!save_due) {
		save_due = 1;
		ui_timer(1000, save_later, NULL);
	}
	if (panel)
		panel_draw();
}

void center_gone(uint32_t id)   /* (its balloon closed: a click on it in the list has nothing to call) */
{
	for (int i = 0; i < nhist; i++)
		if (hist[i].id == id)
			hist[i].id = 0;
}

void center_awake_changed(void)
{
	tile_on[T_AWAKE] = keepawake_on();
	panel_draw();   /* (nothing, when it isn't open) */
}

int center_has_picture(const char *name)
{
	for (int i = 0; i < nhist; i++)
		if (!strcmp(hist[i].icon, name))
			return 1;
	return 0;
}

int center_event(XEvent *e)
{
	if (!dpy)
		return 0;
	if (e->type == ClientMessage && e->xclient.message_type == a_manager && (Atom)e->xclient.data.l[1] == a_tray_sel) {
		dock();
		return 0;   /* (the others in this program dock too) */
	}
	if (e->type == PropertyNotify && e->xproperty.window == root && e->xproperty.atom == a_shot_taken) {
		if (shot_wait)
			panel_close();
		return 0;   /* (the others in this program may want root's properties too) */
	}
	if (panel && (e->xany.window == panel || e->type == ButtonPress || e->type == ButtonRelease || e->type == MotionNotify ||
	              e->type == KeyPress))
		return panel_event(e);
	if (e->xany.window != tray_win)
		return 0;
	if (e->type == Expose && !e->xexpose.count)
		tray_draw();
	else if (e->type == ReparentNotify && e->xreparent.parent == root)   /* (the tray went away: hidden until another) */
		XUnmapWindow(dpy, tray_win);
	else if (e->type == ButtonPress && (e->xbutton.button == 1 || e->xbutton.button == 3)) {
		if (panel)
			panel_close();
		else
			panel_open();
	}
	return 1;
}
