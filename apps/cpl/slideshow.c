/* Display Properties > Background > Slide Show...: which pictures the desktop goes through (ticked in the list; more
 * added from anywhere, or a folder's all at once), how long each stays, and whether they're shuffled. The page keeps
 * what's set here, and saves it with its own Apply; Deskpad shows them (src/background.c). */
#include "cpl.h"
#include "browse.h"
#include "image.h"
#include "util.h"

#include <X11/extensions/Xrender.h>
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#define W 470
#define H 372
#define PV_W 132   /* (the picture shown beside the list) */
#define PV_H 99

static UiWindow *win;
static Widget *list, *view, *every, *shuffle, *del, *ok;
static Slides s, *theirs;                 /* (as it's being set; the page's) */
static void (*done)(void);
static Pixmap view_pm;
static char view_of[PATH_MAX];

static const int times[] = {30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 21600, 43200, 86400};
#define NTIMES (int)(sizeof times / sizeof *times)

static const char *time_name(int secs, char *out, size_t n)
{
	int m = secs / 60, h = m / 60, d = h / 24;
	if (secs < 60 || secs % 60)
		snprintf(out, n, P_("%d second", "%d seconds", secs), secs);
	else if (m < 60 || m % 60)
		snprintf(out, n, P_("%d minute", "%d minutes", m), m);
	else if (h < 24 || h % 24)
		snprintf(out, n, P_("%d hour", "%d hours", h), h);
	else
		snprintf(out, n, P_("%d day", "%d days", d), d);
	return out;
}

static int from_deskpad(const char *path)   /* (they're always listed: taken out of the show, not off the list) */
{
	const char *dir = image_wallpaper_dir();
	size_t n = strlen(dir);
	return !strncmp(path, dir, n) && path[n] == '/';
}

static void can(void)   /* (what the buttons can do now) */
{
	int at[SLIDES_MAX], n = ui_list_selected(list, at, SLIDES_MAX), any = 0;
	for (int i = 0; i < n && !any; i++)
		any = !from_deskpad(s.path[at[i]]);
	if (del->disabled != !any)
		del->disabled = !any, ui_damage(del);
}

static void show_list(int at)
{
	const char **names = calloc((size_t)s.n + 1, sizeof *names), **icons = calloc((size_t)s.n + 1, sizeof *icons);
	char (*label)[256] = calloc((size_t)s.n + 1, sizeof *label);
	if (names && icons && label) {
		for (int i = 0; i < s.n; i++) {
			background_label(s.path[i], label[i], sizeof label[i]);
			names[i] = label[i], icons[i] = access(s.path[i], R_OK) == 0 ? "image-x-generic" : "image-missing";
		}
		ui_set_items(list, names, s.n);
		ui_set_item_icons(list, icons, s.n);
	}
	free(names), free(icons), free(label);
	list->checks = s.in;   /* (it moves as it grows) */
	list->value = at >= 0 && at < s.n ? at : s.n ? 0 : -1;
	if (list->value >= 0)
		ui_list_select_all(list, 0), ui_list_select(list, list->value, 1), ui_list_show(list, list->value);
	can();
	ui_damage(list);
	ui_damage(view);
}

static void chosen(Widget *w)
{
	(void)w;
	can();
	ui_damage(view);
}

static void ticked(Widget *w, int i)   /* (one of several selected: all of them as it) */
{
	int at[SLIDES_MAX], n = ui_list_selected(w, at, SLIDES_MAX), among = 0, on = !s.in[i];
	for (int k = 0; k < n; k++)
		among |= at[k] == i;
	for (int k = 0; among && k < n; k++)
		s.in[at[k]] = (char)on;
	s.in[i] = (char)on;
	ui_damage(w);
}

static void all(Widget *w)
{
	int on = slides_shown(&s) < s.n;
	(void)w;
	memset(s.in, on, (size_t)s.n);
	ui_damage(list);
}

static void removed(Widget *w)
{
	int at[SLIDES_MAX], n = ui_list_selected(list, at, SLIDES_MAX), first = n ? at[0] : 0;
	(void)w;
	while (n-- > 0)
		if (!from_deskpad(s.path[at[n]]))
			slides_remove(&s, at[n]);
	show_list(first < s.n ? first : s.n - 1);
}

static int added;   /* (the first of those just added) */

static void show_added(void *arg)
{
	(void)arg;
	show_list(added);
	added = -1;
}

static void add(const char *path)   /* (called for each: they're shown once they're all there) */
{
	int i = win ? slides_add(&s, path, 1) : -1;
	if (i < 0)
		return;
	s.in[i] = 1;
	list->checks = s.in;
	if (added < 0)
		added = i, ui_timer(0, show_added, NULL);
}

static void start_in(char *out, size_t n)   /* (where the one chosen is, when it's the user's own) */
{
	int i = list->value;
	if (i >= 0 && i < s.n && !from_deskpad(s.path[i]))
		snprintf(out, n, "%s", s.path[i]);
	else
		config_user_dir("PICTURES", "Pictures", out, n);
}

static void add_clicked(Widget *w)
{
	char at[PATH_MAX];
	(void)w;
	start_in(at, sizeof at);
	if (file_dialog_open())
		return;
	file_dialog_set_title(_("Add Pictures"));
	file_dialog_set_many();
	file_browse(win, at, image_exts, "image-x-generic", add);
}

static int by_name(const void *a, const void *b) { return i18n_natural(*(char *const *)a, *(char *const *)b); }

static void add_folder(const char *dir)
{
	if (!win)
		return;
	DIR *d = opendir(dir);
	char *found[SLIDES_MAX];
	int n = 0, at = -1;
	for (struct dirent *de; d && n < SLIDES_MAX && (de = readdir(d));) {
		char p[PATH_MAX];
		struct stat st;
		if (de->d_name[0] == '.' || !file_has_ext(de->d_name, image_exts) || snprintf(p, sizeof p, "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name) >= (int)sizeof p)
			continue;
		if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && !image_is_variant(p) && (found[n] = strdup(p)))
			n++;
	}
	if (d)
		closedir(d);
	qsort(found, (size_t)n, sizeof *found, by_name);
	for (int i = 0; i < n; i++) {
		int k = slides_add(&s, found[i], 1);
		if (k >= 0)
			s.in[k] = 1, at = at < 0 ? k : at;
		free(found[i]);
	}
	if (at >= 0)
		show_list(at);
	else if (!n)
		ui_message(C_("desktop", "Slide Show"), _("There are no pictures in that folder."));
}

static void folder_clicked(Widget *w)
{
	char at[PATH_MAX], *b;
	(void)w;
	start_in(at, sizeof at);
	struct stat st;
	if (stat(at, &st) == 0 && !S_ISDIR(st.st_mode) && (b = strrchr(at, '/')) && b > at)
		*b = 0;
	folder_browse(win, at, add_folder);
}

static void draw_view(Widget *wd, Surface *sf)
{
	const char *p = list->value >= 0 && list->value < s.n ? s.path[list->value] : "";
	Display *d = ui_display();
	fill(sf->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(sf->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int w = wd->w - 4, h = wd->h - 4;
	if (!view_pm || strcmp(view_of, p)) {   /* (kept: it may be a big one) */
		if (view_pm)
			XFreePixmap(d, view_pm);
		view_pm = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)dpw(0, w), (unsigned)dpw(0, h), (unsigned)DefaultDepth(d, DefaultScreen(d)));
		draw_scratch_begin();
		fill(view_pm, 0, 0, w, h, C_WINDOW);
		draw_scratch_end();
		Image img;
		if (*p && image_load(p, &img) == 0) {
			image_draw(d, view_pm, &img, FIT_FIT, 0, 0, w, h);
			free(img.px);
		}
		snprintf(view_of, sizeof view_of, "%s", p);
	}
	Picture src = XRenderCreatePicture(d, view_pm, XRenderFindVisualFormat(d, DefaultVisual(d, DefaultScreen(d))), 0, NULL);
	int x = dpx(wd->x + 2), y = dpx(wd->y + 2), pw = dpw(0, w), ph = dpw(0, h);
	if (sf->mirror)
		draw_flipped(sf, src, x, y, pw, ph);
	else
		XRenderComposite(d, PictOpSrc, src, None, sf->pic, 0, 0, 0, 0, x, y, (unsigned)pw, (unsigned)ph);
	XRenderFreePicture(d, src);
}

static void gone(UiWindow *uw)
{
	file_browse_close(uw);
	ui_timer_cancel(show_added, NULL);
	if (view_pm)
		XFreePixmap(ui_display(), view_pm);
	view_pm = None, *view_of = 0;
	slides_free(&s);
	win = NULL;
}

static void ok_clicked(Widget *w)
{
	(void)w;
	Slides was = *theirs;
	int i = every->value;
	if (i >= 0 && i < NTIMES)   /* (else one the file has, and the list doesn't) */
		s.every = times[i];
	s.shuffle = shuffle->value, s.on = was.on, s.listed = 1;
	*theirs = s;
	s = (Slides){0};
	list->checks = NULL, ui_set_items(list, NULL, 0);
	slides_free(&was);
	ui_close(win);
	done();
}

static void cancelled(Widget *w) { ui_close(w->win); }

void slideshow_close(void)
{
	if (win)
		ui_close(win);
}

void slideshow_open(UiWindow *owner, Slides *from, void (*then)(void))
{
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	win = ui_window(C_("desktop", "Slide Show"), W, H, 1);
	if (!win)
		return;
	win->on_destroy = gone;
	XSetTransientForHint(ui_display(), win->xwin, owner->xwin);
	theirs = from, done = then, added = -1;
	s = (Slides){.every = from->every, .shuffle = from->shuffle};
	for (int i = 0; i < from->n; i++)
		slides_add(&s, from->path[i], from->in[i]);

	const char *about = _("The desktop shows the pictures with a check mark, one after another.");
	int ah = ui_label_h(about, W - 24), y = 10 + ah + 6, bx = W - 12 - PV_W, lh = H - y - 84;
	ui_add(win, UI_LABEL, 12, 10, W - 24, ah, about);
	list = ui_add(win, UI_LIST, 12, y, bx - 22, lh, "");
	list->view = UI_VIEW_DETAILS, list->full_row = 1, list->multi = 1, list->sort_col = -1;
	const char *const cols[] = {_("Picture")};
	const int widths[] = {bx - 22 - UI_SCROLL_W - 4}, right[] = {0};
	ui_list_columns(list, cols, widths, right, 1);
	list->on_check = ticked, list->on_change = chosen;
	view = ui_add(win, UI_CUSTOM, bx, y, PV_W, PV_H, "");
	view->draw = draw_view;
	y += PV_H + 8;
	Widget *b = ui_add(win, UI_BUTTON, bx, y, PV_W, 23, _("Add..."));
	b->on_change = add_clicked;
	b = ui_add(win, UI_BUTTON, bx, y + 28, PV_W, 23, _("Add Folder..."));
	b->on_change = folder_clicked;
	del = ui_add(win, UI_BUTTON, bx, y + 56, PV_W, 23, _("Remove"));
	del->on_change = removed;
	b = ui_add(win, UI_BUTTON, bx, y + 84, PV_W, 23, _("Check All or None"));
	b->on_change = all;

	y = H - 74;
	const char *label = _("Change every:");
	int lw = ui_text_w(label, 0) + 8;
	ui_add(win, UI_LABEL, 12, y + 3, lw, 16, label);
	every = ui_add(win, UI_COMBO, 12 + lw, y, 110, 21, "");
	char text[NTIMES + 1][64];
	const char *names[NTIMES + 1];
	int at = -1;
	for (int i = 0; i < NTIMES; i++) {
		names[i] = time_name(times[i], text[i], sizeof text[i]);
		if (times[i] == s.every)
			at = i;
	}
	if (at < 0)
		names[at = NTIMES] = time_name(s.every, text[NTIMES], sizeof text[NTIMES]);
	ui_set_items(every, names, at == NTIMES ? NTIMES + 1 : NTIMES);
	every->value = at;
	shuffle = ui_add(win, UI_CHECK, 12 + lw + 126, y + 2, W - 24 - lw - 126, 18, _("Shuffle"));
	shuffle->value = s.shuffle;

	ok = ui_add(win, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1, ok->on_change = ok_clicked;
	b = ui_add(win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	b->is_cancel = 1, b->on_change = cancelled;
	show_list(0);
	win->focus = list;
	ui_show(win);
}
