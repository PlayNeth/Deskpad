/* Notepad's windows. Each has its tabs (a file each, or Untitled), the text, and the status bar; one Notepad runs
 * them all: starting it again opens the files given as tabs of the window used last (or, given none, a new
 * window). As Windows 11's: when the last window closes, its tabs are kept, with what wasn't saved, and come back
 * next time (View > Reopen Tabs at Start); otherwise, and for a window closed while others stay, Notepad asks
 * whether to save each change. Developer mode (View, Ctrl+Shift+D: dev.c) adds a toolbar, the folder's files and the
 * file's symbols, and the compiler's output, as Geany has them. Settings: ~/.config/deskpad/notepad.conf; the tabs
 * kept: $XDG_STATE_HOME/deskpad/notepad. */
#define _GNU_SOURCE
#include "recent.h"
#include "notepad.h"
#include "proof.h"
#include "browse.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "version.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MENU_H 20
#define TABS_H 27
#define STATUS_H 22

typedef struct Win {
	UiWindow *uw;
	Widget *menubar, *tabs, *status;
	View *view;
	Dev *dev;
	Doc *docs, *cur;
	int tab_hover, tab_x_hover, tab_pressed;
	struct Win *next;
} Win;

static Win *wins, *last_used, *menu_win;
static struct {
	char family[128];
	int bold, italic, size, zoom, wrap, status, restore, proof;
} cfg = {"DejaVu Sans Mono", 0, 0, 11, 100, 0, 1, 1, 0};
static BFont *text_font, *text_bold, *text_italic;
#define DEV_ON() dev_panel_on(-1)
static Atom a_open;
static Window ipc;
static int quitting;
static int session_dirty = 1;   /* (something changed since the tabs were last kept) */

static void save_settings(void);
static int session_save(void);
static void update(Win *w);
static Win *win_new(void);
static void doc_show(Win *w, Doc *d);

/* ---------- documents ---------- */

static const char *doc_name(const Doc *d, char *buf, size_t n)
{
	if (*d->path) {
		const char *s = strrchr(d->path, '/');
		snprintf(buf, n, "%.250s", s ? s + 1 : d->path);
	} else if (d->number > 1)
		snprintf(buf, n, "%s %d", _("Untitled"), d->number);
	else
		snprintf(buf, n, "%s", _("Untitled"));
	return buf;
}

static Doc *doc_new(void)
{
	Doc *d = calloc(1, sizeof *d);
	if (!d)
		return NULL;
	d->text = text_new();
	if (!d->text) {
		free(d);
		return NULL;
	}
	d->goal_x = -1;
	d->eol = EOL_LF;
	d->enc = ENC_UTF8;
	d->lang = LANG_TEXT;
	return d;
}

static void doc_free(Doc *d)
{
	text_free(d->text);
	free(d->marks);
	free(d);
}

static void doc_add(Win *w, Doc *d, int after_current)
{
	if (after_current && w->cur) {
		d->next = w->cur->next;
		w->cur->next = d;
		return;
	}
	Doc **p = &w->docs;
	while (*p)
		p = &(*p)->next;
	*p = d;
}

static Doc *doc_untitled(Win *w)
{
	Doc *d = doc_new();
	if (!d)
		return NULL;
	int used = 0;   /* (the lowest number not in use, as Windows 11 numbers them) */
	for (int n = 1;; n++) {
		used = 0;
		for (Win *x = wins; x; x = x->next)
			for (Doc *o = x->docs; o; o = o->next)
				used |= !*o->path && o->number == n;
		if (!used) {
			d->number = n;
			break;
		}
	}
	doc_add(w, d, 1);
	return d;
}

static void font_reload(void)
{
	char pat[256];
	int px = cfg.size * 96 * cfg.zoom / 72 / 100;
	if (px < 4)
		px = 4;
	snprintf(pat, sizeof pat, "%s,DejaVu Sans Mono,Liberation Mono,Monospace:pixelsize=%d%s%s", cfg.family, px,
	         cfg.bold ? ":bold" : "", cfg.italic ? ":italic" : "");
	BFont *f = font_open(ui_display(), pat);
	if (!f)
		return;
	/* (developer mode's keywords and comments: the same font, bold and italic) */
	snprintf(pat, sizeof pat, "%s,DejaVu Sans Mono,Liberation Mono,Monospace:pixelsize=%d:bold%s", cfg.family, px,
	         cfg.italic ? ":italic" : "");
	BFont *fb = font_open(ui_display(), pat);
	snprintf(pat, sizeof pat, "%s,DejaVu Sans Mono,Liberation Mono,Monospace:pixelsize=%d%s:italic", cfg.family, px,
	         cfg.bold ? ":bold" : "");
	BFont *fi = font_open(ui_display(), pat);
	for (Win *w = wins; w; w = w->next) {
		view_set_font(w->view, f);
		view_set_styles(w->view, fb, fi);
	}
	if (text_font)
		font_close(text_font);
	if (text_bold)
		font_close(text_bold);
	if (text_italic)
		font_close(text_italic);
	text_font = f, text_bold = fb, text_italic = fi;
}

/* ---------- the tab strip ---------- */

static int ntabs(Win *w)
{
	int n = 0;
	for (Doc *d = w->docs; d; d = d->next)
		n++;
	return n;
}

static int tab_w(Win *w)
{
	int n = ntabs(w), room = w->tabs->w - 34;
	int tw = n ? room / n : 160;
	return tw > 180 ? 180 : tw < 60 ? 60 : tw;
}

/* which tab is at x (-1: none; -2: the + button); *on_x: on its close button */
static int tab_at(Win *w, int x, int y, int *on_x)
{
	int tw = tab_w(w), i = 0, x0 = w->tabs->x + 4;
	*on_x = 0;
	for (Doc *d = w->docs; d; d = d->next, i++) {
		if (x >= x0 && x < x0 + tw) {
			*on_x = x >= x0 + tw - 20 && x < x0 + tw - 4 && y >= w->tabs->y + 7 && y < w->tabs->y + 23;
			return i;
		}
		x0 += tw;
	}
	if (x >= x0 + 4 && x < x0 + 28)
		return -2;
	return -1;
}

static Doc *doc_at(Win *w, int i)
{
	Doc *d = w->docs;
	while (d && i--)
		d = d->next;
	return d;
}

static void draw_tabs(Widget *wd, Surface *s)
{
	Win *w = wd->data;
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	line(pm, wd->x, wd->y + wd->h - 1, wd->x + wd->w, wd->y + wd->h - 1, C_HILIGHT);
	int tw = tab_w(w), i = 0, x0 = wd->x + 4;
	BFont *f = ui_font(0);
	draw_clip(s, wd->x, wd->y, wd->w, wd->h);
	for (Doc *d = w->docs; d; d = d->next, i++) {
		int on = d == w->cur, y = wd->y + (on ? 2 : 4), h = wd->h - (on ? 2 : 4);
		/* (a tab: raised edges, open at the bottom when it's the one shown) */
		fill(pm, x0, y, tw - 1, h, on ? C_FACE : (RGB){200, 196, 188});
		line(pm, x0, y + 1, x0, y + h - 1, C_HILIGHT);
		line(pm, x0 + 1, y, x0 + tw - 3, y, C_HILIGHT);
		line(pm, x0 + tw - 2, y + 1, x0 + tw - 2, y + h - 1, C_SHADOW);
		line(pm, x0 + tw - 1, y + 2, x0 + tw - 1, y + h - 1, C_DKSHADOW);
		if (on)
			line(pm, x0 + 1, wd->y + wd->h - 1, x0 + tw - 3, wd->y + wd->h - 1, C_FACE);
		char name[300], label[320];
		doc_name(d, name, sizeof name);
		snprintf(label, sizeof label, "%s%s", text_modified(d->text) ? "\xe2\x80\xa2 " : "", name);
		font_draw_fit(on ? ui_font(1) : f, s, x0 + 8, y + (h - font_height(f)) / 2 + font_ascent(f), tw - 32, C_TEXT, label);
		/* its close button: an x, raised under the pointer */
		int bx = x0 + tw - 20, by = wd->y + 7 + (on ? 0 : 1);
		if (w->tab_hover == i && w->tab_x_hover)
			bevel(pm, bx, by, 16, 16, w->tab_pressed == i ? BEVEL_THIN_IN : BEVEL_THIN_OUT);
		for (int k = 0; k < 7; k++) {
			fill(pm, bx + 4 + k, by + 4 + k, 2, 1, C_TEXT);
			fill(pm, bx + 10 - k, by + 4 + k, 2, 1, C_TEXT);
		}
		x0 += tw;
	}
	/* + : a new tab */
	int px = x0 + 4, py = wd->y + 5;
	if (w->tab_hover == -2)
		bevel(pm, px, py, 22, 18, w->tab_pressed == -2 ? BEVEL_THIN_IN : BEVEL_THIN_OUT);
	fill(pm, px + 6, py + 8, 10, 2, C_TEXT);
	fill(pm, px + 10, py + 4, 2, 10, C_TEXT);
	draw_unclip(s);
}

static void tab_close(Win *w, Doc *d);

static int tabs_event(Widget *wd, XEvent *e)
{
	Win *w = wd->data;
	int on_x;
	if (e->type == MotionNotify) {
		int i = tab_at(w, e->xmotion.x, e->xmotion.y, &on_x);
		if (i != w->tab_hover || on_x != w->tab_x_hover) {
			w->tab_hover = i, w->tab_x_hover = on_x;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == ButtonPress) {
		int i = tab_at(w, e->xbutton.x, e->xbutton.y, &on_x);
		if (e->xbutton.button == Button2 && i >= 0)   /* (a middle-click closes it) */
			tab_close(w, doc_at(w, i));
		else if (e->xbutton.button == Button1) {
			w->tab_pressed = i == -2 || on_x ? i : -3;
			if (i >= 0 && !on_x)
				doc_show(w, doc_at(w, i));
		} else if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {   /* (the wheel: through them) */
			Doc *d = w->docs, *prev = NULL;
			for (; d && d != w->cur; d = d->next)
				prev = d;
			if (e->xbutton.button == Button4 && prev)
				doc_show(w, prev);
			else if (e->xbutton.button == Button5 && w->cur && w->cur->next)
				doc_show(w, w->cur->next);
		}
		ui_damage(wd);
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int i = tab_at(w, e->xbutton.x, e->xbutton.y, &on_x), p = w->tab_pressed;
		w->tab_pressed = -3;
		if (p == -2 && i == -2) {
			Doc *d = doc_untitled(w);
			if (d)
				doc_show(w, d);
		} else if (p >= 0 && i == p && on_x)
			tab_close(w, doc_at(w, i));
		ui_damage(wd);
		return 1;
	}
	return 1;
}

/* ---------- the status bar ---------- */

/* the characters in all of a document: counted again only when its text has changed */
static const Doc *count_of;
static unsigned count_ver;
static long count_n;

static long count_chars(const Doc *d)
{
	if (count_of != d || count_ver != text_version(d->text)) {
		count_n = (long)text_count(d->text, 0, text_len(d->text));
		count_of = d, count_ver = text_version(d->text);
	}
	return count_n;
}

static void draw_status(Widget *wd, Surface *s)
{
	Win *w = wd->data;
	Doc *d = w->cur;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	if (!d)
		return;
	char ln[64], lc[48], ch[64], zm[16];
	int nlines = text_lines(d->text);
	snprintf(ln, sizeof ln, _("Ln %d, Col %d"), text_line_of(d->text, d->caret) + 1, view_column(w->view));
	snprintf(lc, sizeof lc, P_("%d line", "%d lines", nlines), nlines);
	size_t a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor;
	if (a != b) {
		long n = (long)text_count(d->text, a, b);
		snprintf(ch, sizeof ch, P_("%ld of %ld character", "%ld of %ld characters", count_chars(d)), n, count_chars(d));
	} else {
		long n = count_chars(d);
		snprintf(ch, sizeof ch, P_("%ld character", "%ld characters", n), n);
	}
	snprintf(zm, sizeof zm, "%d%%", cfg.zoom);
	const char *parts[6] = {ln, lc, ch, zm, eol_name(d->eol), enc_name(d->enc)};
	static const int widths[6] = {0, 96, 170, 56, 120, 110};   /* (the first takes what's left) */
	static const int dev_widths[6] = {0, 120, 110, 56, 120, 150};
	if (DEV_ON())   /* (developer mode: what was built or run, then where the caret is, the language) */
		parts[0] = dev_status(w->dev), parts[1] = ln, parts[2] = lang_name(d->lang);
	const int *pw_of = DEV_ON() ? dev_widths : widths;
	BFont *f = ui_font(0);
	int x = wd->x + wd->w - 2;
	for (int i = 5; i >= 0; i--) {
		int pw = i ? pw_of[i] : x - wd->x - 2;
		if (pw < 0)
			pw = 0;
		x -= pw;
		if (pw >= 16) {
			bevel(s->pm, x, wd->y + 2, pw - 2, wd->h - 3, BEVEL_THIN_IN);
			font_draw_fit(f, s, x + 5, wd->y + 2 + (wd->h - 3 - font_height(f)) / 2 + font_ascent(f), pw - 12, C_TEXT,
			              parts[i]);
		}
	}
}

/* ---------- the window ---------- */

static Win *win_of(UiWindow *uw)
{
	for (Win *w = wins; w; w = w->next)
		if (w->uw == uw)
			return w;
	return NULL;
}

static void layout(UiWindow *uw)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	int W = uw->w, H = uw->h, sh = cfg.status ? STATUS_H : 0;
	w->menubar->x = 0, w->menubar->y = 0, w->menubar->w = W, w->menubar->h = MENU_H;
	int ex, ey, ew, eh;   /* (what developer mode's panels leave: all of it, without them) */
	dev_layout(w->dev, 0, MENU_H, W, H - MENU_H - sh, &ex, &ey, &ew, &eh);
	w->tabs->x = ex, w->tabs->y = ey, w->tabs->w = ew, w->tabs->h = TABS_H;
	view_layout(w->view, ex, ey + TABS_H, ew, eh - TABS_H);
	w->status->x = 0, w->status->y = H - sh, w->status->w = W, w->status->h = STATUS_H;
	w->status->hidden = !cfg.status;
}

static void title(Win *w)
{
	if (!w->cur)
		return;
	char name[300], t[400];
	doc_name(w->cur, name, sizeof name);
	snprintf(t, sizeof t, "%s%s - %s", text_modified(w->cur->text) ? "*" : "", name, _("Notepad"));
	Display *dpy = ui_display();
	XStoreName(dpy, w->uw->xwin, t);
	XChangeProperty(dpy, w->uw->xwin, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

static void update(Win *w)
{
	title(w);
	ui_damage(w->tabs);
	if (cfg.status)
		ui_damage(w->status);
}

static void view_changed(View *v)
{
	session_dirty = 1;
	for (Win *w = wins; w; w = w->next)
		if (w->view == v) {
			last_used = w;
			update(w);
			dev_text_changed(w->dev);
		}
}

static void doc_show(Win *w, Doc *d)
{
	if (!d)
		return;
	w->cur = d;
	view_set_doc(w->view, d);
	view_select(w->view, d->anchor, d->caret);
	dev_doc_shown(w->dev);
	update(w);
	ui_redraw(w->uw);
}

/* ---------- opening and saving ---------- */

static void error_box(const char *path, const char *why)
{
	char t[4400];
	snprintf(t, sizeof t, "%.4000s\n\n%.300s", path, why);
	ui_message(_("Notepad"), t);
}

static void format_time_date(char *out, size_t n)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clk[64], date[64];
	i18n_clock(clk, sizeof clk, &tm, 0);
	strftime(date, sizeof date, "%x", &tm);
	snprintf(out, n, "%s %s", clk, date);
}

/* a path as it is from anywhere, links followed (a new file's: made absolute here, where it was meant) */
static void path_whole(const char *path, char out[PATH_MAX])
{
	char cwd[PATH_MAX];
	if (realpath(path, out))
		return;
	if (path[0] != '/' && getcwd(cwd, sizeof cwd))
		snprintf(out, PATH_MAX, "%.2000s/%.2000s", cwd, path);
	else
		snprintf(out, PATH_MAX, "%s", path);
}

/* a file in a tab: the one it's in already, else a new one (in place of an empty Untitled shown) */
static void open_path(Win *w, const char *path)
{
	char real[PATH_MAX];
	path_whole(path, real);
	for (Win *x = wins; x; x = x->next)
		for (Doc *d = x->docs; d; d = d->next)
			if (!strcmp(d->path, real)) {
				doc_show(x, d);
				XRaiseWindow(ui_display(), x->uw->xwin);
				return;
			}
	Doc *d = doc_new();
	if (!d)
		return;
	char err[256];
	struct stat st;
	int existed = 1;
	if (stat(real, &st) != 0 && errno == ENOENT)   /* (a new file: made when saved) */
		existed = 0;
	else if (file_read(real, d->text, &d->enc, &d->eol, err, sizeof err)) {
		error_box(real, err);
		doc_free(d);
		return;
	}
	if (existed && text_len(d->text) >= 4 && text_at(d->text, 0) == '.' && text_at(d->text, 1) == 'L' &&
	    text_at(d->text, 2) == 'O' && text_at(d->text, 3) == 'G' &&
	    (text_len(d->text) == 4 || text_at(d->text, 4) == '\n')) {
		char ts[160], add[170];
		format_time_date(ts, sizeof ts);
		size_t end = text_len(d->text);
		int need_nl = end > 0 && text_at(d->text, end - 1) != '\n';
		int n = snprintf(add, sizeof add, "%s%s\n", need_nl ? "\n" : "", ts);
		if (n > 0) {
			text_replace(d->text, end, end, add, (size_t)n, 0);
			d->caret = d->anchor = text_len(d->text);
		}
	}
	snprintf(d->path, sizeof d->path, "%s", real);
	d->lang = lang_detect(real, d->text);
	if (existed)   /* (the taskbar's and the Start menu's recent files) */
		recent_note(real, "Notepad", "deskpad-notepad %f");
	Doc *c = w->cur;
	if (c && !*c->path && !text_modified(c->text) && !text_len(c->text)) {   /* (the blank Untitled: replaced) */
		doc_add(w, d, 1);
		tab_close(w, c);
	} else
		doc_add(w, d, 1);
	doc_show(w, d);
}

static Win *saving_win;
static Doc *saving_doc;
static void (*after_save)(int ok);

static Doc *saved_doc;   /* (the one the callback of a save is about) */

static int write_doc(Doc *d)
{
	char err[256];
	if (file_write(d->path, d->text, d->enc, d->eol, err, sizeof err)) {
		error_box(d->path, err);
		return -1;
	}
	text_saved(d->text);
	return 0;
}

static void write_now(Win *w, Doc *d, const char *path, int enc, void (*cb)(int ok))
{
	char old[sizeof d->path];
	int as = path != d->path, was = d->enc;
	if (as) {
		snprintf(old, sizeof old, "%s", d->path);
		snprintf(d->path, sizeof d->path, "%s", path);
		d->enc = enc;
	}
	int ok = write_doc(d) == 0;
	if (as && !ok) {
		snprintf(d->path, sizeof d->path, "%s", old);
		d->enc = was;
	} else if (as) {
		recent_note(d->path, "Notepad", "deskpad-notepad %f");
		if (!d->lang_chosen) {   /* (its language: by its new name) */
			d->lang = lang_detect(d->path, d->text);
			if (w->cur == d)
				view_recolor(w->view);
		}
		if (w->cur == d)
			dev_doc_shown(w->dev);
	}
	update(w);
	saved_doc = d;
	if (cb)
		cb(ok);
}

/* a save waiting to be told whether the characters its encoding hasn't may go */
static struct { Win *w; Doc *d; void (*cb)(int ok); char path[PATH_MAX]; int enc; } lossy;

static void lossy_answered(int yes, void *arg)
{
	(void)arg;
	Doc *d = lossy.d;
	lossy.d = NULL;
	if (!d)
		return;
	if (yes) {
		d->lossy_ok = lossy.enc + 1;
		write_now(lossy.w, d, lossy.path, lossy.enc, lossy.cb);
	} else if (lossy.cb)
		lossy.cb(0);
}

static void write_to(Win *w, Doc *d, const char *path, int enc, void (*cb)(int ok))
{
	char what[64], t[600];
	if (d->lossy_ok == enc + 1 || !file_loses(d->text, enc, what, sizeof what)) {
		write_now(w, d, path, enc, cb);
		return;
	}
	if (lossy.d) {   /* (one question at a time) */
		if (cb)
			cb(0);
		return;
	}
	lossy.w = w, lossy.d = d, lossy.cb = cb, lossy.enc = enc;
	snprintf(lossy.path, sizeof lossy.path, "%s", path);
	snprintf(t, sizeof t, "%s\n    %s\n\n%s", _("Some of what's in this file can't be saved with it:"), what,
	         _("Save it without them?"));
	ui_confirm(enc_name(enc), t, "dialog-warning", NULL, NULL, lossy_answered, NULL);
}

static void saved_as(const char *path, int type)
{
	(void)type;
	Doc *d = saving_doc;
	Win *w = saving_win;
	void (*cb)(int) = after_save;
	after_save = NULL;
	if (d && w) {
		int enc = file_dialog_choice();   /* (the Encoding chosen under the type) */
		write_to(w, d, path, enc >= 0 && enc < NENC ? enc : d->enc, cb);
	} else if (cb)
		cb(0);
}

static const char *const save_types[] = {N_("Text Documents (*.txt)"), N_("All Files (*.*)")};
static const char *const save_exts[] = {".txt", ""};

static void save_as(Win *w, Doc *d, void (*cb)(int ok))
{
	if (file_dialog_open()) {   /* (one already asks where to save, or what to open: that one first) */
		if (cb)
			cb(0);
		return;
	}
	saving_win = w, saving_doc = d, after_save = cb;
	char name[300], dir[PATH_MAX];
	doc_name(d, name, sizeof name);
	if (!*d->path) {
		strcat(name, ".txt");
		if (!config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	} else
		snprintf(dir, sizeof dir, "%s", d->path);
	const char *types[2] = {_(save_types[0]), _(save_types[1])};
	int type = *d->path && !strstr(name, ".txt") ? 1 : 0;
	const char *encs[NENC];
	for (int i = 0; i < NENC; i++)
		encs[i] = enc_name(i);
	file_dialog_set_choice(_("Encoding:"), encs, NENC, d->enc);
	file_save_as(w->uw, dir, name, types, save_exts, 2, type, saved_as);
}

static void save(Win *w, Doc *d, void (*cb)(int ok))
{
	if (!*d->path) {
		save_as(w, d, cb);
		return;
	}
	write_to(w, d, d->path, d->enc, cb);
}

/* ---------- Save changes? (Save, Don't Save, Cancel) ---------- */

static UiWindow *ask_win;
static void (*ask_cb)(int answer, void *arg);   /* 1 save, 0 don't, -1 cancel */
static void *ask_arg;

static void ask_answer(int a)
{
	void (*cb)(int, void *) = ask_cb;
	void *arg = ask_arg;
	ask_cb = NULL;
	if (ask_win)
		ui_close(ask_win);
	if (cb)
		cb(a, arg);
}

static void ask_save(Widget *w) { (void)w; ask_answer(1); }
static void ask_dont(Widget *w) { (void)w; ask_answer(0); }
static void ask_cancel(Widget *w) { (void)w; ask_answer(-1); }

static void ask_gone(UiWindow *uw)
{
	(void)uw;
	ask_win = NULL;
	if (ask_cb)   /* (closed with its own button: Cancel) */
		ask_answer(-1);
}

static void ask(Win *w, Doc *d, void (*cb)(int answer, void *arg), void *arg)
{
	if (ask_win) {   /* (one question at a time) */
		XRaiseWindow(ui_display(), ask_win->xwin);
		return;
	}
	char name[300], t[600];
	doc_name(d, name, sizeof name);
	snprintf(t, sizeof t, _("Do you want to save changes to %s?"), name);
	ask_cb = cb, ask_arg = arg;
	BFont *f = ui_font(0);
	int tw = font_width(f, t, -1), W = tw + 40 > 340 ? tw + 40 : 340;
	if (W > 640)
		W = 640;
	ask_win = ui_window(_("Notepad"), W, 110, 1);
	if (!ask_win)
		return;
	ask_win->on_destroy = ask_gone;
	Widget *l = ui_add(ask_win, UI_LABEL, 20, 18, W - 40, 34, t);
	(void)l;
	int bx = W - 3 * 81 - 10;
	Widget *s = ui_add(ask_win, UI_BUTTON, bx, 70, 75, 23, _("Save"));
	s->is_default = 1;
	s->on_change = ask_save;
	Widget *n = ui_add(ask_win, UI_BUTTON, bx + 81, 70, 75, 23, _("Don't Save"));
	n->on_change = ask_dont;
	Widget *c = ui_add(ask_win, UI_BUTTON, bx + 162, 70, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = ask_cancel;
	XSetTransientForHint(ui_display(), ask_win->xwin, w->uw->xwin);
	ui_show(ask_win);
}

/* ---------- closing ---------- */

static Win *closing_win;
static Doc *closing_doc;
static int exiting;   /* (File > Exit: every window in turn) */

/* (a document going: nothing waiting on an answer still points at it) */
static void doc_forget(Doc *d)
{
	if (saving_doc == d)
		saving_doc = NULL, after_save = NULL;
	if (lossy.d == d)
		lossy.d = NULL;
	if (closing_doc == d)
		closing_doc = NULL;
	if (count_of == d)
		count_of = NULL;
	session_dirty = 1;
}

static void tab_remove(Win *w, Doc *d)
{
	Doc **p = &w->docs, *before = NULL;
	for (; *p && *p != d; p = &(*p)->next)
		before = *p;
	if (!*p)
		return;
	doc_forget(d);
	*p = d->next;
	if (w->cur == d) {
		Doc *next = d->next ? d->next : before;
		w->cur = NULL;
		view_set_doc(w->view, NULL);
		doc_free(d);
		if (!next)   /* (the last tab: an empty one in its place, as Windows 11) */
			next = doc_untitled(w);
		doc_show(w, next);
	} else {
		doc_free(d);
		update(w);
	}
}

static void tab_saved(int ok)
{
	if (ok && closing_win && closing_doc && closing_doc == saved_doc)   /* (not another, asked about since) */
		tab_remove(closing_win, closing_doc);
}

static void tab_answered(int a, void *arg)
{
	(void)arg;
	if (!closing_doc)
		return;
	if (a == 1)
		save(closing_win, closing_doc, tab_saved);
	else if (a == 0)
		tab_remove(closing_win, closing_doc);
}

static void tab_close(Win *w, Doc *d)
{
	if (!d)
		return;
	if (text_modified(d->text)) {
		if (ask_win) {   /* (one question at a time: its answer is for the document it named) */
			XRaiseWindow(ui_display(), ask_win->xwin);
			return;
		}
		doc_show(w, d);
		closing_win = w, closing_doc = d;
		ask(w, d, tab_answered, NULL);
		return;
	}
	tab_remove(w, d);
}

static void win_close(UiWindow *uw);

static void win_destroy(Win *w)
{
	dialogs_forget(w->view);
	colors_forget(w->uw);
	proof_forget(w->uw);
	dev_free(w->dev);   /* (its program stopped, its dialogs closed) */
	w->dev = NULL;
	file_browse_close(w->uw);
	for (Win **p = &wins; *p; p = &(*p)->next)
		if (*p == w) {
			*p = w->next;
			break;
		}
	if (last_used == w)
		last_used = wins;
	view_set_doc(w->view, NULL);
	for (Doc *d = w->docs, *n; d; d = n) {
		n = d->next;
		doc_forget(d);
		doc_free(d);
	}
	if (saving_win == w)
		saving_win = NULL;
	if (closing_win == w)
		closing_win = NULL;
	if (menu_win == w)
		menu_win = NULL;
	UiWindow *uw = w->uw;
	view_free(w->view);   /* (its timers stopped before its widget goes) */
	free(w);
	ui_close(uw);
	if (!wins)
		ui_quit();
	else if (exiting)
		win_close(wins->uw);   /* (Exit: the next window, asked about in its turn) */
}

/* closing a window: each change asked about in turn (the last window, keeping its tabs: none) */
static void win_close_next(Win *w);

static void win_saved(int ok)
{
	if (ok && closing_win)
		win_close_next(closing_win);
	else
		exiting = 0;
}

static void win_answered(int a, void *arg)
{
	(void)arg;
	if (a < 0 || !closing_doc || !closing_win) {
		exiting = 0;   /* (Cancel: the rest stay open) */
		return;
	}
	if (a == 1) {
		save(closing_win, closing_doc, win_saved);
		return;
	}
	closing_doc->dropped = 1;   /* (Don't Save: not asked again; still changed, should a Cancel come after it) */
	win_close_next(closing_win);
}

static void win_close_next(Win *w)
{
	if (ask_win) {
		exiting = 0;
		XRaiseWindow(ui_display(), ask_win->xwin);
		return;
	}
	for (Doc *d = w->docs; d; d = d->next)
		if (text_modified(d->text) && !d->dropped) {
			doc_show(w, d);
			closing_win = w, closing_doc = d;
			ask(w, d, win_answered, NULL);
			return;
		}
	win_destroy(w);
}

static void win_close(UiWindow *uw)
{
	Win *w = win_of(uw);
	if (!w || ask_win)
		return;
	if (cfg.restore && !wins->next && !session_save()) {   /* (the last one: its tabs kept as they are) */
		win_destroy(w);
		return;
	}
	for (Doc *d = w->docs; d; d = d->next)
		d->dropped = 0;
	win_close_next(w);
}

static void win_close_asked(UiWindow *uw)   /* (this one alone, though Exit was begun and given up before) */
{
	if (!ask_win)
		exiting = 0;
	win_close(uw);
}

static void win_gone(UiWindow *uw)   /* (destroyed by the toolkit: nothing left to do but forget it) */
{
	(void)uw;
}

/* ---------- menus ---------- */

enum {
	M_NEW = 1, M_NEW_WIN, M_OPEN, M_SAVE, M_SAVE_AS, M_SAVE_ALL, M_CLOSE_TAB, M_CLOSE_WIN, M_EXIT,
	M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_DELETE, M_FIND, M_FIND_NEXT, M_FIND_PREV, M_REPLACE, M_GOTO,
	M_SELECT_ALL, M_TIME,
	M_WRAP, M_FONT, M_EOL, M_ENC = M_EOL + 3,
	M_ZOOM_IN = M_ENC + NENC, M_ZOOM_OUT, M_ZOOM_RESET, M_STATUS, M_RESTORE, M_ABOUT,
	M_REOPEN, M_DEV = M_REOPEN + NENC, M_TEMPLATE, M_OPEN_FOLDER, M_SIDE, M_PANE, M_COMPILE, M_BUILD, M_RUN, M_STOP,
	M_NEXT_ERR, M_PREV_ERR, M_BUILD_SETTINGS, M_COLORS, M_THEME, M_LANG = M_THEME + NTHEME,
};


static void opened(const char *path)
{
	if (menu_win)
		open_path(menu_win, path);
}

static void zoom(int steps)
{
	int z = cfg.zoom + steps * 10;
	cfg.zoom = z < 10 ? 10 : z > 500 ? 500 : z;
	font_reload();
	save_settings();
	for (Win *w = wins; w; w = w->next)
		update(w);
}

static void on_zoom(View *v, int steps)
{
	(void)v;
	zoom(steps);
}

static void time_date(Win *w)
{
	char s[160];
	format_time_date(s, sizeof s);
	view_replace(w->view, s, strlen(s));
}

static void save_all_next(int ok)
{
	if (!ok)
		return;
	for (Win *w = wins; w; w = w->next)
		for (Doc *d = w->docs; d; d = d->next)
			if (text_modified(d->text)) {
				doc_show(w, d);
				save(w, d, save_all_next);
				return;
			}
}

/* Format > Reopen with Encoding: the file read again, as that encoding (not while it has changes: they'd be lost) */
static void reopen_as(Win *w, int enc)
{
	Doc *d = w->cur;
	if (!d || !*d->path)
		return;
	if (text_modified(d->text)) {
		ui_message(_("Notepad"), _("Save the file, or undo its changes, before reopening it in another encoding."));
		return;
	}
	char err[256];
	int e, eol;
	if (file_read_as(d->path, d->text, enc, &e, &eol, err, sizeof err)) {
		error_box(d->path, err);
		return;
	}
	d->enc = e, d->eol = eol;
	d->caret = d->anchor = 0;
	view_set_doc(w->view, d);
	doc_show(w, d);
}

static void command(Win *w, int id)
{
	View *v = w->view;
	Doc *d = w->cur;
	menu_win = w;
	switch (id) {
	case M_NEW: {
		Doc *n = doc_untitled(w);
		if (n)
			doc_show(w, n);
		break;
	}
	case M_NEW_WIN: win_new(); break;
	case M_OPEN: {
		char dir[PATH_MAX];
		if (*d->path)
			snprintf(dir, sizeof dir, "%s", d->path);
		else if (!config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		file_browse(w->uw, dir, NULL, "text-x-generic", opened);
		break;
	}
	case M_SAVE: save(w, d, NULL); break;
	case M_SAVE_AS: save_as(w, d, NULL); break;
	case M_SAVE_ALL: save_all_next(1); break;
	case M_CLOSE_TAB: tab_close(w, d); break;
	case M_CLOSE_WIN: win_close_asked(w->uw); break;
	case M_EXIT:   /* (every window) */
		if (cfg.restore && !session_save()) {
			while (wins)
				win_destroy(wins);
		} else {
			exiting = 1;
			win_close(w->uw);
		}
		break;
	case M_UNDO: view_undo(v); break;
	case M_REDO: view_redo(v); break;
	case M_CUT: view_cut(v); break;
	case M_COPY: view_copy(v); break;
	case M_PASTE: view_paste(v); break;
	case M_DELETE: view_delete(v); break;
	case M_FIND: find_dialog(w->uw, v, 0); break;
	case M_FIND_NEXT: find_next(w->uw, v, 1); break;
	case M_FIND_PREV: find_next(w->uw, v, 0); break;
	case M_REPLACE: find_dialog(w->uw, v, 1); break;
	case M_GOTO: goto_dialog(w->uw, v); break;
	case M_SELECT_ALL: view_select_all(v); break;
	case M_TIME: time_date(w); break;
	case M_WRAP:
		cfg.wrap = !cfg.wrap;
		for (Win *x = wins; x; x = x->next)
			view_set_wrap(x->view, cfg.wrap);
		save_settings();
		break;
	case M_STATUS:
		cfg.status = !cfg.status;
		for (Win *x = wins; x; x = x->next) {
			layout(x->uw);
			ui_redraw(x->uw);
		}
		save_settings();
		break;
	case M_RESTORE:
		cfg.restore = !cfg.restore;
		save_settings();
		break;
	case M_ZOOM_IN: zoom(1); break;
	case M_ZOOM_OUT: zoom(-1); break;
	case M_ZOOM_RESET: zoom((100 - cfg.zoom) / 10); break;
	case M_DEV: np_dev_toggle(); break;
	case M_TEMPLATE: dev_command(w->dev, DEV_TEMPLATES); break;
	case M_OPEN_FOLDER: dev_command(w->dev, DEV_OPEN_FOLDER); break;
	case M_SIDE: dev_command(w->dev, DEV_SIDE); break;
	case M_PANE: dev_command(w->dev, DEV_PANE); break;
	case M_COMPILE: dev_command(w->dev, DEV_COMPILE); break;
	case M_BUILD: dev_command(w->dev, DEV_BUILD); break;
	case M_RUN: dev_command(w->dev, DEV_RUN); break;
	case M_STOP: dev_command(w->dev, DEV_STOP); break;
	case M_NEXT_ERR: dev_command(w->dev, DEV_NEXT); break;
	case M_PREV_ERR: dev_command(w->dev, DEV_PREV); break;
	case M_BUILD_SETTINGS: dev_command(w->dev, DEV_SETTINGS); break;
	case M_ABOUT: {
		char t[256];
		snprintf(t, sizeof t, _("Deskpad Notepad\nVersion %s"), DESKPAD_VERSION);
		ui_message(_("About Notepad"), t);
		break;
	}
	default:
		if (id >= M_EOL && id < M_EOL + 3) {
			d->eol = id - M_EOL;
			text_dirty(d->text);   /* (a change to save) */
			dev_doc_shown(w->dev);
			update(w);
		} else if (id >= M_ENC && id < M_ENC + NENC) {
			d->enc = id - M_ENC;
			text_dirty(d->text);
			dev_doc_shown(w->dev);
			update(w);
		} else if (id >= M_REOPEN && id < M_REOPEN + NENC)
			reopen_as(w, id - M_REOPEN);
		else if (id >= M_LANG && id < M_LANG + NLANG) {
			d->lang = id - M_LANG;
			d->lang_chosen = 1;
			view_recolor(v);
			dev_doc_shown(w->dev);
			update(w);
		}
	}
}

static void proof_news(void)
{
	for (Win *w = wins; w; w = w->next)
		view_redraw(w->view);
}

static void proof_kept(int kinds)
{
	cfg.proof = kinds;
	save_settings();
}

static void colors_changed(void)
{
	for (Win *w = wins; w; w = w->next)
		view_redraw(w->view);
	save_settings();
}

static void font_picked(const char *family, int bold, int italic, int size)
{
	snprintf(cfg.family, sizeof cfg.family, "%s", family);
	cfg.bold = bold, cfg.italic = italic, cfg.size = size;
	font_reload();
	save_settings();
}

static void menu_chosen(UiWindow *uw, int id)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	if (id == M_FONT) {
		font_dialog(uw, cfg.family, cfg.bold, cfg.italic, cfg.size, font_picked);
		return;
	}
	if (id == M_COLORS) {
		colors_dialog(uw, colors_changed);
		return;
	}
	if (id >= M_THEME && id < M_THEME + NTHEME) {
		theme_set(id - M_THEME);
		colors_changed();
		return;
	}
	ProofHost h;
	view_proof(w->view, &h);
	if (proof_chosen(&h, id))
		return;
	command(w, id);
}

/* the right button's: what's wrong with the word there first, then Windows' own */
static void context_menu(View *v, int x_root, int y_root)
{
	Win *w = win_of(view_widget(v)->win);
	Doc *d = view_doc(v);
	if (!w || !d)
		return;
	ProofHost h;
	view_proof(v, &h);
	UiMenuItem m[PROOF_ITEMS + 9];
	int k = proof_menu(&h, (long)d->caret, m), sel = d->anchor != d->caret;
	m[k++] = (UiMenuItem){.label = _("Undo"), .id = M_UNDO, .disabled = !text_can_undo(d->text)};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("Cut"), .id = M_CUT, .disabled = !sel};
	m[k++] = (UiMenuItem){.label = _("Copy"), .id = M_COPY, .disabled = !sel};
	m[k++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE};
	m[k++] = (UiMenuItem){.label = _("Delete"), .id = M_DELETE, .disabled = !sel};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("Select All"), .id = M_SELECT_ALL};
	ui_menu(w->uw, m, k, x_root, y_root, menu_chosen);
}

static void menubar_clicked(Widget *wd)
{
	Win *w = win_of(wd->win);
	if (!w || !w->cur)
		return;
	Doc *d = w->cur;
	int sel = d->anchor != d->caret, dev = DEV_ON();
	/* (without developer mode, the fifth menu is Help) */
	switch (!dev && wd->value == 4 ? 5 : wd->value) {
	case 0: {
		UiMenuItem m[] = {
			{.label = _("New tab\tCtrl+N"), .id = M_NEW},
			{.label = _("New window\tCtrl+Shift+N"), .id = M_NEW_WIN},
			{.label = _("New from Template...\tCtrl+Shift+T"), .id = M_TEMPLATE},
			{.label = _("Open...\tCtrl+O"), .id = M_OPEN},
			{.label = _("Open Folder..."), .id = M_OPEN_FOLDER},
			{.label = _("Save\tCtrl+S"), .id = M_SAVE},
			{.label = _("Save As...\tCtrl+Shift+S"), .id = M_SAVE_AS},
			{.label = _("Save all\tCtrl+Alt+S"), .id = M_SAVE_ALL},
			{.separator = 1},
			{.label = _("Close tab\tCtrl+W"), .id = M_CLOSE_TAB},
			{.label = _("Close window\tCtrl+Shift+W"), .id = M_CLOSE_WIN},
			{.label = _("Exit"), .id = M_EXIT},
		};
		if (!dev) {   /* (New from Template and Open Folder: developer mode's) */
			memmove(m + 4, m + 5, sizeof *m * 7);
			memmove(m + 2, m + 3, sizeof *m * 8);
		}
		ui_menubar_open(wd, m, dev ? 12 : 10, menu_chosen);
		break;
	}
	case 1: {
		static UiMenuItem tools[PROOF_TOOLS];
		ProofHost h;
		view_proof(w->view, &h);
		int nt = proof_tools(&h, tools);
		UiMenuItem m[] = {
			{.label = _("Undo\tCtrl+Z"), .id = M_UNDO, .disabled = !text_can_undo(d->text)},
			{.label = _("Redo\tCtrl+Y"), .id = M_REDO, .disabled = !text_can_redo(d->text)},
			{.separator = 1},
			{.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !sel},
			{.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !sel},
			{.label = _("Paste\tCtrl+V"), .id = M_PASTE},
			{.label = _("Delete\tDel"), .id = M_DELETE, .disabled = !sel},
			{.separator = 1},
			{.label = _("Find...\tCtrl+F"), .id = M_FIND},
			{.label = _("Find Next\tF3"), .id = M_FIND_NEXT},
			{.label = _("Find Previous\tShift+F3"), .id = M_FIND_PREV},
			{.label = _("Replace...\tCtrl+H"), .id = M_REPLACE},
			{.label = _("Go To...\tCtrl+G"), .id = M_GOTO},
			{.separator = 1},
			{.label = _("Select All\tCtrl+A"), .id = M_SELECT_ALL},
			{.label = dev ? _("Time/Date") : _("Time/Date\tF5"), .id = M_TIME},   /* (F5 runs, in developer mode) */
			{.separator = 1},
			{.label = _("Spelling and Grammar"), .sub = tools, .nsub = nt},
		};
		ui_menubar_open(wd, m, 18, menu_chosen);
		break;
	}
	case 2: {
		static UiMenuItem eol[3], enc[NENC], reo[NENC], lang[NLANG], col[NTHEME + 2];
		for (int i = 0; i < 3; i++)
			eol[i] = (UiMenuItem){.label = eol_name(i), .id = M_EOL + i, .radio = 1, .checked = d->eol == i};
		for (int i = 0; i < NENC; i++) {
			enc[i] = (UiMenuItem){.label = enc_name(i), .id = M_ENC + i, .radio = 1, .checked = d->enc == i};
			reo[i] = (UiMenuItem){.label = enc_name(i), .id = M_REOPEN + i};
		}
		for (int i = 0; i < NLANG; i++)
			lang[i] = (UiMenuItem){.label = lang_name(i), .id = M_LANG + i, .radio = 1, .checked = d->lang == i};
		int nc = 0;
		for (int i = 0; i < NTHEME; i++)
			if (theme_has(i))
				col[nc++] = (UiMenuItem){.label = theme_name(i), .id = M_THEME + i, .radio = 1, .checked = theme_current() == i};
		col[nc++] = (UiMenuItem){.separator = 1};
		col[nc++] = (UiMenuItem){.label = _("Customize..."), .id = M_COLORS};
		UiMenuItem m[] = {
			{.label = _("Word Wrap"), .id = M_WRAP, .checked = cfg.wrap},
			{.label = _("Font..."), .id = M_FONT},
			{.label = _("Color Scheme"), .sub = col, .nsub = nc},
			{.separator = 1},
			{.label = _("Line Endings"), .sub = eol, .nsub = 3},
			{.label = _("Encoding"), .sub = enc, .nsub = NENC},
			{.label = _("Reopen with Encoding"), .sub = reo, .nsub = NENC, .disabled = !*d->path},
			{.label = _("Programming Language"), .sub = lang, .nsub = NLANG},
		};
		ui_menubar_open(wd, m, dev ? 8 : 7, menu_chosen);
		break;
	}
	case 3: {
		static UiMenuItem z[3];
		z[0] = (UiMenuItem){.label = _("Zoom In\tCtrl+Plus"), .id = M_ZOOM_IN};
		z[1] = (UiMenuItem){.label = _("Zoom Out\tCtrl+Minus"), .id = M_ZOOM_OUT};
		z[2] = (UiMenuItem){.label = _("Restore Default Zoom\tCtrl+0"), .id = M_ZOOM_RESET};
		UiMenuItem m[] = {
			{.label = _("Zoom"), .sub = z, .nsub = 3},
			{.label = _("Status Bar"), .id = M_STATUS, .checked = cfg.status},
			{.separator = 1},
			{.label = _("Reopen Tabs at Start"), .id = M_RESTORE, .checked = cfg.restore},
			{.separator = 1},
			{.label = _("Developer Mode\tCtrl+Shift+D"), .id = M_DEV, .checked = dev},
			{.label = _("Side Panel"), .id = M_SIDE, .checked = dev_panel_on(DEV_SIDE)},
			{.label = _("Message Pane"), .id = M_PANE, .checked = dev_panel_on(DEV_PANE)},
		};
		ui_menubar_open(wd, m, dev ? 8 : 6, menu_chosen);
		break;
	}
	case 4: {   /* Compile (developer mode's) */
		Dev *dv = w->dev;
		UiMenuItem m[] = {
			{.label = _("Compile\tF8"), .id = M_COMPILE, .disabled = !dev_can(dv, DEV_COMPILE)},
			{.label = _("Build\tF9"), .id = M_BUILD, .disabled = !dev_can(dv, DEV_BUILD)},
			{.label = _("Run\tF5"), .id = M_RUN, .disabled = !dev_can(dv, DEV_RUN)},
			{.label = _("Stop\tCtrl+Break"), .id = M_STOP, .disabled = !dev_can(dv, DEV_STOP)},
			{.separator = 1},
			{.label = _("Next Problem\tF4"), .id = M_NEXT_ERR, .disabled = !dev_can(dv, DEV_NEXT)},
			{.label = _("Previous Problem\tShift+F4"), .id = M_PREV_ERR, .disabled = !dev_can(dv, DEV_PREV)},
			{.separator = 1},
			{.label = _("Build Settings..."), .id = M_BUILD_SETTINGS},
		};
		ui_menubar_open(wd, m, 9, menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Notepad"), .id = M_ABOUT}};
		ui_menubar_open(wd, m, 1, menu_chosen);
	}
	}
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	Win *w = win_of(uw);
	if (!w)
		return 0;
	int ctrl = state & ControlMask, shift = state & ShiftMask, alt = state & Mod1Mask;
	int id = 0;
	if (sym == XK_Escape)   /* (Notepad's window isn't a dialog: Escape doesn't close it, wherever the focus is) */
		return 1;
	if (ctrl) {
		switch (sym) {
		case XK_n: case XK_N: id = shift ? M_NEW_WIN : M_NEW; break;
		case XK_t: case XK_T: id = shift && DEV_ON() ? M_TEMPLATE : M_NEW; break;
		case XK_d: case XK_D: id = shift ? M_DEV : 0; break;
		case XK_Break: case XK_Pause: id = DEV_ON() ? M_STOP : 0; break;
		case XK_o: case XK_O: id = M_OPEN; break;
		case XK_s: case XK_S: id = alt ? M_SAVE_ALL : shift ? M_SAVE_AS : M_SAVE; break;
		case XK_w: case XK_W: id = shift ? M_CLOSE_WIN : M_CLOSE_TAB; break;
		case XK_z: case XK_Z: id = shift ? M_REDO : M_UNDO; break;
		case XK_y: case XK_Y: id = M_REDO; break;
		case XK_x: case XK_X: id = M_CUT; break;
		case XK_c: case XK_C: id = M_COPY; break;
		case XK_v: case XK_V: id = M_PASTE; break;
		case XK_f: case XK_F: id = M_FIND; break;
		case XK_h: case XK_H: id = M_REPLACE; break;
		case XK_g: case XK_G: id = M_GOTO; break;
		case XK_a: case XK_A: id = M_SELECT_ALL; break;
		case XK_plus: case XK_equal: case XK_KP_Add: id = M_ZOOM_IN; break;
		case XK_minus: case XK_KP_Subtract: id = M_ZOOM_OUT; break;
		case XK_0: case XK_KP_0: id = M_ZOOM_RESET; break;
		case XK_Insert: id = M_COPY; break;
		case XK_Tab: case XK_ISO_Left_Tab: case XK_Next: case XK_Prior: {   /* (the next tab, or the one before) */
			int back = shift || sym == XK_ISO_Left_Tab || sym == XK_Prior;
			Doc *prev = NULL, *last = NULL;
			for (Doc *d = w->docs; d; d = d->next) {
				if (d->next == w->cur)
					prev = d;
				last = d;
			}
			doc_show(w, back ? (prev ? prev : last) : (w->cur->next ? w->cur->next : w->docs));
			return 1;
		}
		}
		if (sym >= XK_1 && sym <= XK_9 && !shift) {   /* (Ctrl+1..8: that tab; Ctrl+9: the last) */
			Doc *d = w->docs, *last = d;
			for (int i = 0; d; d = d->next, i++) {
				last = d;
				if (i == (int)(sym - XK_1) && sym != XK_9)
					break;
			}
			doc_show(w, sym == XK_9 ? last : d ? d : last);
			return 1;
		}
	} else if (shift && sym == XK_Insert)
		id = M_PASTE;
	else if (shift && sym == XK_Delete && w->cur->anchor != w->cur->caret)
		id = M_CUT;
	else if (sym == XK_F3)
		id = shift ? M_FIND_PREV : M_FIND_NEXT;
	else if (sym == XK_F5)
		id = DEV_ON() ? M_RUN : M_TIME;
	else if (sym == XK_F7) {
		ProofHost h;
		view_proof(w->view, &h);
		proof_dialog(&h);
		return 1;
	} else if (DEV_ON() && sym == XK_F8)
		id = M_COMPILE;
	else if (DEV_ON() && sym == XK_F9)
		id = M_BUILD;
	else if (DEV_ON() && sym == XK_F4 && !alt)
		id = shift ? M_PREV_ERR : M_NEXT_ERR;
	if (!id)
		return 0;
	Widget *f = uw->focus;   /* (typing in a box or a panel of developer mode's: those keys are its own) */
	if ((id == M_UNDO || id == M_REDO || id == M_CUT || id == M_COPY || id == M_PASTE || id == M_SELECT_ALL) && f &&
	    f != view_widget(w->view) && (f->type == UI_EDIT || f->type == UI_CUSTOM))
		return 0;
	command(w, id);
	return 1;
}

/* ---------- settings ---------- */

static void load_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	snprintf(cfg.family, sizeof cfg.family, "%s", config_get(c, "notepad", "font", cfg.family));
	cfg.bold = config_bool(c, "notepad", "bold", cfg.bold);
	cfg.italic = config_bool(c, "notepad", "italic", cfg.italic);
	cfg.size = config_int(c, "notepad", "size", cfg.size);
	cfg.zoom = config_int(c, "notepad", "zoom", cfg.zoom);
	cfg.wrap = config_bool(c, "notepad", "word_wrap", cfg.wrap);
	cfg.status = config_bool(c, "notepad", "status_bar", cfg.status);
	cfg.restore = config_bool(c, "notepad", "reopen_tabs", cfg.restore);
	if (cfg.size < 4 || cfg.size > 200)
		cfg.size = 11;
	if (cfg.zoom < 10 || cfg.zoom > 500)
		cfg.zoom = 100;
	theme_load(c);
	cfg.proof = (config_bool(c, "notepad", "check_spelling", 0) ? PROOF_SPELL : 0) |
	            (config_bool(c, "notepad", "check_grammar", 0) ? PROOF_GRAMMAR : 0);
	config_free(c);
}

static void save_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	config_set(c, "notepad", "font", cfg.family);
	config_set_bool(c, "notepad", "bold", cfg.bold);
	config_set_bool(c, "notepad", "italic", cfg.italic);
	config_set_int(c, "notepad", "size", cfg.size);
	config_set_int(c, "notepad", "zoom", cfg.zoom);
	config_set_bool(c, "notepad", "word_wrap", cfg.wrap);
	config_set_bool(c, "notepad", "status_bar", cfg.status);
	config_set_bool(c, "notepad", "reopen_tabs", cfg.restore);
	theme_save(c);
	config_set_bool(c, "notepad", "check_spelling", (cfg.proof & PROOF_SPELL) != 0);
	config_set_bool(c, "notepad", "check_grammar", (cfg.proof & PROOF_GRAMMAR) != 0);
	config_save(c, path);
	config_free(c);
}

/* ---------- the session: the tabs kept between runs ---------- */

static void state_dir(char *out, size_t n) { config_state_path(out, n, "notepad"); }

/* all of it written beside what was kept before, and only then put in its place: a full disk, or a crash as it's
   written, leaves the tabs kept last. 0 when they're kept */
static int session_save(void)
{
	char dir[PATH_MAX], path[PATH_MAX + 32], next[PATH_MAX + 32], unsaved[1000] = {0};
	state_dir(dir, sizeof dir);
	if (config_make_dirs(dir, 0700, 0700))
		return -1;
	snprintf(next, sizeof next, "%.4000s/session.next", dir);
	Config *c = config_load("");
	int n = 0, wi = 0, bad = 0;
	for (Win *w = wins; w; w = w->next, wi++)
		for (Doc *d = w->docs; d; d = d->next, n++) {
			char sec[32];
			snprintf(sec, sizeof sec, "tab.%d", n);
			config_set_int(c, sec, "window", wi);
			config_set(c, sec, "path", d->path);
			config_set_int(c, sec, "number", d->number);
			config_set_int(c, sec, "caret", (int)d->caret);
			config_set_int(c, sec, "eol", d->eol);
			config_set_int(c, sec, "encoding", d->enc);
			config_set_bool(c, sec, "current", d == w->cur);
			config_set(c, sec, "language", d->lang_chosen ? lang_id(d->lang) : "");
			int un = text_modified(d->text) || !*d->path;
			config_set_bool(c, sec, "unsaved", un);
			if (un && (text_len(d->text) || *d->path)) {   /* (its text as it is: UTF-8, '\n' lines) */
				if (n >= 1000) {   /* (more than come back) */
					bad = 1;
					continue;
				}
				unsaved[n] = 1;
				snprintf(path, sizeof path, "%.4000s/%d.next", dir, n);
				FILE *f = fopen(path, "wb");
				char *s = text_get(d->text, 0, text_len(d->text));
				bad |= !f || !s || fwrite(s, 1, text_len(d->text), f) != text_len(d->text);
				if (f)
					bad |= fclose(f) != 0;
				free(s);
			}
		}
	config_set_int(c, "session", "tabs", n);
	bad |= config_save(c, next) != 0;
	config_free(c);
	for (int i = 0; i < 1000; i++) {
		char to[PATH_MAX + 32];
		snprintf(path, sizeof path, "%.4000s/%d.next", dir, i);
		snprintf(to, sizeof to, "%.4000s/%d.txt", dir, i);
		if (unsaved[i] && !bad)
			bad |= rename(path, to) != 0;
		else if (unsaved[i])
			unlink(path);
		else if (!bad && unlink(to) && i > n + 64)
			break;
	}
	snprintf(path, sizeof path, "%.4000s/session.conf", dir);
	if (bad || rename(next, path)) {
		unlink(next);
		return -1;
	}
	session_dirty = 0;
	return 0;
}

static void session_restore(void)
{
	char dir[PATH_MAX], path[PATH_MAX + 32];
	state_dir(dir, sizeof dir);
	snprintf(path, sizeof path, "%.4000s/session.conf", dir);
	Config *c = config_load(path);
	int n = config_int(c, "session", "tabs", 0);
	Win *w = NULL;
	int at = -1;
	for (int i = 0; i < n && i < 1000; i++) {
		char sec[32];
		snprintf(sec, sizeof sec, "tab.%d", i);
		int wi = config_int(c, sec, "window", 0);
		if (!w || wi != at) {
			w = win_new();
			if (!w)
				break;
			at = wi;
			/* (the window's blank tab goes once one comes back) */
			Doc *blank = w->docs;
			w->docs = NULL, w->cur = NULL;
			view_set_doc(w->view, NULL);
			doc_free(blank);
		}
		Doc *d = doc_new();
		if (!d)
			continue;
		snprintf(d->path, sizeof d->path, "%s", config_get(c, sec, "path", ""));
		d->number = config_int(c, sec, "number", 1);
		d->eol = config_int(c, sec, "eol", EOL_LF);
		d->enc = config_int(c, sec, "encoding", ENC_UTF8);
		if (d->eol < 0 || d->eol > EOL_CR)
			d->eol = EOL_LF;
		if (d->enc < 0 || d->enc >= NENC)
			d->enc = ENC_UTF8;
		int unsaved = config_bool(c, sec, "unsaved", 0), ok = 0;
		if (unsaved) {
			char tp[PATH_MAX + 32];
			snprintf(tp, sizeof tp, "%.4000s/%d.txt", dir, i);
			FILE *f = fopen(tp, "rb");
			if (f) {
				fseek(f, 0, SEEK_END);
				long len = ftell(f);
				fseek(f, 0, SEEK_SET);
				char *s = len >= 0 ? malloc((size_t)len + 1) : NULL;
				if (s && fread(s, 1, (size_t)len, f) == (size_t)len) {
					text_set(d->text, s, (size_t)len);
					ok = 1;
				}
				free(s);
				fclose(f);
			}
			if (ok && (*d->path || text_len(d->text)))
				text_dirty(d->text);
			ok = ok || !*d->path;
		} else {
			char err[256];
			ok = file_read(d->path, d->text, &d->enc, &d->eol, err, sizeof err) == 0;
		}
		if (!ok) {
			doc_free(d);
			continue;
		}
		int chosen = lang_by_id(config_get(c, sec, "language", ""));
		d->lang = chosen >= 0 ? chosen : lang_detect(d->path, d->text);
		d->lang_chosen = chosen >= 0;
		int at_c = config_int(c, sec, "caret", 0);
		size_t caret = at_c > 0 ? (size_t)at_c : 0;
		if (caret > text_len(d->text))
			caret = text_len(d->text);
		while (caret > 0 && caret < text_len(d->text) && ((unsigned char)text_at(d->text, caret) & 0xc0) == 0x80)
			caret--;   /* (never inside a character) */
		d->caret = d->anchor = caret;
		doc_add(w, d, 0);
		if (config_bool(c, sec, "current", 0) || !w->cur)
			doc_show(w, d);
	}
	config_free(c);
	for (Win *x = wins; x; x = x->next)   /* (a window whose tabs couldn't come back: a blank one) */
		if (!x->docs)
			doc_show(x, doc_untitled(x));
}

static void session_tick(void *arg)
{
	(void)arg;
	if (cfg.restore && wins && !quitting && session_dirty)
		session_save();   /* (kept every so often too, when something changed: a crash loses little) */
	ui_timer(30000, session_tick, NULL);
}

/* ---------- one Notepad: files sent to the one running ---------- */

static int ipc_event(XEvent *e)
{
	if (clip_event(e) || dev_event(e))
		return 1;
	if (e->type != PropertyNotify || e->xproperty.window != ipc || e->xproperty.atom != a_open ||
	    e->xproperty.state != PropertyNewValue)
		return 0;
	Display *dpy = ui_display();
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *p = NULL;
	if (XGetWindowProperty(dpy, ipc, a_open, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n, &after, &p) != Success ||
	    !p)
		return 1;
	/* paths, each ending in a NUL; "\x01" alone: a new window */
	Win *w = last_used ? last_used : wins;
	for (unsigned long i = 0; i < n;) {
		const char *s = (const char *)p + i;
		size_t l = strnlen(s, n - i);
		if (!strcmp(s, "\x01"))
			w = win_new();
		else if (l && w)
			open_path(w, s);
		i += l + 1;
	}
	XFree(p);
	w = last_used ? last_used : w;   /* (a file open already: the window it's in) */
	if (w) {
		XMapRaised(dpy, w->uw->xwin);
		XEvent ev = {0};
		ev.xclient.type = ClientMessage;
		ev.xclient.window = w->uw->xwin;
		ev.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
		ev.xclient.format = 32;
		ev.xclient.data.l[0] = 2;
		XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
	}
	return 1;
}

/* the files (or a new window) to the Notepad running; 0 when there was one */
static int send_to_running(int argc, char **argv)
{
	Display *dpy = ui_display();
	Atom me = XInternAtom(dpy, "_DESKPAD_NOTEPAD", False);
	a_open = XInternAtom(dpy, "_DESKPAD_NOTEPAD_OPEN", False);
	Window owner = XGetSelectionOwner(dpy, me);
	if (owner == None) {
		XSetWindowAttributes a = {.event_mask = PropertyChangeMask};
		ipc = XCreateWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent, CWEventMask, &a);
		XSetSelectionOwner(dpy, me, ipc, CurrentTime);
		return -1;
	}
	char buf[65536];
	size_t n = 0;
	if (argc <= 1)
		buf[n++] = '\x01', buf[n++] = 0;
	for (int i = 1; i < argc; i++) {
		char real[PATH_MAX];
		path_whole(argv[i], real);
		size_t l = strlen(real) + 1;
		if (n + l > sizeof buf)
			break;
		memcpy(buf + n, real, l);
		n += l;
	}
	XChangeProperty(dpy, owner, a_open, XA_STRING, 8, PropModeAppend, (unsigned char *)buf, (int)n);
	XSync(dpy, False);
	return 0;
}

/* ---------- a window ---------- */

/* the menu bar: developer mode's has Compile before Help */
static void menus_set(Win *w)
{
	const char *const menus[] = {_("File"), _("Edit"), _("Format"), _("View"), _("Compile"), _("Help")};
	if (DEV_ON())
		ui_set_items(w->menubar, menus, 6);
	else {
		const char *const plain[] = {menus[0], menus[1], menus[2], menus[3], menus[5]};
		ui_set_items(w->menubar, plain, 5);
	}
}

static Win *win_new(void)
{
	Win *w = calloc(1, sizeof *w);
	if (!w)
		return NULL;
	w->uw = ui_window(_("Notepad"), 720, 520, 0);
	if (!w->uw) {
		free(w);
		return NULL;
	}
	w->tab_hover = -1, w->tab_pressed = -3;
	w->next = wins;
	wins = w;
	last_used = w;
	ui_window_icon_named(w->uw, "accessories-text-editor");
	w->uw->on_close = win_close_asked;
	w->uw->on_resize = layout;
	w->uw->on_key = on_key;
	w->uw->on_destroy = win_gone;
	w->menubar = ui_add(w->uw, UI_MENUBAR, 0, 0, 0, 0, "");
	menus_set(w);
	w->menubar->on_change = menubar_clicked;
	w->tabs = ui_add(w->uw, UI_CUSTOM, 0, 0, 10, TABS_H, "");
	w->tabs->draw = draw_tabs;
	w->tabs->event = tabs_event;
	w->tabs->data = w;
	w->view = view_new(w->uw);
	view_on_menu(w->view, context_menu);
	view_on_change(w->view, view_changed);
	view_on_zoom(w->view, on_zoom);
	if (text_font) {
		view_set_font(w->view, text_font);
		view_set_styles(w->view, text_bold, text_italic);
	}
	view_set_wrap(w->view, cfg.wrap);
	w->status = ui_add(w->uw, UI_CUSTOM, 0, 0, 10, STATUS_H, "");
	w->status->draw = draw_status;
	w->status->data = w;
	w->dev = dev_new(w->uw);
	if (!w->dev) {
		view_free(w->view);
		wins = w->next;
		last_used = wins;
		ui_close(w->uw);
		free(w);
		return NULL;
	}
	dev_show(w->dev, DEV_ON());
	view_set_dev(w->view, DEV_ON());
	layout(w->uw);
	doc_show(w, doc_untitled(w));
	w->uw->focus = view_widget(w->view);
	ui_show(w->uw);
	return w;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-notepad");
	if (ui_init()) {
		fprintf(stderr, "deskpad-notepad: can't open the display\n");
		return 1;
	}
	if (send_to_running(argc, argv) == 0)
		return 0;
	load_settings();
	proof_start(cfg.proof, proof_news, proof_kept);
	dev_load_settings();
	clip_init(ui_display());
	ui_event_hook(ipc_event);
	font_reload();
	if (cfg.restore)
		session_restore();
	if (!wins)
		win_new();
	Win *w = last_used ? last_used : wins;
	for (int i = 1; i < argc; i++)
		open_path(w, argv[i]);
	ui_timer(30000, session_tick, NULL);
	ui_run();
	quitting = 1;
	clip_keep();
	return 0;
}

/* ---------- what developer mode asks of the windows ---------- */

void np_command(UiWindow *uw, int which)
{
	Win *w = win_of(uw);
	if (w)
		command(w, which == NPC_NEW ? M_NEW : which == NPC_OPEN ? M_OPEN : M_SAVE);
}

Doc *np_doc(UiWindow *uw)
{
	Win *w = win_of(uw);
	return w ? w->cur : NULL;
}

View *np_view(UiWindow *uw)
{
	Win *w = win_of(uw);
	return w ? w->view : NULL;
}

BFont *np_text_font(void) { return text_font; }

void np_open(UiWindow *uw, const char *path)
{
	Win *w = win_of(uw);
	if (w)
		open_path(w, path);
}

void np_goto(UiWindow *uw, const char *path, int line, int col)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	char real[PATH_MAX];
	if (!realpath(path, real))
		snprintf(real, sizeof real, "%s", path);
	if (!w->cur || strcmp(w->cur->path, real))
		open_path(w, real);
	for (Win *x = wins; x; x = x->next)   /* (in whichever window has it) */
		if (x->cur && !strcmp(x->cur->path, real)) {
			view_goto_line_col(x->view, line, col);
			x->uw->focus = view_widget(x->view);
			ui_redraw(x->uw);
			return;
		}
}

int np_is_open(const char *path)
{
	for (Win *w = wins; w; w = w->next)
		for (Doc *d = w->docs; d; d = d->next)
			if (!strcmp(d->path, path))
				return 1;
	return 0;
}

/* a file or folder renamed in Files: the tabs of it (or in it) follow */
void np_path_renamed(const char *from, const char *to)
{
	size_t fl = strlen(from);
	for (Win *w = wins; w; w = w->next) {
		for (Doc *d = w->docs; d; d = d->next) {
			if (strncmp(d->path, from, fl) || (d->path[fl] && d->path[fl] != '/'))
				continue;
			char np[sizeof d->path];
			snprintf(np, sizeof np, "%.2000s%.2000s", to, d->path + fl);
			snprintf(d->path, sizeof d->path, "%s", np);
			if (!d->lang_chosen) {
				d->lang = lang_detect(d->path, d->text);
				if (w->cur == d)
					view_recolor(w->view);
			}
		}
		update(w);
	}
	session_dirty = 1;
}

static void (*save_then_cb)(int ok, void *arg);
static void *save_then_arg;

static void save_then_done(int ok)
{
	void (*cb)(int, void *) = save_then_cb;
	save_then_cb = NULL;
	if (cb)
		cb(ok, save_then_arg);
}

void np_save_then(UiWindow *uw, void (*cb)(int ok, void *arg), void *arg)
{
	Win *w = win_of(uw);
	if (!w || !w->cur)
		return;
	Doc *d = w->cur;
	if (*d->path) {   /* (the others changed in its folder: saved too, without asking: a Makefile builds them) */
		char dir[PATH_MAX], lost[64];
		snprintf(dir, sizeof dir, "%s", d->path);
		char *sl = strrchr(dir, '/');
		if (sl)
			sl[1] = 0;
		size_t dl = strlen(dir);
		for (Win *x = wins; x; x = x->next)
			for (Doc *o = x->docs; o; o = o->next)
				if (o != d && *o->path && text_modified(o->text) && !strncmp(o->path, dir, dl) &&
				    !strchr(o->path + dl, '/') && (o->lossy_ok == o->enc + 1 || !file_loses(o->text, o->enc, lost, sizeof lost)) &&
				    write_doc(o) == 0)
					update(x);
	}
	save_then_cb = cb, save_then_arg = arg;
	if (!*d->path || text_modified(d->text))
		save(w, d, save_then_done);
	else
		save_then_done(1);
}

/* New from Template's: a tab for a file not made yet (made when it's saved) */
void np_new_doc(UiWindow *uw, const char *path, const char *text, int eol, int enc, int lang)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	Doc *d = doc_new();
	if (!d)
		return;
	snprintf(d->path, sizeof d->path, "%s", path);
	text_set(d->text, text, strlen(text));
	text_dirty(d->text);
	d->eol = eol, d->enc = enc, d->lang = lang;
	d->lang_chosen = lang != lang_detect(path, d->text);
	Doc *c = w->cur;
	doc_add(w, d, 1);
	if (c && !*c->path && !text_modified(c->text) && !text_len(c->text))   /* (the blank Untitled: replaced) */
		tab_close(w, c);
	doc_show(w, d);
	w->uw->focus = view_widget(w->view);
}

void np_each_doc(void (*fn)(Doc *d, void *arg), void *arg)
{
	for (Win *w = wins; w; w = w->next)
		for (Doc *d = w->docs; d; d = d->next)
			fn(d, arg);
}

void np_doc_changed(UiWindow *uw)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	update(w);
	view_redraw(w->view);
}

void np_relayout(UiWindow *uw)
{
	layout(uw);
	ui_redraw(uw);
}

/* View > Developer Mode: every window's */
void np_dev_toggle(void)
{
	int on = !DEV_ON();
	for (Win *w = wins; w; w = w->next) {
		dev_show(w->dev, on);
		view_set_dev(w->view, on);
		menus_set(w);
		layout(w->uw);
		if (on)
			dev_doc_shown(w->dev);
		else   /* (not in a panel that's gone) */
			w->uw->focus = view_widget(w->view);
		ui_redraw(w->uw);
	}
}
