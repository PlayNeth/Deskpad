/* The common library (libdeskpad.so) driven hard, through what it lets the programs call: linked with it as they are, so it's
 * the library that's tested, not a copy. With its sanitized build. Prints problems only.
 *   libtest files FOLDER [HOW MANY [SEED]]     settings, languages, programs' lists, pictures and texts, broken and whole
 *   libtest windows [HOW MANY [SEED]]          windows of every widget opened, changed, typed and clicked at and closed
 *   libtest commands [HOW MANY]                programs that tell Deskpad something and are gone at once: it's always there
 *   libtest close WINDOW...                    those of other programs told to close, as with their X (for libtest.py) */
#include "browse.h"
#include "config.h"
#include "hotkeys.h"
#include "i18n.h"
#include "image.h"
#include "mime.h"
#include "recent.h"
#include "sys.h"
#include "ui.h"
#include "util.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static uint64_t seed = 1;
static unsigned rnd(unsigned n)
{
	seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
	return n ? (unsigned)(seed >> 11) % n : 0;
}
static int one_in(unsigned n) { return !rnd(n); }

static int count_fds(void)
{
	int n = 0;
	DIR *d = opendir("/proc/self/fd");
	while (d && readdir(d))
		n++;
	if (d)
		closedir(d);
	return n;
}

/* some text: words, other scripts, controls, broken UTF-8, or very long */
static const char *text(void)
{
	static const char *const bits[] = {"Deskpad", " ", "Área de trabalho", "日本語のテキスト", "مرحبا بالعالم", "\xff\xfe", "\xc3", "\xf0\x9f\x98\x80", "a\tb\tc", "=", "[x]", "#", "\\n", "\n",
		"%s%n%d", "../../etc", "e\xcc\x81", "&File", "\x01\x1b", "0", "-1", "99999999999", "\xe2\x80\x8f", "fi"};
	static char buf[4][6000];
	static int which;
	char *o = buf[which = (which + 1) % 4];
	size_t n = 0;
	int k = one_in(40) ? 700 : (int)rnd(6);
	for (; k > 0; k--) {
		const char *b = bits[rnd(sizeof bits / sizeof *bits)];
		size_t l = strlen(b);
		if (n + l >= sizeof buf[0] - 1)
			break;
		memcpy(o + n, b, l), n += l;
	}
	o[n] = 0;
	return o;
}

/* ---------- files ---------- */

static void put(const char *path, const void *data, size_t n)
{
	FILE *f = fopen(path, "wb");
	if (!f || fwrite(data, 1, n, f) != n)
		printf("%s can't be written: %s\n", path, strerror(errno));
	if (f)
		fclose(f);
}

static size_t noise(char *b, size_t max, const char *from)   /* (some of a good file, with changes in it) */
{
	size_t n = strlen(from);
	n = n < max ? n : max;
	memcpy(b, from, n);
	for (int k = (int)rnd(8); k > 0 && n > 2; k--) {
		size_t at = rnd((unsigned)n);
		if (one_in(3))
			b[at] = (char)rnd(256);
		else if (one_in(2))
			n = at + 1;
		else {
			size_t l = rnd(40);
			l = at + l < n ? l : n - at;
			memmove(b + at, b + at + l, n - at - l), n -= l;
		}
	}
	return n;
}

/* what's set is what's read, there and after it's been saved and read again; the comments stay */
static void settings(const char *dir, int many)
{
	char path[600], b[8000], was[24][300];
	snprintf(path, sizeof path, "%s/s.conf", dir);
	for (int i = 0; i < many; i++) {
		static const char good[] = "# a comment\n[effects]\nmenu_animation = fade\nx = 1\n; another\n[display]\n\nkey=va\\nlue \\x41\nname = é ü 日本\n[empty]\n[effects]\nx = 2\n";
		size_t n = noise(b, sizeof b, good);
		put(path, b, n);
		Config *c = config_load(path);
		char key[24][20];
		for (int k = 0; k < 24; k++) {
			snprintf(key[k], sizeof key[k], "k%d", k);
			snprintf(was[k], sizeof was[k], "%.*s", (int)rnd(200), text());
			config_set(c, k & 1 ? "effects" : "new one", key[k], was[k]);
		}
		config_set_int(c, "n", "n", -(int)rnd(1u << 30)), config_set_bool(c, "n", "b", 1);
		if (config_save(c, path)) {
			printf("settings %d can't be saved\n", i);
			config_free(c);
			break;
		}
		Config *d = config_load(path);
		for (int k = 0; k < 24; k++) {
			const char *s = k & 1 ? "effects" : "new one", *a = config_get(c, s, key[k], "?"), *z = config_get(d, s, key[k], "?");
			if (strcmp(a, z)) {
				printf("settings %d: \"%s\" was read back as \"%s\"\n", i, a, z);
				break;
			}
		}
		if (config_int(c, "n", "n", 7) != config_int(d, "n", "n", 8) || !config_bool(d, "n", "b", 0))
			printf("settings %d: a number wasn't read back\n", i);
		const char *sec[8];
		char keys[8][64];
		config_sections(d, sec, 8), config_keys(d, "effects", "k", keys, 8), config_unset(d, "effects", "x");
		config_free(c), config_free(d);
	}
}

static void words(int many)
{
	char o[6100], o2[6100];
	for (int i = 0; i < many; i++) {
		const char *a = text(), *b = text(), *c = text();
		i18n_fold(a, o, sizeof o), i18n_fold(o, o2, sizeof o2);
		if (strcmp(o, o2))
			printf("words %d: folded twice, it isn't what it was folded once\n", i);
		int ab = i18n_collate(a, b), ba = i18n_collate(b, a), bc = i18n_collate(b, c), ac = i18n_collate(a, c);
		if ((ab > 0) != (ba < 0) || (ab < 0 && bc < 0 && ac >= 0))
			printf("words %d: they aren't in one order\n", i);
		if ((i18n_natural(a, b) > 0) != (i18n_natural(b, a) < 0))
			printf("words %d: they aren't in one natural order\n", i);
		KeySym sym;
		unsigned mods;
		if (hotkey_parse(b, &sym, &mods))
			hotkey_format(sym, mods, o, sizeof o);
		char u[8];
		uint32_t ch = rnd(0x110000);
		int n = utf8_put(ch, u);
		if (n < 1 || n > 4 || (ch < 0x80) != (n == 1))
			printf("U+%04X is %d bytes\n", ch, n);
		snprintf(o, sizeof o, "%s", a);
		const char *t = trimmed(o);
		if (*t && (isspace((unsigned char)*t) || isspace((unsigned char)t[strlen(t) - 1])))
			printf("words %d: there are spaces left\n", i);
	}
	char s[64];
	i18n_size(s, sizeof s, ~0ull), i18n_number(s, sizeof s, -1e300, 2), i18n_number(s, sizeof s, 0, 0);
}

static void programs(const char *dir, int many)
{
	static const char desk[] = "[Desktop Entry]\nType=Application\nName=One\nName[pt_BR]=Um\nExec=one %F \"a b\" %%\nMimeType=text/plain;image/png;\nTerminal=false\n[Desktop Action x]\nName=y\nExec=z\n";
	static const char apps[] = "[Default Applications]\ntext/plain=one0.desktop;two.desktop\n[Added Associations]\nimage/png=one1.desktop;\n[Removed Associations]\ntext/html=x.desktop\n";
	static const char xbel[] = "<?xml version=\"1.0\"?>\n<xbel version=\"1.0\"><bookmark href=\"file:///etc/hostname\" added=\"2026-01-01T00:00:00Z\" modified=\"2026-01-02T00:00:00Z\" visited=\"2026-01-02T00:00:00Z\"><info><metadata owner=\"http://freedesktop.org\"><mime:mime-type type=\"text/plain\"/>"
		"<bookmark:applications><bookmark:application name=\"Notepad\" exec=\"&apos;deskpad-notepad %u&apos;\" modified=\"2026-01-02T00:00:00Z\" count=\"1\"/></bookmark:applications></metadata></info></bookmark></xbel>\n";
	char p[700], b[4000];
	snprintf(p, sizeof p, "%s/data/applications", dir), config_make_dirs(p, 0755, 0755);
	for (int i = 0; i < many; i++) {
		for (int k = 0; k < 4; k++)
			snprintf(p, sizeof p, "%s/data/applications/one%d.desktop", dir, k), put(p, b, noise(b, sizeof b, desk));
		config_user_file(p, sizeof p, "mimeapps.list"), put(p, b, noise(b, sizeof b, apps));
		snprintf(p, sizeof p, "%s/data/recently-used.xbel", dir), put(p, b, noise(b, sizeof b, xbel));
		mime_reload();
		const MimeApp *const *all;
		const char *const *types;
		int n = mime_apps(&all);
		for (int k = 0; k < n; k++)
			mime_opens(all[k], "text/plain");
		mime_default("text/plain"), mime_default(text()), mime_broken(b, sizeof b), mime_all_types(&types);
		static Recent r[8];
		recent_list(r, 8), recent_list_for("deskpad-notepad", r, 8);
		if (one_in(4))
			recent_note("/etc/hostname", "Notepad", "deskpad-notepad %u");
	}
}

static void pictures(int many)
{
	for (int i = 0; i < many; i++) {
		int w = 1 + (int)rnd(40), h = 1 + (int)rnd(40);
		uint32_t *px = grown(NULL, (size_t)(w * h) * sizeof *px);
		for (int k = 0; k < w * h; k++)
			px[k] = 0xff000000u | rnd(1 << 24);
		size_t n;
		uint8_t *png = image_png(px, w, h, &n);
		Image img;
		if (!png || image_read(png, n, &img) != 0 || img.w != w || img.h != h)
			printf("picture %d: a PNG of its own can't be read back\n", i);
		else {
			if (memcmp(img.px, px, (size_t)(w * h) * sizeof *px))
				printf("picture %d: it isn't what it was\n", i);
			free(img.px);
		}
		for (int k = 0; png && k < 6; k++) {   /* (and broken) */
			png[rnd((unsigned)n)] = (uint8_t)rnd(256);
			if (image_read(png, one_in(2) ? n : rnd((unsigned)n + 1), &img) == 0)
				free(img.px);
		}
		free(png), free(px);
	}
}

/* programs started on their own: none left as this one's, and nothing of them open here */
static void started(const char *dir)
{
	char p[600], cmd[700];
	int was = count_fds();
	for (int i = 0; i < 60; i++) {
		snprintf(cmd, sizeof cmd, "echo > '%s/started%d'", dir, i);
		sys_spawn((char *const[]){"/bin/sh", "-c", cmd, NULL});
		sys_spawn((char *const[]){"deskpad-there-is-no-such-program", NULL});
	}
	if (waitpid(-1, NULL, WNOHANG) != -1 || errno != ECHILD)
		printf("a program started on its own is still this one's\n");
	if (count_fds() != was)
		printf("programs started: %d files open, not %d\n", count_fds(), was);
	int here = 0;
	for (int t = 0; t < 100 && here < 60; t++, usleep(50000))
		for (here = 0; here < 60; here++) {
			snprintf(p, sizeof p, "%s/started%d", dir, here);
			if (access(p, F_OK))
				break;
		}
	if (here < 60)
		printf("programs started: only %d of 60 ran\n", here);
}

/* ---------- windows ---------- */

enum { OPEN = 6 };
static UiWindow *win[OPEN], *ui_keep;   /* (the last: open throughout, so ui_run goes on) */
static int steps, wanted, changes, drawn;
static const char *const icon[] = {"deskpad-paint", "folder", "text-x-generic", "there-is-none", "dialog-warning", ""};

static void gone(UiWindow *u)
{
	for (int i = 0; i < OPEN; i++)
		if (win[i] == u)
			win[i] = NULL;
}
static void did(Widget *w) { (void)w, changes++; }
static int custom_event(Widget *w, XEvent *e) { (void)w, (void)e; return one_in(2); }
static void custom_draw(Widget *w, Surface *s)
{
	drawn++;
	fill(s->pm, w->x, w->y, w->w, w->h, rgb(rnd(1 << 24)));
	bevel(s->pm, w->x, w->y, w->w, w->h, (enum Bevel)rnd(6));
	draw_clip(s, w->x, w->y, w->w, w->h);
	const char *t = text();
	font_draw(ui_font((int)rnd(2)), s, w->x + 2, w->y + 12, C_TEXT, t, -1);
	font_draw_fit(ui_font(0), s, w->x + 2, w->y + 26, (int)rnd(200), C_TEXT, t);
	gradient(s, w->x, w->y + 30, 20, 10, C_FACE, C_SELECT, (int)rnd(2));
	icons_show(s, icon[rnd(6)], w->x + 30, w->y + 4, 16 << rnd(3));
	draw_unclip(s);
}

static void fill_items(Widget *w, int n)
{
	const char **t = grown(NULL, (size_t)(n + 1) * sizeof *t), **ic = grown(NULL, (size_t)(n + 1) * sizeof *ic);
	char (*own)[60] = grown(NULL, (size_t)(n + 1) * sizeof *own);
	for (int i = 0; i < n; i++)
		snprintf(own[i], sizeof own[i], "%.*s\t%u\t%s", (int)rnd(30), text(), rnd(100), "x"), t[i] = own[i], ic[i] = one_in(5) ? NULL : icon[rnd(6)];
	ui_set_items(w, t, n);
	if (w->type == UI_LIST && !one_in(3))
		ui_set_item_icons(w, ic, n);
	free(t), free(ic), free(own);
}

static const UiMenuItem sub[] = {{.label = "One", .id = 1}, {.label = "Two\tCtrl+T", .id = 2, .checked = 1}, {.separator = 1}, {.label = "Área 日本", .id = 3, .disabled = 1}};
static const UiMenuItem menu[] = {{.label = "Open", .id = 4, .bold = 1}, {.label = "More", .sub = sub, .nsub = 4}, {.separator = 1}, {.label = "Close\tAlt+F4", .id = 5}};
static void chosen(UiWindow *u, int id) { (void)u, (void)id, changes++; }
static void answered(int yes, void *arg) { (void)yes, (void)arg, changes++; }
static void context(Widget *w, int item, int x, int y) { (void)item; ui_menu(w->win, menu, 4, x, y, chosen); }
static void timed(void *arg) { (void)arg, changes++; }

static UiWindow *make(void)
{
	int w = 120 + (int)rnd(500), h = 80 + (int)rnd(400);
	UiWindow *u;
	if (one_in(6)) {
		UiSheet *s = ui_sheet("Properties", (const char *const[]){"One", "Dois", "三"}, 3, 380, 300, NULL);
		u = s ? s->win : NULL;
	} else
		u = ui_window(text(), w, h, (int)rnd(2));
	if (!u)
		return NULL;
	u->on_destroy = gone;
	Widget *tabs = NULL;
	for (int k = 1 + (int)rnd(14); k > 0; k--) {
		UiType t = (UiType)rnd(UI_PROGRESS + 1);
		Widget *q = ui_add(u, t, (int)rnd((unsigned)w) - 10, (int)rnd((unsigned)h) - 10, (int)rnd(300), (int)rnd(200), text());
		q->on_change = q->on_activate = q->on_blur = did;
		q->disabled = one_in(8), q->hidden = one_in(8), q->group = (int)rnd(3);
		snprintf(q->icon_name, sizeof q->icon_name, "%s", icon[rnd(6)]), q->icon_size = 16 << rnd(3);
		switch (t) {
		case UI_TABS: q->value = 0, fill_items(q, 1 + (int)rnd(5)), tabs = q; break;
		case UI_COMBO: fill_items(q, (int)rnd(40)), q->value = q->nitems ? (int)rnd((unsigned)q->nitems) : -1; break;
		case UI_MENUBAR: ui_set_items(q, (const char *const[]){"File", "Edit", "Help"}, 3), q->value = -1; break;
		case UI_TRACKBAR: q->min = -(int)rnd(100), q->max = (int)rnd(1000), q->step = (int)rnd(20), q->value = 0, q->view = (int)rnd(2); break;
		case UI_PROGRESS: q->max = (int)rnd(200), q->value = (int)rnd(200); break;
		case UI_EDIT: q->password = one_in(6), q->hint = "Search", q->wrap = one_in(6); break;
		case UI_CUSTOM: q->draw = custom_draw, q->event = custom_event; break;
		case UI_LIST:
			q->view = (int)rnd(UI_VIEW_PLAIN + 1), q->multi = (int)rnd(2), q->value = -1, q->highlight = q->editing = -1, q->full_row = (int)rnd(2), q->on_context = context;
			if (q->view == UI_VIEW_DETAILS)
				ui_list_columns(q, (const char *const[]){"Name", "Size", "Kind"}, (const int[]){100, 60, 60}, (const int[]){0, 1, 0}, 3);
			fill_items(q, one_in(10) ? 3000 : (int)rnd(60));
			break;
		default: break;
		}
		if (tabs && q != tabs && one_in(2))
			ui_on_page(q, tabs, (int)rnd(5));
	}
	ui_show(u);
	return u;
}

/* what a window can be told by the X server, or by anyone: sent to it as it is */
static void event(UiWindow *u)
{
	static const KeySym keys[] = {XK_Tab, XK_Return, XK_Escape, XK_Left, XK_Right, XK_Up, XK_Down, XK_Home, XK_End, XK_Prior, XK_Next, XK_space, XK_BackSpace, XK_Delete, XK_a, XK_F, XK_z, XK_F10, XK_Alt_L, XK_Menu, XK_v};
	Display *d = ui_display();
	int x = (int)rnd((unsigned)u->w + 20) - 10, y = (int)rnd((unsigned)u->h + 20) - 10;
	XEvent e = {0};
	e.xany.display = d, e.xany.window = u->xwin;
	switch (rnd(9)) {
	case 0: case 1:
		e.type = KeyPress, e.xkey.root = DefaultRootWindow(d), e.xkey.keycode = XKeysymToKeycode(d, keys[rnd(sizeof keys / sizeof *keys)]);
		e.xkey.state = one_in(4) ? (unsigned)(ControlMask | ShiftMask | Mod1Mask) & rnd(16) : 0, e.xkey.same_screen = True;
		break;
	case 2: case 3: case 4:
		e.type = rnd(5) < 3 ? ButtonPress : ButtonRelease, e.xbutton.root = DefaultRootWindow(d), e.xbutton.x = x, e.xbutton.y = y, e.xbutton.x_root = x, e.xbutton.y_root = y;
		e.xbutton.button = one_in(3) ? 1 + rnd(9) : 1, e.xbutton.time = (Time)now_ms(), e.xbutton.same_screen = True;
		break;
	case 5: case 6:
		e.type = MotionNotify, e.xmotion.root = DefaultRootWindow(d), e.xmotion.x = x, e.xmotion.y = y, e.xmotion.x_root = x, e.xmotion.y_root = y, e.xmotion.state = one_in(2) ? Button1Mask : 0;
		e.xmotion.same_screen = True;
		break;
	case 7: e.type = Expose, e.xexpose.x = x, e.xexpose.y = y, e.xexpose.width = (int)rnd(500), e.xexpose.height = (int)rnd(500); break;
	default: e.type = one_in(2) ? FocusIn : FocusOut, e.xfocus.mode = NotifyNormal, e.xfocus.detail = NotifyNonlinear;
	}
	XSendEvent(d, u->xwin, False, NoEventMask, &e);
}

static void change(UiWindow *u)   /* (as a program would) */
{
	int n = 0, at;
	for (Widget *w = u->first; w; w = w->next)
		n++;
	at = n ? (int)rnd((unsigned)n) : 0;
	Widget *w = u->first;
	while (w && at-- > 0)
		w = w->next;
	if (!w || u->sheet)
		return;
	switch (rnd(12)) {
	case 0: ui_set_text(w, text()); break;
	case 1: w->hidden = !w->hidden, ui_redraw(u); break;
	case 2: w->disabled = !w->disabled, ui_damage(w); break;
	case 3:
		if (w->type == UI_LIST)
			fill_items(w, (int)rnd(200)), w->value = -1;
		break;
	case 4:
		if (w->type == UI_LIST && w->nitems) {
			int i = (int)rnd((unsigned)w->nitems), sel[20], a, b, c, d;
			ui_list_show(w, i), ui_list_item_rect(w, i, &a, &b, &c, &d), ui_list_selected(w, sel, 20), ui_list_item_at(w, (int)rnd(300), (int)rnd(300)), ui_list_dim(w, i, (int)rnd(2));
			if (w->multi)
				ui_list_select(w, i, (int)rnd(2)), one_in(5) ? ui_list_select_all(w, 1) : (void)0;
		}
		break;
	case 5:
		if (w->type == UI_EDIT && !w->password) {
			int l = (int)strlen(w->text), a = 0, b = 0;
			ui_edit_select(w, 0, l), ui_edit_fit(w, 20, 300, &a, &b);
		}
		break;
	case 6: XResizeWindow(ui_display(), u->xwin, 30 + rnd(700), 30 + rnd(600)); break;
	case 7: ui_menu(u, menu, 4, (int)rnd(900), (int)rnd(700), chosen); break;
	case 8: ui_timer((int)rnd(30), timed, NULL), one_in(3) ? ui_timer_cancel(timed, NULL) : (void)0; break;
	case 9: ui_window_icon_named(u, icon[rnd(6)]); break;
	case 10: ui_text_lines(text(), (int)rnd(300), 0), ui_label_h(text(), 1 + (int)rnd(300)), ui_check_h(text(), 1 + (int)rnd(300)); break;
	default: ui_damage_rect(u, (int)rnd(300) - 20, (int)rnd(300) - 20, (int)rnd(300), (int)rnd(300));
	}
}

/* what the X server keeps for this program: how many things, and the pixmaps' bytes (libXRes's, when it's there) */
static int x_kept(unsigned long *bytes)
{
	typedef struct { Atom type; unsigned count; } Kind;
	static Status (*things)(Display *, XID, int *, Kind **), (*pix)(Display *, XID, unsigned long *);
	static int tried;
	if (!tried++) {
		void *l = dlopen("libXRes.so.1", RTLD_NOW);
		if (l)
			*(void **)&things = dlsym(l, "XResQueryClientResources"), *(void **)&pix = dlsym(l, "XResQueryClientPixmapBytes");
	}
	Window own = XCreateSimpleWindow(ui_display(), DefaultRootWindow(ui_display()), 0, 0, 1, 1, 0, 0, 0);
	Kind *k = NULL;
	int n = 0, all = 0;
	*bytes = 0;
	if (things && pix && things(ui_display(), own, &n, &k))
		for (int i = 0; i < n; i++)
			all += (int)k[i].count;
	if (all)
		pix(ui_display(), own, bytes);
	if (k)
		XFree(k);
	XDestroyWindow(ui_display(), own);
	return all;
}

static void tell_close(Window w)
{
	Display *d = ui_display();
	XEvent e = {.xclient = {.type = ClientMessage, .window = w, .message_type = XInternAtom(d, "WM_PROTOCOLS", False), .format = 32}};
	e.xclient.data.l[0] = (long)XInternAtom(d, "WM_DELETE_WINDOW", False);
	XSendEvent(d, w, False, NoEventMask, &e);
}

/* every window that's still open told to close, as the window manager would: how many there were */
static int close_all(void)
{
	Display *d = ui_display();
	Window own = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0), r, p, *w = NULL;
	unsigned n = 0;
	int k = 0;
	for (int i = 0; i < OPEN; i++)
		if (win[i])
			ui_close(win[i]), k++;
	XQueryTree(d, DefaultRootWindow(d), &r, &p, &w, &n);
	for (unsigned i = 0; i < n; i++) {
		Atom *prot = NULL;
		int np = 0;
		if ((w[i] & ~0x1fffffUL) != (own & ~0x1fffffUL) || w[i] == ui_keep->xwin || !XGetWMProtocols(d, w[i], &prot, &np))
			continue;
		XFree(prot);
		tell_close(w[i]), k++;
	}
	if (w)
		XFree(w);
	XDestroyWindow(d, own);
	return k;
}

/* two halves of the same length, all the windows closed after each: the second leaves no more behind than the first (what's
 * kept from the first time on, fonts and icons, is in before them: a quarter of the steps goes to that) */
static void step(void *arg)
{
	static int part, tries, fds, things;
	static unsigned long bytes;
	static size_t heap;
	(void)arg;
	int ends = part == 0 ? wanted / 4 : wanted;
	if (steps >= ends) {
		if (close_all() && ++tries < 200) {
			ui_timer(20, step, NULL);
			return;
		}
		if (tries >= 200)
			printf("windows: some don't close\n");
		XSync(ui_display(), False);
		unsigned long b;
		int f = count_fds(), t = x_kept(&b);
		size_t h = mallinfo2().uordblks;
		if (getenv("LIBTEST_SAY"))
			fprintf(stderr, "part %d: %d files, %d things, %lu bytes of pixmaps, %zu of memory\n", part, f, t, b, h);
		if (part == 2) {
			if (f > fds)
				printf("windows: %d more files open after the second half\n", f - fds);
			if (t > things + 40 || b > bytes + 400000)
				printf("windows: the X server keeps %d things more (%lu bytes of pixmaps, then %lu)\n", t - things, bytes, b);
			if (h > heap + 2500000)   /* (the fonts' pictures of letters not seen before are still coming in, a little) */
				printf("windows: %zu KB more memory in use after the second half\n", (h - heap) / 1024);
			ui_quit();
			return;
		}
		part++, steps = 0, tries = 0, fds = f, things = t, bytes = b, heap = h;
	}
	for (int k = 0; k < 12; k++) {
		int i = (int)rnd(OPEN);
		if (!win[i])
			win[i] = make();
		else if (one_in(90))
			ui_close(win[i]);
		else if (one_in(4))
			change(win[i]);
		else
			event(win[i]);
	}
	if (one_in(300))
		ui_message("Deskpad", text());
	if (one_in(300))
		ui_confirm("Deskpad", text(), "dialog-warning", "Yes", "No", answered, NULL);
	steps++;
	ui_timer(0, step, NULL);
}

/* the program and the library see the same colours: one changed here is what the library draws with */
static void shared(void)
{
	RGB was = C_FACE;
	Surface s = {0};
	surface_ensure(&s, 30, 30);
	C_FACE = rgb(0x12a45c);
	UiWindow *u = ui_window("shared", 60, 40, 1);
	Widget *w = ui_add(u, UI_PROGRESS, 0, 0, 30, 20, "");
	(void)w;
	bevel(s.pm, 0, 0, 30, 30, BEVEL_RAISED), fill(s.pm, 0, 0, 30, 30, C_FACE);
	ui_show(u), XSync(ui_display(), False);
	XImage *i = XGetImage(ui_display(), u->buf.pm ? u->buf.pm : s.pm, 45, 30, 1, 1, AllPlanes, ZPixmap);
	if (i && XGetPixel(i, 0, 0) != pixel(C_FACE))
		printf("the library draws a window's face with a colour of its own (%06lx, not %06lx)\n", XGetPixel(i, 0, 0), pixel(C_FACE));
	if (i)
		XDestroyImage(i);
	C_FACE = was;
	ui_close(u), surface_free(&s);
}

/* a program that says "reload" and ends, with events on their way to it: the word's there, every time */
static void commands(int many)
{
	Display *d = XOpenDisplay(NULL);
	Atom a = d ? XInternAtom(d, "_DESKPAD_COMMAND", False) : None, type;
	int lost = 0;
	for (int i = 0; d && i < many; i++) {
		XDeleteProperty(d, DefaultRootWindow(d), a), XSync(d, False), fflush(stdout);
		pid_t p = fork();
		if (p == 0) {
			if (ui_init())
				_exit(1);
			UiWindow *u = ui_window("commands", 200, 200, 0);
			ui_show(u), XSync(ui_display(), False);
			for (int k = 0; k < 20; k++)
				XClearArea(ui_display(), u->xwin, 0, 0, 0, 0, True);
			ui_deskpad_command("reload");
			_exit(0);
		}
		waitpid(p, NULL, 0), usleep(3000);
		int fmt;
		unsigned long n = 0, after;
		unsigned char *v = NULL;
		XGetWindowProperty(d, DefaultRootWindow(d), a, 0, 16, False, AnyPropertyType, &type, &fmt, &n, &after, &v);
		lost += n != 6;
		if (v)
			XFree(v);
	}
	if (!d || lost)
		printf("commands: %d of %d lost, sent by programs that ended at once\n", lost, many);
}

int main(int argc, char **argv)
{
	int many = argc > 3 ? atoi(argv[3]) : 0;
	i18n_init();
	if (argc > 2 && !strcmp(argv[1], "files")) {
		const char *dir = argv[2];
		char p[600];
		seed = argc > 4 ? (uint64_t)atoll(argv[4]) * 2654435761u + 1 : 1;
		many = many ? many : 300;
		snprintf(p, sizeof p, "%s/data", dir), setenv("XDG_DATA_HOME", p, 1), setenv("XDG_DATA_DIRS", p, 1);
		snprintf(p, sizeof p, "%s/config", dir), setenv("XDG_CONFIG_HOME", p, 1), config_make_dirs(p, 0755, 0755);
		int fds = count_fds();
		settings(dir, many), words(many * 20), pictures(many), programs(dir, many / 3), started(dir);
		if (count_fds() != fds)
			printf("files: %d are left open\n", count_fds() - fds);
		return 0;
	}
	if (argc > 2 && !strcmp(argv[1], "close") && !ui_init()) {
		for (int i = 2; i < argc; i++)
			tell_close(strtoul(argv[i], NULL, 0));
		XSync(ui_display(), False);
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "commands")) {
		commands(argc > 2 ? atoi(argv[2]) : 200);
		return 0;
	}
	if (argc < 2 || strcmp(argv[1], "windows"))
		return 2;
	many = argc > 2 ? atoi(argv[2]) : 3000;
	seed = argc > 3 ? (uint64_t)atoll(argv[3]) * 2654435761u + 1 : 1;
	if (ui_init()) {
		printf("no display\n");
		return 1;
	}
	shared();
	ui_keep = ui_window("libtest", 80, 40, 0), ui_show(ui_keep);
	wanted = many, ui_timer(0, step, NULL);
	ui_run();
	if (!changes || !drawn)
		printf("windows: nothing was clicked, or nothing drawn (%d, %d)\n", changes, drawn);
	return 0;
}
