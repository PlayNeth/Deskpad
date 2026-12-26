/* File > Render As: where, in what format, at what size and quality; then the render on a thread of its own (a
 * snapshot of the project, its own renderer and mixer), a progress window with Cancel meanwhile. And File >
 * Properties: the project's picture size and frame rate. */
#define _GNU_SOURCE
#include "mm.h"
#include "browse.h"
#include "util.h"

#include <X11/Xutil.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *const fmt_names[MM_FORMAT_COUNT] = {
    N_("MP4 (H.264, AAC)"), N_("MP4 (HEVC, AAC)"), N_("WebM (VP9, Opus)"), N_("WebM (AV1, Opus)"), N_("Matroska (H.264, FLAC)"),
    N_("QuickTime (ProRes 422)"), N_("Animated GIF"), N_("PNG Image Sequence"), N_("Audio Only: FLAC"), N_("Audio Only: MP3"),
    N_("Audio Only: WAV"), N_("Audio Only: Ogg")};

static const struct { int w, h; } sizes[] = {{0, 0}, {3840, 2160}, {2560, 1440}, {1920, 1080}, {1280, 720}, {854, 480}};
static const int qualities[] = {90, 75, 55};
/* (the cards' encoders by MmHw, as moviemaker.conf has them and as the menu says them: the makers' own names) */
static const char *const hw_keys[MM_HW_COUNT] = {"off", "vaapi", "qsv", "nvenc"};
static const char *const hw_names[MM_HW_COUNT] = {N_("Off (processor only)"), N_("Graphics card (VA-API)"),
                                                  "Intel Quick Sync Video", "NVIDIA NVENC"};

/* ---------- the render ---------- */

typedef struct {
	Project *p;
	MmExportSettings s;
	char path[PATH_MAX];
	double t0, t1;
	volatile int cancel;
	volatile double progress;
	volatile int finished, ok;
	char err[256];
	char lost[PATH_MAX];   /* (the project's file that couldn't be read: "" none) */
	char encoder[64];
	int hw_decode;
	pthread_t thr;
} Job;

static Job *job;

static void job_free(Job *j)
{
	project_snapshot_free(j->p);
	free(j);
	titles_keep(0, 0);
}

/* a file of the project's gone since the render began (a stick pulled out, the network): said, and it ends there */
static int file_lost(Job *j, const Renderer *r, const Mixer *m)
{
	const char *path = renderer_lost(r) ? renderer_lost(r) : mixer_lost(m);
	if (!path)
		return 0;
	snprintf(j->lost, sizeof j->lost, "%s", path);
	snprintf(j->err, sizeof j->err, "%s", _("The file couldn't be read."));
	return 1;
}

/* the events whose files weren't there to begin with stay empty, as was said when the project opened */
static void leave_out_missing(Project *p)
{
	for (int i = 0; i < p->ntr; i++)
		for (int k = 0; k < p->tr[i].nev; k++) {
			Event *e = &p->tr[i].ev[k];
			MediaInfo *mi = e->path && access(e->path, F_OK) == 0 ? media_info(e->path) : NULL;
			if (e->path && !(mi && mi->ok))
				free(e->path), e->path = NULL;
		}
}

static void *render_main(void *arg)
{
	Job *j = arg;
	Renderer *r = renderer_new(j->hw_decode);
	Mixer *m = mixer_new();
	MmExport *e = r && m ? mm_export_open(j->path, &j->s, j->err, sizeof j->err) : NULL;
	int video = mm_format_has_video(j->s.format), audio = mm_format_has_audio(j->s.format);
	double fps = (double)j->s.fps_num / j->s.fps_den;
	int w = j->s.w & ~1, h = j->s.h & ~1;
	uint32_t *px = e && video ? malloc(sizeof *px * (size_t)w * (size_t)h) : NULL;
	float *pcm = e && audio ? malloc(sizeof *pcm * MM_RATE * 2) : NULL;
	int bad = !e || (video && !px) || (audio && !pcm);
	if (e)
		snprintf(j->encoder, sizeof j->encoder, "%s", mm_export_encoder(e));
	double len = j->t1 - j->t0;
	long long nframes = video ? (long long)ceil(len * fps - 1e-6) : 0, done_s = 0;
	long long total_s = (long long)llround(len * MM_RATE);
	if (video) {
		for (long long i = 0; i < nframes && !bad && !j->cancel; i++) {
			double t = j->t0 + i / fps;
			render_frame(r, j->p, t, px, w, h);
			if (file_lost(j, r, m) || mm_export_video(e, px, w) < 0)
				bad = 1;
			if (audio && !bad) {   /* (the sound up to this frame's end) */
				long long want = (long long)llround((i + 1) * MM_RATE / fps);
				want = want > total_s ? total_s : want;
				while (done_s < want && !bad) {
					int n = (int)(want - done_s > MM_RATE ? MM_RATE : want - done_s);
					mix(m, j->p, j->t0 + (double)done_s / MM_RATE, pcm, n, NULL);
					bad = file_lost(j, r, m) || mm_export_audio(e, pcm, n) < 0;
					done_s += n;
				}
			}
			j->progress = (double)(i + 1) / nframes;
		}
	} else
		while (done_s < total_s && !bad && !j->cancel) {
			int n = (int)(total_s - done_s > MM_RATE ? MM_RATE : total_s - done_s);
			mix(m, j->p, j->t0 + (double)done_s / MM_RATE, pcm, n, NULL);
			bad = file_lost(j, r, m) || mm_export_audio(e, pcm, n) < 0;
			done_s += n;
			j->progress = (double)done_s / total_s;
		}
	if (e) {
		if (bad || j->cancel) {
			if (!*j->err)
				snprintf(j->err, sizeof j->err, "%s", _("The video couldn't be written."));
			mm_export_abort(e);
		} else if (mm_export_close(e, j->err, sizeof j->err) == 0)
			j->ok = 1;
	} else if (!*j->err)
		snprintf(j->err, sizeof j->err, "%s", _("There isn't enough memory."));
	free(px), free(pcm);
	renderer_free(r);
	mixer_free(m);
	j->finished = 1;
	return NULL;
}

/* ---------- the progress window ---------- */

static UiWindow *pwin;
static Widget *p_bar, *p_label, *p_time, *p_cancel;
static time_t p_started;

static void pwin_gone(UiWindow *u)
{
	(void)u;
	pwin = NULL;
	if (job && !job->finished)   /* (its own close button: as Cancel) */
		job->cancel = 1;
}

static void p_cancel_clicked(Widget *w)
{
	(void)w;
	if (job)
		job->cancel = 1;
	ui_set_text(p_label, _("Stopping..."));
	p_cancel->disabled = 1;
	ui_redraw(pwin);
}

static void job_poll(void *arg)
{
	(void)arg;
	if (!job)
		return;
	if (!job->finished) {
		if (pwin) {
			p_bar->value = (int)(job->progress * 1000);
			time_t el = time(NULL) - p_started;
			char t[160];
			if (job->progress > 0.02) {
				long left = (long)(el / job->progress - el);
				snprintf(t, sizeof t, _("Time elapsed: %ld:%02ld    Time left: about %ld:%02ld"), (long)el / 60, (long)el % 60,
				         left / 60, left % 60);
			} else
				snprintf(t, sizeof t, _("Time elapsed: %ld:%02ld"), (long)el / 60, (long)el % 60);
			ui_set_text(p_time, t);
			ui_redraw(pwin);
		}
		ui_timer(200, job_poll, NULL);
		return;
	}
	pthread_join(job->thr, NULL);
	int ok = job->ok, cancelled = job->cancel;
	char msg[900];
	if (ok) {
		snprintf(msg, sizeof msg, _("The video was rendered:\n%.700s"), job->path);
		const char *hwe = mm_hw_encoder(job->s.format, (MmHw)job->s.hw);
		if (hwe) {   /* (the card's encoder chosen: whether it was the one used, it having fallen back if not) */
			size_t n = strlen(msg);
			if (!strcmp(job->encoder, hwe))
				snprintf(msg + n, sizeof msg - n, _("\n\nEncoded by %s."), _(hw_names[job->s.hw]));
			else
				snprintf(msg + n, sizeof msg - n, "\n\n%s", _("The graphics card's encoder couldn't be used, so the processor's was."));
		}
	} else
		snprintf(msg, sizeof msg, "%.500s\n\n%.300s", *job->lost ? job->lost : job->path, job->err);
	job_free(job);
	job = NULL;
	if (pwin)
		ui_close(pwin);
	if (!cancelled)
		ui_message(_("Render As"), msg);
	mm_status(ok ? _("Rendered.") : cancelled ? _("Render cancelled.") : _("The render failed."));
}

static void progress_window(UiWindow *owner, const char *path)
{
	pwin = ui_window(_("Rendering"), 420, 132, 1);
	if (!pwin)
		return;
	pwin->on_destroy = pwin_gone;
	char t[600];
	snprintf(t, sizeof t, _("Rendering %.400s..."), path_name(path));
	p_label = ui_add(pwin, UI_LABEL, 12, 12, 396, 16, t);
	p_label->clip = 1;
	p_bar = ui_add(pwin, UI_PROGRESS, 12, 36, 396, 18, "");
	p_bar->max = 1000;
	p_time = ui_add(pwin, UI_LABEL, 12, 62, 396, 16, "");
	p_cancel = ui_add(pwin, UI_BUTTON, 420 - 12 - 75, 132 - 35, 75, 23, _("Cancel"));
	p_cancel->is_cancel = 1, p_cancel->on_change = p_cancel_clicked;
	XSetTransientForHint(ui_display(), pwin->xwin, owner->xwin);
	ui_show(pwin);
}

/* ---------- the dialog ---------- */

static UiWindow *dlg, *owner_win;
static Widget *d_folder, *d_name, *d_list, *d_size, *d_quality, *d_info, *d_loop, *d_hw;
static int fmt_of_row[MM_FORMAT_COUNT], nrows;
static MmHw hw_of_row[MM_HW_COUNT];
static int want_hw;   /* (the encoder chosen, kept while formats without it are looked at; -1: none chosen yet) */

static int chosen_format(void)
{
	return d_list->value >= 0 && d_list->value < nrows ? fmt_of_row[d_list->value] : -1;
}

static void out_size(int *w, int *h)
{
	int k = d_size->value >= 0 && d_size->value < (int)(sizeof sizes / sizeof *sizes) ? d_size->value : 0;
	if (!sizes[k].w) {
		*w = P.w, *h = P.h;
		return;
	}
	/* (the template's height, the width keeping the project's shape: a vertical project stays vertical) */
	*h = P.w >= P.h ? sizes[k].h : sizes[k].w;
	*w = (int)lround((double)*h * P.w / P.h);
	*w &= ~1, *h &= ~1;
}

/* the hardware encoders offered: those this format has that open on this computer (tried the first time a format
   is chosen, then known), the one chosen kept if it's there; none chosen yet: the first there, NVENC's before Quick
   Sync's before VA-API's */
static void hw_items(int f)
{
	const char *items[MM_HW_COUNT];
	int n = 0, sel = 0;
	for (int k = 0; k < MM_HW_COUNT; k++)
		if (k == MM_HW_OFF || (f >= 0 && mm_hw_usable((MmFormat)f, (MmHw)k))) {
			if (k == want_hw)
				sel = n;
			hw_of_row[n] = (MmHw)k;
			items[n++] = _(hw_names[k]);
		}
	if (want_hw < 0)
		for (int k = MM_HW_COUNT - 1; k > MM_HW_OFF && !sel; k--)
			for (int i = 1; i < n; i++)
				if (hw_of_row[i] == (MmHw)k)
					sel = i;
	ui_set_items(d_hw, items, n);
	d_hw->value = sel;
	d_hw->disabled = n < 2;
}

static void hw_changed(Widget *w)
{
	(void)w;
	if (d_hw->value >= 0 && d_hw->value < MM_HW_COUNT)
		want_hw = hw_of_row[d_hw->value];
}

/* the name typed as a file of the format: its extension on it, in place of another format's (what's after a dot that
   isn't one is the name's own: "Trip 2.5") */
static void name_as(int f, char *out, size_t n)
{
	snprintf(out, n, "%.500s", d_name->text);
	char *dot = strrchr(out, '.');
	for (int i = 0; dot && *dot && i < MM_FORMAT_COUNT; i++)
		if (!strcasecmp(dot, mm_format_ext((MmFormat)i)))
			*dot = 0;
	size_t k = strlen(out);
	if (k)
		snprintf(out + k, n - k, "%s", mm_format_ext((MmFormat)f));
}

static void update_info(void)
{
	int f = chosen_format();
	char t[300] = "";
	if (f >= 0) {
		int w, h;
		out_size(&w, &h);
		char fps[32];
		i18n_number(fps, (int)sizeof fps, project_fps(), 3);
		double len = d_loop->value && P.loop_b > P.loop_a ? P.loop_b - P.loop_a : project_length();
		char l[32];
		tc_format(len, l, sizeof l);
		if (mm_format_has_video((MmFormat)f))
			snprintf(t, sizeof t, _("Video: %dx%d, %s fps    Length: %s"), w, h, fps, l);
		else
			snprintf(t, sizeof t, _("Audio: 48,000 Hz, stereo    Length: %s"), l);
		/* (the name's extension follows the format) */
		char name[600];
		name_as(f, name, sizeof name);
		if (strcmp(name, d_name->text))
			ui_set_text(d_name, name);
	}
	ui_set_text(d_info, t);
	d_size->disabled = d_quality->disabled = f < 0 || !mm_format_has_video((MmFormat)f);
	hw_items(f);
	ui_redraw(dlg);
}

static void list_changed(Widget *w)
{
	(void)w;
	update_info();
}

static void folder_picked(const char *path)
{
	if (dlg)
		ui_set_text(d_folder, path);
}

static void browse_clicked(Widget *w)
{
	(void)w;
	if (!file_dialog_open())
		folder_browse(dlg, d_folder->text, folder_picked);
}

static void dlg_gone(UiWindow *u)
{
	(void)u;
	dlg = NULL;
}

/* where it's to go: the folder and the name there, the format's extension on it */
static void target_path(int f, char *out, size_t n)
{
	char name[600];
	name_as(f, name, sizeof name);
	snprintf(out, n, "%s/%s", d_folder->text, name);
}

static void render_begin(void)
{
	int f = chosen_format();
	Job *j = calloc(1, sizeof *j);
	if (!j)
		return;
	target_path(f, j->path, sizeof j->path);
	j->s.format = (MmFormat)f;
	out_size(&j->s.w, &j->s.h);
	j->s.fps_num = P.fps_num, j->s.fps_den = P.fps_den;
	j->s.quality = qualities[d_quality->value >= 0 && d_quality->value < 3 ? d_quality->value : 1];
	j->s.audio_kbps = 192;
	j->s.hw = !d_hw->disabled && d_hw->value > 0 && d_hw->value < MM_HW_COUNT ? hw_of_row[d_hw->value] : MM_HW_OFF;
	j->hw_decode = mm_hw_decoding();
	j->t0 = d_loop->value && P.loop_b > P.loop_a ? P.loop_a : 0;
	j->t1 = d_loop->value && P.loop_b > P.loop_a ? P.loop_b : project_length();
	titles_keep(j->s.w & ~1, j->s.h & ~1);
	titles_prepare(j->s.w & ~1, j->s.h & ~1);   /* (drawn now, here: the thread only looks them up) */
	j->p = project_snapshot();
	if (!j->p) {
		job_free(j);
		return;
	}
	leave_out_missing(j->p);
	Config *c = mm_conf();   /* (the choices remembered for next time) */
	config_set_int(c, "render", "format", f);
	config_set_int(c, "render", "size", d_size->value);
	config_set_int(c, "render", "quality", d_quality->value);
	if (want_hw >= 0)
		config_set(c, "render", "hw_encoder", hw_keys[want_hw]);
	config_set(c, "render", "folder", d_folder->text);
	mm_conf_save(c);
	if (pthread_create(&j->thr, NULL, render_main, j) != 0) {
		job_free(j);
		return;
	}
	job = j;
	p_started = time(NULL);
	ui_close(dlg);
	progress_window(owner_win, j->path);
	ui_timer(200, job_poll, NULL);
}

static void replace_answered(int yes, void *arg)
{
	(void)arg;
	if (yes && dlg && !job && chosen_format() >= 0)
		render_begin();
}

static void render_clicked(Widget *w)
{
	(void)w;
	int f = chosen_format();
	if (f < 0 || !*d_name->text || !*d_folder->text)
		return;
	if (project_length() <= 0) {
		ui_message(_("Render As"), _("There's nothing on the timeline to render."));
		return;
	}
	char path[PATH_MAX], first[PATH_MAX + 16], q[1024];
	target_path(f, path, sizeof path);
	snprintf(first, sizeof first, "%s%s", path, f == MM_PNG_SEQ ? "/000001.png" : "");   /* (a sequence's: in its folder) */
	if (access(first, F_OK) != 0) {
		render_begin();
		return;
	}
	snprintf(q, sizeof q, _("%s already exists.\nDo you want to replace it?"), path_name(path));
	ui_confirm(_("Render As"), q, "dialog-warning", _("Yes"), _("No"), replace_answered, NULL);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

void export_free(void)
{
	if (!job)
		return;
	job->cancel = 1;
	pthread_join(job->thr, NULL);
	job_free(job);
	job = NULL;
}

void export_dialog(UiWindow *owner)
{
	if (job) {
		if (pwin)
			XRaiseWindow(ui_display(), pwin->xwin);
		return;
	}
	if (dlg)
		ui_close(dlg);
	owner_win = owner;
	int W = 560, H = 440;
	dlg = ui_window(_("Render As"), W, H, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	Config *c = mm_conf();
	char folder[PATH_MAX];
	const char *f = config_get(c, "render", "folder", NULL);
	if (f && *f)
		snprintf(folder, sizeof folder, "%s", f);
	else if (!config_user_dir("VIDEOS", "Videos", folder, sizeof folder))
		snprintf(folder, sizeof folder, "%s", getenv("HOME") ? getenv("HOME") : "/");
	ui_add(dlg, UI_LABEL, 12, 15, 80, 16, _("Folder:"));
	d_folder = ui_add(dlg, UI_EDIT, 96, 12, W - 96 - 12 - 90, 21, folder);
	Widget *b = ui_add(dlg, UI_BUTTON, W - 12 - 84, 11, 84, 23, _("Browse..."));
	b->on_change = browse_clicked;
	char name[600];
	snprintf(name, sizeof name, "%.500s", *P.path ? path_name(P.path) : _("Untitled.dpv"));
	char *dot = strrchr(name, '.');
	if (dot)
		*dot = 0;
	ui_add(dlg, UI_LABEL, 12, 43, 80, 16, _("Name:"));
	d_name = ui_add(dlg, UI_EDIT, 96, 40, W - 96 - 12, 21, name);
	ui_add(dlg, UI_LABEL, 12, 72, 200, 16, _("Format:"));
	d_list = ui_add(dlg, UI_LIST, 12, 90, W - 24, 180, "");
	d_list->view = UI_VIEW_PLAIN;
	const char *items[MM_FORMAT_COUNT];
	nrows = 0;
	int want = config_int(c, "render", "format", MM_MP4_H264), sel = 0;
	for (int i = 0; i < MM_FORMAT_COUNT; i++)
		if (mm_format_available((MmFormat)i)) {
			if (i == want)
				sel = nrows;
			fmt_of_row[nrows] = i;
			items[nrows++] = _(fmt_names[i]);
		}
	ui_set_items(d_list, items, nrows);
	d_list->value = nrows ? sel : -1;
	d_list->on_change = list_changed;
	ui_add(dlg, UI_LABEL, 12, 285, 80, 16, _("Size:"));
	d_size = ui_add(dlg, UI_COMBO, 96, 282, 190, 21, "");
	char proj[64];
	snprintf(proj, sizeof proj, _("Project's (%dx%d)"), P.w, P.h);
	const char *sz[6] = {proj, "2160p (4K)", "1440p", "1080p", "720p", "480p"};
	ui_set_items(d_size, sz, 6);
	d_size->value = config_int(c, "render", "size", 0);
	d_size->value = d_size->value < 0 || d_size->value > 5 ? 0 : d_size->value;
	d_size->on_change = list_changed;
	int qw = ui_text_w(_("Quality:"), 0);   /* (the label as long as its words: the box after it) */
	ui_add(dlg, UI_LABEL, 300, 285, qw, 16, _("Quality:"));
	d_quality = ui_add(dlg, UI_COMBO, 300 + qw + 8, 282, W - 300 - qw - 8 - 12, 21, "");
	const char *q[3] = {_("High Quality"), _("Good Quality"), _("Smaller File")};
	ui_set_items(d_quality, q, 3);
	d_quality->value = config_int(c, "render", "quality", 1);
	d_quality->value = d_quality->value < 0 || d_quality->value > 2 ? 1 : d_quality->value;
	d_info = ui_add(dlg, UI_LABEL, 12, 316, W - 24, 16, "");
	char loop[160], a[32], bb[32];
	snprintf(loop, sizeof loop, _("Render only the loop region (%s to %s)"), tc_format(P.loop_a, a, sizeof a), tc_format(P.loop_b, bb, sizeof bb));
	d_loop = ui_add(dlg, UI_CHECK, 12, 342, W - 24, 18, loop);
	d_loop->disabled = !(P.loop_b > P.loop_a);
	d_loop->on_change = list_changed;
	/* (the label as long as its words, the box as long as the longest name) */
	int hw_lw = ui_text_w(_("Hardware encoding:"), 0), hw_bw = 0;
	for (int k = 0; k < MM_HW_COUNT; k++) {
		int tw = ui_text_w(_(hw_names[k]), 0);
		hw_bw = tw > hw_bw ? tw : hw_bw;
	}
	hw_bw += 32;   /* (the margins and the arrow's button) */
	hw_bw = hw_bw < 190 ? 190 : hw_bw > W - 24 - hw_lw - 8 ? W - 24 - hw_lw - 8 : hw_bw;
	ui_add(dlg, UI_LABEL, 12, 371, hw_lw, 16, _("Hardware encoding:"));
	d_hw = ui_add(dlg, UI_COMBO, 12 + hw_lw + 8, 368, hw_bw, 21, "");
	d_hw->on_change = hw_changed;
	const char *hk = config_get(c, "render", "hw_encoder", NULL);
	want_hw = -1;
	for (int k = 0; hk && k < MM_HW_COUNT; k++)
		if (!strcmp(hk, hw_keys[k]))
			want_hw = k;
	if (!hk && !config_bool(c, "render", "hw", 1))   /* (3.0's check box, turned off) */
		want_hw = MM_HW_OFF;
	config_free(c);
	Widget *r = ui_add(dlg, UI_BUTTON, W - 12 - 84 - 6 - 84, H - 35, 84, 23, _("Render Video"));   /* ("Render" alone is Paint's filters') */
	r->is_default = 1, r->on_change = render_clicked;
	Widget *x = ui_add(dlg, UI_BUTTON, W - 12 - 84, H - 35, 84, 23, _("Cancel"));
	x->is_cancel = 1, x->on_change = cancel_clicked;
	if (!nrows) {
		ui_set_text(d_info, _("This computer's FFmpeg has none of the encoders needed."));
		hw_items(-1);
	} else
		update_info();
	XSetTransientForHint(ui_display(), dlg->xwin, owner->xwin);
	ui_show(dlg);
}

/* ---------- File > Properties ---------- */

static UiWindow *props;
static Widget *pr_size, *pr_fps;
static const struct { int w, h; const char *name; } psizes[] = {
    {3840, 2160, "3840x2160 (4K UHD)"}, {2560, 1440, "2560x1440 (QHD)"}, {1920, 1080, "1920x1080 (Full HD)"}, {1280, 720, "1280x720 (HD)"},
    {1080, 1920, N_("1080x1920 (vertical)")}, {1080, 1080, N_("1080x1080 (square)")}, {720, 480, "720x480 (DVD)"}};
static const struct { int num, den; const char *name; } pfps[] = {{24000, 1001, "23,976"}, {24, 1, "24"}, {25, 1, "25"},
                                                                  {30000, 1001, "29,970"}, {30, 1, "30"}, {50, 1, "50"},
                                                                  {60000, 1001, "59,940"}, {60, 1, "60"}};

static void props_gone(UiWindow *u)
{
	(void)u;
	props = NULL;
}

static void props_ok(Widget *w)
{
	(void)w;
	int s = pr_size->value, f = pr_fps->value;
	if (s >= 0 && f >= 0 && (psizes[s].w != P.w || psizes[s].h != P.h || pfps[f].num != P.fps_num || pfps[f].den != P.fps_den)) {
		undo_push(_("Project Properties"));
		P.w = psizes[s].w, P.h = psizes[s].h, P.fps_num = pfps[f].num, P.fps_den = pfps[f].den;
		mm_changed(_("Project Properties"));
	}
	ui_close(props);
}

static void props_cancel(Widget *w)
{
	(void)w;
	ui_close(props);
}

void project_props_dialog(UiWindow *owner)
{
	if (props)
		ui_close(props);
	/* (the labels as long as their words, the boxes after the longer) */
	int lw = ui_text_w(_("Picture size:"), 0), fw = ui_text_w(_("Frame rate:"), 0), uw2 = ui_text_w(_("frames a second"), 0);
	lw = lw > fw ? lw : fw;
	int bx = 12 + lw + 8, W = bx + 210 + 12;
	W = W < bx + 100 + 6 + uw2 + 12 ? bx + 100 + 6 + uw2 + 12 : W;
	int H = 140;
	props = ui_window(_("Project Properties"), W, H, 1);
	if (!props)
		return;
	props->on_destroy = props_gone;
	ui_add(props, UI_LABEL, 12, 17, lw, 16, _("Picture size:"));
	pr_size = ui_add(props, UI_COMBO, bx, 14, W - bx - 12, 21, "");
	const char *si[7];
	int cur = -1;
	for (int i = 0; i < 7; i++) {
		si[i] = strchr(psizes[i].name, '(') && (i == 4 || i == 5) ? _(psizes[i].name) : psizes[i].name;
		if (psizes[i].w == P.w && psizes[i].h == P.h)
			cur = i;
	}
	ui_set_items(pr_size, si, 7);
	pr_size->value = cur >= 0 ? cur : 2;
	ui_add(props, UI_LABEL, 12, 49, lw, 16, _("Frame rate:"));
	pr_fps = ui_add(props, UI_COMBO, bx, 46, 100, 21, "");
	const char *fi[8];
	int cf = 3;
	for (int i = 0; i < 8; i++) {
		static char buf[8][16];
		char dec[8];
		i18n_number(dec, (int)sizeof dec, (double)pfps[i].num / pfps[i].den, pfps[i].den == 1 ? 0 : 3);
		snprintf(buf[i], sizeof buf[i], "%s", dec);
		fi[i] = buf[i];
		if (pfps[i].num == P.fps_num && pfps[i].den == P.fps_den)
			cf = i;
	}
	ui_set_items(pr_fps, fi, 8);
	pr_fps->value = cf;
	ui_add(props, UI_LABEL, bx + 106, 49, uw2, 16, _("frames a second"));
	Widget *ok = ui_add(props, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1, ok->on_change = props_ok;
	Widget *c = ui_add(props, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = props_cancel;
	XSetTransientForHint(ui_display(), props->xwin, owner->xwin);
	ui_show(props);
}
