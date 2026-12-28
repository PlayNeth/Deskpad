/* The Explorer window's tabs: each folder's state kept and brought back, the tab bar drawn and clicked. */
#include "window.h"
#include "input.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_TABS 16

/* Each tab has its own folder, history, view, selection and scroll position. The one shown lives in the
 * window's globals (cwd, back_hist...: main.c); the others wait here, and trade places with it when picked. */
typedef struct {
	char cwd[PATH_MAX];
	char *back[MAX_HISTORY], *fwd[MAX_HISTORY];
	int nback, nfwd, view, scroll, hscroll, nsel;
	char **sel, focus[PATH_MAX];
} Tab;

static Tab tab[MAX_TABS];
int cur;
int tab_lit = -1;   /* (a drag over a tab: that one shown as the drop target) */
static int bg_after = -1;  /* (the last tab opened behind the shown one: the next goes after it) */

/* the last ones closed, the latest at the end: to be opened again, where they were among the others */
#define MAX_CLOSED 10
static struct { Tab t; int at; } closed[MAX_CLOSED];
static int nclosed;

static void tab_free(Tab *t)
{
	for (int i = 0; i < t->nback; i++)
		free(t->back[i]);
	for (int i = 0; i < t->nfwd; i++)
		free(t->fwd[i]);
	for (int i = 0; i < t->nsel; i++)
		free(t->sel[i]);
	free(t->sel);
	memset(t, 0, sizeof *t);
}

static void keep_closed(Tab *t, int at)   /* (*t's what it holds: taken over) */
{
	if (nclosed == MAX_CLOSED) {
		tab_free(&closed[0].t);
		memmove(closed, closed + 1, (MAX_CLOSED - 1) * sizeof *closed);
		nclosed--;
	}
	closed[nclosed].t = *t, closed[nclosed++].at = at;
	memset(t, 0, sizeof *t);
}

int tab_can_reopen(void) { return nclosed > 0; }

/* the shown tab's state into tab[cur] (the history moves: the globals give it up) */
static void tab_save(void)
{
	Tab *t = &tab[cur];
	tab_free(t);
	snprintf(t->cwd, sizeof t->cwd, "%s", cwd);
	memcpy(t->back, back_hist, sizeof back_hist);
	memcpy(t->fwd, fwd_hist, sizeof fwd_hist);
	t->nback = nback, t->nfwd = nfwd;
	nback = nfwd = 0;
	t->view = view;
	t->scroll = list->scroll, t->hscroll = list->hscroll;
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	t->sel = calloc((size_t)(n ? n : 1), sizeof *t->sel);
	for (int i = 0; t->sel && i < n; i++)
		if ((t->sel[t->nsel] = strdup(entry_key(sel[i]))))
			t->nsel++;
	if (list->value >= 0 && list->value < nents)
		snprintf(t->focus, sizeof t->focus, "%s", entry_key(list->value));
}

/* tab[k] shown: its folder read again, its selection and scroll put back */
static void tab_restore(int k)
{
	Tab *t = &tab[k];
	cur = k;
	bg_after = -1;
	memcpy(back_hist, t->back, sizeof back_hist);
	memcpy(fwd_hist, t->fwd, sizeof fwd_hist);
	nback = t->nback, nfwd = t->nfwd;
	t->nback = t->nfwd = 0;   /* (the globals have them now) */
	view = t->view;
	list->view = view;
	nav_quiet = 1;
	if (navigate(t->cwd, 0) != 0) {   /* (gone meanwhile, a disk unplugged say: the home folder instead) */
		const char *home = getenv("HOME");
		navigate(home && *home ? home : "/", 0);
	}
	nav_quiet = 0;
	if (!strcmp(cwd, t->cwd)) {
		ui_list_select_all(list, 0);
		select_names(t->sel, t->nsel);
		for (int e = 0; *t->focus && e < nents; e++)
			if (!strcmp(entry_key(e), t->focus))
				list->value = list->anchor = e;
		list->scroll = t->scroll, list->hscroll = t->hscroll;
	}
	update_status();
	ui_redraw(win);
}

void tab_switch(int k)
{
	if (k < 0 || k >= ntabs || k == cur)
		return;
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	tab_save();
	tab_restore(k);
	ui_damage(tabbar);
}

static int no_more_tabs(void)
{
	if (ntabs == MAX_TABS)
		ui_message(_("Explorer"), _("No more tabs can be opened in this window. Close one first."));
	return ntabs == MAX_TABS;
}

static Tab *tab_insert(int at)
{
	memmove(&tab[at + 1], &tab[at], (size_t)(ntabs - at) * sizeof *tab);
	ntabs++;
	return memset(&tab[at], 0, sizeof *tab);
}

/* a new tab with `path` in it, after the shown one; shown at once, or (show 0) left behind it */
void tab_open(const char *path, int show)
{
	char real[PATH_MAX];
	struct stat st;
	if (!strcmp(path, COMPUTER))
		snprintf(real, sizeof real, "%s", COMPUTER);
	else if (!realpath(path, real) || stat(real, &st) != 0 || !S_ISDIR(st.st_mode))
		return;
	if (no_more_tabs())
		return;
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	/* (right after the shown one; more opened behind it go after each other, in the order they were opened) */
	int at = (show || bg_after <= cur || bg_after >= ntabs ? cur : bg_after) + 1;
	Tab *t = tab_insert(at);
	snprintf(t->cwd, sizeof t->cwd, "%s", real);
	t->view = view;
	bg_after = at;
	if (show)
		tab_switch(at);
	layout(win);
	ui_redraw(win);
}

/* the last one closed, back: its folder, its history and what was selected in it, where it was among the others */
void tab_reopen(void)
{
	if (!nclosed || no_more_tabs())
		return;
	int at = closed[--nclosed].at;
	Tab t = closed[nclosed].t;
	struct stat st;
	if (strcmp(t.cwd, COMPUTER) && (stat(t.cwd, &st) != 0 || !S_ISDIR(st.st_mode))) {   /* (gone since: the next time, the one before it) */
		char msg[PATH_MAX + 128];
		snprintf(msg, sizeof msg, _("Explorer can't find '%s'.\n\nCheck the spelling and try again."), t.cwd);
		ui_message(_("Explorer"), msg);
		tab_free(&t);
		return;
	}
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	tab_save();
	at = at > ntabs ? ntabs : at;
	*tab_insert(at) = t;
	tab_restore(at);
	layout(win);
	ui_redraw(win);
}

void tab_close(int k)
{
	if (k < 0 || k >= ntabs)
		return;
	if (ntabs == 1) {   /* (the last one: the window goes, as it always did) */
		close_window();
		return;
	}
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	if (k == cur) {   /* the shown one: the one beside it is shown */
		tab_save();
		keep_closed(&tab[k], k);
		memmove(&tab[k], &tab[k + 1], (size_t)(ntabs - k - 1) * sizeof *tab);
		ntabs--;
		memset(&tab[ntabs], 0, sizeof *tab);
		tab_restore(k < ntabs ? k : ntabs - 1);
	} else {
		keep_closed(&tab[k], k);
		memmove(&tab[k], &tab[k + 1], (size_t)(ntabs - k - 1) * sizeof *tab);
		ntabs--;
		memset(&tab[ntabs], 0, sizeof *tab);
		if (k < cur)
			cur--;
		if (k <= bg_after)
			bg_after--;
	}
	layout(win);
	ui_redraw(win);
}

int tab_folders(const char **out, int max)
{
	int n = 0;
	for (; n < ntabs && n < max; n++)
		out[n] = n == cur ? cwd : tab[n].cwd;
	return n;
}

/* a new window with one tab, given the others it had, before and after the one that's shown */
void tabs_again(char *const *folders, int n, int shown)
{
	for (int i = 0; i < n && ntabs < MAX_TABS; i++)
		if (i != shown) {
			Tab *t = tab_insert(i);
			snprintf(t->cwd, sizeof t->cwd, "%s", folders[i]);
			t->view = view;
			if (i < shown)
				cur++;
		}
	layout(win);
}

/* a tab's name: its folder's (the shown one's from what's shown) */
static const char *tab_name(int k)
{
	if (k == cur)
		return folder_name();
	if (fs_is_trash(tab[k].cwd))
		return _("Trash");
	if (!strcmp(tab[k].cwd, COMPUTER))
		return _("My Computer");
	return path_label(tab[k].cwd);
}

static int tab_w(int w)
{
	int tw = (w - 8) / (ntabs ? ntabs : 1);
	return tw > 180 ? 180 : tw;
}

static int tab_at(Widget *wd, int x, int y)
{
	if (y < wd->y + 2 || y >= wd->y + wd->h)
		return -1;
	int tw = tab_w(wd->w), k = (x - wd->x - 4) / (tw > 0 ? tw : 1);
	return x >= wd->x + 4 && k < ntabs ? k : -1;
}

/* a tab's close button (its x, as on a window's title bar) */
#define TABX_W 14
#define TABX_H 12
static void tab_x_rect(Widget *wd, int k, int *x, int *y)
{
	int tw = tab_w(wd->w), ty = wd->y + (k == cur ? 1 : 3);
	*x = wd->x + 4 + k * tw + tw - TABX_W - 5 + (k == cur ? 2 : 0);
	*y = ty + (wd->y + wd->h - 1 - ty - TABX_H) / 2;
}

static int tab_x_at(Widget *wd, int x, int y)
{
	int k = tab_at(wd, x, y), bx, by;
	if (k < 0)
		return -1;
	tab_x_rect(wd, k, &bx, &by);
	return x >= bx && x < bx + TABX_W && y >= by && y < by + TABX_H ? k : -1;
}

static int tabx_down = -1, tabx_in;   /* (a close button held: which, and whether the pointer is still on it) */

/* Windows 2000's tabs (as its property sheets had them): the shown one raised and joined to the folder below */
void draw_tabbar(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	int tw = tab_w(wd->w), base = wd->y + wd->h - 1;
	line(pm, wd->x, base, wd->x + wd->w - 1, base, C_HILIGHT);
	BFont *f = ui_font(0);
	for (int k = 0; k < ntabs; k++) {
		int sel = k == cur, tx = wd->x + 4 + k * tw, w = tw, ty = wd->y + (sel ? 1 : 3);
		if (sel)
			tx -= 2, w += 4;
		fill(pm, tx + 1, ty + 1, w - 2, base - ty + (sel ? 1 : 0), k == tab_lit ? C_SELECT : C_FACE);
		line(pm, tx, ty + 2, tx, base - (sel ? 0 : 1), C_HILIGHT);
		line(pm, tx + 1, ty + 1, tx + 1, ty + 1, C_HILIGHT);
		line(pm, tx + 2, ty, tx + w - 3, ty, C_HILIGHT);
		line(pm, tx + w - 2, ty + 1, tx + w - 2, ty + 1, C_DKSHADOW);
		line(pm, tx + w - 1, ty + 2, tx + w - 1, base - 1, C_DKSHADOW);
		line(pm, tx + w - 2, ty + 2, tx + w - 2, base - 1, C_SHADOW);
		int comp = k == cur ? in_computer : !strcmp(tab[k].cwd, COMPUTER);
		const char *tp = k == cur ? cwd : tab[k].cwd;
		const Volume *tv = !comp ? disks_for_path(tp) : NULL;
		const char *tic = k == cur && in_trash ? "user-trash" : comp ? "computer"
		                : (tv && tv->mtp && !strcmp(tv->mount, tp)) ? "phone" : "folder";
		int ix = tx + 6, cy = ty + (base - ty) / 2;
		icons_show(s, tic, ix, cy - 8, 16);
		font_draw_fit(f, s, ix + 20, cy - font_height(f) / 2 + font_ascent(f), w - 32 - TABX_W - 4,
		              k == tab_lit ? C_SELTEXT : C_TEXT, tab_name(k));
		int bx, by, down = k == tabx_down && tabx_in;
		tab_x_rect(wd, k, &bx, &by);
		fill(pm, bx, by, TABX_W, TABX_H, C_FACE);
		bevel(pm, bx, by, TABX_W, TABX_H, down ? BEVEL_SUNKEN : BEVEL_RAISED);
		for (int d = 0; d < 5; d++) {   /* the x: two strokes, two pixels thick */
			fill(pm, bx + 4 + d + down, by + 3 + d + down, 2, 1, C_TEXT);
			fill(pm, bx + 8 - d + down, by + 3 + d + down, 2, 1, C_TEXT);
		}
	}
}

/* the right button's menu: for the tab it was on (none: beside them) */
static int menu_tab;

void tab_menu_close(void) { tab_close(menu_tab); }

static void tab_menu(int k, int x_root, int y_root)
{
	menu_tab = k;
	UiMenuItem m[] = {{.label = _("New Tab\tCtrl+T"), .id = M_NEWTAB}, {.separator = 1}, {.label = _("Close Tab\tCtrl+W"), .id = M_TAB_CLOSE, .disabled = k < 0},
	                  {.label = _("Reopen Closed Tab\tCtrl+Shift+T"), .id = M_REOPENTAB, .disabled = !tab_can_reopen()}};
	ui_menu(win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
}

static Time tab_click_time;

int tabbar_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify && tabx_down >= 0) {
		int in = tab_x_at(wd, e->xmotion.x, e->xmotion.y) == tabx_down;
		if (in != tabx_in) {
			tabx_in = in;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1 && tabx_down >= 0) {   /* (let go on the x it was pressed on: that tab closes) */
		int k = tabx_down, go = tabx_in && tab_x_at(wd, e->xbutton.x, e->xbutton.y) == k;
		tabx_down = -1;
		ui_damage(wd);
		if (go)
			tab_close(k);
		return 1;
	}
	if (e->type != ButtonPress)
		return 1;
	XButtonEvent *b = &e->xbutton;
	int k = tab_at(wd, b->x, b->y);
	if (b->button == Button2) {   /* the middle button closes a tab, as browsers do */
		if (k >= 0)
			tab_close(k);
	} else if (b->button == Button3) {
		tab_menu(k, b->x_root, b->y_root);
	} else if (b->button == Button1) {
		if (k >= 0 && tab_x_at(wd, b->x, b->y) == k) {
			tabx_down = k;
			tabx_in = 1;
			ui_damage(wd);
		} else if (k >= 0) {
			tab_switch(k);
			tab_click_time = 0;
		} else if (tab_click_time && b->time - tab_click_time < (Time)input_double_click()) {   /* (a double-click beside them: a new one) */
			tab_open(cwd, 1);
			tab_click_time = 0;
		} else
			tab_click_time = b->time;
	} else if (b->button == Button4 || b->button == Button5)
		tab_switch(cur + (b->button == Button4 ? -1 : 1));
	return 1;
}

/* the disks changed: a tab behind whose disk went shows My Computer when picked (its folder is gone: it goes
 * home otherwise) */
void tab_disks_changed(void)
{
	if (tabbar)
		ui_damage(tabbar);
}

/* a drag over the tabs: the tab under it is where the drop goes (its folder) */
int tab_drop_at(int x, int y, char *dir, size_t n)
{
	int was = tab_lit;
	tab_lit = -1;
	if (!tabbar->hidden && x >= tabbar->x && x < tabbar->x + tabbar->w && y >= tabbar->y && y < tabbar->y + tabbar->h)
		tab_lit = tab_at(tabbar, x, y);
	if (tab_lit != was)
		ui_damage(tabbar);
	if (tab_lit < 0)
		return 0;
	snprintf(dir, n, "%s", tab_lit == cur ? cwd : tab[tab_lit].cwd);
	if (*dir != '/') {   /* (My Computer's tab: nowhere to drop into) */
		ui_damage(tabbar);
		tab_lit = -1;
		return 0;
	}
	return 1;
}

void tree_middle(const char *path)   /* (the folders pane's: the same, behind the shown one) */
{
	tab_open(path, 0);
}

void list_middle(Widget *wd, int item)   /* a middle-click on a folder opens it in a new tab */
{
	(void)wd;
	if (item < 0 || item >= nents || !ents[item].dir || in_trash)
		return;
	char p[PATH_MAX];
	path_of(item, p, sizeof p);
	if (*p)
		tab_open(p, 0);
}
