/* The Fonts folder's other window: one font, the way Windows' font viewer showed it: what it is, its alphabet, a sentence at a
 * run of sizes; and a font file copied into the user's own. */
#define _GNU_SOURCE
#include "fonts.h"
#include "config.h"
#include "util.h"

#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
				o += (size_t)utf8_put(c, out + o);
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

static void viewer_install(Widget *w)
{
	Viewer *v = w->win->data;
	char why[PATH_MAX + 200];
	if (font_install(v->file, why, sizeof why)) {
		v->installed = 1;
		w->disabled = 1;
		fonts_again();
		ui_redraw(w->win);
	} else
		ui_message(_("Fonts"), why);
}

UiWindow *font_view(const char *file, int index, const char *as)
{
	Display *d = ui_display();
	Viewer *v = calloc(1, sizeof *v);
	if (!v)
		return NULL;
	snprintf(v->file, sizeof v->file, "%s", file);
	v->index = index;
	describe(v);
	if (as)
		snprintf(v->name, sizeof v->name, "%s", as);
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
	v->installed = fonts_has(file);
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

/* ----- installing ----- */

/* the file copied into the user's fonts; 0 with the reason when it couldn't be */
int font_install(const char *path, char *why, size_t n)
{
	char dir[PATH_MAX], to[PATH_MAX + 256];
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	config_data_path(dir, sizeof dir, "fonts");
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
