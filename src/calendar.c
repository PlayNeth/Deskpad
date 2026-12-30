/* The clock's flyout: a click on the taskbar's clock opens a month's calendar beside an analog clock (as in
 * Windows 2000's Date/Time Properties), the time and the date under it, and a way into Date/Time Properties.
 * It holds the pointer and the keyboard as the menus do: a click anywhere else, or Escape, closes it; the arrows
 * (or Page Up and Page Down, or the wheel) go through the months, Home back to this one. The weeks' numbers (ISO 8601)
 * stand before them when that's asked for (Taskbar and Start Menu); the clocks of one or two other places (Date/Time
 * Properties > Additional Clocks) in a column of their own at its end. */
#define _GNU_SOURCE
#include "deskpad.h"
#include "clockface.h"
#include "isoweek.h"
#include "util.h"
#include "zone.h"

#include <X11/keysym.h>
#include <langinfo.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define LOCAL_W (404 + WEEKS_W)   /* (the days and this place's clock) */
#define W (LOCAL_W + others_w)
#define H 200
#define CELL_W 26
#define CELL_H 18
#define WEEKS_W (settings.week_numbers ? 24 : 0)   /* (their numbers, before the days) */
#define CAL_X (12 + WEEKS_W)
#define CAL_Y 12
#define CLOCK_R 62
#define OTHER_R 32

static Window win;
static time_t drawn;             /* (the second the clock shows) */
static Surface buf;
static int month, year;          /* (the month shown) */
static int hot = -1;             /* (the pointer over: 0 previous, 1 next, 2 the link) */
static BFont *title_font, *time_font;
static OtherClock others[2];
static int nothers, others_w;    /* (the other places' clocks, and how wide their column is: 0 without any) */

static int weekday_of(int d, int m, int y);

static int first_weekday(void)   /* 0 Sunday .. 6 Saturday: the locale's */
{
	/* (glibc counts first_weekday from 1, at the weekday of week_1stday, a date as YYYYMMDD: most often a Sunday) */
	const char *f = nl_langinfo(_NL_TIME_FIRST_WEEKDAY);
	int d = f ? (unsigned char)*f : 1;
	unsigned int n = (unsigned int)(uintptr_t)nl_langinfo(_NL_TIME_WEEK_1STDAY);   /* (a number, handed over as a pointer) */
	int base = n > 10000000 ? weekday_of((int)(n % 100), (int)(n / 100 % 100) - 1, (int)(n / 10000)) : 0;
	return d >= 1 && d <= 7 ? (base + d - 1) % 7 : 0;
}

static int days_in(int m, int y)
{
	static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : d[m];
}

static int weekday_of(int d, int m, int y)   /* 0 Sunday */
{
	struct tm tm = {.tm_mday = d, .tm_mon = m, .tm_year = y - 1900, .tm_hour = 12};
	mktime(&tm);
	return tm.tm_wday;
}

int clocks_elsewhere(time_t now, int fresh, OtherClock out[2])
{
	static ZoneFile *files[2];
	struct tm here, there;
	int n = 0;
	localtime_r(&now, &here);
	for (int i = 0; i < 2; i++) {
		if (fresh) {
			zone_free(files[i]);
			files[i] = *settings.clocks[i].zone ? zone_open(settings.clocks[i].zone) : NULL;
		}
		if (!*settings.clocks[i].zone)
			continue;
		OtherClock *o = &out[n++];
		*o = (OtherClock){.h = -1, .time = "--:--"};
		setf(o->name, sizeof o->name, "%s", settings.clocks[i].name);
		if (!*o->name) {   /* (none given: its city's) */
			setf(o->name, sizeof o->name, "%s", path_name(settings.clocks[i].zone));
			for (char *p = o->name; *p; p++)
				if (*p == '_')
					*p = ' ';
		}
		if (!files[i] || zone_local(files[i], now, &there))
			continue;
		o->h = there.tm_hour, o->m = there.tm_min, o->s = there.tm_sec;
		i18n_clock(o->time, sizeof o->time, &there, settings.clock_24h);
		if (there.tm_mday != here.tm_mday)
			strftime(o->day, sizeof o->day, "%A", &there);
	}
	return n;
}

/* where things are */
static void arrow_rect(int which, int *x, int *y, int *w, int *h)
{
	*w = 18, *h = 18, *y = CAL_Y;
	*x = which ? CAL_X + 7 * CELL_W - 18 : CAL_X;
}

static void link_rect(int *x, int *y, int *w, int *h)
{
	const char *t = _("Date/Time Properties...");
	*w = font_width(font, t, -1) + 8, *h = 18;
	*x = CAL_X - WEEKS_W - 4, *y = H - 24;
}

static int inside(int px, int py, int x, int y, int w, int h)
{
	return px >= x && px < x + w && py >= y && py < y + h;
}

static void draw(void)
{
	if (!win)
		return;
	if (!title_font)
		title_font = font_bold;
	draw_at(0, 0, wm_pct);   /* (logical pixels: the text size's; the font opened at it too) */
	if (!time_font)
		time_font = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:bold:pixelsize=20");
	surface_ensure(&buf, W, H);
	buf.mirror = wm_rtl;   /* (right to left: the days running from the right, the clock at the left) */
	Pixmap pm = buf.pm;
	fill(pm, 0, 0, W, H, C_FACE);
	bevel(pm, 0, 0, W, H, BEVEL_WINDOW);
	time_t now = clock_now();
	struct tm tm;
	localtime_r(&now, &tm);
	drawn = now;

	/* the month: its name and the arrows */
	int gw = 7 * CELL_W;
	for (int k = 0; k < 2; k++) {
		int x, y, w, h;
		arrow_rect(k, &x, &y, &w, &h);
		bevel(pm, x, y, w, h, BEVEL_RAISED);
		RGB c = C_TEXT;
		for (int i = 0; i < 4; i++)   /* (a small triangle) */
			line(pm, k ? x + 7 + i : x + 10 - i, y + 5 + i, k ? x + 7 + i : x + 10 - i, y + 12 - i, c);
	}
	struct tm shown = {.tm_mday = 1, .tm_mon = month, .tm_year = year - 1900, .tm_hour = 12};
	mktime(&shown);
	char title[64];
	/* TRANSLATORS: the calendar's month and year (strftime: %B the month's name, %Y the year) */
	strftime(title, sizeof title, _("%B %Y"), &shown);
	int tw = font_width(title_font, title, -1);
	font_draw(title_font, &buf, CAL_X + (gw - tw) / 2, CAL_Y + 13, C_TEXT, title, -1);

	/* the days: a white sheet, the week's days along its top */
	int gy = CAL_Y + 24;
	int sx = CAL_X - WEEKS_W;
	fill(pm, sx, gy, gw + WEEKS_W, CELL_H * 7 + 4, C_WINDOW);
	bevel(pm, sx - 2, gy - 2, gw + WEEKS_W + 4, CELL_H * 7 + 8, BEVEL_SUNKEN);
	if (WEEKS_W)
		line(pm, CAL_X - 2, gy + CELL_H + 4, CAL_X - 2, gy + CELL_H * 7, C_SHADOW);
	int fw = first_weekday();
	for (int i = 0; i < 7; i++) {
		struct tm d = {.tm_wday = (fw + i) % 7};
		char name[32], cut[16];
		strftime(name, sizeof name, "%a", &d);
		/* (two letters, counted as characters: "do", "Su") */
		int bytes = 0, chars = 0;
		while (name[bytes] && chars < 2) {
			bytes++;
			while ((name[bytes] & 0xc0) == 0x80)
				bytes++;
			chars++;
		}
		snprintf(cut, sizeof cut, "%.*s", bytes, name);
		int cw = font_width(font, cut, -1);
		font_draw(font, &buf, CAL_X + i * CELL_W + (CELL_W - cw) / 2, gy + 13, C_ACTIVE1, cut, -1);
	}
	line(pm, CAL_X + 4, gy + CELL_H, CAL_X + gw - 5, gy + CELL_H, C_SHADOW);
	int start = (weekday_of(1, month, year) - fw + 7) % 7;
	for (int row = 0; WEEKS_W && row < 6; row++) {   /* (a week that starts on a Sunday is Monday to Saturday's: its Thursday's) */
		char t[16];
		snprintf(t, sizeof t, "%d", iso_week(year, month + 1, row * 7 - start + 1 + (4 - fw + 7) % 7));
		font_draw(font, &buf, sx + (WEEKS_W - 2 - font_width(font, t, -1)) / 2, gy + CELL_H + 2 + row * CELL_H + 13, C_ACTIVE1, t, -1);
	}
	int pm_days = days_in((month + 11) % 12, month ? year : year - 1), n = days_in(month, year);
	for (int cell = 0; cell < 42; cell++) {
		int day = cell - start + 1, other = 0;
		if (day < 1)
			day += pm_days, other = 1;
		else if (day > n)
			day -= n, other = 1;
		int x = CAL_X + cell % 7 * CELL_W, y = gy + CELL_H + 2 + cell / 7 * CELL_H;
		char t[8];
		snprintf(t, sizeof t, "%d", day);
		int cw = font_width(font, t, -1);
		int today = !other && day == tm.tm_mday && month == tm.tm_mon && year == tm.tm_year + 1900;
		if (today) {   /* (as Windows' calendars: today in the selection's blue) */
			fill(pm, x + 2, y + 1, CELL_W - 4, CELL_H - 2, C_SELECT);
			font_draw(font_bold, &buf, x + (CELL_W - cw) / 2, y + 13, C_SELTEXT, t, -1);
		} else
			font_draw(font, &buf, x + (CELL_W - cw) / 2, y + 13, other ? C_GRAYTEXT : C_TEXT, t, -1);
	}

	/* the clock, the time and the date */
	int cx = CAL_X + gw + (LOCAL_W - CAL_X - gw) / 2, cy = CAL_Y + CLOCK_R + 4;
	clockface_draw(&buf, cx, cy, CLOCK_R + 4, tm.tm_hour, tm.tm_min, tm.tm_sec);
	char tt[32], dt[128];
	i18n_clock_seconds(tt, sizeof tt, &tm, settings.clock_24h);
	/* TRANSLATORS: the date under the calendar's clock (strftime: %A the weekday, %x the date) */
	strftime(dt, sizeof dt, _("%A, %x"), &tm);
	BFont *tf = time_font ? time_font : font_bold;
	int w1 = font_width(tf, tt, -1), w2 = font_width(font, dt, -1);
	font_draw(tf, &buf, cx - w1 / 2, cy + CLOCK_R + 26, C_TEXT, tt, -1);
	font_draw(font, &buf, cx - w2 / 2, cy + CLOCK_R + 44, C_TEXT, dt, -1);

	/* the other places' */
	if (nothers) {
		clocks_elsewhere(now, 0, others);
		line(pm, LOCAL_W - 2, 12, LOCAL_W - 2, H - 13, C_SHADOW);
		line(pm, LOCAL_W - 1, 12, LOCAL_W - 1, H - 13, C_HILIGHT);
	}
	for (int i = 0; i < nothers; i++) {
		const OtherClock *o = &others[i];
		int oy = nothers == 1 ? H / 2 : H / 4 + 2 + i * (H / 2 - 4), ox = LOCAL_W + 12 + OTHER_R, tx = ox + OTHER_R + 10;
		int lh = font_height(font) + 2, ty = oy - (*o->day ? 3 : 2) * lh / 2 + font_ascent(font) + 1, room = W - 10 - tx;
		if (o->h >= 0)
			clockface_draw(&buf, ox, oy, OTHER_R, o->h, o->m, o->s);
		font_draw_fit(font_bold, &buf, tx, ty, room, C_TEXT, o->name);
		font_draw_fit(font, &buf, tx, ty + lh, room, C_TEXT, o->time);
		font_draw_fit(font, &buf, tx, ty + 2 * lh, room, C_TEXT, o->day);
	}

	/* Date/Time Properties, as a link */
	int lx, ly, lw, lh;
	link_rect(&lx, &ly, &lw, &lh);
	const char *lt = _("Date/Time Properties...");
	RGB lc = hot == 2 ? (RGB){255, 0, 0} : (RGB){0, 0, 255};
	font_draw(font, &buf, lx + 4, ly + 13, lc, lt, -1);
	line(pm, lx + 4, ly + 15, lx + lw - 4, ly + 15, lc);
	draw_at_end();
	wm_present(&buf, win, wm_px(W), wm_px(H));
}

void calendar_close(void)
{
	if (!win)
		return;
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	XDestroyWindow(dpy, win);
	win = None;
	switcher_uncovered();
}

int calendar_is_open(void)
{
	return win != None;
}

static void this_month(void)
{
	time_t now = clock_now();
	struct tm tm;
	localtime_r(&now, &tm);
	month = tm.tm_mon, year = tm.tm_year + 1900;
}

/* opened over the taskbar, its right edge at x (the clock's; right to left its left edge), its bottom at y (the
   taskbar's top) */
void calendar_toggle(int x, int y)
{
	if (win) {
		calendar_close();
		return;
	}
	menu_close();
	this_month();
	hot = -1;
	nothers = clocks_elsewhere(clock_now(), 1, others), others_w = 0;
	for (int i = 0; i < nothers; i++) {   /* (as wide as what's written beside their faces, any weekday; a long name's cut) */
		int w = imax(font_width(font_bold, others[i].name, -1), font_width(font, others[i].time, -1) + 12);
		for (struct tm d = {.tm_wday = 0}; d.tm_wday < 7; d.tm_wday++) {
			char day[48];
			strftime(day, sizeof day, "%A", &d);
			w = imax(w, font_width(font, day, -1));
		}
		others_w = imax(others_w, 12 + 2 * OTHER_R + 10 + clampi(w, 60, 130) + 12);
	}
	const MonRect *m = taskbar_mon();
	if (wm_px(W) > m->w)   /* (no room for them at this text size: in the tooltip alone) */
		nothers = others_w = 0;
	int wx = wm_rtl ? x : x - wm_px(W), wy = y - wm_px(H);
	wx = wm_rtl && wx + wm_px(W) > m->x + m->w ? m->x + m->w - wm_px(W) : wx;
	wx = wx < m->x ? m->x : wx;
	wy = wy < m->y ? m->y : wy;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask;
	win = XCreateWindow(dpy, root, wx, wy, (unsigned)wm_px(W), (unsigned)wm_px(H), 0, CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWSaveUnder | CWEventMask, &a);
	XMapRaised(dpy, win);
	if (XGrabPointer(dpy, win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	                 GrabModeAsync, None, None, CurrentTime) != GrabSuccess) {
		calendar_close();   /* (the pointer's held elsewhere: without it, nothing would close this) */
		return;
	}
	XGrabKeyboard(dpy, win, False, GrabModeAsync, GrabModeAsync, CurrentTime);
	draw();
}

static void step(int d)
{
	month += d;
	while (month < 0)
		month += 12, year--;
	while (month > 11)
		month -= 12, year++;
	if (year < 1601)   /* (as far as Windows' calendars go, either way) */
		year = 1601, month = 0;
	if (year > 9999)
		year = 9999, month = 11;
	draw();
}

int calendar_handle(XEvent *e)
{
	if (!win)
		return 0;
	switch (e->type) {
	case Expose:
		if (e->xexpose.window != win)
			return 0;
		if (!e->xexpose.count)
			draw();
		return 1;
	case MotionNotify: {
		if (e->xmotion.window != win)
			return 0;
		int x = wm_lx(wm_flip(e->xmotion.x, wm_px(W))), y = wm_lx(e->xmotion.y), h = -1, ax, ay, aw, ah;
		for (int k = 0; k < 2; k++) {
			arrow_rect(k, &ax, &ay, &aw, &ah);
			if (inside(x, y, ax, ay, aw, ah))
				h = k;
		}
		link_rect(&ax, &ay, &aw, &ah);
		if (inside(x, y, ax, ay, aw, ah))
			h = 2;
		if (h != hot) {
			hot = h;
			draw();
		}
		return 1;
	}
	case ButtonPress: {
		if (e->xbutton.window != win)
			return 0;
		int x = wm_lx(wm_flip(e->xbutton.x, wm_px(W))), y = wm_lx(e->xbutton.y), ax, ay, aw, ah;
		if (!inside(x, y, 0, 0, W, H)) {   /* (outside: it closes, and the click goes no further) */
			calendar_close();
			return 1;
		}
		if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {
			step(e->xbutton.button == Button4 ? -1 : 1);
			return 1;
		}
		if (e->xbutton.button != Button1)
			return 1;
		for (int k = 0; k < 2; k++) {
			arrow_rect(k, &ax, &ay, &aw, &ah);
			if (inside(x, y, ax, ay, aw, ah)) {
				step(k ? 1 : -1);
				return 1;
			}
		}
		link_rect(&ax, &ay, &aw, &ah);
		if (inside(x, y, ax, ay, aw, ah)) {
			calendar_close();
			spawn("exec deskpad-control datetime");
			return 1;
		}
		if (y < CAL_Y + 20 && x > CAL_X + 18 && x < CAL_X + 7 * CELL_W - 18) {   /* (the month's name: back to today's) */
			this_month();
			draw();
		}
		return 1;
	}
	case ButtonRelease:
		return e->xbutton.window == win;
	case KeyPress: {
		if (e->xkey.window != win)
			return 0;
		KeySym k = XLookupKeysym(&e->xkey, 0);
		k = wm_arrow(k);   /* (mirrored: the next month's arrow is at the left) */
		if (k == XK_Escape || k == XK_Return || k == XK_KP_Enter)
			calendar_close();
		else if (k == XK_Prior || k == XK_Left)
			step(-1);
		else if (k == XK_Next || k == XK_Right)
			step(1);
		else if (k == XK_Up)
			step(-12);
		else if (k == XK_Down)
			step(12);
		else if (k == XK_Home) {
			this_month();
			draw();
		}
		return 1;
	}
	}
	return 0;
}

/* (time() may be some ms behind, as it's told the time only so often: asked just as a second has begun, it can still say the
   last one, and what's shown would stay so for a whole second more) */
time_t clock_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return ts.tv_sec;
}

int clock_until(time_t when)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	long long ms = (long long)(when - ts.tv_sec) * 1000 - ts.tv_nsec / 1000000;
	return ms < 1 ? 1 : ms > 60000 ? 60000 : (int)ms;
}

/* (while it's open: its clock's hands move every second) */
int calendar_tick(void)
{
	if (!win)
		return -1;
	time_t t = clock_now();
	if (t != drawn)   /* (the loop asks after every event: a redraw only once a second) */
		draw();
	return clock_until(t + 1);
}
