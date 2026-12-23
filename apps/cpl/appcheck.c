/* Display > Appearance > Check a Program... (brought over from XControl): why doesn't this program follow the
 * look? Click its window; what the program really loads (/proc/<pid>/maps: GTK 2, 3 or 4, libadwaita, Qt 5 or 6),
 * how it's packaged (Flatpak, Snap, AppImage), its environment (GTK_THEME, QT_QPA_PLATFORMTHEME) and the user it
 * runs as tell. The fixes that can be done from here are offered. */
#include "cpl.h"

#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { K_GTK2 = 1, K_GTK3 = 2, K_GTK4 = 4, K_ADW = 8, K_QT5 = 16, K_QT6 = 32 };
enum { P_NONE, P_FLATPAK, P_SNAP, P_APPIMAGE };
enum { FIX_CSS = 1, FIX_LINK = 2, FIX_FLATPAK = 4 };

#define MAX_FINDINGS 12

/* ---------- the window clicked ---------- */

/* the window a program made (WM_STATE: what Deskpad frames), at or under w */
static Window client_of(Display *d, Window w, int depth)
{
	Atom ws = XInternAtom(d, "WM_STATE", False), type = None;
	int fmt;
	unsigned long n, after;
	unsigned char *v = NULL;
	if (XGetWindowProperty(d, w, ws, 0, 0, False, AnyPropertyType, &type, &fmt, &n, &after, &v) == Success && v)
		XFree(v);
	if (type != None)
		return w;
	Window r, p, *kids = NULL, found = None;
	unsigned nk = 0;
	if (depth < 4 && XQueryTree(d, w, &r, &p, &kids, &nk))
		for (unsigned i = 0; i < nk && !found; i++)
			found = client_of(d, kids[i], depth + 1);
	if (kids)
		XFree(kids);
	return found;
}

/* a crosshair until a window's clicked (Esc: none); its program's pid, its class as the name */
static int pick(char *name, size_t n)
{
	Display *d = ui_display();
	Window root = DefaultRootWindow(d);
	Cursor cross = XCreateFontCursor(d, XC_crosshair);
	int got = XGrabPointer(d, root, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, cross, CurrentTime);
	XFreeCursor(d, cross);
	if (got != GrabSuccess)
		return -1;
	XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
	XEvent e;
	Window target = None;
	for (;;) {
		XMaskEvent(d, ButtonPressMask | KeyPressMask, &e);
		if (e.type == ButtonPress) {
			target = e.xbutton.subwindow;
			break;
		}
		if (XLookupKeysym(&e.xkey, 0) == XK_Escape)
			break;
	}
	XUngrabKeyboard(d, CurrentTime);
	XUngrabPointer(d, CurrentTime);
	XFlush(d);
	Window w = target ? client_of(d, target, 0) : None;
	if (!w)
		return target ? 0 : -1;
	XClassHint ch = {0};
	*name = 0;
	if (XGetClassHint(d, w, &ch)) {
		snprintf(name, n, "%s", ch.res_class ? ch.res_class : "");
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	Atom type;
	int fmt;
	unsigned long items, after;
	unsigned char *v = NULL;
	long pid = 0;
	if (XGetWindowProperty(d, w, XInternAtom(d, "_NET_WM_PID", False), 0, 1, False, XA_CARDINAL, &type, &fmt, &items,
	                       &after, &v) == Success && v && items)
		pid = *(long *)v;
	if (v)
		XFree(v);
	return (int)pid;
}

/* ---------- what it is ---------- */

typedef struct {
	int pid, kits, packaging, fixes, n;
	char name[128];
	struct { const char *text; char detail[300]; } f[MAX_FINDINGS];
} Report;

static void add(Report *r, const char *text, const char *detail)
{
	if (r->n < MAX_FINDINGS) {
		r->f[r->n].text = text;
		snprintf(r->f[r->n].detail, sizeof r->f[0].detail, "%.299s", detail ? detail : "");
		r->n++;
	}
}

/* /proc/<pid>/<what>, whole (up to max) */
static char *proc_read(int pid, const char *what, size_t max, size_t *len)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%d/%s", pid, what);
	FILE *f = fopen(path, "r");
	if (!f)
		return NULL;
	char *s = malloc(max + 1);
	size_t k = s ? fread(s, 1, max, f) : 0;
	fclose(f);
	if (s)
		s[k] = 0;
	if (len)
		*len = k;
	return s;
}

static const char *env_get(const char *env, size_t len, const char *key)
{
	size_t kl = strlen(key);
	for (const char *p = env; p < env + len; p += strlen(p) + 1)
		if (!strncmp(p, key, kl) && p[kl] == '=')
			return p + kl + 1;
	return NULL;
}

static int has_lib(const char *maps, const char *lib)   /* ("/libgtk-3.so"...) */
{
	return maps && strstr(maps, lib) != NULL;
}

static void analyze(Report *r, const char *theme)
{
	struct stat st;
	char path[64];
	snprintf(path, sizeof path, "/proc/%d", r->pid);
	if (stat(path, &st) != 0) {
		add(r, N_("The program has closed."), NULL);
		return;
	}
	if (st.st_uid != getuid()) {
		char uid[16];
		snprintf(uid, sizeof uid, "%u", (unsigned)st.st_uid);
		add(r, N_("It runs as another user (user id %s), for example through sudo, so it reads that user's "
		          "settings, not yours."), uid);
		return;   /* (its environment and libraries can't be read) */
	}
	size_t elen = 0;
	char *env = proc_read(r->pid, "environ", 1u << 20, &elen), *maps = proc_read(r->pid, "maps", 4u << 20, NULL);
	char exe[1024] = "";
	snprintf(path, sizeof path, "/proc/%d/exe", r->pid);
	ssize_t el = readlink(path, exe, sizeof exe - 1);
	exe[el > 0 ? el : 0] = 0;
	if (!*r->name) {
		char *comm = proc_read(r->pid, "comm", 64, NULL);
		if (comm) {
			comm[strcspn(comm, "\n")] = 0;
			snprintf(r->name, sizeof r->name, "%s", comm);
		}
		free(comm);
	}
	static const struct { const char *lib; int kit; } libs[] = {
	    {"/libgtk-x11-2.0.so", K_GTK2}, {"/libgtk-3.so", K_GTK3}, {"/libgtk-4.so", K_GTK4},
	    {"/libadwaita-1.so", K_ADW},    {"/libQt5Gui.so", K_QT5}, {"/libQt6Gui.so", K_QT6}};
	for (size_t i = 0; i < sizeof libs / sizeof *libs; i++)
		if (has_lib(maps, libs[i].lib))
			r->kits |= libs[i].kit;
	snprintf(path, sizeof path, "/proc/%d/root/.flatpak-info", r->pid);
	if ((env && env_get(env, elen, "FLATPAK_ID")) || access(path, F_OK) == 0)
		r->packaging = P_FLATPAK;
	else if ((env && env_get(env, elen, "SNAP")) || !strncmp(exe, "/snap/", 6))
		r->packaging = P_SNAP;
	else if ((env && (env_get(env, elen, "APPIMAGE") || env_get(env, elen, "APPDIR"))) || strstr(exe, "/tmp/.mount_") ||
	         has_lib(maps, "/tmp/.mount_"))
		r->packaging = P_APPIMAGE;

	const char *gt = env ? env_get(env, elen, "GTK_THEME") : NULL;
	if (gt && *gt && r->kits & (K_GTK3 | K_GTK4 | K_ADW))
		add(r, N_("Its environment sets GTK_THEME=%s, which overrides every theme setting. Remove it from where the "
		          "program is started (its menu entry, a script, ~/.profile)."), gt);
	if (r->packaging == P_FLATPAK) {
		add(r, N_("It's a Flatpak program. Flatpak programs can't see the themes installed on the system, only themes "
		          "in your home folder that they're allowed to read."), NULL);
		r->fixes |= FIX_FLATPAK;
	} else if (r->packaging == P_SNAP)
		add(r, N_("It's a Snap program. Snaps only use themes packaged as snaps (gtk-common-themes, for example); "
		          "the system's themes don't reach them."), NULL);
	else if (r->packaging == P_APPIMAGE) {
		add(r, N_("It's an AppImage. AppImages bring their own GTK, which often doesn't look in /usr/share/themes, "
		          "only in your home folder."), NULL);
		r->fixes |= FIX_LINK;
	}
	if (r->kits & K_ADW)
		add(r, N_("It uses libadwaita (most of GNOME's newer programs). libadwaita ignores GTK themes on purpose: it "
		          "only follows the dark preference and, with the option on Appearance, deskpad-gtk's colors."), NULL);
	char css[1100];
	for (int k = 0; k < 2; k++)
		if ((r->kits & (k ? K_GTK4 | K_ADW : K_GTK3)) && looks_user_css(k, css, sizeof css)) {
			add(r, N_("%s exists. GTK loads it over every theme, so whatever it styles wins. Theme installers' "
			          "\"for libadwaita\" options leave one."), css);
			r->fixes |= FIX_CSS;
		}
	if (*theme) {
		int tk = themes_gtk_kits(theme);
		if (r->kits & K_GTK4 && !(r->kits & K_ADW) && !(tk & THEME_GTK4))
			add(r, N_("It's a GTK 4 program, and the theme %s has no GTK 4 version."), theme);
		if (r->kits & K_GTK3 && !(tk & THEME_GTK3) && !(r->kits & K_GTK2))
			add(r, N_("It's a GTK 3 program, and the theme %s has no GTK 3 version."), theme);
		if (r->kits & K_GTK2 && !(r->kits & K_GTK3) && !(tk & THEME_GTK2))
			add(r, N_("It's a GTK 2 program, and the theme %s has no GTK 2 version."), theme);
	}
	if (r->kits & (K_QT5 | K_QT6) && !(r->kits & (K_GTK2 | K_GTK3 | K_GTK4))) {
		const char *pt = env ? env_get(env, elen, "QT_QPA_PLATFORMTHEME") : NULL;
		if (!pt || (strcmp(pt, "qt5ct") && strcmp(pt, "qt6ct") && strcmp(pt, "gtk2") && strcmp(pt, "gtk3") &&
		            strcmp(pt, "kde")))
			add(r, N_("It's a Qt program started without Qt's GTK integration: QT_QPA_PLATFORMTHEME=gtk3 (which "
			          "Deskpad's session sets) lets it follow GTK's settings. Something set it otherwise, or the program "
			          "was started outside the session."), NULL);
	}
	if (!r->kits)
		add(r, N_("It doesn't use GTK or Qt: it draws its own interface (games, Java, Tk, Electron and the like), so "
		          "the theme can't reach it."), NULL);
	if (!r->n && r->kits & (K_GTK2 | K_GTK3 | K_GTK4) &&
	    XGetSelectionOwner(ui_display(), XInternAtom(ui_display(), "_XSETTINGS_S0", False)) == None)
		add(r, N_("Nothing tells open programs about the look (no XSETTINGS manager): they take it when they're "
		          "started again."), NULL);
	if (!r->n)
		add(r, N_("Nothing keeps it from the look. If it still looks wrong, start it again: it may have been open "
		          "since before the change."), NULL);
	free(env);
	free(maps);
}

/* ---------- the fixes ---------- */

static void data_home(char *out, size_t n)
{
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (dh && *dh == '/')
		snprintf(out, n, "%s", dh);
	else
		snprintf(out, n, "%s/.local/share", home ? home : "");
}

/* AppImages' GTK often doesn't look in /usr/share, but every GTK looks in the home folder: the themes linked
   there (the GTK theme, the icons, the pointers). How many */
static int link_home(void)
{
	char path[1024], dh[1024], names[3][64];
	Config *c = cpl_deskpad_config(path, sizeof path);
	snprintf(names[0], 64, "%s", config_get(c, "appearance", "gtk_theme", "deskpad-gtk"));
	snprintf(names[1], 64, "%s", config_get(c, "appearance", "icon_theme", "deskpad"));
	snprintf(names[2], 64, "%s", config_get(c, "appearance", "cursor_theme", "deskpad"));
	config_free(c);
	data_home(dh, sizeof dh);
	int done = 0;
	for (int i = 0; i < 3; i++) {
		char src[1200], dst[1300];
		const char *sub = i ? "icons" : "themes";
		if (!*names[i] || !themes_find(i ? THEME_ICONS : THEME_GTK, names[i], src, sizeof src))
			continue;
		snprintf(dst, sizeof dst, "%s/%s/%s", dh, sub, names[i]);
		struct stat st;
		if (lstat(dst, &st) == 0 || !strncmp(src, dh, strlen(dh)) || strstr(src, "/.themes/") || strstr(src, "/.icons/"))
			continue;   /* (in a home folder already) */
		char dir[1200];
		snprintf(dir, sizeof dir, "%s/%s", dh, sub);
		mkdir(dh, 0755);
		mkdir(dir, 0755);
		done += symlink(src, dst) == 0;
	}
	return done;
}

static void flatpak_done(int code, const char *out, void *arg)
{
	(void)out, (void)arg;
	ui_message(_("Check a Program"), code == 0 ? _("Done. Start the program again.")
	                                           : _("That didn't work: the theme couldn't be copied, or Flatpak's "
	                                               "permissions couldn't be set."));
}

/* Flatpak programs only read themes in the home folder, and only when allowed: the GTK theme copied there, and
   every Flatpak program allowed to read the home folder's themes and icons */
static void flatpak_fix(void)
{
	char path[1024], theme[64], src[1200], dh[1024], dst[1200];
	Config *c = cpl_deskpad_config(path, sizeof path);
	snprintf(theme, sizeof theme, "%s", config_get(c, "appearance", "gtk_theme", "deskpad-gtk"));
	config_free(c);
	data_home(dh, sizeof dh);
	snprintf(dst, sizeof dst, "%s/themes/%s", dh, theme);
	if (!*theme || !themes_find(THEME_GTK, theme, src, sizeof src))
		*src = 0;
	char *const argv[] = {
	    "sh", "-c",
	    "set -e\n"
	    "if [ -n \"$1\" ] && { [ ! -d \"$2\" ] || [ -L \"$2\" ]; } && [ \"$(realpath \"$1\")\" != \"$(realpath -m \"$2\")\" ]; then\n"
	    "  rm -f \"$2\"; mkdir -p \"$(dirname \"$2\")\"; cp -rL \"$1\" \"$2\"\nfi\n"
	    "command -v flatpak >/dev/null || exit 0\n"
	    "flatpak override --user --filesystem=xdg-data/themes:ro --filesystem=~/.themes:ro "
	    "--filesystem=xdg-data/icons:ro --filesystem=~/.icons:ro --filesystem=xdg-config/gtk-3.0:ro "
	    "--filesystem=xdg-config/gtk-4.0:ro",
	    "sh", src, dst, NULL};
	if (sys_run_bg(argv, flatpak_done, NULL) < 0)
		flatpak_done(1, "", NULL);
}

/* ---------- the report ---------- */

static UiWindow *rep;
static void (*fixed)(void);   /* (the page, told when a fix was made) */

static void rep_gone(UiWindow *uw)
{
	(void)uw;
	rep = NULL;
}

static void close_clicked(Widget *w)
{
	ui_close(w->win);
}

static void fix_clicked(Widget *w)
{
	int fix = (int)(long)w->data;
	const char *msg;
	if (fix == FIX_FLATPAK) {
		flatpak_fix();   /* (in the background: it says when it's done) */
		msg = NULL;
	} else if (fix == FIX_CSS)
		msg = looks_user_css_off() ? _("Renamed, nothing deleted (they end in .deskpad-off now). Start the program "
		                               "again.") : _("There was nothing to turn off.");
	else
		msg = link_home() ? _("Linked into your home folder. Start the program again.")
		                  : _("The themes are in your home folder already.");
	w->disabled = 1;
	ui_redraw(w->win);
	if (fixed)
		fixed();
	if (!msg)
		return;
	ui_message(_("Check a Program"), msg);
}

static void show(const Report *r, UiWindow *owner)
{
	if (rep)
		ui_close(rep);
	int W = 440, nfix = !!(r->fixes & FIX_CSS) + !!(r->fixes & FIX_LINK) + !!(r->fixes & FIX_FLATPAK);
	char text[MAX_FINDINGS][600];
	int lines[MAX_FINDINGS], H = 44 + 12 + 35 + nfix * 30;   /* (the head, the findings, the fixes, Close) */
	BFont *f = ui_font(0);
	for (int i = 0; i < r->n; i++) {   /* (each finding: as many lines as it takes) */
		char t[500];
		snprintf(t, sizeof t, _(r->f[i].text), r->f[i].detail);
		snprintf(text[i], sizeof text[i], "%s", t);
		lines[i] = ui_text_lines(text[i], W - 32, 0);
		H += lines[i] * (font_height(f) + 1) + 8;
	}
	char title[200];
	snprintf(title, sizeof title, _("Why %s looks different"), *r->name ? r->name : "?");
	rep = ui_window(title, W, H, 1);
	if (!rep)
		return;
	rep->on_destroy = rep_gone;
	XSetTransientForHint(ui_display(), rep->xwin, owner->xwin);
	ui_window_icon_named(rep, "preferences-desktop-display");
	char kits[160] = "";
	static const char *const names[] = {"GTK 2", "GTK 3", "GTK 4", "libadwaita", "Qt 5", "Qt 6"};
	for (int i = 0; i < 6; i++)
		if (r->kits & 1 << i) {
			size_t k = strlen(kits);
			snprintf(kits + k, sizeof kits - k, "%s%s", k ? ", " : "", names[i]);
		}
	char head[300];
	snprintf(head, sizeof head, _("Toolkit: %s"), *kits ? kits : _("none found"));
	Widget *h = ui_add(rep, UI_LABEL, 16, 16, W - 32, 16, head);
	h->value = 1;   /* (bold) */
	int y = 44;
	for (int i = 0; i < r->n; i++) {
		int lh = lines[i] * (font_height(f) + 1);
		ui_add(rep, UI_LABEL, 16, y, W - 32, lh, text[i]);
		y += lh + 8;
	}
	static const struct { int fix; const char *label; } fx[] = {
	    {FIX_CSS, N_("Turn the Override Off")},
	    {FIX_LINK, N_("Link the Themes into My Home Folder")},
	    {FIX_FLATPAK, N_("Copy the Theme Home and Let Flatpak Read It")}};
	for (size_t i = 0; i < sizeof fx / sizeof *fx; i++)
		if (r->fixes & fx[i].fix) {
			const char *l = _(fx[i].label);
			int bw = ui_text_w(l, 0) + 24;
			Widget *b = ui_add(rep, UI_BUTTON, 16, y + 4, bw < 120 ? 120 : bw, 23, l);
			b->data = (void *)(long)fx[i].fix;
			b->on_change = fix_clicked;
			y += 30;
		}
	Widget *c = ui_add(rep, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_default = c->is_cancel = 1;
	c->on_change = close_clicked;
	rep->focus = c;
	ui_show(rep);
}

void appcheck_run(UiWindow *owner, void (*changed)(void))
{
	fixed = changed;
	char name[128];
	int pid = pick(name, sizeof name);
	if (pid < 0)
		return;   /* (Esc, or the pointer couldn't be had) */
	if (!pid) {
		ui_message(_("Check a Program"), _("That window doesn't say which program it belongs to."));
		return;
	}
	Report r = {.pid = pid};
	snprintf(r.name, sizeof r.name, "%s", name);
	char path[1024], theme[64];
	Config *c = cpl_deskpad_config(path, sizeof path);
	snprintf(theme, sizeof theme, "%s", config_get(c, "appearance", "gtk_theme", "deskpad-gtk"));
	config_free(c);
	analyze(&r, theme);
	show(&r, owner);
}
