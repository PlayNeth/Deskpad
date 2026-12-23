/* Deskpad Folio: documents to read, and PDFs to mark, fill in and put in order. This is its window: menus, bars, files, printing. */
#include "../../common/browse.h"
#include "../../common/clip.h"
#include "../../common/config.h"
#include "../../common/i18n.h"
#include "../../common/image.h"
#include "../../common/recent.h"
#include "../../common/ui_internal.h"
#include "../../common/util.h"
#include "../../common/version.h"
#include "../works/print.h"
#include "../write/files.h"
#include "folio.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

UiWindow *win;
Widget *view, *panel, *status;
const Source *src;
Pdf *pdf;
char path[PATH_MAX];

static Widget *menubar, *bar1, *bar2, *split, *page_e, *of_l, *zoom_c, *find_l, *find_e, *find_b[3], *find_c[2], *choice_c;
static int sides = 1, marks = 1, side_w = 190, finds;
static unsigned saved_is;                /* (what the PDF was when it was last saved) */
static int tidy;                         /* (something was taken out: what's saved is written anew, without it) */
static struct stat seen_st;
static char say_[300];
static int was_fit;                      /* (before the full screen) */
static double was_zoom;

int may_change(void) { return pdf && pdf_may_change(pdf); }
const char *base_name(void)
{
	const char *b = strrchr(path, '/');
	return b ? b + 1 : path;
}
static int unsaved(void)
{
	return pdf && (pdf_state(pdf) != saved_is || typed_changed());
}
void taken_out(void) { tidy = 1; }

/* ---------- a PDF's pages, as Poppler has them ---------- */

static int pdf_n(void) { return pdf_pages(pdf); }
static void pdf_sz(int i, double *w, double *h) { pdf_page_size(pdf_page(pdf, i), w, h); }
static char password[256];
static void pdf_close_(void) { pop_close(); }
static const Source pdf_src = {SRC_PDF, pdf_n, pdf_sz, pop_render, pop_text, NULL, pdf_close_};

static void pdf_shown(void)   /* (what it is now, given to the worker) */
{
	Work w = {.what = JOB_LOAD, .rank = -1};
	const uint8_t *d = pdf_bytes(pdf, &w.n);
	if (!(w.data = malloc(w.n + 1)))
		abort();
	memcpy(w.data, d, w.n);
	setf(w.password, sizeof w.password, "%s", password);
	work_drop(JOB_LOAD, 0), work_ask(w);
}

void changed(int page)
{
	pdf_shown();
	if (page < 0)
		find_stop(), view_all_changed();
	else
		view_page_changed(page);
	side_changed(page < 0), refresh();
	ui_damage(view), ui_damage(panel);
}

/* ---------- places and settings kept ---------- */

static void file_in(char *t, size_t n, const char *var, const char *under, const char *name)
{
	const char *d = getenv(var), *h = getenv("HOME");
	if (d && *d)
		snprintf(t, n, "%s/deskpad", d);
	else
		snprintf(t, n, "%s/%s/deskpad", h ? h : "", under);
	(void)config_make_dirs(t, 0700, 0700);
	size_t k = strlen(t);
	snprintf(t + k, n - k, "/%s", name);
}

static void place_keep(void)
{
	char f[PATH_MAX], g[PATH_MAX + 8], line[PATH_MAX + 200];
	int page;
	double y;
	if (!src || !*path)
		return;
	view_place(&page, &y);
	file_in(f, sizeof f, "XDG_STATE_HOME", ".local/state", "folio-places"), snprintf(g, sizeof g, "%s.new", f);
	FILE *in = fopen(f, "re"), *out = fopen(g, "we");
	if (out) {
		int n = 0;
		fprintf(out, "%d %d %d %d %d\t%s\n", src->kind == SRC_BOOK ? book_at(page) : page, src->kind == SRC_BOOK ? 0 : (int)y, (int)((full_on ? was_zoom : zoom) * 10), full_on ? was_fit : fit_, spread, path);
		while (in && fgets(line, sizeof line, in) && n < 400) {
			char *t = strchr(line, '\t');
			if (t && (strncmp(t + 1, path, strlen(path)) != 0 || t[1 + strlen(path)] != '\n'))
				fputs(line, out), n++;
		}
		if (fclose(out) == 0)
			(void)rename(g, f);
	}
	if (in)
		fclose(in);
}

static int place_known(int v[5])
{
	char f[PATH_MAX], line[PATH_MAX + 200];
	int ok = 0;
	file_in(f, sizeof f, "XDG_STATE_HOME", ".local/state", "folio-places");
	FILE *in = fopen(f, "re");
	while (in && !ok && fgets(line, sizeof line, in)) {
		char *t = strchr(line, '\t');
		line[strcspn(line, "\n")] = 0;
		ok = t && !strcmp(t + 1, path) && sscanf(line, "%d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4]) == 5;
	}
	if (in)
		fclose(in);
	return ok;
}

static void settings_save(void)
{
	char f[PATH_MAX];
	file_in(f, sizeof f, "XDG_CONFIG_HOME", ".config", "folio.conf");
	FILE *o = fopen(f, "we");
	if (!o)
		return;
	fprintf(o, "side=%d\nside_width=%d\nmarks=%d\nmode=%d\nmark=%06x\npen=%06x\npen_width=%d\ntext=%06x\ntext_size=%d\nbook_size=%d\nbook_sans=%d\nfit=%d\n", sides, side_w, marks, mode, mark_color, pen_color, (int)(pen_width * 10), text_color, (int)(text_size * 10), (int)(book_size * 10), book_sans, full_on ? was_fit : fit_);
	fclose(o);
}
static void settings_load(void)
{
	char f[PATH_MAX], l[100];
	int v;
	unsigned c;
	file_in(f, sizeof f, "XDG_CONFIG_HOME", ".config", "folio.conf");
	FILE *i = fopen(f, "re");
	while (i && fgets(l, sizeof l, i)) {
		if (sscanf(l, "side=%d", &v) == 1) sides = v != 0;
		else if (sscanf(l, "side_width=%d", &v) == 1) side_w = v < 140 || v > 900 ? 190 : v;
		else if (sscanf(l, "marks=%d", &v) == 1) marks = v != 0;
		else if (sscanf(l, "mode=%d", &v) == 1) mode = v < 0 || v > SEPIA ? LIGHT : v;
		else if (sscanf(l, "mark=%x", &c) == 1) mark_color = c & 0xffffff;
		else if (sscanf(l, "pen=%x", &c) == 1) pen_color = c & 0xffffff;
		else if (sscanf(l, "pen_width=%d", &v) == 1) pen_width = v < 2 || v > 400 ? 2 : v / 10.0;
		else if (sscanf(l, "text=%x", &c) == 1) text_color = c & 0xffffff;
		else if (sscanf(l, "text_size=%d", &v) == 1) text_size = v < 40 || v > 2000 ? 12 : v / 10.0;
		else if (sscanf(l, "book_size=%d", &v) == 1) book_size = v < 60 || v > 400 ? 12 : v / 10.0;
		else if (sscanf(l, "book_sans=%d", &v) == 1) book_sans = v != 0;
		else if (sscanf(l, "fit=%d", &v) == 1) fit_ = v == FIT_WHOLE ? FIT_WHOLE : FIT_WIDE;
	}
	if (i)
		fclose(i);
}

/* ---------- opened and closed ---------- */

static void looked(void *arg);
static void closed(void)
{
	if (typed_on())
		typed_end(0);
	place_keep();
	find_stop(), boxes_closed(), print_closed();
	const Source *was = src;
	work_source(NULL);
	src = NULL;
	view_closed();
	if (was)
		was->close();
	pdf_free(pdf), pdf = NULL;
	*path = 0, saved_is = 0, tidy = 0;
	explicit_bzero(password, sizeof password);
	ui_timer_cancel(looked, NULL);
}

static void opened(const Source *s, const char *p, int again)   /* (again: it's the same one, changed on the disk) */
{
	int v[5];
	src = s;
	setf(path, sizeof path, "%s", p);
	memset(&seen_st, 0, sizeof seen_st);
	(void)stat(path, &seen_st);
	work_source(src);
	if (pdf) {
		saved_is = pdf_state(pdf);
		pdf_shown();
	}
	int page = 0;
	double y = 0;
	if (place_known(v)) {
		page = src->kind == SRC_BOOK ? book_page(v[0]) : v[0], y = v[1];
		spread = v[4] != 0, fit_ = v[3] < 0 || v[3] > 2 ? FIT_WIDE : v[3];
		if (!fit_)
			zoom = fmin(fmax(v[2] / 10.0, 5), 1600);
	} else if (!again)
		spread = 0, fit_ = fit_ == FIT_NONE_ ? FIT_WIDE : fit_;
	if (full_on)
		was_fit = fit_, was_zoom = zoom, fit_ = FIT_WHOLE;
	tool = T_SELECT;
	view_opened(page, y);
	side_opened(), settings_save();
	if (!again)
		recent_note(p, "Deskpad Folio", "deskpad-folio %f");
	ui_timer(1500, looked, NULL);
	win->on_resize(win);
	win->focus = view;
	refresh(), ui_redraw(win);
}

static char wants[PATH_MAX], trying[256];   /* (one that's being opened, and its password: the one that's open has its own) */
static int tried;
static void open_path(const char *p);
static void pass_got(const char *t)
{
	setf(trying, sizeof trying, "%s", t);
	tried++;
	char q[PATH_MAX];
	setf(q, sizeof q, "%s", wants);
	open_path(q);
	explicit_bzero(trying, sizeof trying);
}

static uint8_t *slurp(const char *p, size_t *n)
{
	FILE *f = fopen(p, "re");
	struct stat st;
	uint8_t *d = NULL;
	if (f && fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && (d = malloc((size_t)st.st_size + 1)))
		*n = fread(d, 1, (size_t)st.st_size, f);
	if (f)
		fclose(f);
	return d;
}

static void not_opened(const char *p, const char *why)
{
	char t[PATH_MAX + 600];
	win->on_resize(win), refresh(), ui_redraw(win);
	setf(t, sizeof t, _("%s couldn't be opened."), p);
	setf(t + strlen(t), sizeof t - strlen(t), "\n\n%s", why);
	ui_message(_("Deskpad Folio"), t);
}

static void open_path(const char *p)   /* (what's open stays, when this can't be) */
{
	char err[400] = "", pw[256], old[PATH_MAX] = "";
	uint8_t head[1024];
	size_t n = 0;
	const Source *s = NULL;
	Pdf *q = NULL;
	FILE *f = fopen(p, "re");
	if (f)
		n = fread(head, 1, sizeof head, f), fclose(f);
	setf(pw, sizeof pw, "%s", strcmp(p, wants) ? "" : trying);
	if (strcmp(p, wants))
		tried = 0;
	setf(wants, sizeof wants, "%s", p);
	if (n && memmem(head, n, "%PDF-", 5)) {
		int why = PDF_BAD;
		size_t m = 0;
		uint8_t *d = pop_have() ? slurp(p, &m) : NULL;
		if (!pop_have())
			setf(err, sizeof err, "%s", _("To open PDF documents, install poppler-glib."));
		else if (d && (q = pdf_open(d, m, pw, &why)))
			s = &pdf_src;
		free(d);
		if (!s && d && why == PDF_PASSWORD) {
			const char *b = strrchr(p, '/');
			password_box(b ? b + 1 : p, tried > 0, pass_got);
			return;
		}
		if (!s && !*err)
			setf(err, sizeof err, "%s", why == PDF_LOCKED ? _("It's protected in a way that isn't known here.") : _("The file is damaged, or isn't what its name says."));
	} else if (!n)
		setf(err, sizeof err, "%s", f ? _("The file is empty.") : strerror(errno));
	if (*err) {
		not_opened(p, err);
		return;
	}
	if (src && !pdf)   /* (a book or pictures: only one at a time of those) */
		setf(old, sizeof old, "%s", path), closed();
	if (!s) {
		if (!memcmp(head, "AT&TFORM", 8))
			s = djvu_open(p, err, sizeof err);
		else if (!memcmp(head, "PK\3\4", 4)) {
			Zip z;
			ZipIn in;
			int book = 0;
			if (zip_open(&z, p) == 0) {
				if (zip_entry(&z, "META-INF/container.xml", &in) == 0)
					zip_end(&in), book = 1;
				zip_close(&z);
			}
			s = book ? book_open(p, err, sizeof err) : comic_open(p, err, sizeof err);
		} else
			s = comic_open(p, err, sizeof err);
	}
	if (!s) {
		if (*old && strcmp(old, p))
			open_path(old);
		not_opened(p, err);
		return;
	}
	if (src)
		closed();
	pdf = q;
	setf(password, sizeof password, "%s", pw);
	opened(s, p, 0);
}

static void looked(void *arg)   /* (the file made anew by another program, as TeX does: shown again, where one was) */
{
	struct stat st;
	static off_t size;
	(void)arg;
	ui_timer(1500, looked, NULL);
	if (!src || !*path || unsaved() || typed_on() || stat(path, &st) != 0)
		return;
	if (st.st_mtim.tv_sec == seen_st.st_mtim.tv_sec && st.st_mtim.tv_nsec == seen_st.st_mtim.tv_nsec && st.st_size == seen_st.st_size)
		return;
	if (st.st_size != size || !st.st_size) {   /* (it's being written still: next time) */
		size = st.st_size;
		return;
	}
	char p[PATH_MAX], pw[256];
	size_t n = 0;
	setf(p, sizeof p, "%s", path), setf(pw, sizeof pw, "%s", password);
	seen_st = st, size = 0;
	if (src->kind == SRC_PDF) {   /* (one that's good only) */
		uint8_t *d = slurp(p, &n);
		Pdf *q = d ? pdf_open(d, n, pw, NULL) : NULL;
		free(d);
		if (!q)
			return;
		closed(), pdf = q, setf(password, sizeof password, "%s", pw), opened(&pdf_src, p, 1);
	} else {
		setf(wants, sizeof wants, "%s", ""), open_path(p);
	}
}

/* ---------- saved ---------- */

static int written(const char *p, const uint8_t *d, size_t n)   /* (whole, or not at all) */
{
	char t[PATH_MAX + 16], real[PATH_MAX];
	struct stat st;
	const char *to = realpath(p, real) ? real : p;
	snprintf(t, sizeof t, "%s.XXXXXX", to);
	if (access(to, F_OK) == 0 && access(to, W_OK) != 0)   /* (it's kept from being changed) */
		return -1;
	int fd = mkstemp(t), ok = 1;
	if (fd < 0)
		return -1;
	if (stat(to, &st) == 0)
		(void)!fchown(fd, st.st_uid, st.st_gid), (void)fchmod(fd, st.st_mode & 0777);
	else {
		mode_t m = umask(022);
		umask(m), (void)fchmod(fd, 0666 & ~m);
	}
	for (size_t k = 0; ok && k < n;) {
		ssize_t w = write(fd, d + k, n - k);
		if (w < 0 && errno == EINTR)
			continue;
		ok = w > 0, k += w > 0 ? (size_t)w : 0;
	}
	ok = fsync(fd) == 0 && ok;
	ok = close(fd) == 0 && ok;
	if (!ok || rename(t, to) != 0) {
		int e = errno;
		unlink(t), errno = e;
		return -1;
	}
	return 0;
}

static int save_to(const char *p)
{
	size_t n;
	const uint8_t *d = pdf_bytes(pdf, &n);
	uint8_t *w = tidy && !pdf_signed(pdf) ? pdf_whole(pdf, &n) : NULL;
	int bad = written(p, w ? w : d, n);
	free(w);
	if (bad) {
		char t[PATH_MAX + 300];
		setf(t, sizeof t, _("%s couldn't be saved."), p);
		setf(t + strlen(t), sizeof t - strlen(t), "\n\n%s", strerror(errno));
		ui_message(_("Deskpad Folio"), t);
		return -1;
	}
	saved_is = pdf_state(pdf);
	setf(path, sizeof path, "%s", p);
	(void)stat(path, &seen_st);
	recent_note(path, "Deskpad Folio", "deskpad-folio %f");
	status_say(_("Saved."));
	refresh();
	return 0;
}

static void (*after)(void);
static void saved_as(const char *p, int k)
{
	(void)k;
	void (*then)(void) = after;
	after = NULL;
	if (p && *p && pdf && save_to(p) == 0 && then)
		then();
}
static void save_as(void)
{
	const char *types[] = {_("PDF Document (*.pdf)")};
	static const char *const exts[] = {".pdf"};
	if (typed_on())
		typed_end(1);
	file_save_as(win, path, base_name(), types, exts, 1, 0, saved_as);
}
static void over_it(int yes, void *arg)
{
	(void)arg;
	if (yes && pdf)
		(void)save_to(path);
}
static void save(void)
{
	if (typed_on())
		typed_end(1);
	if (!pdf || !unsaved())
		return;
	struct stat st;
	if (stat(path, &st) == 0 && (st.st_mtim.tv_sec != seen_st.st_mtim.tv_sec || st.st_mtim.tv_nsec != seen_st.st_mtim.tv_nsec || st.st_size != seen_st.st_size)) {
		after = NULL;
		ui_confirm(_("Deskpad Folio"), _("Another program has changed this file since it was opened. Save over what's there now?"), "dialog-warning", _("Yes"), _("No"), over_it, NULL);
		return;
	}
	(void)save_to(path);
}

static void answered(int yes, void *arg)
{
	(void)arg;
	void (*then)(void) = after;
	after = NULL;
	if (yes && then)
		then();
}
static void unless_unsaved(void (*then)(void))
{
	if (typed_on())
		typed_end(1);
	if (!unsaved()) {
		then();
		return;
	}
	after = then;
	ui_confirm(_("Deskpad Folio"), _("The document has changes that haven't been saved. Go on without saving them?"), "dialog-warning", _("Yes"), _("No"), answered, NULL);
}

static char next_path[PATH_MAX];
static void next_open(void) { setf(wants, sizeof wants, "%s", ""), open_path(next_path); }
static void picked(const char *p) { if (p && *p) setf(next_path, sizeof next_path, "%s", p), unless_unsaved(next_open); }
static void folder(char *d, size_t n)
{
	if (*path)
		setf(d, n, "%s", path);
	else if (!config_user_dir("DOCUMENTS", "Documents", d, n))
		setf(d, n, "%s", getenv("HOME") ? getenv("HOME") : "/");
}
static void open_dialog(void)
{
	static const char *const exts[] = {".pdf", ".epub", ".cbz", ".djvu", ".djv", ".tif", ".tiff", ".png", ".jpg", ".jpeg", ".webp", ".gif", ".bmp", ".avif", NULL};
	char d[PATH_MAX];
	folder(d, sizeof d);
	file_browse(win, d, exts, "application-pdf", picked);
}

/* ---------- printed ---------- */

static int n_pages(void) { return src ? src->pages() : 0; }
static void sz(int i, double *w, double *h) { src->size(i, w, h); }
static void draw(Paper *p, int i)
{
	if (src->draw) {
		src->draw(p, i);
		return;
	}
	double w, h;   /* (a picture of it, as fine as a printer's) */
	src->size(i, &w, &h);
	double k = fmin(200.0 / 72, sqrt(12e6 / (w * h)));
	int W = (int)(w * k + 0.5), H = (int)(h * k + 0.5);
	work_hold(1);
	uint32_t *px = src->render(i, k, 0, 0, W, H);
	work_hold(0);
	if (px)
		paper_image(p, 0, 0, w, h, px, W, H);
	free(px);
}
static int here_(void) { return here; }
static void no_setup(void) {}
static int make(const char *to, const char *which)
{
	size_t n;
	int k = 0, *l = malloc((size_t)(n_pages() + 1) * sizeof *l);
	if (!l)
		abort();
	for (int i = 0; i < n_pages(); i++)
		if (!which || which[i])
			l[k++] = i;
	uint8_t *d = which || pdf_encrypted(pdf) ? pages_extract(pdf, l, k, &n) : tidy && !pdf_signed(pdf) ? pdf_whole(pdf, &n) : NULL;
	const uint8_t *b = d ? d : pdf_bytes(pdf, &n);
	int bad = written(to, b, n);
	free(l), free(d);
	return bad;
}
static Prints job(void) { return (Prints){.title = base_name(), .program = _("Deskpad Folio"), .pages = n_pages, .size = sz, .draw = draw, .here = here_, .setup = no_setup, .make = pdf ? make : NULL}; }
static Prints jobs;
static void printing(int what)
{
	if (!src)
		return;
	if (typed_on())
		typed_end(1);
	jobs = job();
	if (what == 0)
		print_dialog(win, &jobs);
	else
		print_pdf(win, &jobs, path, base_name());
}

/* ---------- forms ---------- */

static Field now_f;                      /* (the one that's being filled in) */
static void field_forget(void)
{
	for (int i = 0; i < now_f.noptions; i++)
		free(now_f.option[i]), free(now_f.means[i]);
	free(now_f.option), free(now_f.means), free(now_f.name), free(now_f.value), free(now_f.on);
	memset(&now_f, 0, sizeof now_f);
}
static void field_take(int page, int num)
{
	int n;
	Field *l = fields_on(pdf, page, &n);
	field_forget();
	for (int i = 0; i < n; i++)
		if (l[i].num == num) {
			now_f = l[i];
			l[i].option = l[i].means = NULL, l[i].name = l[i].value = l[i].on = NULL, l[i].noptions = 0;
		}
	fields_free(l, n);
}
static void field_changed(void)   /* (it can have boxes on other pages) */
{
	changed(now_f.page);
	for (int i = 0; i < pdf_pages(pdf); i++) {
		int n, same = 0;
		Field *l = i == now_f.page ? NULL : fields_on(pdf, i, &n);
		for (int j = 0; l && j < n; j++)
			same |= l[j].field == now_f.field;
		if (l)
			fields_free(l, n);
		if (same)
			view_page_changed(i);
	}
}
static void field_typed(const char *t, Area at)
{
	(void)at;
	if (t && now_f.num && field_set(pdf, &now_f, t))
		field_changed();
}
static void option_chose(UiWindow *u, int id)
{
	(void)u;
	if (id > 0 && id <= now_f.noptions && field_set(pdf, &now_f, now_f.means[id - 1]))
		field_changed();
}
static void choice_made(Widget *w) { option_chose(win, w->value + 1); }

static void field_edit(void)
{
	const Field *f = &now_f;
	double size = f->size > 0 ? f->size : f->lines ? 12 : fmin(f->at.h * 0.72, 12);
	if (turn)
		turn = 0, view_layout();
	typed_begin(f->page, f->at, f->value ? f->value : "", size, 0, (TypedAs){.lines = f->lines, .comb = f->comb, .most = f->most, .password = f->password}, field_typed);
}

void field_clicked(int page, const Field *f, int x, int y)
{
	field_take(page, f->num);
	f = &now_f;
	if (!f->num)
		return;
	if (f->kind == F_TEXT || (f->kind == F_CHOICE && f->typed && !f->noptions))
		field_edit();
	else if (f->kind == F_CHECK || f->kind == F_RADIO) {
		if ((f->kind == F_CHECK || !f->ticked) && field_set(pdf, f, f->ticked ? "" : f->on))
			field_changed();
	} else if (f->kind == F_CHOICE && f->noptions) {
		int n = f->noptions;
		if (n > 16) {   /* (many: a list that scrolls, under its box) */
			double vx, vy;
			int now = -1;
			to_view(f->page, f->at.x, f->at.y, &vx, &vy);
			for (int i = 0; i < n; i++)
				now = !strcmp(f->means[i], f->value) || !strcmp(f->option[i], f->value) ? i : now;
			choice_c->x = (int)vx, choice_c->y = (int)vy, choice_c->w = (int)fmax(f->at.w * view_scale(), 120), choice_c->h = (int)(f->at.h * view_scale());
			ui_set_items(choice_c, (const char *const *)f->option, n), choice_c->value = now;
			ui_drop_open(choice_c);
			return;
		}
		UiMenuItem *m = calloc((size_t)n, sizeof *m);
		for (int i = 0; m && i < n; i++)
			m[i] = (UiMenuItem){.label = f->option[i], .id = i + 1, .radio = 1, .checked = !strcmp(f->means[i], f->value) || !strcmp(f->option[i], f->value)};
		if (m)
			ui_menu(win, m, n, x, y, option_chose);
		free(m);
	}
}

void field_go(int page, int num, int by)   /* (num -1: from the one that was filled in last) */
{
	if (!may_change())
		return;
	int from = num < 0 ? now_f.num : 0, n = pdf_pages(pdf), seen = !from;
	if (num < 0)
		page = now_f.page;
	for (int k = 0; k <= n; k++) {
		int i = ((page + by * k) % n + n) % n, m;
		Field *l = fields_on(pdf, i, &m);
		for (int j = by > 0 ? 0 : m - 1; j >= 0 && j < m; j += by) {
			if (l[j].num == from && !seen) {
				seen = 1;
				continue;
			}
			if (!seen || l[j].fixed || l[j].kind != F_TEXT)
				continue;
			int to = l[j].num;
			double vx, vy;
			fields_free(l, m);
			field_take(i, to);
			to_view(i, now_f.at.x, now_f.at.y, &vx, &vy);
			if (vy < view->y + 10 || vy + now_f.at.h * view_scale() > view->y + view->h - 30)
				view_go(i, fmax(now_f.at.y - 80, 0));
			field_edit();
			return;
		}
		fields_free(l, m);
		if (k == 0)
			seen = 1;
	}
}

/* ---------- pages ---------- */

static int insert_at;                    /* (the document may have changed by the time a file's picked) */
static void insert_picked(const char *p)
{
	char t[PATH_MAX + 200];
	size_t n = 0;
	int had, why = PDF_BAD, ok = 0;
	if (!p || !*p || !may_change())
		return;
	if (typed_on())
		typed_end(1);
	had = pdf_pages(pdf), insert_at = insert_at > had ? had : insert_at;
	uint8_t *d = slurp(p, &n);
	if (d && n > 5 && memmem(d, n < 1024 ? n : 1024, "%PDF-", 5)) {
		Pdf *q = pdf_open(d, n, "", &why);
		if (q) {
			int k = pdf_pages(q), *l = malloc((size_t)(k + 1) * sizeof *l);
			for (int i = 0; l && i < k; i++)
				l[i] = i;
			ok = l && pages_insert(pdf, insert_at, q, l, k);
			free(l), pdf_free(q);
		}
	} else if (d) {
		Image im = {0};
		if (image_load(p, &im) == 0) {
			double w = page_w(here), h = page_h(here);
			for (size_t i = 0; i < (size_t)im.w * (size_t)im.h; i++)   /* (on white: a page has no see-through) */
				if (im.px[i] >> 24 != 255) {
					uint32_t a = 255 - (im.px[i] >> 24), c = im.px[i] & 0xffffff;
					im.px[i] = 0xff000000u | (c + a * 0x10101u);
				}
			if ((im.w > im.h) != (w > h)) {
				double s = w;
				w = h, h = s;
			}
			ok = pages_picture(pdf, insert_at, im.px, im.w, im.h, w, h);
			free(im.px);
		}
	}
	free(d);
	if (!ok) {
		setf(t, sizeof t, _("%s couldn't be opened."), p);
		if (why == PDF_PASSWORD)
			setf(t + strlen(t), sizeof t - strlen(t), "\n\n%s", _("It's protected by a password."));
		ui_message(_("Deskpad Folio"), t);
		return;
	}
	changed(-1);
	side_choose(insert_at, pdf_pages(pdf) - had), view_go(insert_at, 0);
}

static void extracted(const char *p, int k)
{
	size_t n;
	int m, *l = pages_chosen(&m);
	(void)k;
	if (p && *p && pdf) {
		uint8_t *d = pages_extract(pdf, l, m, &n);
		if (written(p, d, n) != 0) {
			char t[PATH_MAX + 64];
			setf(t, sizeof t, _("%s couldn't be saved."), p);
			ui_message(_("Deskpad Folio"), t);
		} else
			status_say(_("Saved."));
		free(d);
	}
	free(l);
}

void pages_do(int what)
{
	int n, *l;
	if (!pdf || (what != P_EXTRACT && !may_change()))
		return;
	if (typed_on())
		typed_end(1);
	l = pages_chosen(&n);
	int count = pdf_pages(pdf), first = n ? l[0] : 0, last = n ? l[n - 1] : 0;
	switch (what) {
	case P_LEFT: case P_RIGHT:
		if (pages_turn(pdf, l, n, what == P_LEFT ? -90 : 90)) {
			changed(-1);
		}
		break;
	case P_DELETE:
		if (n < count) {
			int *o = malloc((size_t)count * sizeof *o), k = 0;
			for (int i = 0, j = 0; o && i < count; i++)
				if (j < n && l[j] == i)
					j++;
				else
					o[k++] = i;
			if (o && pages_order(pdf, o, k, _("Delete Pages"))) {
				tidy = 1, changed(-1);
				first = first >= k ? k - 1 : first;
				side_choose(first, 1), view_go(first, 0);
			}
			free(o);
		}
		break;
	case P_BLANK:
		if (pages_blank(pdf, last + 1, page_w(last), page_h(last)))
			changed(-1), side_choose(last + 1, 1), view_go(last + 1, 0);
		break;
	case P_INSERT: {
		static const char *const exts[] = {".pdf", ".png", ".jpg", ".jpeg", NULL};
		insert_at = last + 1;
		file_browse(win, path, exts, "application-pdf", insert_picked);
		break;
	}
	case P_EXTRACT: {
		const char *types[] = {_("PDF Document (*.pdf)")};
		static const char *const pdf_exts[] = {".pdf"};
		char name[NAME_MAX + 60], stem[NAME_MAX + 1];
		setf(stem, sizeof stem, "%.200s", base_name());
		char *dot = strrchr(stem, '.');
		if (dot && dot > stem)
			*dot = 0;
		if (n > 1 && last - first == n - 1)
			setf(name, sizeof name, "%s (%d-%d).pdf", stem, first + 1, last + 1);
		else
			setf(name, sizeof name, n > 1 ? "%s (%d...).pdf" : "%s (%d).pdf", stem, first + 1);
		file_save_as(win, path, name, types, pdf_exts, 1, 0, extracted);
		break;
	}
	default: break;
	}
	free(l);
}

void pages_moved(int to)
{
	if (typed_on())
		typed_end(1);
	to = to < 0 ? 0 : to > pdf_pages(pdf) ? pdf_pages(pdf) : to;
	int n, *l = pages_chosen(&n), count = pdf_pages(pdf), *o = malloc((size_t)count * sizeof *o), k = 0, at = 0, same = 1;
	char *in = calloc((size_t)count + 1, 1);
	if (!o || !in)
		abort();
	for (int i = 0; i < n; i++)
		in[l[i]] = 1;
	for (int i = 0; i <= count; i++) {
		if (i == to) {
			at = k;
			for (int j = 0; j < n; j++)
				o[k++] = l[j];
		}
		if (i < count && !in[i])
			o[k++] = i;
	}
	for (int i = 0; i < count; i++)
		same &= o[i] == i;
	if (!same && pages_order(pdf, o, count, _("Move Pages")))
		changed(-1), side_choose(at, n), view_go(at, 0);
	free(l), free(o), free(in);
}

/* ---------- pictures put on a page ---------- */

static void picture_picked(const char *p)
{
	Image im = {0};
	if (!p || !*p || image_load(p, &im) != 0) {
		if (p && *p)
			ui_message(_("Deskpad Folio"), _("That isn't a picture that can be put in a document. PNG and JPEG are."));
		return;
	}
	for (size_t i = 0; i < (size_t)im.w * (size_t)im.h; i++) {   /* (its colours as they are, not dimmed by what's clear) */
		uint32_t c = im.px[i], a = c >> 24;
		if (a && a < 255)
			im.px[i] = a << 24 | ((c >> 16 & 255) * 255 / a & 255) << 16 | ((c >> 8 & 255) * 255 / a & 255) << 8 | ((c & 255) * 255 / a & 255);
	}
	stamp_arm(im.px, im.w, im.h);
	status_say(_("Click where the picture goes, or drag to say how big it is."));
}
static void picture_dialog(void)
{
	static const char *const exts[] = {".png", ".jpg", ".jpeg", NULL};
	char d[PATH_MAX];
	if (!config_user_dir("PICTURES", "Pictures", d, sizeof d))
		folder(d, sizeof d);
	file_browse(win, d, exts, "image-x-generic", picture_picked);
}

void go_uri(const char *u)
{
	if (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8) || !strncmp(u, "mailto:", 7) || !strncmp(u, "ftp://", 6)) {   /* (nothing that would start a program) */
		pid_t p = fork();
		if (!p) {
			if (!fork())
				setsid(), execlp("xdg-open", "xdg-open", u, (char *)NULL), _exit(127);
			_exit(0);
		}
		if (p > 0)
			(void)waitpid(p, NULL, 0);
	} else
		status_say(u);
}

/* ---------- commands ---------- */

enum {
	M_OPEN = 1, M_SAVE, M_SAVE_AS, M_PDF, M_PRINT, M_PROPS, M_EXIT, M_UNDO, M_REDO, M_COPY, M_ALL, M_FIND, M_NEXT, M_PREV,
	M_IN, M_OUT, M_100, M_WIDE, M_WHOLE, M_TWO, M_TURN_R, M_TURN_L, M_LIGHT, M_DARK, M_SEPIA, M_BIGGER, M_SMALLER, M_SERIF, M_SANS, M_SIDE, M_MARKS, M_FULL,
	M_PAGE_NEXT, M_PAGE_PREV, M_FIRST, M_LAST, M_GOTO, M_BACK, M_FORTH, M_ABOUT, M_PICTURE, M_SIGN, M_TOOL = 60, M_WIDTH = 80, M_SIZE = 90
};

static void full_set(int on)
{
	Display *d = ui_display();
	XClientMessageEvent m = {.type = ClientMessage, .window = win->xwin, .message_type = XInternAtom(d, "_NET_WM_STATE", False), .format = 32};
	if (on == full_on)
		return;
	m.data.l[0] = on, m.data.l[1] = (long)XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
	XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, (XEvent *)&m);
	if (on)
		was_fit = fit_, was_zoom = zoom, fit_ = FIT_WHOLE, view_let_go();
	else
		fit_ = was_fit, zoom = was_zoom;
	full_on = on;
	win->focus = view;
	win->on_resize(win), ui_redraw(win);
}

static void book_sized(double size)
{
	int p, at;
	double y;
	if (!src || src->kind != SRC_BOOK)
		return;
	view_place(&p, &y), at = book_at(p);
	book_size = fmin(fmax(size, 6), 40);
	find_stop(), book_again();
	view_all_changed(), side_opened(), view_go(book_page(at), 0);
	settings_save(), refresh(), ui_redraw(win);
}

static void find_open(int on)
{
	finds = on && src && src->text;
	win->on_resize(win);
	if (finds) {
		char *s = words_taken();
		s[strcspn(s, "\n")] = 0;
		if (*s && strlen(s) < 200)
			ui_set_text(find_e, s);
		free(s);
		win->focus = find_e, find_e->all_selected = 1;
	} else {
		find_stop(), win->focus = view;
		if (side_shows == SIDE_FOUND)
			side_shows = src && src->kind == SRC_BOOK ? SIDE_CONTENTS : SIDE_PAGES, side_follow();
	}
	ui_redraw(win);
}
static void find_go(Widget *w)
{
	find_start(find_e->text, find_c[0]->value, find_c[1]->value, 1);
	(void)w;
}
static void find_next(Widget *w) { if (finds) find_go(w); else find_step(1); }
static void find_prev(Widget *w) { (void)w; if (finds) find_start(find_e->text, find_c[0]->value, find_c[1]->value, -1); else find_step(-1); }
static void find_shut(Widget *w) { (void)w, find_open(0); }

static void undone(int redo, int times)
{
	int some = 0;
	if (typed_on())
		typed_end(1);
	while (pdf && times-- > 0 && pdf_undo(pdf, redo))
		some = 1;
	if (some)
		changed(-1);
}

static const double widths[6] = {0.8, 1.5, 2, 3.5, 6, 10};   /* (the pen's) */
static void pen_widths(UiMenuItem *b)
{
	static char t[6][16];
	for (int i = 0; i < 6; i++)
		setf(t[i], 16, "%d%s%d pt", (int)widths[i], i18n_radix(), (int)(widths[i] * 10) % 10), b[i] = (UiMenuItem){.label = t[i], .id = M_WIDTH + i, .radio = 1, .checked = fabs(pen_width - widths[i]) < 0.05};
}

static void run(int id)
{
	switch (id) {
	case M_OPEN: open_dialog(); break;
	case M_SAVE: save(); break;
	case M_SAVE_AS: if (pdf) save_as(); break;
	case M_PDF: printing(1); break;
	case M_PRINT: printing(0); break;
	case M_PROPS: props_box(); break;
	case M_EXIT: win->on_close(win); break;
	case M_UNDO: undone(0, 1); break;
	case M_REDO: undone(1, 1); break;
	case M_COPY: words_copy(); break;
	case M_ALL: words_all(); break;
	case M_FIND: find_open(1); break;
	case M_NEXT: if (!finds && !nfound) find_open(1); else find_next(NULL); break;
	case M_PREV: if (!finds && !nfound) find_open(1); else find_prev(NULL); break;
	case M_IN: view_zoom(zoom * 1.25, FIT_NONE_); break;
	case M_OUT: view_zoom(zoom / 1.25, FIT_NONE_); break;
	case M_100: view_zoom(100, FIT_NONE_); break;
	case M_WIDE: view_zoom(zoom, FIT_WIDE); settings_save(); break;
	case M_WHOLE: view_zoom(zoom, FIT_WHOLE); settings_save(); break;
	case M_TWO: spread = !spread, view_layout(); break;
	case M_TURN_R: case M_TURN_L: if (src && src->kind != SRC_BOOK) typed_end(1), turn = (turn + (id == M_TURN_R ? 1 : 3)) % 4, view_layout(), ui_damage(panel); break;
	case M_LIGHT: case M_DARK: case M_SEPIA: mode = id - M_LIGHT, settings_save(), ui_redraw(win); break;
	case M_BIGGER: book_sized(book_size + 1); break;
	case M_SMALLER: book_sized(book_size - 1); break;
	case M_SERIF: case M_SANS: book_sans = id == M_SANS, book_sized(book_size); break;
	case M_SIDE: sides = !sides, win->on_resize(win), settings_save(), ui_redraw(win); break;
	case M_MARKS: marks = !marks, win->on_resize(win), settings_save(), ui_redraw(win); break;
	case M_FULL: full_set(!full_on); break;
	case M_PAGE_NEXT: view_step(1); break;
	case M_PAGE_PREV: view_step(-1); break;
	case M_FIRST: view_go(0, 0); break;
	case M_LAST: view_go(n_pages() - 1, 0); break;
	case M_GOTO: if (src && !full_on) win->focus = page_e, page_e->all_selected = 1, ui_damage(page_e); break;
	case M_BACK: view_back(0); break;
	case M_FORTH: view_back(1); break;
	case M_PICTURE: if (may_change()) picture_dialog(); break;
	case M_SIGN: sign_box(); break;
	case M_ABOUT: {
		char t[500];
		setf(t, sizeof t, _("Deskpad Folio\n\nDocuments to read (PDF, EPUB, comics, pictures and DjVu), and PDFs to mark, fill in and put in order. Part of Deskpad Works, %s."), DESKPAD_VERSION);
		ui_message(_("About Deskpad Folio"), t);
		break;
	}
	default:
		if (id >= M_TOOL && id < M_WIDTH) {
			int t = id - M_TOOL;
			if (t <= T_HAND || may_change()) {
				if (t >= T_HIGHLIGHT && t <= T_STRIKE && words_chosen())
					mark_words(t == T_HIGHLIGHT ? N_HIGHLIGHT : t == T_UNDERLINE ? N_UNDERLINE : N_STRIKE);
				else
					tool_set(tool == t && t > T_HAND ? T_SELECT : t);
			}
		} else if (id >= M_WIDTH && id < M_SIZE)
			pen_width = widths[id - M_WIDTH], tool_set(T_PEN), settings_save();
		else if (id >= M_SIZE && id < 200)
			text_size = id - M_SIZE, settings_save(), refresh();
		else if (id >= P_LEFT && id <= P_INSERT)
			pages_do(id);
	}
	refresh();
}
static void menu_run(UiWindow *u, int id) { (void)u, run(id); }

/* ---------- menus ---------- */

static void menubar_clicked(Widget *w)
{
	if (typed_on())
		typed_end(1);
	int no = !src, ed = may_change(), n = 0, book = src && src->kind == SRC_BOOK, np = n_pages();
	UiMenuItem m[20], a[4], b[8], c[12];
	char un[100], re[100];
#define IT(...) (m[n++] = (UiMenuItem){__VA_ARGS__})
#define LINE() (m[n++] = (UiMenuItem){.separator = 1})
	switch (w->value) {
	case 0:
		IT(.label = _("Open...\tCtrl+O"), .id = M_OPEN);
		IT(.label = _("Save\tCtrl+S"), .id = M_SAVE, .disabled = !unsaved());
		IT(.label = _("Save As...\tCtrl+Shift+S"), .id = M_SAVE_AS, .disabled = !pdf);
		if (!pdf)
			IT(.label = _("Save as PDF..."), .id = M_PDF, .disabled = no);
		LINE();
		IT(.label = _("Print...\tCtrl+P"), .id = M_PRINT, .disabled = no);
		IT(.label = _("Properties..."), .id = M_PROPS, .disabled = no);
		LINE();
		IT(.label = _("Exit\tCtrl+Q"), .id = M_EXIT);
		break;
	case 1: {
		const char *u = pdf ? pdf_undo_name(pdf, 0) : NULL, *r = pdf ? pdf_undo_name(pdf, 1) : NULL;
		setf(un, sizeof un, u ? "%s: %s\tCtrl+Z" : "%s\tCtrl+Z", _("Undo"), u), setf(re, sizeof re, r ? "%s: %s\tCtrl+Y" : "%s\tCtrl+Y", _("Redo"), r);
		IT(.label = un, .id = M_UNDO, .disabled = !u), IT(.label = re, .id = M_REDO, .disabled = !r);
		LINE();
		IT(.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !words_chosen());
		IT(.label = _("Select Page\tCtrl+A"), .id = M_ALL, .disabled = no || !src->text);
		LINE();
		IT(.label = _("Find...\tCtrl+F"), .id = M_FIND, .disabled = no || !src->text);
		IT(.label = _("Find Next\tF3"), .id = M_NEXT, .disabled = no || !src->text);
		IT(.label = _("Find Previous\tShift+F3"), .id = M_PREV, .disabled = no || !src->text);
		break;
	}
	case 2:
		a[0] = (UiMenuItem){.label = _("As It Is"), .id = M_LIGHT, .radio = 1, .checked = mode == LIGHT}, a[1] = (UiMenuItem){.label = _("Dark"), .id = M_DARK, .radio = 1, .checked = mode == DARK}, a[2] = (UiMenuItem){.label = _("Sepia"), .id = M_SEPIA, .radio = 1, .checked = mode == SEPIA};
		b[0] = (UiMenuItem){.label = _("Larger\tCtrl+]"), .id = M_BIGGER}, b[1] = (UiMenuItem){.label = _("Smaller\tCtrl+["), .id = M_SMALLER}, b[2] = (UiMenuItem){.separator = 1};
		b[3] = (UiMenuItem){.label = _("With Serifs"), .id = M_SERIF, .radio = 1, .checked = !book_sans}, b[4] = (UiMenuItem){.label = _("Without Serifs"), .id = M_SANS, .radio = 1, .checked = book_sans};
		IT(.label = _("Zoom In\tCtrl++"), .id = M_IN, .disabled = no), IT(.label = _("Zoom Out\tCtrl+-"), .id = M_OUT, .disabled = no), IT(.label = _("Actual Size\tCtrl+1"), .id = M_100, .disabled = no);
		IT(.label = _("Fit Width\tCtrl+2"), .id = M_WIDE, .disabled = no, .radio = 1, .checked = fit_ == FIT_WIDE), IT(.label = _("Fit Page\tCtrl+0"), .id = M_WHOLE, .disabled = no, .radio = 1, .checked = fit_ == FIT_WHOLE);
		LINE();
		IT(.label = _("Two Pages Side by Side"), .id = M_TWO, .disabled = no, .checked = spread);
		if (book)
			IT(.label = _("Letters"), .sub = b, .nsub = 5);
		else
			IT(.label = _("Turn the View Right\tCtrl+R"), .id = M_TURN_R, .disabled = no), IT(.label = _("Turn the View Left"), .id = M_TURN_L, .disabled = no);
		IT(.label = _("Colors"), .sub = a, .nsub = 3);
		LINE();
		IT(.label = _("Side Panel\tF9"), .id = M_SIDE, .checked = sides), IT(.label = _("Marking Toolbar"), .id = M_MARKS, .checked = marks), IT(.label = _("Full Screen\tF11"), .id = M_FULL, .disabled = no);
		break;
	case 3:
		IT(.label = _("Next Page"), .id = M_PAGE_NEXT, .disabled = no || here >= np - 1), IT(.label = _("Previous Page"), .id = M_PAGE_PREV, .disabled = no || !here);
		IT(.label = _("First Page\tHome"), .id = M_FIRST, .disabled = no || !here), IT(.label = _("Last Page\tEnd"), .id = M_LAST, .disabled = no || here >= np - 1);
		IT(.label = _("Page...\tCtrl+G"), .id = M_GOTO, .disabled = no);
		LINE();
		IT(.label = _("Back\tAlt+Left"), .id = M_BACK, .disabled = no || !view_can_back(0)), IT(.label = _("Forward\tAlt+Right"), .id = M_FORTH, .disabled = no || !view_can_back(1));
		break;
	case 4: {
		static const char *const t[] = {N_("Select"), N_("Hand"), N_("Highlight"), N_("Underline"), N_("Strikethrough"), N_("Draw"), N_("Note"), N_("Text")};
		static const int sz_[] = {8, 9, 10, 11, 12, 14, 16, 18, 24, 36, 48, 72};
		static char sn[12][8];
		for (int i = 0; i < 8; i++) {
			if (i == 2)
				LINE();
			IT(.label = _(t[i]), .id = M_TOOL + i, .radio = 1, .checked = tool == i, .disabled = no || (i > 1 && !ed));
		}
		IT(.label = _("Picture..."), .id = M_PICTURE, .disabled = !ed), IT(.label = _("Signature..."), .id = M_SIGN, .disabled = !ed);
		LINE();
		pen_widths(b);
		for (int i = 0; i < 12; i++)
			setf(sn[i], 8, "%d", sz_[i]), c[i] = (UiMenuItem){.label = sn[i], .id = M_SIZE + sz_[i], .radio = 1, .checked = fabs(text_size - sz_[i]) < 0.05};
		IT(.label = _("Pen Width"), .sub = b, .nsub = 6, .disabled = !ed), IT(.label = _("Text Size"), .sub = c, .nsub = 12, .disabled = !ed);
		break;
	}
	case 5: {
		int k = 0;
		free(pdf ? pages_chosen(&k) : NULL);
		IT(.label = _("Rotate Left"), .id = P_LEFT, .disabled = !ed), IT(.label = _("Rotate Right"), .id = P_RIGHT, .disabled = !ed);
		LINE();
		IT(.label = _("Insert Pages from a File..."), .id = P_INSERT, .disabled = !ed), IT(.label = _("Insert Blank Page"), .id = P_BLANK, .disabled = !ed), IT(.label = _("Save Pages as a New File..."), .id = P_EXTRACT, .disabled = !pdf);
		LINE();
		IT(.label = P_("Delete Page", "Delete %d Pages", k), .id = P_DELETE, .disabled = !ed || k >= np);
		static char del[80];
		setf(del, sizeof del, P_("Delete Page", "Delete %d Pages", k), k), m[n - 1].label = del;
		break;
	}
	default: IT(.label = _("About Deskpad Folio"), .id = M_ABOUT);
	}
#undef IT
#undef LINE
	ui_menubar_open(w, m, n, menu_run);
}

/* ---------- bars ---------- */

static const Tool row1[] = {{W_OPEN, 0, N_("Open")}, {W_SAVE, 0, N_("Save")}, {W_PRINT, 0, N_("Print")}, {W_SEP, 0, NULL}, {W_SIDE, 0, N_("Side Panel")}, {W_FIND, 0, N_("Find")}, {W_SEP, 0, NULL}, {W_UNDO, 0, N_("Undo")}, {W_REDO, 0, N_("Redo")}, {W_SEP, 0, NULL},
	{W_PREV, 0, N_("Previous Page")}, {W_ROOM, 106, NULL}, {W_NEXT, 0, N_("Next Page")}, {W_SEP, 0, NULL}, {W_ZOOM_OUT, 0, N_("Zoom Out")}, {W_ROOM, 82, NULL}, {W_ZOOM_IN, 0, N_("Zoom In")}, {W_FIT_WIDE, 0, N_("Fit Width")}, {W_FIT_PAGE, 0, N_("Fit Page")}};
static const Tool row2[] = {{W_POINTER, 0, N_("Select")}, {W_HAND, 0, N_("Hand")}, {W_SEP, 0, NULL}, {W_MARKER, 0, N_("Highlight")}, {W_UNDER, 0, N_("Underline")}, {W_STRIKE, 0, N_("Strikethrough")}, {W_SEP, 0, NULL},
	{W_INK, 0, N_("Draw")}, {W_WEIGHT, 0, N_("Pen Width")}, {W_SEP, 0, NULL}, {W_NOTE, 0, N_("Note")}, {W_TEXTBOX, 0, N_("Text")}, {W_PICTURE, 0, N_("Picture")}, {W_SIGN, 0, N_("Signature")}};
enum { AT_PAGE = 11, AT_ZOOM = 15 };

static unsigned tool_state(int id);
static void tool_run(int id, int arrow, int times, int x, int y);
static void tool_tip(const char *t) { status_say(t ? t : ""); }
static ToolHost host = {.state = tool_state, .run = tool_run, .tip = tool_tip, .fill = {255, 225, 74}, .pen = {16, 64, 208}};

static int tool_for(int id)
{
	switch (id) {
	case W_POINTER: return T_SELECT;
	case W_HAND: return T_HAND;
	case W_MARKER: return T_HIGHLIGHT;
	case W_UNDER: return T_UNDERLINE;
	case W_STRIKE: return T_STRIKE;
	case W_INK: return T_PEN;
	case W_NOTE: return T_NOTE;
	case W_TEXTBOX: return T_TEXT;
	default: return -1;
	}
}
static unsigned tool_state(int id)
{
	int t = tool_for(id);
	if (t >= 0)
		return (src && (t <= T_HAND || may_change()) ? 0u : TOOL_OFF) | (src && tool == t ? TOOL_ON : 0u);
	switch (id) {
	case W_OPEN: return 0;
	case W_SAVE: return unsaved() ? 0 : TOOL_OFF;
	case W_UNDO: return pdf && pdf_undo_name(pdf, 0) ? 0 : TOOL_OFF;
	case W_REDO: return pdf && pdf_undo_name(pdf, 1) ? 0 : TOOL_OFF;
	case W_WEIGHT: case W_PICTURE: case W_SIGN: return may_change() ? 0 : TOOL_OFF;
	case W_SIDE: return sides ? TOOL_ON : 0;
	case W_FIND: return src && src->text ? finds ? TOOL_ON : 0 : TOOL_OFF;
	case W_PREV: return src && here > 0 ? 0 : TOOL_OFF;
	case W_NEXT: return src && here < n_pages() - 1 ? 0 : TOOL_OFF;
	case W_FIT_WIDE: return !src ? TOOL_OFF : fit_ == FIT_WIDE ? TOOL_ON : 0;
	case W_FIT_PAGE: return !src ? TOOL_OFF : fit_ == FIT_WHOLE ? TOOL_ON : 0;
	default: return src ? 0 : TOOL_OFF;
	}
}

static void rgb_to(RGB *o, uint32_t c) { *o = (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }
static void mark_chosen(int c) { if (c >= 0) mark_color = (uint32_t)c, rgb_to(&host.fill, mark_color), settings_save(), tool_set(T_HIGHLIGHT); }
static void pen_chosen(int c) { pen_color = c < 0 ? 0 : (uint32_t)c, rgb_to(&host.pen, pen_color), settings_save(), tool_set(T_PEN); }

static void tool_run(int id, int arrow, int times, int x, int y)
{
	static const int cmd[W_COUNT] = {[W_OPEN] = M_OPEN, [W_SAVE] = M_SAVE, [W_PRINT] = M_PRINT, [W_UNDO] = M_UNDO, [W_REDO] = M_REDO, [W_SIDE] = M_SIDE, [W_PREV] = M_PAGE_PREV, [W_NEXT] = M_PAGE_NEXT, [W_ZOOM_IN] = M_IN, [W_ZOOM_OUT] = M_OUT, [W_FIT_WIDE] = M_WIDE, [W_FIT_PAGE] = M_WHOLE, [W_PICTURE] = M_PICTURE, [W_SIGN] = M_SIGN};
	int t = tool_for(id);
	if (id == W_FIND) {
		find_open(!finds);
		return;
	}
	if (id == W_WEIGHT) {
		UiMenuItem b[6];
		pen_widths(b);
		ui_menu(win, b, 6, x, y, menu_run);
		return;
	}
	if (arrow && (id == W_MARKER || id == W_INK)) {
		palette_open(win, bar2->x + tools_x(bar2, id == W_MARKER ? 3 : 7), bar2->y + TOOLS_H, _("Automatic"), (int)(id == W_MARKER ? mark_color : pen_color), id == W_MARKER ? mark_chosen : pen_chosen);
		return;
	}
	if (arrow && (id == W_UNDO || id == W_REDO)) {
		undone(id == W_REDO, 1);
		return;
	}
	if (t >= 0) {
		if (times == 2) {
			tool_set(t), tool_stays = 1;
			return;
		}
		run(M_TOOL + t);
		return;
	}
	if (cmd[id])
		run(cmd[id]);
}

static void page_typed(Widget *w)
{
	int n = atoi(w->text);
	if (src && n > 0)
		view_go(n > n_pages() ? n_pages() - 1 : n - 1, 0);
	win->focus = view, refresh();
}
static const int zooms[] = {25, 50, 75, 100, 125, 150, 200, 300, 400, 800};
static void zoom_picked(Widget *w)
{
	if (w->value > 0 && w->value <= LEN(zooms))
		view_zoom(zooms[w->value - 1], FIT_NONE_);
	win->focus = view;
}
static void zoom_shown(void)   /* (what it is now, first; then the usual ones) */
{
	static char now[8], t[LEN(zooms)][8];
	const char *l[LEN(zooms) + 1] = {now};
	char z[8];
	*z = 0;
	if (src)
		setf(z, sizeof z, "%.0f%%", zoom);
	if (!strcmp(z, now) && zoom_c->nitems && zoom_c->value == 0)
		return;
	setf(now, sizeof now, "%s", z);
	for (int i = 0; i < LEN(zooms); i++)
		setf(t[i], 8, "%d%%", zooms[i]), l[i + 1] = t[i];
	ui_set_items(zoom_c, l, LEN(zooms) + 1), zoom_c->value = 0, ui_damage(zoom_c);
}

void status_say(const char *t)
{
	if (!strcmp(t, say_))
		return;
	setf(say_, sizeof say_, "%s", t);
	if (status)
		ui_damage(status);
}

void page_says(char *t, size_t n)   /* (how big the page here is) */
{
	char a[24], b[24];
	int in = works_inches();
	double k = in ? 1 / 72.0 : 25.4 / 72;
	setf(t, n, in ? _("%s x %s in") : _("%s x %s mm"), i18n_number(a, sizeof a, page_w(here) * k, in), i18n_number(b, sizeof b, page_h(here) * k, in));
}

static void status_draw(Widget *w, Surface *s)
{
	char t[3][120] = {"", "", ""};
	int wd[3] = {0, 150, 70}, x = w->x + 2, all = w->w - 4;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	if (src) {
		page_says(t[1], sizeof t[1]);
		setf(t[2], sizeof t[2], "%.0f%%", zoom);
	}
	wd[0] = all - wd[1] - wd[2] - 4;
	for (int i = 0; i < 3; i++) {
		bevel(s->pm, x, w->y + 2, wd[i], w->h - 4, BEVEL_THIN_IN);
		const char *m = i ? t[i] : *say_ ? say_ : src && pdf && !may_change() ? _("This document can be read, but its owner doesn't allow it to be changed.") : _("Ready");
		font_draw_fit(ui_font(0), s, x + 6, w->y + 15, wd[i] - 10, C_TEXT, m);
		x += wd[i] + 2;
	}
}

static void split_draw(Widget *w, Surface *s) { fill(s->pm, w->x, w->y, w->w, w->h, C_FACE); }
static int split_event(Widget *w, XEvent *e)
{
	if (e->type == MotionNotify) {
		int v = e->xmotion.x - 2;
		side_w = v < 140 ? 140 : v > win->w - 200 ? win->w - 200 : v;
		win->on_resize(win), ui_redraw(win);
	} else if (e->type == ButtonRelease)
		settings_save();
	(void)w;
	return 1;
}

static void layout(UiWindow *u)
{
	int y = 22, f = full_on, two = marks && pdf && !f, side_on = sides && src && !f, foot = f ? 0 : 23;
	menubar->x = menubar->y = 0, menubar->w = u->w, menubar->h = 22, menubar->hidden = f;
	bar1->x = 0, bar1->y = y, bar1->w = u->w, bar1->h = TOOLS_H, bar1->hidden = f, y += TOOLS_H;
	bar2->x = 0, bar2->y = y, bar2->w = u->w, bar2->h = TOOLS_H, bar2->hidden = !two, y += two ? TOOLS_H : 0;
	page_e->x = tools_x(bar1, AT_PAGE) + 3, page_e->y = bar1->y + 4, page_e->w = 42, page_e->h = 21, page_e->hidden = f || !tools_shown(bar1, AT_PAGE);
	of_l->x = page_e->x + 47, of_l->y = bar1->y + 8, of_l->w = 58, of_l->h = 16, of_l->hidden = page_e->hidden;
	zoom_c->x = tools_x(bar1, AT_ZOOM) + 3, zoom_c->y = bar1->y + 4, zoom_c->w = 76, zoom_c->h = 21, zoom_c->hidden = f || !tools_shown(bar1, AT_ZOOM);
	int fy = y + 4, fx = 8, show = finds && !f;
	Widget *l[] = {find_l, find_e, find_b[0], find_b[1], find_c[0], find_c[1], find_b[2]};
	for (int i = 0; i < 7; i++) {
		int w = i == 0 ? ui_text_w(find_l->text, 0) + 4 : i == 1 ? 180 : i == 4 || i == 5 ? ui_text_w(l[i]->text, 0) + 26 : ui_text_w(l[i]->text, 0) + 18;
		if (i == 6)
			fx = u->w - w - 8;
		l[i]->x = fx, l[i]->y = fy + (i == 0 ? 3 : i == 4 || i == 5 ? 2 : 0), l[i]->w = w, l[i]->h = i == 0 ? 16 : i == 1 ? 21 : i == 4 || i == 5 ? 18 : 22, l[i]->hidden = !show;
		fx += w + 8;
	}
	if (find_c[1]->x + find_c[1]->w > find_b[2]->x)
		find_c[1]->hidden = 1;
	if (find_c[0]->x + find_c[0]->w > find_b[2]->x)
		find_c[0]->hidden = 1;
	y += show ? 30 : 0;
	if (f)
		y = 0;
	int h = u->h - y - foot;
	panel->x = 0, panel->y = y, panel->w = side_w, panel->h = h, panel->hidden = !side_on;
	split->x = side_w, split->y = y, split->w = 4, split->h = h, split->hidden = !side_on;
	view->x = side_on ? side_w + 4 : 0, view->y = y, view->w = u->w - view->x, view->h = h < 10 ? 10 : h;
	status->x = 0, status->y = u->h - foot, status->w = u->w, status->h = foot ? foot : 1, status->hidden = f;
	if (src)
		view_layout();
}

void refresh(void)
{
	static char was[PATH_MAX + 64];
	char t[PATH_MAX + 64];
	if (!win)
		return;
	if (src)
		setf(t, sizeof t, "%s%s - %s", unsaved() ? "*" : "", base_name(), _("Deskpad Folio"));
	else
		setf(t, sizeof t, "%s", _("Deskpad Folio"));
	if (strcmp(t, was)) {
		setf(was, sizeof was, "%s", t);
		XStoreName(ui_display(), win->xwin, t);
		XChangeProperty(ui_display(), win->xwin, XInternAtom(ui_display(), "_NET_WM_NAME", False), XInternAtom(ui_display(), "UTF8_STRING", False), 8, PropModeReplace, (unsigned char *)t, (int)strlen(t));
	}
	if (win->focus != page_e) {
		*t = 0;
		if (src)
			setf(t, sizeof t, "%d", here + 1);
		if (strcmp(t, page_e->text))
			ui_set_text(page_e, t);
	}
	*t = 0;
	if (src)
		setf(t, sizeof t, _("of %d"), n_pages());
	if (strcmp(t, of_l->text))
		ui_set_text(of_l, t);
	zoom_shown();
	ui_damage(bar1), ui_damage(status);
	if (!bar2->hidden)
		ui_damage(bar2);
}

/* ---------- keys and the rest ---------- */

static int key(UiWindow *u, KeySym k, unsigned st)
{
	int c = (st & ControlMask) != 0, sh = (st & ShiftMask) != 0, al = (st & Mod1Mask) != 0, in = u->focus && u->focus->type == UI_EDIT;
	if (k >= XK_A && k <= XK_Z)
		k += XK_a - XK_A;
	if (typed_on() && !al && (!c || k == XK_a || k == XK_c || k == XK_x || k == XK_v || k == XK_Left || k == XK_Right || k == XK_Home || k == XK_End || k == XK_Return))
		return 0;
	if (al && (k == XK_Left || k == XK_Right)) {
		view_back(k == XK_Right);
		return 1;
	}
	if (c && !al) {
		int id = 0;
		switch (k) {
		case XK_o: id = M_OPEN; break;
		case XK_s: id = sh ? M_SAVE_AS : M_SAVE; break;
		case XK_p: id = M_PRINT; break;
		case XK_q: case XK_w: id = M_EXIT; break;
		case XK_z: id = sh ? M_REDO : M_UNDO; break;
		case XK_y: id = M_REDO; break;
		case XK_c: case XK_Insert: if (in) return 0; id = M_COPY; break;
		case XK_a: if (in || u->focus == panel) return 0; id = M_ALL; break;
		case XK_f: id = M_FIND; break;
		case XK_g: id = M_GOTO; break;
		case XK_r: id = sh ? M_TURN_L : M_TURN_R; break;
		case XK_plus: case XK_equal: case XK_KP_Add: id = M_IN; break;
		case XK_minus: case XK_underscore: case XK_KP_Subtract: id = M_OUT; break;
		case XK_bracketright: case XK_bracketleft: if (!src || src->kind != SRC_BOOK) return 0; id = k == XK_bracketright ? M_BIGGER : M_SMALLER; break;
		case XK_1: case XK_KP_1: id = M_100; break;
		case XK_2: case XK_KP_2: id = M_WIDE; break;
		case XK_0: case XK_KP_0: id = M_WHOLE; break;
		case XK_h: id = M_TOOL + T_HIGHLIGHT; break;
		case XK_Home: if (in) return 0; id = M_FIRST; break;
		case XK_End: if (in) return 0; id = M_LAST; break;
		default: return 0;
		}
		run(id);
		return 1;
	}
	switch (k) {
	case XK_F3: run(sh ? M_PREV : M_NEXT); return 1;
	case XK_F5: case XK_F11: if (src) run(M_FULL); return 1;
	case XK_F9: run(M_SIDE); return 1;
	case XK_Escape:
		if (in) {
			if (u->focus == page_e)
				u->focus = view, refresh(), ui_redraw(win);
			else
				find_open(0);
			return 1;
		}
		if (tool > T_HAND || note_on || words_chosen())
			return 0;
		if (full_on) {
			full_set(0);
			return 1;
		}
		if (finds) {
			find_open(0);
			return 1;
		}
		return 0;
	default: return 0;
	}
}

static void quit_(void) { clip_keep(), ui_close(win); }
static void closing(UiWindow *u) { (void)u, unless_unsaved(quit_); }
static int hook(XEvent *e) { return palette_event(e) || clip_event(e); }
static void overlay(UiWindow *u, Surface *s) { palette_draw(u, s); }
static void worked(Work *w)
{
	if (w->what == JOB_LOAD || !src)
		return;
	if (w->tag == TAG_FIND)
		find_worked(w);
	else
		view_worked(w);
}

int main(int argc, char **argv)
{
	int w, h;
	ui_set_class("deskpad-folio");
	if (ui_init()) {
		fprintf(stderr, "deskpad-folio: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	settings_load();
	ui_screen_size(&w, &h);
	win = ui_window("Deskpad Folio", w > 1000 ? 940 : w - 60, h > 860 ? 780 : h - 90, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-folio");
	ui_main_window(win);
	win->on_resize = layout, win->on_close = closing, win->on_key = key, win->on_overlay = overlay;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 10, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Go"), _("Mark"), _("Pages"), _("Help")};
	ui_set_items(menubar, menus, 7), menubar->on_change = menubar_clicked;
	rgb_to(&host.fill, mark_color), rgb_to(&host.pen, pen_color);
	split = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), split->draw = split_draw, split->event = split_event;
	bar1 = tools_add(win, 22, row1, LEN(row1), &host), bar2 = tools_add(win, 22 + TOOLS_H, row2, LEN(row2), &host);
	page_e = ui_add(win, UI_EDIT, 0, 0, 40, 21, ""), page_e->on_activate = page_typed;
	of_l = ui_add(win, UI_LABEL, 0, 0, 40, 16, "");
	zoom_c = ui_add(win, UI_COMBO, 0, 0, 76, 21, "");
	zoom_c->on_change = zoom_picked;
	find_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("Find:"));
	find_e = ui_add(win, UI_EDIT, 0, 0, 10, 21, ""), find_e->on_activate = find_go;
	find_b[0] = ui_add(win, UI_BUTTON, 0, 0, 10, 22, _("Next")), find_b[0]->on_change = find_next;
	find_b[1] = ui_add(win, UI_BUTTON, 0, 0, 10, 22, _("Previous")), find_b[1]->on_change = find_prev;
	find_c[0] = ui_add(win, UI_CHECK, 0, 0, 10, 18, _("Match case")), find_c[1] = ui_add(win, UI_CHECK, 0, 0, 10, 18, _("Whole words"));
	find_b[2] = ui_add(win, UI_BUTTON, 0, 0, 10, 22, _("Close")), find_b[2]->on_change = find_shut;
	panel = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), panel->draw = side_draw, panel->event = side_event, panel->on_text = side_key, panel->keep_ltr = 1;
	choice_c = ui_add(win, UI_COMBO, 0, 0, 10, 10, ""), choice_c->hidden = 1, choice_c->on_change = choice_made;
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = view_draw, view->event = view_event, view->on_text = view_key, view->has_caret = 1, view->keep_ltr = 1;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, ""), status->draw = status_draw;
	work_start(worked);
	layout(win);
	win->focus = view;
	refresh();
	ui_show(win);
	if (argc > 1) {
		char real[PATH_MAX];
		open_path(realpath(argv[1], real) ? real : argv[1]);
	}
	ui_run();
	win = NULL, view = panel = status = NULL;
	place_keep();
	work_stop();
	if (src)
		src->close();
	pdf_free(pdf);
	field_forget();
	return 0;
}
