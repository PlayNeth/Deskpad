/* deskpad-fonts: the Fonts folder. Every font installed (fontconfig's list of them: the system's and the user's
 * own), as a folder of them; opening one shows it the way Windows' font viewer does: what it is, its alphabet,
 * a sentence at a run of sizes. File > Install New Font copies a font file into the user's fonts
 * (~/.local/share/fonts), where every program finds it; Delete removes one of those. The system's fonts belong to
 * its packages and are left alone.
 *
 *   deskpad-fonts          the folder
 *   deskpad-fonts FILE     that font file shown (installed or not), with a button to install it
 */
#define _GNU_SOURCE
#include "browse.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "ui.h"

#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
	char name[200];   /* "DejaVu Sans Bold" */
	char file[PATH_MAX];
	int index;
	int user;         /* it's one of the user's own (it can be deleted) */
	long long size;
} FontFile;

static UiWindow *win;
static Widget *menubar, *list, *status;
static FontFile *fonts;
static int nfonts;

/* ----- the fonts there are ----- */

static void user_fonts_dir(char *out, size_t n)
{
	const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (data && *data)
		snprintf(out, n, "%s/fonts", data);
	else
		snprintf(out, n, "%s/.local/share/fonts", home ? home : "");
}

static int by_name(const void *a, const void *b)
{
	int c = strcasecmp(((const FontFile *)a)->name, ((const FontFile *)b)->name);
	return c ? c : strcmp(((const FontFile *)a)->file, ((const FontFile *)b)->file);
}

static void gather(void)
{
	const char *home = getenv("HOME");
	size_t hl = home ? strlen(home) : 0;
	FcPattern *pat = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_STYLE, FC_FILE, FC_INDEX, (char *)NULL);
	FcFontSet *fs = pat && os ? FcFontList(NULL, pat, os) : NULL;
	free(fonts);
	fonts = fs ? calloc((size_t)fs->nfont + 1, sizeof *fonts) : NULL;
	nfonts = 0;
	for (int i = 0; fonts && i < fs->nfont; i++) {
		FcChar8 *family, *style = NULL, *file;
		int index = 0;
		if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &family) != FcResultMatch ||
		    FcPatternGetString(fs->fonts[i], FC_FILE, 0, &file) != FcResultMatch)
			continue;
		FcPatternGetString(fs->fonts[i], FC_STYLE, 0, &style);
		FcPatternGetInteger(fs->fonts[i], FC_INDEX, 0, &index);
		if (index >> 16)   /* (a variable font's named instances: the font itself is listed) */
			continue;
		FontFile *f = &fonts[nfonts++];
		int plain = !style || !strcasecmp((const char *)style, "Regular") || !strcasecmp((const char *)style, "Book") ||
		            !strcasecmp((const char *)style, "Roman") || !strcasecmp((const char *)style, "Normal");
		snprintf(f->name, sizeof f->name, plain ? "%s" : "%s %s", (const char *)family, (const char *)style);
		snprintf(f->file, sizeof f->file, "%s", (const char *)file);
		f->index = index;
		f->user = hl && !strncmp(f->file, home, hl) && f->file[hl] == '/';
		struct stat st;
		f->size = stat(f->file, &st) == 0 ? st.st_size : 0;
	}
	if (fs)
		FcFontSetDestroy(fs);
	if (os)
		FcObjectSetDestroy(os);
	if (pat)
		FcPatternDestroy(pat);
	if (fonts)
		qsort(fonts, (size_t)nfonts, sizeof *fonts, by_name);
}

static void fill_list(void)
{
	const char **items = calloc((size_t)nfonts + 1, sizeof *items), **icons = calloc((size_t)nfonts + 1, sizeof *icons);
	char (*rows)[640] = calloc((size_t)nfonts + 1, sizeof *rows);   /* (a name, a file's name, a size, whose) */
	if (!items || !icons || !rows) {
		free(items), free(icons), free(rows);
		return;
	}
	for (int i = 0; i < nfonts; i++) {
		char size[32];
		const char *base = strrchr(fonts[i].file, '/');
		i18n_size(size, sizeof size, (unsigned long long)fonts[i].size);
		snprintf(rows[i], sizeof rows[i], "%s\t%.255s\t%s\t%.100s", fonts[i].name, base ? base + 1 : fonts[i].file, size,
		         fonts[i].user ? _("Yours") : _("The system's"));
		items[i] = rows[i];
		icons[i] = "font-x-generic";
	}
	int keep = list->value, scroll = list->scroll, across = list->hscroll;
	ui_set_items(list, items, nfonts);
	list->scroll = scroll, list->hscroll = across;   /* (a font deleted, or looked for again: the list stays where it was) */
	ui_set_item_icons(list, icons, nfonts);
	list->value = keep >= 0 && keep < nfonts ? keep : nfonts ? 0 : -1;
	free(items), free(icons), free(rows);
	char t[128];
	snprintf(t, sizeof t, P_("%d font", "%d fonts", nfonts), nfonts);
	ui_set_text(status, t);
	ui_redraw(win);
}

/* fontconfig told to look again (a font came or went), and the folder with it */
static void refresh(void)
{
	FcInitReinitialize();
	gather();
	if (win)
		fill_list();
}

/* ----- one font shown ----- */

static const int sample_px[] = {12, 18, 24, 36, 48, 60, 72};
enum { NSAMPLES = 7, TOP = 40 };

typedef struct {
	UiWindow *win;
	Widget *view, *install_b;
	char file[PATH_MAX], name[256], version[256], copyright[600];
	int index, installed;
	long long size;
	BFont *title, *abc, *sample[NSAMPLES];
	UiBar bar;
	int content_h;
} Viewer;

/* one of the names a font file carries (its full name, its version, whose it is): the English one, as UTF-8 */
static void sfnt_name(FT_Face face, int id, char *out, size_t n)
{
	*out = 0;
	int count = (int)FT_Get_Sfnt_Name_Count(face);
	for (int pass = 0; pass < 2 && !*out; pass++)
		for (int i = 0; i < count && !*out; i++) {
			FT_SfntName nm;
			if (FT_Get_Sfnt_Name(face, (FT_UInt)i, &nm) != 0 || nm.name_id != id)
				continue;
			/* (UTF-16 only: Unicode's own, and Microsoft's Unicode and symbol ones. Its Shift-JIS, Big5... and the
			   Mac's Roman aren't read as if they were; FreeType's family and style names stand in then) */
			int ms = nm.platform_id == TT_PLATFORM_MICROSOFT && (nm.encoding_id == TT_MS_ID_SYMBOL_CS ||
			         nm.encoding_id == TT_MS_ID_UNICODE_CS || nm.encoding_id == TT_MS_ID_UCS_4);
			if (!ms && nm.platform_id != TT_PLATFORM_APPLE_UNICODE)
				continue;
			if (pass == 0 && !(ms && nm.language_id == 0x409))
				continue;
			size_t o = 0;
			for (unsigned k = 0; k + 1 < nm.string_len && o + 5 < n; k += 2) {
				unsigned c = (unsigned)(nm.string[k] << 8 | nm.string[k + 1]);
				if (c >= 0xd800 && c < 0xdc00 && k + 3 < nm.string_len) {   /* (UTF-16: a character in two halves) */
					unsigned lo = (unsigned)(nm.string[k + 2] << 8 | nm.string[k + 3]);
					if (lo >= 0xdc00 && lo < 0xe000)
						c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00), k += 2;
				}
				if (c < 0x20 || (c >= 0x7f && c < 0xa0) || (c >= 0xd800 && c < 0xe000) || c == 0x61c || c == 0x200e ||
				    c == 0x200f || (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069))
					c = ' ';   /* (nor the marks that turn text round: a name can't reorder what's shown after it) */
				if (c < 0x80)
					out[o++] = (char)c;
				else if (c < 0x800)
					out[o++] = (char)(0xc0 | c >> 6), out[o++] = (char)(0x80 | (c & 0x3f));
				else if (c < 0x10000)
					out[o++] = (char)(0xe0 | c >> 12), out[o++] = (char)(0x80 | (c >> 6 & 0x3f)), out[o++] = (char)(0x80 | (c & 0x3f));
				else {
					out[o++] = (char)(0xf0 | c >> 18), out[o++] = (char)(0x80 | (c >> 12 & 0x3f));
					out[o++] = (char)(0x80 | (c >> 6 & 0x3f)), out[o++] = (char)(0x80 | (c & 0x3f));
				}
			}
			out[o] = 0;
		}
}

static void describe(Viewer *v)
{
	FT_Library ft;
	FT_Face face;
	struct stat st;
	v->size = stat(v->file, &st) == 0 ? st.st_size : 0;
	if (FT_Init_FreeType(&ft) != 0)
		return;
	if (FT_New_Face(ft, v->file, v->index, &face) == 0) {
		sfnt_name(face, TT_NAME_ID_FULL_NAME, v->name, sizeof v->name);
		sfnt_name(face, TT_NAME_ID_VERSION_STRING, v->version, sizeof v->version);
		sfnt_name(face, TT_NAME_ID_COPYRIGHT, v->copyright, sizeof v->copyright);
		if (!*v->name)
			snprintf(v->name, sizeof v->name, "%s%s%s", face->family_name ? face->family_name : "",
			         face->style_name ? " " : "", face->style_name ? face->style_name : "");
		FT_Done_Face(face);
	}
	FT_Done_FreeType(ft);
}

static int rule(Surface *s, int x, int y, int w)
{
	line(s->pm, x, y + 6, x + w, y + 6, C_SHADOW);
	return y + 14;
}

/* the page: drawn from the top down, each thing as tall as its font (y: where on the page; off: how far it's
 * scrolled). With s NULL nothing is drawn: the height is all that's wanted. */
static int page(Viewer *v, Surface *s, int x0, int y0, int w)
{
	BFont *ui = ui_font(0);
	int x = x0 + 12, y = y0 + 10;
	char t[PATH_MAX + 64], size[32];
#define TEXT(f, str) \
	do { \
		if (s && (f)) \
			font_draw((f), s, x, y + font_ascent(f), C_TEXT, (str), -1); \
		y += ((f) ? font_height(f) : 14) + 2; \
	} while (0)
	TEXT(v->title, v->name);
	y += 4;
	snprintf(t, sizeof t, _("Typeface name: %s"), v->name);
	TEXT(ui, t);
	i18n_size(size, sizeof size, (unsigned long long)v->size);
	snprintf(t, sizeof t, _("File size: %s"), size);
	TEXT(ui, t);
	if (*v->version)
		TEXT(ui, v->version);
	if (*v->copyright) {
		if (s)
			font_draw_fit(ui, s, x, y + font_ascent(ui), w - 24, C_TEXT, v->copyright);
		y += font_height(ui) + 2;
	}
	snprintf(t, sizeof t, _("File: %s"), v->file);
	if (s)
		font_draw_fit(ui, s, x, y + font_ascent(ui), w - 24, C_GRAYTEXT, t);
	y += font_height(ui) + 2;
	if (s)
		y = rule(s, x, y, w - 24);
	else
		y += 14;
	TEXT(v->abc, "abcdefghijklmnopqrstuvwxyz");
	TEXT(v->abc, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
	TEXT(v->abc, "1234567890.:,;(:*!?')");
	if (s)
		y = rule(s, x, y, w - 24);
	else
		y += 14;
	for (int i = 0; i < NSAMPLES; i++) {
		BFont *f = v->sample[i];
		if (!f)
			continue;
		char px[16];
		snprintf(px, sizeof px, "%d", sample_px[i]);
		if (s) {
			font_draw(ui, s, x, y + font_ascent(f), C_GRAYTEXT, px, -1);
			/* a sentence with every letter in it (in the user's language) */
			font_draw(f, s, x + 28, y + font_ascent(f), C_TEXT, _("The quick brown fox jumps over the lazy dog. 1234567890"), -1);
		}
		y += font_height(f) + 4;
	}
#undef TEXT
	return y + 10 - y0;
}

static void viewer_draw(Widget *w, Surface *s)
{
	Viewer *v = w->data;
	int vw = w->w - UI_SCROLL_W;
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	v->content_h = page(v, NULL, 0, 0, vw);
	v->bar.vis = w->h, v->bar.total = v->content_h, v->bar.line = 24;
	ui_bar_clamp(&v->bar);
	draw_clip(s, w->x, w->y, vw, w->h);
	page(v, s, w->x, w->y - v->bar.first, vw);
	draw_unclip(s);
	ui_scrollbar(s->pm, w->x + vw, w->y, w->h, v->bar.first, w->h, v->content_h);
}

static int viewer_event(Widget *w, XEvent *e)
{
	Viewer *v = w->data;
	static int on_bar;
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		v->bar.first += e->xbutton.button == Button4 ? -48 : 48;
		ui_bar_clamp(&v->bar);
		ui_damage(w);
	} else if (e->type == ButtonPress && e->xbutton.button == Button1 && e->xbutton.x >= w->x + w->w - UI_SCROLL_W) {
		on_bar = 1;
		ui_bar_press(&v->bar, e->xbutton.y - w->y, w->h);
	} else if (e->type == MotionNotify && on_bar)
		ui_bar_motion(&v->bar, e->xmotion.y - w->y);
	else if (e->type == ButtonRelease && e->xbutton.button == Button1 && on_bar)
		ui_bar_release(&v->bar), on_bar = 0;
	return 1;
}

static int viewer_key(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	Viewer *v = w->data;
	(void)chars, (void)n, (void)state;
	int by = sym == XK_Down ? 24 : sym == XK_Up ? -24 : sym == XK_Next || sym == XK_space ? w->h - 24
	         : sym == XK_Prior ? -(w->h - 24) : sym == XK_Home ? -v->bar.total : sym == XK_End ? v->bar.total : 0;
	if (!by)
		return 0;
	v->bar.first += by;
	ui_bar_clamp(&v->bar);
	ui_damage(w);
	return 1;
}

static void viewer_layout(UiWindow *uw)
{
	Viewer *v = uw->data;
	v->view->x = 0, v->view->y = TOP, v->view->w = uw->w, v->view->h = uw->h - TOP;
}

static void viewer_gone(UiWindow *uw)
{
	Viewer *v = uw->data;
	if (!v)
		return;
	ui_bar_release(&v->bar);   /* (closed by a key with an arrow held down: it'd go on scrolling what's gone) */
	if (v->title)
		font_close(v->title);
	if (v->abc)
		font_close(v->abc);
	for (int i = 0; i < NSAMPLES; i++)
		if (v->sample[i])
			font_close(v->sample[i]);
	free(v);
	uw->data = NULL;
}

static void viewer_done(Widget *w)
{
	ui_close(w->win);
}

static int install(const char *path, char *why, size_t n);

static void viewer_install(Widget *w)
{
	Viewer *v = w->win->data;
	char why[PATH_MAX + 200];
	if (install(v->file, why, sizeof why)) {
		v->installed = 1;
		w->disabled = 1;
		refresh();
		ui_redraw(w->win);
	} else
		ui_message(_("Fonts"), why);
}

static int is_installed(const char *file)
{
	for (int i = 0; i < nfonts; i++)
		if (!strcmp(fonts[i].file, file))
			return 1;
	return 0;
}

static UiWindow *view_font(const char *file, int index)
{
	Display *d = ui_display();
	Viewer *v = calloc(1, sizeof *v);
	if (!v)
		return NULL;
	snprintf(v->file, sizeof v->file, "%s", file);
	v->index = index;
	describe(v);
	v->title = font_open_file(d, file, index, 30);
	v->abc = font_open_file(d, file, index, 18);
	for (int i = 0; i < NSAMPLES; i++)
		v->sample[i] = font_open_file(d, file, index, sample_px[i]);
	if (!v->abc) {
		char t[PATH_MAX + 128];
		snprintf(t, sizeof t, _("%s isn't a font file that can be shown."), file);
		viewer_gone(&(UiWindow){.data = v});
		ui_message(_("Fonts"), t);
		return NULL;
	}
	char title[400];
	snprintf(title, sizeof title, "%s", *v->name ? v->name : file);
	UiWindow *uw = ui_window(title, 680, 520, 0);
	if (!uw) {
		viewer_gone(&(UiWindow){.data = v});
		return NULL;
	}
	v->win = uw;
	uw->data = v;
	uw->on_destroy = viewer_gone;
	uw->on_resize = viewer_layout;
	ui_window_icon_named(uw, "font-x-generic");
	Widget *done = ui_add(uw, UI_BUTTON, 10, 8, 80, 23, _("Done"));
	done->on_change = viewer_done;
	done->is_cancel = 1;
	v->install_b = ui_add(uw, UI_BUTTON, 96, 8, 80, 23, _("Install"));
	v->install_b->on_change = viewer_install;
	v->installed = is_installed(file);
	v->install_b->disabled = v->installed;
	v->view = ui_add(uw, UI_CUSTOM, 0, TOP, 10, 10, "");
	v->view->data = v;
	v->view->draw = viewer_draw;
	v->view->event = viewer_event;
	v->view->on_text = viewer_key;
	v->view->keep_ltr = 1;   /* (the font's specimen, as it prints, in a window laid out right to left) */
	v->bar.owner = v->view;
	viewer_layout(uw);
	uw->focus = v->view;
	ui_show(uw);
	return uw;
}

/* ----- installing and deleting ----- */

/* the file copied into the user's fonts; 0 with the reason when it couldn't be */
static int install(const char *path, char *why, size_t n)
{
	char dir[PATH_MAX], to[PATH_MAX + 256];
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	user_fonts_dir(dir, sizeof dir);
	config_make_dirs(dir, 0755, 0755);
	snprintf(to, sizeof to, "%s/%s", dir, base);
	if (access(to, F_OK) == 0) {
		snprintf(why, n, _("%s is already installed."), base);
		return 0;
	}
	int in = open(path, O_RDONLY | O_CLOEXEC), out = in >= 0 ? open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644) : -1;
	char buf[65536];
	ssize_t k = -1;
	while (out >= 0 && (k = read(in, buf, sizeof buf)) > 0)
		if (write(out, buf, (size_t)k) != k) {
			k = -1;
			break;
		}
	int err = errno;
	if (in >= 0)
		close(in);
	if (out >= 0 && close(out) != 0 && k == 0)
		k = -1, err = errno;
	if (out < 0 || k < 0) {
		if (out >= 0)
			unlink(to);
		snprintf(why, n, _("%s couldn't be installed: %s"), base, strerror(err));
		return 0;
	}
	return 1;
}

static void font_picked(const char *path)
{
	char why[PATH_MAX + 200];
	if (!path || !*path)
		return;
	if (!install(path, why, sizeof why)) {
		ui_message(_("Fonts"), why);
		return;
	}
	refresh();
	for (int i = 0; i < nfonts; i++) {   /* (the newcomer shown) */
		const char *base = strrchr(fonts[i].file, '/'), *want = strrchr(path, '/');
		if (fonts[i].user && base && want && !strcmp(base, want)) {
			list->value = i;
			ui_list_show(list, i);
			break;
		}
	}
	ui_redraw(win);
}

static void install_new(void)
{
	static const char *const exts[] = {"ttf", "otf", "ttc", "otc", "pfb", "pfa", "pcf", "bdf", "woff", "woff2", NULL};
	file_dialog_set_title(_("Install New Font"));
	file_browse(win, getenv("HOME"), exts, "font-x-generic", font_picked);
}

static void delete_confirmed(int yes, void *arg)
{
	char *file = arg;
	if (yes && unlink(file) != 0) {
		char t[PATH_MAX + 200];
		snprintf(t, sizeof t, _("The font couldn't be deleted: %s"), strerror(errno));
		ui_message(_("Fonts"), t);
	}
	free(file);
	if (yes)
		refresh();
}

static void delete_selected(void)
{
	if (list->value < 0 || list->value >= nfonts)
		return;
	const FontFile *f = &fonts[list->value];
	char t[PATH_MAX + 400];
	if (!f->user) {
		snprintf(t, sizeof t, _("%s is one of the system's fonts: it came with a package, and goes when the package is "
		                        "removed (Add/Remove Programs)."), f->name);
		ui_message(_("Fonts"), t);
		return;
	}
	const char *base = strrchr(f->file, '/');
	snprintf(t, sizeof t, _("Are you sure you want to delete the font %s? Its file, %s, is removed for good."), f->name,
	         base ? base + 1 : f->file);
	ui_confirm(_("Fonts"), t, "dialog-warning", _("Yes"), _("No"), delete_confirmed, strdup(f->file));
}

/* ----- the folder ----- */

static void open_selected(Widget *w)
{
	(void)w;
	if (list->value >= 0 && list->value < nfonts)
		view_font(fonts[list->value].file, fonts[list->value].index);
}

enum { M_OPEN = 1, M_INSTALL, M_DELETE, M_CLOSE, M_ICONS, M_LIST, M_DETAILS, M_REFRESH };

static void set_view(int view)
{
	list->view = view;
	list->scroll = list->hscroll = 0;
	Config *c;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	c = config_load(path);
	config_set_int(c, "fonts", "view", view);
	config_save(c, path);
	config_free(c);
	ui_redraw(win);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_OPEN: open_selected(NULL); break;
	case M_INSTALL: install_new(); break;
	case M_DELETE: delete_selected(); break;
	case M_CLOSE: ui_close(win); break;
	case M_ICONS: set_view(UI_VIEW_ICONS); break;
	case M_LIST: set_view(UI_VIEW_LIST); break;
	case M_DETAILS: set_view(UI_VIEW_DETAILS); break;
	case M_REFRESH: refresh(); break;
	default: break;
	}
}

static void menubar_clicked(Widget *w)
{
	int none = list->value < 0 || list->value >= nfonts;
	const UiMenuItem file[] = {
		{.label = _("Open"), .id = M_OPEN, .disabled = none, .bold = 1},
		{.separator = 1},
		{.label = _("Install New Font..."), .id = M_INSTALL},
		{.label = _("Delete"), .id = M_DELETE, .disabled = none},
		{.separator = 1},
		{.label = _("Close"), .id = M_CLOSE},
	};
	const UiMenuItem view[] = {
		{.label = _("Large Icons"), .id = M_ICONS, .radio = 1, .checked = list->view == UI_VIEW_ICONS},
		{.label = _("List"), .id = M_LIST, .radio = 1, .checked = list->view == UI_VIEW_LIST},
		{.label = _("Details"), .id = M_DETAILS, .radio = 1, .checked = list->view == UI_VIEW_DETAILS},
		{.separator = 1},
		{.label = _("Refresh"), .id = M_REFRESH},
	};
	if (w->value == 0)
		ui_menubar_open(w, file, sizeof file / sizeof *file, menu_chosen);
	else if (w->value == 1)
		ui_menubar_open(w, view, sizeof view / sizeof *view, menu_chosen);
}

static void context(Widget *w, int item, int x_root, int y_root)
{
	(void)w;
	const UiMenuItem on_font[] = {
		{.label = _("Open"), .id = M_OPEN, .bold = 1},
		{.separator = 1},
		{.label = _("Delete"), .id = M_DELETE},
	};
	const UiMenuItem on_space[] = {
		{.label = _("Install New Font..."), .id = M_INSTALL},
		{.label = _("Refresh"), .id = M_REFRESH},
	};
	if (item >= 0)
		ui_menu(win, on_font, 3, x_root, y_root, menu_chosen);
	else
		ui_menu(win, on_space, 2, x_root, y_root, menu_chosen);
}

static int key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym == XK_Delete && win->focus == list) {
		delete_selected();
		return 1;
	}
	if (sym == XK_F5) {
		refresh();
		return 1;
	}
	return 0;
}

static void layout(UiWindow *uw)
{
	menubar->x = 0, menubar->y = 0, menubar->w = uw->w, menubar->h = 20;
	list->x = 0, list->y = 21, list->w = uw->w, list->h = uw->h - 21 - 22;
	status->x = 6, status->y = uw->h - 18, status->w = uw->w - 12, status->h = 16;
}

int main(int argc, char **argv)
{
	ui_set_class("deskpad-fonts");
	if (ui_init()) {
		fprintf(stderr, "deskpad-fonts: can't open the display\n");
		return 1;
	}
	gather();
	if (argc > 1) {   /* a font file: that one shown, and nothing else */
		char real[PATH_MAX];
		UiWindow *uw = view_font(realpath(argv[1], real) ? real : argv[1], 0);
		if (uw)
			ui_main_window(uw);
		ui_run();
		return uw ? 0 : 1;
	}
	win = ui_window(_("Fonts"), 640, 440, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-fonts");
	ui_main_window(win);
	win->on_resize = layout;
	win->on_key = key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 10, "");
	const char *const menus[] = {_("File"), _("View")};
	ui_set_items(menubar, menus, 2);
	menubar->on_change = menubar_clicked;
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int view = config_int(c, "fonts", "view", UI_VIEW_ICONS);
	config_free(c);
	list->view = view == UI_VIEW_LIST || view == UI_VIEW_DETAILS ? view : UI_VIEW_ICONS;
	const char *const cols[] = {_("Font Name"), _("Filename"), _("Size"), _("Whose")};
	const int widths[] = {240, 190, 80, 100}, right[] = {0, 0, 1, 0};
	ui_list_columns(list, cols, widths, right, 4);
	list->sort_col = -1;
	list->on_activate = open_selected;
	list->on_context = context;
	status = ui_add(win, UI_LABEL, 0, 0, 10, 10, "");
	layout(win);
	fill_list();
	win->focus = list;
	ui_show(win);
	ui_run();
	return 0;
}
