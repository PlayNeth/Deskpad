/* deskpad-screenrec: Recorder (it was Screen Recorder, and there was a Sound Recorder beside it: now the one
 * program records either). Records the screen (all of it, one monitor, a window's place or an area
 * drawn with the mouse) with the computer's sound and the microphone, through FFmpeg: x11grab and PulseAudio in,
 * the encoder chosen out. The video encoders are the software ones (x264, x265, SVT-AV1, libvpx) and the graphics
 * card's (VA-API, NVENC, Quick Sync, AMF, Vulkan Video), each with its rate control modes (CRF, CQP, ICQ, CBR,
 * VBR), its quality or its bit rate, its preset; the audio ones Opus, AAC, MP3, Vorbis, FLAC and PCM. While it
 * records, a red dot sits in the taskbar's tray: a click on it stops (record.c).
 *
 * Deskpad's hot keys reach it by running it again: "deskpad-screenrec --show" (its window), "--bar" (the bar
 * shown over a game: overlay.c), "--record" (begin, or stop) and "--pause" (pause, or go on). The one that's
 * running is told; with none running, --record and --bar start one with no window, which goes when it's done. */
#define _GNU_SOURCE
#include "browse.h"
#include "config.h"
#include "draw.h"
#include "i18n.h"
#include "screenrec.h"
#include "sdbus.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <errno.h>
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
static Widget *desktop_k, *mic_k, *separate_k, *aenc_c, *akbps_c, *avbr_k, *arate_c;
static Widget *format_c, *folder_e, *status_l, *record_b, *pause_b, *show_b;

/* (what the combos' rows stand for) */
static int venc_of[32], nvenc_shown, rc_of[NRC], nrc_shown, aenc_of[16], naenc_shown;
static struct { int x, y, w, h; } monitors[16];
static int nmonitors;
static const int fps_values[] = {15, 24, 25, 30, 50, 60, 120, 144};
static const int size_values[] = {0, 2160, 1440, 1080, 720, 480};
static const int akbps_values[] = {64, 96, 128, 160, 192, 256, 320};
static const int arate_values[] = {48000, 44100};
static const int delay_values[] = {0, 3, 5, 10};
enum { AREA_SCREEN, AREA_WINDOW, AREA_DRAWN, AREA_SOUND, AREA_MONITOR };   /* (AREA_SOUND: no picture at all) */

static char saved_path[PATH_MAX];
static int visible;       /* the window has been shown (not when a hot key began it, to record or as the bar) */
static int by_key;        /* the last thing asked came by a hot key or the bar: what's said goes to a notification */
static int trials_over;   /* it's known which encoders work */
static int queued;        /* (a recording asked for before that: begun then) */
static int leaving;       /* the window was closed on a recording: it goes when the file is whole */
static Atom a_me, a_do;

static void begin(int from);
static void leave_if_unseen(void);

static void set_status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char *fmt, ...)
{
	char t[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	if (strcmp(status_l->text, t)) {
		ui_set_text(status_l, t);
		ui_redraw(win);
	}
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
	int rc = rc_now(), by_quality = rc == RC_CRF || rc == RC_CQP || rc == RC_ICQ, lo, hi, def;
	char hint[96];
	quality_range(venc_now(), rc, &lo, &hi, &def);
	quality_e->disabled = !by_quality;
	/* (AMF's quality mode keeps near a bit rate as well) */
	int qvbr = rc == RC_ICQ && venc_now()->family == F_AMF;
	kbps_e->disabled = by_quality && !qvbr;
	max_e->disabled = rc != RC_VBR && !qvbr;
	snprintf(hint, sizeof hint, _("%d to %d: lower is better"), lo, hi);
	ui_set_text(quality_hint, by_quality ? hint : "");
	if (by_quality)
		set_number(quality_e, number_in(quality_e, lo, hi, def));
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
			/* (NVENC calls its quality mode CQ, AMF QVBR) */
			items[nrc_shown++] = m == RC_ICQ && e->family == F_NVENC ? _("CQ (constant quality)")
			                     : m == RC_ICQ && e->family == F_AMF ? _("QVBR (constant quality)") : _(names[m]);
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

/* what's recorded chosen: with no picture, nothing that's the picture's can be set, and the file is the sound
 * encoder's own kind */
static void area_changed(Widget *w)
{
	(void)w;
	int sound = area_c->value == AREA_SOUND;
	Widget *const pic[] = {fps_c,    pointer_k, minimize_k, venc_c, rc_c,   quality_e,
	                       kbps_e,   max_e,     preset_c,   gop_e,  size_c, format_c};
	for (size_t i = 0; i < sizeof pic / sizeof *pic; i++)
		pic[i]->disabled = sound;
	if (sound)
		return;
	venc_c->disabled = rc_c->disabled = !nvenc_shown;
	preset_c->disabled = !nvenc_shown || !family_info(venc_now())->presets;
	if (nvenc_shown)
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
	separate_k->disabled = !desktop_k->value || !mic_k->value;
}

/* the encoders that work here, in the list (again when the hardware ones' trials are over). Until they are, the
 * one last used is listed on trust, its settings with it: the window doesn't open on another encoder's and change
 * a moment later. */
static void list_encoders(const char *want)
{
	const char *items[32];
	int pick = 0;
	nvenc_shown = 0;
	for (int i = 0; i < nvideo_encs && nvenc_shown < 32; i++)
		if (video_encs[i].ok || (!trials_over && video_encs[i].built && want && !strcmp(want, video_encs[i].id))) {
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
	trials_over = 1;
	int idle = rec_state() == REC_IDLE;
	list_encoders(*was ? was : wanted);   /* (the one chosen meanwhile, if one was) */
	if (nvenc_shown && strcmp(was, venc_now()->id)) {   /* (the one last used turned out to work: its settings back with it) */
		venc_changed(NULL);
		for (int i = 0; i < nrc_shown; i++)
			if (rc_of[i] == rc)
				rc_c->value = i;
		if (preset >= 0 && preset < family_info(venc_now())->npresets)
			preset_c->value = preset;
		rc_changed(NULL);
	}
	if (idle) {
		area_changed(NULL);   /* (what the sound alone has no use for stays grey) */
		set_status("%s", _("Ready."));
	}
	ui_redraw(win);
	if (queued) {
		int from = queued;
		queued = 0;
		begin(from);
		leave_if_unseen();
	}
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
	config_set_bool(c, "screenrec", "separate_tracks", separate_k->value);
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

/* ----- telling ----- */

static void notify(const char *title, const char *body)
{
	sd_bus *bus = NULL;
	if (sd_bus_open_user(&bus) < 0)
		return;
	sd_bus_set_method_call_timeout(bus, 2000000);   /* (two seconds: a notifier that doesn't answer isn't waited on) */
	sd_bus_call_method(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
	                   "org.freedesktop.Notifications", "Notify", NULL, NULL, "susssasa{sv}i", _("Recorder"),
	                   (uint32_t)0, "deskpad-screenrec", title, body, 0, 0, 5000);
	sd_bus_flush_close_unref(bus);
}

/* something that went wrong: in a box when the window is what's being used, else (a hot key or the bar asked,
 * over a game maybe) as a notification */
static void complain(const char *text)
{
	if (visible && !by_key) {
		XMapRaised(ui_display(), win->xwin);
		ui_message(_("Recorder"), text);
	} else
		notify(_("The recording couldn't be made"), text);
}

/* begun by a hot key with no window: nothing left to do, so it goes */
static void leave_if_unseen(void)
{
	if (!visible && !overlay_shown() && rec_state() == REC_IDLE && !queued)
		ui_quit();
}

static void show_window(void)
{
	visible = 1;
	ui_show(win);
	XMapRaised(ui_display(), win->xwin);
}

void pointer_monitor(int *x, int *y, int *w, int *h)
{
	Display *d = ui_display();
	Window r, c;
	int px = 0, py = 0, wx, wy, n = 0;
	unsigned mask;
	XQueryPointer(d, DefaultRootWindow(d), &r, &c, &px, &py, &wx, &wy, &mask);
	*x = 0, *y = 0, *w = DisplayWidth(d, DefaultScreen(d)), *h = DisplayHeight(d, DefaultScreen(d));
	XRRMonitorInfo *mi = XRRGetMonitors(d, DefaultRootWindow(d), True, &n);
	for (int i = 0; mi && i < n; i++)
		if (px >= mi[i].x && px < mi[i].x + mi[i].width && py >= mi[i].y && py < mi[i].y + mi[i].height) {
			*x = mi[i].x, *y = mi[i].y, *w = mi[i].width, *h = mi[i].height;
			break;
		}
	if (mi)
		XRRFreeMonitors(mi);
}

/* ----- recording ----- */

/* the window follows what the recording is doing: the settings can't be changed under it, the buttons say what
 * they'd do now */
void rec_changed(void)
{
	static int was = -1;
	RecState s = rec_state();
	char t[512];
	rec_describe(t, sizeof t);
	set_status("%s", *t ? t : _("Ready."));
	overlay_update();
	if ((int)s == was)
		return;
	if (s == REC_PAUSED && (!visible || by_key))   /* (with no window to see it in) */
		notify(_("Recording paused"), _("The same hot key, or Recorder's Resume button, goes on with it."));
	was = (int)s;
	Widget *const lock[] = {area_c, fps_c, pointer_k, delay_c, venc_c, rc_c, quality_e, kbps_e, max_e, preset_c,
	                        gop_e, size_c, desktop_k, mic_k, separate_k, aenc_c, akbps_c, avbr_k, arate_c, format_c,
	                        folder_e};
	for (size_t i = 0; i < sizeof lock / sizeof *lock; i++)
		lock[i]->disabled = s != REC_IDLE;
	if (s == REC_IDLE) {
		area_changed(NULL);
		aenc_changed(NULL);
	} else
		show_b->disabled = 1;
	ui_set_text(record_b, s == REC_IDLE ? _("Record") : s == REC_COUNTDOWN ? _("Cancel") : _("Stop"));
	record_b->disabled = s == REC_FINISHING;
	ui_set_text(pause_b, s == REC_PAUSED ? _("Resume") : _("Pause"));
	pause_b->disabled = s != REC_RECORDING && s != REC_PAUSED;
	ui_redraw(win);
}

void rec_ended(const char *saved, const char *error)
{
	struct stat st;
	int go = leaving && saved && !error;
	leaving = 0;
	if (go) {
		save_settings();
		ui_quit();
		return;
	}
	if (saved && stat(saved, &st) == 0) {
		char size[32], body[PATH_MAX + 64];
		i18n_size(size, sizeof size, (unsigned long long)st.st_size);
		snprintf(saved_path, sizeof saved_path, "%s", saved);
		const char *name = strrchr(saved_path, '/');
		name = name ? name + 1 : saved_path;
		set_status(_("Saved %s (%s)."), name, size);
		show_b->disabled = 0;
		if (!visible || by_key) {
			snprintf(body, sizeof body, "%s (%s)", name, size);
			notify(_("Recording saved"), body);
		} else
			XMapRaised(ui_display(), win->xwin);
	} else
		set_status("%s", _("The recording couldn't be made."));
	ui_redraw(win);
	if (error)
		complain(error);
	leave_if_unseen();
}

enum { FROM_WINDOW = 1, FROM_KEY, FROM_BAR };

/* a recording begun with the settings as they stand: by the window's button, by the hot key, or from the bar
 * (which is over something that has a whole monitor: that monitor is what's recorded) */
static void begin(int from)
{
	Display *d = ui_display();
	if (rec_state() != REC_IDLE)
		return;
	if (!trials_over) {   /* (not before it's known which encoders work) */
		queued = from;
		return;
	}
	by_key = from != FROM_WINDOW;
	/* (the bar is over a picture: that's what it records, whatever the window says) */
	int sound = area_c->value == AREA_SOUND && from != FROM_BAR;
	if (sound && !naenc_shown) {
		complain(_("FFmpeg wasn't found, or it has no sound encoder to record with. Install the ffmpeg package."));
		return;
	}
	if (!sound && !nvenc_shown) {
		complain(_("FFmpeg wasn't found, or it has no video encoder to record with. Install the ffmpeg package."));
		return;
	}
	Recording rec, *r = &rec;
	memset(r, 0, sizeof *r);
	const VideoEnc *ve = venc_now();
	const AudioEnc *ae = aenc_now();
	const Container *ct = &containers[format_c->value];
	r->sound_only = sound;
	r->desktop_audio = desktop_k->value;
	r->microphone = mic_k->value;
	r->separate = separate_k->value;
	if (sound && !r->desktop_audio && !r->microphone) {
		complain(_("There's no sound to record. On the Audio tab, tick what the computer plays, the microphone, "
		           "or both."));
		return;
	}
	int refused = sound ? 0 : container_refuses(ct, ve, r->desktop_audio || r->microphone ? ae : NULL);
	if (refused) {
		char t[512];
		snprintf(t, sizeof t, refused == 1 ? _("A %s file can't hold %s video. Matroska (*.mkv) holds every kind.")
		                                   : _("A %s file can't hold %s sound. Matroska (*.mkv) holds every kind."),
		         ct->ext, refused == 1 ? ve->label : ae->label);
		complain(t);
		return;
	}
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", folder_e->text);
	while (strlen(dir) > 1 && dir[strlen(dir) - 1] == '/')
		dir[strlen(dir) - 1] = 0;
	struct stat st;
	if (!*dir || (mkdir(dir, 0755) != 0 && errno != EEXIST) || stat(dir, &st) != 0 || !S_ISDIR(st.st_mode) ||
	    access(dir, W_OK) != 0) {
		complain(_("The folder to save in can't be written to."));
		return;
	}
	if (visible)
		save_settings();
	/* the place: the whole screen, a monitor, or what's picked now with the window out of the way */
	int sw = DisplayWidth(d, DefaultScreen(d)), sh = DisplayHeight(d, DefaultScreen(d));
	int kind = area_c->value < AREA_MONITOR ? area_c->value : AREA_MONITOR;
	r->x = 0, r->y = 0, r->w = sw, r->h = sh;
	if (kind == AREA_SOUND)   /* (or, from the bar: the monitor it's on) */
		kind = AREA_SCREEN;
	if (from == FROM_BAR) {
		kind = AREA_MONITOR;
		pointer_monitor(&r->x, &r->y, &r->w, &r->h);
	} else if (kind == AREA_MONITOR) {
		int m = area_c->value - AREA_MONITOR;
		r->x = monitors[m].x, r->y = monitors[m].y, r->w = monitors[m].w, r->h = monitors[m].h;
	}
	int picked = kind == AREA_WINDOW || kind == AREA_DRAWN;
	int away = visible && !sound && (minimize_k->value || picked);   /* (out of the picture, when there is one) */
	if (away) {
		XIconifyWindow(d, win->xwin, DefaultScreen(d));
		XSync(d, False);
		usleep(250000);   /* (gone from the screen before it's looked at) */
	}
	if (picked && !pick_place(kind == AREA_DRAWN, &r->x, &r->y, &r->w, &r->h)) {
		if (away)
			XMapRaised(d, win->xwin);
		return;
	}
	if (away && !minimize_k->value)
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
		if (away)
			XMapRaised(d, win->xwin);
		complain(_("That's too small an area to record."));
		return;
	}
	int qlo, qhi, qdef;
	quality_range(ve, rc_now(), &qlo, &qhi, &qdef);
	snprintf(r->display, sizeof r->display, "%s", DisplayString(d));
	r->fps = fps_values[fps_c->value];
	r->pointer = pointer_k->value;
	r->out_h = size_values[size_c->value];
	r->venc = (int)(ve - video_encs);
	r->rc = rc_now();
	r->quality = number_in(quality_e, qlo, qhi, qdef);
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
	if (sound)
		snprintf(name, sizeof name, _("Sound Recording %s"), stamp);
	else
		snprintf(name, sizeof name, _("Screen Recording %s"), stamp);
	snprintf(r->path, sizeof r->path, "%.3800s/%s.%s", dir, name,
	         sound ? sound_ext(ae, r->separate ? r->desktop_audio + r->microphone : 1) : ct->ext);
	rec_start(r, delay_values[delay_c->value]);
}

/* Record, Cancel or Stop, whichever it is now */
static void record_or_stop(int from)
{
	if (rec_state() == REC_IDLE) {
		begin(from);
		leave_if_unseen();
		return;
	}
	by_key = from != FROM_WINDOW;
	rec_stop();
	leave_if_unseen();   /* (the countdown called off) */
}

static void record_clicked(Widget *w)
{
	(void)w;
	record_or_stop(FROM_WINDOW);
}

static void pause_clicked(Widget *w)
{
	(void)w;
	by_key = 0;
	rec_pause();
}

void bar_record(void)
{
	record_or_stop(FROM_BAR);
}

void bar_pause(void)
{
	by_key = 1;
	rec_pause();
}

void bar_settings(void)
{
	show_window();
}

void bar_hidden(void)
{
	leave_if_unseen();
}

/* ----- asked from outside: Deskpad's hot keys run "deskpad-screenrec --bar" and the like, which tell the one
 * that's running ----- */

enum { CMD_SHOW, CMD_BAR, CMD_RECORD, CMD_PAUSE };

static void command(int cmd)
{
	if (cmd == CMD_SHOW) {
		overlay_hide();
		show_window();
	} else if (cmd == CMD_BAR) {
		if (overlay_shown())
			overlay_hide();
		else
			overlay_show();
		leave_if_unseen();
	} else if (cmd == CMD_RECORD)
		record_or_stop(FROM_KEY);
	else if (cmd == CMD_PAUSE) {
		by_key = 1;
		rec_pause();
	}
}

static void show_clicked(Widget *w)
{
	(void)w;
	if (!*saved_path)
		return;
	pid_t p = fork();   /* (the folder, the file selected in it; a child's child, so none is left to be waited for) */
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			execlp("deskpad-explorer", "deskpad-explorer", saved_path, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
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
	if (rec_state() != REC_IDLE) {   /* (the recording is finished first: the window goes when the file is whole) */
		by_key = 0;
		rec_stop();
		if (rec_state() != REC_IDLE) {
			leaving = 1;
			return;
		}
	}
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
	if (e->type == ClientMessage && e->xclient.message_type == a_do) {
		command((int)e->xclient.data.l[0]);
		return 1;
	}
	return rec_event(e) || overlay_event(e);
}

static Widget *row(int page, int y, const char *label, int type, int w, const char *text)
{
	ui_on_page(ui_add(win, UI_LABEL, PAD + 14, y + 3, LBL - 4, 16, label), tabs, page);
	Widget *wd = ui_add(win, type, PAD + 14 + LBL, y, w, 21, text);
	ui_on_page(wd, tabs, page);
	return wd;
}

int main(int argc, char **argv)
{
	int cmd = CMD_SHOW;
	for (int i = 1; i < argc; i++)
		cmd = !strcmp(argv[i], "--bar") ? CMD_BAR : !strcmp(argv[i], "--record") ? CMD_RECORD
		      : !strcmp(argv[i], "--pause") ? CMD_PAUSE : cmd;
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-screenrec");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-screenrec: can't open the display\n");
		return 1;
	}
	Display *d = ui_display();
	a_me = XInternAtom(d, "_DESKPAD_SCREENREC", False);
	a_do = XInternAtom(d, "_DESKPAD_SCREENREC_DO", False);
	Window running = XGetSelectionOwner(d, a_me);
	if (running != None) {   /* (one's already here: it's the one that does it) */
		XEvent e = {0};
		e.xclient.type = ClientMessage;
		e.xclient.window = running;
		e.xclient.message_type = a_do;
		e.xclient.format = 32;
		e.xclient.data.l[0] = cmd;
		XSendEvent(d, running, False, NoEventMask, &e);
		XSync(d, False);
		return 0;
	}
	if (cmd == CMD_PAUSE)   /* (nothing is being recorded) */
		return 0;
	win = ui_window(_("Recorder"), W, H, 1);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-screenrec");
	ui_main_window(win);
	win->on_close = closing;
	ui_event_hook(hook);
	XSetSelectionOwner(d, a_me, win->xwin, CurrentTime);
	Config *c = settings_load();
	char t[PATH_MAX];

	/* what's recorded */
	ui_add(win, UI_GROUP, PAD, 6, W - 2 * PAD, 104, _("Record"));
	/* (the boxes after their labels, in a column where the words leave room for one; the delay's box as wide as
	   its longest choice, at the right) */
	const char *delays[] = {_("Now"), _("3 seconds"), _("5 seconds"), _("10 seconds")};
	int alw = ui_text_w(_("Area:"), 0) + 4, flw = ui_text_w(_("Frame rate:"), 0) + 4, slw = ui_text_w(_("Start in:"), 0) + 4;
	int dw = 70;
	for (int i = 0; i < 4; i++)
		dw = ui_text_w(delays[i], 0) + 24 > dw ? ui_text_w(delays[i], 0) + 24 : dw;
	int col = alw > flw ? alw : flw, dx = PAD + 420 - dw, sx = dx - 4 - slw;
	col = col < 70 ? 70 : col;
	if (PAD + 14 + col + 160 + 12 > sx)
		alw = alw < 70 ? 70 : alw, flw = flw < 70 ? 70 : flw;
	else
		alw = flw = col;
	int aw = sx - 12 - (PAD + 14 + alw);
	ui_add(win, UI_LABEL, PAD + 12, 27, alw, 16, _("Area:"));
	area_c = ui_add(win, UI_COMBO, PAD + 14 + alw, 24, aw < 190 ? aw : 190, 21, "");
	static char mon_names[16][64];
	const char *areas[4 + 16] = {_("The whole screen"), _("A window"), _("An area drawn with the mouse"),
	                             _("Nothing: the sound only")};
	int nareas = 4, nm = 0;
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
	area_c->on_change = area_changed;
	ui_add(win, UI_LABEL, sx, 27, slw, 16, _("Start in:"));
	delay_c = ui_add(win, UI_COMBO, dx, 24, dw, 21, "");
	ui_set_items(delay_c, delays, 4);
	delay_c->value = pick_value(delay_values, 4, config_int(c, "screenrec", "delay", 0), 0);
	ui_add(win, UI_LABEL, PAD + 12, 55, flw, 16, _("Frame rate:"));
	fps_c = ui_add(win, UI_COMBO, PAD + 14 + flw, 52, 70, 21, "");
	const char *rates[8] = {"15", "24", "25", "30", "50", "60", "120", "144"};
	ui_set_items(fps_c, rates, 8);
	fps_c->value = pick_value(fps_values, 8, config_int(c, "screenrec", "fps", 30), 3);
	int pk = PAD + 14 + flw + 70 + 16 > PAD + 170 ? PAD + 14 + flw + 70 + 16 : PAD + 170;
	pointer_k = ui_add(win, UI_CHECK, pk, 54, PAD + 420 - pk, 18, _("Show the mouse pointer"));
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
	separate_k = ui_add(win, UI_CHECK, PAD + 32, y += 24, 370, 18, _("A separate track for each"));
	separate_k->value = config_bool(c, "screenrec", "separate_tracks", 0);
	ui_on_page(desktop_k, tabs, 1), ui_on_page(mic_k, tabs, 1), ui_on_page(separate_k, tabs, 1);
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
	/* (each as wide as its words: Pause's for Resume too, which it becomes) */
	int rbw = ui_text_w(_("Record"), 0) + 16, pbw = ui_text_w(_("Pause"), 0) + 16, sbw = ui_text_w(_("Show in Folder"), 0) + 16;
	pbw = ui_text_w(_("Resume"), 0) + 16 > pbw ? ui_text_w(_("Resume"), 0) + 16 : pbw;
	rbw = rbw < 90 ? 90 : rbw, pbw = pbw < 90 ? 90 : pbw, sbw = sbw < 130 ? 130 : sbw;
	record_b = ui_add(win, UI_BUTTON, PAD, H - 33, rbw, 23, _("Record"));
	record_b->is_default = 1;
	record_b->on_change = record_clicked;
	pause_b = ui_add(win, UI_BUTTON, PAD + rbw + 6, H - 33, pbw, 23, _("Pause"));
	pause_b->on_change = pause_clicked;
	pause_b->disabled = 1;
	show_b = ui_add(win, UI_BUTTON, PAD + rbw + 6 + pbw + 6, H - 33, sbw, 23, _("Show in Folder"));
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
	aenc_changed(NULL);
	config_free(c);
	set_status("%s", !found ? _("FFmpeg wasn't found: nothing can be recorded.")
	                        : _("Looking for the graphics card's encoders..."));
	if (found)
		ui_timer(100, trials_tick, NULL);
	else
		trials_over = 1;
	win->focus = record_b;
	if (cmd == CMD_SHOW)
		show_window();
	else
		command(cmd);
	ui_run();
	rec_abandon();
	encoders_abandon();
	return 0;
}
