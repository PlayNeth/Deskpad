/* Notepad's developer mode, as Geany is laid out: a toolbar (New, Open, Save; Compile, Build, Run; the file's
 * Language, Encoding and Line endings), down the left the folder's files (Files) and the file's functions and types
 * (Symbols), along the bottom what the compiler said (Compiler), the program run (Run: what it prints, and a box to
 * type what it asks for) and the problems found (Problems). The commands are the language's (Build Settings,
 * devdlg.c), run through the shell in the file's folder; what they print that names a file, a line and a column is
 * a place to go to (double-click, F4), and marks that line in its margin. The panels' dividers can be dragged. */
#define _GNU_SOURCE
#include "notepad.h"
#include "browse.h"
#include "config.h"
#include "i18n.h"
#include "toolband.h"

#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define SPLIT 5                 /* (a divider's room) */
#define PTAB_H 18               /* (the toolkit's tab strip: TAB_H) */
#define HEAD_H 22               /* (Files' strip: the folder, Up, Refresh) */
#define INPUT_H 23              /* (Run's box to type in) */
#define MAX_OUT 20000           /* (lines an output pane keeps: the oldest go) */

/* ---------- the settings (every window's) ---------- */

static struct {
	int on, side, pane, side_w, pane_h, save_first, use_make;
} dc = {0, 1, 1, 210, 170, 1, 1};

int dev_panel_on(int what) { return what == DEV_SIDE ? dc.side : what == DEV_PANE ? dc.pane : dc.on; }

void dev_load_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	dc.on = config_bool(c, "developer", "on", dc.on);
	dc.side = config_bool(c, "developer", "side_panel", dc.side);
	dc.pane = config_bool(c, "developer", "message_pane", dc.pane);
	dc.side_w = config_int(c, "developer", "side_width", dc.side_w);
	dc.pane_h = config_int(c, "developer", "pane_height", dc.pane_h);
	dc.save_first = config_bool(c, "developer", "save_first", dc.save_first);
	dc.use_make = config_bool(c, "developer", "use_makefile", dc.use_make);
	if (dc.side_w < 120 || dc.side_w > 1200)
		dc.side_w = 210;
	if (dc.pane_h < 80 || dc.pane_h > 1200)
		dc.pane_h = 170;
	config_free(c);
	dev_cmds_load();
}

static void save_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "developer", "on", dc.on);
	config_set_bool(c, "developer", "side_panel", dc.side);
	config_set_bool(c, "developer", "message_pane", dc.pane);
	config_set_int(c, "developer", "side_width", dc.side_w);
	config_set_int(c, "developer", "pane_height", dc.pane_h);
	config_set_bool(c, "developer", "save_first", dc.save_first);
	config_set_bool(c, "developer", "use_makefile", dc.use_make);
	config_save(c, path);
	config_free(c);
}

int dev_option(int which) { return which ? dc.use_make : dc.save_first; }

void dev_set_option(int which, int on)
{
	if (which)
		dc.use_make = on;
	else
		dc.save_first = on;
	save_settings();
}

/* ---------- a window's developer mode ---------- */

typedef struct TRow {
	char *name, *path;          /* (Symbols: path NULL) */
	short level;
	char dir, open, kind;
	int line;
} TRow;

typedef struct Tree {
	Widget *w;
	TRow *rows;
	int n, cap, sel, hover, files;
	UiBar bar;
	Time last_click;
	int last_row;
} Tree;

enum { OL_PLAIN, OL_CMD, OL_ERROR, OL_WARNING, OL_GOOD, OL_BAD, OL_INPUT };
typedef struct OLine {
	char *s;
	unsigned char kind;
	int diag;                   /* (the problem it is: -1 none) */
} OLine;

typedef struct Out {
	Widget *w;
	OLine *l;
	int n, cap, sel, open;      /* (open: the last line goes on: no newline yet) */
	int cr;                     /* (a lone \r came: the line is written again from its start) */
	UiBar bar;
	Time last_click;
} Out;

typedef struct Diag {
	char *path, *msg;
	int line, col, kind, out;   /* (out: its line in the Compiler or Run pane) */
	int pane;
} Diag;

enum { B_NEW, B_OPEN, B_SAVE, B_COMPILE, B_BUILD, B_RUN, NB };

struct Dev {
	UiWindow *uw;
	Widget *band, *lang_c, *enc_c, *eol_c;
	Widget *side, *head, *sym_w, *bottom, *problems, *input, *tool_w;
	Window split_v, split_h;
	int on, drag, drag_from, drag_size;
	int bx[NB], bw[NB], label_x[3], hover, pressed;
	Tree tree, syms;
	Out out[2];
	Diag *diags;
	int ndiags, diag_at, nerr, nwarn;
	char py_last;               /* (a Python traceback's place was the last line read: its error comes next) */
	int py_diag;
	char rust_kind, rust_msg[256];
	/* the program running */
	pid_t pid;
	int fd, what, pane, killed, ok_status;
	struct timespec t0;
	char dir[PATH_MAX], built[PATH_MAX];
	char status[300], tool[300];
	int tool_missing;
	char root[PATH_MAX];
	int root_pinned;
	Doc *sym_doc;
	unsigned sym_ver;
	int sym_lang;
	struct Dev *next;
};

static Dev *devs;

static Dev *dev_of(UiWindow *uw)
{
	for (Dev *d = devs; d; d = d->next)
		if (d->uw == uw)
			return d;
	return NULL;
}

static int row_h(void)
{
	int h = font_height(ui_font(0)) + 4;
	return h > 18 ? h : 18;
}

/* ---------- small things ---------- */

static double since(const struct timespec *t0)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)(t.tv_sec - t0->tv_sec) + (double)(t.tv_nsec - t0->tv_nsec) / 1e9;
}

static void tilde(const char *path, char *out, size_t n)
{
	const char *h = getenv("HOME");
	size_t hl = h ? strlen(h) : 0;
	if (hl > 1 && !strncmp(path, h, hl) && (path[hl] == '/' || !path[hl]))
		snprintf(out, n, "~%s", path + hl);
	else
		snprintf(out, n, "%s", path);
}

static void dir_of(const char *path, char *out, size_t n)
{
	snprintf(out, n, "%s", path);
	char *s = strrchr(out, '/');
	if (s && s != out)
		*s = 0;
	else if (s)
		s[1] = 0;
}

/* a program on PATH (or a path to one): where; 0 when there's none */
static int on_path(const char *prog, char *out, size_t n)
{
	if (!prog || !*prog)
		return 0;
	if (strchr(prog, '/')) {
		snprintf(out, n, "%s", prog);
		return access(prog, X_OK) == 0;
	}
	const char *p = getenv("PATH");
	char buf[8192];
	snprintf(buf, sizeof buf, "%s", p && *p ? p : "/usr/local/bin:/usr/bin:/bin");
	for (char *save = NULL, *d = strtok_r(buf, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		snprintf(out, n, "%s/%s", d, prog);
		struct stat st;
		if (stat(out, &st) == 0 && S_ISREG(st.st_mode) && access(out, X_OK) == 0)
			return 1;
	}
	return 0;
}

/* a command's program: its first word but for VAR=value before it, unquoted ("" for ./%e: the program built) */
static void cmd_prog(const char *cmd, char *out, size_t n)
{
	*out = 0;
	const char *p = cmd;
	for (;;) {
		while (*p == ' ' || *p == '\t')
			p++;
		const char *a = p;
		size_t k = 0;
		char q = 0;
		while (*p && (q || (*p != ' ' && *p != '\t'))) {
			if (!q && (*p == '"' || *p == '\''))
				q = *p;
			else if (q && *p == q)
				q = 0;
			else if (k + 1 < n)
				out[k++] = *p;
			p++;
		}
		out[k] = 0;
		if (!strchr(out, '=') || strchr(out, '/') || a == p)
			break;
	}
	if (!strncmp(out, "./", 2) || strstr(out, "%e") || strstr(out, "%f"))
		*out = 0;
}

/* a tool's version, from its --version (kept: asked once each) */
const char *dev_tool_version(const char *prog)
{
	static struct { char prog[64], ver[48]; } seen[24];
	static int nseen;
	for (int i = 0; i < nseen; i++)
		if (!strcmp(seen[i].prog, prog))
			return seen[i].ver;
	char path[PATH_MAX], cmd[PATH_MAX + 32], line[512] = "";
	if (!on_path(prog, path, sizeof path))
		return "";
	snprintf(cmd, sizeof cmd, "'%s' %s 2>&1", path, !strcmp(prog, "go") ? "version" : "--version");
	FILE *f = popen(cmd, "r");
	if (f) {
		if (!fgets(line, sizeof line, f))
			*line = 0;
		while (fgetc(f) != EOF)
			;
		pclose(f);
	}
	char ver[48] = "";
	for (char *s = line; *s; s++)   /* (its first number with a dot in it: 16.2.1, 3.13.1) */
		if (*s >= '0' && *s <= '9' && (s == line || s[-1] == ' ' || s[-1] == 'v' || s[-1] == 'o')) {
			size_t k = 0;
			int dot = 0;
			while (k + 1 < sizeof ver && ((s[k] >= '0' && s[k] <= '9') || s[k] == '.'))
				dot |= s[k] == '.', ver[k] = s[k], k++;
			ver[k] = 0;
			if (dot)
				break;
			*ver = 0;
		}
	if (nseen < 24) {
		snprintf(seen[nseen].prog, sizeof seen[nseen].prog, "%s", prog);
		snprintf(seen[nseen].ver, sizeof seen[nseen].ver, "%s", ver);
		return seen[nseen++].ver;
	}
	return "";
}

int dev_tool_path(const char *prog, char *out, size_t n) { return on_path(prog, out, n); }

/* ---------- the commands ---------- */

/* a command for the document: %f its name, %e that without its extension, %d its folder (each made safe inside
   double quotes, as the commands quote them) */
static void expand(const char *cmd, const char *path, char *out, size_t n)
{
	char dir[PATH_MAX], name[PATH_MAX], base[PATH_MAX];
	dir_of(path, dir, sizeof dir);
	const char *s = strrchr(path, '/');
	snprintf(name, sizeof name, "%s", s ? s + 1 : path);
	snprintf(base, sizeof base, "%s", name);
	char *dot = strrchr(base, '.');
	if (dot && dot != base)
		*dot = 0;
	size_t k = 0;
	for (const char *p = cmd; *p && k + 1 < n; p++) {
		const char *put = NULL;
		if (*p == '%' && (p[1] == 'f' || p[1] == 'e' || p[1] == 'd')) {
			put = p[1] == 'f' ? name : p[1] == 'e' ? base : dir;
			p++;
		} else if (*p == '%' && p[1] == '%') {
			out[k++] = '%';
			p++;
			continue;
		}
		if (!put) {
			out[k++] = *p;
			continue;
		}
		for (; *put && k + 2 < n; put++) {
			if (strchr("\"$`\\", *put))
				out[k++] = '\\';
			out[k++] = *put;
		}
	}
	out[k] = 0;
}

static int has_makefile(const char *dir)
{
	static const char *const names[] = {"Makefile", "makefile", "GNUmakefile"};
	char p[PATH_MAX + 16];
	for (int i = 0; i < 3; i++) {
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		if (access(p, R_OK) == 0)
			return 1;
	}
	return 0;
}

/* the command a document would run for what (DEV_COMPILE, _BUILD, _RUN); "" none */
static const char *doc_cmd(Doc *d, int what)
{
	static char buf[1024];
	if (!d)
		return "";
	if (what == DEV_BUILD && *d->path && d->lang != LANG_MARKDOWN && d->lang != LANG_HTML && d->lang != LANG_INI) {
		char dir[PATH_MAX];
		dir_of(d->path, dir, sizeof dir);
		if (d->lang == LANG_MAKE || (dc.use_make && (d->lang == LANG_C || d->lang == LANG_CPP) && has_makefile(dir)))
			return "make";   /* (C's and C++'s: a folder's Makefile builds them; other languages' files have their own) */
	}
	snprintf(buf, sizeof buf, "%s", dev_cmd(d->lang, what - DEV_COMPILE));
	return buf;
}

/* ---------- output panes ---------- */

static void out_clear(Out *o)
{
	for (int i = 0; i < o->n; i++)
		free(o->l[i].s);
	o->n = 0, o->sel = -1, o->open = 0, o->cr = 0;
	o->bar.first = 0;
	if (o->w)
		ui_damage(o->w);
}

static int out_vis(Out *o)
{
	BFont *f = np_text_font() ? np_text_font() : ui_font(0);
	int v = (o->w->h - 4) / font_height(f);
	return v > 1 ? v : 1;
}

static int out_at_end(Out *o) { return o->bar.first + out_vis(o) >= o->n - 1; }

static void out_scroll_end(Out *o)
{
	o->bar.first = o->n - out_vis(o);
	if (o->bar.first < 0)
		o->bar.first = 0;
}

static OLine *out_new_line(Out *o, int kind)
{
	if (o->n >= MAX_OUT) {   /* (the oldest thousand go) */
		for (int i = 0; i < 1000; i++)
			free(o->l[i].s);
		memmove(o->l, o->l + 1000, sizeof *o->l * (size_t)(o->n - 1000));
		o->n -= 1000;
		o->sel = o->sel >= 1000 ? o->sel - 1000 : -1;
	}
	if (o->n == o->cap) {
		int c = o->cap ? o->cap * 2 : 256;
		OLine *l = realloc(o->l, sizeof *l * (size_t)c);
		if (!l)
			return NULL;
		o->l = l, o->cap = c;
	}
	OLine *l = &o->l[o->n++];
	l->s = strdup("");
	l->kind = (unsigned char)kind;
	l->diag = -1;
	return l->s ? l : (o->n--, NULL);
}

static void out_put(Out *o, const char *s, int kind)
{
	int follow = out_at_end(o);
	OLine *l = out_new_line(o, kind);
	if (l) {
		free(l->s);
		l->s = strdup(s);
		if (!l->s)
			o->n--;
	}
	o->open = 0;
	if (follow)
		out_scroll_end(o);
	ui_damage(o->w);
}

static void parse_line(Dev *dv, int pane, int idx);

/* what a program printed: into lines (its colour codes left out, a lone \r starting its line again); each line
   that ends looked at for a place in a file */
static void out_feed(Dev *dv, int pane, const char *s, size_t n)
{
	Out *o = &dv->out[pane];
	int follow = out_at_end(o);
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == 0x1b) {   /* (ESC [ ... a letter; ESC ] ... BEL: colours, titles) */
			if (i + 1 < n && s[i + 1] == '[') {
				for (i += 2; i < n && !(s[i] >= 0x40 && s[i] <= 0x7e); i++)
					;
			} else if (i + 1 < n && s[i + 1] == ']') {
				for (i += 2; i < n && s[i] != 7 && !(s[i] == 0x1b && i + 1 < n && s[i + 1] == '\\'); i++)
					;
			}
			continue;
		}
		if (c == '\r') {
			if (i + 1 < n && s[i + 1] == '\n')
				continue;
			o->cr = 1;
			continue;
		}
		if (c == '\n') {
			if (!o->open)
				out_new_line(o, OL_PLAIN);
			o->open = 0, o->cr = 0;
			if (o->n)
				parse_line(dv, pane, o->n - 1);
			continue;
		}
		if ((c < 0x20 && c != '\t') || c == 0x7f)
			continue;
		size_t run = i + 1;   /* (the ordinary characters from here on: added in one go) */
		while (run < n && ((unsigned char)s[run] >= 0x20 || s[run] == '\t') && s[run] != 0x7f)
			run++;
		if (!o->open) {
			if (!out_new_line(o, OL_PLAIN)) {
				i = run - 1;
				continue;
			}
			o->open = 1;
		}
		OLine *l = &o->l[o->n - 1];
		size_t len = o->cr ? 0 : strlen(l->s), add = run - i;
		o->cr = 0;
		if (len + add > 4000)   /* (a line longer than this: the rest dropped) */
			add = len < 4000 ? 4000 - len : 0;
		char *ns = add ? realloc(l->s, len + add + 1) : NULL;
		if (ns) {
			memcpy(ns + len, s + i, add);
			ns[len + add] = 0;
			l->s = ns;
		} else if (!len)
			l->s[0] = 0;
		i = run - 1;
	}
	if (follow)
		out_scroll_end(o);
	ui_damage(o->w);
}

static RGB ol_colour(int kind)
{
	switch (kind) {
	case OL_CMD: return (RGB){96, 96, 96};
	case OL_ERROR: return (RGB){160, 0, 0};
	case OL_WARNING: return (RGB){128, 88, 0};
	case OL_GOOD: return (RGB){0, 128, 0};
	case OL_BAD: return (RGB){192, 0, 0};
	case OL_INPUT: return (RGB){0, 0, 160};
	default: return C_TEXT;
	}
}

static void draw_out(Widget *w, Surface *s)
{
	Out *o = w->data;
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	BFont *f = np_text_font() ? np_text_font() : ui_font(0);
	int lh = font_height(f), vis = out_vis(o);
	o->bar.owner = w, o->bar.vis = vis, o->bar.total = o->n, o->bar.line = 1;
	ui_bar_clamp(&o->bar);
	int iw = w->w - 4 - UI_SCROLL_W, focused = w->win->focus == w;
	draw_clip(s, w->x + 2, w->y + 2, iw, w->h - 4);
	for (int r = 0; r <= vis; r++) {
		int i = o->bar.first + r;
		if (i >= o->n)
			break;
		int y = w->y + 2 + r * lh;
		RGB c = ol_colour(o->l[i].kind);
		if (i == o->sel) {
			fill(pm, w->x + 2, y, iw, lh, focused ? C_SELECT : C_FACE);
			if (focused)
				c = C_SELTEXT;
		}
		/* (tabs as spaces to the next of every 8) */
		char buf[4200];
		size_t k = 0;
		for (const char *p = o->l[i].s; *p && k + 9 < sizeof buf; p++)
			if (*p == '\t')
				do
					buf[k++] = ' ';
				while (k % 8);
			else
				buf[k++] = *p;
		font_draw(f, s, w->x + 5, y + font_ascent(f), c, buf, (int)k);
	}
	draw_unclip(s);
	ui_scrollbar(pm, w->x + w->w - 2 - UI_SCROLL_W, w->y + 2, w->h - 4, o->bar.first, vis, o->n);
}

static void goto_diag(Dev *dv, int i);

static void out_copy(Out *o, int all)
{
	size_t len = 1;
	for (int i = all ? 0 : o->sel; i >= 0 && i < o->n && (all || i == o->sel); i++)
		len += strlen(o->l[i].s) + 1;
	char *t = malloc(len), *p = t;
	if (!t)
		return;
	*t = 0;
	for (int i = all ? 0 : o->sel; i >= 0 && i < o->n && (all || i == o->sel); i++)
		p += sprintf(p, "%s%s", o->l[i].s, all && i + 1 < o->n ? "\n" : "");
	ui_clip_copy_text(t);
	free(t);
}

static Out *menu_out;

static void out_menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (!menu_out)
		return;
	if (id == 1)
		out_copy(menu_out, 0);
	else if (id == 2)
		out_copy(menu_out, 1);
	else if (id == 3)
		out_clear(menu_out);
}

static int out_event(Widget *w, XEvent *e)
{
	Out *o = w->data;
	Dev *dv = dev_of(w->win);
	BFont *f = np_text_font() ? np_text_font() : ui_font(0);
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (b->button == Button4 || b->button == Button5) {
			o->bar.first += b->button == Button4 ? -3 : 3;
			ui_bar_clamp(&o->bar);
			ui_damage(w);
			return 1;
		}
		if (b->button == Button1 && b->x >= w->x + w->w - 2 - UI_SCROLL_W) {
			ui_bar_press(&o->bar, b->y - w->y - 2, w->h - 4);
			return 1;
		}
		int i = o->bar.first + (b->y - w->y - 2) / font_height(f);
		if (i >= o->n)
			i = -1;
		if (b->button == Button3) {
			if (i >= 0)
				o->sel = i;
			ui_damage(w);
			menu_out = o;
			UiMenuItem m[] = {
			    {.label = _("Copy"), .id = 1, .disabled = o->sel < 0},
			    {.label = _("Copy All"), .id = 2, .disabled = !o->n},
			    {.separator = 1},
			    {.label = _("Clear"), .id = 3, .disabled = !o->n || (dv && dv->pid > 0)},
			};
			ui_menu(w->win, m, 4, b->x_root, b->y_root, out_menu_chosen);
			return 1;
		}
		if (b->button != Button1)
			return 1;
		int dbl = i >= 0 && i == o->sel && b->time - o->last_click < 500;
		o->last_click = b->time;
		o->sel = i;
		ui_damage(w);
		if (dbl && dv && o->l[i].diag >= 0)
			goto_diag(dv, o->l[i].diag);
		return 1;
	}
	if (e->type == MotionNotify && o->bar.held) {
		ui_bar_motion(&o->bar, e->xmotion.y - w->y - 2);
		return 1;
	}
	if (e->type == ButtonRelease && o->bar.held) {
		ui_bar_release(&o->bar);
		return 1;
	}
	return 1;
}

static int out_key(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n;
	Out *o = w->data;
	Dev *dv = dev_of(w->win);
	if ((state & ControlMask) && (sym == XK_c || sym == XK_C)) {
		out_copy(o, 0);
		return 1;
	}
	if ((state & ControlMask) && (sym == XK_a || sym == XK_A)) {
		out_copy(o, 1);
		return 1;
	}
	if (sym == XK_Up || sym == XK_Down || sym == XK_Home || sym == XK_End || sym == XK_Prior || sym == XK_Next) {
		int v = out_vis(o);
		o->sel = sym == XK_Home ? 0 : sym == XK_End ? o->n - 1 : o->sel + (sym == XK_Up ? -1 : sym == XK_Down ? 1 : sym == XK_Prior ? -v : v);
		if (o->sel >= o->n)
			o->sel = o->n - 1;
		if (o->sel < 0)
			o->sel = o->n ? 0 : -1;
		if (o->sel >= 0 && o->sel < o->bar.first)
			o->bar.first = o->sel;
		else if (o->sel >= o->bar.first + v)
			o->bar.first = o->sel - v + 1;
		ui_damage(w);
		return 1;
	}
	if ((sym == XK_Return || sym == XK_KP_Enter) && dv && o->sel >= 0 && o->l[o->sel].diag >= 0) {
		goto_diag(dv, o->l[o->sel].diag);
		return 1;
	}
	return 0;
}

static void out_init(Dev *dv, Out *o, Widget *tabs, int page)
{
	o->w = ui_add(dv->uw, UI_CUSTOM, 0, 0, 10, 10, "");
	o->w->data = o;
	o->w->draw = draw_out;
	o->w->event = out_event;
	o->w->on_text = out_key;
	o->w->keep_ltr = 1;   /* (a compiler's or a program's output, as a terminal shows it) */
	o->sel = -1;
	o->bar.owner = o->w;
	ui_on_page(o->w, tabs, page);
}

/* ---------- the compiler's messages ---------- */

static int kind_of(const char *w, size_t n)
{
	static const struct { const char *w; int kind; } k[] = {
	    {"error", MARK_ERROR}, {"fatal error", MARK_ERROR}, {"erro", MARK_ERROR}, {"erro fatal", MARK_ERROR},
	    {"warning", MARK_WARNING}, {"aviso", MARK_WARNING}, {"note", MARK_NOTE}, {"nota", MARK_NOTE},
	    {"Error", MARK_ERROR}, {"Warning", MARK_WARNING}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (strlen(k[i].w) == n && !strncmp(k[i].w, w, n))
			return k[i].kind;
	return -1;
}

static int add_diag(Dev *dv, int pane, int out, const char *path, size_t pn, int line, int col, int kind, const char *msg)
{
	Diag *nd = realloc(dv->diags, sizeof *nd * (size_t)(dv->ndiags + 1));
	if (!nd)
		return -1;
	dv->diags = nd;
	char p[PATH_MAX], full[PATH_MAX];
	snprintf(p, sizeof p, "%.*s", (int)pn, path);
	if (p[0] != '/')
		snprintf(full, sizeof full, "%.2000s/%.2000s", dv->dir, p);
	else
		snprintf(full, sizeof full, "%s", p);
	char real[PATH_MAX];
	if (realpath(full, real))
		snprintf(full, sizeof full, "%s", real);
	Diag *d = &dv->diags[dv->ndiags];
	d->path = strdup(full);
	d->msg = strdup(msg ? msg : "");
	d->line = line > 0 ? line - 1 : 0, d->col = col, d->kind = kind, d->out = out, d->pane = pane;
	if (!d->path || !d->msg) {
		free(d->path);
		free(d->msg);
		return -1;
	}
	dv->nerr += kind == MARK_ERROR, dv->nwarn += kind == MARK_WARNING;
	return dv->ndiags++;
}

/* a line printed: a place in a file? GCC's and Clang's file:line:col: kind: message, a Makefile's file:line: ***,
   Python's File "x", line N (its error on a later line), the shell's file: line N: message, Rust's --> file:l:c */
static void parse_line(Dev *dv, int pane, int idx)
{
	OLine *ol = &dv->out[pane].l[idx];
	const char *s = ol->s;
	size_t n = strlen(s);
	int di = -1;
	/* Python's: File "path", line N */
	const char *py = strstr(s, "File \"");
	if (py && py - s <= 4) {
		const char *q = strchr(py + 6, '"');
		const char *ln = q ? strstr(q, ", line ") : NULL;
		if (ln) {
			di = add_diag(dv, pane, idx, py + 6, (size_t)(q - py - 6), atoi(ln + 7), 0, MARK_NOTE, _("Traceback"));
			dv->py_diag = di, dv->py_last = 1;
			if (di >= 0)
				ol->diag = di;
			return;
		}
	}
	if (dv->py_diag >= 0 && n && s[0] != ' ') {   /* (the traceback's end: its error, on the last place) */
		const char *c = strchr(s, ':');
		size_t wl = c ? (size_t)(c - s) : n;
		int ok = wl > 0;
		for (size_t k = 0; k < wl; k++)
			ok &= s[k] == '_' || s[k] == '.' || (s[k] >= 'A' && s[k] <= 'Z') || (s[k] >= 'a' && s[k] <= 'z') || (s[k] >= '0' && s[k] <= '9');
		if (ok && (strstr(s, "Error") || strstr(s, "Exception") || strstr(s, "Warning") || strstr(s, "Interrupt"))) {
			Diag *d = &dv->diags[dv->py_diag];
			int was = d->kind;
			d->kind = strstr(s, "Warning") && !strstr(s, "Error") ? MARK_WARNING : MARK_ERROR;
			dv->nerr += d->kind == MARK_ERROR && was != MARK_ERROR;
			dv->nwarn += d->kind == MARK_WARNING && was != MARK_WARNING;
			free(d->msg);
			d->msg = strdup(s);
			if (!d->msg)
				d->msg = strdup("");
			ol->kind = d->kind == MARK_ERROR ? OL_ERROR : OL_WARNING;
			ol->diag = dv->py_diag;
			if (d->out < dv->out[pane].n && dv->out[pane].l[d->out].diag == dv->py_diag)
				dv->out[pane].l[d->out].kind = ol->kind;
			dv->py_diag = -1;
			return;
		}
	}
	/* Rust's: error[E0425]: message, then  --> file:line:col */
	if (!strncmp(s, "error", 5) || !strncmp(s, "warning", 7)) {
		const char *c = strstr(s, ": ");
		if (c) {
			dv->rust_kind = s[0] == 'e' ? MARK_ERROR + 1 : MARK_WARNING + 1;
			snprintf(dv->rust_msg, sizeof dv->rust_msg, "%s", c + 2);
		}
	}
	const char *arrow = strstr(s, "--> ");
	if (arrow && dv->rust_kind) {
		const char *f = arrow + 4, *c1 = strchr(f, ':');
		if (c1 && c1[1] >= '0' && c1[1] <= '9') {
			const char *c2 = strchr(c1 + 1, ':');
			di = add_diag(dv, pane, idx, f, (size_t)(c1 - f), atoi(c1 + 1), c2 ? atoi(c2 + 1) : 0, dv->rust_kind - 1, dv->rust_msg);
			if (di >= 0)
				ol->diag = di, ol->kind = dv->rust_kind - 1 == MARK_ERROR ? OL_ERROR : OL_WARNING;
			dv->rust_kind = 0;
			return;
		}
	}
	/* the shell's: path: line N: message (pt_BR: linha) */
	const char *sl = strstr(s, ": line ");
	size_t skip = 7;
	if (!sl)
		sl = strstr(s, ": linha "), skip = 8;
	if (sl && sl > s && sl[skip] >= '0' && sl[skip] <= '9') {
		const char *m = strchr(sl + skip, ':');
		di = add_diag(dv, pane, idx, s, (size_t)(sl - s), atoi(sl + skip), 0, MARK_ERROR, m ? m + 2 - (m[1] != ' ') : "");
		if (di >= 0)
			ol->diag = di, ol->kind = OL_ERROR;
		return;
	}
	/* GCC's and the like: path:line[:col]: kind: message */
	for (size_t i = 1; i + 1 < n; i++) {
		if (s[i] != ':' || s[i + 1] < '0' || s[i + 1] > '9' || s[0] == ' ')
			continue;
		size_t j = i + 1;
		int line = 0, col = 0;
		while (j < n && s[j] >= '0' && s[j] <= '9')
			line = line * 10 + (s[j++] - '0');
		if (j >= n || s[j] != ':')
			continue;
		j++;
		if (j < n && s[j] >= '0' && s[j] <= '9') {
			while (j < n && s[j] >= '0' && s[j] <= '9')
				col = col * 10 + (s[j++] - '0');
			if (j < n && s[j] == ':')
				j++;
		}
		while (j < n && s[j] == ' ')
			j++;
		int kind = -1;
		const char *msg = s + j;
		if (!strncmp(s + j, "***", 3))   /* (make's) */
			kind = MARK_ERROR, msg = s + j + 3 + (s[j + 3] == ' ');
		else {
			const char *c = strchr(s + j, ':');
			if (c) {
				kind = kind_of(s + j, (size_t)(c - s - j));
				msg = c + 1 + (c[1] == ' ');
			}
			if (kind < 0 && col) {   /* (no kind said, a column given: Go's and others' errors) */
				const char *dot = memrchr(s, '.', i);
				if (dot && !memchr(dot, '/', (size_t)(s + i - dot)) && !strncmp(dot, ".go", 3))
					kind = MARK_ERROR, msg = s + j;
			}
		}
		if (kind < 0)
			break;
		di = add_diag(dv, pane, idx, s, i, line, col, kind, msg);
		if (di >= 0)
			ol->diag = di, ol->kind = kind == MARK_ERROR ? OL_ERROR : kind == MARK_WARNING ? OL_WARNING : OL_PLAIN;
		return;
	}
}

static void problems_fill(Dev *dv)
{
	char **rows = calloc((size_t)dv->ndiags + 1, sizeof *rows);
	const char **icons = calloc((size_t)dv->ndiags + 1, sizeof *icons);
	if (!rows || !icons) {
		free(rows);
		free(icons);
		return;
	}
	int n = 0;
	for (int i = 0; i < dv->ndiags; i++) {
		Diag *d = &dv->diags[i];
		const char *name = strrchr(d->path, '/');
		char buf[1200];
		snprintf(buf, sizeof buf, "%.200s\t%d\t%.900s", name ? name + 1 : d->path, d->line + 1, d->msg);
		rows[n] = strdup(buf);
		icons[n] = d->kind == MARK_ERROR ? "dialog-error" : d->kind == MARK_WARNING ? "dialog-warning" : "dialog-information";
		if (rows[n])
			n++;
	}
	ui_set_items(dv->problems, (const char *const *)rows, n);
	ui_set_item_icons(dv->problems, icons, n);
	dv->problems->value = -1;
	for (int i = 0; i < n; i++)
		free(rows[i]);
	free(rows);
	free(icons);
	/* the tab's name counts them */
	char label[64];
	int count = dv->nerr + dv->nwarn;
	if (count)
		snprintf(label, sizeof label, "%s (%d)", _("Problems"), count);
	else
		snprintf(label, sizeof label, "%s", _("Problems"));
	const char *labels[3] = {_("Compiler"), _("Run"), label};
	int v = dv->bottom->value;
	ui_set_items(dv->bottom, labels, 3);
	dv->bottom->value = v;
	ui_damage(dv->bottom);
}

/* each open document's marks: the problems in it */
static Dev *marks_dev;
static void mark_doc(Doc *d, void *arg)
{
	(void)arg;
	Dev *dv = marks_dev;
	free(d->marks);
	d->marks = NULL, d->nmarks = 0;
	if (!*d->path)
		return;
	for (int i = 0; i < dv->ndiags; i++)
		if (!strcmp(dv->diags[i].path, d->path)) {
			Mark *m = realloc(d->marks, sizeof *m * (size_t)(d->nmarks + 1));
			if (!m)
				break;
			d->marks = m;
			d->marks[d->nmarks++] = (Mark){dv->diags[i].line, dv->diags[i].col, dv->diags[i].kind};
		}
}

static void marks_update(Dev *dv)
{
	marks_dev = dv;
	np_each_doc(mark_doc, NULL);
	view_redraw(np_view(dv->uw));
}

static void diags_clear(Dev *dv)
{
	for (int i = 0; i < dv->ndiags; i++) {
		free(dv->diags[i].path);
		free(dv->diags[i].msg);
	}
	free(dv->diags);
	dv->diags = NULL, dv->ndiags = 0, dv->diag_at = -1, dv->nerr = dv->nwarn = 0;
	dv->py_diag = -1, dv->py_last = 0, dv->rust_kind = 0;
}

static void goto_diag(Dev *dv, int i)
{
	if (i < 0 || i >= dv->ndiags)
		return;
	Diag *d = &dv->diags[i];
	dv->diag_at = i;
	Out *o = &dv->out[d->pane];
	if (d->out >= o->n || o->l[d->out].diag != i) {   /* (its line moved: the oldest lines went) */
		d->out = o->n;
		for (int k = 0; k < o->n; k++)
			if (o->l[k].diag == i) {
				d->out = k;
				break;
			}
	}
	if (d->out < o->n) {
		o->sel = d->out;
		int v = out_vis(o);
		if (o->sel < o->bar.first || o->sel >= o->bar.first + v)
			o->bar.first = o->sel - v / 2 > 0 ? o->sel - v / 2 : 0;
		ui_damage(o->w);
	}
	dv->problems->value = i;
	ui_list_show(dv->problems, i);
	ui_damage(dv->problems);
	if (access(d->path, R_OK) == 0)
		np_goto(dv->uw, d->path, d->line, d->col);
	snprintf(dv->status, sizeof dv->status, "%s", d->msg);
	np_doc_changed(dv->uw);
}

static void problem_activated(Widget *w)
{
	Dev *dv = dev_of(w->win);
	if (dv && w->value >= 0)
		goto_diag(dv, w->value);
}

/* ---------- running ---------- */

static void finished(Dev *dv, int status);

static void reap(void *arg)
{
	Dev *dv = arg;
	if (dv->pid <= 0)
		return;
	int st;
	pid_t r = waitpid(dv->pid, &st, WNOHANG);
	if (r == 0) {
		ui_timer(40, reap, dv);
		return;
	}
	finished(dv, r < 0 ? -1 : st);
}

static void readable(void *arg)
{
	Dev *dv = arg;
	char buf[65536];
	for (int k = 0; k < 16; k++) {
		ssize_t r = read(dv->fd, buf, sizeof buf);
		if (r > 0) {
			out_feed(dv, dv->pane, buf, (size_t)r);
			continue;
		}
		if (r < 0 && (errno == EINTR))
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		/* (the end: nothing more will come, or the terminal it had is gone: EIO) */
		ui_unwatch(dv->fd);
		close(dv->fd);
		dv->fd = -1;
		reap(dv);
		return;
	}
}

static void hard_kill(void *arg)
{
	Dev *dv = arg;
	if (dv->pid > 0)
		kill(-dv->pid, SIGKILL);
}

static void stop(Dev *dv)
{
	if (dv->pid <= 0)
		return;
	dv->killed = 1;
	kill(-dv->pid, SIGTERM);
	if (dv->what == DEV_RUN && dv->fd >= 0)
		kill(-dv->pid, SIGHUP);
	ui_timer(1500, hard_kill, dv);
}

static void band_update(Dev *dv);

static void finished(Dev *dv, int status)
{
	ui_timer_cancel(hard_kill, dv);
	ui_timer_cancel(reap, dv);
	if (dv->fd >= 0) {   /* (it ended with its output still open: what's left read) */
		char buf[65536];
		ssize_t r;
		while ((r = read(dv->fd, buf, sizeof buf)) > 0)
			out_feed(dv, dv->pane, buf, (size_t)r);
		ui_unwatch(dv->fd);
		close(dv->fd);
		dv->fd = -1;
	}
	dv->pid = 0;
	Out *o = &dv->out[dv->pane];
	if (o->open && o->n) {
		o->open = 0;
		parse_line(dv, dv->pane, o->n - 1);
	}
	double t = since(&dv->t0);
	int code = status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	int sig = status >= 0 && WIFSIGNALED(status) ? WTERMSIG(status) : 0;
	char secs[32], line[400];
	i18n_number(secs, sizeof secs, t, 1);   /* (with the language's decimal separator: 0,4 s) */
	if (dv->what == DEV_RUN) {
		if (dv->killed)
			snprintf(line, sizeof line, _("The program was stopped (%s s)."), secs);
		else if (sig)
			snprintf(line, sizeof line, _("The program ended with signal %d (%s s)."), sig, secs);
		else
			snprintf(line, sizeof line, _("The program ended with exit code %d (%s s)."), code, secs);
		out_put(o, line, !dv->killed && code == 0 ? OL_GOOD : OL_BAD);
		snprintf(dv->status, sizeof dv->status, "%.299s", line);
		dv->input->disabled = 1;
		if (dv->uw->focus == dv->input)   /* (the box can't be typed in now: back to the text) */
			dv->uw->focus = view_widget(np_view(dv->uw));
	} else {
		char errs[64], warns[64];
		snprintf(errs, sizeof errs, P_("%d error", "%d errors", dv->nerr), dv->nerr);
		snprintf(warns, sizeof warns, P_("%d warning", "%d warnings", dv->nwarn), dv->nwarn);
		int ok = !dv->killed && code == 0;
		if (dv->killed)
			snprintf(line, sizeof line, _("Stopped (%s s)."), secs);
		else if (ok)
			snprintf(line, sizeof line, dv->what == DEV_BUILD ? _("Build finished: %s, %s (%s s).") :
			                                                    _("Compilation finished: %s, %s (%s s)."), errs, warns, secs);
		else
			snprintf(line, sizeof line, dv->what == DEV_BUILD ? _("Build failed: %s, %s (%s s).") :
			                                                    _("Compilation failed: %s, %s (%s s)."), errs, warns, secs);
		if (dv->ndiags && !dv->killed) {
			size_t l = strlen(line);
			snprintf(line + l, sizeof line - l, " %s", _("Double-click a line to go to it."));
		}
		out_put(o, line, ok ? OL_GOOD : OL_BAD);
		/* the status bar: what was built, and its size */
		struct stat st;
		if (ok && dv->what == DEV_BUILD && *dv->built && stat(dv->built, &st) == 0 && S_ISREG(st.st_mode)) {
			const char *b = strrchr(dv->built, '/');
			snprintf(dv->status, sizeof dv->status, _("Built: %s (%ld KB)"), b ? b + 1 : dv->built,
			         (long)((st.st_size + 1023) / 1024));
		} else
			snprintf(dv->status, sizeof dv->status, "%.299s", line);
		if (dv->nerr || dv->nwarn)   /* (the problems: in the margins, and listed) */
			dv->bottom->value = dv->bottom->value == 2 ? 2 : 0;
	}
	problems_fill(dv);
	marks_update(dv);
	band_update(dv);
	np_doc_changed(dv->uw);
	ui_redraw(dv->uw);
}

/* the command run: through the shell, in the file's folder. Compile and Build: its output on a pipe, nothing to
   read; Run: on a terminal of its own (programs talk to one as they would to a person: what they print comes as
   they print it, a prompt included), what's typed in the box below sent to it */
static void start(Dev *dv, int what, const char *cmd, const char *path)
{
	int pane = what == DEV_RUN;
	Out *o = &dv->out[pane];
	out_clear(o);
	diags_clear(dv);   /* (Problems: what the last command found) */
	problems_fill(dv);
	marks_update(dv);
	dir_of(path, dv->dir, sizeof dv->dir);
	char line[1200];
	snprintf(line, sizeof line, "$ %.1190s", cmd);
	out_put(o, line, OL_CMD);
	*dv->built = 0;
	if (what == DEV_BUILD) {   /* (what Build makes, by the default commands: the file's name without its extension) */
		char base[PATH_MAX];
		snprintf(base, sizeof base, "%s", path);
		char *dot = strrchr(base, '.'), *sl = strrchr(base, '/');
		if (dot && (!sl || dot > sl))
			*dot = 0;
		snprintf(dv->built, sizeof dv->built, "%s", base);
	}
	int fds[2] = {-1, -1}, master = -1;
	char slave_name[128] = "";
	if (what == DEV_RUN) {
		master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
		if (master < 0 || grantpt(master) || unlockpt(master) || ptsname_r(master, slave_name, sizeof slave_name)) {
			if (master >= 0)
				close(master);
			out_put(o, strerror(errno), OL_BAD);
			return;
		}
	} else if (pipe2(fds, O_CLOEXEC)) {
		out_put(o, strerror(errno), OL_BAD);
		return;
	}
	pid_t pid = fork();
	if (pid < 0) {
		out_put(o, strerror(errno), OL_BAD);
		if (master >= 0)
			close(master);
		if (fds[0] >= 0)
			close(fds[0]), close(fds[1]);
		return;
	}
	if (pid == 0) {
		setsid();
		signal(SIGPIPE, SIG_DFL);
		if (what == DEV_RUN) {
			int sl = open(slave_name, O_RDWR);
			if (sl < 0)
				_exit(127);
			ioctl(sl, TIOCSCTTY, 0);
			struct termios t;
			if (tcgetattr(sl, &t) == 0) {   /* (what's typed is shown by us; lines go out as they are) */
				t.c_lflag &= ~(tcflag_t)(ECHO | ECHOE | ECHOK | ECHONL);
				t.c_oflag &= ~(tcflag_t)OPOST;
				tcsetattr(sl, TCSANOW, &t);
			}
			struct winsize ws = {.ws_row = 24, .ws_col = 100};
			ioctl(sl, TIOCSWINSZ, &ws);
			dup2(sl, 0), dup2(sl, 1), dup2(sl, 2);
			if (sl > 2)
				close(sl);
			setenv("TERM", "dumb", 1);
		} else {
			int nul = open("/dev/null", O_RDONLY);
			if (nul >= 0)
				dup2(nul, 0);
			dup2(fds[1], 1), dup2(fds[1], 2);
		}
		setenv("PYTHONUNBUFFERED", "1", 1);
		if (chdir(dv->dir) != 0)
			_exit(126);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (what == DEV_RUN)
		dv->fd = master;
	else {
		close(fds[1]);
		dv->fd = fds[0];
	}
	fcntl(dv->fd, F_SETFL, fcntl(dv->fd, F_GETFL) | O_NONBLOCK);
	dv->pid = pid, dv->what = what, dv->pane = pane, dv->killed = 0;
	clock_gettime(CLOCK_MONOTONIC, &dv->t0);
	if (ui_watch(dv->fd, readable, dv) < 0) {   /* (no room to watch it: read when it ends) */
		ui_timer(40, reap, dv);
	}
	snprintf(dv->status, sizeof dv->status, "%s", what == DEV_RUN ? _("Running...") : what == DEV_BUILD ? _("Building...") : _("Compiling..."));
	if (!dc.pane) {
		dc.pane = 1;
		save_settings();
		np_relayout(dv->uw);
	}
	dv->bottom->value = pane;
	if (what == DEV_RUN) {
		dv->input->disabled = 0;
		ui_set_text(dv->input, "");
		dv->uw->focus = dv->input;
	}
	band_update(dv);
	np_doc_changed(dv->uw);
	ui_redraw(dv->uw);
}

static void input_sent(Widget *w)
{
	Dev *dv = dev_of(w->win);
	if (!dv || dv->pid <= 0 || dv->what != DEV_RUN || dv->fd < 0)
		return;
	char buf[600];
	int n = snprintf(buf, sizeof buf, "%s\n", w->text);
	if (n > (int)sizeof buf - 1)
		n = (int)sizeof buf - 1;
	Out *o = &dv->out[1];
	/* (what was typed shown where it went: after a prompt left open, on its line) */
	if (o->open && o->n) {
		OLine *l = &o->l[o->n - 1];
		size_t a = strlen(l->s), b = strlen(w->text);
		char *ns = realloc(l->s, a + b + 1);
		if (ns) {
			memcpy(ns + a, w->text, b + 1);
			l->s = ns;
		}
		o->open = 0;
		ui_damage(o->w);
	} else
		out_put(o, w->text, OL_INPUT);
	for (ssize_t done = 0; done < n;) {
		ssize_t r = write(dv->fd, buf + done, (size_t)(n - done));
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		done += r;
	}
	ui_set_text(w, "");
	ui_damage(w);
}

/* Compile, Build, Run: the document saved first (when that's the setting), then its command */
typedef struct { Dev *dv; int what; } Pending;
static Pending pending;

static void saved_now(int ok, void *arg)
{
	(void)arg;
	Dev *dv = pending.dv;
	pending.dv = NULL;
	if (!ok || !dv)
		return;
	Doc *d = np_doc(dv->uw);
	if (!d || !*d->path)
		return;
	char cmd[4096];
	expand(doc_cmd(d, pending.what), d->path, cmd, sizeof cmd);
	start(dv, pending.what, cmd, d->path);
}

static void go(Dev *dv, int what)
{
	Doc *d = np_doc(dv->uw);
	if (!dev_can(dv, what))
		return;
	if (!*d->path && !dc.save_first) {
		ui_message(_("Notepad"), _("Save the file first: its commands run in its folder."));
		return;
	}
	pending.dv = dv, pending.what = what;
	if (dc.save_first || !*d->path)
		np_save_then(dv->uw, saved_now, NULL);
	else
		saved_now(1, NULL);
}

/* ---------- the toolbar ---------- */

static const char *const btn_icons[NB] = {"document-new", "document-open", "document-save", "applications-development",
                                          "system-run", "media-playback-start"};

static const char *btn_label(Dev *dv, int i)
{
	switch (i) {
	case B_COMPILE: return _("Compile");
	case B_BUILD: return _("Build");
	case B_RUN: return dv->pid > 0 ? _("Stop") : _("Run");
	default: return NULL;
	}
}

static int btn_enabled(Dev *dv, int i)
{
	if (i == B_COMPILE)
		return dev_can(dv, DEV_COMPILE);
	if (i == B_BUILD)
		return dev_can(dv, DEV_BUILD);
	if (i == B_RUN)
		return dv->pid > 0 || dev_can(dv, DEV_RUN);
	return 1;
}

static void band_layout(Dev *dv)
{
	BFont *f = ui_font(0);
	int x = dv->band->x + 4;
	for (int i = 0; i < NB; i++) {
		if (i == B_COMPILE)
			x += 8;   /* (a groove between the groups) */
		const char *l = btn_label(dv, i);
		int w = l ? 6 + 16 + 5 + font_width(f, i == B_RUN ? (font_width(f, _("Stop"), -1) > font_width(f, _("Run"), -1) ? _("Stop") : _("Run")) : l, -1) + 7 : 28;
		dv->bx[i] = x, dv->bw[i] = w;
		x += w + 1;
	}
	x += 10;
	Widget *c[3] = {dv->lang_c, dv->enc_c, dv->eol_c};
	const char *labels[3] = {_("Language:"), _("Encoding:"), _("Line endings:")};
	static const int cw[3] = {110, 150, 124};
	int cy = dv->band->y + (BAND_H - 1 - 21) / 2;
	for (int i = 0; i < 3; i++) {
		dv->label_x[i] = x;
		x += font_width(f, labels[i], -1) + 5;
		c[i]->x = x, c[i]->y = cy, c[i]->w = cw[i], c[i]->h = 21;
		c[i]->hidden = !dv->on || x + cw[i] > dv->band->x + dv->band->w - 4;
		x += cw[i] + 10;
	}
}

static void draw_band(Widget *w, Surface *s)
{
	Dev *dv = w->data;
	band_draw(s, w->x, w->y, w->w, w->h);
	BFont *f = ui_font(0);
	int by = w->y + (BAND_H - 1 - BAND_BTN_H) / 2;
	for (int i = 0; i < NB; i++) {
		int x = dv->bx[i], bw = dv->bw[i], on = btn_enabled(dv, i);
		if (i == B_COMPILE)
			band_sep(s->pm, x - 6, by + 4, BAND_BTN_H - 8);
		if (on && (dv->hover == i || dv->pressed == i))
			band_button(s, x, by, bw, BAND_BTN_H, dv->pressed == i && dv->hover == i);
		const char *icon = i == B_RUN && dv->pid > 0 ? "process-stop" : btn_icons[i];
		Picture p = icons_lookup(icon, 16);
		int ix = btn_label(dv, i) ? x + 6 : x + (bw - 16) / 2, iy = by + (BAND_BTN_H - 16) / 2;
		if (p)
			icons_draw(s, p, ix, iy, 16);
		if (!on)   /* (greyed: every other pixel of it the band's) */
			for (int yy = 0; yy < 16; yy++)
				for (int xx = (yy & 1); xx < 16; xx += 2)
					fill(s->pm, ix + xx, iy + yy, 1, 1, (RGB){216, 214, 208});
		const char *l = btn_label(dv, i);
		if (l)
			font_draw(f, s, x + 6 + 16 + 5, by + (BAND_BTN_H - font_height(f)) / 2 + font_ascent(f),
			          on ? C_TEXT : band_text_off(), l, -1);
	}
	const char *labels[3] = {_("Language:"), _("Encoding:"), _("Line endings:")};
	Widget *c[3] = {dv->lang_c, dv->enc_c, dv->eol_c};
	for (int i = 0; i < 3; i++)
		if (!c[i]->hidden)
			font_draw(f, s, dv->label_x[i], w->y + (BAND_H - 1 - font_height(f)) / 2 + font_ascent(f), C_TEXT, labels[i], -1);
}

static int band_btn_at(Dev *dv, int x, int y)
{
	int by = dv->band->y + (BAND_H - 1 - BAND_BTN_H) / 2;
	if (y < by || y >= by + BAND_BTN_H)
		return -1;
	for (int i = 0; i < NB; i++)
		if (x >= dv->bx[i] && x < dv->bx[i] + dv->bw[i])
			return i;
	return -1;
}

static int band_event(Widget *w, XEvent *e)
{
	Dev *dv = w->data;
	if (e->type == MotionNotify) {
		int h = band_btn_at(dv, e->xmotion.x, e->xmotion.y);
		if (h != dv->hover) {
			dv->hover = h;
			ui_damage(w);
		}
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int h = band_btn_at(dv, e->xbutton.x, e->xbutton.y);
		dv->pressed = h >= 0 && btn_enabled(dv, h) ? h : -1;
		dv->hover = h;
		ui_damage(w);
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int h = band_btn_at(dv, e->xbutton.x, e->xbutton.y), p = dv->pressed;
		dv->pressed = -1;
		ui_damage(w);
		if (h != p || h < 0)
			return 1;
		switch (h) {
		case B_NEW: np_command(dv->uw, NPC_NEW); break;
		case B_OPEN: np_command(dv->uw, NPC_OPEN); break;
		case B_SAVE: np_command(dv->uw, NPC_SAVE); break;
		case B_COMPILE: dev_command(dv, DEV_COMPILE); break;
		case B_BUILD: dev_command(dv, DEV_BUILD); break;
		case B_RUN: dev_command(dv, dv->pid > 0 ? DEV_STOP : DEV_RUN); break;
		}
		return 1;
	}
	return 1;
}

/* the toolbar's boxes and the tool beside the bottom tabs, as the document is */
static void band_update(Dev *dv)
{
	Doc *d = np_doc(dv->uw);
	if (!d)
		return;
	dv->lang_c->value = d->lang;
	dv->enc_c->value = d->enc;
	dv->eol_c->value = d->eol;
	/* (the tool the document's Build, else Compile, else Run uses) */
	char prog[256] = "", path[PATH_MAX];
	for (int w = DEV_BUILD;; w = w == DEV_BUILD ? DEV_COMPILE : DEV_RUN) {
		cmd_prog(doc_cmd(d, w), prog, sizeof prog);
		if (*prog || w == DEV_RUN)
			break;
	}
	dv->tool_missing = 0;
	if (!*prog)
		*dv->tool = 0;
	else if (on_path(prog, path, sizeof path)) {
		const char *v = dev_tool_version(prog);
		snprintf(dv->tool, sizeof dv->tool, "%.60s%s%.40s \xc2\xb7 %.180s", prog, *v ? " " : "", v, path);
	} else {
		snprintf(dv->tool, sizeof dv->tool, _("%s isn't installed: install it to build %s files"), prog, lang_name(d->lang));
		dv->tool_missing = 1;
	}
	band_layout(dv);
	ui_damage(dv->band);
	ui_damage(dv->tool_w);
}

static void draw_tool(Widget *w, Surface *s)
{
	Dev *dv = w->data;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	BFont *f = ui_font(0);
	int tw = font_width(f, dv->tool, -1);
	int x = w->x + w->w - tw - 4;
	if (x < w->x)
		x = w->x;
	draw_clip(s, w->x, w->y, w->w, w->h);
	font_draw(f, s, x, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), dv->tool_missing ? (RGB){160, 0, 0} : C_GRAYTEXT,
	          dv->tool, -1);
	draw_unclip(s);
}

static void lang_chosen(Widget *w)
{
	Dev *dv = dev_of(w->win);
	Doc *d = dv ? np_doc(dv->uw) : NULL;
	if (!d || w->value < 0)
		return;
	d->lang = w->value;
	d->lang_chosen = 1;
	view_recolor(np_view(dv->uw));
	dv->sym_doc = NULL;
	dev_doc_shown(dv);
	np_doc_changed(dv->uw);
}

static void enc_chosen(Widget *w)
{
	Dev *dv = dev_of(w->win);
	Doc *d = dv ? np_doc(dv->uw) : NULL;
	if (!d || w->value < 0 || w->value == d->enc)
		return;
	d->enc = w->value;
	text_dirty(d->text);
	np_doc_changed(dv->uw);
}

static void eol_chosen(Widget *w)
{
	Dev *dv = dev_of(w->win);
	Doc *d = dv ? np_doc(dv->uw) : NULL;
	if (!d || w->value < 0 || w->value == d->eol)
		return;
	d->eol = w->value;
	text_dirty(d->text);
	np_doc_changed(dv->uw);
}

/* ---------- trees: Files and Symbols ---------- */

static void tree_clear(Tree *t)
{
	for (int i = 0; i < t->n; i++) {
		free(t->rows[i].name);
		free(t->rows[i].path);
	}
	t->n = 0, t->sel = -1, t->hover = -1;
}

static int tree_insert(Tree *t, int at, const char *name, const char *path, int level, int dir, int line, int kind)
{
	if (t->n == t->cap) {
		int c = t->cap ? t->cap * 2 : 128;
		TRow *r = realloc(t->rows, sizeof *r * (size_t)c);
		if (!r)
			return -1;
		t->rows = r, t->cap = c;
	}
	memmove(t->rows + at + 1, t->rows + at, sizeof *t->rows * (size_t)(t->n - at));
	TRow *r = &t->rows[at];
	r->name = strdup(name);
	r->path = path ? strdup(path) : NULL;
	r->level = (short)level, r->dir = (char)dir, r->open = 0, r->line = line, r->kind = (char)kind;
	if (!r->name || (path && !r->path)) {
		free(r->name);
		free(r->path);
		memmove(t->rows + at, t->rows + at + 1, sizeof *t->rows * (size_t)(t->n - at));
		return -1;
	}
	t->n++;
	if (t->sel >= at)
		t->sel++;
	return at;
}

typedef struct { char *name; int dir; } Ent;

static int ent_cmp(const void *a, const void *b)
{
	const Ent *x = a, *y = b;
	if (x->dir != y->dir)
		return y->dir - x->dir;
	return strcoll(x->name, y->name);
}

/* a folder's files and folders (its hidden ones not), folders first, as rows after `at` one level in */
static void tree_expand(Tree *t, int at, const char *dir, int level)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	Ent *e = NULL;
	int n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(d)) && n < 5000) {
		if (de->d_name[0] == '.')
			continue;
		char p[PATH_MAX];
		snprintf(p, sizeof p, "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name);
		struct stat st;
		int isdir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
		if (n == cap) {
			cap = cap ? cap * 2 : 64;
			Ent *ne = realloc(e, sizeof *e * (size_t)cap);
			if (!ne)
				break;
			e = ne;
		}
		e[n].name = strdup(de->d_name);
		e[n].dir = isdir;
		if (e[n].name)
			n++;
	}
	closedir(d);
	if (n)   /* (none: no list at all) */
		qsort(e, (size_t)n, sizeof *e, ent_cmp);
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX];
		snprintf(p, sizeof p, "%s/%s", strcmp(dir, "/") ? dir : "", e[i].name);
		tree_insert(t, at + 1 + i, e[i].name, p, level, e[i].dir, 0, 0);
		free(e[i].name);
	}
	free(e);
}

static void tree_collapse(Tree *t, int at)
{
	int end = at + 1;
	while (end < t->n && t->rows[end].level > t->rows[at].level)
		end++;
	for (int i = at + 1; i < end; i++) {
		free(t->rows[i].name);
		free(t->rows[i].path);
	}
	memmove(t->rows + at + 1, t->rows + end, sizeof *t->rows * (size_t)(t->n - end));
	t->n -= end - at - 1;
	if (t->sel > at && t->sel < end)
		t->sel = at;
	else if (t->sel >= end)
		t->sel -= end - at - 1;
	t->rows[at].open = 0;
}

static void tree_toggle(Tree *t, int i)
{
	if (i < 0 || i >= t->n || !t->rows[i].dir)
		return;
	if (t->rows[i].open)
		tree_collapse(t, i);
	else {
		tree_expand(t, i, t->rows[i].path, t->rows[i].level + 1);
		t->rows[i].open = 1;
	}
	ui_damage(t->w);
}

static int tree_vis(Tree *t)
{
	int v = (t->w->h - 4) / row_h();
	return v > 1 ? v : 1;
}

static void tree_show(Tree *t, int i)
{
	int v = tree_vis(t);
	if (i < t->bar.first)
		t->bar.first = i;
	else if (i >= t->bar.first + v)
		t->bar.first = i - v + 1;
}

/* the folder shown: its rows again, the folders that were open opened again */
static void files_fill(Dev *dv)
{
	Tree *t = &dv->tree;
	char **open = NULL;
	int nopen = 0;
	char *sel = t->sel >= 0 && t->sel < t->n ? strdup(t->rows[t->sel].path) : NULL;
	for (int i = 0; i < t->n; i++)
		if (t->rows[i].open) {
			char **o = realloc(open, sizeof *o * (size_t)(nopen + 1));
			if (!o)
				break;
			open = o;
			open[nopen] = strdup(t->rows[i].path);
			if (open[nopen])
				nopen++;
		}
	tree_clear(t);
	if (*dv->root)
		tree_expand(t, -1, dv->root, 0);
	for (int i = 0; i < t->n; i++) {
		for (int k = 0; t->rows[i].dir && !t->rows[i].open && k < nopen; k++)
			if (!strcmp(open[k], t->rows[i].path)) {
				tree_expand(t, i, t->rows[i].path, t->rows[i].level + 1);
				t->rows[i].open = 1;
			}
		if (sel && !strcmp(sel, t->rows[i].path))
			t->sel = i;
	}
	for (int k = 0; k < nopen; k++)
		free(open[k]);
	free(open);
	free(sel);
	ui_damage(t->w);
	ui_damage(dv->head);
}

/* a file shown in Files: its folders opened down to it, it chosen (the folder read again when it isn't there: made
   since it was read) */
static int files_find(Dev *dv, const char *path)
{
	Tree *t = &dv->tree;
	for (int i = 0; i < t->n; i++) {
		size_t l = strlen(t->rows[i].path);
		if (!strcmp(t->rows[i].path, path)) {
			t->sel = i;
			tree_show(t, i);
			ui_damage(t->w);
			return 1;
		}
		if (t->rows[i].dir && !strncmp(path, t->rows[i].path, l) && path[l] == '/' && !t->rows[i].open) {
			tree_expand(t, i, t->rows[i].path, t->rows[i].level + 1);
			t->rows[i].open = 1;
		}
	}
	return 0;
}

static void files_reveal(Dev *dv, const char *path)
{
	size_t rl = strlen(dv->root);
	if (strncmp(path, dv->root, rl) || (path[rl] != '/' && strcmp(dv->root, "/")))
		return;
	if (!files_find(dv, path) && access(path, F_OK) == 0) {
		files_fill(dv);
		files_find(dv, path);
	}
}

static const char *file_icon(const char *name, int dir, int open, const char *path)
{
	if (dir)
		return open ? "folder-open" : "folder";
	switch (lang_detect(name, NULL)) {
	case LANG_C: return strstr(name, ".h") == name + strlen(name) - 2 ? "text-x-chdr" : "text-x-csrc";
	case LANG_CPP: return strchr(name, 'h') && strrchr(name, '.') && strchr(strrchr(name, '.'), 'h') ? "text-x-c++hdr" : "text-x-c++src";
	case LANG_PYTHON: return "text-x-python";
	case LANG_SHELL: return "application-x-shellscript";
	case LANG_MAKE: return "text-x-makefile";
	case LANG_MARKDOWN: return "text-x-readme";
	case LANG_HTML: return "text-html";
	case LANG_RUST: return "text-x-rust";
	case LANG_GO: return "text-x-source";
	}
	const char *dot = strrchr(name, '.');
	if (dot && (!strcasecmp(dot, ".png") || !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".gif") ||
	            !strcasecmp(dot, ".svg") || !strcasecmp(dot, ".webp")))
		return "image-x-generic";
	if (dot && (!strcmp(dot, ".o") || !strcmp(dot, ".a") || !strcmp(dot, ".so")))
		return "application-x-object";
	if (dot && !strcmp(dot, ".json"))
		return "application-json";
	if (dot && !strcmp(dot, ".css"))
		return "text-css";
	struct stat st;
	if (path && stat(path, &st) == 0 && (st.st_mode & S_IXUSR))
		return "application-x-executable";
	return "text-x-generic";
}

/* Symbols' pictures: Windows 2000's class view's, a coloured block each */
static void sym_glyph(Pixmap pm, int x, int y, int kind)
{
	RGB c = kind == SYM_FUNCTION ? (RGB){128, 0, 128} : kind == SYM_TYPE ? (RGB){0, 112, 160} :
	        kind == SYM_MACRO ? (RGB){96, 96, 96} : kind == SYM_TARGET ? (RGB){0, 128, 0} : (RGB){10, 36, 106};
	RGB hi = {(unsigned char)(c.r + (255 - c.r) / 2), (unsigned char)(c.g + (255 - c.g) / 2), (unsigned char)(c.b + (255 - c.b) / 2)};
	switch (kind) {
	case SYM_FUNCTION:   /* (a cube) */
		fill(pm, x + 3, y + 5, 9, 9, c);
		fill(pm, x + 5, y + 3, 9, 2, hi);
		fill(pm, x + 12, y + 3, 2, 9, hi);
		fill(pm, x + 4, y + 6, 3, 3, hi);
		break;
	case SYM_TYPE:   /* (three bars: its fields) */
		for (int i = 0; i < 3; i++)
			fill(pm, x + 2, y + 3 + i * 4, 12, 3, i ? hi : c);
		fill(pm, x + 2, y + 3, 12, 11, (RGB){0, 0, 0}), fill(pm, x + 3, y + 4, 10, 9, hi), fill(pm, x + 3, y + 4, 10, 3, c);
		break;
	case SYM_MACRO:   /* # */
		fill(pm, x + 5, y + 2, 2, 12, c), fill(pm, x + 9, y + 2, 2, 12, c);
		fill(pm, x + 2, y + 5, 12, 2, c), fill(pm, x + 2, y + 9, 12, 2, c);
		break;
	case SYM_TARGET:   /* (an arrow head) */
		for (int i = 0; i < 6; i++)
			fill(pm, x + 5 + i, y + 2 + i, 1, 12 - 2 * i, c);
		break;
	default:   /* (a page's heading: lines, the first bold) */
		fill(pm, x + 2, y + 3, 12, 3, c);
		fill(pm, x + 2, y + 8, 10, 1, hi), fill(pm, x + 2, y + 11, 11, 1, hi);
	}
}

static void draw_tree(Widget *w, Surface *s)
{
	Tree *t = w->data;
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	int rh = row_h(), vis = tree_vis(t);
	t->bar.owner = w, t->bar.vis = vis, t->bar.total = t->n, t->bar.line = 1;
	ui_bar_clamp(&t->bar);
	int bar = t->n > vis, iw = w->w - 4 - (bar ? UI_SCROLL_W : 0), focused = w->win->focus == w;
	draw_clip(s, w->x + 2, w->y + 2, iw, w->h - 4);
	BFont *f0 = ui_font(0), *f1 = ui_font(1);
	for (int r = 0; r <= vis; r++) {
		int i = t->bar.first + r;
		if (i >= t->n)
			break;
		TRow *row = &t->rows[i];
		int y = w->y + 2 + r * rh, x = w->x + 4 + row->level * 14;
		int bold = t->files && !row->dir && np_is_open(row->path);
		BFont *f = bold ? f1 : f0;
		if (t->files) {
			if (row->dir)
				nav_arrow(pm, x, y + rh / 2, row->open, C_GRAYTEXT);
			x += 12;
			Picture p = icons_lookup(file_icon(row->name, row->dir, row->open, row->path), 16);
			if (p)
				icons_draw(s, p, x, y + (rh - 16) / 2, 16);
		} else
			sym_glyph(pm, x, y + (rh - 16) / 2, row->kind);
		x += 19;
		int tw = font_width(f, row->name, -1) + 4;
		if (i == t->sel)
			fill(pm, x - 2, y + 1, tw, rh - 2, focused ? C_SELECT : C_FACE);
		else if (i == t->hover)
			nav_hover(pm, x - 2, y + 1, tw, rh - 2);
		font_draw(f, s, x, y + (rh - font_height(f)) / 2 + font_ascent(f), i == t->sel && focused ? C_SELTEXT : C_TEXT,
		          row->name, -1);
		if (i == t->sel && focused)
			ui_focus_rect(pm, x - 2, y + 1, tw, rh - 2);
	}
	draw_unclip(s);
	if (bar)
		ui_scrollbar(pm, w->x + w->w - 2 - UI_SCROLL_W, w->y + 2, w->h - 4, t->bar.first, vis, t->n);
}

static void files_menu(Dev *dv, int x_root, int y_root);

static void tree_activate(Dev *dv, Tree *t, int i)
{
	if (i < 0 || i >= t->n)
		return;
	TRow *r = &t->rows[i];
	if (!t->files) {
		View *v = np_view(dv->uw);
		view_goto_line(v, r->line);
		dv->uw->focus = view_widget(v);
		ui_redraw(dv->uw);
	} else if (r->dir)
		tree_toggle(t, i);
	else
		np_open(dv->uw, r->path);
}

static int tree_event(Widget *w, XEvent *e)
{
	Tree *t = w->data;
	Dev *dv = dev_of(w->win);
	int rh = row_h();
	if (!dv)
		return 1;
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (b->button == Button4 || b->button == Button5) {
			t->bar.first += b->button == Button4 ? -3 : 3;
			ui_bar_clamp(&t->bar);
			ui_damage(w);
			return 1;
		}
		if (b->button == Button1 && t->n > tree_vis(t) && b->x >= w->x + w->w - 2 - UI_SCROLL_W) {
			ui_bar_press(&t->bar, b->y - w->y - 2, w->h - 4);
			return 1;
		}
		int i = t->bar.first + (b->y - w->y - 2) / rh;
		if (i >= t->n || b->y < w->y + 2)
			i = -1;
		if (b->button == Button3) {
			t->sel = i;
			ui_damage(w);
			if (t->files)
				files_menu(dv, b->x_root, b->y_root);
			return 1;
		}
		if (b->button != Button1)
			return 1;
		if (i < 0) {
			t->sel = -1;
			ui_damage(w);
			return 1;
		}
		int ax = w->x + 4 + t->rows[i].level * 14;
		if (t->files && t->rows[i].dir && b->x >= ax - 2 && b->x < ax + 12) {   /* (its arrow) */
			t->sel = i;
			tree_toggle(t, i);
			return 1;
		}
		int dbl = i == t->last_row && b->time - t->last_click < 500;
		t->last_click = b->time, t->last_row = i;
		t->sel = i;
		ui_damage(w);
		if (dbl || !t->files)   /* (Symbols: one click goes there, as Geany's) */
			tree_activate(dv, t, i);
		return 1;
	}
	if (e->type == MotionNotify) {
		if (t->bar.held) {
			ui_bar_motion(&t->bar, e->xmotion.y - w->y - 2);
			return 1;
		}
		int i = t->bar.first + (e->xmotion.y - w->y - 2) / rh;
		if (i >= t->n)
			i = -1;
		if (i != t->hover) {
			t->hover = i;
			ui_damage(w);
		}
		return 1;
	}
	if (e->type == ButtonRelease && t->bar.held) {
		ui_bar_release(&t->bar);
		return 1;
	}
	return 1;
}

static int tree_key(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n, (void)state;
	Tree *t = w->data;
	Dev *dv = dev_of(w->win);
	if (!t->n || !dv)
		return 0;
	int s = t->sel;
	switch (sym) {
	case XK_Up: s = s > 0 ? s - 1 : 0; break;
	case XK_Down: s = s < t->n - 1 ? s + 1 : t->n - 1; break;
	case XK_Home: s = 0; break;
	case XK_End: s = t->n - 1; break;
	case XK_Right:
		if (s >= 0 && t->files && t->rows[s].dir && !t->rows[s].open)
			tree_toggle(t, s);
		break;
	case XK_Left:
		if (s >= 0 && t->files && t->rows[s].dir && t->rows[s].open)
			tree_toggle(t, s);
		else
			for (int k = s - 1; s >= 0 && k >= 0; k--)
				if (t->rows[k].level < t->rows[s].level) {
					s = k;
					break;
				}
		break;
	case XK_Return: case XK_KP_Enter: tree_activate(dv, t, s); return 1;
	case XK_F2:
		if (t->files) {
			dev_files_op(dv, 3);
			return 1;
		}
		return 0;
	case XK_Delete:
		if (t->files) {
			dev_files_op(dv, 4);
			return 1;
		}
		return 0;
	default: return 0;
	}
	t->sel = s < 0 ? 0 : s;
	tree_show(t, t->sel);
	ui_damage(w);
	return 1;
}

static void tree_init(Dev *dv, Tree *t, int files)
{
	t->w = ui_add(dv->uw, UI_CUSTOM, 0, 0, 10, 10, "");
	t->w->data = t;
	t->w->draw = draw_tree;
	t->w->event = tree_event;
	t->w->on_text = tree_key;
	t->files = files, t->sel = -1, t->hover = -1, t->last_row = -1;
	t->bar.owner = t->w;
}

/* Files' strip: the folder, and Up and Refresh */
static int head_btn(Dev *dv, int x)
{
	Widget *w = dv->head;
	if (x >= w->x + w->w - 24 && x < w->x + w->w - 2)
		return 2;
	if (x >= w->x + w->w - 46 && x < w->x + w->w - 24)
		return 1;
	return 0;
}

static int head_hover, head_down;

static void draw_head(Widget *w, Surface *s)
{
	Dev *dv = w->data;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	char t[PATH_MAX];
	tilde(*dv->root ? dv->root : "", t, sizeof t);
	BFont *f = ui_font(0);
	draw_clip(s, w->x, w->y, w->w - 48, w->h);
	font_draw_fit(f, s, w->x + 3, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), w->w - 54, C_TEXT, t);
	draw_unclip(s);
	for (int b = 1; b <= 2; b++) {
		int bx = w->x + w->w - (b == 1 ? 46 : 24), by = w->y + 1;
		if (head_hover == b && dev_of(w->win) == dv)
			bevel(s->pm, bx, by, 22, w->h - 2, head_down == b ? BEVEL_THIN_IN : BEVEL_THIN_OUT);
		Picture p = icons_lookup(b == 1 ? "go-up" : "view-refresh", 16);
		if (p)
			icons_draw(s, p, bx + 3, by + (w->h - 2 - 16) / 2, 16);
	}
}

static int head_event(Widget *w, XEvent *e)
{
	Dev *dv = w->data;
	if (e->type == MotionNotify) {
		int b = head_btn(dv, e->xmotion.x);
		if (b != head_hover) {
			head_hover = b;
			ui_damage(w);
		}
	} else if (e->type == ButtonPress && e->xbutton.button == Button1) {
		head_down = head_btn(dv, e->xbutton.x);
		ui_damage(w);
	} else if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int b = head_btn(dv, e->xbutton.x), was = head_down;
		head_down = 0;
		ui_damage(w);
		if (b == was && b == 1 && strcmp(dv->root, "/")) {   /* Up: the folder above, this one opened in it */
			char up[PATH_MAX], old[PATH_MAX];
			snprintf(old, sizeof old, "%s", dv->root);
			dir_of(dv->root, up, sizeof up);
			snprintf(dv->root, sizeof dv->root, "%s", up);
			dv->root_pinned = 1;
			files_fill(dv);
			for (int i = 0; i < dv->tree.n; i++)
				if (!strcmp(dv->tree.rows[i].path, old)) {
					tree_expand(&dv->tree, i, old, 1);
					dv->tree.rows[i].open = 1;
					dv->tree.sel = i;
					break;
				}
			Doc *d = np_doc(dv->uw);
			if (d && *d->path)
				files_reveal(dv, d->path);
			ui_damage(dv->tree.w);
		} else if (b == was && b == 2)
			files_fill(dv);
	}
	return 1;
}

/* ---------- Files' right-click menu ---------- */

static Dev *op_dev;
static char op_path[PATH_MAX];
static int op_kind;

static void name_given(const char *name, void *arg)
{
	(void)arg;
	Dev *dv = op_dev;
	if (!dv || !name || !*name || strchr(name, '/'))
		return;
	char dir[PATH_MAX], p[PATH_MAX];
	struct stat st;
	if (op_kind == 3)
		dir_of(op_path, dir, sizeof dir);
	else
		snprintf(dir, sizeof dir, "%s", op_path);
	snprintf(p, sizeof p, "%.2000s/%.1000s", dir, name);
	if (lstat(p, &st) == 0 && strcmp(p, op_path)) {
		ui_message(_("Notepad"), _("There's already a file or folder with that name here."));
		return;
	}
	int r = 0;
	if (op_kind == 1) {   /* a new file: empty, opened */
		int fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		r = fd >= 0 ? close(fd) : -1;
	} else if (op_kind == 2)
		r = mkdir(p, 0755);
	else if (op_kind == 3 && strcmp(p, op_path)) {
		r = rename(op_path, p);
		if (!r)
			np_path_renamed(op_path, p);
	}
	if (r) {
		char t[PATH_MAX + 300];
		snprintf(t, sizeof t, "%.2000s\n\n%s", p, strerror(errno));
		ui_message(_("Notepad"), t);
		return;
	}
	files_fill(dv);
	files_reveal(dv, p);
	if (op_kind == 1)
		np_open(dv->uw, p);
}

static void deleted(int yes, void *arg)
{
	char *path = arg;   /* (the one the question named: another may have been asked about since) */
	if (yes && op_dev) {
		if (file_trash(path) != 0)
			ui_message(_("Delete"), _("Couldn't delete the selected item."));
		files_fill(op_dev);
	}
	free(path);
}

/* what: 1 new file, 2 new folder, 3 rename, 4 delete, 5 open, 6 open the folder in Explorer, 7 refresh */
void dev_files_op(Dev *dv, int what)
{
	Tree *t = &dv->tree;
	TRow *r = t->sel >= 0 && t->sel < t->n ? &t->rows[t->sel] : NULL;
	op_dev = dv;
	if (what >= 1 && what <= 3)   /* (what name_given does) */
		op_kind = what;
	if (what == 1 || what == 2) {   /* (in the folder chosen, or the one a chosen file is in) */
		if (r && r->dir)
			snprintf(op_path, sizeof op_path, "%s", r->path);
		else if (r)
			dir_of(r->path, op_path, sizeof op_path);
		else
			snprintf(op_path, sizeof op_path, "%s", dv->root);
		ask_name(dv->uw, what == 1 ? _("New File") : _("New Folder"), _("Name:"),
		         what == 1 ? _("untitled.txt") : _("New Folder"), name_given, NULL);
	} else if (what == 3 && r) {
		snprintf(op_path, sizeof op_path, "%s", r->path);
		ask_name(dv->uw, _("Rename"), _("New name:"), r->name, name_given, NULL);
	} else if (what == 4 && r) {
		char *path = strdup(r->path), q[PATH_MAX + 200];
		if (!path)
			return;
		snprintf(q, sizeof q, r->dir ? _("Are you sure you want to send the folder \"%s\" and all its contents to the Recycle Bin?") :
		                               _("Are you sure you want to send \"%s\" to the Recycle Bin?"), r->name);
		ui_confirm(_("Confirm Delete"), q, "dialog-question", _("Yes"), _("No"), deleted, path);
	} else if (what == 5 && r)
		tree_activate(dv, t, t->sel);
	else if (what == 6) {
		char dir[PATH_MAX];
		if (r && r->dir)
			snprintf(dir, sizeof dir, "%s", r->path);
		else if (r)
			dir_of(r->path, dir, sizeof dir);
		else
			snprintf(dir, sizeof dir, "%s", dv->root);
		if (fork() == 0) {
			setsid();
			execlp("deskpad-explorer", "deskpad-explorer", dir, (char *)NULL);
			execlp("xdg-open", "xdg-open", dir, (char *)NULL);
			_exit(127);
		}
	} else if (what == 7)
		files_fill(dv);
}

static void files_menu_chosen(UiWindow *uw, int id)
{
	Dev *dv = dev_of(uw);
	if (dv)
		dev_files_op(dv, id);
}

static void files_menu(Dev *dv, int x_root, int y_root)
{
	Tree *t = &dv->tree;
	int on = t->sel >= 0;
	UiMenuItem m[] = {
	    {.label = _("Open"), .id = 5, .disabled = !on, .bold = 1},
	    {.separator = 1},
	    {.label = _("New File..."), .id = 1},
	    {.label = _("New Folder..."), .id = 2},
	    {.separator = 1},
	    {.label = _("Rename...\tF2"), .id = 3, .disabled = !on},
	    {.label = _("Delete\tDel"), .id = 4, .disabled = !on},
	    {.separator = 1},
	    {.label = _("Open in Explorer"), .id = 6},
	    {.label = _("Refresh"), .id = 7},
	};
	ui_menu(dv->uw, m, 10, x_root, y_root, files_menu_chosen);
}

/* ---------- Symbols ---------- */

static void symbols_fill(Dev *dv)
{
	Doc *d = np_doc(dv->uw);
	Tree *t = &dv->syms;
	tree_clear(t);
	dv->sym_doc = d;
	if (!d)
		return;
	dv->sym_ver = text_version(d->text), dv->sym_lang = d->lang;
	Sym *sy;
	int n = syn_symbols(d->lang, d->text, &sy);
	for (int i = 0; i < n; i++)
		tree_insert(t, t->n, sy[i].name, NULL, sy[i].level, 0, sy[i].line, sy[i].kind);
	free(sy);
	ui_damage(t->w);
}

static void symbols_tick(void *arg)
{
	Dev *dv = arg;
	Doc *d = np_doc(dv->uw);
	if (dv->on && dc.side && d && (d != dv->sym_doc || text_version(d->text) != dv->sym_ver || d->lang != dv->sym_lang))
		symbols_fill(dv);
}

/* ---------- the dividers: windows of their own, for their pointers ---------- */

static Window split_win(UiWindow *uw, unsigned shape)
{
	Display *dpy = ui_display();
	XSetWindowAttributes a = {.cursor = XCreateFontCursor(dpy, shape),
	                          .event_mask = ButtonPressMask | ButtonReleaseMask | Button1MotionMask};
	return XCreateWindow(dpy, uw->xwin, 0, 0, 1, 1, 0, 0, InputOnly, CopyFromParent, CWCursor | CWEventMask, &a);
}

static void split_place(UiWindow *uw, Window win, int on, int x, int y, int w, int h)
{
	Display *dpy = ui_display();
	if (!on || w <= 0 || h <= 0) {
		XUnmapWindow(dpy, win);
		return;
	}
	if (uw->buf.mirror)   /* (a window laid out right to left: where the divider's drawn, from the other side) */
		x = uw->w - x - w;
	XMoveResizeWindow(dpy, win, dpx(x), dpx(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h));
	XMapRaised(dpy, win);
}

int dev_event(XEvent *e)
{
	if (e->type != ButtonPress && e->type != ButtonRelease && e->type != MotionNotify)
		return 0;
	Window win = e->xany.window;
	for (Dev *dv = devs; dv; dv = dv->next) {
		if (win != dv->split_v && win != dv->split_h)
			continue;
		int vert = win == dv->split_v;
		int pos = vert ? (e->type == MotionNotify ? e->xmotion.x_root : e->xbutton.x_root) :   /* (logical already) */
		                 (e->type == MotionNotify ? e->xmotion.y_root : e->xbutton.y_root);
		if (e->type == ButtonPress && e->xbutton.button == Button1) {
			dv->drag = vert ? 1 : 2, dv->drag_from = pos, dv->drag_size = vert ? dc.side_w : dc.pane_h;
		} else if (e->type == MotionNotify && dv->drag) {
			int moved = vert ? pos - dv->drag_from : dv->drag_from - pos;
			if (vert && dv->uw->buf.mirror)   /* (the side on the right: dragged left, it widens) */
				moved = -moved;
			int sz = dv->drag_size + moved;
			int lim = vert ? dv->uw->w - 200 : dv->uw->h - 160;
			sz = sz < (vert ? 120 : 80) ? (vert ? 120 : 80) : sz > lim ? lim : sz;
			if (vert)
				dc.side_w = sz;
			else
				dc.pane_h = sz;
			for (Dev *o = devs; o; o = o->next)   /* (every window's: one setting) */
				if (o->on)
					np_relayout(o->uw);
		} else if (e->type == ButtonRelease && dv->drag) {
			dv->drag = 0;
			save_settings();
		}
		return 1;
	}
	return 0;
}

/* ---------- laying it out ---------- */

void dev_layout(Dev *dv, int x, int y, int w, int h, int *ex, int *ey, int *ew, int *eh)
{
	int on = dv->on;
	dv->band->hidden = dv->tool_w->hidden = !on;
	dv->side->hidden = !on || !dc.side;
	dv->bottom->hidden = !on || !dc.pane;
	if (!on) {
		dv->lang_c->hidden = dv->enc_c->hidden = dv->eol_c->hidden = 1;
		split_place(dv->uw, dv->split_v, 0, 0, 0, 0, 0);
		split_place(dv->uw, dv->split_h, 0, 0, 0, 0, 0);
		*ex = x, *ey = y, *ew = w, *eh = h;
		return;
	}
	dv->band->x = x, dv->band->y = y, dv->band->w = w, dv->band->h = BAND_H;
	band_layout(dv);
	int top = y + BAND_H + 2, bottom = y + h;
	int pane_h = dc.pane ? dc.pane_h : 0;
	if (pane_h > (h - BAND_H) / 2)   /* (the text keeps at least half, on a small screen or a big text size) */
		pane_h = (h - BAND_H) / 2 > 60 ? (h - BAND_H) / 2 : 60;
	int pane_y = bottom - pane_h;
	int ed_bottom = dc.pane ? pane_y - SPLIT : bottom;
	int side_w = dc.side ? dc.side_w : 0;
	if (side_w > w / 3)
		side_w = w / 3 > 100 ? w / 3 : 100;
	if (dc.side) {
		Widget *s = dv->side;
		s->x = x + 2, s->y = top, s->w = side_w - 2, s->h = ed_bottom - top;
		int px = s->x + 4, py = s->y + PTAB_H + 4, pw = s->w - 8, ph = s->h - PTAB_H - 8;
		dv->head->x = px, dv->head->y = py, dv->head->w = pw, dv->head->h = HEAD_H;
		dv->tree.w->x = px, dv->tree.w->y = py + HEAD_H + 2, dv->tree.w->w = pw, dv->tree.w->h = ph - HEAD_H - 2;
		dv->syms.w->x = px, dv->syms.w->y = py, dv->syms.w->w = pw, dv->syms.w->h = ph;
	}
	split_place(dv->uw, dv->split_v, dc.side, x + side_w, top, SPLIT, ed_bottom - top);
	if (dc.pane) {
		Widget *b = dv->bottom;
		b->x = x + 2, b->y = pane_y, b->w = w - 4, b->h = pane_h - 2;
		int px = b->x + 4, py = b->y + PTAB_H + 4, pw = b->w - 8, ph = b->h - PTAB_H - 8;
		dv->out[0].w->x = px, dv->out[0].w->y = py, dv->out[0].w->w = pw, dv->out[0].w->h = ph;
		dv->out[1].w->x = px, dv->out[1].w->y = py, dv->out[1].w->w = pw, dv->out[1].w->h = ph - INPUT_H - 3;
		dv->input->x = px, dv->input->y = py + ph - INPUT_H, dv->input->w = pw, dv->input->h = INPUT_H - 2;
		dv->problems->x = px, dv->problems->y = py, dv->problems->w = pw, dv->problems->h = ph;
		/* (the tool, at the strip's right: past the tabs) */
		int tabs_end = b->x + 8;
		for (int i = 0; i < dv->bottom->nitems; i++)
			tabs_end += font_width(ui_font(0), dv->bottom->items[i], -1) + 20;
		dv->tool_w->x = tabs_end + 10, dv->tool_w->y = b->y, dv->tool_w->w = b->x + b->w - tabs_end - 14, dv->tool_w->h = PTAB_H - 1;
		dv->tool_w->hidden = dv->tool_w->w < 40;
	} else
		dv->tool_w->hidden = 1;
	split_place(dv->uw, dv->split_h, dc.pane, x, pane_y - SPLIT, w, SPLIT);
	*ex = x + side_w + (dc.side ? SPLIT : 2), *ey = top;
	*ew = x + w - 2 - *ex, *eh = ed_bottom - top;
}

/* ---------- the document shown ---------- */

void dev_doc_shown(Dev *dv)
{
	if (!dv->on)
		return;
	Doc *d = np_doc(dv->uw);
	if (!d)
		return;
	if (*d->path) {   /* Files: the file's folder, unless one was opened (and the file's in it) */
		char dir[PATH_MAX];
		dir_of(d->path, dir, sizeof dir);
		size_t rl = strlen(dv->root);
		int inside = *dv->root && !strncmp(d->path, dv->root, rl) && (d->path[rl] == '/' || !strcmp(dv->root, "/"));
		if (!inside || (!dv->root_pinned && strcmp(dir, dv->root))) {
			if (!inside)
				dv->root_pinned = 0;
			snprintf(dv->root, sizeof dv->root, "%s", dir);
			files_fill(dv);
		}
		files_reveal(dv, d->path);
	} else if (!*dv->root) {
		if (!config_user_dir("DOCUMENTS", "Documents", dv->root, sizeof dv->root))
			snprintf(dv->root, sizeof dv->root, "%s", getenv("HOME") ? getenv("HOME") : "/");
		files_fill(dv);
	}
	if (d != dv->sym_doc || d->lang != dv->sym_lang)
		symbols_fill(dv);
	band_update(dv);
	ui_damage(dv->tree.w);
}

void dev_text_changed(Dev *dv)
{
	if (!dv->on)
		return;
	ui_timer_cancel(symbols_tick, dv);
	ui_timer(800, symbols_tick, dv);
	ui_damage(dv->tree.w);   /* (bold: open files, a new one perhaps) */
}

const char *dev_status(Dev *dv) { return dv->status; }

int dev_can(Dev *dv, int what)
{
	Doc *d = np_doc(dv->uw);
	switch (what) {
	case DEV_COMPILE: case DEV_BUILD: case DEV_RUN: {
		if (!d || dv->pid > 0)
			return 0;
		const char *c = doc_cmd(d, what);
		if (!*c)
			return 0;
		char prog[256], path[PATH_MAX];
		cmd_prog(c, prog, sizeof prog);
		return !*prog || on_path(prog, path, sizeof path);
	}
	case DEV_STOP: return dv->pid > 0;
	case DEV_NEXT: case DEV_PREV: {
		for (int i = 0; i < dv->ndiags; i++)
			if (dv->diags[i].kind != MARK_NOTE)
				return 1;
		return 0;
	}
	default: return 1;
	}
}

static void folder_picked(const char *path)
{
	Dev *dv = op_dev;
	if (!dv || !path || !*path)
		return;
	if (!realpath(path, dv->root))   /* (as the tabs' files are named: links followed) */
		snprintf(dv->root, sizeof dv->root, "%s", path);
	dv->root_pinned = 1;
	if (!dc.side) {
		dc.side = 1;
		save_settings();
		np_relayout(dv->uw);
	}
	dv->side->value = 0;
	files_fill(dv);
	ui_redraw(dv->uw);
}

void dev_command(Dev *dv, int what)
{
	switch (what) {
	case DEV_COMPILE: case DEV_BUILD: case DEV_RUN: go(dv, what); break;
	case DEV_STOP: stop(dv); break;
	case DEV_NEXT: case DEV_PREV: {
		if (!dev_can(dv, what))
			break;
		int i = dv->diag_at;
		for (int k = 0; k < dv->ndiags; k++) {
			i = what == DEV_NEXT ? (i + 1) % dv->ndiags : (i <= 0 ? dv->ndiags - 1 : i - 1);
			if (dv->diags[i].kind != MARK_NOTE)
				break;
		}
		goto_diag(dv, i);
		break;
	}
	case DEV_SETTINGS: build_settings_dialog(dv->uw, np_doc(dv->uw) ? np_doc(dv->uw)->lang : LANG_C); break;
	case DEV_TEMPLATES: templates_dialog(dv->uw, *dv->root ? dv->root : NULL); break;
	case DEV_OPEN_FOLDER:
		op_dev = dv;
		folder_browse(dv->uw, *dv->root ? dv->root : getenv("HOME"), folder_picked);
		break;
	case DEV_SIDE: case DEV_PANE:
		if (what == DEV_SIDE)
			dc.side = !dc.side;
		else
			dc.pane = !dc.pane;
		save_settings();
		for (Dev *o = devs; o; o = o->next)
			if (o->on) {
				np_relayout(o->uw);
				if (what == DEV_SIDE && dc.side)
					dev_doc_shown(o);
			}
		break;
	}
	band_update(dv);
}

/* ---------- making it ---------- */

static void side_page(Widget *w)
{
	Dev *dv = dev_of(w->win);
	if (dv && w->value == 1)
		symbols_fill(dv);
}

Dev *dev_new(UiWindow *uw)
{
	Dev *dv = calloc(1, sizeof *dv);
	if (!dv)
		return NULL;
	dv->uw = uw;
	dv->pid = 0, dv->fd = -1, dv->hover = dv->pressed = -1, dv->diag_at = -1, dv->py_diag = -1;
	dv->band = ui_add(uw, UI_CUSTOM, 0, 0, 10, BAND_H, "");
	dv->band->data = dv;
	dv->band->draw = draw_band;
	dv->band->event = band_event;
	const char *langs[NLANG], *encs[NENC], *eols[3];
	for (int i = 0; i < NLANG; i++)
		langs[i] = lang_name(i);
	for (int i = 0; i < NENC; i++)
		encs[i] = enc_name(i);
	for (int i = 0; i < 3; i++)
		eols[i] = eol_name(i);
	dv->lang_c = ui_add(uw, UI_COMBO, 0, 0, 100, 21, "");
	ui_set_items(dv->lang_c, langs, NLANG);
	dv->lang_c->on_change = lang_chosen;
	dv->enc_c = ui_add(uw, UI_COMBO, 0, 0, 100, 21, "");
	ui_set_items(dv->enc_c, encs, NENC);
	dv->enc_c->on_change = enc_chosen;
	dv->eol_c = ui_add(uw, UI_COMBO, 0, 0, 100, 21, "");
	ui_set_items(dv->eol_c, eols, 3);
	dv->eol_c->on_change = eol_chosen;
	/* the left: Files and Symbols */
	dv->side = ui_add(uw, UI_TABS, 0, 0, 10, 10, "");
	const char *st[2] = {_("Files"), _("Symbols")};
	ui_set_items(dv->side, st, 2);
	dv->side->on_change = side_page;
	dv->head = ui_add(uw, UI_CUSTOM, 0, 0, 10, HEAD_H, "");
	dv->head->data = dv;
	dv->head->draw = draw_head;
	dv->head->event = head_event;
	ui_on_page(dv->head, dv->side, 0);
	tree_init(dv, &dv->tree, 1);
	ui_on_page(dv->tree.w, dv->side, 0);
	tree_init(dv, &dv->syms, 0);
	ui_on_page(dv->syms.w, dv->side, 1);
	/* the bottom: Compiler, Run, Problems */
	dv->bottom = ui_add(uw, UI_TABS, 0, 0, 10, 10, "");
	const char *bt[3] = {_("Compiler"), _("Run"), _("Problems")};
	ui_set_items(dv->bottom, bt, 3);
	out_init(dv, &dv->out[0], dv->bottom, 0);
	out_init(dv, &dv->out[1], dv->bottom, 1);
	dv->input = ui_add(uw, UI_EDIT, 0, 0, 10, INPUT_H, "");
	dv->input->hint = _("Type here and press Enter to send it to the program");
	dv->input->on_activate = input_sent;
	dv->input->disabled = 1;
	ui_on_page(dv->input, dv->bottom, 1);
	dv->problems = ui_add(uw, UI_LIST, 0, 0, 10, 10, "");
	dv->problems->view = UI_VIEW_DETAILS;
	dv->problems->full_row = 1;
	const char *cols[3] = {_("File"), _("Line"), _("Message")};
	static const int cw[3] = {140, 50, 600}, right[3] = {0, 1, 0};
	ui_list_columns(dv->problems, cols, cw, right, 3);
	dv->problems->on_activate = problem_activated;
	ui_on_page(dv->problems, dv->bottom, 2);
	dv->tool_w = ui_add(uw, UI_CUSTOM, 0, 0, 10, PTAB_H, "");
	dv->tool_w->data = dv;
	dv->tool_w->draw = draw_tool;
	dv->split_v = split_win(uw, XC_sb_h_double_arrow);
	dv->split_h = split_win(uw, XC_sb_v_double_arrow);
	dv->next = devs;
	devs = dv;
	return dv;
}

void dev_show(Dev *dv, int on)
{
	dv->on = on;
	if (dc.on != on) {
		dc.on = on;
		save_settings();
	}
	if (on)
		dev_doc_shown(dv);
}

void dev_free(Dev *dv)
{
	if (!dv)
		return;
	ui_timer_cancel(symbols_tick, dv);
	ui_timer_cancel(reap, dv);
	ui_timer_cancel(hard_kill, dv);
	if (dv->pid > 0) {   /* (its program goes with its window) */
		kill(-dv->pid, SIGKILL);
		while (waitpid(dv->pid, NULL, 0) < 0 && errno == EINTR)
			;
	}
	if (dv->fd >= 0) {
		ui_unwatch(dv->fd);
		close(dv->fd);
	}
	if (pending.dv == dv)
		pending.dv = NULL;
	if (op_dev == dv)
		op_dev = NULL;
	if (marks_dev == dv)
		marks_dev = NULL;
	if (menu_out == &dv->out[0] || menu_out == &dv->out[1])
		menu_out = NULL;
	dev_dialogs_forget(dv->uw);
	diags_clear(dv);
	tree_clear(&dv->tree);
	tree_clear(&dv->syms);
	free(dv->tree.rows);
	free(dv->syms.rows);
	for (int i = 0; i < 2; i++) {
		out_clear(&dv->out[i]);
		free(dv->out[i].l);
	}
	XDestroyWindow(ui_display(), dv->split_v);
	XDestroyWindow(ui_display(), dv->split_h);
	for (Dev **p = &devs; *p; p = &(*p)->next)
		if (*p == dv) {
			*p = dv->next;
			break;
		}
	free(dv);
}
