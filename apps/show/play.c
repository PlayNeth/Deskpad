/* The show itself: each slide over the whole screen, coming in as it's told to. */
#include "../../common/i18n.h"
#include "show.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static UiWindow *full;
static Widget *scene;
static Surface now, was;                 /* (the slide as it is; the one before it, while this comes in) */
static int here, ended, blank, typed, hidden_ptr;   /* (blank: 1 black, 2 white; typed: a slide's number) */
static double begun, takes;              /* (coming in since then, for so long; 0: it's in) */
static int how;

static double seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

int playing(void) { return full != NULL; }

static void onward(void *arg);
static void tick(void *arg);
static void keep_awake(void *arg)
{
	(void)arg;
	if (!full)
		return;
	XResetScreenSaver(ui_display());
	ui_timer(30000, keep_awake, NULL);
}

static void ptr_show(int on)
{
	static Cursor none;
	if (!full || hidden_ptr == !on)
		return;
	hidden_ptr = !on;
	if (on) {
		XUndefineCursor(ui_display(), full->xwin);
		return;
	}
	if (!none) {
		static const char bits[1] = {0};
		XColor c = {0};
		Pixmap p = XCreateBitmapFromData(ui_display(), full->xwin, bits, 1, 1);
		none = XCreatePixmapCursor(ui_display(), p, p, &c, &c, 0, 0);
		XFreePixmap(ui_display(), p);
	}
	XDefineCursor(ui_display(), full->xwin, none);
}
static void pointer_off(void *arg) { (void)arg, ptr_show(0); }

static void render(void)   /* (the slide there is, as big as it goes, black beside it) */
{
	int w = full->w, h = full->h;
	surface_ensure(&now, w, h);
	fill(now.pm, 0, 0, w, h, (RGB){0, 0, 0});
	if (ended)
		return;
	double k = fmin(w / deck->w, h / deck->h);
	int W = (int)(deck->w * k + 0.5), H = (int)(deck->h * k + 0.5), x = (w - W) / 2, y = (h - H) / 2;
	draw_clip(&now, x, y, W, H);
	Paper *p = paper_screen(&now, x, y, k);
	slide_draw(p, deck, deck->slide[here], here, 0);
	paper_free(p);
	draw_unclip(&now);
}

static void show(int i, int come)   /* (come: as it's told to; else at once) */
{
	Surface t = was;
	was = now, now = t;
	ui_timer_cancel(tick, NULL), ui_timer_cancel(onward, NULL);
	ended = i >= deck->n, here = i, blank = 0, typed = 0;
	const Slide *s = ended ? NULL : deck->slide[i];
	render();
	how = s && come && was.pm && was.w >= now.w && was.h >= now.h ? s->trans : TRANS_NONE;
	takes = how ? s->secs : 0, begun = seconds();
	if (how)
		ui_timer(10, tick, NULL);
	if (s && s->stay > 0)
		ui_timer((int)((s->stay + takes) * 1000), onward, NULL);
	ui_damage(scene);
}

static void tick(void *arg)
{
	(void)arg;
	if (!full)
		return;
	if (seconds() - begun >= takes)
		takes = 0, how = TRANS_NONE;
	else
		ui_timer(14, tick, NULL);
	ui_damage(scene);
}

static int beside(int from, int by)   /* (the next that isn't hidden) */
{
	int i = from + by;
	while (i >= 0 && i < deck->n && deck->slide[i]->hidden)
		i += by;
	return i;
}

static void go(int by)
{
	if (blank) {
		blank = 0, ui_damage(scene);
		return;
	}
	if (by > 0 && how) {   /* (still coming in: there at once) */
		how = TRANS_NONE, takes = 0, ui_timer_cancel(tick, NULL), ui_damage(scene);
		return;
	}
	if (ended) {
		if (by > 0)
			play_stop();
		else
			show(beside(deck->n, -1) < 0 ? 0 : beside(deck->n, -1), 0);
		return;
	}
	int to = beside(here, by);
	if (to >= 0)
		show(to, by > 0);
}
static void onward(void *arg) { (void)arg; if (full && !blank) how = TRANS_NONE, go(1); }

static void scene_draw(Widget *w, Surface *s)
{
	int W = w->w, H = w->h;
	if (blank) {
		fill(s->pm, 0, 0, W, H, blank == 1 ? (RGB){0, 0, 0} : (RGB){255, 255, 255});
		return;
	}
	double t = how && takes > 0 ? (seconds() - begun) / takes : 1;
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	double e = t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t);   /* (gently off, gently in) */
	int x = (int)(W * e);
	GC g = draw_gc();
	if (t >= 1 || !how)
		dcopy(now.pm, s->pm, g, 0, 0, W, H, 0, 0);
	else if (how == TRANS_FADE) {
		XRenderColor a = {0, 0, 0, (unsigned short)(e * 65535)};
		dcopy(was.pm, s->pm, g, 0, 0, W, H, 0, 0);
		Picture m = XRenderCreateSolidFill(ui_display(), &a);
		dcomposite(PictOpOver, now.pic, m, s->pic, 0, 0, 0, 0, 0, 0, W, H);
		XRenderFreePicture(ui_display(), m);
	} else if (how == TRANS_PUSH)
		dcopy(was.pm, s->pm, g, x, 0, W - x, H, 0, 0), dcopy(now.pm, s->pm, g, 0, 0, x, H, W - x, 0);
	else if (how == TRANS_COVER)
		dcopy(was.pm, s->pm, g, 0, 0, W - x, H, 0, 0), dcopy(now.pm, s->pm, g, 0, 0, x, H, W - x, 0);
	else if (how == TRANS_WIPE)
		dcopy(was.pm, s->pm, g, x, 0, W - x, H, x, 0), dcopy(now.pm, s->pm, g, 0, 0, x, H, 0, 0);
	else {
		dcopy(was.pm, s->pm, g, 0, 0, W, H, 0, 0), dcopy(now.pm, s->pm, g, (W - x) / 2, 0, x, H, (W - x) / 2, 0);
	}
	if (ended) {
		const char *m = _("The end. Click to leave.");
		font_draw(ui_font(0), s, (W - font_width(ui_font(0), m, -1)) / 2, 24, (RGB){200, 200, 200}, m, -1);
	}
}

enum { P_NEXT = 1, P_BACK, P_BLACK, P_WHITE, P_END, P_GO = 100 };
static void chose(UiWindow *u, int id)
{
	(void)u;
	if (!full)
		return;
	switch (id) {
	case P_NEXT: go(1); break;
	case P_BACK: go(-1); break;
	case P_BLACK: case P_WHITE: blank = blank == id - P_BLACK + 1 ? 0 : id - P_BLACK + 1, ui_damage(scene); break;
	case P_END: play_stop(); break;
	default: if (id >= P_GO && id - P_GO < deck->n) show(id - P_GO, 0);
	}
}

static void menu(int x, int y)
{
	static char name[40][64];
	static UiMenuItem to[40];
	int n = 0;
	for (int i = 0; i < deck->n && n < 40; i++) {
		char t[48] = "";
		for (int k = 0; k < deck->slide[i]->n && !*t; k++)
			if (deck->slide[i]->s[k].hold == HOLD_TITLE)
				shape_words(&deck->slide[i]->s[k], t, sizeof t);
		snprintf(name[n], sizeof name[n], "%d  %s", i + 1, t);
		to[n] = (UiMenuItem){.label = name[n], .id = P_GO + i, .radio = 1, .checked = i == here && !ended}, n++;
	}
	const UiMenuItem m[] = {{.label = _("Next"), .id = P_NEXT}, {.label = _("Previous"), .id = P_BACK, .disabled = !here}, {.separator = 1}, {.label = _("Go To"), .sub = to, .nsub = n}, {.label = _("Black Screen\tB"), .id = P_BLACK, .checked = blank == 1}, {.label = _("White Screen\tW"), .id = P_WHITE, .checked = blank == 2},
		{.separator = 1}, {.label = _("End Show\tEsc"), .id = P_END}};
	ui_menu(full, m, 8, x, y, chose);
}

static int scene_event(Widget *w, XEvent *e)
{
	static int lx, ly;
	(void)w;
	if (e->type == MotionNotify) {
		if (abs(e->xmotion.x_root - lx) + abs(e->xmotion.y_root - ly) > 6)
			ptr_show(1), ui_timer_cancel(pointer_off, NULL), ui_timer(2500, pointer_off, NULL);
		lx = e->xmotion.x_root, ly = e->xmotion.y_root;
		return 1;
	}
	if (e->type != ButtonPress)
		return e->type == ButtonRelease;
	switch (e->xbutton.button) {
	case Button1: case Button5: go(1); break;
	case Button4: go(-1); break;
	case Button3: {
		int rx, ry;
		ptr_show(1);
		ui_root_point(full, e->xbutton.x, e->xbutton.y, &rx, &ry);
		menu(rx, ry);
		break;
	}
	case 8: go(-1); break;
	case 9: go(1); break;
	default: break;
	}
	return 1;
}

static int scene_key(UiWindow *u, KeySym k, unsigned st)
{
	(void)u;
	if (st & (ControlMask | Mod1Mask))
		return 0;
	if ((k >= XK_0 && k <= XK_9) || (k >= XK_KP_0 && k <= XK_KP_9)) {   /* (a number, then Enter: to that one) */
		typed = (typed * 10 + (int)(k >= XK_KP_0 ? k - XK_KP_0 : k - XK_0)) % 100000;
		return 1;
	}
	switch (k) {
	case XK_Return: case XK_KP_Enter:
		if (typed) {
			int to = typed - 1;
			show(to >= deck->n ? deck->n - 1 : to, 0);
			return 1;
		}
		go(1);
		break;
	case XK_space: case XK_Right: case XK_KP_Right: case XK_Down: case XK_KP_Down: case XK_Next: case XK_KP_Next: case XK_n: case XK_N: go(1); break;
	case XK_BackSpace: case XK_Left: case XK_KP_Left: case XK_Up: case XK_KP_Up: case XK_Prior: case XK_KP_Prior: case XK_p: case XK_P: go(-1); break;
	case XK_Home: case XK_KP_Home: show(beside(-1, 1) < deck->n ? beside(-1, 1) : 0, 0); break;
	case XK_End: case XK_KP_End: show(beside(deck->n, -1) < 0 ? 0 : beside(deck->n, -1), 0); break;
	case XK_b: case XK_B: case XK_period: blank = blank == 1 ? 0 : 1, ui_damage(scene); break;
	case XK_w: case XK_W: case XK_comma: blank = blank == 2 ? 0 : 2, ui_damage(scene); break;
	case XK_Escape: case XK_F5: case XK_q: play_stop(); break;
	default: return 0;
	}
	typed = 0;
	return 1;
}

static void sized(UiWindow *u)
{
	scene->x = scene->y = 0, scene->w = u->w, scene->h = u->h;
	how = TRANS_NONE, takes = 0;
	render();
}

static void gone(UiWindow *u)
{
	(void)u;
	ui_timer_cancel(tick, NULL), ui_timer_cancel(onward, NULL), ui_timer_cancel(pointer_off, NULL), ui_timer_cancel(keep_awake, NULL);
	full = NULL, scene = NULL;
	surface_free(&now), surface_free(&was);
	memset(&now, 0, sizeof now), memset(&was, 0, sizeof was);
	int back = here >= deck->n ? deck->n - 1 : here;
	if (win)
		slide_go(back);
}

void play_stop(void) { if (full) ui_close(full); }

void play(int from)
{
	int w, h;
	if (full)
		return;
	leave_text();
	ui_screen_size(&w, &h);
	if (!(full = ui_window(_("Slide Show"), w, h, 0)))
		return;
	full->on_resize = sized, full->on_destroy = gone, full->on_key = scene_key;
	ui_window_icon_named(full, "deskpad-show");
	scene = ui_add(full, UI_CUSTOM, 0, 0, w, h, "");
	scene->draw = scene_draw, scene->event = scene_event, scene->keep_ltr = 1;
	/* (full screen from its first moment) */
	Atom one = XInternAtom(ui_display(), "_NET_WM_STATE_FULLSCREEN", False);
	XChangeProperty(ui_display(), full->xwin, XInternAtom(ui_display(), "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)&one, 1);
	ended = blank = typed = 0, how = TRANS_NONE, takes = 0, hidden_ptr = 0, here = 0;
	int first_ = deck->slide[from]->hidden && from == 0 ? beside(-1, 1) : from;
	show(first_ >= deck->n ? 0 : first_, 0);
	ui_show(full);
	ui_timer(1200, pointer_off, NULL), ui_timer(1000, keep_awake, NULL);
}
