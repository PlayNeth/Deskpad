/* deskpad-lock: the locked screen and the screen savers, as Windows 2000 had them.
 *   deskpad-lock                         the computer locked: "Computer Locked", until your password unlocks it
 *   deskpad-lock --saver NAME [--no-password]
 *                                        a screen saver, until a key or the mouse; it asks for the password
 *                                        first when [screensaver] password is set (Deskpad starts it when idle)
 *   deskpad-lock --preview NAME WINDOW   a screen saver drawn in another program's window (Display Properties)
 *
 * One runs at a time (the _DESKPAD_LOCK selection): locking while a screen saver runs makes that one ask for the
 * password. The keyboard and the pointer are held while it's up, so nothing else hears them; the password is
 * checked by PAM (/etc/pam.d/deskpad-lock), in a child, so the screen keeps drawing meanwhile.
 * A parent watches the lock: should it die locked (a crash, killed, its window destroyed), the computer's locked
 * again at once.
 * DESKPAD_MARQUEE: the marquee's text. */
#define _GNU_SOURCE
#include "lock.h"
#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "image.h"
#include "slides.h"
#include "monitors.h"
#include "ui.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/dpms.h>
#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#define FRAME_MS 33
#define DW 410
#define DH 226

enum { M_SAVER, M_LOCKED, M_UNLOCK };
static int mode, locked, saver = -1;
static Display *dpy;
static UiWindow *cover, *dlg;
static Widget *canvas, *pw_edit, *status, *ok_b, *cancel_b;
static Atom a_lock;
static int grabbed, start_x = -1, start_y, scr_w, scr_h;
static int mon_x, mon_y, mon_w, mon_h;   /* (the main screen's: the dialogs go in its middle) */
static int rr_event = -1;
static long last_input;
static char user[LOGIN_NAME_MAX], who[160];   /* (user: any login whole: a cut one is another user's) */
static RGB desk = {58, 110, 165};
static char bg_path[1024];   /* the picture behind it: the desktop's, or its own (none: the colour alone) */
static int bg_fit = FIT_FILL;
static int bg_failed;        /* (the picture couldn't be read: the colour alone) */
static Pixmap bg_pm;         /* drawn once for the screen's size (each monitor its own copy, as the desktop) */
static int bg_w, bg_h;
static BFont *bold;
/* the password being checked: the child, and the pipe it answers on */
static pid_t checker;
static int check_fd = -1;

/* ---- the password, through PAM ---- */

static const char *pam_password;
static int said_to;   /* (the child's end of the pipe: what PAM says goes up it as it says it) */

/* (on the pipe: "m" and a message or "e" and an error, NUL-ended, any number of them; then "y" or "n") */
static int conv(int n, const struct pam_message **msg, struct pam_response **resp, void *data)
{
	(void)data;
	struct pam_response *r = calloc((size_t)n, sizeof *r);
	if (!r)
		return PAM_BUF_ERR;
	for (int i = 0; i < n; i++)
		if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
			r[i].resp = strdup(pam_password);   /* (PAM frees them) */
		else if ((msg[i]->msg_style == PAM_TEXT_INFO || msg[i]->msg_style == PAM_ERROR_MSG) && msg[i]->msg) {
			char t[256];   /* (a fingerprint reader asking for a finger, an account that's locked...) */
			int k = snprintf(t, sizeof t, "%c%s", msg[i]->msg_style == PAM_ERROR_MSG ? 'e' : 'm', msg[i]->msg);
			if (k > 0 && write(said_to, t, (size_t)(k < (int)sizeof t ? k : (int)sizeof t - 1) + 1) < 0) {
				/* (the dialog gone: no one to tell) */
			}
		}
	*resp = r;
	return PAM_SUCCESS;
}

static int pam_check(const char *password)
{
	/* (no service of our own installed: login's, which every system has; never "other", which says no) */
	const char *service = access("/etc/pam.d/deskpad-lock", R_OK) == 0 ? "deskpad-lock"
	                    : access("/usr/lib/pam.d/deskpad-lock", R_OK) == 0 ? "deskpad-lock" : "login";
	pam_password = password;
	struct pam_conv c = {conv, NULL};
	pam_handle_t *h = NULL;
	int r = pam_start(service, user, &c, &h);
	if (r == PAM_SUCCESS)
		r = pam_authenticate(h, 0);
	if (r == PAM_SUCCESS)
		pam_setcred(h, PAM_REFRESH_CRED);   /* (Kerberos tickets and the like; it doesn't matter if it can't) */
	pam_end(h, r);
	return r == PAM_SUCCESS;
}

/* ---- watched: a lock that dies locked is started again ---- */

static int unlocked_ok, said_fd = -1;

/* to the watching parent: the computer's locked from now on (said once) */
static void say_locked(void)
{
	if (said_fd >= 0) {
		if (write(said_fd, "L", 1) < 0) {
			/* (no parent to tell: it's gone) */
		}
		close(said_fd);
		said_fd = -1;
	}
}

/* the parent: the lock run as a child, again (as the plain lock) whenever it ends without being unlocked after it
   said it was locked; returns in the child, or with -1 when it couldn't (then it's the lock itself, unwatched) */
static int watch_over(const char **saver_name)
{
	signal(SIGCHLD, SIG_DFL);   /* (one that ignores it may have started this: its end would go unseen) */
	for (;;) {
		int p[2];
		if (pipe2(p, O_CLOEXEC) != 0)
			return -1;
		struct timespec t0;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		pid_t pid = fork();
		if (pid <= 0) {
			close(p[0]);
			if (pid == 0)
				said_fd = p[1];
			else
				close(p[1]);
			return pid == 0 ? 0 : -1;
		}
		close(p[1]);
		int st = 0;
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
			;
		char c;
		fcntl(p[0], F_SETFL, O_NONBLOCK);   /* (whatever it left running may hold the pipe: not waited for) */
		int was_locked = read(p[0], &c, 1) == 1;
		close(p[0]);
		if (!was_locked || (WIFEXITED(st) && WEXITSTATUS(st) == 0))
			_exit(WIFEXITED(st) ? WEXITSTATUS(st) : 1);
		*saver_name = NULL;   /* (locked again: the plain lock, whatever it was) */
		struct timespec t1;
		clock_gettime(CLOCK_MONOTONIC, &t1);
		if (t1.tv_sec - t0.tv_sec < 2)
			nanosleep(&(struct timespec){0, 250000000}, NULL);   /* (dying as it starts: not over and over at once) */
	}
}

static void unlocked(void)
{
	unlocked_ok = 1;
	ui_quit();
}

static char check_buf[512], check_said[512];   /* (check_said: PAM's last error) */
static size_t check_len;

static void check_timeout(void *arg);

/* the check over (ok: the password's right), the child gone; the dialog says why not (else PAM's last error) */
static void check_end(int ok, const char *why)
{
	ui_unwatch(check_fd);
	close(check_fd);
	check_fd = -1;
	ui_timer_cancel(check_timeout, NULL);
	kill(checker, SIGKILL);   /* (still there when it was given up on: not yet collected, so it's ours) */
	while (waitpid(checker, NULL, 0) < 0 && errno == EINTR)
		;
	checker = 0;
	check_len = 0;
	if (ok) {
		unlocked();
		return;
	}
	if (!dlg)
		return;
	if (!why)
		why = *check_said ? check_said
		                  : _("The password is incorrect. Letters in passwords must be typed using the correct case.");
	ui_set_text(status, why);
	ui_set_text(pw_edit, "");
	pw_edit->disabled = ok_b->disabled = 0;
	dlg->focus = pw_edit;
	ui_redraw(dlg);
	last_input = now_ms();
}

/* PAM that doesn't answer (a network login server that's away): not waited for past a minute */
static void check_timeout(void *arg)
{
	(void)arg;
	if (checker)
		check_end(0, _("The password couldn't be checked. Try again."));
}

static void check_done(void *arg)
{
	(void)arg;
	ssize_t k = read(check_fd, check_buf + check_len, sizeof check_buf - 1 - check_len);
	if (k < 0 && errno == EINTR)
		return;
	if (k <= 0) {
		check_end(0, NULL);
		return;
	}
	check_len += (size_t)k;
	while (check_len) {
		if (check_buf[0] == 'y' || check_buf[0] == 'n') {
			check_end(check_buf[0] == 'y', NULL);
			return;
		}
		char *z = memchr(check_buf, 0, check_len);
		if (!z) {
			if (check_len == sizeof check_buf - 1)
				check_len = 0;   /* (longer than anything PAM says: dropped) */
			return;
		}
		if (check_buf[0] == 'e')
			snprintf(check_said, sizeof check_said, "%s", check_buf + 1);
		if ((check_buf[0] == 'm' || check_buf[0] == 'e') && dlg) {
			ui_set_text(status, check_buf + 1);
			ui_redraw(dlg);
		}
		size_t used = (size_t)(z + 1 - check_buf);
		memmove(check_buf, z + 1, check_len - used);
		check_len -= used;
	}
}

static void ok_clicked(Widget *w)
{
	(void)w;
	if (checker)
		return;
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0)   /* (nothing PAM runs keeps it open) */
		return;
	pid_t p = fork();
	if (p == 0) {
		close(fds[0]);
		said_to = fds[1];
		char ok = pam_check(pw_edit->text) ? 'y' : 'n';
		_exit(write(fds[1], &ok, 1) == 1 ? 0 : 1);
	}
	explicit_bzero(pw_edit->text, sizeof pw_edit->text);   /* (the child has its copy) */
	close(fds[1]);
	if (p < 0) {
		close(fds[0]);
		return;
	}
	checker = p, check_fd = fds[0];
	check_len = 0;
	*check_said = 0;
	ui_watch(check_fd, check_done, NULL);
	ui_timer(60000, check_timeout, NULL);
	ui_set_text(status, _("Checking the password..."));
	pw_edit->disabled = ok_b->disabled = 1;   /* (Cancel stays: it stops the check) */
	ui_redraw(dlg);
}

/* ---- the screen ---- */

static void padlock(Surface *s, int x, int y)   /* (the icon theme's, or this when it has none) */
{
	const Drawable d = s->pm;
	const RGB gold = {230, 190, 60}, dark = {150, 110, 20}, steel = {160, 160, 168};
	if (icons_show(s, "system-lock-screen", x, y, 32))
		return;
	fill(d, x + 8, y + 2, 16, 3, steel);
	fill(d, x + 6, y + 4, 4, 12, steel);
	fill(d, x + 22, y + 4, 4, 12, steel);
	line(d, x + 6, y + 4, x + 6, y + 15, C_DKSHADOW);
	line(d, x + 25, y + 4, x + 25, y + 15, C_SHADOW);
	fill(d, x + 3, y + 14, 26, 16, gold);
	line(d, x + 3, y + 14, x + 28, y + 14, (RGB){255, 230, 140});
	line(d, x + 28, y + 15, x + 28, y + 29, dark);
	line(d, x + 3, y + 29, x + 28, y + 29, dark);
	fill(d, x + 15, y + 19, 3, 3, C_DKSHADOW);
	fill(d, x + 16, y + 22, 1, 4, C_DKSHADOW);
}

/* a window drawn as Windows' (no window manager frames it: it's over everything) */
static void frame(Surface *s, int x, int y, int w, int h, const char *title)
{
	fill(s->pm, x, y, w, h, C_FACE);
	bevel(s->pm, x, y, w, h, BEVEL_WINDOW);
	gradient(s, x + 3, y + 3, w - 6, 18, C_ACTIVE1, C_ACTIVE2, 0);
	font_draw_fit(bold, s, x + 7, y + 3 + (18 + font_ascent(bold) - 3) / 2, w - 14, C_CAPTEXT, title);
}

/* the lines of a text that fit in w (at most max), into buf (NUL-separated) */
static int wrap(BFont *f, const char *t, int w, char *buf, size_t n, const char **lines, int max)
{
	snprintf(buf, n, "%s", t);
	int k = 0;
	char *p = buf;
	while (*p && k < max) {
		char *brk = NULL, *q = p;
		while (*q && *q != '\n') {
			char *e = strchr(q, ' ');
			char *end = e && (!strchr(q, '\n') || e < strchr(q, '\n')) ? e : q + strcspn(q, "\n");
			if (font_width(f, p, (int)(end - p)) > w && brk)
				break;
			brk = end;
			q = *end == ' ' ? end + 1 : end;
		}
		char *end = brk ? brk : q;
		lines[k++] = p;
		p = *end ? end + 1 : end;
		*end = 0;
	}
	return k;
}

/* the background, drawn once per screen size: the colour, then the picture on each monitor */
static void draw_background(Surface *s)
{
	if (bg_pm && (bg_w != scr_w || bg_h != scr_h)) {
		XFreePixmap(dpy, bg_pm);
		bg_pm = None;
	}
	if (!bg_pm && *bg_path && !bg_failed) {   /* (each monitor the picture's shape nearest its own) */
		bg_pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)scr_w, (unsigned)scr_h,
		                      (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
		bg_w = scr_w, bg_h = scr_h;
		draw_scratch_begin();
		fill(bg_pm, 0, 0, scr_w, scr_h, desk);
		draw_scratch_end();
		if (image_draw_desktop(dpy, bg_pm, bg_path, bg_fit, scr_w, scr_h) != 0) {
			XFreePixmap(dpy, bg_pm);
			bg_pm = None;
			bg_failed = 1;
		}
	}
	if (!bg_pm) {
		fill(s->pm, 0, 0, scr_w, scr_h, desk);
		return;
	}
	if (s->mirror) {   /* (laid out right to left: flipped in, so the picture's on the screen as it is) */
		static Picture pic;
		static Pixmap pic_of;
		if (pic_of != bg_pm) {
			if (pic)
				XRenderFreePicture(dpy, pic);
			pic = XRenderCreatePicture(dpy, bg_pm, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, DefaultScreen(dpy))), 0, NULL);
			pic_of = bg_pm;
		}
		draw_flipped(s, pic, 0, 0, scr_w, scr_h);
	} else
		XCopyArea(dpy, bg_pm, s->pm, draw_gc(), 0, 0, (unsigned)scr_w, (unsigned)scr_h, 0, 0);
}

static void draw_locked(Surface *s)
{
	draw_background(s);
	if (mode != M_LOCKED)
		return;
	BFont *f = ui_font(0);
	char buf[1024], text[600];
	/* (without the keyboard and the mouse held, what's typed goes to another program: no password's asked) */
	snprintf(text, sizeof text, "%s\n\n%s\n\n%s", _("This computer is in use and has been locked."), who,
	         grabbed == 3 ? _("Press any key to unlock this computer.")
	                      : _("Another program is holding the keyboard or the mouse. This computer can't be unlocked "
	                          "until it lets them go."));
	const char *lines[12];
	int w = DW, n = wrap(f, text, w - 70, buf, sizeof buf, lines, 12), lh = font_height(f);
	int h = 34 + (n * lh > 32 ? n * lh : 32) + 22, x = mon_x + (mon_w - w) / 2, y = mon_y + (mon_h - h) / 2;
	if (s->mirror)   /* (laid out right to left: the main monitor's middle, from the screen's right) */
		x = scr_w - mon_x - mon_w + (mon_w - w) / 2;
	frame(s, x, y, w, h, _("Computer Locked"));
	padlock(s, x + 14, y + 34);
	for (int i = 0; i < n; i++)
		font_draw(f, s, x + 58, y + 34 + font_ascent(f) + i * lh, C_TEXT, lines[i], -1);
}

static void draw_canvas(Widget *wd, Surface *s)
{
	(void)wd;
	if (mode == M_SAVER && s->mirror) {   /* (laid out right to left: the saver drawn as it is, then flipped in) */
		static Surface plain;
		surface_ensure(&plain, scr_w, scr_h);
		plain.mirror = 0;
		draw_scratch_begin();
		saver_frame(&plain);
		draw_scratch_end();
		draw_flipped(s, plain.pic, 0, 0, scr_w, scr_h);
	} else if (mode == M_SAVER)
		saver_frame(s);
	else
		draw_locked(s);
}

/* is the monitor off (DPMS)? asked once a second at most */
static int have_dpms = -1;

static int monitor_off(void)
{
	static long asked;
	static int off;
	long now = now_ms();
	if (now - asked < 1000)
		return off;
	asked = now;
	int ev, err;
	if (have_dpms < 0)
		have_dpms = DPMSQueryExtension(dpy, &ev, &err) && DPMSCapable(dpy);
	CARD16 level;
	BOOL on;
	off = have_dpms && DPMSInfo(dpy, &level, &on) && on && level != DPMSModeOn;
	return off;
}

/* a screen saver's frames (none for the blank one, nor while locked: then it isn't called) */
static void tick(void *arg)
{
	(void)arg;
	if (mode != M_SAVER || saver <= S_BLANK)
		return;
	int off = monitor_off();   /* (nothing drawn for a monitor that's off: only looked at again now and then) */
	if (!off)
		ui_damage(canvas);
	ui_timer(off ? 1000 : FRAME_MS, tick, NULL);
}

static void show_unlock(void);
static void back_to_saver(void *arg);

/* where the pointer is: moving it a few pixels from there wakes the screen saver */
static void pointer_here(void)
{
	Window r, ch;
	int wx, wy;
	unsigned mask;
	if (!XQueryPointer(dpy, DefaultRootWindow(dpy), &r, &ch, &start_x, &start_y, &wx, &wy, &mask))
		start_x = -1;
}

static void set_mode(int m)
{
	mode = m;
	ui_timer_cancel(tick, NULL);
	tick(NULL);
	ui_timer_cancel(back_to_saver, NULL);
	if (m == M_LOCKED && saver >= 0)
		ui_timer(60000, back_to_saver, NULL);   /* (left alone: the screen saver again) */
	ui_damage(canvas);
}

static void back_to_saver(void *arg)
{
	(void)arg;
	if (mode == M_LOCKED && now_ms() - last_input >= 59000) {
		saver_start(dpy, saver, scr_w, scr_h);
		pointer_here();
		set_mode(M_SAVER);
	} else if (mode == M_LOCKED)
		ui_timer(5000, back_to_saver, NULL);
}

static void dlg_idle(void *arg);

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
	ui_timer_cancel(dlg_idle, NULL);
	if (mode == M_UNLOCK)   /* (a key brings it back) */
		set_mode(M_LOCKED);
}

/* the window manager's close, or Escape with nothing to cancel: it stays */
static void stays(UiWindow *uw)
{
	(void)uw;
}

static void close_unlock(void)
{
	if (checker)
		check_end(0, NULL);
	if (dlg) {
		explicit_bzero(pw_edit->text, sizeof pw_edit->text);
		ui_close(dlg);
	}
	XSetInputFocus(dpy, cover->xwin, RevertToParent, CurrentTime);
	set_mode(M_LOCKED);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	close_unlock();
}

static void draw_dlg_back(Widget *wd, Surface *s)
{
	frame(s, 0, 0, wd->w, wd->h, _("Unlock Computer"));
	padlock(s, 14, 34);
}

/* idle in the dialog: it goes, the password with it */
static void dlg_idle(void *arg)
{
	(void)arg;
	if (!dlg)
		return;
	if (!checker && now_ms() - last_input > 30000)
		close_unlock();
	else
		ui_timer(2000, dlg_idle, NULL);
}

static int dlg_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	last_input = now_ms();
	if (sym == XK_Escape) {
		close_unlock();
		return 1;
	}
	return 0;
}

static void show_unlock(void)
{
	if (dlg)
		return;
	dlg = ui_window(_("Unlock Computer"), DW, DH, 1);
	if (!dlg) {
		set_mode(M_LOCKED);   /* (a key tries again) */
		return;
	}
	XSetWindowAttributes a = {.override_redirect = True};
	XChangeWindowAttributes(dpy, dlg->xwin, CWOverrideRedirect, &a);
	XMoveWindow(dpy, dlg->xwin, mon_x + (mon_w - DW) / 2, mon_y + (mon_h - DH) / 2);
	dlg->on_destroy = dlg_gone;
	dlg->on_key = dlg_key;
	dlg->on_close = stays;
	Widget *back = ui_add(dlg, UI_CUSTOM, 0, 0, DW, DH, "");
	back->draw = draw_dlg_back;
	char t[400];
	snprintf(t, sizeof t, "%s\n%s", _("This computer is in use and has been locked."), who);
	ui_add(dlg, UI_LABEL, 58, 34, DW - 70, 44, t);
	BFont *f = ui_font(0);   /* (the fields after the longer label, in whatever language) */
	int lw = font_width(f, _("User name:"), -1), l2 = font_width(f, _("Password:"), -1);
	lw = (lw > l2 ? lw : l2) + 10;
	ui_add(dlg, UI_LABEL, 58, 90, lw, 16, _("User name:"));
	Widget *u = ui_add(dlg, UI_EDIT, 58 + lw, 86, DW - 70 - lw, 21, user);
	u->disabled = 1;
	ui_add(dlg, UI_LABEL, 58, 118, lw, 16, _("Password:"));
	pw_edit = ui_add(dlg, UI_EDIT, 58 + lw, 114, DW - 70 - lw, 21, "");
	pw_edit->password = 1;
	pw_edit->on_activate = ok_clicked;
	status = ui_add(dlg, UI_LABEL, 58, 144, DW - 70, 32, "");
	ok_b = ui_add(dlg, UI_BUTTON, DW - 12 - 75 - 6 - 75, DH - 35, 75, 23, _("OK"));
	ok_b->is_default = 1;
	ok_b->on_change = ok_clicked;
	cancel_b = ui_add(dlg, UI_BUTTON, DW - 12 - 75, DH - 35, 75, 23, _("Cancel"));
	cancel_b->is_cancel = 1;
	cancel_b->on_change = cancel_clicked;
	dlg->focus = pw_edit;
	ui_show(dlg);
	XSetInputFocus(dpy, dlg->xwin, RevertToParent, CurrentTime);
	last_input = now_ms();
	ui_timer(2000, dlg_idle, NULL);
}

/* a key, a click, the mouse moved: back from the screen saver, or on to the password */
static void woken(void)
{
	last_input = now_ms();
	if (mode == M_UNLOCK)
		return;
	/* the monitor on, whatever happened meanwhile (input should do it, but a driver may not) */
	CARD16 level;
	BOOL on;
	if (have_dpms > 0 && DPMSInfo(dpy, &level, &on) && on && level != DPMSModeOn)
		DPMSForceLevel(dpy, DPMSModeOn);
	XResetScreenSaver(dpy);
	if (!locked) {
		ui_quit();
		return;
	}
	if (grabbed != 3) {   /* (the password would go to whoever holds the keys) */
		if (mode == M_SAVER)
			set_mode(M_LOCKED);
		return;
	}
	set_mode(M_UNLOCK);
	show_unlock();
}

/* over everything: notifications, menus and other programs' windows that came up since too */
static void on_top(void)
{
	if (dlg) {   /* (the dialog first, and the cover right under it: the other way round it'd be over the dialog a moment, a blink) */
		XRaiseWindow(dpy, dlg->xwin);
		XConfigureWindow(dpy, cover->xwin, CWSibling | CWStackMode, &(XWindowChanges){.sibling = dlg->xwin, .stack_mode = Below});
	} else
		XRaiseWindow(dpy, cover->xwin);
}

/* held: nothing else hears the keyboard or the pointer while it's up (again until it works: a menu that's
   open holds them for a moment) */
static void grab(void *arg)
{
	(void)arg;
	if (grabbed != 3) {
		if (!(grabbed & 1) && XGrabKeyboard(dpy, cover->xwin, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess)
			grabbed |= 1;
		if (!(grabbed & 2) &&
		    XGrabPointer(dpy, cover->xwin, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
		                 GrabModeAsync, None, None, CurrentTime) == GrabSuccess)
			grabbed |= 2;
		if (grabbed == 3 && mode == M_LOCKED)   /* (held at last: "press any key" now) */
			ui_damage(canvas);
	}
	on_top();
	ui_timer(grabbed == 3 ? 1000 : 100, grab, NULL);
}

static Window parent_of(Window w)
{
	Window r, p = None, *kids = NULL;
	unsigned n;
	if (XQueryTree(dpy, w, &r, &p, &kids, &n) && kids)
		XFree(kids);
	return p;
}

/* the screen unmapped, or put in another window, by another program: back as it was, the keys and the mouse taken
   again (the server let go of them as it went) */
static void cover_back(void)
{
	Window root = DefaultRootWindow(dpy);
	XWindowAttributes wa;
	if (dlg && XGetWindowAttributes(dpy, dlg->xwin, &wa) && wa.map_state != IsViewable) {
		if (parent_of(dlg->xwin) != root)
			XReparentWindow(dpy, dlg->xwin, root, mon_x + (mon_w - DW) / 2, mon_y + (mon_h - DH) / 2);
		XMapRaised(dpy, dlg->xwin);
		XSetInputFocus(dpy, dlg->xwin, RevertToParent, CurrentTime);
	}
	if (XGetWindowAttributes(dpy, cover->xwin, &wa) && wa.map_state == IsViewable)
		return;
	if (parent_of(cover->xwin) != root)
		XReparentWindow(dpy, cover->xwin, root, 0, 0);
	XMapRaised(dpy, cover->xwin);
	grabbed = 0;
	if (mode == M_UNLOCK)
		close_unlock();   /* (no password typed until they're held again) */
	ui_damage(canvas);
	ui_timer_cancel(grab, NULL);
	grab(NULL);
}

/* the screen's size, and the main monitor's place in it */
static void measure(void)
{
	ui_screen_size(&scr_w, &scr_h);
	MonRect m = mon_main(dpy, scr_w, scr_h);
	mon_x = m.x, mon_y = m.y, mon_w = m.w, mon_h = m.h;
}

/* the screen changed (a monitor that went to sleep and came back can change it): still all of it covered,
   the dialog in the main monitor's middle */
static void screen_changed(void)
{
	measure();
	XMoveResizeWindow(dpy, cover->xwin, 0, 0, (unsigned)scr_w, (unsigned)scr_h);
	canvas->w = scr_w, canvas->h = scr_h;
	if (mode == M_SAVER && saver >= 0)
		saver_start(dpy, saver, scr_w, scr_h);
	if (dlg)
		XMoveWindow(dpy, dlg->xwin, mon_x + (mon_w - DW) / 2, mon_y + (mon_h - DH) / 2);
	ui_damage(canvas);
}

/* _DESKPAD_LOCK on our window: 1 once the computer's locked (what's asked to lock waits for it; so does sleeping) */
static void mark_locked(void)
{
	long v = locked;
	XChangeProperty(dpy, cover->xwin, a_lock, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
}

static int says_locked(Window w)
{
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	int yes = XGetWindowProperty(dpy, w, a_lock, 0, 1, False, XA_CARDINAL, &type, &fmt, &n, &after, &data) == Success &&
	          data && type == XA_CARDINAL && fmt == 32 && n == 1 && *(long *)data == 1;
	if (data)
		XFree(data);
	return yes;
}

static int hook(XEvent *e)
{
	if (rr_event >= 0 && e->type == rr_event + RRScreenChangeNotify) {
		XRRUpdateConfiguration(e);
		screen_changed();
		return 1;
	}
	if (e->type == ClientMessage && e->xclient.message_type == a_lock) {
		locked = 1;   /* (someone locked the computer while the screen saver was up) */
		say_locked();
		mark_locked();
		return 1;
	}
	if (e->type == DestroyNotify && cover && e->xdestroywindow.window == cover->xwin)
		_exit(3);   /* (destroyed by another program: the parent locks again) */
	if (e->type == DestroyNotify && dlg && e->xdestroywindow.window == dlg->xwin) {
		ui_close(dlg);   /* (the same: a key brings another) */
		return 1;
	}
	/* (nothing another program sends closes it: WM_DELETE_WINDOW above all) */
	if (e->type == ClientMessage &&
	    ((cover && e->xclient.window == cover->xwin) || (dlg && e->xclient.window == dlg->xwin)))
		return 1;
	if (e->type == SelectionClear && e->xselectionclear.selection == a_lock)
		return 1;   /* (still ours to hold: whoever took it didn't ask) */
	if (cover && (e->type == UnmapNotify || e->type == ReparentNotify) &&
	    (e->xany.window == cover->xwin || (dlg && e->xany.window == dlg->xwin))) {
		cover_back();
		return 1;
	}
	if (cover && e->type == ConfigureNotify && e->xany.window == cover->xwin &&
	    (e->xconfigure.x || e->xconfigure.y || e->xconfigure.width != scr_w || e->xconfigure.height != scr_h))
		XMoveResizeWindow(dpy, cover->xwin, 0, 0, (unsigned)scr_w, (unsigned)scr_h);   /* (all of the screen still) */
	/* another program's window mapped, or raised over ours: under it again, at once (not at the next second) */
	Window root = DefaultRootWindow(dpy);
	if (cover && (e->type == MapNotify || e->type == ConfigureNotify) && e->xany.window == root) {
		Window w = e->type == MapNotify ? e->xmap.window : e->xconfigure.window;
		if (w != cover->xwin && (!dlg || w != dlg->xwin) &&
		    (e->type == MapNotify || e->xconfigure.above == cover->xwin || (dlg && e->xconfigure.above == dlg->xwin)))
			on_top();
		return 1;
	}
	int ours_cover = cover && e->xany.window == cover->xwin;
	if (e->type == MotionNotify && ours_cover) {
		int x = e->xmotion.x_root, y = e->xmotion.y_root;
		if (start_x < 0)
			start_x = x, start_y = y;
		else if (abs(x - start_x) > 6 || abs(y - start_y) > 6)
			woken();
		return 1;
	}
	if ((e->type == ButtonPress || e->type == KeyPress) && (ours_cover || mode != M_UNLOCK)) {
		if (mode == M_UNLOCK && dlg)   /* (the dialog lost the focus somehow: it gets it back) */
			XSetInputFocus(dpy, dlg->xwin, RevertToParent, CurrentTime);
		woken();
		return 1;
	}
	return 0;
}

/* ---- the preview: a screen saver in Display Properties' little monitor ---- */

static int preview_gone;

static int preview_error(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;
	preview_gone = 1;   /* (its window went: Display Properties closed) */
	return 0;
}

static int preview(const char *name, const char *id)
{
	Window w = (Window)strtoul(id, NULL, 0);
	int which = saver_find(name);
	if (!w || which < 0)
		return 2;
	XSetErrorHandler(preview_error);
	XWindowAttributes wa;
	if (!XGetWindowAttributes(dpy, w, &wa))
		return 1;
	XSelectInput(dpy, w, StructureNotifyMask);
	Surface s = {0};
	surface_ensure(&s, wa.width, wa.height);
	saver_start(dpy, which, wa.width, wa.height);
	while (!preview_gone) {
		while (XPending(dpy)) {
			XEvent e;
			XNextEvent(dpy, &e);
			if (e.type == DestroyNotify)
				return 0;
		}
		saver_frame(&s);
		XCopyArea(dpy, s.pm, w, draw_gc(), 0, 0, (unsigned)wa.width, (unsigned)wa.height, 0, 0);
		XSync(dpy, False);
		struct pollfd p = {ConnectionNumber(dpy), POLLIN, 0};
		poll(&p, 1, which == S_BLANK ? 1000 : FRAME_MS);
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *saver_name = NULL, *preview_id = NULL;
	int no_password = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--saver") && i + 1 < argc)
			saver_name = argv[++i];
		else if (!strcmp(argv[i], "--preview") && i + 2 < argc)
			saver_name = argv[i + 1], preview_id = argv[i + 2], i += 2;
		else if (!strcmp(argv[i], "--no-password"))
			no_password = 1;
		else {
			fprintf(stderr, "usage: deskpad-lock [--saver NAME [--no-password] | --preview NAME WINDOW]\n");
			return 2;
		}
	}
	signal(SIGPIPE, SIG_IGN);
	if (!preview_id)
		watch_over(&saver_name);
	ui_set_class("deskpad-lock");
	setenv("DESKPAD_UNSCALED", "1", 1);   /* (its screen savers and background are the screen's pixels: not scaled) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-lock: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	if (preview_id)
		return preview(saver_name, preview_id);

	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	unsigned r, g, b;
	if (sscanf(config_get(c, "desktop", "color", ""), "#%2x%2x%2x", &r, &g, &b) == 3)
		desk = (RGB){(unsigned char)r, (unsigned char)g, (unsigned char)b};
	const char *bg = config_get(c, "lockscreen", "background", "desktop");
	if (!strcmp(bg, "picture")) {   /* (its own picture, filling each monitor) */
		snprintf(bg_path, sizeof bg_path, "%s", config_get(c, "lockscreen", "picture", ""));
	} else if (strcmp(bg, "color")) {   /* (the desktop's picture, as the desktop fits it) */
		if (!config_bool(c, "slideshow", "on", 0) || !slides_current(dpy, bg_path, sizeof bg_path))   /* (a slide show's: the one that's there) */
			snprintf(bg_path, sizeof bg_path, "%s", config_get(c, "desktop", "wallpaper", image_default_wallpaper()));
		for (int i = 0; i < 5; i++)
			if (!strcmp(config_get(c, "desktop", "fit", "fill"), image_fits[i]))
				bg_fit = i;
	}
	if (!getenv("DESKPAD_MARQUEE"))
		setenv("DESKPAD_MARQUEE", config_get(c, "screensaver", "marquee_text", "Deskpad"), 1);
	if (saver_name) {
		saver = saver_find(saver_name);
		if (saver < 0) {
			fprintf(stderr, "deskpad-lock: no screen saver called %s\n", saver_name);
			config_free(c);
			return 2;
		}
		locked = !no_password && config_bool(c, "screensaver", "password", 0);
		mode = M_SAVER;
	} else {
		locked = 1;
		mode = M_LOCKED;
		saver = saver_find(config_get(c, "screensaver", "name", "none"));   /* (after a minute, while locked) */
	}
	config_free(c);
	if (locked)
		say_locked();

	/* one at a time: locking while a screen saver is up makes that one ask for the password; one that was on its way
	   out as it was told (woken, no password) goes without saying it's locked, and this one locks instead (as it
	   does after 3 s of one that doesn't answer) */
	a_lock = XInternAtom(dpy, "_DESKPAD_LOCK", False);
	Window told = None;
	for (int tries = 0; tries < 150; tries++) {
		Window other = XGetSelectionOwner(dpy, a_lock);
		if (other == None)
			break;
		if (saver_name || says_locked(other))
			return 0;
		if (other != told) {
			XClientMessageEvent m = {.type = ClientMessage, .window = other, .message_type = a_lock, .format = 32};
			XSendEvent(dpy, other, False, NoEventMask, (XEvent *)&m);
			told = other;
		}
		XSync(dpy, False);
		nanosleep(&(struct timespec){0, 20000000}, NULL);
	}

	struct passwd *pw = getpwuid(getuid());
	snprintf(user, sizeof user, "%s", pw ? pw->pw_name : "?");
	char real[96] = "";
	if (pw && pw->pw_gecos && *pw->pw_gecos)
		snprintf(real, sizeof real, "%.*s", (int)strcspn(pw->pw_gecos, ","), pw->pw_gecos);
	char name[LOGIN_NAME_MAX + 100];
	if (*real && strcmp(real, user))
		snprintf(name, sizeof name, "%s (%s)", user, real);
	else
		snprintf(name, sizeof name, "%s", user);
	snprintf(who, sizeof who, _("Only %s can unlock this computer."), name);
	bold = ui_font(1);

	measure();
	cover = ui_window("deskpad-lock", scr_w, scr_h, 1);
	if (!cover)
		return 1;
	XSetWindowAttributes a = {.override_redirect = True};
	XChangeWindowAttributes(dpy, cover->xwin, CWOverrideRedirect, &a);
	ui_window_ground(cover, (long)BlackPixel(dpy, DefaultScreen(dpy)));
	cover->on_close = stays;
	canvas = ui_add(cover, UI_CUSTOM, 0, 0, scr_w, scr_h, "");
	canvas->draw = draw_canvas;
	XSetSelectionOwner(dpy, a_lock, cover->xwin, CurrentTime);
	mark_locked();
	XWindowAttributes ra;   /* (the other windows' mapping and stacking, to stay over them) */
	if (XGetWindowAttributes(dpy, DefaultRootWindow(dpy), &ra))
		XSelectInput(dpy, DefaultRootWindow(dpy), ra.your_event_mask | SubstructureNotifyMask);
	int rr_err;
	if (XRRQueryExtension(dpy, &rr_event, &rr_err))
		XRRSelectInput(dpy, DefaultRootWindow(dpy), RRScreenChangeNotifyMask);
	else
		rr_event = -1;
	if (saver >= 0 && mode == M_SAVER)
		saver_start(dpy, saver, scr_w, scr_h);
	ui_event_hook(hook);
	pointer_here();
	ui_show(cover);
	XSetInputFocus(dpy, cover->xwin, RevertToParent, CurrentTime);
	last_input = now_ms();
	if (mode == M_LOCKED)
		set_mode(M_LOCKED);
	grab(NULL);
	tick(NULL);
	ui_run();
	return locked && !unlocked_ok ? 3 : 0;
}
