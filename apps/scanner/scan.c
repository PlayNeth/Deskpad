/* The wizard's scanner page and the scan itself. What the scanner can do is asked of it once (scanimage -A: its
 * modes, its resolutions, how big its glass is); Preview scans the whole glass at a low resolution and shows it, and
 * a frame dragged on it chooses the part to scan (given to scanimage in millimetres: -l -t -x -y). The scan goes to
 * a PNG; a JPEG is made from it afterwards by a child of ours (helper.c), so the window never waits on either. */
#define _GNU_SOURCE
#include "scanner.h"
#include "i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

enum { T_COLOUR, T_GREY, T_BW };
enum { K_NONE, K_PREVIEW, K_SCAN, K_CONVERT };

static Widget *type_r[3], *swatch, *res_c, *preview, *preview_b, *pbar, *pstatus;
static Job *opt_job, *job;
static int kind;                  /* (what job is doing) */
static char options_of[256];      /* (the scanner the options below are for) */
static char modes[3][64];         /* (its names for colour, greys, black and white) */
static int res[24], nres;
static double bed_w = 215.9, bed_h = 297.0;   /* (the glass, in millimetres: A4's width and letter's... till it says) */
static int bed_known;
static Image prev;                /* (the preview, the glass's whole area) */
static double sel[4] = {0, 0, 1, 1};   /* (the part chosen: left, top, right, bottom, as parts of the glass) */
static int drag_mode, drag_edges; /* (1 a new frame, 2 the frame moved, 3 its edges moved) */
static double drag_at[2], drag_from[4];
static char scan_target[PATH_MAX], scan_tmp[PATH_MAX], scan_err[512];

int scan_busy(void)
{
	return kind == K_PREVIEW;
}

/* ---------- what the scanner can do ---------- */

static const int usual[] = {75, 100, 150, 200, 300, 400, 600, 1200};

static void fill_res(void)
{
	char text[24][16];
	const char *items[24];
	int pick = 0;
	for (int i = 0; i < nres; i++) {
		snprintf(text[i], sizeof text[i], "%d", res[i]);
		items[i] = text[i];
		if (abs(res[i] - 300) < abs(res[pick] - 300))
			pick = i;
	}
	int was = res_c->value >= 0 && res_c->value < res_c->nitems ? atoi(res_c->items[res_c->value]) : 0;
	for (int i = 0; was && i < nres; i++)   /* (what was chosen stays chosen, where it can) */
		if (res[i] == was)
			pick = i;
	ui_set_items(res_c, items, nres);
	res_c->value = nres ? pick : -1;
}

static void default_options(void)
{
	snprintf(modes[T_COLOUR], sizeof modes[0], "Color");
	snprintf(modes[T_GREY], sizeof modes[0], "Gray");
	snprintf(modes[T_BW], sizeof modes[0], "Lineart");
	nres = 0;
	for (size_t i = 0; i < sizeof usual / sizeof *usual && usual[i] <= 600; i++)
		res[nres++] = usual[i];
	bed_w = 215.9, bed_h = 297.0, bed_known = 0;
}

/* an option's values as scanimage -A lists them: "Lineart|Gray|Color", "50..1200dpi", "0..215.9mm" (what's
   chosen now, in brackets, left off) */
static int option_values(const char *line, const char *opt, char *out, size_t n)
{
	const char *p = line;
	while (*p == ' ' || *p == '\t')
		p++;
	size_t ol = strlen(opt);
	if (strncmp(p, opt, ol) != 0 || (p[ol] != ' ' && p[ol] != '['))
		return 0;
	p += ol;
	while (*p == ' ')
		p++;
	const char *now = strstr(p, " [");   /* (a space before it: a value can have a bracket of its own, as Brother's "24bit Color[Fast]") */
	size_t len = now ? (size_t)(now - p) : strlen(p);
	while (len && p[len - 1] == ' ')
		len--;
	snprintf(out, n, "%.*s", (int)len, p);
	return 1;
}

/* the first of the scanner's modes with one of these words in its name, for kind t */
static void pick_mode(const char *list, int t, const char *const *words)
{
	char v[512], *names[16];
	int n = 0;
	snprintf(v, sizeof v, "%s", list);
	for (char *save = NULL, *m = strtok_r(v, "|", &save); m && n < 16; m = strtok_r(NULL, "|", &save))
		names[n++] = m;
	for (int w = 0; words[w]; w++)
		for (int i = 0; i < n; i++)
			if (strcasestr(names[i], words[w])) {
				snprintf(modes[t], sizeof modes[t], "%s", names[i]);
				return;
			}
}

static void options_read(int ok, const char *out, void *arg)
{
	(void)arg;
	opt_job = NULL;
	if (quitting || !ok)
		return;
	char v[512];
	for (const char *p = out; *p;) {
		size_t len = strcspn(p, "\n");
		char ln[600];
		snprintf(ln, sizeof ln, "%.*s", (int)(len < sizeof ln - 1 ? len : sizeof ln - 1), p);
		p += len + (p[len] == '\n');
		if (option_values(ln, "--mode", v, sizeof v)) {
			static const char *const colour[] = {"color", "colour", NULL}, *const grey[] = {"gray", "grey", NULL},
			                         *const bw[] = {"lineart", "binary", "black", "halftone", NULL};
			pick_mode(v, T_COLOUR, colour);
			pick_mode(v, T_GREY, grey);
			pick_mode(v, T_BW, bw);
		} else if (option_values(ln, "--resolution", v, sizeof v)) {
			int lo = 0, hi = 0, n = 0;
			char *dots = strstr(v, "..");
			if (dots) {   /* (a range: the usual resolutions in it) */
				lo = atoi(v), hi = atoi(dots + 2);
				for (size_t i = 0; i < sizeof usual / sizeof *usual; i++)
					if (usual[i] >= lo && usual[i] <= hi && n < 24)
						res[n++] = usual[i];
				if (!n && lo > 0)
					res[n++] = lo;
			} else   /* (a list of them: those) */
				for (char *q = v; *q && n < 24;) {
					int r = atoi(q);
					if (r >= 50 && r <= 9600)
						res[n++] = r;
					q += strspn(q, "0123456789");
					q += strcspn(q, "0123456789");
				}
			if (n)
				nres = n;
		} else if (option_values(ln, "-x", v, sizeof v) || option_values(ln, "-y", v, sizeof v)) {
			char *dots = strstr(v, "..");
			double hi = dots ? strtod(dots + 2, NULL) : 0;
			if (dots && hi > 10 && strstr(v, "mm")) {   /* (the glass: in millimetres, not in dots) */
				if (strstr(ln, "-x "))
					bed_w = hi;
				else
					bed_h = hi;
				bed_known = 1;
			}
		}
	}
	fill_res();
	if (wizard_page() == PG_SCAN)
		ui_redraw(win);
}

void scan_entered(void)
{
	if (strcmp(options_of, device.id) != 0) {
		job_cancel(opt_job);
		snprintf(options_of, sizeof options_of, "%s", device.id);
		default_options();
		fill_res();
		sel[0] = sel[1] = 0, sel[2] = sel[3] = 1;
		opt_job = job_run(tool_args("scanimage", "-d", device.id, "-A", NULL), NULL, NULL, 1, NULL, options_read, NULL);
	}
	pbar->hidden = kind != K_PREVIEW;
	win->focus = type_r[0]->value ? type_r[0] : type_r[1]->value ? type_r[1] : type_r[2];
}

void scan_forget(void)
{
	job_cancel(opt_job);
	if (kind == K_PREVIEW)
		job_cancel(job);
	*options_of = 0;
	free(prev.px);
	prev = (Image){0};
	ui_set_text(pstatus, "");
}

/* ---------- the preview ---------- */

static int chosen_type(void)
{
	return type_r[1]->value ? T_GREY : type_r[2]->value ? T_BW : T_COLOUR;
}

static int chosen_res(void)
{
	return res_c->value >= 0 && res_c->value < nres ? res[res_c->value] : 300;
}

/* the glass, as it's drawn: as big as fits, as wide for its height as it is */
static void bed_rect(int *x, int *y, int *w, int *h)
{
	double aw = preview->w - 12, ah = preview->h - 12, asp = prev.px ? (double)prev.w / prev.h : bed_w / bed_h;
	int bw = (int)(ah * asp), bh = (int)ah;
	if (bw > aw)
		bw = (int)aw, bh = (int)(aw / asp);
	*w = bw, *h = bh;
	*x = preview->x + (preview->w - bw) / 2, *y = preview->y + (preview->h - bh) / 2;
}

static void sel_rect(int *x0, int *y0, int *x1, int *y1)
{
	int bx, by, bw, bh;
	bed_rect(&bx, &by, &bw, &bh);
	*x0 = bx + (int)(sel[0] * bw + 0.5), *y0 = by + (int)(sel[1] * bh + 0.5);
	*x1 = bx + (int)(sel[2] * bw + 0.5) - 1, *y1 = by + (int)(sel[3] * bh + 0.5) - 1;
}

/* a line of marching-ants dashes, black on white */
static void dashed(Drawable d, int x0, int y0, int x1, int y1)
{
	line(d, x0, y0, x1, y1, C_WINDOW);
	if (y0 == y1)
		for (int x = x0; x <= x1; x += 8)
			line(d, x, y0, x + 3 < x1 ? x + 3 : x1, y0, (RGB){0, 0, 0});
	else
		for (int y = y0; y <= y1; y += 8)
			line(d, x0, y, x0, y + 3 < y1 ? y + 3 : y1, (RGB){0, 0, 0});
}

static void preview_draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_SHADOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	int bx, by, bw, bh;
	bed_rect(&bx, &by, &bw, &bh);
	fill(s->pm, bx + 2, by + 2, bw, bh, C_DKSHADOW);   /* (the glass's shadow, then the glass) */
	fill(s->pm, bx, by, bw, bh, C_WINDOW);
	if (prev.px)
		image_draw(ui_display(), s->pm, &prev, FIT_STRETCH, bx, by, bw, bh);
	else {
		const char *t = kind == K_PREVIEW ? _("Previewing...") : _("Click Preview to see the picture.");
		BFont *f = ui_font(0);
		int lh = font_height(f) + 1, tw = font_width(f, t, -1);
		if (tw <= bw - 16)
			font_draw(f, s, bx + (bw - tw) / 2, by + bh / 2 + font_ascent(f) / 2, C_GRAYTEXT, t, -1);
		else {   /* (two lines, broken at the space nearest the middle) */
			int len = (int)strlen(t), cut = -1;
			for (int i = 0; i < len; i++)
				if (t[i] == ' ' && (cut < 0 || abs(i - len / 2) < abs(cut - len / 2)))
					cut = i;
			if (cut < 0)
				cut = len;
			int w1 = font_width(f, t, cut), w2 = font_width(f, t + cut + (cut < len), -1);
			font_draw(f, s, bx + (bw - w1) / 2, by + bh / 2 - lh / 2 + font_ascent(f) / 2 - 1, C_GRAYTEXT, t, cut);
			if (cut < len)
				font_draw(f, s, bx + (bw - w2) / 2, by + bh / 2 + lh / 2 + font_ascent(f) / 2 + 1, C_GRAYTEXT, t + cut + 1, -1);
		}
	}
	int whole = sel[0] <= 0 && sel[1] <= 0 && sel[2] >= 1 && sel[3] >= 1;
	if (!prev.px && whole)
		return;
	int x0, y0, x1, y1;
	sel_rect(&x0, &y0, &x1, &y1);
	if (prev.px && !whole) {   /* (what's left out, washed pale) */
		XRenderColor pale = {0xa000, 0xa000, 0xa000, 0xa000};
		dfillrender(s->pic, PictOpOver, &pale, bx, by, bw, y0 - by);   /* (logical, as the rest is drawn) */
		dfillrender(s->pic, PictOpOver, &pale, bx, y1 + 1, bw, by + bh - y1 - 1);
		dfillrender(s->pic, PictOpOver, &pale, bx, y0, x0 - bx, y1 - y0 + 1);
		dfillrender(s->pic, PictOpOver, &pale, x1 + 1, y0, bx + bw - x1 - 1, y1 - y0 + 1);
	}
	dashed(s->pm, x0, y0, x1, y0);
	dashed(s->pm, x0, y1, x1, y1);
	dashed(s->pm, x0, y0, x0, y1);
	dashed(s->pm, x1, y0, x1, y1);
	int hx[3] = {x0, (x0 + x1) / 2, x1}, hy[3] = {y0, (y0 + y1) / 2, y1};
	for (int a = 0; a < 3; a++)   /* (the handles: the corners and the middles of the sides) */
		for (int b = 0; b < 3; b++)
			if (a != 1 || b != 1) {
				fill(s->pm, hx[a] - 3, hy[b] - 3, 7, 7, C_WINDOW);
				fill(s->pm, hx[a] - 2, hy[b] - 2, 5, 5, (RGB){0, 0, 0});
			}
}

static double clampd(double v, double lo, double hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int preview_event(Widget *w, XEvent *e)
{
	if (kind == K_PREVIEW)
		return 1;
	int bx, by, bw, bh;
	bed_rect(&bx, &by, &bw, &bh);
	if (bw < 4 || bh < 4)
		return 1;
	int ex = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, ey = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y;
	double fx = clampd((double)(ex - bx) / bw, 0, 1), fy = clampd((double)(ey - by) / bh, 0, 1);
	if (e->type == ButtonPress) {
		if (e->xbutton.button != Button1)
			return 0;
		int x0, y0, x1, y1, near = 5;
		sel_rect(&x0, &y0, &x1, &y1);
		int inx = ex >= x0 - near && ex <= x1 + near, iny = ey >= y0 - near && ey <= y1 + near;
		drag_edges = 0;
		if (iny && abs(ex - x0) <= near)
			drag_edges |= 1;
		else if (iny && abs(ex - x1) <= near)
			drag_edges |= 4;
		if (inx && abs(ey - y0) <= near)
			drag_edges |= 2;
		else if (inx && abs(ey - y1) <= near)
			drag_edges |= 8;
		int whole = sel[0] <= 0 && sel[1] <= 0 && sel[2] >= 1 && sel[3] >= 1;
		memcpy(drag_from, sel, sizeof sel);
		drag_at[0] = fx, drag_at[1] = fy;
		if (drag_edges && !whole)
			drag_mode = 3;
		else if (ex > x0 && ex < x1 && ey > y0 && ey < y1 && !whole)
			drag_mode = 2;
		else {   /* (a new frame, from here) */
			drag_mode = 1;
			sel[0] = sel[2] = fx, sel[1] = sel[3] = fy;
		}
		ui_damage(w);
		return 1;
	}
	if (e->type == MotionNotify && drag_mode) {
		if (drag_mode == 1) {
			sel[0] = drag_at[0] < fx ? drag_at[0] : fx, sel[2] = drag_at[0] < fx ? fx : drag_at[0];
			sel[1] = drag_at[1] < fy ? drag_at[1] : fy, sel[3] = drag_at[1] < fy ? fy : drag_at[1];
		} else if (drag_mode == 2) {
			double dx = fx - drag_at[0], dy = fy - drag_at[1], ww = drag_from[2] - drag_from[0], hh = drag_from[3] - drag_from[1];
			sel[0] = clampd(drag_from[0] + dx, 0, 1 - ww), sel[2] = sel[0] + ww;
			sel[1] = clampd(drag_from[1] + dy, 0, 1 - hh), sel[3] = sel[1] + hh;
		} else {
			memcpy(sel, drag_from, sizeof sel);
			if (drag_edges & 1)
				sel[0] = fx;
			if (drag_edges & 4)
				sel[2] = fx;
			if (drag_edges & 2)
				sel[1] = fy;
			if (drag_edges & 8)
				sel[3] = fy;
			if (sel[0] > sel[2]) {
				double t = sel[0];
				sel[0] = sel[2], sel[2] = t;
			}
			if (sel[1] > sel[3]) {
				double t = sel[1];
				sel[1] = sel[3], sel[3] = t;
			}
		}
		ui_damage(w);
		return 1;
	}
	if (e->type == ButtonRelease && drag_mode) {
		drag_mode = 0;
		if ((sel[2] - sel[0]) * bw < 6 || (sel[3] - sel[1]) * bh < 6)   /* (a click, not a frame: all of it again) */
			sel[0] = sel[1] = 0, sel[2] = sel[3] = 1;
		ui_damage(w);
		return 1;
	}
	return 0;
}

/* "Progress: 42.7%", as scanimage -p says it */
static int progress_of(const char *line)
{
	if (strncmp(line, "Progress:", 9) != 0)
		return -1;
	double v = strtod(line + 9, NULL);
	return (int)(clampd(v, 0, 100) * 10);
}

static void preview_line(const char *line, void *arg)
{
	(void)arg;
	int v = progress_of(line);
	if (v >= 0 && !quitting && (pbar->value != v || pbar->max != 1000)) {
		pbar->value = v, pbar->max = 1000;
		if (wizard_page() == PG_SCAN)
			ui_damage(pbar);
	}
}

static void preview_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job && job_cancelled(job);   /* (stopped for another scanner: nothing went wrong) */
	job = NULL;
	kind = K_NONE;
	if (quitting)
		return;
	char path[PATH_MAX], err[512];
	snprintf(path, sizeof path, "%s/preview.png", work_dir);
	Image img = {0};
	if (ok && image_load(path, &img) == 0) {
		free(prev.px);
		prev = img;
		sel[0] = sel[1] = 0, sel[2] = sel[3] = 1;
		ui_set_text(pstatus, _("Drag a frame round the part you want to scan."));
	} else if (!cancelled && !strcmp(options_of, device.id)) {
		tool_error(out, err, sizeof err);
		char t[700];
		snprintf(t, sizeof t, "%s%s%s", _("The preview couldn't be made."), *err ? " " : "", err);
		ui_set_text(pstatus, t);
	}
	unlink(path);
	pbar->hidden = 1;
	preview_b->disabled = 0;
	pstatus->w += pstatus->x - pbar->x;
	pstatus->x = pbar->x;
	if (wizard_page() == PG_SCAN)
		wizard_update();
}

static void preview_clicked(Widget *w)
{
	(void)w;
	if (job)
		return;
	char path[PATH_MAX], r[16];
	snprintf(path, sizeof path, "%s/preview.png", work_dir);
	int low = nres ? res[0] : 75;   /* (the lowest it has from 50 on, no more than 100 where it can) */
	for (int i = 0; i < nres; i++)
		if (res[i] >= 50 && res[i] <= 100) {
			low = res[i];
			break;
		}
	snprintf(r, sizeof r, "%d", low);
	job = job_run(tool_args("scanimage", "-d", device.id, "--mode", modes[chosen_type()], "--resolution", r,
	                        "--format=png", "-o", path, "-p", NULL), NULL, NULL, 0, preview_line, preview_done, NULL);
	if (!job) {
		ui_set_text(pstatus, _("The preview couldn't be made."));
		ui_redraw(win);
		return;
	}
	kind = K_PREVIEW;
	free(prev.px);
	prev = (Image){0};
	pbar->value = 0, pbar->max = 1000, pbar->hidden = 0;
	preview_b->disabled = 1;
	if (pstatus->x == pbar->x)   /* (beside the bar, while it's there) */
		pstatus->x += pbar->w + 8, pstatus->w -= pbar->w + 8;
	ui_set_text(pstatus, "");
	wizard_update();
}

/* ---------- the little pictures beside the kinds ---------- */

static void swatch_draw(Widget *w, Surface *s)
{
	for (int k = 0; k < 3; k++) {
		int x = w->x, y = type_r[k]->y + type_r[k]->h / 2 - 12;
		fill(s->pm, x, y, 24, 24, C_WINDOW);
		bevel(s->pm, x - 1, y - 1, 26, 26, BEVEL_THIN_IN);
		if (k == T_BW) {   /* (a page of text) */
			for (int r = 0; r < 5; r++)
				fill(s->pm, x + 4, y + 4 + r * 4, r == 4 ? 9 : 16, 2, (RGB){0, 0, 0});
			continue;
		}
		for (int r = 0; r < 14; r++) {   /* (a sky, a sun, a hill: in colour or in greys) */
			RGB c = {(unsigned char)(70 + r * 9), (unsigned char)(130 + r * 6), (unsigned char)(220 + r * 2)};
			if (k == T_GREY) {
				unsigned char g = (unsigned char)((c.r * 30 + c.g * 59 + c.b * 11) / 100);
				c = (RGB){g, g, g};
			}
			fill(s->pm, x, y + r, 24, 1, c);
		}
		RGB sun = k == T_GREY ? (RGB){220, 220, 220} : (RGB){255, 210, 40};
		RGB hill = k == T_GREY ? (RGB){100, 100, 100} : (RGB){60, 140, 60};
		fill(s->pm, x + 15, y + 3, 5, 5, sun);
		for (int r = 0; r < 10; r++)
			fill(s->pm, x, y + 14 + r, 24, 1, hill);
		for (int r = 0; r < 4; r++)
			fill(s->pm, x + 3 + r, y + 10 + 3 - r, 12 - 2 * r, 1, hill);
	}
}

static void type_changed(Widget *w)
{
	(void)w;
	ui_redraw(win);
}

void scan_page(void)
{
	int x = 22, y = BODY_Y + 4, lw = 240;
	Widget *l = ui_add(win, UI_LABEL, x, y, lw, 32, _("What kind of picture do you want to scan?"));
	static const char *const names[3] = {N_("Colour picture"), N_("Greyscale picture"), N_("Black and white picture or text")};
	for (int k = 0; k < 3; k++) {
		type_r[k] = ui_add(win, UI_RADIO, x + 34, y + 40 + k * 32, lw - 34, 18, _(names[k]));
		type_r[k]->group = 1;
		type_r[k]->on_change = type_changed;
	}
	type_r[0]->value = 1;
	swatch = ui_add(win, UI_CUSTOM, x, y + 36, 24, 3 * 32, "");
	swatch->draw = swatch_draw;
	Widget *rl = ui_add(win, UI_LABEL, x, y + 147, 120, 16, _("Resolution (DPI):"));
	int rw = ui_text_w(_("Resolution (DPI):"), 0) + 10;
	if (rw < 110)
		rw = 110;
	rl->w = rw - 4;
	res_c = ui_add(win, UI_COMBO, x + rw, y + 144, 80, 21, "");
	Widget *note = ui_add(win, UI_LABEL, x, y + 178, lw, 48,
	                      _("Higher resolutions make sharper pictures, but larger files that take longer to scan."));
	int px = x + lw + 20, pw = WIN_W - 22 - px;
	preview = ui_add(win, UI_CUSTOM, px, y, pw, 226, "");
	preview->draw = preview_draw;
	preview->event = preview_event;
	preview->keep_ltr = 1;   /* (the glass, the picture on it and the part chosen, as the scanner has them) */
	int bw = ui_text_w(_("Preview"), 0) + 24;
	if (bw < 75)
		bw = 75;
	preview_b = ui_add(win, UI_BUTTON, px + pw - bw, y + 233, bw, 23, _("Preview"));
	preview_b->on_change = preview_clicked;
	pbar = ui_add(win, UI_PROGRESS, px, y + 236, 80, 17, "");
	pbar->hidden = 1;
	pstatus = ui_add(win, UI_LABEL, px, y + 236, pw - bw - 8, 48, "");
	Widget *ws[] = {l, type_r[0], type_r[1], type_r[2], swatch, rl, res_c, note, preview, preview_b, pbar, pstatus};
	for (size_t i = 0; i < sizeof ws / sizeof *ws; i++)
		page_add(PG_SCAN, ws[i]);
	default_options();
	fill_res();
}

/* ---------- the scan ---------- */

static void scan_done(int ok, const char *out, void *arg);

static void scan_line(const char *line, void *arg)
{
	(void)arg;
	int v = progress_of(line);
	if (v >= 0 && !quitting)
		work_progress(v, 1000);
}

static void convert_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = kind == K_NONE;
	job = NULL;
	kind = K_NONE;
	unlink(scan_tmp);
	if (!ok || cancelled)
		unlink(scan_target);
	if (quitting)
		return;
	if (!ok || cancelled) {
		tool_error(out, scan_err, sizeof scan_err);
		wizard_work_done(0, cancelled ? 0 : 1, cancelled, scan_err);
		return;
	}
	wizard_work_done(1, 0, 0, NULL);
}

static void scan_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = kind == K_NONE;
	job = NULL;
	if (quitting) {
		kind = K_NONE;
		unlink(scan_tmp);
		unlink(scan_target);
		return;
	}
	if (!ok || cancelled) {
		kind = K_NONE;
		unlink(*scan_tmp ? scan_tmp : scan_target);
		tool_error(out, scan_err, sizeof scan_err);
		wizard_work_done(0, cancelled ? 0 : 1, cancelled, scan_err);
		return;
	}
	if (!*scan_tmp) {   /* (a PNG: it's where it's going already) */
		kind = K_NONE;
		wizard_work_done(1, 0, 0, NULL);
		return;
	}
	work_progress(0, 0);
	work_status(NULL, _("Saving the picture..."));
	char **a = calloc(5, sizeof *a);
	if (a)
		a[0] = strdup(self_exe), a[1] = strdup("--to-jpeg"), a[2] = strdup(scan_tmp), a[3] = strdup(scan_target);
	job = job_run(a, NULL, NULL, 0, NULL, convert_done, NULL);
	kind = job ? K_CONVERT : K_NONE;
	if (!job) {
		unlink(scan_tmp);
		wizard_work_done(0, 1, 0, NULL);
	}
}

int scan_start(const char *dir, const char *name, int jpeg)
{
	if (job)
		return -1;
	if (opt_job) {   /* (still being asked what it can do: asked again when its page is next shown) */
		job_cancel(opt_job);
		*options_of = 0;
	}
	int next = 1;
	numbered_name(dir, name, jpeg ? "jpg" : "png", &next, scan_target, sizeof scan_target);
	if (jpeg)
		snprintf(scan_tmp, sizeof scan_tmp, "%s/scan.png", work_dir);
	else
		*scan_tmp = 0;
	char r[16], l[32], t[32], w[32], h[32];
	snprintf(r, sizeof r, "%d", chosen_res());
	char **a = tool_args("scanimage", "-d", device.id, "--mode", modes[chosen_type()], "--resolution", r, "--format=png",
	                     "-o", jpeg ? scan_tmp : scan_target, "-p", NULL);
	int whole = sel[0] <= 0 && sel[1] <= 0 && sel[2] >= 1 && sel[3] >= 1;
	if (!whole) {   /* (the part chosen, in millimetres from the glass's corner) */
		snprintf(l, sizeof l, "%.2f", sel[0] * bed_w);
		snprintf(t, sizeof t, "%.2f", sel[1] * bed_h);
		snprintf(w, sizeof w, "%.2f", (sel[2] - sel[0]) * bed_w);
		snprintf(h, sizeof h, "%.2f", (sel[3] - sel[1]) * bed_h);
		a = args_more(a, "-l", l, "-t", t, "-x", w, "-y", h, NULL);
	}
	job = job_run(a, NULL, NULL, 0, scan_line, scan_done, NULL);
	if (!job) {
		ui_message(_("Scanner and Camera Wizard"), _("The scan couldn't be started."));
		return -1;
	}
	kind = K_SCAN;
	const char *base = strrchr(scan_target, '/');
	work_progress(0, 1000);
	work_status(base ? base + 1 : scan_target, _("Scanning..."));
	return 0;
}

void scan_cancel(void)
{
	job_cancel(opt_job);
	if (job) {
		kind = K_NONE;   /* (its end, when it comes, is a cancelled one) */
		job_cancel(job);
	}
	if (quitting) {
		job_wait(&opt_job, 3000);
		job_wait(&job, 3000);
	}
}
