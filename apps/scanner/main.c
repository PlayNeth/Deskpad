/* deskpad-scanner: the Scanner and Camera Wizard. Pictures from a scanner (through SANE: scanimage) or a digital
 * camera (through gPhoto2: gphoto2) into a folder, a page at a time as Windows' wizard had it: Welcome, the device,
 * then for a scanner the kind of picture, its resolution and a preview to choose the area on, or for a camera its
 * pictures to tick; then a name and a folder for them, the work (in the background, Cancel stopping it) and the
 * Finish page, with the folder to open. The tools are run as children, read through the toolkit's loop, so the
 * window never waits on them.
 *
 *     deskpad-scanner [--scanner <SANE device> | --camera <gPhoto2 port>] [--name <its name>]
 *
 * (a device given is chosen already: Next on the Welcome page goes straight to its own page). DESKPAD_SCANNER_FAKE=1
 * stands a scanner and a camera of our own in for real ones (helper.c), for trying every page without either.
 */
#define _GNU_SOURCE
#include "scanner.h"
#include "browse.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "icons.h"

#include <errno.h>
#include <ftw.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

UiWindow *win;
int fake, quitting;
char self_exe[PATH_MAX], work_dir[PATH_MAX - 64];
Device device;

static Widget *chrome, *b_back, *b_next, *b_cancel;
static Widget *page_widgets[NPAGES][40];
static int npage_w[NPAGES];
static int page = PG_WELCOME;
static int preselected;         /* (a device came on the command line: Welcome's Next goes straight to its page) */
static BFont *title_font;
static Widget *welcome_body;

/* the name page */
static Widget *n_name_l, *n_name, *n_type_l, *n_type, *n_dir_l, *n_dir, *n_browse, *n_example, *n_delete;
static int dir_typed;           /* (the folder chosen by hand: no longer following the name) */
/* the work page */
static Widget *w_where, *w_file, *w_bar, *w_text;
/* the Finish page */
static Widget *f_body, *f_dir, *f_more, *f_open;
static char done_dir[PATH_MAX];

void page_add(int p, Widget *w)
{
	if (p >= 0 && p < NPAGES && npage_w[p] < (int)(sizeof page_widgets[0] / sizeof page_widgets[0][0]))
		page_widgets[p][npage_w[p]++] = w;
}

int wizard_page(void)
{
	return page;
}

/* ---------- helpers for the others ---------- */

static char **args_vadd(char **argv, int n, va_list ap)
{
	va_list cp;
	va_copy(cp, ap);
	int more = 0;
	while (va_arg(cp, const char *))
		more++;
	va_end(cp);
	char **a = realloc(argv, (size_t)(n + more + 1) * sizeof *a);
	if (!a) {
		argv_free(argv);
		return NULL;
	}
	for (const char *s; (s = va_arg(ap, const char *));)
		a[n++] = strdup(s);
	a[n] = NULL;
	return a;
}

char **tool_args(const char *tool, ...)
{
	char **a = calloc(3, sizeof *a);
	if (!a)
		return NULL;
	int n = 0;
	if (fake) {   /* (ourselves, as the tool: helper.c answers as it would) */
		a[n++] = strdup(self_exe);
		a[n++] = strdup(!strcmp(tool, "scanimage") ? "--fake-scanimage" : "--fake-gphoto2");
	} else
		a[n++] = strdup(tool);
	va_list ap;
	va_start(ap, tool);
	a = args_vadd(a, n, ap);
	va_end(ap);
	return a;
}

char **args_more(char **argv, ...)
{
	if (!argv)
		return NULL;
	int n = 0;
	while (argv[n])
		n++;
	va_list ap;
	va_start(ap, argv);
	argv = args_vadd(argv, n, ap);
	va_end(ap);
	return argv;
}

int tool_installed(const char *tool)
{
	return fake || config_in_path(tool);
}

void numbered_name(const char *dir, const char *name, const char *ext, int *next, char *out, size_t n)
{
	for (int k = *next > 0 ? *next : 1; k < 100000; k++) {
		snprintf(out, n, "%s/%s %03d.%s", dir, name, k, ext);
		if (access(out, F_OK) != 0) {
			*next = k + 1;
			return;
		}
	}
}

void open_folder(const char *dir)
{
	pid_t p = fork();   /* (a child's child, so none is left to be waited for) */
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			execlp("deskpad-explorer", "deskpad-explorer", dir, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
}

void tool_error(const char *out, char *err, size_t n)
{
	char last[512] = "", with[512] = "";
	for (const char *p = out; *p;) {
		size_t len = strcspn(p, "\r\n");
		char ln[512];
		snprintf(ln, sizeof ln, "%.*s", (int)(len < sizeof ln - 1 ? len : sizeof ln - 1), p);
		p += len;
		while (*p == '\r' || *p == '\n')
			p++;
		char *t = ln;   /* (gphoto2's "*** Error: ... ***" without its stars) */
		while (*t == '*' || *t == ' ')
			t++;
		size_t tl = strlen(t);
		while (tl && (t[tl - 1] == '*' || t[tl - 1] == ' '))
			t[--tl] = 0;
		if (!*t || !strncmp(t, "Progress:", 9))
			continue;
		snprintf(last, sizeof last, "%s", t);
		if (strcasestr(t, "error") && !*with)
			snprintf(with, sizeof with, "%s", t);
	}
	snprintf(err, n, "%s", *with ? with : last);
}

static int make_dirs(const char *path)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			if (mkdir(p, 0755) != 0 && errno != EEXIST)
				return -1;
			*s = '/';
		}
	if (mkdir(p, 0755) != 0 && errno != EEXIST)
		return -1;
	struct stat st;
	if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) {
		errno = ENOTDIR;
		return -1;
	}
	return 0;
}

/* ---------- the look: the watermark, the header, the lines ---------- */

/* text in w pixels, a line at a time from y on (lh apart), up to max lines; how many it took */
static int wrapped(Surface *s, BFont *f, int x, int y, int w, int lh, int max, RGB c, const char *t)
{
	int lines = 0;
	while (*t && lines < max) {
		int take = 0, last_sp = -1;
		while (t[take] && t[take] != '\n' && font_width(f, t, take + 1) <= w) {
			if (t[take] == ' ' || font_break_before(t, take))   /* (or between Chinese/Japanese characters) */
				last_sp = take;
			take++;
		}
		if (t[take] && t[take] != '\n' && last_sp > 0)
			take = last_sp;
		else if (!take && t[take] && t[take] != '\n')
			take = 1;
		if (s)
			font_draw(f, s, x, y + font_ascent(f), c, t, take);
		y += lh, lines++;
		t += take;
		while (*t == ' ' || *t == '\n')
			t++;
	}
	return lines;
}

/* the left panel of the Welcome and Finish pages: a print of a picture, and a scanner and a camera before it */
static void watermark(Surface *s)
{
	int h = WIN_H - FOOTER_H;
	gradient(s, 0, 0, BANNER_W, h, (RGB){10, 36, 106}, (RGB){58, 110, 165}, 1);
	int px = 30, py = 46, pw = 104, ph = 80;
	fill(s->pm, px + 4, py + 4, pw, ph, (RGB){8, 26, 80});   /* (its shadow) */
	fill(s->pm, px, py, pw, ph, C_WINDOW);
	gradient(s, px + 5, py + 5, pw - 10, ph - 22, (RGB){90, 150, 230}, (RGB){200, 225, 250}, 1);
	GC gc = draw_gc();
	Display *d = ui_display();
	XSetForeground(d, gc, pixel((RGB){255, 210, 40}));
	darc(s->pm, gc, px + pw - 34, py + 12, 16, 16, 0, 360 * 64, 1);
	XPoint hill[] = {{(short)(px + 5), (short)(py + ph - 17)}, {(short)(px + 32), (short)(py + 34)},
	                 {(short)(px + 58), (short)(py + 50)}, {(short)(px + 76), (short)(py + 40)},
	                 {(short)(px + pw - 5), (short)(py + 56)}, {(short)(px + pw - 5), (short)(py + ph - 17)}};
	XSetForeground(d, gc, pixel((RGB){60, 140, 60}));
	dpoly(s->pm, gc, hill, 6, 1);
	Picture sc = icons_lookup("scanner", 48), cam = icons_lookup("camera-photo", 48);
	if (sc)
		icons_draw(s, sc, 22, 140, 48);
	if (cam)
		icons_draw(s, cam, 90, 150, 48);
	line(s->pm, 20, 214, BANNER_W - 20, 214, (RGB){140, 180, 225});
}

static const char *header_title(int p)
{
	switch (p) {
	case PG_DEVICE: return _("Choose a Device");
	case PG_SCAN: return _("Choose Scanning Preferences");
	case PG_CAMERA: return _("Choose Pictures to Copy");
	case PG_NAME: return _("Picture Name and Destination");
	case PG_WORK: return device.camera ? _("Copying Pictures") : _("Scanning Picture");
	}
	return "";
}

static const char *header_text(int p)
{
	switch (p) {
	case PG_DEVICE: return _("Choose the scanner or camera you want to get pictures from.");
	case PG_SCAN: return _("Choose the kind of picture, then preview it and drag a frame round the part to scan.");
	case PG_CAMERA: return _("Pictures with a check mark will be copied. Select a picture to turn it round.");
	case PG_NAME: return _("Choose a name and a place for this group of pictures.");
	case PG_WORK: return device.camera ? _("Please wait while the wizard copies your pictures.")
	                                   : _("Please wait while the wizard scans your picture.");
	}
	return "";
}

static void draw_chrome(Widget *wd, Surface *s)
{
	(void)wd;
	BFont *f = ui_font(0), *bf = ui_font(1);
	if (page == PG_WELCOME || page == PG_FINISH) {   /* (Wizard 97's outer pages: the panel, the rest white) */
		watermark(s);
		fill(s->pm, BANNER_W, 0, WIN_W - BANNER_W, WIN_H - FOOTER_H, C_WINDOW);
		wrapped(s, title_font, BANNER_W + 20, 20, WIN_W - BANNER_W - 40, font_height(title_font) + 2, 3, C_TEXT,
		        page == PG_WELCOME ? _("Welcome to the Scanner and Camera Wizard")
		                           : _("Completing the Scanner and Camera Wizard"));
	} else {   /* (an inner page: the white band at the top, its title, what it's for, the device's picture) */
		fill(s->pm, 0, 0, WIN_W, HEADER_H, C_WINDOW);
		line(s->pm, 0, HEADER_H - 2, WIN_W, HEADER_H - 2, C_SHADOW);
		line(s->pm, 0, HEADER_H - 1, WIN_W, HEADER_H - 1, C_HILIGHT);
		font_draw(bf, s, 22, 12 + font_ascent(bf), C_TEXT, header_title(page), -1);
		wrapped(s, f, 38, 30, WIN_W - 38 - 70, font_height(f) + 1, 2, C_TEXT, header_text(page));
		const char *icon = page == PG_DEVICE || !*device.id ? "scanner" : device.camera ? "camera-photo" : "scanner";
		Picture p = icons_lookup(icon, 48);
		if (p)
			icons_draw(s, p, WIN_W - 48 - 12, 5, 48);
	}
	int fy = WIN_H - FOOTER_H;   /* (the line over the buttons) */
	line(s->pm, 0, fy, WIN_W, fy, C_SHADOW);
	line(s->pm, 0, fy + 1, WIN_W, fy + 1, C_HILIGHT);
}

/* ---------- the name page ---------- */

static void trimmed_name(char *out, size_t n)
{
	const char *t = n_name->text;
	while (*t == ' ')
		t++;
	snprintf(out, n, "%.*s", (int)n - 1, t);
	size_t len = strlen(out);
	while (len && out[len - 1] == ' ')
		out[--len] = 0;
}

static void name_example(void)
{
	char name[256], a[300], b[300], t[700];
	trimmed_name(name, sizeof name);
	const char *ext = device.camera ? "jpg" : n_type->value == 1 ? "jpg" : "png";
	if (!*name)
		snprintf(t, sizeof t, "%s", _("Type a name for the pictures."));
	else {   /* (from the first number free in the folder: scanning another goes on from the last) */
		char pa[PATH_MAX], pb[PATH_MAX];
		int next = 1;
		numbered_name(n_dir->text, name, ext, &next, pa, sizeof pa);
		numbered_name(n_dir->text, name, ext, &next, pb, sizeof pb);
		const char *sa = strrchr(pa, '/'), *sb = strrchr(pb, '/');
		snprintf(a, sizeof a, "%.299s", sa ? sa + 1 : pa);
		snprintf(b, sizeof b, "%.299s", sb ? sb + 1 : pb);
		snprintf(t, sizeof t, _("They will be named %s, %s and so on."), a, b);
	}
	ui_set_text(n_example, t);
}

static void default_dir(void)
{
	char pics[PATH_MAX - 300], name[256], d[PATH_MAX];
	if (dir_typed)
		return;
	if (!config_user_dir("PICTURES", "Pictures", pics, sizeof pics))
		snprintf(pics, sizeof pics, "%s", getenv("HOME") ? getenv("HOME") : "/tmp");
	trimmed_name(name, sizeof name);
	for (char *c = name; *c; c++)
		if (*c == '/')
			*c = '-';
	if (*name)
		snprintf(d, sizeof d, "%s/%s", pics, name);
	else
		snprintf(d, sizeof d, "%s", pics);
	ui_set_text(n_dir, d);
}

static void name_changed(Widget *w)
{
	(void)w;
	default_dir();
	name_example();
	wizard_update();
}

static void dir_changed(Widget *w)
{
	(void)w;
	dir_typed = 1;
	name_example();
	wizard_update();
}

static void type_changed(Widget *w)
{
	(void)w;
	name_example();
	ui_redraw(win);
}

static void dir_picked(const char *path)
{
	ui_set_text(n_dir, path);
	dir_typed = 1;
	name_example();
	wizard_update();
}

static void browse_clicked(Widget *w)
{
	(void)w;
	file_dialog_set_title(_("Browse for Folder"));
	folder_browse(win, n_dir->text, dir_picked);
}

static void name_page(void)
{
	int x = 22, y = BODY_Y + 4, ix = 40, iw = 300;
	n_name_l = ui_add(win, UI_LABEL, x, y, WIN_W - 2 * x, 16, _("1. Type a name for this group of pictures:"));
	n_name = ui_add(win, UI_EDIT, ix, y + 20, iw, 21, _("Picture"));
	n_name->on_change = name_changed;
	n_type_l = ui_add(win, UI_LABEL, x, y + 54, WIN_W - 2 * x, 16, _("2. Choose a file format for the pictures:"));
	n_type = ui_add(win, UI_COMBO, ix, y + 74, iw, 21, "");
	const char *types[] = {_("PNG (no loss of quality)"), _("JPEG (smaller files)")};
	ui_set_items(n_type, types, 2);
	n_type->value = 0;
	n_type->on_change = type_changed;
	n_dir_l = ui_add(win, UI_LABEL, x, y + 108, WIN_W - 2 * x, 16, _("3. Choose a place to save this group of pictures:"));
	int bw = ui_text_w(_("Browse..."), 0) + 24;
	if (bw < 80)
		bw = 80;
	n_dir = ui_add(win, UI_EDIT, ix, y + 128, WIN_W - ix - 22 - bw - 8, 21, "");
	n_dir->on_change = dir_changed;
	n_browse = ui_add(win, UI_BUTTON, WIN_W - 22 - bw, y + 127, bw, 23, _("Browse..."));
	n_browse->on_change = browse_clicked;
	n_example = ui_add(win, UI_LABEL, ix, y + 162, WIN_W - ix - 22, 32, "");
	n_delete = ui_add(win, UI_CHECK, ix, y + 206, WIN_W - ix - 22, 18,
	                  _("Delete the pictures from the camera after copying them"));
	Widget *ws[] = {n_name_l, n_name, n_type_l, n_type, n_dir_l, n_dir, n_browse, n_example, n_delete};
	for (size_t i = 0; i < sizeof ws / sizeof *ws; i++)
		page_add(PG_NAME, ws[i]);
	default_dir();
	name_example();
}

/* the name page as the device has it: a camera's pictures are kept as they are (no format to choose), and can be
   deleted from it afterwards */
static void name_entered(void)
{
	int cam = device.camera, y = BODY_Y + 4;
	ui_set_text(n_dir_l, cam ? _("2. Choose a place to save this group of pictures:")
	                         : _("3. Choose a place to save this group of pictures:"));
	int dy = cam ? 0 : 54;
	n_dir_l->y = y + 54 + dy, n_dir->y = y + 74 + dy, n_browse->y = y + 73 + dy, n_example->y = y + 108 + dy;
	n_delete->y = y + 146;
	n_delete->hidden = !cam;
	n_type_l->hidden = n_type->hidden = cam;
	name_example();
	win->focus = n_name;
	ui_edit_select(n_name, 0, (int)strlen(n_name->text));
}

/* Next on the name page: the folder made, the work begun */
static void name_done(void)
{
	char name[256], msg[PATH_MAX + 300];
	trimmed_name(name, sizeof name);
	if (strchr(name, '/')) {
		ui_message(_("Scanner and Camera Wizard"), _("A name can't have a / in it. Type another name."));
		return;
	}
	if (make_dirs(n_dir->text) != 0) {
		snprintf(msg, sizeof msg, _("The folder couldn't be made:\n\n%s\n\n%s."), n_dir->text, strerror(errno));
		ui_message(_("Scanner and Camera Wizard"), msg);
		return;
	}
	snprintf(done_dir, sizeof done_dir, "%s", n_dir->text);
	ui_set_text(w_where, done_dir);
	ui_set_text(w_file, "");
	ui_set_text(w_text, "");
	w_bar->value = 0, w_bar->max = 100;
	int r = device.camera ? camera_start(done_dir, name, n_delete->value) : scan_start(done_dir, name, n_type->value == 1);
	if (r == 0)
		wizard_go(PG_WORK);
}

/* ---------- the work page ---------- */

static void work_page(void)
{
	int x = 22, y = BODY_Y + 4, ix = 40, w = WIN_W - ix - 22;
	Widget *l1 = ui_add(win, UI_LABEL, x, y, WIN_W - 2 * x, 16, _("Picture location:"));
	w_where = ui_add(win, UI_LABEL, ix, y + 20, w, 16, "");
	w_where->clip = 1;
	Widget *l2 = ui_add(win, UI_LABEL, x, y + 50, WIN_W - 2 * x, 16, _("File name:"));
	w_file = ui_add(win, UI_LABEL, ix, y + 70, w, 16, "");
	w_file->clip = 1;
	Widget *l3 = ui_add(win, UI_LABEL, x, y + 100, WIN_W - 2 * x, 16, _("Progress:"));
	w_bar = ui_add(win, UI_PROGRESS, ix, y + 120, w, 18, "");
	w_text = ui_add(win, UI_LABEL, ix, y + 146, w, 32, "");
	Widget *l4 = ui_add(win, UI_LABEL, x, BODY_BOTTOM - 18, WIN_W - 2 * x, 16, _("To stop, click Cancel."));
	Widget *ws[] = {l1, w_where, l2, w_file, l3, w_bar, w_text, l4};
	for (size_t i = 0; i < sizeof ws / sizeof *ws; i++)
		page_add(PG_WORK, ws[i]);
}

void work_status(const char *file, const char *text)
{
	if (file)
		ui_set_text(w_file, file);
	if (text)
		ui_set_text(w_text, text);
	if (page == PG_WORK)
		ui_redraw(win);
}

void work_progress(int value, int max)
{
	if (w_bar->value == value && w_bar->max == max)
		return;
	w_bar->value = value, w_bar->max = max;
	if (page == PG_WORK)
		ui_damage(w_bar);
}

/* ---------- the Finish page ---------- */

static void finish_page(void)
{
	int x = BANNER_W + 20, w = WIN_W - x - 20;
	f_body = ui_add(win, UI_LABEL, x, 96, w, 32, "");
	f_dir = ui_add(win, UI_LABEL, x, 146, w, 32, "");
	f_dir->value = 1;
	f_more = ui_add(win, UI_LABEL, x, 186, w, 80, "");
	f_open = ui_add(win, UI_CHECK, x, WIN_H - FOOTER_H - 66, w, 18, _("Open the folder"));
	f_open->value = 1;
	Widget *l = ui_add(win, UI_LABEL, x, WIN_H - FOOTER_H - 34, w, 16, _("To close this wizard, click Finish."));
	Widget *ws[] = {f_body, f_dir, f_more, f_open, l};
	for (size_t i = 0; i < sizeof ws / sizeof *ws; i++)
		page_add(PG_FINISH, ws[i]);
}

void wizard_work_done(int copied, int failed, int cancelled, const char *error)
{
	if (cancelled || (!copied && !failed)) {
		wizard_go(PG_NAME);
		return;
	}
	if (!copied) {   /* (nothing came of it: why, and the name page again to try once more) */
		char msg[1200];
		snprintf(msg, sizeof msg, "%s%s%s", device.camera ? _("The pictures couldn't be copied.") : _("The picture couldn't be scanned."),
		         error && *error ? "\n\n" : "", error ? error : "");
		wizard_go(PG_NAME);
		ui_message(_("Scanner and Camera Wizard"), msg);
		return;
	}
	char t[600], more[1200] = "";
	if (device.camera)
		snprintf(t, sizeof t, P_("%d picture was copied to:", "%d pictures were copied to:", copied), copied);
	else
		snprintf(t, sizeof t, "%s", _("The picture was scanned and saved in:"));
	ui_set_text(f_body, t);
	ui_set_text(f_dir, done_dir);
	if (failed) {
		snprintf(more, sizeof more, P_("%d picture couldn't be copied.", "%d pictures couldn't be copied.", failed), failed);
		if (error && *error)
			snprintf(more + strlen(more), sizeof more - strlen(more), "\n%s", error);
	} else if (error && *error)
		snprintf(more, sizeof more, "%s", error);
	if (!device.camera)
		snprintf(more + strlen(more), sizeof more - strlen(more), "%s%s", *more ? "\n\n" : "",
		         _("To scan another picture, click Back."));
	ui_set_text(f_more, more);
	wizard_go(PG_FINISH);
}

/* ---------- going from page to page ---------- */

static int next_of(int p)
{
	switch (p) {
	case PG_WELCOME:
		if (preselected) {   /* (once: Back from its page shows them all) */
			preselected = 0;
			return device.camera ? PG_CAMERA : PG_SCAN;
		}
		return PG_DEVICE;
	case PG_DEVICE: return device.camera ? PG_CAMERA : PG_SCAN;
	case PG_SCAN:
	case PG_CAMERA: return PG_NAME;
	case PG_NAME: return PG_WORK;
	}
	return p;
}

static int back_of(int p)
{
	switch (p) {
	case PG_DEVICE: return PG_WELCOME;
	case PG_SCAN:
	case PG_CAMERA: return PG_DEVICE;
	case PG_NAME: return device.camera ? PG_CAMERA : PG_SCAN;
	case PG_FINISH: return device.camera ? -1 : PG_SCAN;   /* (a scanner: another picture) */
	}
	return -1;
}

void wizard_update(void)
{
	int next = 1;
	switch (page) {
	case PG_DEVICE: next = devices_chosen(); break;
	case PG_SCAN: next = !scan_busy(); break;
	case PG_CAMERA: next = !camera_busy() && camera_ticked() > 0; break;
	case PG_NAME: {
		char name[256];
		trimmed_name(name, sizeof name);
		next = *name && *n_dir->text;
		break;
	}
	case PG_WORK: next = 0; break;
	}
	b_next->disabled = !next;
	b_back->disabled = back_of(page) < 0 || page == PG_WORK;
	b_cancel->disabled = page == PG_FINISH;
	ui_set_text(b_next, page == PG_FINISH ? _("Finish") : _("Next >"));
	ui_redraw(win);
}

void wizard_go(int p)
{
	if (p < 0 || p >= NPAGES)
		return;
	page = p;
	for (int k = 0; k < NPAGES; k++)
		for (int i = 0; i < npage_w[k]; i++)
			page_widgets[k][i]->hidden = k != p;
	win->focus = NULL;
	if (p == PG_DEVICE)
		devices_entered();
	else if (p == PG_NAME)
		name_entered();
	else if (p == PG_SCAN)
		scan_entered();
	else if (p == PG_CAMERA)
		camera_entered();
	else if (p == PG_FINISH)
		f_open->hidden = 0;
	if (!win->focus || win->focus->hidden)
		win->focus = b_next;
	wizard_update();
}

static void on_next(Widget *w)
{
	(void)w;
	if (b_next->disabled)
		return;
	if (page == PG_FINISH) {
		if (f_open->value && *done_dir)
			open_folder(done_dir);
		ui_quit();
		return;
	}
	if (page == PG_NAME) {
		name_done();
		return;
	}
	wizard_go(next_of(page));
}

static void on_back(Widget *w)
{
	(void)w;
	int p = back_of(page);
	if (p >= 0 && !b_back->disabled)
		wizard_go(p);
}

static void stop_everything(void)
{
	devices_cancel();
	scan_cancel();
	camera_cancel();
}

static void on_cancel(Widget *w)
{
	(void)w;
	if (page == PG_WORK) {   /* (the work stopped: its end takes us back to the name page) */
		if (device.camera)
			camera_cancel();
		else
			scan_cancel();
		return;
	}
	ui_quit();
}

static void on_close(UiWindow *uw)
{
	(void)uw;
	ui_quit();
}

static void on_signal(int sig)   /* (killed: our temporary folder cleared away all the same) */
{
	(void)sig;
	ui_quit();
}

static int unlink_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st, (void)flag, (void)ftw;
	remove(path);
	return 0;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	int r = helper_main(argc, argv);
	if (r >= 0)
		return r;
	const char *fk = getenv("DESKPAD_SCANNER_FAKE");
	fake = fk && *fk && strcmp(fk, "0") != 0;
	ssize_t len = readlink("/proc/self/exe", self_exe, sizeof self_exe - 1);
	self_exe[len > 0 ? len : 0] = 0;
	if (!*self_exe)
		snprintf(self_exe, sizeof self_exe, "%s", argv[0]);
	Device pre = {0};
	for (int i = 1; i < argc; i++) {
		if ((!strcmp(argv[i], "--scanner") || !strcmp(argv[i], "--camera")) && i + 1 < argc) {
			pre.camera = !strcmp(argv[i], "--camera");
			snprintf(pre.id, sizeof pre.id, "%s", argv[++i]);
		} else if (!strcmp(argv[i], "--name") && i + 1 < argc)
			snprintf(pre.name, sizeof pre.name, "%s", argv[++i]);
		else {
			fprintf(stderr, "usage: deskpad-scanner [--scanner <SANE device> | --camera <gPhoto2 port>] [--name <name>]\n");
			return 2;
		}
	}
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	signal(SIGHUP, on_signal);
	ui_set_class("deskpad-scanner");
	if (ui_init()) {
		fprintf(stderr, "deskpad-scanner: can't open the display\n");
		return 1;
	}
	const char *run = getenv("XDG_RUNTIME_DIR");
	snprintf(work_dir, sizeof work_dir, "%s/deskpad-scanner-XXXXXX", run && *run ? run : "/tmp");
	if (!mkdtemp(work_dir)) {
		snprintf(work_dir, sizeof work_dir, "/tmp/deskpad-scanner-XXXXXX");
		if (!mkdtemp(work_dir)) {
			fprintf(stderr, "deskpad-scanner: no temporary folder: %s\n", strerror(errno));
			return 1;
		}
	}
	if (fake)
		fake_camera_ready();
	title_font = font_open(ui_display(), "Verdana,Tahoma,DejaVu Sans,Liberation Sans:pixelsize=16:bold");
	if (!title_font)
		title_font = ui_font(1);

	win = ui_window(_("Scanner and Camera Wizard"), WIN_W, WIN_H, 1);
	if (!win)
		return 1;
	ui_window_icon_named(win, "scanner");
	ui_main_window(win);
	win->on_close = on_close;
	chrome = ui_add(win, UI_CUSTOM, 0, 0, WIN_W, WIN_H, "");
	chrome->draw = draw_chrome;

	/* Welcome: what it's for (its title is drawn, as big as it needs: the text goes below it) */
	int x = BANNER_W + 20, w = WIN_W - x - 20;
	int tl = wrapped(NULL, title_font, 0, 0, w, 0, 3, C_TEXT, _("Welcome to the Scanner and Camera Wizard"));
	int ty = 20 + tl * (font_height(title_font) + 2) + 14;
	welcome_body = ui_add(win, UI_LABEL, x, ty, w, 150,
	                      _("This wizard helps you copy pictures from a scanner or a digital camera to a folder on "
	                        "your computer.\n\nScanners are reached through SANE, and cameras through gPhoto2."));
	page_add(PG_WELCOME, welcome_body);
	Widget *l = ui_add(win, UI_LABEL, x, WIN_H - FOOTER_H - 34, w, 16, _("To continue, click Next."));
	page_add(PG_WELCOME, l);
	f_body = NULL;
	devices_page();
	scan_page();
	camera_page();
	name_page();
	work_page();
	finish_page();
	{   /* (Windows' tall Finish title can take three lines: what's under it follows) */
		int fl = wrapped(NULL, title_font, 0, 0, w, 0, 3, C_TEXT, _("Completing the Scanner and Camera Wizard"));
		int fy = 20 + fl * (font_height(title_font) + 2) + 14;
		f_body->y = fy, f_dir->y = fy + 36, f_more->y = fy + 76;
	}

	int by = WIN_H - FOOTER_H + 12, bw = 75, bh = 23;
	b_cancel = ui_add(win, UI_BUTTON, WIN_W - 12 - bw, by, bw, bh, _("Cancel"));
	b_cancel->is_cancel = 1;
	b_cancel->on_change = on_cancel;
	b_next = ui_add(win, UI_BUTTON, WIN_W - 12 - bw * 2 - 8, by, bw, bh, _("Next >"));
	b_next->is_default = 1;
	b_next->on_change = on_next;
	b_back = ui_add(win, UI_BUTTON, WIN_W - 12 - bw * 3 - 8, by, bw, bh, _("< Back"));
	b_back->on_change = on_back;

	if (*pre.id) {
		if (!*pre.name)
			snprintf(pre.name, sizeof pre.name, "%.191s", pre.id);
		devices_preselect(&pre);
		preselected = 1;
		char t[700];
		snprintf(t, sizeof t, _("This wizard helps you copy pictures from %s to a folder on your computer."), pre.name);
		ui_set_text(welcome_body, t);
	}
	devices_find();
	wizard_go(PG_WELCOME);
	ui_show(win);
	ui_run();
	quitting = 1;   /* (what's running stopped, and waited for: nothing goes on after we're gone) */
	stop_everything();
	nftw(work_dir, unlink_one, 8, FTW_DEPTH | FTW_PHYS);
	return 0;
}
