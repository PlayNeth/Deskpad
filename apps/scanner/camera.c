/* The wizard's camera page and the copying. The camera's pictures are listed (gphoto2 --list-files: each with its
 * number, which gphoto2 knows it by), then their thumbnails fetched, all in one go, into our temporary folder,
 * and shown as they come, each with a tick box (all ticked to begin with). A picture can be turned round a quarter
 * at a time. Copying is a gphoto2 --get-file for each ticked one, numbered as the name page says; one turned round
 * is turned in its copy (by a child of ours, helper.c) once it's in. Deleting them from the camera afterwards: the
 * camera listed again first, as its numbers may have moved since (a picture taken or deleted meanwhile), each
 * copied one found by its name and number, then from the last number to the first, so the numbers of the ones still
 * to go stay as they were. */
#define _GNU_SOURCE
#include "scanner.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "icons.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum { CW = 122, CH = 114, BOX = 92 };

typedef struct {
	int num;               /* (gphoto2's number for it) */
	char name[128], ext[16];
	Image thumb;           /* (fitted to the box; px NULL until it's come) */
	int tick, rot;         /* (rot: quarter turns clockwise) */
} Pic;

static Widget *grid, *count_l, *rotl_b, *rotr_b, *all_b, *none_b;
static Pic *pics;
static int npics, cur = -1;
static UiBar bar = {.line = 20};
static char listed_for[256], grid_text[512];
static Job *list_job, *thumb_job, *job;
static int *thumb_of;      /* (the thumbnails asked for, in order: which picture each is) */
static int nthumb, thumb_lines;
static char thumb_dir[PATH_MAX - 32], last_thumb[256];

/* the copying */
static char dest_dir[PATH_MAX], group[256], target[PATH_MAX], copy_err[512];
static int *todo, ntodo, at, copied, failed, stopping, delete_after, next_no, *gone, ngone;
enum { C_NONE, C_GET, C_ROTATE, C_RELIST, C_DELETE };
static int step;
static int dropping;   /* (the jobs being let go of: what they bring, unwanted) */

int camera_busy(void)
{
	return list_job != NULL;
}

int camera_ticked(void)
{
	int n = 0;
	for (int i = 0; i < npics; i++)
		n += pics[i].tick;
	return n;
}

/* ---------- pictures in memory ---------- */

/* a box filter down to fit max x max (a thumbnail as big as the box needs, whatever the camera gave) */
static void fit_image(Image *img, int max)
{
	if (img->w <= max && img->h <= max)
		return;
	int nw = img->w >= img->h ? max : img->w * max / img->h, nh = img->h > img->w ? max : img->h * max / img->w;
	if (nw < 1)
		nw = 1;
	if (nh < 1)
		nh = 1;
	uint32_t *o = malloc((size_t)nw * (size_t)nh * sizeof *o);
	if (!o)
		return;
	for (int y = 0; y < nh; y++) {
		int y0 = y * img->h / nh, y1 = (y + 1) * img->h / nh;
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < nw; x++) {
			int x0 = x * img->w / nw, x1 = (x + 1) * img->w / nw;
			if (x1 <= x0)
				x1 = x0 + 1;
			unsigned a = 0, r = 0, g = 0, b = 0, n = 0;
			for (int yy = y0; yy < y1; yy++)
				for (int xx = x0; xx < x1; xx++) {
					uint32_t p = img->px[(size_t)yy * (size_t)img->w + (size_t)xx];
					a += p >> 24, r += p >> 16 & 255, g += p >> 8 & 255, b += p & 255, n++;
				}
			o[(size_t)y * (size_t)nw + (size_t)x] = (a / n) << 24 | (r / n) << 16 | (g / n) << 8 | b / n;
		}
	}
	free(img->px);
	img->px = o, img->w = nw, img->h = nh;
}

static void turn_image(Image *img, int quarters)   /* (clockwise) */
{
	quarters &= 3;
	if (!img->px || !quarters)
		return;
	int w = img->w, h = img->h, nw = quarters == 2 ? w : h, nh = quarters == 2 ? h : w;
	uint32_t *o = malloc((size_t)w * (size_t)h * sizeof *o);
	if (!o)
		return;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int nx = quarters == 1 ? h - 1 - y : quarters == 2 ? w - 1 - x : y;
			int ny = quarters == 1 ? x : quarters == 2 ? h - 1 - y : w - 1 - x;
			o[(size_t)ny * (size_t)nw + (size_t)nx] = img->px[(size_t)y * (size_t)w + (size_t)x];
		}
	free(img->px);
	img->px = o, img->w = nw, img->h = nh;
}

static void free_pics(void)
{
	for (int i = 0; i < npics; i++)
		free(pics[i].thumb.px);
	free(pics);
	pics = NULL;
	npics = 0;
	cur = -1;
	bar.first = 0;
	free(thumb_of);
	thumb_of = NULL;
	nthumb = 0;
}

static int turnable(const Pic *p)   /* (pictures we can read and write again: JPEG and PNG) */
{
	return !strcasecmp(p->ext, "jpg") || !strcasecmp(p->ext, "jpeg") || !strcasecmp(p->ext, "png");
}

/* ---------- the page ---------- */

static void show_count(void)
{
	char t[200];
	int n = camera_ticked();
	if (npics)
		snprintf(t, sizeof t, P_("%d of %d picture selected", "%d of %d pictures selected", npics), n, npics);
	else
		*t = 0;
	ui_set_text(count_l, t);
	int can = cur >= 0 && cur < npics && turnable(&pics[cur]);
	rotl_b->disabled = rotr_b->disabled = !can;
	all_b->disabled = none_b->disabled = !npics;
}

static void changed(void)
{
	show_count();
	if (wizard_page() == PG_CAMERA)
		wizard_update();
}

static void metrics(int *ix, int *iy, int *iw, int *ih, int *cols, int *off)
{
	*ix = grid->x + 2, *iy = grid->y + 2, *iw = grid->w - 4 - UI_SCROLL_W, *ih = grid->h - 4;
	*cols = *iw / CW > 0 ? *iw / CW : 1;
	*off = (*iw - *cols * CW) / 2;
	int rows = (npics + *cols - 1) / *cols;
	bar.total = rows * CH + 4, bar.vis = *ih, bar.owner = grid;
	ui_bar_clamp(&bar);
}

static void focus_rect(Drawable d, int x, int y, int w, int h)   /* (dotted, as the toolkit's) */
{
	for (int i = 0; i < w; i += 2) {
		fill(d, x + i, y, 1, 1, C_TEXT);
		fill(d, x + i, y + h - 1, 1, 1, C_TEXT);
	}
	for (int i = 0; i < h; i += 2) {
		fill(d, x, y + i, 1, 1, C_TEXT);
		fill(d, x + w - 1, y + i, 1, 1, C_TEXT);
	}
}

static void check_box(Drawable d, int x, int y, int on)
{
	fill(d, x, y, 13, 13, C_WINDOW);
	bevel(d, x, y, 13, 13, BEVEL_SUNKEN);
	if (on)
		ui_check_mark(d, x + 3, y + 3, C_TEXT);
}

static void grid_draw(Widget *w, Surface *s)
{
	int ix, iy, iw, ih, cols, off;
	metrics(&ix, &iy, &iw, &ih, &cols, &off);
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	BFont *f = ui_font(0);
	if (!npics) {
		const char *t = *grid_text ? grid_text : list_job ? _("Looking for pictures on the camera...") : "";
		int tw = font_width(f, t, -1);
		font_draw_fit(f, s, tw < iw - 16 ? ix + (iw - tw) / 2 : ix + 8, iy + 40 + font_ascent(f), iw - 16, C_GRAYTEXT, t);
	}
	draw_clip(s, ix, iy, iw, ih);
	Picture blank = icons_lookup("image-x-generic", 48);
	for (int i = 0; i < npics; i++) {
		int cx = ix + off + i % cols * CW, cy = iy + 2 + i / cols * CH - bar.first;
		if (cy + CH < iy || cy > iy + ih)
			continue;
		int bx = cx + (CW - BOX) / 2, by = cy + 2, on = i == cur;
		fill(s->pm, bx, by, BOX, BOX, C_WINDOW);
		if (pics[i].thumb.px) {
			draw_upright_begin(s, bx + 2, by + 2, BOX - 4, BOX - 4);
			image_draw(ui_display(), s->pm, &pics[i].thumb, FIT_FIT, bx + 2, by + 2, BOX - 4, BOX - 4);
			draw_upright(s, bx + 2, by + 2, BOX - 4, BOX - 4);   /* (the photo the right way round) */
		}
		else if (blank)
			icons_draw(s, blank, bx + (BOX - 48) / 2, by + (BOX - 48) / 2, 48);
		RGB edge = on ? C_SELECT : C_SHADOW;
		fill(s->pm, bx, by, BOX, 1, edge);
		fill(s->pm, bx, by + BOX - 1, BOX, 1, edge);
		fill(s->pm, bx, by, 1, BOX, edge);
		fill(s->pm, bx + BOX - 1, by, 1, BOX, edge);
		if (on) {   /* (the one selected: a thicker frame, its name highlighted) */
			fill(s->pm, bx + 1, by + 1, BOX - 2, 1, edge);
			fill(s->pm, bx + 1, by + BOX - 2, BOX - 2, 1, edge);
			fill(s->pm, bx + 1, by + 1, 1, BOX - 2, edge);
			fill(s->pm, bx + BOX - 2, by + 1, 1, BOX - 2, edge);
		}
		check_box(s->pm, bx + BOX - 18, by + 4, pics[i].tick);
		int tw = font_width(f, pics[i].name, -1), maxw = CW - 8;
		if (tw > maxw)
			tw = maxw;
		int tx = cx + (CW - tw) / 2, ty = by + BOX + 3;
		if (on) {
			fill(s->pm, tx - 2, ty - 1, tw + 4, font_height(f) + 2, C_SELECT);
			if (grid->win->focus == grid)
				focus_rect(s->pm, tx - 2, ty - 1, tw + 4, font_height(f) + 2);
		}
		font_draw_fit(f, s, tx, ty + font_ascent(f), maxw, on ? C_SELTEXT : C_TEXT, pics[i].name);
	}
	draw_unclip(s);
	ui_scrollbar(s->pm, w->x + w->w - 2 - UI_SCROLL_W, w->y + 2, ih, bar.first, bar.vis, bar.total > bar.vis ? bar.total : bar.vis);
}

static void show_item(int i)
{
	int ix, iy, iw, ih, cols, off;
	metrics(&ix, &iy, &iw, &ih, &cols, &off);
	int top = 2 + i / cols * CH;
	if (top < bar.first)
		bar.first = top - 2;
	if (top + CH > bar.first + ih)
		bar.first = top + CH - ih;
	ui_bar_clamp(&bar);
}

static void tick(int i, int on)
{
	if (i >= 0 && i < npics)
		pics[i].tick = on < 0 ? !pics[i].tick : on;
}

static int grid_event(Widget *w, XEvent *e)
{
	static int on_bar = 0, last_i = -1;
	static Time last;
	int ix, iy, iw, ih, cols, off;
	metrics(&ix, &iy, &iw, &ih, &cols, &off);
	if (e->type == ButtonPress) {
		int b = (int)e->xbutton.button, x = e->xbutton.x, y = e->xbutton.y;
		if (b == Button4 || b == Button5) {
			bar.first += b == Button4 ? -40 : 40;
			ui_bar_clamp(&bar);
			ui_damage(w);
			return 1;
		}
		if (b != Button1)
			return 0;
		if (x >= ix + iw) {
			on_bar = 1;
			ui_bar_press(&bar, y - iy, ih);
			return 1;
		}
		int col = (x - ix - off) / CW, row = (y - iy - 2 + bar.first) / CH;
		int i = x - ix - off >= 0 && col < cols && y - iy - 2 + bar.first >= 0 ? row * cols + col : -1;
		if (i < 0 || i >= npics)
			return 1;
		int cx = ix + off + col * CW, cy = iy + 2 + row * CH - bar.first, bx = cx + (CW - BOX) / 2, by = cy + 2;
		int on_box = x >= bx + BOX - 20 && x < bx + BOX - 3 && y >= by + 2 && y < by + 19;
		int dbl = i == last_i && e->xbutton.time - last < 400;
		last = e->xbutton.time, last_i = i;
		cur = i;
		if (on_box || dbl)
			tick(i, -1);
		if (dbl)
			last_i = -1;
		show_item(i);
		changed();
		ui_damage(w);
		return 1;
	}
	if (e->type == MotionNotify && on_bar) {
		ui_bar_motion(&bar, e->xmotion.y - iy);
		return 1;
	}
	if (e->type == ButtonRelease && on_bar) {
		ui_bar_release(&bar);
		on_bar = 0;
		return 1;
	}
	return 0;
}

static int grid_key(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n;
	int ix, iy, iw, ih, cols, off, i = cur < 0 ? 0 : cur;
	metrics(&ix, &iy, &iw, &ih, &cols, &off);
	if (!npics)
		return 0;
	switch (sym) {
	case XK_Left: i--; break;
	case XK_Right: i++; break;
	case XK_Up: i -= cols; break;
	case XK_Down: i += cols; break;
	case XK_Home: i = 0; break;
	case XK_End: i = npics - 1; break;
	case XK_space:
		if (cur < 0)
			cur = 0;
		tick(cur, -1);
		changed();
		ui_damage(w);
		return 1;
	case XK_a:
		if (!(state & ControlMask))
			return 0;
		for (int k = 0; k < npics; k++)
			tick(k, 1);
		changed();
		ui_damage(w);
		return 1;
	default:
		return 0;
	}
	if (i < 0)
		i = 0;
	if (i >= npics)
		i = npics - 1;
	cur = i;
	show_item(i);
	changed();
	ui_redraw(win);
	return 1;
}

static void rotate(int quarters)
{
	if (cur < 0 || cur >= npics || !turnable(&pics[cur]))
		return;
	pics[cur].rot = (pics[cur].rot + quarters) & 3;
	turn_image(&pics[cur].thumb, quarters);
	ui_damage(grid);
}

static void rotl_clicked(Widget *w) { (void)w; rotate(3); }
static void rotr_clicked(Widget *w) { (void)w; rotate(1); }

static void all_clicked(Widget *w)
{
	for (int i = 0; i < npics; i++)
		tick(i, w == all_b);
	changed();
	ui_redraw(win);
}

/* ---------- the camera's pictures, and their thumbnails ---------- */

/* the picture a thumbnail's file is of, by its name ("thumb_IMG_0001.jpg": IMG_0001), so one gphoto2 skipped (a
   film's, a RAW file's) doesn't put the rest a picture out; by its place in the run when the name says nothing */
static int thumb_owner(const char *file, int k)
{
	const char *stem = strncmp(file, "thumb_", 6) ? file : file + 6, *dot = strrchr(stem, '.');
	size_t sl = dot ? (size_t)(dot - stem) : strlen(stem);
	for (int i = 0; i < npics; i++) {
		const char *pd = strrchr(pics[i].name, '.');
		size_t pl = pd ? (size_t)(pd - pics[i].name) : strlen(pics[i].name);
		if (!pics[i].thumb.px && pl == sl && !strncasecmp(pics[i].name, stem, sl))
			return i;
	}
	return k >= 0 && k < nthumb ? thumb_of[k] : -1;
}

static void thumb_in(const char *file, int k)
{
	int at = thumb_owner(file, k);
	if (at < 0 || at >= npics)
		return;
	char path[PATH_MAX + 288];
	snprintf(path, sizeof path, "%s/%s", thumb_dir, file);
	Pic *p = &pics[at];
	Image img = {0};
	if (image_load(path, &img) == 0) {
		fit_image(&img, BOX - 4);
		turn_image(&img, p->rot);
		free(p->thumb.px);
		p->thumb = img;
	}
	unlink(path);   /* (another of the same name, from another folder, may come next) */
	if (wizard_page() == PG_CAMERA)
		ui_damage(grid);
}

/* "Saving file as thumb_IMG_0001.jpg": the one before it is all there now (the last one when it ends) */
static void thumb_line(const char *line, void *arg)
{
	(void)arg;
	if (quitting || dropping || strncmp(line, "Saving file as ", 15) != 0)
		return;
	if (thumb_lines > 0)
		thumb_in(last_thumb, thumb_lines - 1);
	const char *f = line + 15, *slash = strrchr(f, '/');
	snprintf(last_thumb, sizeof last_thumb, "%.255s", slash ? slash + 1 : f);
	thumb_lines++;
}

static void thumbs_done(int ok, const char *out, void *arg)
{
	(void)ok, (void)out, (void)arg;
	thumb_job = NULL;
	if (quitting || dropping)
		return;
	if (thumb_lines > 0)
		thumb_in(last_thumb, thumb_lines - 1);
}

/* the numbers as gphoto2 takes them: "1-12,15,17-20" */
static void ranges(char *out, size_t n)
{
	size_t len = 0;
	*out = 0;
	for (int i = 0; i < npics && len + 24 < n;) {
		int j = i;
		while (j + 1 < npics && pics[j + 1].num == pics[j].num + 1)
			j++;
		if (j > i)
			len += (size_t)snprintf(out + len, n - len, "%s%d-%d", len ? "," : "", pics[i].num, pics[j].num);
		else
			len += (size_t)snprintf(out + len, n - len, "%s%d", len ? "," : "", pics[i].num);
		i = j + 1;
	}
}

static int image_name(const char *name)   /* (for cameras that don't say what a file is) */
{
	static const char *const exts[] = {"jpg", "jpeg", "png", "tif", "tiff", "heic", "cr2", "cr3", "nef", "arw", "raf",
	                                   "orf", "rw2", "dng", "pef", "srw"};
	const char *dot = strrchr(name, '.');
	for (size_t i = 0; dot && i < sizeof exts / sizeof *exts; i++)
		if (!strcasecmp(dot + 1, exts[i]))
			return 1;
	return 0;
}

/* gphoto2 --list-files: "#12    IMG_0012.JPG   rd  2345 KB 4000x3000 image/jpeg 1497291234" for each file. Its number
   and its name, which can have spaces in it ("WhatsApp Image 2026-01-02.jpeg") and, when it's long, what can be done
   with it (rd) right after it: so it ends where that and the size begin. 0: the line isn't a file's */
static int listed_file(const char *line, int *num, char *name, size_t n)
{
	char word[32];
	if (line[0] != '#' || !line_field(line, 0, word, sizeof word))
		return 0;
	*num = atoi(word + 1);
	const char *from = line + strcspn(line, " "), *kb = NULL;
	from += strspn(from, " ");
	for (const char *k = from; (k = strstr(k, " KB")); k += 3)
		kb = k;
	if (!kb)   /* (no size: its first word) */
		return line_field(line, 1, name, n) != NULL;
	while (kb > from && kb[-1] >= '0' && kb[-1] <= '9')
		kb--;
	while (kb > from && kb[-1] == ' ')
		kb--;
	if (kb - from > 2 && strchr("r-", kb[-2]) && strchr("d-", kb[-1]))
		kb -= 2;
	while (kb > from && kb[-1] == ' ')
		kb--;
	snprintf(name, n, "%.*s", (int)(kb - from), from);
	return *name != 0;
}

static void listed(int ok, const char *out, void *arg)
{
	(void)arg;
	list_job = NULL;
	if (quitting || dropping)
		return;
	free_pics();
	int cap = 0;
	for (const char *p = out; *p;) {
		size_t len = strcspn(p, "\n");
		char ln[700], name[256], word[128];
		int num;
		snprintf(ln, sizeof ln, "%.*s", (int)(len < sizeof ln - 1 ? len : sizeof ln - 1), p);
		p += len + (p[len] == '\n');
		if (!listed_file(ln, &num, name, sizeof name))
			continue;
		int image = -1;
		for (int k = 2; line_field(ln, k, word, sizeof word); k++)
			if (strchr(word, '/'))
				image = !strncmp(word, "image/", 6);
		if (image == 0 || (image < 0 && !image_name(name)))
			continue;
		if (npics == cap) {
			cap = cap ? cap * 2 : 64;
			Pic *np = realloc(pics, (size_t)cap * sizeof *np);
			if (!np)
				break;
			pics = np;
		}
		Pic *q = &pics[npics++];
		memset(q, 0, sizeof *q);
		q->num = num;
		q->tick = 1;
		snprintf(q->name, sizeof q->name, "%.127s", name);
		const char *dot = strrchr(name, '.');
		snprintf(q->ext, sizeof q->ext, "%s", dot && dot[1] && strlen(dot + 1) < sizeof q->ext ? dot + 1 : "jpg");
		for (char *c = q->ext; *c; c++)
			if (*c >= 'A' && *c <= 'Z')
				*c = (char)(*c - 'A' + 'a');
	}
	*grid_text = 0;
	if (!npics) {
		char err[512] = "";
		if (!ok)
			tool_error(out, err, sizeof err);
		snprintf(grid_text, sizeof grid_text, "%s", ok ? _("There are no pictures on the camera.") : *err ? err
		                                                : _("The camera couldn't be read."));
	} else {
		cur = 0;
		thumb_of = malloc((size_t)npics * sizeof *thumb_of);
		char list[8192];
		ranges(list, sizeof list);
		for (int i = 0; thumb_of && i < npics; i++)
			thumb_of[i] = i;
		nthumb = thumb_of ? npics : 0;
		thumb_lines = 0;
		snprintf(thumb_dir, sizeof thumb_dir, "%s/thumbs", work_dir);
		mkdir(thumb_dir, 0700);
		if (nthumb)
			thumb_job = job_run(tool_args("gphoto2", "--port", device.id, "--get-thumbnail", list, "--force-overwrite", NULL),
			                    thumb_dir, NULL, 0, thumb_line, thumbs_done, NULL);
	}
	changed();
	if (wizard_page() == PG_CAMERA)
		ui_redraw(win);
}

void camera_entered(void)
{
	if (strcmp(listed_for, device.id) != 0) {
		camera_forget();
		snprintf(listed_for, sizeof listed_for, "%s", device.id);
		*grid_text = 0;
		list_job = job_run(tool_args("gphoto2", "--port", device.id, "--list-files", NULL), NULL, NULL, 1, NULL, listed, NULL);
		if (!list_job)
			snprintf(grid_text, sizeof grid_text, "%s", _("The camera couldn't be read."));
		changed();
	}
	win->focus = grid;
}

void camera_forget(void)
{
	job_cancel(list_job);
	job_cancel(thumb_job);
	if (list_job || thumb_job) {   /* (their ends come to nothing: this camera's gone from the page) */
		dropping = 1;
		job_wait(&list_job, 2000);
		job_wait(&thumb_job, 2000);
		dropping = 0;
	}
	free_pics();
	*listed_for = 0;
	*grid_text = 0;
}

void camera_page(void)
{
	int x = 22, y = BODY_Y + 4, w = WIN_W - 2 * x;
	grid = ui_add(win, UI_CUSTOM, x, y, w, 2 * CH + 12, "");
	grid->draw = grid_draw;
	grid->event = grid_event;
	grid->on_text = grid_key;
	int by = grid->y + grid->h + 6, bx = x;
	const char *labels[4] = {_("Rotate Left"), _("Rotate Right"), _("Select All"), _("Clear All")};
	Widget *b[4];
	int bw[4];
	for (int k = 0; k < 4; k++) {
		bw[k] = ui_text_w(labels[k], 0) + 24;
		if (bw[k] < 85)
			bw[k] = 85;
	}
	b[0] = ui_add(win, UI_BUTTON, bx, by, bw[0], 23, labels[0]);
	b[1] = ui_add(win, UI_BUTTON, bx + bw[0] + 6, by, bw[1], 23, labels[1]);
	b[3] = ui_add(win, UI_BUTTON, x + w - bw[3], by, bw[3], 23, labels[3]);
	b[2] = ui_add(win, UI_BUTTON, x + w - bw[3] - 6 - bw[2], by, bw[2], 23, labels[2]);
	rotl_b = b[0], rotr_b = b[1], all_b = b[2], none_b = b[3];
	rotl_b->on_change = rotl_clicked;
	rotr_b->on_change = rotr_clicked;
	all_b->on_change = none_b->on_change = all_clicked;
	count_l = ui_add(win, UI_LABEL, x, by + 30, w, 16, "");
	Widget *ws[] = {grid, rotl_b, rotr_b, all_b, none_b, count_l};
	for (size_t i = 0; i < sizeof ws / sizeof *ws; i++)
		page_add(PG_CAMERA, ws[i]);
	show_count();
}

/* ---------- copying ---------- */

static void next_step(void);

static void finished(int cancelled)
{
	step = C_NONE;
	free(todo);
	todo = NULL;
	free(gone);
	gone = NULL;
	ntodo = ngone = 0;
	if (delete_after && copied)   /* (the camera's list isn't what it was: read again next time) */
		*listed_for = 0;
	wizard_work_done(copied, failed, cancelled, copy_err);
}

static void relisted(int ok, const char *out, void *arg);

static void step_done(int ok, const char *out, void *arg)
{
	(void)arg;
	job = NULL;
	if (quitting || stopping) {   /* (a picture half copied isn't left behind, nor a half-turned copy's leftover) */
		if (step == C_GET && !ok)
			unlink(target);
		if (step == C_ROTATE) {
			char tmp[PATH_MAX + 16];
			snprintf(tmp, sizeof tmp, "%s.turning", target);   /* (helper.c's name for it) */
			unlink(tmp);
			copied++;   /* (it's in, if not turned round) */
		}
		if (quitting)
			return;
		finished(1);
		return;
	}
	if (step == C_GET || step == C_ROTATE) {
		if (!ok) {
			if (step == C_GET)
				unlink(target);
			failed++;
			tool_error(out, copy_err, sizeof copy_err);
			at++;
		} else if (step == C_GET && pics[todo[at]].rot) {   /* (turned round on the page: in the copy too) */
			char q[8];
			snprintf(q, sizeof q, "%d", pics[todo[at]].rot);
			char **a = calloc(5, sizeof *a);
			if (a)
				a[0] = strdup(self_exe), a[1] = strdup("--rotate"), a[2] = strdup(target), a[3] = strdup(q);
			step = C_ROTATE;
			job = job_run(a, NULL, NULL, 0, NULL, step_done, NULL);
			if (job)
				return;
			copied++;   /* (copied, not turned: better than nothing) */
			gone[ngone++] = todo[at];
			at++;
		} else {
			copied++;
			gone[ngone++] = todo[at];   /* (which picture: its number is looked up again before deleting) */
			at++;
		}
	} else if (step == C_DELETE) {
		if (!ok)
			snprintf(copy_err, sizeof copy_err, "%s", _("Some of the pictures couldn't be deleted from the camera."));
		at++;
	}
	next_step();
}

static void next_step(void)
{
	if (at < ntodo && (step == C_GET || step == C_ROTATE)) {
		Pic *p = &pics[todo[at]];
		numbered_name(dest_dir, group, p->ext, &next_no, target, sizeof target);
		char num[16], t[200];
		snprintf(num, sizeof num, "%d", p->num);
		snprintf(t, sizeof t, _("Picture %d of %d"), at + 1, ntodo);
		const char *base = strrchr(target, '/');
		work_status(base ? base + 1 : target, t);
		work_progress(at, ntodo);
		char as[2 * PATH_MAX], *o = as;   /* (gphoto2 reads % in a file's name as one of its codes: %% for one) */
		for (const char *c = target; *c && o < as + sizeof as - 2; c++)
			if ((*o++ = *c) == '%')
				*o++ = '%';
		*o = 0;
		step = C_GET;
		job = job_run(tool_args("gphoto2", "--port", device.id, "--get-file", num, "--filename", as,
		                        "--force-overwrite", NULL), NULL, NULL, 0, NULL, step_done, NULL);
		if (!job) {
			failed += ntodo - at;
			finished(0);
		}
		return;
	}
	if (step != C_DELETE) {   /* (all copied: the camera listed again, then deleted from it, when asked) */
		if (!delete_after || !ngone) {
			finished(0);
			return;
		}
		step = C_RELIST, at = 0;
		work_status("", _("Deleting the pictures from the camera..."));
		job = job_run(tool_args("gphoto2", "--port", device.id, "--list-files", NULL), NULL, NULL, 1, NULL, relisted, NULL);
		if (!job) {
			snprintf(copy_err, sizeof copy_err, "%s", _("Some of the pictures couldn't be deleted from the camera."));
			finished(0);
		}
		return;
	}
	if (at >= ngone) {
		finished(0);
		return;
	}
	char num[16];
	snprintf(num, sizeof num, "%d", gone[at]);
	work_progress(at, ngone);
	job = job_run(tool_args("gphoto2", "--port", device.id, "--delete-file", num, NULL), NULL, NULL, 0, NULL, step_done, NULL);
	if (!job)
		finished(0);
}

/* the camera's list now: each copied picture's number in it (the same name at the same number; else the one file of
   that name), the last first; one not found isn't deleted (better left on the camera than the wrong one deleted) */
static void relisted(int ok, const char *out, void *arg)
{
	(void)arg;
	job = NULL;
	if (quitting)
		return;
	if (stopping) {
		finished(1);
		return;
	}
	int n = 0, missing = 0;
	for (int g = 0; g < ngone; g++) {
		const Pic *want = &pics[gone[g]];
		int same = -1, by_name = -1, names = 0;
		for (const char *p = ok ? out : ""; *p;) {
			size_t len = strcspn(p, "\n");
			char ln[700], name[256];
			int k;
			snprintf(ln, sizeof ln, "%.*s", (int)(len < sizeof ln - 1 ? len : sizeof ln - 1), p);
			p += len + (p[len] == '\n');
			if (!listed_file(ln, &k, name, sizeof name) || strcmp(name, want->name))
				continue;
			if (k == want->num)
				same = k;
			by_name = k, names++;
		}
		int k = same > 0 ? same : names == 1 ? by_name : -1;
		if (k > 0)
			gone[n++] = k;
		else
			missing++;
	}
	ngone = n;
	for (int i = 0; i < ngone; i++)
		for (int j = i + 1; j < ngone; j++)
			if (gone[j] > gone[i]) {
				int t = gone[i];
				gone[i] = gone[j], gone[j] = t;
			}
	if (missing)
		snprintf(copy_err, sizeof copy_err, "%s", _("Some of the pictures couldn't be deleted from the camera."));
	step = C_DELETE, at = 0;
	next_step();
}

int camera_start(const char *dir, const char *name, int del)
{
	if (job || !camera_ticked())
		return -1;
	job_cancel(thumb_job);   /* (the thumbnails not in yet aren't waited for: the camera's wanted for the copying) */
	dropping = 1;
	job_wait(&thumb_job, 2000);
	dropping = 0;
	snprintf(dest_dir, sizeof dest_dir, "%s", dir);
	snprintf(group, sizeof group, "%s", name);
	todo = malloc((size_t)npics * sizeof *todo);
	gone = malloc((size_t)npics * sizeof *gone);
	if (!todo || !gone) {
		free(todo), free(gone);
		todo = gone = NULL;
		return -1;
	}
	ntodo = ngone = 0;
	for (int i = 0; i < npics; i++)
		if (pics[i].tick)
			todo[ntodo++] = i;
	at = copied = failed = stopping = 0;
	*copy_err = 0;
	delete_after = del;
	next_no = 1;
	step = C_GET;
	next_step();
	return step == C_NONE ? -1 : 0;
}

void camera_cancel(void)
{
	job_cancel(list_job);
	job_cancel(thumb_job);
	if (job) {
		stopping = 1;
		job_cancel(job);
	}
	if (quitting) {
		job_wait(&list_job, 3000);
		job_wait(&thumb_job, 3000);
		job_wait(&job, 3000);
		free(todo), free(gone);
		todo = gone = NULL;
		free_pics();
	}
}
