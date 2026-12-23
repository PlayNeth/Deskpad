/* Folio's boxes: a note's words, a password, what the document says of itself, and a signature. */
#include "../../common/browse.h"
#include "../../common/clip.h"
#include "../../common/config.h"
#include "../../common/i18n.h"
#include "../../common/imgio.h"
#include "../../common/util.h"
#include "folio.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- a note's words, typed on a slip beside it ---------- */

static struct { int page, num; double x, y; } about;
static void note_typed(const char *t, Area at)
{
	(void)at;
	if (t && about.num) {
		if (note_words(pdf, about.num, t))
			changed(about.page);
	} else if (t && *t) {
		int n = note_note(pdf, about.page, about.x, about.y, t, 0xffd84a);
		if (n)
			changed(about.page), note_page = about.page, note_on = n;
	}
	ui_damage(view);
}

void note_box(int page, int num, double x, double y)
{
	const Note *n = num ? note_now() : NULL;
	double w = 190, k = view_scale(), size = 9.5 / k * 1.333;
	if (n && !may_change()) {
		char t[3000];
		setf(t, sizeof t, "%s%s%s", n->who ? n->who : "", n->who && *n->who ? "\n\n" : "", n->text);
		ui_message(_("Note"), t);
		return;
	}
	if (turn)
		turn = 0, view_layout();
	about.page = page, about.num = num, about.x = x, about.y = y - 10;
	w = w / k * 1.333, size = fmin(size, 40);
	Area a = {n ? n->at.x + n->at.w + 4 : x + 14, n ? n->at.y : y - 8, w, size * 3};
	if (a.x + a.w > page_w(page) - 4)
		a.x = fmax(page_w(page) - w - 4, 2), a.y += n ? n->at.h + 3 : 14;
	typed_begin(page, a, n ? n->text : "", size, 0, (TypedAs){.lines = 1, .grows = 1, .note = 1}, note_typed);
}

/* ---------- small ones ---------- */

static UiWindow *small;
static void small_gone(UiWindow *u) { (void)u, small = NULL; }
static int small_open(const char *title, int w, int h)
{
	if (small)
		ui_close(small);
	if (!(small = ui_window(title, w, h, 1)))
		return 0;
	small->on_destroy = small_gone;
	XSetTransientForHint(ui_display(), small->xwin, win->xwin);
	return 1;
}
static void shut(Widget *w) { ui_close(w->win); }

void boxes_closed(void)
{
	if (small)
		ui_close(small);
}

static Widget *pass_e;
static void (*pass_done)(const char *);
static void pass_ok(Widget *w)
{
	char t[256];
	setf(t, sizeof t, "%s", pass_e->text);
	explicit_bzero(pass_e->text, sizeof pass_e->text);
	ui_close(w->win);
	pass_done(t);
	explicit_bzero(t, sizeof t);
}
void password_box(const char *name, int again, void (*done)(const char *))
{
	char t[400];
	setf(t, sizeof t, again ? _("That isn't the password of \"%.200s\".") : _("\"%.200s\" is protected by a password."), name);
	int h = ui_label_h(t, 336);
	if (!small_open(_("Password"), 360, h + 94))
		return;
	pass_done = done;
	ui_add(small, UI_LABEL, 12, 12, 336, h, t);
	pass_e = ui_add(small, UI_EDIT, 12, 20 + h, 336, 21, ""), pass_e->password = 1;
	Widget *b = ui_add(small, UI_BUTTON, 360 - 168, h + 94 - 35, 75, 23, _("OK"));
	b->on_change = pass_ok, b->is_default = 1;
	b = ui_add(small, UI_BUTTON, 360 - 87, h + 94 - 35, 75, 23, _("Cancel"));
	b->on_change = shut, b->is_cancel = 1;
	small->focus = pass_e;
	ui_show(small);
}

static void when(char *o, size_t n, const char *d)   /* ("D:20261223..." as the country writes it) */
{
	struct tm t = {0};
	*o = 0;
	if (!strncmp(d, "D:", 2))
		d += 2;
	if (sscanf(d, "%4d%2d%2d%2d%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min) >= 3) {
		t.tm_year -= 1900, t.tm_mon--;
		strftime(o, n, "%x %H:%M", &t);
	}
}

void props_box(void)
{
	static const char *const kinds[] = {"", "PDF", "EPUB", "CBZ", N_("Picture"), "DjVu"};
	char v[10][500], *s;
	const char *lab[10];
	int n = 0, lw = 0;
	struct stat st;
	char z[80];
#define ROW_(l, ...) (lab[n] = l, setf(v[n], sizeof v[0], __VA_ARGS__), n += *v[n] != 0)
	if (!src)
		return;
	ROW_(_("File:"), "%s", path);
	ROW_(_("Kind:"), "%s", src->kind == SRC_PICTURE ? _(kinds[SRC_PICTURE]) : kinds[src->kind]);
	if (pdf) {
		static const char *const key[] = {"Title", "Author", "Subject", "Creator"};
		const char *const l[] = {_("Title:"), _("Author:"), _("Subject:"), _("Made with:")};
		for (int i = 0; i < 4; i++)
			s = info_of(pdf, key[i]), ROW_(l[i], "%s", s), free(s);
		char t[80];
		s = info_of(pdf, "CreationDate"), when(t, sizeof t, s), ROW_(_("Created:"), "%s", t), free(s);
	} else if (src->kind == SRC_BOOK) {
		ROW_(_("Title:"), "%s", book_title());
		ROW_(_("Author:"), "%s", book_author());
	}
	if (stat(path, &st) == 0)
		ROW_(_("Size:"), "%s", i18n_size(z, sizeof z, (unsigned long long)st.st_size));
	page_says(z, sizeof z);
	ROW_(_("Pages:"), _("%d (this one: %s)"), src->pages(), z);
	if (pdf && pdf_encrypted(pdf))
		ROW_(_("Protection:"), "%s", pdf_may_change(pdf) ? _("a password") : _("it can be read, but not changed"));
#undef ROW_
	for (int i = 0; i < n; i++)
		lw = ui_text_w(lab[i], 0) > lw ? ui_text_w(lab[i], 0) : lw;
	int y = 12, vw = 400 - 24 - lw - 10, hs[10], all = 12;
	for (int i = 0; i < n; i++)
		hs[i] = ui_label_h(v[i], vw), hs[i] = hs[i] > 46 ? 46 : hs[i], all += hs[i] + 6;
	if (!small_open(_("Document Properties"), 400, all + 44))
		return;
	for (int i = 0; i < n; i++, y += hs[i - 1] + 6)
		ui_add(small, UI_LABEL, 12, y, lw, 16, lab[i]), ui_add(small, UI_LABEL, 22 + lw, y, vw, hs[i], v[i])->clip = 1;
	Widget *b = ui_add(small, UI_BUTTON, 400 - 87, all + 9, 75, 23, _("Close"));
	b->on_change = shut, b->is_default = b->is_cancel = 1;
	ui_show(small);
}

/* ---------- a signature, drawn or from a picture ---------- */

enum { SW = 420, SH = 150, SK = 3 };     /* (SK: so many times finer than it's shown) */
static Widget *ink, *keep_c;
static uint32_t *sig; static int sig_w, sig_h, from_picture;
static int drawing, lx, ly;

static void sig_path(char *t, size_t n)
{
	const char *c = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	if (c && *c)
		snprintf(t, n, "%s/deskpad/signature.png", c);
	else
		snprintf(t, n, "%s/.config/deskpad/signature.png", h ? h : "");
}

static void sig_new(void)
{
	free(sig);
	sig_w = SW * SK, sig_h = SH * SK, sig = calloc((size_t)sig_w * (size_t)sig_h, 4), from_picture = 0;
	if (!sig)
		abort();
}

static void blob(double x, double y, double r)   /* (a round of ink, its edge soft) */
{
	for (int j = (int)(y - r - 1); j <= y + r + 1; j++)
		for (int i = (int)(x - r - 1); i <= x + r + 1; i++) {
			if (i < 0 || j < 0 || i >= sig_w || j >= sig_h)
				continue;
			double d = r + 0.5 - hypot(i - x, j - y);
			uint32_t a = d <= 0 ? 0 : d >= 1 ? 255 : (uint32_t)(d * 255), *p = &sig[(size_t)j * (size_t)sig_w + (size_t)i];
			if (a > *p >> 24)
				*p = a << 24 | 0x101c50;
		}
}

static void ink_draw(Widget *w, Surface *s)
{
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	fill(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 4, (RGB){255, 255, 255});
	fill(s->pm, w->x + 24, w->y + w->h - 34, w->w - 48, 1, C_SHADOW);
	double k = fmin((double)SW / sig_w, (double)SH / sig_h);
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	Paper *p = paper_screen(s, w->x + 2 + (SW - sig_w * k) / 2, w->y + 2 + (SH - sig_h * k) / 2, 1);
	paper_image(p, 0, 0, sig_w * k, sig_h * k, sig, sig_w, sig_h);
	paper_free(p), draw_unclip(s);
}

static int ink_event(Widget *w, XEvent *e)
{
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y;
	x = (x - w->x - 2) * SK, y = (y - w->y - 2) * SK;
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		if (from_picture)
			sig_new();
		drawing = 1, lx = x, ly = y, blob(x, y, 2.6 * SK / 2.0);
	} else if (e->type == MotionNotify && drawing) {
		double d = hypot(x - lx, y - ly), r = fmax(1.1, 2.6 - d / (30.0 * SK)) * SK / 2.0;   /* (thinner when it's quick, as a pen's is) */
		for (double t = 0; t <= d; t += 1)
			blob(lx + (x - lx) * t / (d > 0 ? d : 1), ly + (y - ly) * t / (d > 0 ? d : 1), r);
		lx = x, ly = y;
	} else if (e->type == ButtonRelease)
		drawing = 0;
	ui_damage(w);
	return 1;
}

static void ink_clear(Widget *w) { (void)w, sig_new(), ui_damage(ink); }

static int sig_from(const char *p, int thin)   /* (paper's white made nothing, when it's a photo of one) */
{
	Image im = {0};
	char err[200];
	if (!p || !*p || image_load(p, &im) != 0) {
		im.px = NULL;
		if (!p || !*p || imgio_load(p, &im, err, sizeof err) != 0)
			return 0;
	}
	size_t n = (size_t)im.w * (size_t)im.h, clear = 0;
	for (size_t i = 0; i < n; i++)
		clear += im.px[i] >> 24 < 250;
	for (size_t i = 0; i < n; i++) {
		uint32_t c = im.px[i], a = c >> 24;
		if (clear > n / 50) {   /* (it has its own; its colours aren't as they'd be without) */
			uint32_t r = a ? (c >> 16 & 255) * 255 / a : 0, g = a ? (c >> 8 & 255) * 255 / a : 0, b = a ? (c & 255) * 255 / a : 0;
			im.px[i] = a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
		} else if (thin) {
			int l = (int)((c >> 16 & 255) * 3 + (c >> 8 & 255) * 6 + (c & 255)) / 10, v = (205 - l) * 4;
			im.px[i] = (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v) << 24 | (c & 0xffffff);
		}
	}
	free(sig), sig = im.px, sig_w = im.w, sig_h = im.h, from_picture = 1;
	return 1;
}
static void sig_picked(const char *p)
{
	if (!ink || !p || !*p)
		return;
	if (!sig_from(p, 1))
		ui_message(_("Signature"), _("That isn't a picture that can be put in a document. PNG and JPEG are."));
	ui_damage(ink);
}
static void ink_browse(Widget *w)
{
	static const char *const exts[] = {".png", ".jpg", ".jpeg", ".webp", NULL};
	char dir[PATH_MAX];
	(void)w;
	if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
		snprintf(dir, sizeof dir, "/");
	file_browse(small, dir, exts, "image-x-generic", sig_picked);
}

static void sign_ok(Widget *w)
{
	int x0 = sig_w, y0 = sig_h, x1 = -1, y1 = -1, keep = keep_c->value;
	for (int y = 0; y < sig_h; y++)
		for (int x = 0; x < sig_w; x++)
			if (sig[(size_t)y * (size_t)sig_w + (size_t)x] >> 24 > 8)
				x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
	if (x1 < x0)
		return;
	int W = x1 - x0 + 1, H = y1 - y0 + 1;
	uint32_t *p = malloc((size_t)W * (size_t)H * 4);   /* (only where there's ink) */
	if (!p)
		abort();
	for (int y = 0; y < H; y++)
		memcpy(p + (size_t)y * (size_t)W, sig + (size_t)(y + y0) * (size_t)sig_w + x0, (size_t)W * 4);
	char t[PATH_MAX];
	const char *why = NULL;
	sig_path(t, sizeof t);
	if (keep) {
		unsigned char *d = NULL;
		size_t n = 0;
		Image im = {W, H, p};
		FILE *f = imgio_png(&im, &d, &n) == 0 ? fopen(t, "we") : NULL;
		int ok = f && fchmod(fileno(f), 0600) == 0 && fwrite(d, 1, n, f) == n;
		ok = f && fclose(f) == 0 && ok;
		if (!ok)
			why = strerror(errno);
		free(d);
	} else
		unlink(t);
	ui_close(w->win);
	stamp_arm(p, W, H);
	status_say(_("Click where the signature goes, or drag to say how big it is."));
	if (why) {
		char m[PATH_MAX + 300];
		setf(m, sizeof m, _("%s couldn't be saved."), t), setf(m + strlen(m), sizeof m - strlen(m), "\n\n%s", why);
		ui_message(_("Signature"), m);
	}
}
static void sign_gone(UiWindow *u) { file_browse_close(u), small_gone(u), free(sig), sig = NULL, ink = NULL, drawing = 0; }

void sign_box(void)
{
	char t[PATH_MAX];
	int w = SW + 28, h = SH + 116;
	if (!may_change() || !small_open(_("Signature"), w, h))
		return;
	small->on_destroy = sign_gone;
	sig_new();
	sig_path(t, sizeof t);
	int had = access(t, R_OK) == 0;
	if (had)
		sig_from(t, 0);
	ui_add(small, UI_LABEL, 12, 10, w - 24, 16, _("Sign here with the mouse or a pen, or take a picture of your signature:"));
	ink = ui_add(small, UI_CUSTOM, 12, 30, SW + 4, SH + 4, ""), ink->draw = ink_draw, ink->event = ink_event, ink->keep_ltr = 1;
	keep_c = ui_add(small, UI_CHECK, 12, SH + 42, w - 24, 18, _("Keep it for the next time, on this computer")), keep_c->value = had;
	int bw = ui_text_w(_("From a Picture..."), 0) + 18, cw = ui_text_w(_("Clear"), 0) + 18;
	bw = bw < 75 ? 75 : bw, cw = cw < 75 ? 75 : cw;
	ui_add(small, UI_BUTTON, 12, h - 35, cw, 23, _("Clear"))->on_change = ink_clear;
	ui_add(small, UI_BUTTON, 18 + cw, h - 35, bw, 23, _("From a Picture..."))->on_change = ink_browse;
	Widget *b = ui_add(small, UI_BUTTON, w - 168, h - 35, 75, 23, _("OK"));
	b->on_change = sign_ok, b->is_default = 1;
	b = ui_add(small, UI_BUTTON, w - 87, h - 35, 75, 23, _("Cancel"));
	b->on_change = shut, b->is_cancel = 1;
	ui_show(small);
}
