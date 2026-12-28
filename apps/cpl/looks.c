/* Display > Appearance > Fonts and Effects (brought over from XControl's Appearance page): GTK's interface font,
 * how fonts are smoothed (antialiasing, hinting, subpixel order), the dark variant of programs that have one, GTK's
 * event and feedback sounds and its animations. Qt programs follow GTK's settings through Qt's own GTK 3 platform
 * theme (QT_QPA_PLATFORMTHEME=gtk3, which Deskpad's session sets); for those who chose qt5ct/qt6ct instead, the
 * icons and the font are copied into theirs. The others can have Qt's classic style (common/qtlook.c).
 *
 * Every toolkit reads a different place, so Apply writes them all (the rest of each file kept):
 *   - GTK 2, 3 and 4 programs as they run: Deskpad's XSETTINGS ([appearance] in deskpad.conf: src/xsettings.c),
 *     and the Xft resources for programs that aren't GTK's;
 *   - GTK 3 and 4 when they start, for what XSETTINGS can't say (the dark variant) or when another settings
 *     daemon runs: ~/.config/gtk-3.0/settings.ini and gtk-4.0/settings.ini; GTK 2: ~/.gtkrc-2.0;
 *   - libadwaita and the portals: GNOME's settings (gsettings org.gnome.desktop.interface: color-scheme...);
 *   - Qt through qt5ct/qt6ct, when the session uses them: their qt5ct.conf, qt6ct.conf.
 * Settings in deskpad.conf that were never set fall back to what GTK's settings.ini has, then GTK's defaults. */
#include "cpl.h"
#include "fontpref.h"
#include "qtlook.h"
#include "sys.h"

#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const hint_styles[4] = {"hintnone", "hintslight", "hintmedium", "hintfull"};
static const char *const hint_names[4] = {N_("None"), N_("Slight (recommended)"), N_("Medium"),
                                          N_("Full (sharpest, changes letter shapes)")};
static const char *const subpixels[5] = {"none", "rgb", "bgr", "vrgb", "vbgr"};
static const char *const subpixel_names[5] = {N_("Off (grayscale; for CRTs, projectors, rotated screens)"),
                                              N_("RGB (most LCD monitors)"), N_("BGR"), N_("Vertical RGB"),
                                              N_("Vertical BGR")};

/* ---------- the settings ---------- */

typedef struct {
	char font[128];                 /* "Family Size" */
	int antialias, hinting, hint_style, subpixel;   /* hint_style: none, slight, medium, full; subpixel: none, rgb,
	                                                   bgr, vrgb, vbgr */
	int prefer_dark, event_sounds, input_sounds, animations, qt, qt_classic;
	int set;                        /* (set here once: until then GTK's own, and its files only get the themes) */
} Look;

static int truthy(const char *v)
{
	return v && (!strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes"));
}

static int index_of(const char *const *list, int n, const char *v, int fallback)
{
	for (int i = 0; v && i < n; i++)
		if (!strcmp(list[i], v))
			return i;
	return fallback;
}

static void look_read(Look *l)
{
	char path[1024], ini[1100];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_user_file(ini, sizeof ini, "gtk-3.0/settings.ini");
	Config *g = config_load(ini);
	/* (each: deskpad.conf's, else GTK's own settings.ini's, else GTK's default) */
#define FROM(key, gkey, dflt) config_get(c, "appearance", key, config_get(g, "Settings", gkey, dflt))
	snprintf(l->font, sizeof l->font, "%s", FROM("font", "gtk-font-name", "Sans 10"));
	l->antialias = truthy(FROM("antialias", "gtk-xft-antialias", "1"));
	l->hinting = truthy(FROM("hinting", "gtk-xft-hinting", "1"));
	l->hint_style = index_of(hint_styles, 4, FROM("hint_style", "gtk-xft-hintstyle", "hintslight"), 1);
	l->subpixel = index_of(subpixels, 5, FROM("subpixel", "gtk-xft-rgba", "none"), 0);
	l->prefer_dark = truthy(FROM("prefer_dark", "gtk-application-prefer-dark-theme", "0"));
	l->event_sounds = truthy(FROM("event_sounds", "gtk-enable-event-sounds", "1"));
	l->input_sounds = truthy(FROM("input_sounds", "gtk-enable-input-feedback-sounds", "1"));
	l->animations = truthy(FROM("animations", "gtk-enable-animations", "1"));
#undef FROM
	l->qt = config_bool(c, "appearance", "qt", 1);
	l->qt_classic = config_bool(c, "appearance", "qt_classic", 0);
	l->set = config_get(c, "appearance", "font", NULL) != NULL;
	config_free(g);
	config_free(c);
}

static void look_save(Config *c, const Look *l)
{
	config_set(c, "appearance", "font", l->font);
	config_set_bool(c, "appearance", "antialias", l->antialias);
	config_set_bool(c, "appearance", "hinting", l->hinting);
	config_set(c, "appearance", "hint_style", hint_styles[l->hint_style]);
	config_set(c, "appearance", "subpixel", subpixels[l->subpixel]);
	config_set_bool(c, "appearance", "prefer_dark", l->prefer_dark);
	config_set_bool(c, "appearance", "event_sounds", l->event_sounds);
	config_set_bool(c, "appearance", "input_sounds", l->input_sounds);
	config_set_bool(c, "appearance", "animations", l->animations);
	config_set_bool(c, "appearance", "qt", l->qt);
	config_set_bool(c, "appearance", "qt_classic", l->qt_classic);
}

/* ---------- where the toolkits read them ---------- */

/* GTK 4's version, from its library's name (libgtk-4.so.1.2000.x is 4.20); 0 when it can't be told */
static int gtk4_minor(void)
{
	static const char *const pats[] = {"/usr/lib/libgtk-4.so.1.*", "/usr/lib64/libgtk-4.so.1.*",
	                                   "/usr/lib/*-linux-gnu/libgtk-4.so.1.*"};
	for (size_t k = 0; k < sizeof pats / sizeof *pats; k++) {
		glob_t gl;
		if (glob(pats[k], 0, NULL, &gl) != 0)
			continue;
		int minor = 0;
		for (size_t i = 0; i < gl.gl_pathc && !minor; i++) {
			const char *v = strstr(gl.gl_pathv[i], ".so.1.");
			int n = v ? atoi(v + 6) : 0;
			minor = n >= 100 ? n / 100 : 0;
		}
		globfree(&gl);
		if (minor)
			return minor;
	}
	return 0;
}

static void ini_settings(const char *sub, const Look *l, const char *theme, const char *icons, const char *cursor,
                         int cursor_size, int gtk4)
{
	char path[1100], v[16];
	config_user_file(path, sizeof path, sub);
	Config *c = config_load(path);
	if (*theme)
		config_set(c, "Settings", "gtk-theme-name", theme);
	if (*icons)
		config_set(c, "Settings", "gtk-icon-theme-name", icons);
	if (*cursor) {
		config_set(c, "Settings", "gtk-cursor-theme-name", cursor);
		snprintf(v, sizeof v, "%d", cursor_size);
		config_set(c, "Settings", "gtk-cursor-theme-size", v);
	}
	if (!l->set) {   /* (the fonts and effects never set here: GTK's own, as they are) */
		config_save(c, path);
		config_free(c);
		return;
	}
	config_set(c, "Settings", "gtk-font-name", l->font);
	config_set(c, "Settings", "gtk-application-prefer-dark-theme", l->prefer_dark ? "true" : "false");
	config_set(c, "Settings", "gtk-enable-event-sounds", l->event_sounds ? "true" : "false");
	config_set(c, "Settings", "gtk-enable-input-feedback-sounds", l->input_sounds ? "true" : "false");
	config_set(c, "Settings", "gtk-enable-animations", l->animations ? "true" : "false");
	if (!gtk4) {   /* (GTK 4 dropped these) */
		config_set(c, "Settings", "gtk-xft-antialias", l->antialias ? "1" : "0");
		config_set(c, "Settings", "gtk-xft-hinting", l->hinting ? "1" : "0");
		config_set(c, "Settings", "gtk-xft-hintstyle", hint_styles[l->hint_style]);
		config_set(c, "Settings", "gtk-xft-rgba", subpixels[l->subpixel]);
	} else {
		/* (GTK 4.20 on takes the dark variant only from this, and nothing gives it on X11; older ones warn about
		   a key they don't know) */
		int minor = gtk4_minor();
		if (!minor || minor >= 20)
			config_set(c, "Settings", "gtk-interface-color-scheme", l->prefer_dark ? "dark" : "default");
	}
	config_save(c, path);
	config_free(c);
}

/* ~/.gtkrc-2.0: our keys replaced where they are, added where they aren't, every other line kept */
static void gtkrc2(const Look *l, const char *theme, const char *icons)
{
	const char *home = getenv("HOME");
	char path[1100], keys[8][40], vals[8][160];
	snprintf(path, sizeof path, "%s/.gtkrc-2.0", home ? home : "");
	int n = 0;
#define KEY(k, fmt, ...) (snprintf(keys[n], sizeof keys[n], "%s", k), snprintf(vals[n], sizeof vals[n], fmt, __VA_ARGS__), n++)
	if (*theme)
		KEY("gtk-theme-name", "\"%s\"", theme);
	if (*icons)
		KEY("gtk-icon-theme-name", "\"%s\"", icons);
	if (l->set) {
		KEY("gtk-font-name", "\"%s\"", l->font);
		KEY("gtk-xft-antialias", "%d", l->antialias);
		KEY("gtk-xft-hinting", "%d", l->hinting);
		KEY("gtk-xft-hintstyle", "\"%s\"", hint_styles[l->hint_style]);
		KEY("gtk-xft-rgba", "\"%s\"", subpixels[l->subpixel]);
		KEY("gtk-enable-event-sounds", "%d", l->event_sounds);
	}
#undef KEY
	char *old = config_read_text(path, 1u << 20);
	size_t cap = 16;
	for (const char *p = old ? old : ""; *p; p++)
		cap += *p == '\n';
	char **lines = calloc(cap + (size_t)n, sizeof *lines);
	if (!lines) {
		free(old);
		return;
	}
	int nl = 0, seen[8] = {0};
	for (char *s = old, *next; s && *s; s = next) {   /* (every line, the blank ones too) */
		next = strchr(s, '\n');
		if (next)
			*next++ = 0;
		const char *k = s + strspn(s, " \t");
		int which = -1;
		for (int i = 0; i < n && which < 0; i++)
			if (!strncmp(k, keys[i], strlen(keys[i])) && strchr(" \t=", k[strlen(keys[i])]))
				which = i;
		if (which >= 0 && seen[which])
			continue;   /* (a key twice: once is enough) */
		if (which >= 0)
			seen[which] = 1;
		if (which >= 0 ? asprintf(&lines[nl], "%s=%s", keys[which], vals[which]) >= 0 : !!(lines[nl] = strdup(s)))
			nl++;
	}
	for (int i = 0; i < n; i++)
		if (!seen[i] && asprintf(&lines[nl], "%s=%s", keys[i], vals[i]) >= 0)
			nl++;
	config_save_lines(path, lines, nl);
	for (int i = 0; i < nl; i++)
		free(lines[i]);
	free(lines);
	free(old);
}

/* qt5ct/qt6ct's own file, for each of them that's installed */
static void qt_conf(const Look *l, const char *icons)
{
	char family[128];
	int size = 10;
	snprintf(family, sizeof family, "%s", l->font);
	char *sp = strrchr(family, ' ');   /* ("Family Name 11": the size last) */
	if (sp && atoi(sp + 1) > 0)
		size = atoi(sp + 1), *sp = 0;
	for (int v = 5; v <= 6; v++) {
		char tool[8], path[1100], sub[32], font[200];
		snprintf(tool, sizeof tool, "qt%dct", v);
		if (!config_in_path(tool))
			continue;
		snprintf(sub, sizeof sub, "%s/%s.conf", tool, tool);
		config_user_file(path, sizeof path, sub);
		Config *c = config_load(path);
		if (*icons)
			config_set(c, "Appearance", "icon_theme", icons);
		snprintf(font, sizeof font, "\"%s,%d,-1,5,50,0,0,0,0,0\"", family, size);
		config_set(c, "Fonts", "general", font);
		config_save(c, path);
		config_free(c);
	}
}

/* GNOME's settings (libadwaita, the portals, GNOME's programs), when they're there: in the background */
static void gnome_settings(const Look *l, const char *theme, const char *icons, const char *cursor, int cursor_size)
{
	static const char *const hints[4] = {"none", "slight", "medium", "full"};
	char size[16];
	snprintf(size, sizeof size, "%d", cursor_size);
	const char *aa = !l->antialias ? "none" : l->subpixel ? "rgba" : "grayscale";
	/* (the values as the script's arguments: nothing of them is read as the shell's) */
	char *const argv[] = {
	    "sh", "-c",
	    "command -v gsettings >/dev/null || exit 0; s=org.gnome.desktop.interface\n"
	    "gsettings list-keys $s >/dev/null 2>&1 || exit 0\n"
	    "gsettings set $s color-scheme \"$1\"; gsettings set $s font-name \"$2\"; gsettings set $s font-antialiasing \"$3\"\n"
	    "gsettings set $s font-hinting \"$4\"; gsettings set $s enable-animations \"$5\"\n"
	    "[ -n \"$6\" ] && gsettings set $s gtk-theme \"$6\"; [ -n \"$7\" ] && gsettings set $s icon-theme \"$7\"\n"
	    "[ -n \"$8\" ] && { gsettings set $s cursor-theme \"$8\"; gsettings set $s cursor-size \"$9\"; }\n"
	    "gsettings set org.gnome.desktop.sound event-sounds \"${10}\" 2>/dev/null\n"
	    "gsettings set org.gnome.desktop.sound input-feedback-sounds \"${11}\" 2>/dev/null; exit 0",
	    "sh", l->prefer_dark ? "prefer-dark" : "default", (char *)l->font, (char *)aa,
	    (char *)(l->hinting ? hints[l->hint_style] : "none"), l->animations ? "true" : "false", (char *)theme,
	    (char *)icons, (char *)cursor, size, l->event_sounds ? "true" : "false", l->input_sounds ? "true" : "false",
	    NULL};
	sys_spawn(argv);
}

/* the session's Qt platform theme: qt5ct/qt6ct (QT_QPA_PLATFORMTHEME), installed */
static int looks_qt_ct(void)
{
	const char *pt = getenv("QT_QPA_PLATFORMTHEME");
	return pt && (!strncmp(pt, "qt5ct", 5) || !strncmp(pt, "qt6ct", 5)) &&
	       (config_in_path("qt5ct") || config_in_path("qt6ct"));
}

void looks_write_files(void)
{
	char path[1024], theme[64], icons[64], cursor[64];
	Config *c = cpl_deskpad_config(path, sizeof path);
	snprintf(theme, sizeof theme, "%s", config_get(c, "appearance", "gtk_theme", "deskpad-gtk"));
	snprintf(icons, sizeof icons, "%s", config_get(c, "appearance", "icon_theme", "deskpad"));
	snprintf(cursor, sizeof cursor, "%s", config_get(c, "appearance", "cursor_theme", "deskpad"));
	int cursor_size = config_int(c, "appearance", "cursor_size", 24);
	config_free(c);
	Look l;
	look_read(&l);
	ini_settings("gtk-3.0/settings.ini", &l, theme, icons, cursor, cursor_size, 0);
	ini_settings("gtk-4.0/settings.ini", &l, theme, icons, cursor, cursor_size, 1);
	gtkrc2(&l, theme, icons);
	if (l.set && l.qt && looks_qt_ct())
		qt_conf(&l, icons);
	if (l.set)
		gnome_settings(&l, theme, icons, cursor, cursor_size);
}

/* ---------- a user's gtk.css over every theme ---------- */

static int is_link(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

/* ~/.config/gtk-N.0/gtk.css, when there's more in it than comments and Deskpad's own libadwaita block: GTK loads
   it over any theme, so whatever it styles wins (themes' "for libadwaita" installers leave one). Its path into out,
   to be shown ("~/" for the home folder) */
int looks_user_css(int gtk4, char *out, size_t n)
{
	config_user_file(out, n, gtk4 ? "gtk-4.0/gtk.css" : "gtk-3.0/gtk.css");
	char *s = config_read_text(out, 16u << 20);
	if (!s)
		return 0;
	char *b = strstr(s, ADW_BEGIN), *e = b ? strstr(b, ADW_END) : NULL;
	if (b && e)   /* (ours: not counted) */
		memmove(b, e + strlen(ADW_END), strlen(e + strlen(ADW_END)) + 1);
	int code = 0;
	for (char *p = s; *p && !code;) {
		if (p[0] == '/' && p[1] == '*') {
			char *end = strstr(p + 2, "*/");
			p = end ? end + 2 : p + strlen(p);
		} else
			code = !strchr(" \t\r\n", *p++);
	}
	free(s);
	const char *home = getenv("HOME");
	size_t hl = home ? strlen(home) : 0;
	if (code && hl > 1 && !strncmp(out, home, hl) && out[hl] == '/') {   /* (to be shown: ~/.config/...) */
		out[0] = '~';
		memmove(out + 1, out + hl, strlen(out + hl) + 1);
	}
	return code;
}

/* out of the way, nothing deleted: gtk.css (gtk-dark.css and assets/ with it) renamed to *.deskpad-off;
   Deskpad's libadwaita colours put back when they were on. How many were renamed */
int looks_user_css_off(void)
{
	int adw = adwaita_colours_on(), done = 0;
	for (int k = 0; k < 2; k++) {
		char css[1100];
		if (!looks_user_css(k, css, sizeof css))
			continue;
		static const char *const names[] = {"gtk.css", "gtk-dark.css", "assets"};
		for (int i = 0; i < 3; i++) {
			char path[1100], to[1200], sub[32];
			snprintf(sub, sizeof sub, "gtk-%d.0/%s", k ? 4 : 3, names[i]);
			config_user_file(path, sizeof path, sub);
			if (access(path, F_OK) != 0 && !is_link(path))
				continue;
			snprintf(to, sizeof to, "%s.deskpad-off", path);
			for (int m = 2; access(to, F_OK) == 0 || is_link(to); m++)
				snprintf(to, sizeof to, "%s.deskpad-off%d", path, m);
			done += rename(path, to) == 0;
		}
	}
	if (adw && !adwaita_colours_on())
		adwaita_colours_set(1);
	return done;
}

/* ---------- the dialog ---------- */

static UiWindow *dlg;
static Widget *fam_c, *size_c, *aa_chk, *hint_c, *rgba_c, *dark_chk, *ev_chk, *in_chk, *anim_chk, *qt_chk, *classic_chk;
static char **families;
static int nfamilies;
static void (*on_done)(void);

static const int sizes[] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 18, 20, 24};
#define NSIZES ((int)(sizeof sizes / sizeof *sizes))

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

static void ok_clicked(Widget *w)
{
	Look l;
	look_read(&l);
	int fs = size_c->value >= 0 && size_c->value < NSIZES ? sizes[size_c->value] : 10;
	snprintf(l.font, sizeof l.font, "%s %d", fam_c->value >= 0 && fam_c->value < nfamilies ? families[fam_c->value] : "Sans",
	         fs);
	l.antialias = aa_chk->value, l.hint_style = hint_c->value >= 0 ? hint_c->value : 1, l.hinting = l.hint_style > 0;
	l.subpixel = rgba_c->value >= 0 ? rgba_c->value : 0;
	l.prefer_dark = dark_chk->value, l.event_sounds = ev_chk->value, l.input_sounds = in_chk->value;
	l.animations = anim_chk->value;
	if (qt_chk)
		l.qt = qt_chk->value;
	if (classic_chk && !classic_chk->disabled)
		l.qt_classic = classic_chk->value;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	look_save(c, &l);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok) {
		ui_message(_("Fonts and Effects"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
		return;
	}
	looks_write_files();
	ui_deskpad_command("reload");
	ui_close(w->win);
	if (on_done)
		on_done();
}

static void cancel_clicked(Widget *w)
{
	ui_close(w->win);
}

void looks_dialog(UiWindow *owner, void (*done)(void))
{
	if (dlg) {
		XRaiseWindow(ui_display(), dlg->xwin);
		return;
	}
	on_done = done;
	if (!families)
		nfamilies = fontpref_families(&families);
	Look l;
	look_read(&l);
	int qt = looks_qt_ct(), W = 480, H = qt ? 388 : 426;
	dlg = ui_window(_("Fonts and Effects"), W, H, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	XSetTransientForHint(ui_display(), dlg->xwin, owner->xwin);
	ui_window_icon_named(dlg, "preferences-desktop-display");
	/* (the labels as wide as the longest, the boxes after them) */
	const char *fl = _("Interface font:"), *hl = _("Hinting:"), *rl = _("Subpixel order:");
	int lw = ui_text_w(fl, 0), t;
	lw = (t = ui_text_w(hl, 0)) > lw ? t : lw;
	lw = (t = ui_text_w(rl, 0)) > lw ? t : lw;
	lw += 10;
	int x = 24, cx = x + lw, cw = W - 24 - cx;
	ui_add(dlg, UI_GROUP, 12, 8, W - 24, 132, _("Fonts"));
	ui_add(dlg, UI_LABEL, x, 32, lw, 16, fl);
	fam_c = ui_add(dlg, UI_COMBO, cx, 28, cw - 66, 21, "");
	size_c = ui_add(dlg, UI_COMBO, cx + cw - 60, 28, 60, 21, "");
	/* (the family: everything before the size, "Noto Sans 10" -> "Noto Sans"; one that isn't installed added) */
	char fam[128];
	snprintf(fam, sizeof fam, "%s", l.font);
	char *sp = strrchr(fam, ' ');
	int fsize = sp && atoi(sp + 1) > 0 ? atoi(sp + 1) : 10;
	if (sp && atoi(sp + 1) > 0)
		*sp = 0;
	int fi = -1;
	for (int i = 0; i < nfamilies && fi < 0; i++)
		if (!strcmp(families[i], fam))
			fi = i;
	if (fi < 0) {
		char **nf = realloc(families, (size_t)(nfamilies + 1) * sizeof *nf);
		if (nf && (nf[nfamilies] = strdup(fam)))
			families = nf, fi = nfamilies++;
		else if (nf)
			families = nf;
	}
	ui_set_items(fam_c, (const char **)families, nfamilies);
	fam_c->value = fi;
	char size_txt[NSIZES][8];
	const char *size_items[NSIZES];
	int si = 3;
	for (int i = 0; i < NSIZES; i++) {
		snprintf(size_txt[i], sizeof size_txt[i], "%d", sizes[i]);
		size_items[i] = size_txt[i];
		if (abs(sizes[i] - fsize) < abs(sizes[si] - fsize))   /* (one that isn't listed: the nearest) */
			si = i;
	}
	ui_set_items(size_c, size_items, NSIZES);
	size_c->value = si;
	aa_chk = ui_add(dlg, UI_CHECK, x, 58, W - 48, 18, _("Smooth edges (antialiasing)"));
	aa_chk->value = l.antialias;
	ui_add(dlg, UI_LABEL, x, 88, lw, 16, hl);
	hint_c = ui_add(dlg, UI_COMBO, cx, 84, cw, 21, "");
	const char *hn[4];
	for (int i = 0; i < 4; i++)
		hn[i] = _(hint_names[i]);
	ui_set_items(hint_c, hn, 4);
	hint_c->value = l.hinting ? l.hint_style : 0;
	ui_add(dlg, UI_LABEL, x, 114, lw, 16, rl);
	rgba_c = ui_add(dlg, UI_COMBO, cx, 110, cw, 21, "");
	const char *rn[5];
	for (int i = 0; i < 5; i++)
		rn[i] = _(subpixel_names[i]);
	ui_set_items(rgba_c, rn, 5);
	rgba_c->value = l.subpixel;

	ui_add(dlg, UI_GROUP, 12, 150, W - 24, qt ? 128 : 152, _("Programs"));
	dark_chk = ui_add(dlg, UI_CHECK, x, 172, W - 48, 18, _("Prefer dark (programs that have a dark version, libadwaita's too)"));
	ev_chk = ui_add(dlg, UI_CHECK, x, 196, W - 48, 18, _("Event sounds (alerts, errors, finished tasks)"));
	in_chk = ui_add(dlg, UI_CHECK, x, 220, W - 48, 18, _("Feedback sounds on clicks and key presses"));
	anim_chk = ui_add(dlg, UI_CHECK, x, 244, W - 48, 18, _("Animations (menus, pop-ups and switches fading and sliding)"));
	dark_chk->value = l.prefer_dark, ev_chk->value = l.event_sounds, in_chk->value = l.input_sounds;
	anim_chk->value = l.animations;
	int y = 288;
	qt_chk = classic_chk = NULL;
	if (qt) {
		qt_chk = ui_add(dlg, UI_CHECK, 12, y, W - 24, 18, _("Also give Qt programs the icons and the font (qt5ct/qt6ct)"));
		qt_chk->value = l.qt;
		y += 26;
	} else {   /* (Qt's GTK 3 platform theme: they follow GTK's settings, nothing to copy) */
		const char *own = qtlook_ours(1) ? NULL : getenv(qtlook_vars[1]);   /* (the user's own: it wins) */
		classic_chk = ui_add(dlg, UI_CHECK, x, 268, W - 48, 18, _("Classic buttons and scroll bars in Qt programs"));
		classic_chk->value = own && *own ? !strcasecmp(own, "windows") : l.qt_classic;
		classic_chk->disabled = own && *own;
		y += 24;
		ui_add(dlg, UI_LABEL, 12, y, W - 24, 30, _("Qt programs follow these through Qt's GTK integration, when "
		                                          "they're started."));
		y += 40;
	}
	ui_add(dlg, UI_LABEL, 12, y, W - 24, 30,
	       _("GTK programs follow these at once, except the dark preference: programs that are open take it when "
	         "they're started again."));
	Widget *ok = ui_add(dlg, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = ok_clicked;
	Widget *cn = ui_add(dlg, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	cn->is_cancel = 1;
	cn->on_change = cancel_clicked;
	dlg->focus = fam_c;
	ui_show(dlg);
}
