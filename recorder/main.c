/* deskpad-recorder: Sound Recorder, as Windows 7's is: Start Recording, a level meter and the time; Stop Recording
 * asks where to save it (Ogg, Opus, MP3, FLAC or WAV), and Resume Recording carries on if that's cancelled. The
 * microphone (PulseAudio's default source; PipeWire answers too) is read in a thread into a WAV file of our own;
 * saving converts it with ffmpeg. */
#define _GNU_SOURCE
#include "../common/browse.h"
#include "../common/config.h"
#include "../common/i18n.h"
#include "../common/job.h"
#include "../common/ui.h"

#include <emmintrin.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <pulse/error.h>
#include <pulse/simple.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define RATE 48000
#define CHANNELS 2
#define W 400
#define H 74

static UiWindow *win;
static Widget *rec_b, *meter, *clock_l, *save_b, *discard_b;
static char tmp_path[PATH_MAX];
static int tmp_fd = -1;
static pthread_t thread;
static int running;                       /* (the thread's: 0 tells it to stop) */
static volatile int level;               /* (the loudest of the last block: 0..32767) */
static unsigned long long frames;         /* (recorded so far, in all the parts) */
static char error_text[300];
static int recorded;                      /* (something's waiting to be saved) */
static Job *job;
static char save_path[PATH_MAX];

/* ---------- the WAV file ---------- */

static void put_le(unsigned char *p, uint32_t v, int n)
{
	for (int i = 0; i < n; i++)
		p[i] = (unsigned char)(v >> (8 * i));
}

static int wav_header(int fd, uint32_t data_bytes)   /* (written first, and again with the size at the end) */
{
	unsigned char h[44];
	memcpy(h, "RIFF", 4);
	put_le(h + 4, 36 + data_bytes, 4);
	memcpy(h + 8, "WAVEfmt ", 8);
	put_le(h + 16, 16, 4);
	put_le(h + 20, 1, 2);   /* (PCM) */
	put_le(h + 22, CHANNELS, 2);
	put_le(h + 24, RATE, 4);
	put_le(h + 28, RATE * CHANNELS * 2, 4);
	put_le(h + 32, CHANNELS * 2, 2);
	put_le(h + 34, 16, 2);
	memcpy(h + 36, "data", 4);
	put_le(h + 40, data_bytes, 4);
	return pwrite(fd, h, sizeof h, 0) == (ssize_t)sizeof h ? 0 : -1;
}

/* the loudest sample of a block, with SSE2: eight at a time, |x| saturated (-32768 is 32767) */
static int peak(const int16_t *s, size_t n)
{
	__m128i m = _mm_setzero_si128(), zero = _mm_setzero_si128();
	size_t i = 0;
	for (; i + 8 <= n; i += 8) {
		__m128i v = _mm_loadu_si128((const __m128i *)(s + i));
		m = _mm_max_epi16(m, _mm_max_epi16(v, _mm_subs_epi16(zero, v)));
	}
	m = _mm_max_epi16(m, _mm_srli_si128(m, 8));
	m = _mm_max_epi16(m, _mm_srli_si128(m, 4));
	m = _mm_max_epi16(m, _mm_srli_si128(m, 2));
	int p = (int16_t)_mm_cvtsi128_si32(m);
	for (; i < n; i++) {
		int a = s[i] < 0 ? (s[i] == -32768 ? 32767 : -s[i]) : s[i];
		if (a > p)
			p = a;
	}
	return p;
}

static void *record(void *arg)
{
	(void)arg;
	pa_sample_spec spec = {.format = PA_SAMPLE_S16LE, .rate = RATE, .channels = CHANNELS};
	pa_buffer_attr attr = {.maxlength = (uint32_t)-1, .fragsize = RATE / 20 * CHANNELS * 2};   /* (50 ms) */
	int err = 0;
	pa_simple *pa = pa_simple_new(NULL, "Sound Recorder", PA_STREAM_RECORD, NULL, "Recording", &spec, NULL, &attr, &err);
	if (!pa) {
		snprintf(error_text, sizeof error_text, "%s", pa_strerror(err));
		__atomic_store_n(&running, 0, __ATOMIC_RELEASE);
		return NULL;
	}
	int16_t buf[RATE / 20 * CHANNELS];
	while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
		if (pa_simple_read(pa, buf, sizeof buf, &err) < 0) {
			snprintf(error_text, sizeof error_text, "%s", pa_strerror(err));
			break;
		}
		const unsigned char *wp = (const unsigned char *)buf;
		size_t left = sizeof buf;
		int werr = 0;
		while (left > 0) {
			ssize_t w = write(tmp_fd, wp, left);
			if (w < 0) {
				if (errno == EINTR)
					continue;
				werr = errno;
				break;
			}
			if (w == 0) {
				werr = ENOSPC;
				break;
			}
			wp += w, left -= (size_t)w;
		}
		if (werr) {
			snprintf(error_text, sizeof error_text, "%s", strerror(werr));
			break;
		}
		__atomic_store_n(&level, peak(buf, sizeof buf / 2), __ATOMIC_RELAXED);
		__atomic_add_fetch(&frames, sizeof buf / 2 / CHANNELS, __ATOMIC_RELAXED);
	}
	pa_simple_free(pa);
	__atomic_store_n(&level, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&running, 0, __ATOMIC_RELEASE);
	return NULL;
}

/* ---------- the window ---------- */

static void show_time(void)
{
	unsigned long long s = __atomic_load_n(&frames, __ATOMIC_RELAXED) / RATE;
	char t[32];
	snprintf(t, sizeof t, "%llu:%02llu:%02llu", s / 3600, s / 60 % 60, s % 60);
	if (strcmp(t, clock_l->text)) {
		ui_set_text(clock_l, t);
		ui_damage(clock_l);
	}
}

static void set_buttons(void)
{
	int rec = thread != 0;
	ui_set_text(rec_b, rec ? _("Stop Recording") : recorded ? _("Resume Recording") : _("Start Recording"));
	save_b->hidden = discard_b->hidden = rec || !recorded;
	save_b->disabled = discard_b->disabled = job != NULL;
	rec_b->disabled = job != NULL;
	ui_redraw(win);
}

static void tick(void *arg);

static void stopped(void)
{
	__atomic_store_n(&running, 0, __ATOMIC_RELEASE);
	pthread_join(thread, NULL);
	thread = 0;
	ui_timer_cancel(tick, NULL);
	recorded = frames > 0;
	show_time();
	ui_damage(meter);
	set_buttons();
	if (*error_text) {
		char t[500];
		snprintf(t, sizeof t, _("Recording stopped: %s"), error_text);
		*error_text = 0;
		ui_message(_("Sound Recorder"), t);
	}
}

static void tick(void *arg)
{
	(void)arg;
	if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {   /* (the thread gave up: the microphone, the disk) */
		stopped();
		return;
	}
	show_time();
	ui_damage(meter);
	ui_timer(50, tick, NULL);
}

static int open_tmp(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR");
	snprintf(tmp_path, sizeof tmp_path, "%s/deskpad-recording-XXXXXX", run && *run ? run : "/tmp");
	tmp_fd = mkstemp(tmp_path);
	if (tmp_fd < 0 || wav_header(tmp_fd, 0) != 0 || lseek(tmp_fd, 44, SEEK_SET) != 44)
		return -1;
	frames = 0;
	return 0;
}

static void drop_tmp(void)
{
	if (tmp_fd >= 0) {
		close(tmp_fd);
		unlink(tmp_path);
	}
	tmp_fd = -1;
	recorded = 0;
	frames = 0;
}

static void start(void)
{
	if (tmp_fd < 0 && open_tmp() != 0) {
		char t[PATH_MAX + 100];
		snprintf(t, sizeof t, _("The recording couldn't be started: %s"), strerror(errno));
		ui_message(_("Sound Recorder"), t);
		drop_tmp();
		return;
	}
	*error_text = 0;
	running = 1;
	if (pthread_create(&thread, NULL, record, NULL) != 0) {
		thread = 0;
		running = 0;
		return;
	}
	ui_timer(50, tick, NULL);
	set_buttons();
}

static void converted(int ok, const char *out, void *arg)
{
	(void)arg;
	job = NULL;
	if (ok) {
		drop_tmp();
		show_time();
	} else {
		char t[900];
		snprintf(t, sizeof t, _("The recording couldn't be saved as %s:\n\n%.400s"), save_path,
		         strstr(out, "No such file or directory") && strstr(out, "ffmpeg") ? _("ffmpeg isn't installed.") : out);
		ui_message(_("Sound Recorder"), t);
	}
	set_buttons();
}

static const char *const exts[] = {".ogg", ".opus", ".mp3", ".flac", ".wav"};
static const char *const codecs[] = {"libvorbis", "libopus", "libmp3lame", "flac", "pcm_s16le"};

static void saved_as(const char *path, int type)
{
	if (!recorded || tmp_fd < 0)
		return;
	uint64_t bytes = (uint64_t)frames * CHANNELS * 2;
	wav_header(tmp_fd, bytes > 0xffffffd0u ? 0xffffffd0u : (uint32_t)bytes);
	fsync(tmp_fd);
	snprintf(save_path, sizeof save_path, "%s", path);
	int t = type >= 0 && type < 5 ? type : 0;
	for (int i = 0; i < 5; i++)   /* (the name's own ending decides, when it has one of them) */
		if (file_has_ext(path, (const char *const[]){exts[i], NULL}))
			t = i;
	char **argv = calloc(12, sizeof *argv);
	int k = 0;
	if (argv) {
		argv[k++] = strdup("ffmpeg");
		argv[k++] = strdup("-y");
		argv[k++] = strdup("-loglevel");
		argv[k++] = strdup("error");
		argv[k++] = strdup("-i");
		argv[k++] = strdup(tmp_path);
		argv[k++] = strdup("-c:a");
		argv[k++] = strdup(codecs[t]);
		if (t == 0 || t == 2) {   /* (good quality, as variable bit rate) */
			argv[k++] = strdup("-q:a");
			argv[k++] = strdup(t == 0 ? "6" : "2");
		}
		argv[k++] = strdup(path);
		for (int i = 0; i < k; i++)
			if (!argv[i]) {
				argv_free(argv);
				argv = NULL;
				break;
			}
	}
	job = job_run(argv, NULL, NULL, 0, NULL, converted, NULL);
	set_buttons();
}

static void ask_where(void)
{
	char dir[PATH_MAX];
	if (!config_user_dir("MUSIC", "Music", dir, sizeof dir) && !config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	const char *const types[] = {_("Ogg Vorbis (*.ogg)"), _("Opus (*.opus)"), _("MP3 (*.mp3)"), _("FLAC (*.flac)"),
	                             _("WAV (*.wav)")};
	file_save_as(win, dir, _("Sound recording"), types, exts, 5, 0, saved_as);
}

static void rec_clicked(Widget *w)
{
	(void)w;
	if (thread) {
		stopped();
		if (recorded)
			ask_where();
	} else
		start();
}

static void save_clicked(Widget *w)
{
	(void)w;
	ask_where();
}

static void discard_answer(int yes, void *arg)
{
	(void)arg;
	if (!yes)
		return;
	drop_tmp();
	show_time();
	set_buttons();
}

static void discard_clicked(Widget *w)
{
	(void)w;
	ui_confirm(_("Sound Recorder"), _("Delete this recording?"), "dialog-question", _("Yes"), _("No"), discard_answer, NULL);
}

static void draw_meter(Widget *w, Surface *s)   /* (Windows 7's: green blocks, as loud as the sound is) */
{
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(pm, w->x, w->y, w->w, w->h, BEVEL_THIN_IN);
	int n = (w->w - 4) / 5, l = __atomic_load_n(&level, __ATOMIC_RELAXED);
	/* (loudness heard as the ear hears it: on a scale of decibels, the last 48 of them) */
	double db = l > 0 ? 20 * __builtin_log10((double)l / 32767) : -100;
	int lit = db <= -48 ? 0 : (int)((db + 48) / 48 * n + 0.5);
	for (int i = 0; i < n; i++)
		fill(pm, w->x + 2 + i * 5, w->y + 3, 4, w->h - 6,
		     i < lit ? (i > n * 9 / 10 ? (RGB){230, 60, 40} : (RGB){30, 190, 60}) : (RGB){200, 200, 196});
}

static void closing(UiWindow *uw);

static void close_answer(int yes, void *arg)
{
	(void)arg;
	if (yes) {
		if (job) {
			job_cancel(job);
			job = NULL;
		}
		drop_tmp();
		ui_quit();
	}
}

static void closing(UiWindow *uw)
{
	(void)uw;
	if (thread)
		stopped();
	if (recorded || job)
		ui_confirm(_("Sound Recorder"), _("The recording hasn't been saved. Close without saving it?"), "dialog-warning",
		           _("Yes"), _("No"), close_answer, NULL);
	else
		ui_quit();
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-recorder");
	if (ui_init()) {
		fprintf(stderr, "deskpad-recorder: can't open the display\n");
		return 1;
	}
	win = ui_window(_("Sound Recorder"), W, H, 1);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-recorder");
	win->on_close = closing;
	rec_b = ui_add(win, UI_BUTTON, 10, 10, 136, 25, _("Start Recording"));
	rec_b->on_change = rec_clicked;
	meter = ui_add(win, UI_CUSTOM, 156, 12, W - 156 - 76, 20, "");
	meter->draw = draw_meter;
	clock_l = ui_add(win, UI_LABEL, W - 66, 15, 60, 16, "0:00:00");
	save_b = ui_add(win, UI_BUTTON, W - 10 - 80 - 6 - 80, H - 31, 80, 23, _("Save As..."));
	save_b->on_change = save_clicked;
	discard_b = ui_add(win, UI_BUTTON, W - 10 - 80, H - 31, 80, 23, _("Delete"));
	discard_b->on_change = discard_clicked;
	win->focus = rec_b;
	set_buttons();
	ui_show(win);
	ui_run();
	if (thread)
		stopped();
	drop_tmp();
	return 0;
}
