/* Developer mode's side panel: the folder's files (Files: its strip, its tree, its right-click menu) and the document's
 * functions and types (Symbols), both drawn as trees. */
#define _GNU_SOURCE
#include "dev_internal.h"
#include "trash.h"
#include "config.h"
#include "i18n.h"
#include "sys.h"
#include "toolband.h"
#include "util.h"

#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- trees: Files and Symbols ---------- */

static int row_h(void)
{
	return imax(font_height(ui_font(0)) + 4, 18);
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

void tree_clear(Tree *t)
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
	return imax((t->w->h - 4) / row_h(), 1);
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
void files_fill(Dev *dv)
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

void files_reveal(Dev *dv, const char *path)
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
	if (e->type == MotionNotify || e->type == LeaveNotify) {
		if (t->bar.held && e->type == MotionNotify) {
			ui_bar_motion(&t->bar, e->xmotion.y - w->y - 2);
			return 1;
		}
		int i = e->type == LeaveNotify ? -1 : t->bar.first + (e->xmotion.y - w->y - 2) / rh;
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

void tree_init(Dev *dv, Tree *t, int files)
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

void draw_head(Widget *w, Surface *s)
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
		if (dv->head_hover == b)
			bevel(s->pm, bx, by, 22, w->h - 2, dv->head_down == b ? BEVEL_THIN_IN : BEVEL_THIN_OUT);
		Picture p = icons_lookup(b == 1 ? "go-up" : "view-refresh", 16);
		if (p)
			icons_draw(s, p, bx + 3, by + (w->h - 2 - 16) / 2, 16);
	}
}

int head_event(Widget *w, XEvent *e)
{
	Dev *dv = w->data;
	if (e->type == MotionNotify || e->type == LeaveNotify) {
		int b = e->type == LeaveNotify ? 0 : head_btn(dv, e->xmotion.x);
		if (b != dv->head_hover) {
			dv->head_hover = b;
			ui_damage(w);
		}
	} else if (e->type == ButtonPress && e->xbutton.button == Button1) {
		dv->head_down = head_btn(dv, e->xbutton.x);
		ui_damage(w);
	} else if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int b = head_btn(dv, e->xbutton.x), was = dv->head_down;
		dv->head_down = 0;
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

Dev *op_dev;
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
		if (file_trash(path, NULL, 0) != 0)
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
		dev_explore(dir);
	} else if (what == 7)
		files_fill(dv);
}

void dev_explore(const char *dir)
{
	sys_spawn((char *[]){config_in_path("deskpad-explorer") ? "deskpad-explorer" : "xdg-open", (char *)dir, NULL});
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

void symbols_fill(Dev *dv)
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

void symbols_tick(void *arg)
{
	Dev *dv = arg;
	Doc *d = np_doc(dv->uw);
	if (dv->on && dc.side && d && (d != dv->sym_doc || text_version(d->text) != dv->sym_ver || d->lang != dv->sym_lang))
		symbols_fill(dv);
}
