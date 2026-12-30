/* The windows that come from the icons by the clock (traypop.h). */
#include "traypop.h"
#include "monitors.h"

#include <X11/keysym.h>

#define GAP 6   /* between it and its icon */

static UiWindow *pop;
static Widget *frame;
static const TrayIcon *from;   /* (NULL: no icon, it's by the pointer) */
static int at_x, at_y;
static void (*gone)(void);

UiWindow *traypop(void) { return pop; }

static void draw_frame(Widget *wd, Surface *s)
{
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_WINDOW);
}

static int key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym != XK_Escape)
		return 0;
	traypop_close();
	return 1;
}

static void closed(UiWindow *uw)
{
	(void)uw;
	pop = NULL;
	gone();
}

UiWindow *traypop_open(const char *title, const char *icon, const TrayIcon *t, void (*when_gone)(void))
{
	Window r, c;
	int wx, wy;
	unsigned mask;
	traypop_close();
	pop = ui_window(title, 10, 10, 1);
	if (!pop)
		return NULL;
	from = t, gone = when_gone;
	XQueryPointer(ui_display(), DefaultRootWindow(ui_display()), &r, &c, &at_x, &at_y, &wx, &wy, &mask);
	at_x = dlx(at_x), at_y = dlx(at_y);
	XSetWindowAttributes a = {.override_redirect = True};
	XChangeWindowAttributes(ui_display(), pop->xwin, CWOverrideRedirect, &a);
	ui_window_icon_named(pop, icon);
	pop->on_destroy = closed;
	pop->on_key = key;
	frame = ui_add(pop, UI_CUSTOM, 0, 0, 0, 0, "");
	frame->draw = draw_frame;
	return pop;
}

void traypop_fit(int w, int h)
{
	int x, y;
	if (from)
		trayicon_place(from, w, h, GAP, &x, &y);   /* (above the icon, as from a taskbar at the bottom) */
	else {
		MonRect m = mon_at(ui_display(), dpx(at_x), dpx(at_y));
		int right = dlx(m.x + m.w) - w, bottom = dlx(m.y + m.h) - h, left = dlx(m.x), top = dlx(m.y);
		x = at_x - w / 2, y = at_y - h / 2;
		x = x > right ? right : x, y = y > bottom ? bottom : y;
		x = x < left ? left : x, y = y < top ? top : y;
	}
	XMoveResizeWindow(ui_display(), pop->xwin, dpx(x), dpx(y), (unsigned)dpx(w), (unsigned)dpx(h));
	pop->w = frame->w = w, pop->h = frame->h = h;
}

void traypop_show(void)
{
	ui_show(pop);
	ui_hold(pop, 1);
}

void traypop_close(void)
{
	if (pop)
		ui_close(pop);   /* (its on_destroy forgets it) */
}

Widget *traypop_custom(void (*draw)(Widget *, Surface *))
{
	Widget *wd = ui_add(pop, UI_CUSTOM, 0, 0, 0, 0, "");
	wd->draw = draw;
	return wd;
}

int traypop_wanted(Time press)
{
	static Time last;
	int again = press - last < 400;
	last = press;
	if (!pop)
		return 1;
	if (!again)
		traypop_close();
	return 0;
}

int traypop_event(XEvent *e, Window icon)
{
	if (!pop || ui_dropped() || e->type != ButtonPress || e->xbutton.window == icon)
		return 0;
	if (e->xbutton.window == pop->xwin && e->xbutton.x >= 0 && e->xbutton.y >= 0 && e->xbutton.x < pop->w && e->xbutton.y < pop->h)
		return 0;
	traypop_close();   /* (a click anywhere else closes it, and does nothing more) */
	return 1;
}
