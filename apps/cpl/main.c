/* deskpad-control: the Control Panel window, a folder of applets (as in Windows 2000), each opening
 * its Properties sheet. `deskpad-control <applet>` opens one straight away (display, taskbar...).
 *
 * The window opens on the categories (as Windows XP's did): ten of them, each with the items in it, a click on
 * one showing them. "Switch to Classic View" in the left pane gives the plain folder of every applet instead,
 * remembered in deskpad.conf ([control] view = category or classic). The box beside the address looks through
 * the items' names, descriptions and a few more words as it's typed in. */
#include "cpl.h"
#include "folderopts.h"
#include "applets.h"
#include "icons.h"

#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANE_W 190     /* the description pane on the left (Windows 2000's "web view") */
#define MENU_H 20
#define TBAR_H 32      /* the toolbar: Back, Forward, Up */
#define ADDR_H 28      /* the address and the search box */
#define STATUS_H 20
#define HEAD_H 58      /* over the icons: the category's name (or what was searched for) */
#define MAX_IN_CAT 24

typedef struct {
	const char *name, *id, *description;
	int glyph;   /* (G_THEME: the icon's picture instead) */
	void (*open)(void);
	const char *icon;
} Applet;

/* Network Connections and Bluetooth Devices: deskpad-connections' own windows */
static void network_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-connections", "network", NULL});
}

static void bluetooth_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-connections", "bluetooth", NULL});
}

/* Firewall and Security Center: programs of their own */
static void firewall_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-firewall", NULL});
}

static void programs_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-programs", NULL});
}

static void fonts_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-fonts", NULL});
}

static void security_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-security", NULL});
}

static void folders_applet_open(void)   /* (the same sheet as Explorer's Tools > Folder Options) */
{
	folderopts_open(0, NULL);
}

/* Accessibility Options' own two: programs, not applets (so not in the classic view, nor the Start menu's) */
static void magnifier_open(void)
{
	sys_spawn((char *const[]){"deskpad-magnifier", NULL});
}

static void osk_open(void)
{
	sys_spawn((char *const[]){"deskpad-osk", NULL});
}

/* (common/applets.h: the list the Start menu's search shares) */
#define APPLET(name, id, desc, glyph, open, icon) {name, id, desc, glyph, open, icon},
static const Applet items[] = {
	DESKPAD_APPLETS(APPLET)
	{N_("Magnifier"), "magnifier", N_("Show the part of the screen around the pointer bigger, in a window of its own."),
	 G_THEME, magnifier_open, "deskpad-magnifier"},
	{N_("On-Screen Keyboard"), "osk", N_("Type with the mouse or a touch screen, on a keyboard drawn on the screen."),
	 G_THEME, osk_open, "deskpad-osk"},
};
#undef APPLET
#define NITEMS ((int)(sizeof items / sizeof *items))
#define ONE(...) +1
#define NAPPLETS (0 DESKPAD_APPLETS(ONE))   /* (the first NAPPLETS of items: the applets themselves) */

/* more words each is found by, besides its name and description (English ones work in every language) */
static const struct {
	const char *id, *words;
} keywords[] = {
	{"graphics", N_("games Mesa OpenGL Vulkan FreeSync anti-aliasing video card GPU")},
	{"programs", N_("install uninstall remove software packages updates applications")},
	{"admin", N_("services devices log disks events computer management")},
	{"bluetooth", N_("wireless pair headphones headset")},
	{"datetime", N_("clock calendar time zone NTP")},
	{"display", N_("screen monitor resolution wallpaper background screen saver scaling DPI text size colors")},
	{"firewall", N_("network security ports block allow")},
	{"folders", N_("file types associations hidden files extensions open with")},
	{"fonts", N_("typefaces text install font")},
	{"controllers", N_("gamepad joystick DualShock DualSense PlayStation gyro")},
	{"keyboard", N_("layout typing repeat hot keys shortcuts language input")},
	{"mouse", N_("touchpad pointer cursor double-click buttons left-handed")},
	{"network", N_("Wi-Fi wireless ethernet internet LAN VPN IP address")},
	{"power", N_("battery sleep suspend hibernate lid screen off energy")},
	{"printers", N_("print queue CUPS scanner")},
	{"regional", N_("language locale currency numbers date format")},
	{"tasks", N_("schedule cron timer automatic startup")},
	{"security", N_("antivirus virus ClamAV scan malware")},
	{"sounds", N_("audio volume speakers microphone PipeWire sound scheme")},
	{"system", N_("computer hardware about X server startup performance")},
	{"taskbar", N_("Start menu Quick Launch tray notification area clock")},
	{"users", N_("accounts passwords login picture administrator")},
	{"magnifier", N_("zoom enlarge low vision")},
	{"osk", N_("typing touch screen virtual keyboard")},
};

/* the categories (Windows XP's, as far as Deskpad has them), each with its items by id: an item may be in more
   than one (Mouse is hardware, and a help for the hands too). The last one gathers what none of the others has
   (an applet added to applets.h, and not to a category yet), shown only then. */
typedef struct {
	const char *name, *icon, *ids;
	int item[MAX_IN_CAT], n;
} Category;

static Category cats[] = {
	{N_("Appearance and Themes"), "preferences-desktop-theme", "display taskbar folders fonts", {0}, 0},
	{N_("Network and Internet"), "network-workgroup", "network bluetooth firewall", {0}, 0},
	{N_("Add or Remove Programs"), "system-software-install", "programs tasks", {0}, 0},
	{N_("Sounds and Audio Devices"), "multimedia-volume-control", "sounds", {0}, 0},
	{N_("Printers and Other Hardware"), "printer", "printers mouse keyboard controllers graphics", {0}, 0},
	{N_("User Accounts"), "system-users", "users", {0}, 0},
	{N_("Date, Time and Regional Options"), "preferences-system-date", "datetime regional", {0}, 0},
	{N_("Accessibility Options"), "preferences-desktop-accessibility", "magnifier osk display mouse keyboard", {0}, 0},
	{N_("Performance and Maintenance"), "utilities-system-monitor", "system power admin", {0}, 0},
	{N_("Security Center"), "deskpad-security", "security firewall", {0}, 0},
	{N_("Other Control Panel Options"), "preferences-other", "", {0}, 0},
};
#define NCATS ((int)(sizeof cats / sizeof *cats))
static int ncats_shown;   /* (the last one only when it has something) */

/* where the window is: the categories, one of them, or every applet (a search shows over any of them) */
enum { V_HOME, V_CATEGORY, V_CLASSIC };
typedef struct {
	int view, cat;
} Place;
#define MAX_HISTORY 32
static Place here, back_stack[MAX_HISTORY], fwd_stack[MAX_HISTORY];
static int nback, nfwd;

static UiWindow *win;
static Widget *menubar, *toolbar, *addr_label, *addr, *sbox, *frame, *pane, *home, *head, *list, *status;
static const Applet *shown[NITEMS];   /* (the list's items, in its order) */
static int nshown;
static BFont *title_font, *name_font;
static Cursor hand;

/* the web view's colours: links as Windows' were (darker on the face's blue, lit when pointed at) */
static const RGB link_c = {0x0a, 0x24, 0x6a}, link_hot = {0x2a, 0x56, 0xc6}, soft_text = {0x50, 0x50, 0x50},
                 dark_text = {0x40, 0x40, 0x40}, tile_edge = {0xa6, 0xca, 0xf0}, tile_face = {0xf1, 0xf5, 0xfb};

Config *cpl_deskpad_config(char *path, size_t n)
{
	config_path(path, n, "deskpad.conf");
	return config_load(path);
}

static int searching(void)
{
	return sbox && sbox->text[0];
}

static void apply_view(void);

/* ---------- small drawing helpers ---------- */

static void underline(Surface *s, int x, int base, int w, RGB c)
{
	line(s->pm, x, base + 2, x + w - 1, base + 2, c);
}

/* text word-wrapped to maxw from y (its top), lh a line (under: each line underlined, a link pointed at); the y
   below it. s NULL: only measured */
static int wrap_text(Surface *s, BFont *f, int x, int y, int maxw, int lh, RGB c, int under, const char *text)
{
	const char *p = text;
	int ended = 0;   /* (a line just drawn: the newline after it only ends it) */
	while (*p) {
		if (*p == '\n') {
			if (!ended)
				y += lh;
			ended = 0;
			p++;
			continue;
		}
		ended = 1;
		int take = 0, last_sp = -1;
		while (p[take] && p[take] != '\n') {
			int next = take + 1;
			while (p[next] && ((unsigned char)p[next] & 0xc0) == 0x80)
				next++;
			if (font_width(f, p, next) > maxw)
				break;
			if (p[take] == ' ')
				last_sp = take;
			take = next;
		}
		if (p[take] && p[take] != '\n' && last_sp > 0)
			take = last_sp;
		else if (take == 0) {
			take = 1;
			while (p[take] && ((unsigned char)p[take] & 0xc0) == 0x80)
				take++;
		}
		if (s) {
			char ln[256];
			snprintf(ln, sizeof ln, "%.*s", take, p);
			font_draw(f, s, x, y + font_ascent(f), c, ln, -1);
			if (under)
				underline(s, x, y + font_ascent(f), font_width(f, ln, -1), c);
		}
		y += lh;
		p += take;
		while (*p == ' ')
			p++;
	}
	return y;
}

/* an item's icon at 32 (or 16): the drawn glyph, or the icon theme's */
static void item_icon(Surface *s, const Applet *a, int x, int y, int size)
{
	Picture p = a->glyph == G_THEME || size != 32 ? icons_lookup(a->icon, size) : 0;
	if (p)
		icons_draw(s, p, x, y, size);
	else if (a->glyph != G_THEME && size == 32)
		glyph_draw(a->glyph, s->pm, x, y);
}

static void cat_icon(Surface *s, int c, int x, int y, int size)
{
	Picture p = icons_lookup(cats[c].icon, size);
	if (p)
		icons_draw(s, p, x, y, size);
	else if (size == 32)
		glyph_draw(G_SYSTEM, s->pm, x, y);
}

static void set_hand(int on)
{
	static int is_on;
	if (on == is_on)
		return;
	is_on = on;
	if (on && !hand)
		hand = XCreateFontCursor(ui_display(), XC_hand2);
	if (on)
		XDefineCursor(ui_display(), win->xwin, hand);
	else
		XUndefineCursor(ui_display(), win->xwin);
}

/* ---------- opening things ---------- */

static void open_item(const Applet *a)
{
	if (a->open)
		a->open();
	else
		ui_message(_(a->name), _("This part of the Control Panel is still being written.\nIt arrives in a later version."));
}

static void see_help(void)
{
	sys_spawn((char *const[]){"deskpad-help", "control-panel", NULL});
}

static void see_taskmgr(void)
{
	sys_spawn((char *const[]){"deskpad-taskmgr", NULL});
}

static void see_devices(void)
{
	sys_spawn((char *const[]){"deskpad-devices", NULL});
}

static void see_cleanup(void)
{
	sys_spawn((char *const[]){"deskpad-cleanup", NULL});
}

static const struct {
	const char *label;
	void (*open)(void);
} see_also[] = {
	{N_("Help and Support"), see_help},
	{N_("Task Manager"), see_taskmgr},
	{N_("Device Manager"), see_devices},
	{N_("Disk Cleanup"), see_cleanup},
};
#define NSEE ((int)(sizeof see_also / sizeof *see_also))

/* ---------- moving about ---------- */

static void save_view(void)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set(c, "control", "view", here.view == V_CLASSIC ? "classic" : "category");
	config_save(c, path);
	config_free(c);
}

static void clear_search(void)
{
	sbox->text[0] = 0;
	sbox->caret = sbox->scroll = 0;
	sbox->sel_on = sbox->all_selected = 0;
}

/* to another place, the one left remembered for Back (record 0: Back and Forward themselves) */
static void go_to(Place p, int record)
{
	int was_classic = here.view == V_CLASSIC;
	if (record && (p.view != here.view || (p.view == V_CATEGORY && p.cat != here.cat))) {
		if (nback == MAX_HISTORY)
			memmove(back_stack, back_stack + 1, (MAX_HISTORY - 1) * sizeof *back_stack), nback--;
		back_stack[nback++] = here;
		nfwd = 0;
	}
	here = p;
	clear_search();
	if ((here.view == V_CLASSIC) != was_classic)
		save_view();
	if (win->focus == sbox)
		win->focus = NULL;
	apply_view();
}

static void go_back(void)
{
	if (searching()) {   /* (a search is left first: where it was typed is still here) */
		clear_search();
		apply_view();
		return;
	}
	if (!nback)
		return;
	if (nfwd < MAX_HISTORY)
		fwd_stack[nfwd++] = here;
	go_to(back_stack[--nback], 0);
}

static void go_forward(void)
{
	if (!nfwd || searching())
		return;
	if (nback < MAX_HISTORY)
		back_stack[nback++] = here;
	go_to(fwd_stack[--nfwd], 0);
}

static int can_go_up(void)
{
	return searching() || here.view == V_CATEGORY;
}

static void go_up(void)
{
	if (searching()) {
		clear_search();
		apply_view();
	} else if (here.view == V_CATEGORY)
		go_to((Place){V_HOME, 0}, 1);
}

static void switch_view(void)
{
	go_to((Place){here.view == V_CLASSIC ? V_HOME : V_CLASSIC, 0}, 1);
}

/* ---------- the toolbar (as Windows 2000's: flat buttons, raised under the pointer) ---------- */

enum { TB_BACK, TB_FWD, TB_UP, NTB };
static int tb_hover = -1, tb_down = -1;

static int tb_enabled(int i)
{
	switch (i) {
	case TB_BACK: return nback > 0 || searching();
	case TB_FWD: return nfwd > 0 && !searching();
	case TB_UP: return can_go_up();
	}
	return 0;
}

static int tb_width(int i)
{
	if (i == TB_BACK)
		return 4 + 20 + 4 + font_width(ui_font(0), _("Back"), -1) + 6;
	return 4 + 20 + 4;
}

static int tb_x(const Widget *wd, int i)
{
	int x = wd->x + 4;
	for (int k = 0; k < i; k++)
		x += tb_width(k) + (k == TB_FWD ? 0 : 1);
	return x;
}

static int tb_at(const Widget *wd, int x, int y)
{
	if (y < wd->y + 3 || y >= wd->y + 3 + 26)
		return -1;
	for (int i = 0; i < NTB; i++)
		if (x >= tb_x(wd, i) && x < tb_x(wd, i) + tb_width(i))
			return i;
	return -1;
}

static void poly(Drawable d, const XPoint *pt, int n, RGB in, RGB edge)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(in));
	XFillPolygon(dp, d, draw_gc(), (XPoint *)pt, n, Nonconvex, CoordModeOrigin);
	XSetForeground(dp, draw_gc(), pixel(edge));
	XDrawLines(dp, d, draw_gc(), (XPoint *)pt, n, CoordModeOrigin);
}

static void thick(Drawable d, int x1, int y1, int x2, int y2, int w, RGB c)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(c));
	XSetLineAttributes(dp, draw_gc(), (unsigned)w, LineSolid, CapRound, JoinRound);
	XDrawLine(dp, d, draw_gc(), x1, y1, x2, y2);
	XSetLineAttributes(dp, draw_gc(), 0, LineSolid, CapButt, JoinMiter);
}

/* the buttons' pictures, 20 pixels square (Explorer's), greyed when they can't be used */
static void tb_glyph(int i, Drawable d, int x, int y, int on)
{
	const RGB navy = {0x0a, 0x24, 0x6a}, blue = {0x3a, 0x6e, 0xa5}, gold = {0xf2, 0xd3, 0x6e}, brown = {0x8a, 0x6d, 0x1a},
	          gfill = {0xa0, 0xa0, 0xa0}, gedge = {0x70, 0x70, 0x70};
	if (i == TB_BACK || i == TB_FWD) {   /* a block arrow (Forward: Back's, mirrored) */
		int m = i == TB_BACK ? 1 : -1, ox = i == TB_BACK ? x : x + 19;
		XPoint pt[] = {{ox + m * 2, y + 10}, {ox + m * 9, y + 3}, {ox + m * 9, y + 7}, {ox + m * 17, y + 7},
		               {ox + m * 17, y + 13}, {ox + m * 9, y + 13}, {ox + m * 9, y + 17}, {ox + m * 2, y + 10}};
		poly(d, pt, 8, on ? blue : gfill, on ? navy : gedge);
		return;
	}
	XPoint f[] = {{x + 2, y + 5}, {x + 8, y + 5}, {x + 10, y + 7}, {x + 18, y + 7}, {x + 18, y + 17}, {x + 2, y + 17},
	              {x + 2, y + 5}};   /* (Up: a folder, an arrow up on it) */
	poly(d, f, 7, on ? gold : C_FACE, on ? brown : gedge);
	RGB a = on ? navy : gedge;
	thick(d, x + 10, y + 15, x + 10, y + 10, 2, a);
	thick(d, x + 7, y + 12, x + 10, y + 9, 2, a);
	thick(d, x + 13, y + 12, x + 10, y + 9, 2, a);
}

/* a groove across: the shadow's line, the highlight's under it (between the menus, the toolbar and the address) */
static void groove(Pixmap pm, int x, int y, int w)
{
	line(pm, x, y, x + w - 1, y, C_SHADOW);
	line(pm, x, y + 1, x + w - 1, y + 1, C_HILIGHT);
}

static void draw_toolbar(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	groove(pm, wd->x, wd->y, wd->w);
	groove(pm, wd->x, wd->y + wd->h - 2, wd->w);
	int by = wd->y + 3;
	for (int i = 0; i < NTB; i++) {
		int bx = tb_x(wd, i), w = tb_width(i), on = tb_enabled(i), down = on && i == tb_down && i == tb_hover;
		if (down)
			bevel(pm, bx, by, w, 26, BEVEL_THIN_IN);
		else if (on && i == tb_hover)   /* (flat until the pointer is over it) */
			bevel(pm, bx, by, w, 26, BEVEL_THIN_OUT);
		tb_glyph(i, pm, bx + 4 + down, by + 3 + down, on);
		if (i == TB_BACK) {
			BFont *f = ui_font(0);
			int base = by + (26 - font_height(f)) / 2 + font_ascent(f) + down;
			font_draw(f, s, bx + 28 + down, base, on ? C_TEXT : C_GRAYTEXT, _("Back"), -1);
		}
	}
	int sx = tb_x(wd, NTB - 1) + tb_width(NTB - 1) + 4;   /* (a separator after Up, as Explorer's) */
	line(pm, sx, by + 2, sx, by + 23, C_SHADOW);
	line(pm, sx + 1, by + 2, sx + 1, by + 23, C_HILIGHT);
}

static int toolbar_event(Widget *wd, XEvent *e)
{
	switch (e->type) {
	case MotionNotify: {
		int h = tb_at(wd, e->xmotion.x, e->xmotion.y);
		if (h != tb_hover) {
			tb_hover = h;
			ui_damage(wd);
		}
		return 1;
	}
	case LeaveNotify:
		if (tb_hover >= 0) {
			tb_hover = -1;
			ui_damage(wd);
		}
		return 1;
	case ButtonPress:
		if (e->xbutton.button != Button1)
			return 1;
		tb_down = tb_at(wd, e->xbutton.x, e->xbutton.y);
		if (tb_down >= 0 && !tb_enabled(tb_down))
			tb_down = -1;
		tb_hover = tb_down;
		ui_damage(wd);
		return 1;
	case ButtonRelease: {
		int b = tb_down;
		tb_down = -1;
		ui_damage(wd);
		if (b < 0 || b != tb_at(wd, e->xbutton.x, e->xbutton.y))
			return 1;
		if (b == TB_BACK)
			go_back();
		else if (b == TB_FWD)
			go_forward();
		else
			go_up();
		return 1;
	}
	}
	return 0;
}

/* ---------- the address (where the window is: not typed in, the search box beside it is) ---------- */

static void draw_addr(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int ix = wd->x + 4, iy = wd->y + (wd->h - 16) / 2;
	const char *text = _("Control Panel");
	if (here.view == V_CATEGORY) {
		cat_icon(s, here.cat, ix, iy, 16);
		text = _(cats[here.cat].name);
	} else {
		Picture p = icons_lookup("deskpad-control", 16);
		if (p)
			icons_draw(s, p, ix, iy, 16);
	}
	BFont *f = ui_font(0);
	font_draw_fit(f, s, ix + 20, wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f), wd->w - 28, C_TEXT, text);
}

/* ---------- the left pane ---------- */

/* its links, where they were last drawn: Switch to..., then See also's */
enum { L_SWITCH, L_SEE };
static struct {
	int x, y, w, h;
} links[1 + NSEE];
static int pane_hover = -1, pane_down = -1;

static void view_glyph(Surface *s, int classic, int x, int y)
{
	if (classic) {   /* (Classic View's: four little icons) */
		for (int k = 0; k < 4; k++) {
			int sx = x + 2 + (k & 1) * 7, sy = y + 2 + (k >> 1) * 7;
			fill(s->pm, sx, sy, 5, 5, tile_edge);
			XSetForeground(draw_display(), draw_gc(), pixel(link_c));
			XDrawRectangle(draw_display(), s->pm, draw_gc(), sx, sy, 5, 5);
		}
		return;
	}
	for (int k = 0; k < 2; k++) {   /* (Category View's: two of the categories, a picture and its words) */
		int sy = y + 2 + k * 7;
		fill(s->pm, x + 1, sy, 5, 5, tile_edge);
		XSetForeground(draw_display(), draw_gc(), pixel(link_c));
		XDrawRectangle(draw_display(), s->pm, draw_gc(), x + 1, sy, 5, 5);
		line(s->pm, x + 9, sy + 1, x + 14, sy + 1, link_c);
		line(s->pm, x + 9, sy + 4, x + 12, sy + 4, C_SHADOW);
	}
}

static void draw_pane(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	line(s->pm, wd->x + wd->w - 1, wd->y, wd->x + wd->w - 1, wd->y + wd->h - 1, C_FACE);
	draw_clip(s, wd->x, wd->y, wd->w - 1, wd->h);
	int x = wd->x + 12, y = wd->y + 16, maxw = wd->w - 25;
	glyph_draw(G_SYSTEM, s->pm, x, y);   /* (Windows showed the folder's icon here) */
	font_draw(title_font, s, x, y + 32 + 6 + font_ascent(title_font), C_TEXT, _("Control Panel"), -1);
	y += 32 + 12 + font_height(title_font);
	gradient(s, x, y, maxw, 2, C_ACTIVE1, C_WINDOW, 0);   /* (the rule fades out, as in the web view) */
	y += 12;
	BFont *f = ui_font(0), *b = ui_font(1);
	int lh = font_height(f) + 2;
	const Applet *sel = !list->hidden && list->value >= 0 && list->value < nshown ? shown[list->value] : NULL;
	if (sel) {
		y = wrap_text(s, b, x, y, maxw, font_height(b) + 1, C_TEXT, 0, _(sel->name)) + 5;
		y = wrap_text(s, f, x, y, maxw, lh, C_TEXT, 0, _(sel->description));
		if (!sel->open) {
			y += 8;
			font_draw(f, s, x, y + font_ascent(f), C_GRAYTEXT, _("(coming in a later version)"), -1);
			y += lh;
		}
	} else if (here.view == V_HOME && !searching())
		y = wrap_text(s, f, x, y, maxw, lh, C_TEXT, 0,
		              _("Pick a category to see the items in it, or open an item straight from the list under each one."));
	else
		y = wrap_text(s, f, x, y, maxw, lh, C_TEXT, 0,
		              _("Use the settings in Control Panel to personalize your computer.\n\nSelect an item to view its description."));
	/* Switch to Classic View (or back), bold, with its picture (wrapped: in Portuguese it's long) */
	y += 12;
	const char *sw = here.view == V_CLASSIC ? _("Switch to Category View") : _("Switch to Classic View");
	int hot = pane_hover == L_SWITCH, blh = font_height(b) + 1, top = y;
	view_glyph(s, here.view != V_CLASSIC, x, y + (blh - 16) / 2);
	y = wrap_text(s, b, x + 22, y + (16 - blh > 0 ? (16 - blh) / 2 : 0), maxw - 22, blh, hot ? link_hot : link_c, hot, sw);
	if (y < top + 16)
		y = top + 16;
	int one = font_width(b, sw, -1);
	links[L_SWITCH].x = x, links[L_SWITCH].y = top, links[L_SWITCH].w = 22 + (one < maxw - 22 ? one : maxw - 22);
	links[L_SWITCH].h = y - top;
	y += 20;
	/* See also: other places to look after the computer (as many as fit whole: a short window has fewer) */
	int bottom = wd->y + wd->h - 4, step = font_height(f) + 7, head_h = font_height(b) + 4 + 6;
	for (int i = 0; i < NSEE; i++)
		links[L_SEE + i].w = 0;
	if (y + head_h + font_height(f) > bottom) {
		draw_unclip(s);
		return;
	}
	font_draw_fit(b, s, x, y + font_ascent(b), maxw, dark_text, _("See also"));
	y += font_height(b) + 4;
	line(s->pm, x, y, x + maxw - 1, y, C_FACE);
	y += 6;
	for (int i = 0; i < NSEE && y + font_height(f) <= bottom; i++) {
		hot = pane_hover == L_SEE + i;
		int base = y + font_ascent(f);
		int tw = font_draw_fit(f, s, x, base, maxw, hot ? link_hot : link_c, _(see_also[i].label));
		if (hot)
			underline(s, x, base, tw, link_hot);
		links[L_SEE + i].x = x, links[L_SEE + i].y = y - 1;
		links[L_SEE + i].w = tw, links[L_SEE + i].h = font_height(f) + 2;
		y += step;
	}
	draw_unclip(s);
}

static int pane_link_at(int x, int y)
{
	for (int i = 0; i < 1 + NSEE; i++)
		if (links[i].w && x >= links[i].x && x < links[i].x + links[i].w && y >= links[i].y && y < links[i].y + links[i].h)
			return i;
	return -1;
}

static int pane_event(Widget *wd, XEvent *e)
{
	switch (e->type) {
	case MotionNotify: {
		int h = pane_link_at(e->xmotion.x, e->xmotion.y);
		set_hand(h >= 0);
		if (h != pane_hover) {
			pane_hover = h;
			ui_damage(wd);
		}
		return 1;
	}
	case LeaveNotify:
		set_hand(0);
		if (pane_hover >= 0) {
			pane_hover = -1;
			ui_damage(wd);
		}
		return 1;
	case ButtonPress:
		if (e->xbutton.button == Button1)
			pane_down = pane_link_at(e->xbutton.x, e->xbutton.y);
		return 1;
	case ButtonRelease: {
		int l = pane_down;
		pane_down = -1;
		if (l < 0 || l != pane_link_at(e->xbutton.x, e->xbutton.y))
			return 1;
		if (l == L_SWITCH)
			switch_view();
		else
			see_also[l - L_SEE].open();
		return 1;
	}
	}
	return 0;
}

/* ---------- the categories ("Pick a category"): a tile each, two across when there's room ---------- */

typedef struct {
	int x, y, w, h;   /* (in the content, unscrolled: from the widget's top-left) */
	int ntok;
	struct {
		int x, y, w, item;
	} tok[MAX_IN_CAT];
} Tile;
static Tile tiles[NCATS];
static int home_keys;   /* (the arrows used: the dotted focus shown from then on, as Windows 2000 had it) */
static int home_total, home_hover = -1, home_hover_tok = -1, home_focus, home_down = -1, home_down_tok = -1,
           home_on_bar;
static UiBar home_bar = {.line = 24};

/* a category's name, wrapped to w in its bold face (s NULL: measured); its height */
static int tile_name(Surface *s, int c, int x, int y, int w, RGB col, int under)
{
	BFont *f = name_font;
	const char *p = _(cats[c].name);
	int lh = font_height(f), y0 = y;
	while (*p) {   /* (whole words a line; a word too long for one is cut with "...") */
		int take = 0, last_sp = -1;
		while (p[take]) {
			int next = take + 1;
			while (p[next] && ((unsigned char)p[next] & 0xc0) == 0x80)
				next++;
			if (font_width(f, p, next) > w)
				break;
			if (p[take] == ' ')
				last_sp = take;
			take = next;
		}
		if (p[take] && last_sp > 0)
			take = last_sp;
		else if (p[take] && take == 0)
			take = (int)strcspn(p, " ");
		if (s) {
			char ln[256];
			snprintf(ln, sizeof ln, "%.*s", take, p);
			int tw = font_draw_fit(f, s, x, y + font_ascent(f), w, col, ln);
			if (under)
				underline(s, x, y + font_ascent(f), tw, col);
		}
		y += lh;
		p += take;
		while (*p == ' ')
			p++;
	}
	return y - y0;
}

/* where everything goes (and, with s, drawn there): the heading, then the tiles in rows; the content's height */
static int home_walk(Widget *wd, Surface *s, int width)
{
	int pad = 18, y = 16, cols = width - 2 * pad >= 2 * 240 + 16 ? 2 : 1;
	int tw = (width - 2 * pad - (cols - 1) * 16) / cols;
	if (tw < 120)
		tw = 120;
	int ox = wd->x, oy = wd->y - home_bar.first;
	if (s)
		font_draw_fit(title_font, s, ox + pad, oy + y + font_ascent(title_font), width - 2 * pad, link_c,
		              _("Pick a category"));
	y += font_height(title_font) + 12;
	BFont *f = ui_font(0);
	int lh = font_height(f) + 3, comma = font_width(f, ", ", -1);
	for (int r = 0; r * cols < ncats_shown; r++) {
		int row_h = 0;
		for (int k = 0; k < cols && r * cols + k < ncats_shown; k++) {
			int c = r * cols + k;
			Tile *t = &tiles[c];
			t->x = pad + k * (tw + 16), t->y = y, t->w = tw;
			int tx = t->x + 8 + 32 + 10, tr = t->x + tw - 8, ty = y + 8;
			ty += tile_name(NULL, c, tx, ty, tr - tx, link_c, 0) + 3;
			/* its items, one after another with commas, a line broken between them */
			int x = tx;
			t->ntok = 0;
			for (int i = 0; i < cats[c].n; i++) {
				const char *nm = _(items[cats[c].item[i]].name);
				int w = font_width(f, nm, -1), more = i + 1 < cats[c].n;
				if (x > tx && x + w + (more ? comma : 0) > tr)
					x = tx, ty += lh;
				if (w > tr - x)
					w = tr - x;
				t->tok[t->ntok].x = x, t->tok[t->ntok].y = ty, t->tok[t->ntok].w = w;
				t->tok[t->ntok++].item = cats[c].item[i];
				x += w + (more ? comma : 0);
			}
			int text_h = ty + (cats[c].n ? lh : 0) - (y + 8);
			t->h = 8 + (text_h > 32 ? text_h : 32) + 8;
			if (t->h > row_h)
				row_h = t->h;
		}
		for (int k = 0; k < cols && r * cols + k < ncats_shown; k++)
			tiles[r * cols + k].h = row_h;
		y += row_h + 4;
	}
	y += 12;
	if (!s)
		return y;
	for (int c = 0; c < ncats_shown; c++) {
		Tile *t = &tiles[c];
		int x = ox + t->x, ty = oy + t->y, hot = c == home_hover;
		if (ty + t->h < wd->y || ty > wd->y + wd->h)
			continue;
		if (hot) {   /* (pointed at: a pale blue face in a blue edge, the web view's) */
			fill(s->pm, x, ty, t->w, t->h, tile_face);
			XSetForeground(draw_display(), draw_gc(), pixel(tile_edge));
			XDrawRectangle(draw_display(), s->pm, draw_gc(), x, ty, (unsigned)t->w - 1, (unsigned)t->h - 1);
		}
		if (c == home_focus && win->focus == wd && home_keys)
			ui_focus_rect(s->pm, x + 1, ty + 1, t->w - 2, t->h - 2);
		cat_icon(s, c, x + 8, ty + 8, 32);
		int tx = x + 8 + 32 + 10;
		tile_name(s, c, tx, ty + 8, t->w - 8 - 32 - 10 - 8, hot && home_hover_tok < 0 ? link_hot : link_c,
		          hot && home_hover_tok < 0);
		for (int i = 0; i < t->ntok; i++) {
			const char *nm = _(items[t->tok[i].item].name);
			int bx = ox + t->tok[i].x, base = oy + t->tok[i].y + font_ascent(f), on = hot && home_hover_tok == i;
			int w = font_draw_fit(f, s, bx, base, t->tok[i].w, on ? link_hot : soft_text, nm);
			if (on)
				underline(s, bx, base, w, link_hot);
			if (i + 1 < t->ntok)
				font_draw(f, s, bx + w, base, soft_text, ",", -1);
		}
	}
	return y;
}

/* the room for the tiles, past the scroll bar when they need one */
static void home_geometry(Widget *wd)
{
	int total = home_walk(wd, NULL, wd->w);
	if (total > wd->h)
		total = home_walk(wd, NULL, wd->w - UI_SCROLL_W);
	home_total = total;
	home_bar.vis = wd->h, home_bar.total = total, home_bar.owner = wd;
	ui_bar_clamp(&home_bar);
}

static void draw_home(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	home_geometry(wd);
	int bar = home_total > wd->h;
	draw_clip(s, wd->x, wd->y, wd->w - (bar ? UI_SCROLL_W : 0), wd->h);
	home_walk(wd, s, wd->w - (bar ? UI_SCROLL_W : 0));
	draw_unclip(s);
	if (bar)
		ui_scrollbar(s->pm, wd->x + wd->w - UI_SCROLL_W, wd->y, wd->h, home_bar.first, home_bar.vis, home_bar.total);
}

/* the tile under (x, y) in the window, and the item's name in it (-1: none) */
static int home_at(Widget *wd, int x, int y, int *tok)
{
	*tok = -1;
	int cx = x - wd->x, cy = y - wd->y + home_bar.first;
	BFont *f = ui_font(0);
	for (int c = 0; c < ncats_shown; c++) {
		Tile *t = &tiles[c];
		if (cx < t->x || cx >= t->x + t->w || cy < t->y || cy >= t->y + t->h)
			continue;
		for (int i = 0; i < t->ntok; i++)
			if (cx >= t->tok[i].x && cx < t->tok[i].x + t->tok[i].w && cy >= t->tok[i].y - 1 &&
			    cy < t->tok[i].y + font_height(f) + 2)
				*tok = i;
		return c;
	}
	return -1;
}

static void home_scroll_to(Widget *wd, int c)
{
	home_geometry(wd);
	Tile *t = &tiles[c];
	if (t->y - 8 < home_bar.first)
		home_bar.first = t->y - 8;
	else if (t->y + t->h + 8 > home_bar.first + wd->h)
		home_bar.first = t->y + t->h + 8 - wd->h;
	ui_bar_clamp(&home_bar);
}

static int home_event(Widget *wd, XEvent *e)
{
	int bar = home_total > wd->h, bx = wd->x + wd->w - UI_SCROLL_W;
	switch (e->type) {
	case MotionNotify: {
		if (home_on_bar) {
			ui_bar_motion(&home_bar, e->xmotion.y - wd->y);
			return 1;
		}
		int tok, c = bar && e->xmotion.x >= bx ? -1 : home_at(wd, e->xmotion.x, e->xmotion.y, &tok);
		if (c < 0)
			tok = -1;
		set_hand(c >= 0);
		if (c != home_hover || tok != home_hover_tok) {
			home_hover = c, home_hover_tok = tok;
			ui_damage(wd);
		}
		return 1;
	}
	case LeaveNotify:
		set_hand(0);
		if (home_hover >= 0) {
			home_hover = home_hover_tok = -1;
			ui_damage(wd);
		}
		return 1;
	case ButtonPress: {
		int b = (int)e->xbutton.button;
		if (b == Button4 || b == Button5) {
			home_bar.first += b == Button4 ? -48 : 48;
			ui_bar_clamp(&home_bar);
			ui_damage(wd);
			return 1;
		}
		if (b != Button1)
			return 1;
		if (bar && e->xbutton.x >= bx) {
			home_on_bar = 1;
			ui_bar_press(&home_bar, e->xbutton.y - wd->y, wd->h);
			return 1;
		}
		home_down = home_at(wd, e->xbutton.x, e->xbutton.y, &home_down_tok);
		if (home_down >= 0 && home_down != home_focus) {
			home_focus = home_down;
			ui_damage(wd);
		}
		return 1;
	}
	case ButtonRelease: {
		if (home_on_bar) {
			ui_bar_release(&home_bar);
			home_on_bar = 0;
			return 1;
		}
		int tok, c = home_at(wd, e->xbutton.x, e->xbutton.y, &tok);
		int was = home_down, was_tok = home_down_tok;
		home_down = home_down_tok = -1;
		if (c < 0 || c != was)
			return 1;
		if (tok >= 0 && tok == was_tok)   /* (an item's name: that item, straight away) */
			open_item(&items[tiles[c].tok[tok].item]);
		else if (tok < 0 && was_tok < 0) {
			home_hover = home_hover_tok = -1;
			set_hand(0);
			go_to((Place){V_CATEGORY, c}, 1);
		}
		return 1;
	}
	}
	return 0;
}

/* the arrows move among the tiles, Enter (or Space) opens the one chosen */
static int home_text(Widget *wd, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n, (void)state;
	int cols = tiles[1].y == tiles[0].y && ncats_shown > 1 ? 2 : 1, c = home_focus;
	switch (sym) {
	case XK_Left: case XK_KP_Left: c -= 1; break;
	case XK_Right: case XK_KP_Right: c += 1; break;
	case XK_Up: case XK_KP_Up: c -= cols; break;
	case XK_Down: case XK_KP_Down: c += cols; break;
	case XK_Home: case XK_KP_Home: c = 0; break;
	case XK_End: case XK_KP_End: c = ncats_shown - 1; break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		go_to((Place){V_CATEGORY, home_focus}, 1);
		return 1;
	default:
		return 0;
	}
	home_keys = 1;
	if (c >= 0 && c < ncats_shown) {
		home_focus = c;
		home_scroll_to(wd, c);
	}
	ui_damage(wd);
	return 1;
}

/* ---------- over the icons: a category's name, or what was searched for ---------- */

static void draw_head(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	int x = wd->x + 18, y = wd->y + 16, w = wd->w - 36 - 42;
	BFont *f = ui_font(0);
	char title[600], sub[160];
	if (searching()) {
		Picture p = icons_lookup("system-search", 32);
		if (p)
			icons_draw(s, p, x, y, 32);
		snprintf(title, sizeof title, _("Results for \"%s\""), sbox->text);
		if (nshown)
			snprintf(sub, sizeof sub, P_("%d item matches your search.", "%d items match your search.", nshown), nshown);
		else
			snprintf(sub, sizeof sub, "%s", _("No items match your search."));
	} else {
		cat_icon(s, here.cat, x, y, 32);
		snprintf(title, sizeof title, "%s", _(cats[here.cat].name));
		snprintf(sub, sizeof sub, "%s", _("Pick a Control Panel icon"));
	}
	font_draw_fit(title_font, s, x + 42, y + font_ascent(title_font) - 2, w, link_c, title);
	font_draw_fit(f, s, x + 42, y + font_height(title_font) + 2 + font_ascent(f), w, soft_text, sub);
}

/* ---------- the list of icons (a category's, every applet, or what was found) ---------- */

/* the applets' icons in the list: the drawn ones (list items carry no theme names) */
static void draw_list_icon(Widget *wd, Surface *s)
{
	if (wd->value >= 0 && wd->value < nshown)
		item_icon(s, shown[wd->value], wd->x, wd->y, 32);
}

static void update_status(void)
{
	char st[160];
	if (!list->hidden && list->value >= 0 && list->value < nshown)
		snprintf(st, sizeof st, "%s", _(shown[list->value]->name));
	else if (searching() && !nshown)
		snprintf(st, sizeof st, "%s", _("No items match your search."));
	else if (searching())
		snprintf(st, sizeof st, P_("%d item found", "%d items found", nshown), nshown);
	else if (here.view == V_HOME) {
		char a[64], b[64];
		int distinct = 0;
		for (int i = 0; i < NITEMS; i++)
			for (int c = 0; c < ncats_shown; c++) {
				int in = 0;
				for (int k = 0; k < cats[c].n; k++)
					in |= cats[c].item[k] == i;
				if (in) {
					distinct++;
					break;
				}
			}
		snprintf(a, sizeof a, P_("%d category", "%d categories", ncats_shown), ncats_shown);
		snprintf(b, sizeof b, P_("%d item", "%d items", distinct), distinct);
		snprintf(st, sizeof st, "%s, %s", a, b);
	} else
		snprintf(st, sizeof st, P_("%d object", "%d objects", nshown), nshown);
	ui_set_text(status, st);
}

static void selected(Widget *wd)
{
	(void)wd;
	update_status();
	ui_damage(pane);   /* (its text follows the selection; the toolkit can't see that) */
}

static void activated(Widget *wd)
{
	if (wd->value >= 0 && wd->value < nshown)
		open_item(shown[wd->value]);
}

static void draw_status(Widget *wd, Surface *s)
{
	BFont *f = ui_font(0);
	int zw = wd->w > 300 ? 150 : 0, base = wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f);
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w - zw - (zw ? 2 : 0), wd->h, BEVEL_THIN_IN);
	font_draw_fit(f, s, wd->x + 4, base, wd->w - zw - 10, C_TEXT, wd->text);
	if (!zw)
		return;
	int zx = wd->x + wd->w - zw;   /* (the zone, as Explorer's: the Control Panel is this computer's) */
	bevel(s->pm, zx, wd->y, zw, wd->h, BEVEL_THIN_IN);
	Picture p = icons_lookup("computer", 16);
	if (p)
		icons_draw(s, p, zx + 3, wd->y + (wd->h - 16) / 2, 16);
	font_draw_fit(f, s, zx + 23, base, zw - 27, C_TEXT, _("My Computer"));
}

static void draw_frame(Widget *wd, Surface *s)
{
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
}

/* ---------- searching ---------- */

/* what's typed, as lowercase words (each must be found somewhere: "sound dev" finds Sounds and Audio Devices) */
static int search_words(char words[][64], int max)
{
	char q[512];
	i18n_fold(sbox->text, q, sizeof q);
	int n = 0;
	for (char *t = strtok(q, " \t,"); t && n < max; t = strtok(NULL, " \t,"))
		snprintf(words[n++], 64, "%s", t);
	return n;
}

static int text_has(const char *text, const char *word)
{
	char f[1024];
	i18n_fold(text, f, sizeof f);
	return strstr(f, word) != NULL;
}

/* an item matches when each word is in its name, description, more words or categories (in the user's language or
   in English) */
static int search_match(const Applet *a, char words[][64], int nw)
{
	const char *kw = NULL;
	for (size_t k = 0; k < sizeof keywords / sizeof *keywords; k++)
		if (!strcmp(keywords[k].id, a->id))
			kw = keywords[k].words;
	for (int w = 0; w < nw; w++) {
		const char *hay[] = {_(a->name), a->name, _(a->description), a->description, kw ? _(kw) : "", kw ? kw : ""};
		int found = 0;
		for (size_t h = 0; h < sizeof hay / sizeof *hay && !found; h++)
			found = text_has(hay[h], words[w]);
		for (int c = 0; c < ncats_shown && !found; c++)
			for (int i = 0; i < cats[c].n && !found; i++)
				if (&items[cats[c].item[i]] == a)
					found = text_has(_(cats[c].name), words[w]) || text_has(cats[c].name, words[w]);
		if (!found)
			return 0;
	}
	return 1;
}

static int by_name(const void *a, const void *b)
{
	return i18n_collate(_((*(const Applet *const *)a)->name), _((*(const Applet *const *)b)->name));
}

/* the found ones first by how well: a name that starts with what's typed, then one that has it, then the rest */
static int match_rank(const Applet *a, const char *word)
{
	char f[256];
	i18n_fold(_(a->name), f, sizeof f);
	const char *at = strstr(f, word);
	return !at ? 2 : at == f ? 0 : 1;
}

static char rank_word[64];

static int by_rank(const void *a, const void *b)
{
	const Applet *x = *(const Applet *const *)a, *y = *(const Applet *const *)b;
	int d = match_rank(x, rank_word) - match_rank(y, rank_word);
	return d ? d : by_name(a, b);
}

static void search_typed(Widget *wd)
{
	(void)wd;
	apply_view();
}

/* Enter: the first found opened when it's the only one, else the list takes the keys, the first chosen */
static void search_enter(Widget *wd)
{
	(void)wd;
	if (!searching() || !nshown)
		return;
	if (nshown == 1) {
		open_item(shown[0]);
		return;
	}
	list->value = 0;
	win->focus = list;
	selected(list);
	ui_redraw(win);
}

static void search_escape(Widget *wd)
{
	(void)wd;
	if (!searching())
		return;
	clear_search();
	apply_view();
}

/* ---------- the view itself ---------- */

static void layout(UiWindow *uw)
{
	int w = uw->w, h = uw->h;
	menubar->x = 0, menubar->y = 0, menubar->w = w, menubar->h = MENU_H;
	toolbar->x = 0, toolbar->y = MENU_H, toolbar->w = w, toolbar->h = TBAR_H;
	int ay = MENU_H + TBAR_H, sw = w / 4 < 180 ? 180 : w / 4 > 210 ? 210 : w / 4;
	int al = font_width(ui_font(0), addr_label->text, -1) + 10;
	addr_label->x = 6, addr_label->y = ay + 6, addr_label->w = al;
	addr->x = 6 + al, addr->y = ay + 3, addr->w = w - 6 - al - 6 - sw - 4, addr->h = 21;
	sbox->x = w - sw - 4, sbox->y = ay + 3, sbox->w = sw, sbox->h = 21;
	int fy = ay + ADDR_H, fh = h - STATUS_H - 2 - fy;
	frame->x = 2, frame->y = fy, frame->w = w - 4, frame->h = fh;
	int pw = w >= 420 ? PANE_W : 0;   /* (too narrow for both: the items alone) */
	pane->hidden = !pw;
	pane->x = 4, pane->y = fy + 2, pane->w = pw, pane->h = fh - 4;
	int cx = 4 + pw, cy = fy + 2, cw = w - 8 - pw, ch = fh - 4;
	home->x = cx, home->y = cy, home->w = cw, home->h = ch;
	int hh = head->hidden ? 0 : HEAD_H;
	head->x = cx, head->y = cy, head->w = cw, head->h = HEAD_H;
	list->x = cx, list->y = cy + hh, list->w = cw, list->h = ch - hh;
	status->x = 2, status->y = h - STATUS_H, status->w = w - 4, status->h = STATUS_H - 2;
}

/* the items shown, from where the window is and what's typed in the search box */
static void apply_view(void)
{
	int search = searching();
	nshown = 0;
	if (search) {
		char words[8][64];
		int nw = search_words(words, 8);
		for (int i = 0; i < NITEMS; i++)
			if (search_match(&items[i], words, nw))
				shown[nshown++] = &items[i];
		snprintf(rank_word, sizeof rank_word, "%s", nw ? words[0] : "");
		qsort(shown, (size_t)nshown, sizeof *shown, by_rank);
	} else if (here.view == V_CATEGORY) {
		for (int i = 0; i < cats[here.cat].n; i++)   /* (in the category's own order: the tile's) */
			shown[nshown++] = &items[cats[here.cat].item[i]];
	} else if (here.view == V_CLASSIC) {
		for (int i = 0; i < NAPPLETS; i++)
			shown[nshown++] = &items[i];
		qsort(shown, (size_t)nshown, sizeof *shown, by_name);
	}
	int on_home = !search && here.view == V_HOME;
	home->hidden = !on_home;
	list->hidden = on_home;
	head->hidden = on_home || (!search && here.view == V_CLASSIC);
	const char *names[NITEMS];
	for (int i = 0; i < nshown; i++)
		names[i] = _(shown[i]->name);
	ui_set_items(list, names, nshown);
	list->value = -1;
	list->scroll = list->hscroll = 0;
	if (on_home) {
		home_bar.first = 0;
		if (home_focus >= ncats_shown)
			home_focus = 0;
	}
	if (win->focus != sbox)
		win->focus = on_home ? home : list;
	pane_hover = home_hover = home_hover_tok = -1;
	set_hand(0);
	layout(win);
	update_status();
	ui_redraw(win);
}

/* ---------- menus and keys ---------- */

enum { M_OPEN = 1, M_CLOSE, M_CATEGORY, M_CLASSIC, M_BACK, M_FWD, M_UP, M_HOME, M_HELP };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_OPEN: activated(list); break;
	case M_CLOSE: ui_quit(); break;
	case M_CATEGORY: if (here.view == V_CLASSIC) switch_view(); break;
	case M_CLASSIC: if (here.view != V_CLASSIC) switch_view(); break;
	case M_BACK: go_back(); break;
	case M_FWD: go_forward(); break;
	case M_UP: go_up(); break;
	case M_HOME: go_to((Place){here.view == V_CLASSIC ? V_CLASSIC : V_HOME, 0}, 1); break;
	case M_HELP: see_help(); break;
	}
}

static void menubar_clicked(Widget *wd)
{
	int classic = here.view == V_CLASSIC;
	switch (wd->value) {
	case 0: {
		UiMenuItem m[] = {{.label = _("Open"), .id = M_OPEN, .bold = 1, .disabled = list->hidden || list->value < 0},
		                  {.separator = 1},
		                  {.label = _("Close"), .id = M_CLOSE}};
		ui_menubar_open(wd, m, 3, menu_chosen);
		break;
	}
	case 1: {
		UiMenuItem m[] = {{.label = _("Category View"), .id = M_CATEGORY, .radio = 1, .checked = !classic},
		                  {.label = _("Classic View"), .id = M_CLASSIC, .radio = 1, .checked = classic}};
		ui_menubar_open(wd, m, 2, menu_chosen);
		break;
	}
	case 2: {
		UiMenuItem m[] = {{.label = _("Back"), .id = M_BACK, .disabled = !tb_enabled(TB_BACK)},
		                  {.label = _("Forward"), .id = M_FWD, .disabled = !tb_enabled(TB_FWD)},
		                  {.label = _("Up One Level"), .id = M_UP, .disabled = !can_go_up()},
		                  {.separator = 1},
		                  {.label = _("Control Panel"), .id = M_HOME}};
		ui_menubar_open(wd, m, 5, menu_chosen);
		break;
	}
	case 3: {
		UiMenuItem m[] = {{.label = _("Help Topics"), .id = M_HELP}};
		ui_menubar_open(wd, m, 1, menu_chosen);
		break;
	}
	}
}

/* Windows' keys: Alt+Left and Alt+Right, Backspace up, F3 (or Ctrl+E, Ctrl+F) to the search box, Escape out of a
   search */
static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int alt = (state & Mod1Mask) != 0, ctrl = (state & ControlMask) != 0;
	if (sym == XK_F3 || (ctrl && (sym == XK_f || sym == XK_F || sym == XK_e || sym == XK_E))) {
		win->focus = sbox;
		sbox->all_selected = 1;
		ui_redraw(win);
		return 1;
	}
	if (alt && (sym == XK_Left || sym == XK_KP_Left)) {
		go_back();
		return 1;
	}
	if (alt && (sym == XK_Right || sym == XK_KP_Right)) {
		go_forward();
		return 1;
	}
	if (sym == XK_Escape && searching()) {   /* (Escape leaves a search, from the box or the list of what it found) */
		clear_search();
		apply_view();
		return 1;
	}
	if (sym == XK_BackSpace && win->focus != sbox) {
		go_up();
		return 1;
	}
	return 0;
}

static void closed(UiWindow *uw)
{
	ui_quit();   /* (the Control Panel's own window: closing it ends the program, applets and all) */
	(void)uw;
}

static int open_by_id(const char *id)
{
	if (!strcmp(id, "shutdown")) {   /* (the Start menu's dialogs: not applets, but this program's) */
		shutdown_dialog_open();
		return 1;
	}
	if (!strcmp(id, "logoff")) {
		logoff_dialog_open();
		return 1;
	}
	if (!strcmp(id, "tray")) {   /* (the tray's arrow's Customize...: the dialog on its own) */
		tray_customize_open();
		return 1;
	}
	for (int i = 0; i < NAPPLETS; i++)
		if (!strcmp(items[i].id, id) && items[i].open) {
			items[i].open();
			return 1;
		}
	return 0;
}

/* each category's items from their ids; the applets none has go to the last one */
static void sort_into_categories(void)
{
	char in_one[NITEMS];
	memset(in_one, 0, sizeof in_one);
	for (int c = 0; c < NCATS; c++) {
		cats[c].n = 0;
		char ids[256];
		snprintf(ids, sizeof ids, "%s", cats[c].ids);
		for (char *t = strtok(ids, " "); t; t = strtok(NULL, " "))
			for (int i = 0; i < NITEMS; i++)
				if (!strcmp(items[i].id, t) && cats[c].n < MAX_IN_CAT) {
					cats[c].item[cats[c].n++] = i;
					in_one[i] = 1;
				}
	}
	Category *other = &cats[NCATS - 1];
	for (int i = 0; i < NAPPLETS; i++)
		if (!in_one[i] && other->n < MAX_IN_CAT)
			other->item[other->n++] = i;
	ncats_shown = other->n ? NCATS : NCATS - 1;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (ui_init()) {
		fprintf(stderr, "deskpad-control: can't open the display\n");
		return 1;
	}
	if (argc > 1) {   /* one applet on its own: the program ends when it closes */
		if (!open_by_id(argv[1])) {
			fprintf(stderr, "deskpad-control: no applet called %s\n", argv[1]);
			return 2;
		}
		ui_run();
		return 0;
	}
	title_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=17:bold");
	if (!title_font)
		title_font = ui_font(1);
	name_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=12:bold");
	if (!name_font)
		name_font = ui_font(1);
	sort_into_categories();
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	here.view = !strcmp(config_get(c, "control", "view", "category"), "classic") ? V_CLASSIC : V_HOME;
	config_free(c);
	win = ui_window(_("Control Panel"), 780, 540, 0);
	if (!win)
		return 1;
	glyph_set_window_icon(win, G_SYSTEM);
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("View"), _("Go"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	toolbar = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	toolbar->draw = draw_toolbar;
	toolbar->event = toolbar_event;
	addr_label = ui_add(win, UI_LABEL, 0, 0, 50, 16, _("Address"));
	addr = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	addr->draw = draw_addr;
	sbox = ui_add(win, UI_EDIT, 0, 0, 0, 0, "");
	sbox->lead = 18;
	snprintf(sbox->icon_name, sizeof sbox->icon_name, "system-search");
	sbox->hint = _("Search Control Panel");
	sbox->on_change = search_typed;
	sbox->on_activate = search_enter;
	sbox->on_escape = search_escape;
	frame = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");   /* (first: the pane and the items are drawn in it) */
	frame->draw = draw_frame;
	pane = ui_add(win, UI_CUSTOM, 0, 0, PANE_W, 0, "");
	pane->draw = draw_pane;
	pane->event = pane_event;
	home = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	home->draw = draw_home;
	home->event = home_event;
	home->on_text = home_text;
	head = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	head->draw = draw_head;
	list = ui_add(win, UI_LIST, 0, 0, 0, 0, "");
	list->view = UI_VIEW_ICONS;
	list->flat = 1;
	list->draw = draw_list_icon;
	list->on_change = selected;
	list->on_activate = activated;
	status = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	status->draw = draw_status;
	win->on_resize = layout;
	win->on_close = closed;
	win->on_key = on_key;
	apply_view();
	ui_show(win);
	ui_run();
	return 0;
}
