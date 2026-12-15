/* deskpad-screenrec: Screen Recorder. Records the screen (all of it, one monitor, a window's place or an area
 * drawn with the mouse) with the computer's sound and the microphone, through FFmpeg: x11grab and PulseAudio in,
 * the encoder chosen out. The video encoders are the software ones (x264, x265, SVT-AV1, libvpx) and the graphics
 * card's (VA-API, NVENC, Quick Sync), each with its rate control modes (CRF, CQP, ICQ, CBR, VBR), its quality or
 * its bit rate, its preset; the audio ones Opus, AAC, MP3, Vorbis, FLAC and PCM. While it records, a red dot sits
 * in the taskbar's tray: a click on it stops. */
#define _GNU_SOURCE
#include "browse.h"
#include "config.h"
#include "draw.h"
#include "i18n.h"
#include "screenrec.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { W = 452, H = 456, PAD = 10, LBL = 150 };

static UiWindow *win;
static Widget *area_c, *fps_c, *pointer_k, *delay_c, *minimize_k, *tabs;
static Widget *venc_c, *rc_c, *quality_e, *quality_hint, *kbps_e, *max_e, *preset_c, *gop_e, *size_c;
static Widget *desktop_k, *mic_k, *aenc_c, *akbps_c, *avbr_k, *arate_c;
static Widget *format_c, *folder_e, *status_l, *record_b, *show_b;

/* (what the combos' rows stand for) */
static int venc_of[32], nvenc_shown, rc_of[NRC], nrc_shown, aenc_of[16], naenc_shown;
static struct { int x, y, w, h; } monitors[16];
static int nmonitors;
static const int fps_values[] = {15, 24, 25, 30, 50, 60, 120, 144};
static const int size_values[] = {0, 2160, 1440, 1080, 720, 480};
static const int akbps_values[] = {64, 96, 128, 160, 192, 256, 320};
static const int arate_values[] = {48000, 44100};
static const int delay_values[] = {0, 3, 5, 10};
enum { AREA_SCREEN, AREA_WINDOW, AREA_DRAWN, AREA_MONITOR };

/* the recording under way: ffmpeg, what it says of its progress on one pipe and its complaints on another */
static pid_t child;
static int progress_fd = -1, errors_fd = -1, stopping, stop_held, countdown;
static time_t began;
static char errors[2048], saved_path[PATH_MAX];
static long long out_bytes;
static int out_frames, out_dropped;
static double out_fps;
static Recording pending;

static Window tray_win;
static Atom a_tray_sel, a_opcode, a_xembed_info;

static void set_status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char *fmt, ...)
{
	char t[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	if (strcmp(status_l->text, t))
		ui_set_text(status_l, t);
}

static int number_in(const Widget *e, int lo, int hi, int fallback)
{
	char *end;
	long v = strtol(e->text, &end, 10);
	if (end == e->text)
		return fallback;
	return v < lo ? lo : v > hi ? hi : (int)v;
}

static void set_number(Widget *e, int v)
{
	char t[16];
	snprintf(t, sizeof t, "%d", v);
	ui_set_text(e, t);
}

/* (the settings: [screenrec] in deskpad.conf) */
static const char *settings_path(void)
{
	static char path[PATH_MAX];
	if (!*path)
		config_path(path, sizeof path, "deskpad.conf");
	return path;
}

static Config *settings_load(void)
{
	return config_load(settings_path());
}

/* ----- the settings shown: each encoder's own ----- */

static const VideoEnc *venc_now(void)
{
	return &video_encs[venc_of[venc_c->value >= 0 && venc_c->value < nvenc_shown ? venc_c->value : 0]];
}

static const AudioEnc *aenc_now(void)
{
	return &audio_encs[aenc_of[aenc_c->value >= 0 && aenc_c->value < naenc_shown ? aenc_c->value : 0]];
}

static int rc_now(void)
{
	return rc_of[rc_c->value >= 0 && rc_c->value < nrc_shown ? rc_c->value : 0];
}

/* which boxes the rate control chosen uses: the quality number, or the bit rate (and VBR's ceiling) */
static void rc_changed(Widget *w)
{
	(void)w;
	const FamilyInfo *fi = family_info(venc_now());
	int rc = rc_now(), by_quality = rc == RC_CRF || rc == RC_CQP || rc == RC_ICQ;
	char hint[96];
	quality_e->disabled = !by_quality;
	kbps_e->disabled = by_quality;
	max_e->disabled = rc != RC_VBR;
	snprintf(hint, sizeof hint, _("%d to %d: lower is better"), fi->qmin, fi->qmax);
	ui_set_text(quality_hint, by_quality ? hint : "");
	if (by_quality)
		set_number(quality_e, number_in(quality_e, fi->qmin, fi->qmax, fi->qdef));
}

/* an encoder chosen: its modes and its presets in the lists, a quality in its range */
static void venc_changed(Widget *w)
{
	const VideoEnc *e = venc_now();
	const FamilyInfo *fi = family_info(e);
	static const char *const names[NRC] = {
		[RC_CRF] = N_("CRF (constant quality)"), [RC_CQP] = N_("CQP (constant quantizer)"),
		[RC_ICQ] = N_("ICQ (constant quality)"), [RC_CBR] = N_("CBR (constant bit rate)"),
		[RC_VBR] = N_("VBR (variable bit rate)"),
	};
	const char *items[NRC];
	int was = nrc_shown ? rc_now() : -1, pick = 0;
	nrc_shown = 0;
	for (int m = 0; m < NRC; m++)
		if (fi->modes & (1u << m)) {
			if (m == was)
				pick = nrc_shown;
			rc_of[nrc_shown] = m;
			/* (NVENC calls its quality mode CQ) */
			items[nrc_shown++] = m == RC_ICQ && e->family == F_NVENC ? _("CQ (constant quality)") : _(names[m]);
		}
	ui_set_items(rc_c, items, nrc_shown);
	rc_c->value = pick;
	ui_set_items(preset_c, fi->presets, fi->npresets);
	preset_c->value = fi->presets ? fi->preset_def : -1;
	preset_c->disabled = !fi->presets;
	if (w)   /* (another encoder: its usual quality, not the last one's number) */
		set_number(quality_e, fi->qdef);
	rc_changed(NULL);
}

static void aenc_changed(Widget *w)
{
	(void)w;
	const AudioEnc *e = aenc_now();
	int none = !desktop_k->value && !mic_k->value;
	aenc_c->disabled = none;
	akbps_c->disabled = none || !e->lossy;
	avbr_k->disabled = none || !e->vbr;
	arate_c->disabled = none || !strcmp(e->codec, "opus");
}

/* the encoders that work here, in the list (again when the hardware ones' trials are over) */
static void list_encoders(const char *want)
{
	const char *items[32];
	int pick = 0;
	nvenc_shown = 0;
	for (int i = 0; i < nvideo_encs && nvenc_shown < 32; i++)
		if (video_encs[i].ok) {
			if (want && !strcmp(want, video_encs[i].id))
				pick = nvenc_shown;
			venc_of[nvenc_shown] = i;
			items[nvenc_shown++] = video_encs[i].label;
		}
	ui_set_items(venc_c, items, nvenc_shown);
	venc_c->value = nvenc_shown ? pick : -1;
}

static void trials_tick(void *arg)
{
	(void)arg;
	if (!encoders_poll()) {
		ui_timer(100, trials_tick, NULL);
		return;
	}
	char was[64], wanted[64];
	Config *c = settings_load();
	snprintf(wanted, sizeof wanted, "%s", config_get(c, "screenrec", "video_encoder", ""));
	snprintf(was, sizeof was, "%s", nvenc_shown ? venc_now()->id : "");
	int rc = config_int(c, "screenrec", "rate_control", -1), preset = config_int(c, "screenrec", "preset", -1);
	config_free(c);
	list_encoders(*wanted ? wanted : was);
	if (strcmp(was, venc_now()->id)) {   /* (the one last used turned out to work: its settings back with it) */
		venc_changed(NULL);
		for (int i = 0; i < nrc_shown; i++)
			if (rc_of[i] == rc)
				rc_c->value = i;
		if (preset >= 0 && preset < family_info(venc_now())->npresets)
			preset_c->value = preset;
		rc_changed(NULL);
	}
	if (!child && !countdown)
		set_status("%s", _("Ready."));
}

/* ----- settings kept ----- */

static int pick_value(const int *values, int n, int v, int fallback)
{
	for (int i = 0; i < n; i++)
		if (values[i] == v)
			return i;
	return fallback;
}

static void videos_dir(char *out, size_t n)
{
	if (!config_user_dir("VIDEOS", "Videos", out, n))
		snprintf(out, n, "%s", getenv("HOME") ? getenv("HOME") : "/tmp");
}

static void save_settings(void)
{
	Config *c = settings_load();
	config_set_int(c, "screenrec", "fps", fps_values[fps_c->value]);
	config_set_bool(c, "screenrec", "pointer", pointer_k->value);
	config_set_bool(c, "screenrec", "minimize", minimize_k->value);
	config_set_int(c, "screenrec", "delay", delay_values[delay_c->value]);
	if (nvenc_shown)
		config_set(c, "screenrec", "video_encoder", venc_now()->id);
	config_set_int(c, "screenrec", "rate_control", rc_now());
	config_set_int(c, "screenrec", "quality", number_in(quality_e, 0, 255, 23));
	config_set_int(c, "screenrec", "kbps", number_in(kbps_e, 100, 500000, 8000));
	config_set_int(c, "screenrec", "max_kbps", number_in(max_e, 100, 500000, 12000));
	config_set_int(c, "screenrec", "preset", preset_c->value);
	config_set_int(c, "screenrec", "keyframe_seconds", number_in(gop_e, 1, 30, 2));
	config_set_int(c, "screenrec", "height", size_values[size_c->value]);
	config_set_bool(c, "screenrec", "desktop_audio", desktop_k->value);
	config_set_bool(c, "screenrec", "microphone", mic_k->value);
	if (naenc_shown)
		config_set(c, "screenrec", "audio_encoder", aenc_now()->id);
	config_set_int(c, "screenrec", "audio_kbps", akbps_values[akbps_c->value]);
	config_set_bool(c, "screenrec", "audio_vbr", avbr_k->value);
	config_set_int(c, "screenrec", "audio_rate", arate_values[arate_c->value]);
	config_set(c, "screenrec", "format", containers[format_c->value].ext);
	config_set(c, "screenrec", "folder", folder_e->text);
	config_save(c, settings_path());
	config_free(c);
}

/* ----- the part of the screen ----- */

/* the pointer taken, a crosshair on it: a click picks the window under it, or a drag draws the area (Escape, or the
 * other button, gives up). 1 with the place; the frame of a window counts as the window. */
static int pick_place(int drawn, int *px, int *py, int *pw, int *ph)
{
	Display *d = ui_display();
	Window root = DefaultRootWindow(d);
	Cursor cross = XCreateFontCursor(d, XC_crosshair);
	if (XGrabPointer(d, root, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	                 GrabModeAsync, None, cross, CurrentTime) != GrabSuccess) {
		XFreeCursor(d, cross);
		return 0;
	}
	XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
	XGCValues gv = {.function = GXxor, .foreground = 0xffffff, .subwindow_mode = IncludeInferiors, .line_width = 2};
	GC gc = XCreateGC(d, root, GCFunction | GCForeground | GCSubwindowMode | GCLineWidth, &gv);
	int ok = 0, done = 0, down = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0, shown = 0;
#define BAND() XDrawRectangle(d, root, gc, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, (unsigned)abs(x1 - x0), (unsigned)abs(y1 - y0))
	while (!done) {
		XEvent e;
		XMaskEvent(d, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask, &e);
		if (e.type == KeyPress) {
			done = XLookupKeysym(&e.xkey, 0) == XK_Escape;
		} else if (e.type == ButtonPress) {
			if (e.xbutton.button != Button1)
				done = 1;
			else if (!drawn) {
				Window child_w = e.xbutton.subwindow;
				XWindowAttributes wa;
				if (child_w && XGetWindowAttributes(d, child_w, &wa))
					*px = wa.x, *py = wa.y, *pw = wa.width + 2 * wa.border_width, *ph = wa.height + 2 * wa.border_width;
				else
					*px = 0, *py = 0, *pw = DisplayWidth(d, DefaultScreen(d)), *ph = DisplayHeight(d, DefaultScreen(d));
				ok = done = 1;
			} else
				down = 1, x0 = x1 = e.xbutton.x_root, y0 = y1 = e.xbutton.y_root;
		} else if (e.type == MotionNotify && down) {
			while (XCheckMaskEvent(d, PointerMotionMask, &e))
				;
			if (shown)
				BAND();
			x1 = e.xmotion.x_root, y1 = e.xmotion.y_root;
			BAND();
			shown = 1;
		} else if (e.type == ButtonRelease && down && e.xbutton.button == Button1) {
			if (shown)
				BAND();
			x1 = e.xbutton.x_root, y1 = e.xbutton.y_root;
			*px = x0 < x1 ? x0 : x1, *py = y0 < y1 ? y0 : y1, *pw = abs(x1 - x0), *ph = abs(y1 - y0);
			ok = *pw >= 16 && *ph >= 16;   /* (a slip of the hand isn't an area) */
			done = 1;
		}
	}
#undef BAND
	XFreeGC(d, gc);
	XUngrabKeyboard(d, CurrentTime);
	XUngrabPointer(d, CurrentTime);
	XFreeCursor(d, cross);
	XSync(d, False);
	return ok;
}

/* ----- the tray's red dot ----- */

static void tray_draw(void)
{
	if (!tray_win)
		return;
	Display *d = ui_display();
	fill(tray_win, 0, 0, 16, 16, C_FACE);
	XSetForeground(d, draw_gc(), pixel((RGB){150, 16, 16}));
	XFillArc(d, tray_win, draw_gc(), 2, 2, 12, 12, 0, 360 * 64);
	XSetForeground(d, draw_gc(), pixel((RGB){226, 40, 40}));
	XFillArc(d, tray_win, draw_gc(), 3, 3, 10, 10, 0, 360 * 64);
}

static void tray_show(int on)
{
	Display *d = ui_display();
	if (on && !tray_win) {
		char sel[32];
		snprintf(sel, sizeof sel, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(d));
		a_tray_sel = XInternAtom(d, sel, False);
		a_opcode = XInternAtom(d, "_NET_SYSTEM_TRAY_OPCODE", False);
		a_xembed_info = XInternAtom(d, "_XEMBED_INFO", False);
		Window tray = XGetSelectionOwner(d, a_tray_sel);
		if (!tray)
			return;
		XSetWindowAttributes a = {0};
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | StructureNotifyMask;
		tray_win = XCreateWindow(d, DefaultRootWindow(d), 0, 0, 16, 16, 0, CopyFromParent, InputOutput, CopyFromParent,
		                         CWBackPixel | CWEventMask, &a);
		long info[2] = {0, 1};
		XChangeProperty(d, tray_win, a_xembed_info, a_xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);
		XClassHint ch = {"deskpad-screenrec", "Deskpad"};
		XSetClassHint(d, tray_win, &ch);
		XStoreName(d, tray_win, _("Recording: click to stop"));
		XClientMessageEvent e = {.type = ClientMessage, .window = tray, .message_type = a_opcode, .format = 32};
		e.data.l[0] = CurrentTime;
		e.data.l[1] = 0;   /* SYSTEM_TRAY_REQUEST_DOCK */
		e.data.l[2] = (long)tray_win;
		XSendEvent(d, tray, False, NoEventMask, (XEvent *)&e);
		XFlush(d);
	} else if (!on && tray_win) {
		XDestroyWindow(d, tray_win);
		tray_win = None;
	}
}

/* ----- recording ----- */

static void set_recording_ui(int on)
{
	Widget *const lock[] = {area_c, fps_c, pointer_k, delay_c, venc_c, rc_c, quality_e, kbps_e, max_e, preset_c,
	                        gop_e, size_c, desktop_k, mic_k, aenc_c, akbps_c, avbr_k, arate_c, format_c, folder_e};
	for (size_t i = 0; i < sizeof lock / sizeof *lock; i++)
		lock[i]->disabled = on;
	if (!on) {
		venc_c->disabled = !nvenc_shown;
		preset_c->disabled = !family_info(venc_now())->presets;
		rc_changed(NULL);
		aenc_changed(NULL);
	}
	ui_set_text(record_b, on ? _("Stop") : _("Record"));
	ui_redraw(win);
}

static void tick(void *arg);
static void stop_now(void *arg);

/* ffmpeg has ended: the file is whole, or it gave up (what it said is shown) */
static void ended(void)
{
	int status = 0, mine = stopping;
	if (progress_fd >= 0)
		ui_unwatch(progress_fd), close(progress_fd), progress_fd = -1;
	if (errors_fd >= 0) {   /* (its last words) */
		size_t k = strlen(errors);
		ssize_t n;
		while (k + 1 < sizeof errors && (n = read(errors_fd, errors + k, sizeof errors - 1 - k)) > 0)
			k += (size_t)n, errors[k] = 0;
		ui_unwatch(errors_fd), close(errors_fd), errors_fd = -1;
	}
	if (child > 0)
		waitpid(child, &status, 0);
	child = 0;
	stopping = stop_held = 0;
	ui_timer_cancel(stop_now, NULL);
	ui_timer_cancel(tick, NULL);
	tray_show(0);
	set_recording_ui(0);
	struct stat st;
	int there = stat(pending.path, &st) == 0 && st.st_size > 0;
	/* (stopped by us, ffmpeg ends with 255 and a file that's in order) */
	if (there && (mine || (WIFEXITED(status) && WEXITSTATUS(status) == 0))) {
		char size[32];
		i18n_size(size, sizeof size, (unsigned long long)st.st_size);
		snprintf(saved_path, sizeof saved_path, "%s", pending.path);
		const char *name = strrchr(saved_path, '/');
		set_status(_("Saved %s (%s)."), name ? name + 1 : saved_path, size);
		show_b->disabled = 0;
	} else {
		char t[sizeof errors + 256];
		if (!there)
			unlink(pending.path);
		while (*errors && errors[strlen(errors) - 1] == '\n')
			errors[strlen(errors) - 1] = 0;
		/* (what ffmpeg says comes in long lines: broken at a space past ninety characters, to fit a box) */
		for (size_t i = 0, col = 0; errors[i]; i++, col++) {
			if (errors[i] == '\n')
				col = 0;
			else if (col > 90 && errors[i] == ' ')
				errors[i] = '\n', col = 0;
		}
		snprintf(t, sizeof t, "%s\n\n%s", _("The recording couldn't be made."),
		         *errors ? errors : _("FFmpeg ended without saying why."));
		set_status("%s", _("The recording couldn't be made."));
		XMapRaised(ui_display(), win->xwin);
		ui_message(_("Screen Recorder"), t);
	}
	ui_redraw(win);
}

static void stop_escalate(void *arg)
{
	(void)arg;
	if (child > 0)
		kill(child, SIGKILL);
}

/* ffmpeg told to finish the file (it does, on an interrupt). Not before it has begun writing it, though: until
 * every encoder has given its first frame (the slow ones take seconds over it) an interrupt makes it drop
 * everything, and the file with it. Held back till then, for twenty seconds at most. */
static void stop_now(void *arg)
{
	(void)arg;
	if (child <= 0 || !stop_held)
		return;
	stop_held = 0;
	ui_timer_cancel(stop_now, NULL);
	kill(child, SIGINT);
	ui_timer(8000, stop_escalate, NULL);
}

static void stop_recording(void)
{
	if (child <= 0 || stopping)
		return;
	stopping = stop_held = 1;
	set_status("%s", _("Finishing the file..."));
	if (out_bytes > 0)
		stop_now(NULL);
	else
		ui_timer(20000, stop_now, NULL);
}

/* what ffmpeg says as it goes: "frame=120", "total_size=345678", "drop_frames=0", "fps=29.97"... a line each */
static void on_progress(void *arg)
{
	(void)arg;
	static char buf[4096];
	static size_t have;
	ssize_t n = read(progress_fd, buf + have, sizeof buf - 1 - have);
	if (n <= 0) {
		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			return;
		have = 0;
		ui_timer_cancel(stop_escalate, NULL);
		ended();
		return;
	}
	have += (size_t)n;
	buf[have] = 0;
	char *line = buf, *nl;
	while ((nl = strchr(line, '\n'))) {
		*nl = 0;
		if (!strncmp(line, "frame=", 6))
			out_frames = atoi(line + 6);
		else if (!strncmp(line, "total_size=", 11))
			out_bytes = atoll(line + 11);
		else if (!strncmp(line, "drop_frames=", 12))
			out_dropped = atoi(line + 12);
		else if (!strncmp(line, "fps=", 4))
			out_fps = atof(line + 4);
		line = nl + 1;
	}
	have = strlen(line);
	memmove(buf, line, have + 1);
	if (have >= sizeof buf - 1)
		have = 0;
	if (stop_held && out_bytes > 0)
		stop_now(NULL);
}

static void on_errors(void *arg)
{
	(void)arg;
	size_t k = strlen(errors);
	char scrap[512];
	/* (the first of what it says is kept: the cause, not what followed from it) */
	ssize_t n = read(errors_fd, k + 1 < sizeof errors ? errors + k : scrap,
	                 k + 1 < sizeof errors ? sizeof errors - 1 - k : sizeof scrap);
	if (n > 0 && k + 1 < sizeof errors)
		errors[k + (size_t)n] = 0;
	else if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN))
		ui_unwatch(errors_fd), close(errors_fd), errors_fd = -1;
}

static void tick(void *arg)
{
	(void)arg;
	if (child <= 0)
		return;
	if (!stopping) {
		long s = (long)(time(NULL) - began);
		char size[32], fps[32];
		i18n_size(size, sizeof size, (unsigned long long)out_bytes);
		i18n_number(fps, sizeof fps, out_fps, 0);
		set_status(_("Recording %ld:%02ld:%02ld - %s, %s frames a second, %d dropped"), s / 3600, s / 60 % 60, s % 60, size,
		           fps, out_dropped);
	}
	ui_timer(500, tick, NULL);
}

static void start_ffmpeg(void)
{
	char **argv = recording_argv(&pending);
	int out[2] = {-1, -1}, err[2] = {-1, -1};
	if (!argv || pipe2(out, O_CLOEXEC) != 0 || pipe2(err, O_CLOEXEC) != 0 || (child = fork()) < 0) {
		recording_argv_free(argv);
		if (out[0] >= 0)
			close(out[0]), close(out[1]);
		if (err[0] >= 0)
			close(err[0]), close(err[1]);
		child = 0;
		ui_message(_("Screen Recorder"), _("The recording couldn't be started."));
		return;
	}
	if (child == 0) {
		setenv("LC_ALL", "C.UTF-8", 1);   /* (what it says is read) */
		setenv("SVT_LOG", "1", 1);         /* (...and SVT-AV1's banner isn't something it has to say) */
		dup2(out[1], 1);
		dup2(err[1], 2);
		int null = open("/dev/null", O_RDONLY);
		if (null >= 0)
			dup2(null, 0);
		execvp(argv[0], argv);
		dprintf(2, "ffmpeg: %s\n", strerror(errno));
		_exit(127);
	}
	if (getenv("DESKPAD_SCREENREC_SHOW")) {   /* (the command, for whoever is looking into an encoder) */
		for (char **p = argv; *p; p++)
			fprintf(stderr, "%s%s", p == argv ? "" : " ", *p);
		fputc('\n', stderr);
	}
	recording_argv_free(argv);
	close(out[1]);
	close(err[1]);
	progress_fd = out[0];
	errors_fd = err[0];
	fcntl(errors_fd, F_SETFL, O_NONBLOCK);
	*errors = 0;
	out_bytes = 0, out_frames = out_dropped = 0, out_fps = 0;
	began = time(NULL);
	ui_watch(progress_fd, on_progress, NULL);
	ui_watch(errors_fd, on_errors, NULL);
	tray_show(1);
	set_recording_ui(1);
	show_b->disabled = 1;
	tick(NULL);
}

static void count_down(void *arg)
{
	(void)arg;
	if (!countdown)
		return;
	if (--countdown > 0) {
		set_status(_("Recording in %d..."), countdown);
		ui_timer(1000, count_down, NULL);
		return;
	}
	start_ffmpeg();
}

static void cancel_countdown(void)
{
	countdown = 0;
	ui_timer_cancel(count_down, NULL);
	set_recording_ui(0);
	set_status("%s", _("Ready."));
}

static void record_clicked(Widget *w)
{
	(void)w;
	Display *d = ui_display();
	if (child > 0) {
		stop_recording();
		return;
	}
	if (countdown) {
		cancel_countdown();
		return;
	}
	if (!nvenc_shown) {
		ui_message(_("Screen Recorder"), _("FFmpeg wasn't found, or it has no video encoder to record with. "
		                                     "Install the ffmpeg package."));
		return;
	}
	Recording *r = &pending;
	memset(r, 0, sizeof *r);
	const VideoEnc *ve = venc_now();
	const AudioEnc *ae = aenc_now();
	const FamilyInfo *fi = family_info(ve);
	const Container *ct = &containers[format_c->value];
	r->desktop_audio = desktop_k->value;
	r->microphone = mic_k->value;
	int refused = container_refuses(ct, ve, r->desktop_audio || r->microphone ? ae : NULL);
	if (refused) {
		char t[512];
		snprintf(t, sizeof t, refused == 1 ? _("A %s file can't hold %s video. Matroska (*.mkv) holds every kind.")
		                                   : _("A %s file can't hold %s sound. Matroska (*.mkv) holds every kind."),
		         ct->ext, refused == 1 ? ve->label : ae->label);
		ui_message(_("Screen Recorder"), t);
		return;
	}
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", folder_e->text);
	while (strlen(dir) > 1 && dir[strlen(dir) - 1] == '/')
		dir[strlen(dir) - 1] = 0;
	struct stat st;
	if (!*dir || (mkdir(dir, 0755) != 0 && errno != EEXIST) || stat(dir, &st) != 0 || !S_ISDIR(st.st_mode) ||
	    access(dir, W_OK) != 0) {
		ui_message(_("Screen Recorder"), _("The folder to save in can't be written to."));
		return;
	}
	save_settings();
	/* the place: the whole screen, a monitor, or what's picked now with the window out of the way */
	int sw = DisplayWidth(d, DefaultScreen(d)), sh = DisplayHeight(d, DefaultScreen(d));
	int kind = area_c->value < AREA_MONITOR ? area_c->value : AREA_MONITOR;
	r->x = 0, r->y = 0, r->w = sw, r->h = sh;
	if (kind == AREA_MONITOR) {
		int m = area_c->value - AREA_MONITOR;
		r->x = monitors[m].x, r->y = monitors[m].y, r->w = monitors[m].w, r->h = monitors[m].h;
	}
	int away = minimize_k->value || kind == AREA_WINDOW || kind == AREA_DRAWN;
	if (away) {
		XIconifyWindow(d, win->xwin, DefaultScreen(d));
		XSync(d, False);
		usleep(250000);   /* (gone from the screen before it's looked at) */
	}
	if ((kind == AREA_WINDOW || kind == AREA_DRAWN) && !pick_place(kind == AREA_DRAWN, &r->x, &r->y, &r->w, &r->h)) {
		XMapRaised(d, win->xwin);
		return;
	}
	if (!minimize_k->value && away)
		XMapRaised(d, win->xwin);
	/* (what's on the screen of it, and even numbers of pixels: 4:2:0 video has no odd sizes) */
	if (r->x < 0)
		r->w += r->x, r->x = 0;
	if (r->y < 0)
		r->h += r->y, r->y = 0;
	if (r->x + r->w > sw)
		r->w = sw - r->x;
	if (r->y + r->h > sh)
		r->h = sh - r->y;
	r->w &= ~1, r->h &= ~1;
	if (r->w < 16 || r->h < 16) {
		XMapRaised(d, win->xwin);
		ui_message(_("Screen Recorder"), _("That's too small an area to record."));
		return;
	}
	snprintf(r->display, sizeof r->display, "%s", DisplayString(d));
	r->fps = fps_values[fps_c->value];
	r->pointer = pointer_k->value;
	r->out_h = size_values[size_c->value];
	r->venc = (int)(ve - video_encs);
	r->rc = rc_now();
	r->quality = number_in(quality_e, fi->qmin, fi->qmax, fi->qdef);
	r->kbps = number_in(kbps_e, 100, 500000, 8000);
	r->max_kbps = number_in(max_e, r->kbps, 500000, r->kbps * 3 / 2);
	r->preset = preset_c->value;
	r->gop_seconds = number_in(gop_e, 1, 30, 2);
	r->aenc = (int)(ae - audio_encs);
	r->akbps = akbps_values[akbps_c->value];
	r->avbr = avbr_k->value && ae->vbr;
	r->arate = arate_values[arate_c->value];
	r->container = format_c->value;
	char stamp[64];
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", &tm);
	char name[160];
	snprintf(name, sizeof name, _("Screen Recording %s"), stamp);
	snprintf(r->path, sizeof r->path, "%.3800s/%s.%s", dir, name, ct->ext);
	countdown = delay_values[delay_c->value];
	if (countdown > 0) {
		set_recording_ui(1);
		set_status(_("Recording in %d..."), countdown);
		ui_timer(1000, count_down, NULL);
	} else
		start_ffmpeg();
}

static void show_clicked(Widget *w)
{
	(void)w;
	if (!*saved_path)
		return;
	if (fork() == 0) {   /* (the folder, the file selected in it) */
		setsid();
		execlp("deskpad-explorer", "deskpad-explorer", saved_path, (char *)NULL);
		_exit(127);
	}
}

static void folder_chosen(const char *path)
{
	if (path && *path)
		ui_set_text(folder_e, path);
}

static void browse_clicked(Widget *w)
{
	(void)w;
	folder_browse(win, folder_e->text, folder_chosen);
}

static void closing(UiWindow *uw)
{
	if (child > 0) {   /* (the recording is finished first: the window goes when the file is whole) */
		stop_recording();
		return;
	}
	countdown = 0;
	save_settings();
	ui_close(uw);
}

static void close_clicked(Widget *w)
{
	(void)w;
	closing(win);
}

static int hook(XEvent *e)
{
	if (!tray_win || e->xany.window != tray_win)
		return 0;
	if (e->type == Expose)
		tray_draw();
	else if (e->type == ButtonPress) {
		XMapRaised(ui_display(), win->xwin);
		stop_recording();
	} else if (e->type == DestroyNotify)
		tray_win = None;
	return 1;
}

static Widget *row(int page, int y, const char *label, int type, int w, const char *text)
{
	ui_on_page(ui_add(win, UI_LABEL, PAD + 14, y + 3, LBL - 4, 16, label), tabs, page);
	Widget *wd = ui_add(win, type, PAD + 14 + LBL, y, w, 21, text);
	ui_on_page(wd, tabs, page);
	return wd;
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-screenrec");
	if (ui_init()) {
		fprintf(stderr, "deskpad-screenrec: can't open the display\n");
		return 1;
	}
	Display *d = ui_display();
	win = ui_window(_("Screen Recorder"), W, H, 1);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-screenrec");
	ui_main_window(win);
	win->on_close = closing;
	ui_event_hook(hook);
	Config *c = settings_load();
	char t[PATH_MAX];

	/* what's recorded */
	ui_add(win, UI_GROUP, PAD, 6, W - 2 * PAD, 104, _("Record"));
	ui_add(win, UI_LABEL, PAD + 12, 27, 70, 16, _("Area:"));
	area_c = ui_add(win, UI_COMBO, PAD + 84, 24, 190, 21, "");
	static char mon_names[16][64];
	const char *areas[3 + 16] = {_("The whole screen"), _("A window"), _("An area drawn with the mouse")};
	int nareas = 3, nm = 0;
	XRRMonitorInfo *mi = XRRGetMonitors(d, DefaultRootWindow(d), True, &nm);
	for (int i = 0; mi && nm > 1 && i < nm && nmonitors < 16; i++) {
		monitors[nmonitors].x = mi[i].x, monitors[nmonitors].y = mi[i].y;
		monitors[nmonitors].w = mi[i].width, monitors[nmonitors].h = mi[i].height;
		snprintf(mon_names[nmonitors], sizeof mon_names[0], _("Monitor %d (%d x %d)"), i + 1, mi[i].width, mi[i].height);
		areas[nareas++] = mon_names[nmonitors++];
	}
	if (mi)
		XRRFreeMonitors(mi);
	ui_set_items(area_c, areas, nareas);
	area_c->value = 0;
	ui_add(win, UI_LABEL, PAD + 286, 27, 60, 16, _("Start in:"));
	delay_c = ui_add(win, UI_COMBO, PAD + 350, 24, 70, 21, "");
	const char *delays[] = {_("Now"), _("3 seconds"), _("5 seconds"), _("10 seconds")};
	ui_set_items(delay_c, delays, 4);
	delay_c->value = pick_value(delay_values, 4, config_int(c, "screenrec", "delay", 0), 0);
	ui_add(win, UI_LABEL, PAD + 12, 55, 70, 16, _("Frame rate:"));
	fps_c = ui_add(win, UI_COMBO, PAD + 84, 52, 70, 21, "");
	const char *rates[8] = {"15", "24", "25", "30", "50", "60", "120", "144"};
	ui_set_items(fps_c, rates, 8);
	fps_c->value = pick_value(fps_values, 8, config_int(c, "screenrec", "fps", 30), 3);
	pointer_k = ui_add(win, UI_CHECK, PAD + 170, 54, 250, 18, _("Show the mouse pointer"));
	pointer_k->value = config_bool(c, "screenrec", "pointer", 1);
	minimize_k = ui_add(win, UI_CHECK, PAD + 12, 82, 400, 18, _("Minimize this window while recording"));
	minimize_k->value = config_bool(c, "screenrec", "minimize", 1);

	/* how */
	tabs = ui_add(win, UI_TABS, PAD, 118, W - 2 * PAD, 262, "");
	const char *pages[] = {_("Video"), _("Audio"), _("File")};
	ui_set_items(tabs, pages, 3);
	int y = 152;
	venc_c = row(0, y, _("Encoder:"), UI_COMBO, 240, "");
	venc_c->on_change = venc_changed;
	rc_c = row(0, y += 28, _("Rate control:"), UI_COMBO, 240, "");
	rc_c->on_change = rc_changed;
	snprintf(t, sizeof t, "%d", config_int(c, "screenrec", "quality", 23));
	quality_e = row(0, y += 28, _("Quality:"), UI_EDIT, 56, t);
	quality_hint = ui_add(win, UI_LABEL, PAD + 14 + LBL + 64, y + 3, 190, 16, "");
	ui_on_page(quality_hint, tabs, 0);
	snprintf(t, sizeof t, "%d", config_int(c, "screenrec", "kbps", 8000));
	kbps_e = row(0, y += 28, _("Bit rate (kbps):"), UI_EDIT, 72, t);
	snprintf(t, sizeof t, "%d", config_int(c, "screenrec", "max_kbps", 12000));
	max_e = row(0, y += 28, _("Maximum (kbps):"), UI_EDIT, 72, t);
	preset_c = row(0, y += 28, _("Preset:"), UI_COMBO, 120, "");
	snprintf(t, sizeof t, "%d", config_int(c, "screenrec", "keyframe_seconds", 2));
	gop_e = row(0, y += 28, _("Keyframe every (s):"), UI_EDIT, 40, t);
	size_c = row(0, y += 28, _("Picture height:"), UI_COMBO, 160, "");
	const char *sizes[] = {_("As it is on the screen"), "2160", "1440", "1080", "720", "480"};
	ui_set_items(size_c, sizes, 6);
	size_c->value = pick_value(size_values, 6, config_int(c, "screenrec", "height", 0), 0);

	y = 152;
	desktop_k = ui_add(win, UI_CHECK, PAD + 14, y, 380, 18, _("Record what the computer plays"));
	desktop_k->value = config_bool(c, "screenrec", "desktop_audio", 1);
	mic_k = ui_add(win, UI_CHECK, PAD + 14, y += 24, 380, 18, _("Record the microphone"));
	mic_k->value = config_bool(c, "screenrec", "microphone", 0);
	desktop_k->on_change = mic_k->on_change = aenc_changed;
	ui_on_page(desktop_k, tabs, 1), ui_on_page(mic_k, tabs, 1);
	aenc_c = row(1, y += 32, _("Encoder:"), UI_COMBO, 160, "");
	aenc_c->on_change = aenc_changed;
	akbps_c = row(1, y += 28, _("Bit rate (kbps):"), UI_COMBO, 72, "");
	const char *abr[7] = {"64", "96", "128", "160", "192", "256", "320"};
	ui_set_items(akbps_c, abr, 7);
	akbps_c->value = pick_value(akbps_values, 7, config_int(c, "screenrec", "audio_kbps", 160), 3);
	avbr_k = ui_add(win, UI_CHECK, PAD + 14 + LBL, y += 28, 250, 18, _("Variable bit rate"));
	avbr_k->value = config_bool(c, "screenrec", "audio_vbr", 1);
	ui_on_page(avbr_k, tabs, 1);
	arate_c = row(1, y += 28, _("Sample rate:"), UI_COMBO, 100, "");
	const char *ar[2] = {"48000 Hz", "44100 Hz"};
	ui_set_items(arate_c, ar, 2);
	arate_c->value = pick_value(arate_values, 2, config_int(c, "screenrec", "audio_rate", 48000), 0);

	y = 152;
	format_c = row(2, y, _("File format:"), UI_COMBO, 200, "");
	const char *formats[8];
	for (int i = 0; i < ncontainers; i++)
		formats[i] = containers[i].label;
	ui_set_items(format_c, formats, ncontainers);
	format_c->value = 0;
	for (int i = 0; i < ncontainers; i++)
		if (!strcmp(containers[i].ext, config_get(c, "screenrec", "format", "mkv")))
			format_c->value = i;
	videos_dir(t, sizeof t);
	ui_on_page(ui_add(win, UI_LABEL, PAD + 14, (y += 34) + 3, 300, 16, _("Save recordings in:")), tabs, 2);
	folder_e = ui_add(win, UI_EDIT, PAD + 14, y += 22, W - 2 * PAD - 28 - 86, 21, config_get(c, "screenrec", "folder", t));
	ui_on_page(folder_e, tabs, 2);
	Widget *br = ui_add(win, UI_BUTTON, W - PAD - 14 - 80, y - 1, 80, 23, _("Browse..."));
	br->on_change = browse_clicked;
	ui_on_page(br, tabs, 2);

	status_l = ui_add(win, UI_LABEL, PAD, 390, W - 2 * PAD, 16, "");
	record_b = ui_add(win, UI_BUTTON, PAD, H - 33, 90, 23, _("Record"));
	record_b->is_default = 1;
	record_b->on_change = record_clicked;
	show_b = ui_add(win, UI_BUTTON, PAD + 96, H - 33, 130, 23, _("Show in Folder"));
	show_b->on_change = show_clicked;
	show_b->disabled = 1;
	Widget *cl = ui_add(win, UI_BUTTON, W - PAD - 75, H - 33, 75, 23, _("Close"));
	cl->is_cancel = 1;
	cl->on_change = close_clicked;

	/* the encoders: the software ones at once, the graphics card's when their trials are over */
	char wanted_v[64], wanted_a[64];
	snprintf(wanted_v, sizeof wanted_v, "%s", config_get(c, "screenrec", "video_encoder", "libx264"));
	snprintf(wanted_a, sizeof wanted_a, "%s", config_get(c, "screenrec", "audio_encoder", "libopus"));
	int found = encoders_find();
	list_encoders(wanted_v);
	const char *aitems[16];
	for (int i = 0; i < naudio_encs; i++)
		if (audio_encs[i].built) {
			if (!strcmp(wanted_a, audio_encs[i].id))
				aenc_c->value = naenc_shown;
			aenc_of[naenc_shown] = i;
			aitems[naenc_shown++] = audio_encs[i].label;
		}
	int apick = aenc_c->value;
	ui_set_items(aenc_c, aitems, naenc_shown);
	aenc_c->value = naenc_shown ? (apick > 0 && apick < naenc_shown ? apick : 0) : -1;
	if (nvenc_shown) {
		venc_changed(NULL);
		int rc = config_int(c, "screenrec", "rate_control", -1), preset = config_int(c, "screenrec", "preset", -1);
		if (!strcmp(venc_now()->id, wanted_v)) {
			for (int i = 0; i < nrc_shown; i++)
				if (rc_of[i] == rc)
					rc_c->value = i;
			if (preset >= 0 && preset < family_info(venc_now())->npresets)
				preset_c->value = preset;
		}
		rc_changed(NULL);
	} else
		venc_c->disabled = rc_c->disabled = preset_c->disabled = 1;
	if (naenc_shown)
		aenc_changed(NULL);
	config_free(c);
	set_status("%s", !found ? _("FFmpeg wasn't found: nothing can be recorded.")
	                        : _("Looking for the graphics card's encoders..."));
	if (found)
		ui_timer(100, trials_tick, NULL);
	win->focus = record_b;
	ui_show(win);
	ui_run();
	if (child > 0) {   /* (closed on the way out: the file finished all the same) */
		kill(child, SIGINT);
		waitpid(child, NULL, 0);
	}
	encoders_abandon();
	return 0;
}
