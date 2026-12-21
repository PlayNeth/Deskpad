/* deskpad-pdf: lightweight Windows 2000-style Document / PDF Viewer backed by Poppler (pdfinfo + pdftoppm).
 * Renders pages asynchronously into a private temp folder and displays them with zoom, fit, rotation and scrolling. */
#include "ui.h"
#include "browse.h"
#include "image.h"
#include "job.h"
#include "i18n.h"
#include "version.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <dirent.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum {
	M_OPEN = 1, M_PRINT, M_PROPS, M_EXIT,
	M_ZOOM_IN, M_ZOOM_OUT, M_ZOOM_100, M_FIT_W, M_FIT_P, M_ROT_R, M_ROT_L,
	M_FIRST, M_PREV, M_NEXT, M_LAST,
	M_ABOUT
};

static UiWindow *win;
static Widget *menubar, *toolbar, *page_edit, *page_total_lbl, *canvas, *status_bar;
static Widget *tb_open, *tb_prev, *tb_next, *tb_zout, *tb_zin, *tb_fit, *tb_rot;

static char doc_path[PATH_MAX];
static char doc_title[256];
static char doc_author[256];
static char tmp_dir[64];
static int num_pages;
static int cur_page = 1;
static double page_pt_w = 612.0, page_pt_h = 792.0;   /* PDF points (72 DPI) */
static int zoom_pct = 100;
static int fit_mode = 1;   /* 0=manual, 1=fit width, 2=fit page */
static int rotation = 0;   /* 0, 90, 180, 270 */
static int scroll_x, scroll_y;
static int dragging, drag_sx, drag_sy, drag_ox, drag_oy;

static Image page_img;
static int rendering;
static Job *render_job, *info_job;
static size_t render_gen, info_gen;
static int has_poppler;
static char status_msg[256];

static int check_tool(const char *name)
{
	const char *dirs[] = {"/usr/bin", "/usr/sbin", "/bin", "/usr/local/bin", NULL};
	char p[256];
	for (int i = 0; dirs[i]; i++) {
		snprintf(p, sizeof p, "%s/%s", dirs[i], name);
		if (access(p, X_OK) == 0)
			return 1;
	}
	return 0;
}

static void free_image(void)
{
	free(page_img.px);
	page_img.px = NULL;
	page_img.w = page_img.h = 0;
}

static void cleanup_tmp(void)
{
	if (!tmp_dir[0]) return;
	DIR *d = opendir(tmp_dir);
	if (d) {
		struct dirent *de;
		while ((de = readdir(d))) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			char p[512];
			snprintf(p, sizeof p, "%s/%s", tmp_dir, de->d_name);
			unlink(p);
		}
		closedir(d);
	}
	rmdir(tmp_dir);
	tmp_dir[0] = '\0';
}

static int effective_dpi(void)
{
	double pw = (rotation == 90 || rotation == 270) ? page_pt_h : page_pt_w;
	double ph = (rotation == 90 || rotation == 270) ? page_pt_w : page_pt_h;
	if (pw < 10.0) pw = 612.0;
	if (ph < 10.0) ph = 792.0;

	int cw = canvas ? canvas->w - 36 : 700;
	int ch = canvas ? canvas->h - 36 : 500;
	if (cw < 120) cw = 120;
	if (ch < 120) ch = 120;

	double dpi;
	if (fit_mode == 1) {
		dpi = ((double)cw * 72.0) / pw;
		zoom_pct = (int)lround(dpi * 100.0 / 96.0);
	} else if (fit_mode == 2) {
		double dx = ((double)cw * 72.0) / pw;
		double dy = ((double)ch * 72.0) / ph;
		dpi = dx < dy ? dx : dy;
		zoom_pct = (int)lround(dpi * 100.0 / 96.0);
	} else {
		dpi = 96.0 * (double)zoom_pct / 100.0;
	}
	if (dpi < 24.0) dpi = 24.0;
	if (dpi > 300.0) dpi = 300.0;
	return (int)lround(dpi);
}

static void update_chrome(void)
{
	char title[PATH_MAX + 64];
	if (doc_path[0]) {
		const char *base = strrchr(doc_path, '/');
		base = base ? base + 1 : doc_path;
		snprintf(title, sizeof title, "%s - %s", doc_title[0] ? doc_title : base, _("Document Viewer"));
	} else {
		snprintf(title, sizeof title, "%s", _("Document Viewer"));
	}
	if (win) {
		XStoreName(ui_display(), win->xwin, title);
		Atom net_name = XInternAtom(ui_display(), "_NET_WM_NAME", False);
		Atom utf8 = XInternAtom(ui_display(), "UTF8_STRING", False);
		XChangeProperty(ui_display(), win->xwin, net_name, utf8, 8, PropModeReplace,
		                (const unsigned char *)title, (int)strlen(title));
	}

	char pb[32], tb[32];
	if (num_pages > 0) {
		snprintf(pb, sizeof pb, "%d", cur_page);
		snprintf(tb, sizeof tb, "/ %d", num_pages);
	} else {
		pb[0] = '\0';
		snprintf(tb, sizeof tb, "/ 0");
	}
	if (page_edit) {
		ui_set_text(page_edit, pb);
		page_edit->disabled = (num_pages <= 0);
	}
	if (page_total_lbl) ui_set_text(page_total_lbl, tb);
	if (tb_prev) tb_prev->disabled = (num_pages <= 0 || cur_page <= 1);
	if (tb_next) tb_next->disabled = (num_pages <= 0 || cur_page >= num_pages);
	if (tb_zout) tb_zout->disabled = (num_pages <= 0);
	if (tb_zin)  tb_zin->disabled = (num_pages <= 0);
	if (tb_fit)  tb_fit->disabled = (num_pages <= 0);
	if (tb_rot)  tb_rot->disabled = (num_pages <= 0);
	if (status_bar) ui_damage(status_bar);
	if (win) ui_redraw(win);
}

static void clamp_scroll(void)
{
	if (!canvas) return;
	int max_x = page_img.w + 32 - canvas->w;
	int max_y = page_img.h + 32 - canvas->h;
	if (max_x < 0) max_x = 0;
	if (max_y < 0) max_y = 0;
	if (scroll_x < 0) scroll_x = 0;
	if (scroll_y < 0) scroll_y = 0;
	if (scroll_x > max_x) scroll_x = max_x;
	if (scroll_y > max_y) scroll_y = max_y;
}

static void rotate_image_inplace(Image *img, int deg)
{
	if (!img->px || (deg != 90 && deg != 180 && deg != 270))
		return;
	int sw = img->w, sh = img->h;
	int dw = (deg == 180) ? sw : sh;
	int dh = (deg == 180) ? sh : sw;
	uint32_t *dst = malloc((size_t)dw * (size_t)dh * sizeof *dst);
	if (!dst) return;

	if (deg == 90) {
		int y = 0;
#ifdef __SSE2__
		for (; y + 4 <= sh; y += 4) {
			int x = 0;
			for (; x + 4 <= sw; x += 4) {
				__m128i r0 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 3) * (size_t)sw + x));
				__m128i r1 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 2) * (size_t)sw + x));
				__m128i r2 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 1) * (size_t)sw + x));
				__m128i r3 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 0) * (size_t)sw + x));
				__m128i a0 = _mm_unpacklo_epi32(r0, r1), a1 = _mm_unpackhi_epi32(r0, r1);
				__m128i a2 = _mm_unpacklo_epi32(r2, r3), a3 = _mm_unpackhi_epi32(r2, r3);
				int dc = sh - 4 - y;
				_mm_storeu_si128((__m128i *)(dst + (size_t)(x + 0) * (size_t)dw + dc), _mm_unpacklo_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(dst + (size_t)(x + 1) * (size_t)dw + dc), _mm_unpackhi_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(dst + (size_t)(x + 2) * (size_t)dw + dc), _mm_unpacklo_epi64(a1, a3));
				_mm_storeu_si128((__m128i *)(dst + (size_t)(x + 3) * (size_t)dw + dc), _mm_unpackhi_epi64(a1, a3));
			}
			for (int yy = y; yy < y + 4; yy++)
				for (int xx = x; xx < sw; xx++)
					dst[(size_t)xx * (size_t)dw + (size_t)(sh - 1 - yy)] = img->px[(size_t)yy * (size_t)sw + (size_t)xx];
		}
#endif
		for (; y < sh; y++)
			for (int x = 0; x < sw; x++)
				dst[(size_t)x * (size_t)dw + (size_t)(sh - 1 - y)] = img->px[(size_t)y * (size_t)sw + (size_t)x];
	} else if (deg == 180) {
		for (int y = 0; y < sh; y++) {
			const uint32_t *srow = img->px + (size_t)y * (size_t)sw;
			uint32_t *drow = dst + (size_t)(sh - 1 - y) * (size_t)dw;
			int x = 0;
#ifdef __SSE2__
			for (; x + 4 <= sw; x += 4) {
				__m128i v = _mm_loadu_si128((const __m128i *)(srow + x));
				_mm_storeu_si128((__m128i *)(drow + sw - 4 - x), _mm_shuffle_epi32(v, _MM_SHUFFLE(0, 1, 2, 3)));
			}
#endif
			for (; x < sw; x++)
				drow[sw - 1 - x] = srow[x];
		}
	} else {
		int y = 0;
#ifdef __SSE2__
		for (; y + 4 <= sh; y += 4) {
			int x = 0;
			for (; x + 4 <= sw; x += 4) {
				__m128i r0 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 0) * (size_t)sw + x));
				__m128i r1 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 1) * (size_t)sw + x));
				__m128i r2 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 2) * (size_t)sw + x));
				__m128i r3 = _mm_loadu_si128((const __m128i *)(img->px + (size_t)(y + 3) * (size_t)sw + x));
				__m128i a0 = _mm_unpacklo_epi32(r0, r1), a1 = _mm_unpackhi_epi32(r0, r1);
				__m128i a2 = _mm_unpacklo_epi32(r2, r3), a3 = _mm_unpackhi_epi32(r2, r3);
				_mm_storeu_si128((__m128i *)(dst + (size_t)(sw - 1 - x) * (size_t)dw + y), _mm_unpacklo_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(dst + (size_t)(sw - 2 - x) * (size_t)dw + y), _mm_unpackhi_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(dst + (size_t)(sw - 3 - x) * (size_t)dw + y), _mm_unpacklo_epi64(a1, a3));
				_mm_storeu_si128((__m128i *)(dst + (size_t)(sw - 4 - x) * (size_t)dw + y), _mm_unpackhi_epi64(a1, a3));
			}
			for (int yy = y; yy < y + 4; yy++)
				for (int xx = x; xx < sw; xx++)
					dst[(size_t)(sw - 1 - xx) * (size_t)dw + (size_t)yy] = img->px[(size_t)yy * (size_t)sw + (size_t)xx];
		}
#endif
		for (; y < sh; y++)
			for (int x = 0; x < sw; x++)
				dst[(size_t)(sw - 1 - x) * (size_t)dw + (size_t)y] = img->px[(size_t)y * (size_t)sw + (size_t)x];
	}
	free(img->px);
	img->px = dst;
	img->w = dw;
	img->h = dh;
}

static void on_render_done(int ok, const char *out, void *arg)
{
	size_t gen = (size_t)arg;
	char png_path[128];
	snprintf(png_path, sizeof png_path, "%s/page-%zu.png", tmp_dir, gen);
	if (gen != render_gen) {
		unlink(png_path);
		return;
	}
	int was_cancelled = render_job && job_cancelled(render_job);
	render_job = NULL;
	rendering = 0;
	if (was_cancelled) {
		unlink(png_path);
		return;
	}

	if (!ok) {
		unlink(png_path);
		snprintf(status_msg, sizeof status_msg, "%s%s%s",
		         _("Could not render page"), out && out[0] ? ": " : "", out ? out : "");
		if (status_bar) ui_damage(status_bar);
		if (canvas) ui_damage(canvas);
		return;
	}

	Image next = {0};
	int loaded = image_load(png_path, &next);
	unlink(png_path);
	if (loaded == 0) {
		if (rotation)
			rotate_image_inplace(&next, rotation);
		free_image();
		page_img = next;
		clamp_scroll();
		status_msg[0] = '\0';
	} else {
		snprintf(status_msg, sizeof status_msg, "%s", _("Could not load rendered page."));
	}
	if (canvas) ui_damage(canvas);
	if (status_bar) ui_damage(status_bar);
}

static void render_page(void)
{
	if (!doc_path[0] || num_pages <= 0 || !has_poppler)
		return;
	if (render_job) {
		job_cancel(render_job);
		render_job = NULL;
	}
	if (!tmp_dir[0]) {
		snprintf(tmp_dir, sizeof tmp_dir, "/tmp/deskpad-pdf-XXXXXX");
		if (!mkdtemp(tmp_dir)) {
			tmp_dir[0] = '\0';
			return;
		}
	}

	size_t gen = ++render_gen;
	int dpi = effective_dpi();
	char dpi_s[16], pg_s[16], out_prefix[128];
	snprintf(dpi_s, sizeof dpi_s, "%d", dpi);
	snprintf(pg_s, sizeof pg_s, "%d", cur_page);
	snprintf(out_prefix, sizeof out_prefix, "%s/page-%zu", tmp_dir, gen);

	const char *args[12] = {"pdftoppm", "-png", "-r", dpi_s, "-f", pg_s, "-l", pg_s, "-singlefile", "--", doc_path,
	                        out_prefix};
	char **argv = calloc(13, sizeof *argv);
	if (!argv) return;
	for (int i = 0; i < 12; i++) {
		argv[i] = strdup(args[i]);
		if (!argv[i]) {
			argv_free(argv);
			return;
		}
	}

	rendering = 1;
	snprintf(status_msg, sizeof status_msg, _("Rendering page %d..."), cur_page);
	if (status_bar) ui_damage(status_bar);
	render_job = job_run(argv, NULL, NULL, 1, NULL, on_render_done, (void *)gen);
	if (!render_job) {
		rendering = 0;
		snprintf(status_msg, sizeof status_msg, "%s", _("Failed to launch pdftoppm."));
	}
}

static void goto_page(int p)
{
	if (num_pages <= 0) return;
	if (p < 1) p = 1;
	if (p > num_pages) p = num_pages;
	if (p == cur_page && page_img.px) return;
	cur_page = p;
	scroll_x = scroll_y = 0;
	update_chrome();
	render_page();
}

/* pdfinfo's answer read: 0 when it's a PDF with pages. A title can hold line breaks that look like pdfinfo's own
   lines, but they all come before "Pages:" and "Page size:", which pdfinfo writes after them: the last of those
   are the real ones */
static int parse_pdf_info(const char *out)
{
	long pages = 0;
	char title[256] = "", author[256] = "";
	double pw = 612.0, ph = 792.0;
	int got_title = 0, got_author = 0;
	for (const char *line = out; *line; ) {
		const char *nl = strchr(line, '\n');
		size_t len = nl ? (size_t)(nl - line) : strlen(line);
		char l[1024];
		snprintf(l, sizeof l, "%.*s", (int)(len < sizeof l ? len : sizeof l - 1), line);
		char *v = strchr(l, ':');
		if (v)
			for (v++; *v == ' ' || *v == '\t'; v++)
				;
		if (!strncmp(l, "Pages:", 6)) {
			char *end;
			long n = strtol(v, &end, 10);
			pages = end != v && n > 0 && n < 10000000 ? n : 0;
		} else if (!strncmp(l, "Title:", 6) && !got_title++) {
			snprintf(title, sizeof title, "%s", v);
		} else if (!strncmp(l, "Author:", 7) && !got_author++) {
			snprintf(author, sizeof author, "%s", v);
		} else if (!strncmp(l, "Page size:", 10)) {
			double w = 0, h = 0;
			if (sscanf(l + 10, " %lf x %lf", &w, &h) == 2 && w > 10 && h > 10 && w < 1e6 && h < 1e6) {
				pw = w;
				ph = h;
			}
		}
		if (!nl) break;
		line = nl + 1;
	}
	if (pages <= 0)
		return -1;
	num_pages = (int)pages;
	snprintf(doc_title, sizeof doc_title, "%s", title);
	snprintf(doc_author, sizeof doc_author, "%s", author);
	page_pt_w = pw;
	page_pt_h = ph;
	return 0;
}

static char info_path[PATH_MAX];

static void info_timeout(void *arg)
{
	if ((size_t)arg == info_gen && info_job)   /* (a damaged file it goes round in: given up on) */
		job_cancel(info_job);
}

static void cant_open(const char *path)
{
	char msg[PATH_MAX + 128];
	snprintf(msg, sizeof msg, _("Could not open \"%s\".\nMake sure it is a valid PDF document."), path);
	ui_message(_("Document Viewer"), msg);
}

static void on_info_done(int ok, const char *out, void *arg)
{
	if ((size_t)arg != info_gen)   /* (another one opened since) */
		return;
	info_job = NULL;
	ui_timer_cancel(info_timeout, arg);
	if (!ok || parse_pdf_info(out) != 0) {
		cant_open(info_path);
		return;
	}
	snprintf(doc_path, sizeof doc_path, "%s", info_path);
	cur_page = 1;
	rotation = 0;
	scroll_x = scroll_y = 0;
	free_image();
	update_chrome();
	render_page();
}

/* pdfinfo first, in the background (a damaged file can't freeze the window); the document's shown once it's said
   what it is */
static void open_document(const char *path)
{
	if (!path || !path[0]) return;
	if (!has_poppler) {
		ui_message(_("Document Viewer"),
		           _("Poppler tools (pdftoppm and pdfinfo) are not installed.\nInstall the poppler package to view PDF files."));
		return;
	}
	if (info_job)
		job_cancel(info_job);
	info_job = NULL;
	size_t gen = ++info_gen;
	snprintf(info_path, sizeof info_path, "%s", path);
	char **argv = calloc(4, sizeof *argv);
	if (argv && (argv[0] = strdup("pdfinfo")) && (argv[1] = strdup("--")))
		argv[2] = strdup(path);
	if (!argv || !argv[2]) {
		argv_free(argv);
		cant_open(path);
		return;
	}
	info_job = job_run(argv, NULL, NULL, 1, NULL, on_info_done, (void *)gen);
	if (!info_job) {
		cant_open(path);
		return;
	}
	ui_timer(20000, info_timeout, (void *)gen);
}

static void on_file_picked(const char *path)
{
	open_document(path);
}

static void prompt_open(void)
{
	static const char *const exts[] = {".pdf", NULL};
	const char *start = doc_path[0] ? doc_path : getenv("HOME");
	file_browse(win, start, exts, "application-pdf", on_file_picked);
}

static void do_print(void)
{
	if (!doc_path[0]) return;
	if (!check_tool("lp")) {
		ui_message(_("Print"), _("CUPS (lp) is not installed. Install cups to print documents."));
		return;
	}
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			setsid();
			execlp("lp", "lp", "--", doc_path, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
			;
	snprintf(status_msg, sizeof status_msg, "%s", _("Sent document to the default printer."));
	if (status_bar) ui_damage(status_bar);
}

static void show_props(void)
{
	if (!doc_path[0]) return;
	char msg[PATH_MAX + 512];
	snprintf(msg, sizeof msg,
	         _("File: %s\nTitle: %s\nAuthor: %s\nPages: %d\nPage size: %.0f x %.0f pt"),
	         doc_path,
	         doc_title[0] ? doc_title : _("(none)"),
	         doc_author[0] ? doc_author : _("(none)"),
	         num_pages, page_pt_w, page_pt_h);
	ui_message(_("Document Properties"), msg);
}

static void zoom_by(int delta)
{
	if (num_pages <= 0) return;
	fit_mode = 0;
	zoom_pct += delta;
	if (zoom_pct < 25) zoom_pct = 25;
	if (zoom_pct > 300) zoom_pct = 300;
	update_chrome();
	render_page();
}

static void on_menu_item(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_OPEN:    prompt_open(); break;
	case M_PRINT:   do_print(); break;
	case M_PROPS:   show_props(); break;
	case M_EXIT:    ui_quit(); break;
	case M_ZOOM_IN: zoom_by(25); break;
	case M_ZOOM_OUT: zoom_by(-25); break;
	case M_ZOOM_100: fit_mode = 0; zoom_pct = 100; update_chrome(); render_page(); break;
	case M_FIT_W:   fit_mode = 1; update_chrome(); render_page(); break;
	case M_FIT_P:   fit_mode = 2; update_chrome(); render_page(); break;
	case M_ROT_R:   rotation = (rotation + 90) % 360; render_page(); break;
	case M_ROT_L:   rotation = (rotation + 270) % 360; render_page(); break;
	case M_FIRST:   goto_page(1); break;
	case M_PREV:    goto_page(cur_page - 1); break;
	case M_NEXT:    goto_page(cur_page + 1); break;
	case M_LAST:    goto_page(num_pages); break;
	case M_ABOUT: {
		char msg[256];
		snprintf(msg, sizeof msg, _("Deskpad Document Viewer %s\n\nLightweight PDF viewer powered by Poppler."),
		         DESKPAD_VERSION);
		ui_message(_("About Document Viewer"), msg);
		break;
	}
	}
}

static void on_menubar(Widget *wd)
{
	int has_doc = doc_path[0] && num_pages > 0;
	switch (wd->value) {
	case 0: {
		UiMenuItem m[] = {
			{.label = _("Open...\tCtrl+O"), .id = M_OPEN},
			{.label = _("Print..."), .id = M_PRINT, .disabled = !has_doc},
			{.label = _("Properties..."), .id = M_PROPS, .disabled = !has_doc},
			{.separator = 1},
			{.label = _("Exit\tCtrl+Q"), .id = M_EXIT},
		};
		ui_menubar_open(wd, m, 5, on_menu_item);
		break;
	}
	case 1: {
		UiMenuItem m[] = {
			{.label = _("Zoom In\t+"), .id = M_ZOOM_IN, .disabled = !has_doc},
			{.label = _("Zoom Out\t-"), .id = M_ZOOM_OUT, .disabled = !has_doc},
			{.label = _("Actual Size (100%)\t0"), .id = M_ZOOM_100, .disabled = !has_doc, .checked = (fit_mode == 0 && zoom_pct == 100)},
			{.label = _("Fit Width"), .id = M_FIT_W, .disabled = !has_doc, .checked = (fit_mode == 1)},
			{.label = _("Fit Page"), .id = M_FIT_P, .disabled = !has_doc, .checked = (fit_mode == 2)},
			{.separator = 1},
			{.label = _("Rotate Right\tR"), .id = M_ROT_R, .disabled = !has_doc},
			{.label = _("Rotate Left"), .id = M_ROT_L, .disabled = !has_doc},
		};
		ui_menubar_open(wd, m, 8, on_menu_item);
		break;
	}
	case 2: {
		UiMenuItem m[] = {
			{.label = _("First Page\tHome"), .id = M_FIRST, .disabled = !has_doc || cur_page <= 1},
			{.label = _("Previous Page\tPgUp"), .id = M_PREV, .disabled = !has_doc || cur_page <= 1},
			{.label = _("Next Page\tPgDn"), .id = M_NEXT, .disabled = !has_doc || cur_page >= num_pages},
			{.label = _("Last Page\tEnd"), .id = M_LAST, .disabled = !has_doc || cur_page >= num_pages},
		};
		ui_menubar_open(wd, m, 4, on_menu_item);
		break;
	}
	case 3: {
		UiMenuItem m[] = {
			{.label = _("About Document Viewer..."), .id = M_ABOUT},
		};
		ui_menubar_open(wd, m, 1, on_menu_item);
		break;
	}
	}
}

static void on_tb_open(Widget *wd) { (void)wd; prompt_open(); }
static void on_tb_prev(Widget *wd) { (void)wd; goto_page(cur_page - 1); }
static void on_tb_next(Widget *wd) { (void)wd; goto_page(cur_page + 1); }
static void on_tb_zout(Widget *wd) { (void)wd; zoom_by(-25); }
static void on_tb_zin(Widget *wd)  { (void)wd; zoom_by(25); }
static void on_tb_fit(Widget *wd)
{
	(void)wd;
	fit_mode = (fit_mode == 1) ? 2 : 1;
	update_chrome();
	render_page();
}
static void on_tb_rot(Widget *wd)
{
	(void)wd;
	rotation = (rotation + 90) % 360;
	render_page();
}
static void on_page_enter(Widget *wd)
{
	int p = atoi(wd->text);
	if (p >= 1 && p <= num_pages)
		goto_page(p);
	else
		update_chrome();
}

static void draw_canvas(Widget *wd, Surface *s)
{
	Display *dpy = ui_display();
	GC gc = draw_gc();
	int scr = DefaultScreen(dpy);
	const RGB bg = {128, 128, 128};
	const RGB shadow = {72, 72, 72};

	fill(s->pm, wd->x, wd->y, wd->w, wd->h, bg);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);

	int ix = wd->x + 2, iy = wd->y + 2, iw = wd->w - 4, ih = wd->h - 4;
	if (iw <= 0 || ih <= 0) return;

	if (!doc_path[0] || num_pages <= 0) {
		BFont *f = ui_font(0);
		const char *msg = has_poppler
		                  ? _("Open a PDF document (File > Open, or Ctrl+O).")
		                  : _("Install poppler (pdftoppm and pdfinfo) to view PDF files.");
		int tw = font_width(f, msg, -1);
		int tx = ix + (iw - tw) / 2;
		int ty = iy + (ih - font_height(f)) / 2 + font_ascent(f);
		font_draw(f, s, tx, ty, (RGB){255, 255, 255}, msg, -1);
		return;
	}

	if (!page_img.px) {
		BFont *f = ui_font(0);
		const char *msg = rendering ? _("Rendering page...") : _("Unable to display page.");
		int tw = font_width(f, msg, -1);
		font_draw(f, s, ix + (iw - tw) / 2, iy + (ih - font_height(f)) / 2 + font_ascent(f),
		          (RGB){255, 255, 255}, msg, -1);
		return;
	}

	clamp_scroll();
	int ox = (page_img.w + 32 <= iw) ? ix + (iw - page_img.w) / 2 : ix + 16 - scroll_x;
	int oy = (page_img.h + 32 <= ih) ? iy + (ih - page_img.h) / 2 : iy + 16 - scroll_y;

	XRectangle clip = {(short)ix, (short)iy, (unsigned short)iw, (unsigned short)ih};
	XSetClipRectangles(dpy, gc, 0, 0, &clip, 1, Unsorted);

	/* drop shadow + 1px dark page border */
	fill(s->pm, ox + 4, oy + 4, page_img.w, page_img.h, shadow);
	fill(s->pm, ox - 1, oy - 1, page_img.w + 2, page_img.h + 2, (RGB){48, 48, 48});

	/* blit visible portion of the page image */
	int vx0 = ox < ix ? ix - ox : 0;
	int vy0 = oy < iy ? iy - oy : 0;
	int vx1 = (ox + page_img.w > ix + iw) ? (ix + iw - ox) : page_img.w;
	int vy1 = (oy + page_img.h > iy + ih) ? (iy + ih - oy) : page_img.h;
	if (vx1 > vx0 && vy1 > vy0) {
		XImage *xi = XCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)DefaultDepth(dpy, scr),
		                          ZPixmap, 0, (char *)page_img.px,
		                          (unsigned)page_img.w, (unsigned)page_img.h, 32,
		                          page_img.w * 4);
		if (xi) {
			XPutImage(dpy, s->pm, gc, xi, vx0, vy0, ox + vx0, oy + vy0,
			          (unsigned)(vx1 - vx0), (unsigned)(vy1 - vy0));
			xi->data = NULL;
			XDestroyImage(xi);
		}
	}
	XSetClipMask(dpy, gc, None);
}

static int canvas_event(Widget *wd, XEvent *e)
{
	if (e->type == ButtonPress) {
		int b = (int)e->xbutton.button;
		if (b == 4 || b == 5) {
			if (e->xbutton.state & ControlMask) {
				zoom_by(b == 4 ? 15 : -15);
				return 1;
			}
			int step = 64;
			int old_y = scroll_y;
			scroll_y += (b == 5 ? step : -step);
			clamp_scroll();
			if (scroll_y == old_y && num_pages > 1) {
				if (b == 5 && cur_page < num_pages)
					goto_page(cur_page + 1);
				else if (b == 4 && cur_page > 1)
					goto_page(cur_page - 1);
			} else {
				ui_damage(wd);
			}
			return 1;
		}
		if (b == 1 && page_img.px) {
			dragging = 1;
			drag_sx = e->xbutton.x;
			drag_sy = e->xbutton.y;
			drag_ox = scroll_x;
			drag_oy = scroll_y;
			return 1;
		}
	} else if (e->type == MotionNotify && dragging) {
		scroll_x = drag_ox - (e->xmotion.x - drag_sx);
		scroll_y = drag_oy - (e->xmotion.y - drag_sy);
		clamp_scroll();
		ui_damage(wd);
		return 1;
	} else if (e->type == ButtonRelease && e->xbutton.button == 1 && dragging) {
		dragging = 0;
		return 1;
	}
	return 0;
}

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	int w_zoom = 110, w_pg = 130;
	int w_main = wd->w - w_zoom - w_pg - 8;
	if (w_main < 80) w_main = 80;
	BFont *f = ui_font(0);
	int ty = wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f);

	bevel(s->pm, wd->x, wd->y, w_main, wd->h, BEVEL_THIN_IN);
	const char *left = status_msg[0] ? status_msg : (doc_path[0] ? doc_path : _("Ready"));
	font_draw_fit(f, s, wd->x + 5, ty, w_main - 10, C_TEXT, left);

	int px = wd->x + w_main + 4;
	bevel(s->pm, px, wd->y, w_pg, wd->h, BEVEL_THIN_IN);
	char pg[64];
	if (num_pages > 0)
		snprintf(pg, sizeof pg, _("Page %d of %d"), cur_page, num_pages);
	else
		snprintf(pg, sizeof pg, "%s", _("No document"));
	font_draw_fit(f, s, px + 5, ty, w_pg - 10, C_TEXT, pg);

	int zx = px + w_pg + 4;
	int zw = wd->w - (zx - wd->x);
	if (zw > 2) {
		bevel(s->pm, zx, wd->y, zw, wd->h, BEVEL_THIN_IN);
		char zm[48];
		if (fit_mode == 1)
			snprintf(zm, sizeof zm, _("Fit Width (%d%%)"), zoom_pct);
		else if (fit_mode == 2)
			snprintf(zm, sizeof zm, _("Fit Page (%d%%)"), zoom_pct);
		else
			snprintf(zm, sizeof zm, "%d%%", zoom_pct);
		if (zw > 10)
			font_draw_fit(f, s, zx + 5, ty, zw - 10, C_TEXT, zm);
	}
}

static void draw_toolbar_bg(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	line(s->pm, wd->x, wd->y + wd->h - 1, wd->x + wd->w - 1, wd->y + wd->h - 1, C_SHADOW);
}

static void on_resize_rerender(void *arg)
{
	(void)arg;
	if (fit_mode != 0 && doc_path[0] && num_pages > 0)
		render_page();
}

static void layout(UiWindow *uw)
{
	int mh = 20, th = 30, sh = 20;
	menubar->x = 0; menubar->y = 0; menubar->w = uw->w; menubar->h = mh;
	toolbar->x = 0; toolbar->y = mh; toolbar->w = uw->w; toolbar->h = th;

	int x = 6, ty = mh + 3, bh = 23;
	int w_open = ui_text_w(_("Open"), 0) + 16;
	int w_prev = ui_text_w(_("Prev"), 0) + 16;
	int w_next = ui_text_w(_("Next"), 0) + 16;
	int w_fit  = ui_text_w(_("Fit"), 0) + 16;
	int w_rot  = ui_text_w(_("Rotate"), 0) + 16;
	if (w_open < 54) w_open = 54;
	if (w_prev < 50) w_prev = 50;
	if (w_next < 50) w_next = 50;
	if (w_fit < 46) w_fit = 46;
	if (w_rot < 56) w_rot = 56;

	tb_open->x = x; tb_open->y = ty; tb_open->w = w_open; tb_open->h = bh; x += w_open + 8;
	tb_prev->x = x; tb_prev->y = ty; tb_prev->w = w_prev; tb_prev->h = bh; x += w_prev + 4;
	page_edit->x = x; page_edit->y = ty + 1; page_edit->w = 42; page_edit->h = 21; x += 46;
	page_total_lbl->x = x; page_total_lbl->y = ty + 4; page_total_lbl->w = 46; page_total_lbl->h = 16; x += 48;
	tb_next->x = x; tb_next->y = ty; tb_next->w = w_next; tb_next->h = bh; x += w_next + 8;
	tb_zout->x = x; tb_zout->y = ty; tb_zout->w = 26; tb_zout->h = bh; x += 30;
	tb_zin->x = x;  tb_zin->y = ty;  tb_zin->w = 26;  tb_zin->h = bh;  x += 30;
	tb_fit->x = x;  tb_fit->y = ty;  tb_fit->w = w_fit; tb_fit->h = bh; x += w_fit + 4;
	tb_rot->x = x;  tb_rot->y = ty;  tb_rot->w = w_rot; tb_rot->h = bh;

	int ch = uw->h - mh - th - sh - 2;
	if (ch < 1) ch = 1;
	int sw = uw->w - 4;
	if (sw < 1) sw = 1;
	canvas->x = 0; canvas->y = mh + th; canvas->w = uw->w; canvas->h = ch;
	status_bar->x = 2; status_bar->y = uw->h - sh; status_bar->w = sw; status_bar->h = sh - 2;

	if (fit_mode != 0 && doc_path[0] && num_pages > 0) {
		ui_timer_cancel(on_resize_rerender, NULL);
		ui_timer(140, on_resize_rerender, NULL);
	}
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int ctrl = state & ControlMask;
	if (ctrl && (sym == XK_o || sym == XK_O)) { prompt_open(); return 1; }
	if (ctrl && (sym == XK_q || sym == XK_Q)) { ui_quit(); return 1; }
	if (ctrl && (sym == XK_p || sym == XK_P)) { do_print(); return 1; }
	if (win->focus == page_edit) return 0;

	if (sym == XK_Page_Down || sym == XK_Right || sym == XK_space) { goto_page(cur_page + 1); return 1; }
	if (sym == XK_Page_Up || sym == XK_Left) { goto_page(cur_page - 1); return 1; }
	if (sym == XK_Home) { goto_page(1); return 1; }
	if (sym == XK_End)  { goto_page(num_pages); return 1; }
	if (sym == XK_Down) { scroll_y += 48; clamp_scroll(); ui_damage(canvas); return 1; }
	if (sym == XK_Up)   { scroll_y -= 48; clamp_scroll(); ui_damage(canvas); return 1; }
	if (sym == XK_plus || sym == XK_equal || sym == XK_KP_Add) { zoom_by(25); return 1; }
	if (sym == XK_minus || sym == XK_KP_Subtract) { zoom_by(-25); return 1; }
	if (sym == XK_0 || sym == XK_KP_0) { fit_mode = 0; zoom_pct = 100; update_chrome(); render_page(); return 1; }
	if ((sym == XK_r || sym == XK_R) && !(state & Mod1Mask)) { rotation = (rotation + 90) % 360; render_page(); return 1; }
	return 0;
}

static void on_close(UiWindow *uw)
{
	(void)uw;
	ui_quit();
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-pdf");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-pdf: can't open the display\n");
		return 1;
	}
	has_poppler = check_tool("pdftoppm") && check_tool("pdfinfo");

	win = ui_window(_("Document Viewer"), 780, 600, 0);
	if (!win) return 1;
	ui_window_icon_named(win, "application-pdf");
	win->on_resize = layout;
	win->on_key = on_key;
	win->on_close = on_close;

	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 20, "");
	const char *menus[] = {_("File"), _("View"), _("Go"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = on_menubar;

	toolbar = ui_add(win, UI_CUSTOM, 0, 20, 10, 30, "");
	toolbar->draw = draw_toolbar_bg;

	tb_open = ui_add(win, UI_BUTTON, 0, 0, 56, 23, _("Open"));
	tb_open->on_change = on_tb_open;
	tb_prev = ui_add(win, UI_BUTTON, 0, 0, 52, 23, _("Prev"));
	tb_prev->on_change = on_tb_prev;
	page_edit = ui_add(win, UI_EDIT, 0, 0, 42, 21, "");
	page_edit->on_activate = on_page_enter;
	page_total_lbl = ui_add(win, UI_LABEL, 0, 0, 46, 16, "/ 0");
	tb_next = ui_add(win, UI_BUTTON, 0, 0, 52, 23, _("Next"));
	tb_next->on_change = on_tb_next;
	tb_zout = ui_add(win, UI_BUTTON, 0, 0, 26, 23, "-");
	tb_zout->on_change = on_tb_zout;
	tb_zin = ui_add(win, UI_BUTTON, 0, 0, 26, 23, "+");
	tb_zin->on_change = on_tb_zin;
	tb_fit = ui_add(win, UI_BUTTON, 0, 0, 48, 23, _("Fit"));
	tb_fit->on_change = on_tb_fit;
	tb_rot = ui_add(win, UI_BUTTON, 0, 0, 56, 23, _("Rotate"));
	tb_rot->on_change = on_tb_rot;

	canvas = ui_add(win, UI_CUSTOM, 0, 50, 10, 10, "");
	canvas->draw = draw_canvas;
	canvas->event = canvas_event;
	canvas->keep_ltr = 1;   /* (the pages as they print, in a window laid out right to left) */

	status_bar = ui_add(win, UI_CUSTOM, 0, 0, 10, 18, "");
	status_bar->draw = draw_status;

	layout(win);
	update_chrome();
	ui_show(win);

	if (argc > 1 && argv[1][0])
		open_document(argv[1]);

	ui_run();
	if (render_job) job_cancel(render_job);
	if (info_job) job_cancel(info_job);
	free_image();
	cleanup_tmp();
	return 0;
}
