/* Printing (see print.h): the Print box, Print Preview, PDFs, and Page Setup's page. The printers are CUPS', asked and
 * told with its own commands (lpstat, lp); what's sent to them is the same PDF that can be kept. */
#include "print.h"
#include "tools.h"
#include "../../common/browse.h"
#include "../../common/config.h"
#include "../../common/i18n.h"
#include "../../common/job.h"
#include "util.h"

#include <X11/keysym.h>
#include <langinfo.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const PaperSize paper_sizes[] = {{"A4", 595.3, 841.9}, {"Letter", 612, 792}, {"Legal", 612, 1008}, {"Tabloid", 792, 1224}, {"Executive", 522, 756}, {"A3", 841.9, 1190.6}, {"A5", 419.5, 595.3},
	{"A6", 297.6, 419.5}, {"B4", 708.7, 1000.6}, {"B5", 498.9, 708.7}};
const int npaper_sizes = sizeof paper_sizes / sizeof *paper_sizes;

int paper_size_of(double w, double h)
{
	for (int i = 0; i < npaper_sizes; i++)
		if (fabs(paper_sizes[i].w - w) < 3 && fabs(paper_sizes[i].h - h) < 3)
			return i;
	return -1;
}

/* ---------- a PDF, sent or kept ---------- */

static const Prints *now;        /* (what the windows open are about) */
static UiWindow *owner_win;

static int make_pdf(const Prints *j, const char *path, const char *which, int *made)   /* (which: a mark for each page, NULL: all) */
{
	int n = j->pages(), k = 0;
	if (j->make) {
		for (int i = 0; i < n; i++)
			k += !which || which[i];
		if (made)
			*made = k;
		return j->make(path, which);
	}
	Paper *p = paper_pdf(path, j->title, j->program);
	if (!p)
		return -1;
	for (int i = 0; i < n; i++) {
		double w, h;
		if (which && !which[i])
			continue;
		j->size(i, &w, &h);
		paper_page(p, w, h);
		j->draw(p, i);
		k++;
	}
	if (made)
		*made = k;
	return paper_done(p);
}

static void sent(int ok, const char *out, void *arg)
{
	char t[700];
	unlink(arg), free(arg);
	if (ok)
		return;
	snprintf(t, sizeof t, _("The document couldn't be printed.\n%.500s"), out ? out : "");
	ui_message(_("Print"), t);
}

static void send(const Prints *j, const char *printer, int copies, int sides, int collate, const char *which)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char path[PATH_MAX], n[16];
	snprintf(path, sizeof path, "%s/deskpad-print-XXXXXX", dir && *dir ? dir : "/tmp");
	int fd = mkstemp(path), made = 0;
	if (fd >= 0)
		close(fd);
	if (fd < 0 || make_pdf(j, path, which, &made) != 0 || !made) {
		if (fd >= 0)
			unlink(path);
		ui_message(_("Print"), fd >= 0 && !made ? _("There's nothing to print.") : _("There's no room for the pages to be made ready."));
		return;
	}
	double w, h;
	char media[64];
	j->size(0, &w, &h);
	int s = paper_size_of(w < h ? w : h, w < h ? h : w), k = 0;
	char **v = calloc(20, sizeof *v);
	snprintf(n, sizeof n, "%d", copies);
	v[k++] = strdup("lp");
	if (printer && *printer)
		v[k++] = strdup("-d"), v[k++] = strdup(printer);
	v[k++] = strdup("-n"), v[k++] = strdup(n), v[k++] = strdup("-t"), v[k++] = strdup(j->title);
	if (s >= 0) {
		snprintf(media, sizeof media, "media=%s", paper_sizes[s].name);
		v[k++] = strdup("-o"), v[k++] = strdup(media);
	}
	v[k++] = strdup("-o"), v[k++] = strdup(!sides ? "sides=one-sided" : w > h ? "sides=two-sided-short-edge" : "sides=two-sided-long-edge");
	if (copies > 1)
		v[k++] = strdup("-o"), v[k++] = strdup(collate ? "collate=true" : "collate=false");
	v[k++] = strdup("--"), v[k++] = strdup(path);
	job_run(v, NULL, NULL, 0, NULL, sent, strdup(path));
}

static void pdf_named(const char *path, int type)
{
	(void)type;
	if (!path || !*path || !now)
		return;
	if (make_pdf(now, path, NULL, NULL) != 0) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be saved."), path);
		ui_message(now->program, t);
	}
}

void print_pdf(UiWindow *owner, const Prints *j, const char *start, const char *name)
{
	char n[NAME_MAX + 8], dir[PATH_MAX];
	const char *types[] = {_("PDF Document (*.pdf)")};
	static const char *const exts[] = {".pdf"};
	if (file_dialog_open())
		return;
	now = j, owner_win = owner;
	if (!start || !*start) {
		if (!config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		start = dir;
	}
	snprintf(n, sizeof n, "%.250s", name && *name ? name : j->title);
	char *dot = strrchr(n, '.');
	if (dot && dot > n && strlen(dot) < 6)
		*dot = 0;
	strncat(n, ".pdf", sizeof n - strlen(n) - 1);
	file_dialog_set_title(_("Save as PDF"));
	file_save_as(owner, start, n, types, exts, 1, 0, pdf_named);
}

/* ---------- the printers ---------- */

static struct { char name[128]; } printer[64];
static int nprinter, usual = -1, asked, straight;   /* (asked: 1 being found, 2 known; straight: printed as soon as they are) */
static UiWindow *box;
static Widget *who_c, *all_r, *here_r, *some_r, *some_e, *copies_e, *collate_c, *sides_c, *ok_b, *told_l;

static void who_shows(void)
{
	const char *items[66];
	if (!box)
		return;
	for (int i = 0; i < nprinter; i++)
		items[i] = printer[i].name;
	items[nprinter] = _("PDF file...");
	ui_set_items(who_c, items, nprinter + 1);
	who_c->value = usual >= 0 ? usual : nprinter ? 0 : nprinter;
	ui_set_text(told_l, asked == 1 ? _("Looking for printers...") : nprinter ? "" : _("No printer is set up: add one in Control Panel > Printers."));
	ui_redraw(box);
}

static void known(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	nprinter = 0, usual = -1, asked = 2;
	char def[128] = "";
	const char *mark = "system default destination: ";
	for (const char *p = out ? out : ""; *p;) {
		size_t l = strcspn(p, "\n");
		if (!strncmp(p, mark, strlen(mark)))
			setf(def, sizeof def, "%.*s", (int)(l - strlen(mark)), p + strlen(mark));
		else if (l && l < sizeof printer->name && !memchr(p, ' ', l) && nprinter < 64)
			snprintf(printer[nprinter++].name, sizeof printer->name, "%.*s", (int)l, p);
		p += l + (p[l] != 0);
	}
	for (int i = 0; i < nprinter; i++)
		usual = !strcmp(printer[i].name, def) ? i : usual;
	who_shows();
	if (straight && now) {
		straight = 0;
		if (nprinter)
			send(now, printer[usual < 0 ? 0 : usual].name, 1, 0, 1, NULL);
		else
			print_dialog(owner_win, now);
	}
}

static void find_printers(void)
{
	char **v = calloc(4, sizeof *v);
	asked = 1;
	v[0] = strdup("sh"), v[1] = strdup("-c"), v[2] = strdup("command -v lpstat >/dev/null || exit 0; timeout 5 lpstat -e 2>/dev/null; timeout 5 lpstat -d 2>/dev/null; exit 0");
	if (!job_run(v, NULL, NULL, 1, NULL, known, NULL))
		known(0, "", NULL);
}

/* ---------- the Print box ---------- */

static char *pages_of(const char *s, int n)   /* ("1-3, 5": a mark for each; NULL: it can't be read) */
{
	char *m = calloc((size_t)n + 1, 1);
	int any = 0;
	for (const char *p = s; m && *p;) {
		if (strchr(" ,;", *p)) {
			p++;
			continue;
		}
		char *e;
		long a = strtol(p, &e, 10), z = a;
		if (e == p && *p != '-')
			goto bad;
		a = e == p ? 1 : a, p = e;
		while (*p == ' ') p++;
		if (*p == '-') {
			for (p++; *p == ' '; p++)
				;
			z = strtol(p, &e, 10), z = e == p ? n : z, p = e;
		}
		if (a < 1 || z < a)
			goto bad;
		for (long i = a; i <= z && i <= n; i++)
			m[i - 1] = 1, any = 1;
	}
	if (any)
		return m;
bad:
	free(m);
	return NULL;
}

static void box_gone(UiWindow *w) { (void)w, box = NULL; }
static void box_no(Widget *w) { ui_close(w->win); }

static void box_ok(Widget *w)
{
	(void)w;
	const Prints *j = now;
	int n = j->pages(), copies = atoi(copies_e->text), here = j->here ? j->here() : 0;
	char *which = NULL;
	if (some_r->value && !(which = pages_of(some_e->text, n))) {
		char t[200];
		snprintf(t, sizeof t, _("Write which pages, as in 1-3, 5. The document has %d."), n);
		ui_message(_("Print"), t);
		return;
	}
	if (here_r->value && (which = calloc((size_t)n + 1, 1)) && n)
		which[here < n ? here : n - 1] = 1;
	if (who_c->value == nprinter) {
		ui_close(box);
		print_pdf(owner_win, j, NULL, NULL);
	} else {
		char name[128];
		setf(name, sizeof name, "%s", printer[who_c->value].name);
		send(j, name, copies < 1 ? 1 : copies > 999 ? 999 : copies, sides_c->value, collate_c->value, which);
		ui_close(box);
	}
	free(which);
}

static void some_typed(Widget *w)
{
	(void)w;
	if (!some_r->value)
		all_r->value = here_r->value = 0, some_r->value = 1, ui_redraw(box);
}

void print_dialog(UiWindow *owner, const Prints *j)
{
	enum { W = 384, H = 300 };
	now = j, owner_win = owner;
	if (box) {
		XRaiseWindow(ui_display(), box->xwin);
		return;
	}
	if (!(box = ui_window(_("Print"), W, H, 1)))
		return;
	box->on_destroy = box_gone;
	ui_window_icon_named(box, "document-print");
	ui_add(box, UI_GROUP, 12, 10, W - 24, 66, _("Printer"));
	who_c = ui_add(box, UI_COMBO, 24, 29, W - 48, 21, "");
	told_l = ui_add(box, UI_LABEL, 24, 54, W - 48, 16, "");
	told_l->clip = 1;
	ui_add(box, UI_GROUP, 12, 84, W - 24, 92, _("Pages"));
	all_r = ui_add(box, UI_RADIO, 24, 102, W - 48, 18, _("All"));
	here_r = ui_add(box, UI_RADIO, 24, 124, W - 48, 18, _("The page I'm on"));
	int lw = ui_text_w(_("These:"), 0) + 28;
	some_r = ui_add(box, UI_RADIO, 24, 146, lw, 18, _("These:"));
	some_e = ui_add(box, UI_EDIT, 24 + lw, 145, 110, 21, "");
	some_e->hint = "1-3, 5", some_e->on_change = some_typed;
	all_r->group = here_r->group = some_r->group = 1, all_r->value = 1;
	ui_add(box, UI_GROUP, 12, 184, W - 24, 68, _("Copies"));
	int cw = ui_text_w(_("Number of copies:"), 0) + 8;
	ui_add(box, UI_LABEL, 24, 206, cw, 16, _("Number of copies:"));
	copies_e = ui_add(box, UI_EDIT, 24 + cw, 203, 44, 21, "1");
	collate_c = ui_add(box, UI_CHECK, 24 + cw + 60, 204, W - 48 - cw - 60, 18, _("Each copy together"));
	collate_c->value = 1;
	sides_c = ui_add(box, UI_CHECK, 24, 228, W - 48, 18, _("On both sides of the paper"));
	ok_b = ui_add(box, UI_BUTTON, W - 12 - 75 * 2 - 6, H - 35, 75, 23, _("OK"));
	ok_b->on_change = box_ok, ok_b->is_default = 1;
	Widget *b = ui_add(box, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	b->on_change = box_no, b->is_cancel = 1;
	XSetTransientForHint(ui_display(), box->xwin, owner->xwin);
	who_shows();
	if (asked != 1)
		find_printers(), who_shows();
	ui_show(box);
}

void print_now(UiWindow *owner, const Prints *j)
{
	now = j, owner_win = owner, straight = 1;
	if (asked != 1)
		find_printers();
}

/* ---------- Print Preview ---------- */

static UiWindow *look;
static Widget *sheet_w, *back_b, *on_b, *at_l;
static int at, count, whole = 1;      /* (whole: the page fits the window; else at its size) */
static UiBar vb, hb;
enum { TOP = 37 };

static void look_layout(UiWindow *w)
{
	sheet_w->x = 0, sheet_w->y = TOP, sheet_w->w = w->w, sheet_w->h = w->h - TOP;
	at_l->w = w->w - at_l->x - 90;
}

static void look_state(void)
{
	char t[80];
	count = now->pages();
	at = at >= count ? count - 1 : at, at = at < 0 ? 0 : at;
	snprintf(t, sizeof t, count ? _("Page %d of %d") : _("Nothing to print"), at + 1, count);
	ui_set_text(at_l, t);
	back_b->disabled = at <= 0, on_b->disabled = at >= count - 1;
	ui_redraw(look);
}

static double look_scale(double w, double h)
{
	double a = (sheet_w->w - 40) / w, b = (sheet_w->h - 36) / h;
	return whole ? a < b ? a : b : 96 / 72.0 * 1.25;
}

static void look_draw(Widget *wd, Surface *s)
{
	double w, h;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_SHADOW);
	if (!count)
		return;
	now->size(at, &w, &h);
	double k = look_scale(w, h);
	int pw = (int)(w * k + 0.5), ph = (int)(h * k + 0.5), vis_w = wd->w - (whole ? 0 : UI_SCROLL_W), vis_h = wd->h - (whole ? 0 : UI_SCROLL_W);
	int x = wd->x + (vis_w - pw) / 2, y = wd->y + (vis_h - ph) / 2;
	if (!whole) {
		vb.total = ph + 32, vb.vis = vis_h, vb.line = 40, hb.total = pw + 32, hb.vis = vis_w, hb.line = 40;
		ui_bar_clamp(&vb), ui_bar_clamp(&hb);
		if (pw + 32 > vis_w) x = wd->x + 16 - hb.first;
		if (ph + 32 > vis_h) y = wd->y + 16 - vb.first;
	}
	draw_clip(s, wd->x, wd->y, vis_w, vis_h);
	fill(s->pm, x + 3, y + 3, pw + 1, ph + 1, (RGB){64, 64, 64}), fill(s->pm, x - 1, y - 1, pw + 2, ph + 2, C_DKSHADOW), fill(s->pm, x, y, pw, ph, (RGB){255, 255, 255});
	draw_unclip(s);
	Surface page = {0};   /* (the page on its own, so that it can clip what it draws) */
	surface_ensure(&page, pw, ph);
	draw_clip_suspend(&page);   /* (the window's redraw has one, in its own places) */
	fill(page.pm, 0, 0, pw, ph, (RGB){255, 255, 255});
	Paper *p = paper_screen(&page, 0, 0, k);
	now->draw(p, at);
	paper_free(p);
	draw_clip_resume(s);
	int x0 = x < wd->x ? wd->x : x, y0 = y < wd->y ? wd->y : y, x1 = x + pw > wd->x + vis_w ? wd->x + vis_w : x + pw, y1 = y + ph > wd->y + vis_h ? wd->y + vis_h : y + ph;
	if (x1 > x0 && y1 > y0) {
		draw_upright_begin(s, x0, y0, x1 - x0, y1 - y0);
		dcopy(page.pm, s->pm, draw_gc(), x0 - x, y0 - y, x1 - x0, y1 - y0, x0, y0);
		draw_upright(s, x0, y0, x1 - x0, y1 - y0);
	}
	surface_free(&page);
	if (!whole) {
		ui_scrollbar(s->pm, wd->x + vis_w, wd->y, vis_h, vb.first, vb.vis, vb.total);
		ui_hscrollbar(s->pm, wd->x, wd->y + vis_h, vis_w, hb.first, hb.vis, hb.total);
		fill(s->pm, wd->x + vis_w, wd->y + vis_h, UI_SCROLL_W, UI_SCROLL_W, C_FACE);
	}
}

static void look_go(int n)
{
	int was = at;
	at = n < 0 ? 0 : n >= count ? count - 1 : n;
	if (at != was)
		vb.first = 0, look_state();
}

static void look_zoom(int x, int y)   /* (closer, where it was clicked) */
{
	double w, h;
	if (!count)
		return;
	now->size(at, &w, &h);
	double k = look_scale(w, h), px = (x - sheet_w->x - (sheet_w->w - w * k) / 2) / k, py = (y - sheet_w->y - (sheet_w->h - h * k) / 2) / k;
	whole = !whole;
	if (!whole) {
		k = look_scale(w, h);
		hb.first = (int)(px * k) + 16 - sheet_w->w / 2, vb.first = (int)(py * k) + 16 - sheet_w->h / 2;
		hb.first = hb.first < 0 ? 0 : hb.first, vb.first = vb.first < 0 ? 0 : vb.first;
	}
	ui_damage(sheet_w);
}

static int look_event(Widget *wd, XEvent *e)
{
	static int held;
	if (e->type == ButtonPress) {
		int b = (int)e->xbutton.button, x = e->xbutton.x, y = e->xbutton.y;
		if (b == 4 || b == 5) {
			int d = b == 4 ? -1 : 1, end = vb.total - vb.vis;
			if (whole || (d < 0 ? vb.first <= 0 : vb.first >= end))
				look_go(at + d);
			else
				vb.first += d * 80, ui_bar_clamp(&vb), ui_damage(wd);
		} else if (b == 1) {
			held = !whole && x >= wd->x + wd->w - UI_SCROLL_W ? 1 : !whole && y >= wd->y + wd->h - UI_SCROLL_W ? 2 : 0;
			if (held == 1)
				ui_bar_press(&vb, y - wd->y, wd->h - UI_SCROLL_W);
			else if (held)
				ui_bar_press(&hb, x - wd->x, wd->w - UI_SCROLL_W);
			else
				look_zoom(x, y);
		}
		return 1;
	}
	if (e->type == MotionNotify && held)
		held == 1 ? ui_bar_motion(&vb, e->xmotion.y - wd->y) : ui_bar_motion(&hb, e->xmotion.x - wd->x);
	if (e->type == ButtonRelease && held)
		ui_bar_release(held == 1 ? &vb : &hb), held = 0;
	return 1;
}

static int look_key(UiWindow *w, KeySym k, unsigned st)
{
	(void)st;
	switch (k) {
	case XK_Prior: case XK_KP_Prior: case XK_Left: case XK_Up: look_go(at - 1); return 1;
	case XK_Next: case XK_KP_Next: case XK_Right: case XK_Down: look_go(at + 1); return 1;
	case XK_Home: look_go(0); return 1;
	case XK_End: look_go(count - 1); return 1;
	case XK_Escape: ui_close(w); return 1;
	default: return 0;
	}
}

static void look_back(Widget *w) { (void)w, look_go(at - 1); }
static void look_on(Widget *w) { (void)w, look_go(at + 1); }
static void look_print(Widget *w) { (void)w, print_dialog(look, now); }
static void look_setup(Widget *w) { (void)w, now->setup(); }
static void look_gone(UiWindow *w) { (void)w, look = NULL; }

void print_preview(UiWindow *owner, const Prints *j)
{
	now = j, owner_win = owner;
	if (look) {
		XRaiseWindow(ui_display(), look->xwin);
		look_state();
		return;
	}
	int sw, sh;
	char t[300];
	ui_screen_size(&sw, &sh);
	snprintf(t, sizeof t, _("Print Preview - %.200s"), j->title);
	if (!(look = ui_window(t, sw > 900 ? 760 : sw - 60, sh > 900 ? 780 : sh - 110, 0)))
		return;
	look->on_destroy = look_gone, look->on_resize = look_layout, look->on_key = look_key;
	ui_window_icon_named(look, "document-print-preview");
	const struct { const char *t; void (*f)(Widget *); } b[] = {{_("Print..."), look_print}, {_("Page Setup..."), look_setup}, {"<", look_back}, {">", look_on}};
	int x = 8;
	for (int i = 0; i < 4; i++) {
		int bw = i > 1 ? 26 : ui_text_w(b[i].t, 0) + 24;
		if (i == 1 && !j->setup)
			continue;
		Widget *q = ui_add(look, UI_BUTTON, x, 7, bw, 23, b[i].t);
		q->on_change = b[i].f;
		if (i == 2) back_b = q;
		if (i == 3) on_b = q;
		x += bw + (i == 1 ? 14 : 4);
	}
	at_l = ui_add(look, UI_LABEL, x + 8, 11, 200, 16, "");
	sheet_w = ui_add(look, UI_CUSTOM, 0, TOP, 10, 10, "");
	sheet_w->draw = look_draw, sheet_w->event = look_event;
	vb = hb = (UiBar){.owner = sheet_w};
	at = j->here ? j->here() : 0, whole = 1;
	look_layout(look);
	look_state();
	ui_show(look);
}

void print_preview_again(void)
{
	if (look)
		look_state();
}

void print_closed(void)
{
	if (look)
		ui_close(look);
	if (box)
		ui_close(box);
	straight = 0;
}

/* ---------- Page Setup's page ---------- */

static Widget *size_c, *size_e[2], *up_r, *across_r, *edge_e[6], *mini;
static PageShape shape;
static int inches;

static double unit(void) { return inches ? 72 : 72 / 2.54; }
static void shown(char *t, size_t n, double pt)
{
	snprintf(t, n, "%.2f", pt / unit());
	char *z = t + strlen(t);
	while (z > t && z[-1] == '0')
		*--z = 0;
	if (z > t && (z[-1] == '.' || z[-1] == ','))
		*--z = 0;
	if ((z = strpbrk(t, ".,")))
		*z = *i18n_radix();
}

static double typed(const Widget *w)
{
	char t[32], *e;
	setf(t, sizeof t, "%s", w->text);
	for (char *p = t; *p; p++)
		*p = *p == ',' || *p == '.' ? *i18n_radix() : *p;
	double v = strtod(t, &e);
	return e == t || !(v >= 0) || v > 1000 ? 0 : v * unit();
}

static void mini_draw(Widget *w, Surface *s)   /* (the page, as it's being set) */
{
	PageShape p = shape;
	p.w = typed(size_e[0]), p.h = typed(size_e[1]);
	double *const m[] = {&p.left, &p.right, &p.top, &p.bottom};
	for (int i = 0; i < 4; i++)
		*m[i] = typed(edge_e[i]);
	if (p.w < 30 || p.h < 30)
		return;
	double pw = across_r->value ? p.h : p.w, ph = across_r->value ? p.w : p.h, k = fmin((w->w - 6) / pw, (w->h - 6) / ph);
	int W = (int)(pw * k), H = (int)(ph * k), x = w->x + (w->w - W) / 2, y = w->y + (w->h - H) / 2;
	int l = (int)(p.left * k), r = (int)(p.right * k), t = (int)(p.top * k), b = (int)(p.bottom * k);
	fill(s->pm, x + 3, y + 3, W, H, C_SHADOW), fill(s->pm, x, y, W, H, C_DKSHADOW), fill(s->pm, x + 1, y + 1, W - 2, H - 2, C_WINDOW);
	for (int j = y + t; j < y + H - b - 1; j += 4)
		if (W - l - r > 2)
			fill(s->pm, x + l, j, W - l - r, 1, C_SHADOW);
}

static UiSheet *shape_sheet;
static void shape_changed(Widget *w)
{
	char t[16];
	if (w == size_c && w->value >= 0 && w->value < npaper_sizes)
		for (int i = 0; i < 2; i++)
			shown(t, sizeof t, i ? paper_sizes[w->value].h : paper_sizes[w->value].w), ui_set_text(size_e[i], t);
	else if (w == size_e[0] || w == size_e[1]) {
		int k = paper_size_of(typed(size_e[0]), typed(size_e[1]));
		size_c->value = k < 0 ? npaper_sizes : k, ui_damage(size_c);
	}
	ui_damage(size_e[0]), ui_damage(size_e[1]), ui_redraw(w->win);
	ui_sheet_changed(shape_sheet);
}

void shape_page(UiSheet *s, int tab, const PageShape *p, int heads)
{
	int px, py, pw, ph, y;
	shape = *p, shape_sheet = s;
	inches = works_inches();
	ui_sheet_page_rect(s, &px, &py, &pw, &ph);
	UiWindow *w = s->win;
	const char *names[20];
	char t[16];
	for (int i = 0; i < npaper_sizes; i++)
		names[i] = paper_sizes[i].name;
	names[npaper_sizes] = _("Another size");
#define ON(x) (ui_on_page((x), s->tabs, tab))
	Widget *g;
	ON(ui_add(w, UI_GROUP, px, py, pw, 80, _("Paper")));
	ON(size_c = ui_add(w, UI_COMBO, px + 12, py + 20, 150, 21, ""));
	ui_set_items(size_c, names, npaper_sizes + 1);
	int k = paper_size_of(p->w, p->h);
	size_c->value = k < 0 ? npaper_sizes : k;
	const char *u = inches ? _("in") : _("cm");
	for (int i = 0; i < 2; i++) {
		shown(t, sizeof t, i ? p->h : p->w);
		ON(size_e[i] = ui_add(w, UI_EDIT, px + 12 + i * 72, py + 50, 52, 21, t));
		size_e[i]->on_change = shape_changed;
	}
	ON(ui_add(w, UI_LABEL, px + 70, py + 53, 12, 16, "\xc3\x97"));
	ON(ui_add(w, UI_LABEL, px + 142, py + 53, 40, 16, u));
	int rx = px + 200;
	ON(up_r = ui_add(w, UI_RADIO, rx, py + 21, pw - 210, 18, _("Upright")));
	ON(across_r = ui_add(w, UI_RADIO, rx, py + 45, pw - 210, 18, _("Sideways")));
	up_r->group = across_r->group = 77, up_r->value = !p->across, across_r->value = p->across;
	y = py + 90;
	char title[80];
	snprintf(title, sizeof title, _("Margins (%s)"), u);
	int rows = heads ? 3 : 2, gw = pw - 126;
	ON(ui_add(w, UI_GROUP, px, y, gw, rows * 28 + 26, title));
	const char *const l[] = {_("Left:"), _("Right:"), _("Top:"), _("Bottom:"), _("Header:"), _("Footer:")};
	const double v[] = {p->left, p->right, p->top, p->bottom, p->head, p->foot};
	for (int i = 0; i < 6; i++) {
		shown(t, sizeof t, v[i]);
		int cx = px + 12 + (i & 1) * (gw / 2 - 4), cy = y + 20 + i / 2 * 28;
		ON(g = ui_add(w, UI_LABEL, cx, cy + 3, gw / 2 - 72, 16, l[i]));
		ON(edge_e[i] = ui_add(w, UI_EDIT, cx + gw / 2 - 70, cy, 46, 21, t));
		edge_e[i]->on_change = shape_changed;
		g->hidden = edge_e[i]->hidden = i > 3 && !heads;
	}
	ON(mini = ui_add(w, UI_CUSTOM, px + pw - 116, y + 6, 116, rows * 28 + 22, ""));
	mini->draw = mini_draw;
	size_c->on_change = up_r->on_change = across_r->on_change = shape_changed;
#undef ON
}

int shape_read(PageShape *p)
{
	PageShape q = shape;
	double *const to[] = {&q.w, &q.h, &q.left, &q.right, &q.top, &q.bottom, &q.head, &q.foot};
	Widget *const from[] = {size_e[0], size_e[1], edge_e[0], edge_e[1], edge_e[2], edge_e[3], edge_e[4], edge_e[5]};
	for (int i = 0; i < 8; i++)
		*to[i] = typed(from[i]);
	int k = size_c->value;
	if (k >= 0 && k < npaper_sizes)
		q.w = paper_sizes[k].w, q.h = paper_sizes[k].h;
	q.across = across_r->value;
	double w = q.across ? q.h : q.w, h = q.across ? q.w : q.h;
	if (q.w < 36 || q.h < 36 || w - q.left - q.right < 36 || h - q.top - q.bottom < 36) {
		ui_message(_("Page Setup"), _("The margins leave no room on the page. Make them smaller, or the paper larger."));
		return 0;
	}
	*p = shape = q;
	return 1;
}
