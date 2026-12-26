/* deskpad-screenrec: the recording under way. FFmpeg run with the command the settings come to, what it says of
 * its progress read on one pipe and its complaints on another; a red dot in the taskbar's tray while it goes (a
 * click on it stops). FFmpeg can't hold a recording still, so a pause ends the file there and going on starts
 * another: the parts are put end to end when the recording stops, nothing encoded again.
 *
 * A program that has the whole screen (a game) is let by the X server swap its pictures straight onto the screen,
 * and reading the screen then lags and stalls: the same picture comes back for several frames. So while a
 * recording goes, every window is drawn into a picture of its own which the X server copies to the screen
 * (XComposite's automatic redirection, needing no compositor): what's read is what was last drawn.
 *
 * A recording of the sound alone goes the same way, with no picture asked of FFmpeg. */
#define _GNU_SOURCE
#include "draw.h"
#include "i18n.h"
#include "screenrec.h"
#include "ui.h"

#include <X11/extensions/Xcomposite.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static RecState state;
static Recording rec;              /* (its path: the part being written) */
static char final_path[PATH_MAX], list_path[PATH_MAX];
static char **parts;               /* the parts that are whole, in order */
static int nparts, part_no;
static pid_t child;                /* ffmpeg: recording a part, or joining them */
static int progress_fd = -1, errors_fd = -1, asked, held, countdown;
static time_t began;               /* when the part being recorded began (0: none is) */
static long before_s;              /* what was recorded before it */
static long long before_bytes, out_bytes;
static int out_dropped;
static double out_fps;
static char errors[2048], failure[2304];

static Window tray_win;
static int redirected;

RecState rec_state(void)
{
	return state;
}

long rec_seconds(void)
{
	return before_s + (began ? (long)(time(NULL) - began) : 0);
}

void rec_describe(char *out, size_t n)
{
	long s = rec_seconds();
	char size[32], fps[32];
	i18n_size(size, sizeof size, (unsigned long long)(before_bytes + out_bytes));
	*out = 0;
	if (state == REC_COUNTDOWN)
		snprintf(out, n, _("Recording in %d..."), countdown);
	else if (state == REC_RECORDING && rec.sound_only)
		snprintf(out, n, _("Recording %ld:%02ld:%02ld - %s"), s / 3600, s / 60 % 60, s % 60, size);
	else if (state == REC_RECORDING) {
		i18n_number(fps, sizeof fps, out_fps, 0);
		snprintf(out, n, _("Recording %ld:%02ld:%02ld - %s, %s frames a second, %d dropped"), s / 3600, s / 60 % 60,
		         s % 60, size, fps, out_dropped);
	} else if (state == REC_PAUSING)
		snprintf(out, n, "%s", _("Pausing..."));
	else if (state == REC_PAUSED)
		snprintf(out, n, _("Paused at %ld:%02ld:%02ld - %s"), s / 3600, s / 60 % 60, s % 60, size);
	else if (state == REC_FINISHING)
		snprintf(out, n, "%s", _("Finishing the file..."));
}

/* ----- the tray's red dot (two bars while paused) ----- */

static void tray_draw(void)
{
	if (!tray_win)
		return;
	Display *d = ui_display();
	fill(tray_win, 0, 0, 16, 16, C_FACE);
	if (state == REC_PAUSED || state == REC_PAUSING) {
		fill(tray_win, 4, 3, 3, 10, (RGB){150, 16, 16});
		fill(tray_win, 9, 3, 3, 10, (RGB){150, 16, 16});
		return;
	}
	XSetForeground(d, draw_gc(), pixel((RGB){150, 16, 16}));
	darc(tray_win, draw_gc(), 2, 2, 12, 12, 0, 360 * 64, 1);
	XSetForeground(d, draw_gc(), pixel((RGB){226, 40, 40}));
	darc(tray_win, draw_gc(), 3, 3, 10, 10, 0, 360 * 64, 1);
}

static void tray_show(int on)
{
	Display *d = ui_display();
	if (on && !tray_win) {
		char sel[32];
		snprintf(sel, sizeof sel, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(d));
		Atom a_xembed_info = XInternAtom(d, "_XEMBED_INFO", False);
		Window tray = XGetSelectionOwner(d, XInternAtom(d, sel, False));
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
		XClientMessageEvent e = {.type = ClientMessage, .window = tray, .format = 32};
		e.message_type = XInternAtom(d, "_NET_SYSTEM_TRAY_OPCODE", False);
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

int rec_event(XEvent *e)
{
	if (!tray_win || e->xany.window != tray_win)
		return 0;
	if (e->type == Expose)
		tray_draw();
	else if (e->type == ButtonPress && e->xbutton.button == Button1)
		rec_stop();
	else if (e->type == DestroyNotify)
		tray_win = None;
	return 1;
}

/* (see the top of the file) */
static void redirect(int on)
{
	Display *d = ui_display();
	int ev, err;
	if (on == redirected || !XCompositeQueryExtension(d, &ev, &err))
		return;
	if (on)
		XCompositeRedirectSubwindows(d, DefaultRootWindow(d), CompositeRedirectAutomatic);
	else
		XCompositeUnredirectSubwindows(d, DefaultRootWindow(d), CompositeRedirectAutomatic);
	redirected = on;
	XSync(d, False);
}

static void set_state(RecState s)
{
	state = s;
	redirect(s != REC_IDLE && s != REC_FINISHING && !rec.sound_only);   /* (no picture is read: nothing to it) */
	tray_show(s != REC_IDLE && s != REC_COUNTDOWN);
	tray_draw();
	rec_changed();
}

/* ----- the parts ----- */

static void forget_parts(void)
{
	for (int i = 0; i < nparts; i++)
		free(parts[i]);
	free(parts);
	parts = NULL;
	nparts = 0;
}

static int keep_part(const char *path)
{
	char **p = realloc(parts, (size_t)(nparts + 1) * sizeof *p), *copy = strdup(path);
	if (p)
		parts = p;
	if (!p || !copy) {
		free(copy);
		return 0;
	}
	parts[nparts++] = copy;
	return 1;
}

/* "/dir/Name.mkv" -> "/dir/Name.part3.mkv" (what: "part3"), beside the file there'll be */
static void beside(char *out, size_t n, const char *what)
{
	const char *dot = strrchr(final_path, '.');
	int stem = dot ? (int)(dot - final_path) : (int)strlen(final_path);
	snprintf(out, n, "%.*s.%s%s", stem, final_path, what, dot ? dot : "");
}

static void tick(void *arg);
static void stop_now(void *arg);
static void stop_escalate(void *arg);
static void on_progress(void *arg);
static void on_errors(void *arg);

/* ffmpeg run with its complaints on a pipe (and what it says of its progress on another); 0 when it couldn't be */
static int run(char **argv, int with_progress)
{
	int out[2] = {-1, -1}, err[2] = {-1, -1};
	if (!argv || (with_progress && pipe2(out, O_CLOEXEC) != 0) || pipe2(err, O_CLOEXEC) != 0 || (child = fork()) < 0) {
		argv_free(argv);
		if (out[0] >= 0)
			close(out[0]), close(out[1]);
		if (err[0] >= 0)
			close(err[0]), close(err[1]);
		child = 0;
		return 0;
	}
	if (child == 0) {
		setenv("LC_ALL", "C.UTF-8", 1);   /* (what it says is read) */
		setenv("SVT_LOG", "1", 1);         /* (...and SVT-AV1's banner isn't something it has to say) */
		int null = open("/dev/null", O_RDWR);
		if (null >= 0)
			dup2(null, 0);
		dup2(with_progress ? out[1] : null, 1);
		dup2(err[1], 2);
		execvp(argv[0], argv);
		dprintf(2, "ffmpeg: %s\n", strerror(errno));
		_exit(127);
	}
	if (getenv("DESKPAD_SCREENREC_SHOW")) {   /* (the command, for whoever is looking into an encoder) */
		for (char **p = argv; *p; p++)
			fprintf(stderr, "%s%s", p == argv ? "" : " ", *p);
		fputc('\n', stderr);
	}
	argv_free(argv);
	close(err[1]);
	errors_fd = err[0];
	fcntl(errors_fd, F_SETFL, O_NONBLOCK);
	*errors = 0;
	ui_watch(errors_fd, on_errors, NULL);
	if (with_progress) {
		close(out[1]);
		progress_fd = out[0];
		ui_watch(progress_fd, on_progress, NULL);
	}
	return 1;
}

/* ffmpeg is over: the pipes read out and shut, its exit status */
static int reap(void)
{
	int status = 0;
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
	ui_timer_cancel(stop_now, NULL);
	ui_timer_cancel(stop_escalate, NULL);
	while (*errors && errors[strlen(errors) - 1] == '\n')
		errors[strlen(errors) - 1] = 0;
	/* (what ffmpeg says comes in long lines: broken at a space past ninety characters, to fit a box) */
	for (size_t i = 0, col = 0; errors[i]; i++, col++) {
		if (errors[i] == '\n')
			col = 0;
		else if (col > 90 && errors[i] == ' ')
			errors[i] = '\n', col = 0;
	}
	return status;
}

/* a part begun: the first under the file's own name, the later ones (and the first, from then on) numbered */
static int start_part(void)
{
	char name[32];
	if (nparts == 1 && !strcmp(parts[0], final_path)) {
		char first[PATH_MAX];
		beside(first, sizeof first, "part1");
		char *copy = strdup(first);
		if (!copy || rename(final_path, first) != 0) {
			free(copy);
			return 0;
		}
		free(parts[0]);
		parts[0] = copy;
	}
	snprintf(name, sizeof name, "part%d", ++part_no);
	if (part_no == 1)
		snprintf(rec.path, sizeof rec.path, "%s", final_path);
	else
		beside(rec.path, sizeof rec.path, name);
	asked = held = 0;
	out_bytes = 0, out_dropped = 0, out_fps = 0;
	if (!run(recording_argv(&rec), 1)) {
		part_no--;
		return 0;
	}
	began = time(NULL);
	set_state(REC_RECORDING);
	ui_timer_cancel(tick, NULL);
	ui_timer(500, tick, NULL);
	return 1;
}

static void over(const char *saved, const char *error)
{
	forget_parts();
	began = 0;
	ui_timer_cancel(tick, NULL);
	set_state(REC_IDLE);
	rec_ended(saved, error);
}

/* the recording is over: the one part is the file, or the parts are joined into it. (failure: what went wrong
 * with the last part, told when the rest is saved.) */
static void finish(void)
{
	if (nparts == 0) {
		over(NULL, *failure ? failure : _("The recording couldn't be made."));
		return;
	}
	if (nparts == 1) {
		if (strcmp(parts[0], final_path) && rename(parts[0], final_path) != 0)
			snprintf(final_path, sizeof final_path, "%s", parts[0]);
		over(final_path, *failure ? failure : NULL);
		return;
	}
	beside(list_path, sizeof list_path, "parts");
	FILE *f = fopen(list_path, "w");
	for (int i = 0; f && i < nparts; i++) {   /* ("file '/the/name'", a quote in it written '\'') */
		fputs("file '", f);
		for (const char *p = parts[i]; *p; p++)
			if (*p == '\'')
				fputs("'\\''", f);
			else
				fputc(*p, f);
		fputs("'\n", f);
	}
	int written = f && !ferror(f);
	if (f && fclose(f) != 0)
		written = 0;
	snprintf(rec.path, sizeof rec.path, "%s", final_path);
	if (!written || !run(joining_argv(&rec, list_path), 0)) {
		unlink(list_path);
		over(NULL, _("The recording's parts couldn't be joined. They are in the folder, each a file of its own."));
		return;
	}
	set_state(REC_FINISHING);
}

/* the joining is over */
static void joined(void)
{
	int status = reap();
	struct stat st;
	unlink(list_path);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && stat(final_path, &st) == 0 && st.st_size > 0) {
		for (int i = 0; i < nparts; i++)
			unlink(parts[i]);
		over(final_path, *failure ? failure : NULL);
		return;
	}
	unlink(final_path);
	snprintf(failure, sizeof failure, "%s%s%s",
	         _("The recording's parts couldn't be joined. They are in the folder, each a file of its own."),
	         *errors ? "\n\n" : "", errors);
	over(NULL, failure);
}

/* the part's ffmpeg has ended: the part is whole, or it gave up (what it said is kept to be shown) */
static void part_ended(void)
{
	int status = reap(), mine = asked;
	struct stat st;
	int there = stat(rec.path, &st) == 0 && st.st_size > 0;
	/* (stopped by us, ffmpeg ends with 255 and a file that's in order) */
	int whole = mine || (WIFEXITED(status) && WEXITSTATUS(status) == 0);
	asked = held = 0;
	if (began)
		before_s += (long)(time(NULL) - began), began = 0;
	/* (given up by itself part of the way, the disk full, say: what it had written is kept all the same, and what
	   it said is told. Given up before it wrote anything, there's nothing to keep) */
	if (there && (whole || out_bytes > 0) && keep_part(rec.path)) {
		before_bytes += st.st_size;
		out_bytes = 0;
		if (!whole)
			snprintf(failure, sizeof failure, "%s\n\n%s", _("The recording stopped before it was told to."),
			         *errors ? errors : _("FFmpeg ended without saying why."));
		else if (state == REC_PAUSING) {
			set_state(REC_PAUSED);
			return;
		}
	} else {
		unlink(rec.path);
		out_bytes = 0;
		snprintf(failure, sizeof failure, "%s\n\n%s", _("The recording couldn't be made."),
		         *errors ? errors : _("FFmpeg ended without saying why."));
	}
	finish();
}

static long finish_ticks;   /* (the processor time ffmpeg had had when it was last looked at, finishing) */
static int finish_looks;

static long child_ticks(void)
{
	char path[64];
	unsigned long user = 0, sys = 0;
	snprintf(path, sizeof path, "/proc/%d/stat", (int)child);
	FILE *f = fopen(path, "r");
	if (f && fscanf(f, "%*d (%*[^)]) %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &user, &sys) != 2)
		user = sys = 0;
	if (f)
		fclose(f);
	return (long)(user + sys);
}

/* told to finish eight seconds ago, and still at it: left to it while it works, ten minutes at most (a slow encoder has
   the last pictures to go through: ended then, an MP4 would be lost whole). One that only waits is ended */
static void stop_escalate(void *arg)
{
	(void)arg;
	if (child <= 0)
		return;
	long now = child_ticks(), had = finish_ticks;
	finish_ticks = now;
	if (now - had >= sysconf(_SC_CLK_TCK) / 2 && ++finish_looks < 75)
		ui_timer(8000, stop_escalate, NULL);
	else
		kill(child, SIGKILL);
}

/* ffmpeg told to finish the file (it does, on an interrupt). Not before it has begun writing it, though: until
 * every encoder has given its first frame (the slow ones take seconds over it) an interrupt makes it drop
 * everything, and the file with it. Held back till then, for twenty seconds at most. */
static void stop_now(void *arg)
{
	(void)arg;
	if (child <= 0 || !held)
		return;
	held = 0;
	ui_timer_cancel(stop_now, NULL);
	kill(child, SIGINT);
	finish_ticks = child_ticks(), finish_looks = 0;
	ui_timer(8000, stop_escalate, NULL);
}

/* the part being recorded brought to its end (what comes after is the state's to say) */
static void end_part(void)
{
	if (child <= 0 || asked)
		return;
	asked = held = 1;
	before_s += (long)(time(NULL) - began), began = 0;   /* (the clock stops here, not when the file is shut) */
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
		part_ended();
		return;
	}
	have += (size_t)n;
	buf[have] = 0;
	char *line = buf, *nl;
	while ((nl = strchr(line, '\n'))) {
		*nl = 0;
		int whole = 0, tenths = 0;   /* (read by hand: a point, whatever the language's is) */
		if (!strncmp(line, "total_size=", 11))
			out_bytes = atoll(line + 11);
		else if (!strncmp(line, "drop_frames=", 12))
			out_dropped = atoi(line + 12);
		else if (!strncmp(line, "fps=", 4))
			sscanf(line + 4, "%d.%1d", &whole, &tenths), out_fps = whole + tenths / 10.0;
		line = nl + 1;
	}
	have = strlen(line);
	memmove(buf, line, have + 1);
	if (have >= sizeof buf - 1)
		have = 0;
	if (held && out_bytes > 0)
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
	else if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) {
		if (progress_fd < 0 && child > 0)   /* (the joining says nothing of its progress: this is its end) */
			joined();
		else
			ui_unwatch(errors_fd), close(errors_fd), errors_fd = -1;
	}
}

static void tick(void *arg)
{
	(void)arg;
	if (state == REC_IDLE)
		return;
	rec_changed();
	ui_timer(500, tick, NULL);
}

static void count_down(void *arg)
{
	(void)arg;
	if (state != REC_COUNTDOWN)
		return;
	if (--countdown > 0) {
		rec_changed();
		ui_timer(1000, count_down, NULL);
		return;
	}
	if (!start_part())
		over(NULL, _("The recording couldn't be started."));
}

void rec_start(const Recording *r, int delay)
{
	if (state != REC_IDLE)
		return;
	rec = *r;
	snprintf(final_path, sizeof final_path, "%s", r->path);
	forget_parts();
	part_no = 0;
	before_s = 0, before_bytes = 0, out_bytes = 0;
	began = 0;
	*failure = 0;
	countdown = delay;
	if (delay > 0) {
		set_state(REC_COUNTDOWN);
		ui_timer(1000, count_down, NULL);
	} else if (!start_part())
		over(NULL, _("The recording couldn't be started."));
}

void rec_pause(void)
{
	if (state == REC_RECORDING) {
		end_part();
		set_state(REC_PAUSING);
	} else if (state == REC_PAUSED && !start_part()) {
		snprintf(failure, sizeof failure, "%s", _("The recording couldn't be started."));
		finish();   /* (what there is of it is saved) */
	}
}

void rec_stop(void)
{
	if (state == REC_COUNTDOWN) {
		ui_timer_cancel(count_down, NULL);
		countdown = 0;
		set_state(REC_IDLE);
	} else if (state == REC_RECORDING) {
		end_part();
		set_state(REC_FINISHING);
	} else if (state == REC_PAUSING)
		set_state(REC_FINISHING);   /* (the part is on its way to its end already) */
	else if (state == REC_PAUSED)
		finish();
}

/* (on the way out: a part being written is finished all the same; the parts stay as they are) */
void rec_abandon(void)
{
	if (child > 0) {
		kill(child, SIGINT);
		waitpid(child, NULL, 0);
		child = 0;
	}
}
