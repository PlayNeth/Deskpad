/* The frame around each window: Windows 2000 border and caption (its icon, its buttons), moving and sizing:
 * by the mouse, by Alt+drag from anywhere in it, by the arrow keys (the window menu's Move and Size), and
 * snapping into half of a monitor (or all of it) when dragged to its edge. */
#include "deskpad.h"
#include "effects.h"

#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <stdlib.h>

static struct {
	Client *c;
	int hit;                 /* HIT_TITLE: moving; HIT_N.. bits: sizing; a button: held; 0 (keyboard): no edge yet */
	int px, py;              /* where the pointer went down (root) */
	int x, y, w, h;          /* the client's geometry then */
	int keyboard;            /* moving or sizing by the keys (the window menu's Move, Size) */
	int ox, oy, ow, oh;      /* (keyboard: the geometry to go back to on Esc) */
	int snap, snap_mon;      /* where letting go puts it: SNAP_LEFT, SNAP_RIGHT, 3 maximized (0 nothing) */
	int hx, hy;              /* (its place before the drag, or before it was snapped: what restoring goes back to) */
	Time last_click;         /* double-clicking the caption */
	Client *last_client;
} drag;

#define SNAP_MAX 7
#define SNAP_CORNER 48

static int has_icon(const Client *c)   /* (dialogs have none, as in Windows) */
{
	return !c->dialog && (c->icon || c->theme_icon);
}

static Cursor cursors[16];

void frame_extents(const Client *c, int *l, int *r, int *t, int *b)
{
	if (!c->decorated) {
		*l = *r = *t = *b = 0;
		return;
	}
	*l = *r = *b = BORDER;
	*t = BORDER + TITLE_H + TITLE_GAP;
}

/* caption button rectangles, frame-relative and logical, as the caption is drawn (mirrored, right to left: see
 * frame_hit) (lw: the frame's width, logical); returns how many (close, max,
 * min) */
static int buttons(const Client *c, int lw, int bx[3], enum Hit kind[3])
{
	int x = lw - L_BORDER - 2 - L_BTN_W;
	int n = 0;
	bx[n] = x, kind[n++] = HIT_CLOSE;
	if (!c->dialog) {
		x -= 2 + L_BTN_W;
		bx[n] = x, kind[n++] = HIT_MAX;
		x -= L_BTN_W;
		bx[n] = x, kind[n++] = HIT_MIN;
	}
	return n;
}

static void glyph(Drawable d, enum Hit kind, int x, int y, int maximized, RGB col)
{
	switch (kind) {
	case HIT_CLOSE:   /* 8x7, two pixels thick */
		for (int i = 0; i < 7; i++) {
			fill(d, x + 4 + i, y + 3 + i, 2, 1, col);
			fill(d, x + 10 - i, y + 3 + i, 2, 1, col);
		}
		break;
	case HIT_MIN:
		fill(d, x + 4, y + 9, 6, 2, col);
		break;
	case HIT_MAX:
		if (!maximized) {
			fill(d, x + 3, y + 2, 9, 2, col);   /* thick top */
			fill(d, x + 3, y + 2, 1, 9, col);
			fill(d, x + 11, y + 2, 1, 9, col);
			fill(d, x + 3, y + 10, 9, 1, col);
		} else {   /* restore: two overlapping windows, in as much room */
			fill(d, x + 6, y + 2, 6, 2, col);
			fill(d, x + 11, y + 2, 1, 6, col);
			fill(d, x + 6, y + 2, 1, 3, col);
			fill(d, x + 10, y + 7, 2, 1, col);
			fill(d, x + 3, y + 5, 6, 2, col);
			fill(d, x + 3, y + 5, 1, 6, col);
			fill(d, x + 8, y + 5, 1, 6, col);
			fill(d, x + 3, y + 10, 6, 1, col);
		}
		break;
	default:
		break;
	}
}

void frame_draw(Client *c)
{
	if (!c || !c->decorated)
		return;
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	int fw = c->w + l + r, fh = c->h + t + b;
	/* (drawn in logical pixels, at the text size's scale: lw x lh covers the frame, a little past it maybe) */
	int lw = wm_lg(fw), lh = wm_lg(fh), lt = L_BORDER + L_TITLE_H + L_TITLE_GAP;
	draw_at(0, 0, wm_pct);
	surface_ensure(&c->buf, lw, lt);
	c->buf.mirror = wm_rtl;   /* (right to left: the icon and title at the right, the buttons at the left) */
	Pixmap pm = c->buf.pm;
	int act = c == active;

	/* the top part: border and caption (the sides are plain face color; their bevel is drawn below) */
	fill(pm, 0, 0, lw, lt, C_FACE);
	gradient(&c->buf, L_BORDER, L_BORDER, lw - 2 * L_BORDER, L_TITLE_H, act ? C_ACTIVE1 : C_INACTIVE1,
	         act ? C_ACTIVE2 : C_INACTIVE2, 0);
	int bx[3];
	enum Hit kind[3];
	int n = buttons(c, lw, bx, kind);
	int text_x = L_BORDER + 4;
	if (has_icon(c)) {   /* (its 16x16 icon at the caption's start, as Windows 2000's) */
		icons_draw(&c->buf, c->icon ? c->icon : c->theme_icon, L_BORDER + 2, L_BORDER + (L_TITLE_H - 16) / 2, 16);
		text_x = L_BORDER + 2 + 16 + 3;
	}
	int text_end = bx[n - 1] - 4;
	int baseline = L_BORDER + (L_TITLE_H - font_height(font_title)) / 2 + font_ascent(font_title);
	font_draw_fit(font_title, &c->buf, text_x, baseline, text_end - text_x, act ? C_CAPTEXT : C_INCAPTEXT, c->title);
	for (int i = 0; i < n; i++) {
		int down = c->pressed == (int)kind[i] && c->hover;
		int by = L_BTN_Y;
		fill(pm, bx[i], by, L_BTN_W, L_BTN_H, C_FACE);
		bevel(pm, bx[i], by, L_BTN_W, L_BTN_H, down ? BEVEL_PRESSED : BEVEL_RAISED);
		int disabled = kind[i] == HIT_MAX && c->maxw && c->maxw == c->minw && c->maxh == c->minh;
		if (disabled) {   /* the embossed gray of a disabled control */
			glyph(pm, kind[i], bx[i] + 1, by + 1, c->maximized, C_HILIGHT);
			glyph(pm, kind[i], bx[i], by, c->maximized, C_SHADOW);
		} else {
			glyph(pm, kind[i], bx[i] + down, by + down, c->maximized, C_TEXT);
		}
	}
	/* the whole frame's outer bevel, top part from the pixmap */
	bevel(pm, 0, 0, lw, lh, BEVEL_WINDOW);
	draw_at_end();
	wm_present(&c->buf, c->frame, fw, t);
	/* sides and bottom straight on the frame (only the strips: the client covers the rest) */
	int menus = fx_own_begin(dpy);
	fill(c->frame, 0, t, l, fh - t, C_FACE);
	fill(c->frame, fw - r, t, r, fh - t, C_FACE);
	fill(c->frame, l, fh - b, fw - l - r, b, C_FACE);
	if (wm_pct == 100 && !wm_rtl)
		bevel(c->frame, 0, 0, fw, fh, BEVEL_WINDOW);
	else {   /* (its edges where the frame's are, all the way round: the top part's picture is a little wider than
		    the frame, rounded up, so its own bevel's right side would fall past the edge; each ring as thick as a
		    logical pixel is, light first, dark over it at the corners as a bevel has them. Right to left, mirrored
		    as the caption is: the light side on the right) */
		int k = wm_pct / 100, k2 = wm_px(2) - k;
		const RGB tl[2] = {C_LIGHT, C_HILIGHT}, br[2] = {C_DKSHADOW, C_SHADOW};
		for (int ring = 0; ring < 2; ring++) {
			int o = ring ? k : 0, th = ring ? k2 : k, near = o, far = fw - o - th;
			fill(c->frame, o, o, fw - 2 * o, th, tl[ring]);
			fill(c->frame, wm_rtl ? far : near, o, th, fh - 2 * o, tl[ring]);
			fill(c->frame, o, fh - o - th, fw - 2 * o, th, br[ring]);
			fill(c->frame, wm_rtl ? near : far, o, th, fh - 2 * o, br[ring]);
		}
	}
	if (menus)
		fx_own_end(dpy);
}

int frame_hit(Client *c, int px, int py)
{
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	if (!c->decorated)
		return HIT_CLIENT;
	/* (in logical pixels: the caption's buttons are where frame_draw put them; cx across the caption as it's drawn,
	   mirrored right to left, while the edges stay where they are) */
	int fw = wm_lg(c->w + l + r), fh = wm_lg(c->h + t + b), x = wm_lx(px), y = wm_lx(py);
	int cx = wm_lx(wm_flip(px, c->w + l + r));
	int bx[3];
	enum Hit kind[3];
	int n = buttons(c, fw, bx, kind);
	for (int i = 0; i < n; i++)
		if (cx >= bx[i] && cx < bx[i] + L_BTN_W && y >= L_BTN_Y && y < L_BTN_Y + L_BTN_H)
			return kind[i];
	if (!c->maximized && !(c->maxw && c->maxw == c->minw && c->maxh == c->minh)) {
		int edge = 0;
		if (py < BORDER)
			edge |= HIT_N;
		if (py >= c->h + t + b - BORDER)
			edge |= HIT_S;
		if (px < BORDER)
			edge |= HIT_W;
		if (px >= c->w + l + r - BORDER)
			edge |= HIT_E;
		/* near a corner, the edge resizes both ways */
		if (edge & (HIT_N | HIT_S)) {
			if (x < L_CORNER)
				edge |= HIT_W;
			else if (x >= fw - L_CORNER)
				edge |= HIT_E;
		}
		if (edge & (HIT_W | HIT_E)) {
			if (y < L_CORNER)
				edge |= HIT_N;
			else if (y >= fh - L_CORNER)
				edge |= HIT_S;
		}
		if (edge)
			return edge;
	}
	if (py < t)
		return has_icon(c) && cx >= L_BORDER && cx < L_BORDER + 2 + 16 + 2 && y >= L_BORDER ? HIT_ICON : HIT_TITLE;
	return HIT_CLIENT;
}

static Cursor cursor_for(int hit)
{
	static const struct { int hit; unsigned shape; } map[] = {
	    {HIT_N, XC_top_side}, {HIT_S, XC_bottom_side}, {HIT_W, XC_left_side}, {HIT_E, XC_right_side},
	    {HIT_N | HIT_W, XC_top_left_corner}, {HIT_N | HIT_E, XC_top_right_corner},
	    {HIT_S | HIT_W, XC_bottom_left_corner}, {HIT_S | HIT_E, XC_bottom_right_corner},
	};
	for (unsigned i = 0; i < sizeof map / sizeof *map; i++)
		if (map[i].hit == hit) {
			if (!cursors[i])
				cursors[i] = XCreateFontCursor(dpy, map[i].shape);
			return cursors[i];
		}
	if (!cursors[15])
		cursors[15] = XCreateFontCursor(dpy, XC_left_ptr);
	return cursors[15];
}

void frame_cursors_reset(void)
{
	for (unsigned i = 0; i < sizeof cursors / sizeof *cursors; i++)
		if (cursors[i]) {
			XFreeCursor(dpy, cursors[i]);   /* (a frame still showing it keeps it until it shows another) */
			cursors[i] = None;
		}
}

static void keyboard_end(int keep);

void frame_forget(Client *c)
{
	if (drag.c == c) {
		if (drag.keyboard)
			XUngrabKeyboard(dpy, CurrentTime);
		XUngrabPointer(dpy, CurrentTime);
		snap_outline(0, 0, 0, 0);
		drag.c = NULL;
		drag.keyboard = 0;
	}
	if (drag.last_client == c)
		drag.last_client = NULL;
}

int frame_dragging(void)
{
	return drag.c != NULL;
}

static void begin_drag(Client *c, int hit, int x_root, int y_root, Time t)
{
	drag.c = c;
	drag.hit = hit;
	drag.keyboard = 0;
	drag.snap = 0;
	drag.px = x_root, drag.py = y_root;
	drag.x = c->x, drag.y = c->y, drag.w = c->w, drag.h = c->h;
	drag.hx = c->maximized || c->snapped ? c->sx : c->x, drag.hy = c->maximized || c->snapped ? c->sy : c->y;
	if (hit == HIT_CLOSE || hit == HIT_MAX || hit == HIT_MIN) {
		c->pressed = hit;
		c->hover = 1;
		frame_draw(c);
	}
	if (XGrabPointer(dpy, c->frame, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None,
	                 (hit & 0xf0) ? cursor_for(hit & 0xf0) : None, t) != GrabSuccess) {
		drag.c = NULL;   /* (the app still holds the pointer: nothing to follow) */
		c->pressed = 0;
		c->hover = 0;
		frame_draw(c);
	}
}

/* Alt+drag (the settings'): Alt with the left button and the right one on the frame, the window inside it too
   (a grab on the frame comes before the window's own). Not from a window that says Alt with the mouse is its own
   (_DESKPAD_OWN_ALT: Paint's advanced mode, whose tools have uses for it): its frame alone still answers */
void frame_alt_grab(Client *c)
{
	int take = settings.alt_drag && !client_own_alt(c);
	static const unsigned extra[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
	for (unsigned j = 0; j < 4; j++)
		for (unsigned b = Button1; b <= Button3; b += 2)
			if (take)
				XGrabButton(dpy, b, Mod1Mask | extra[j], c->frame, False,
				            ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
				            None, None);
			else
				XUngrabButton(dpy, b, Mod1Mask | extra[j], c->frame);
}

/* a maximized or snapped window dragged away: its size before, the pointer as far along its caption as it was
   and as far down it; the drag goes on from here */
static void unsnap_under_pointer(Client *c, int x_root, int y_root)
{
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	int along = c->w > 0 ? (x_root - c->x) * 1000 / c->w : 500, down = y_root - (c->y - t);
	if (c->maximized)
		client_toggle_max(c);
	else
		client_snap(c, SNAP_NONE, 0);
	c->x = x_root - c->w * along / 1000;
	c->y = y_root - down + t;
	client_apply(c);
	drag.px = x_root, drag.py = y_root;
	drag.x = c->x, drag.y = c->y, drag.w = c->w, drag.h = c->h;
}

void frame_button_press(Client *c, XButtonEvent *e)
{
	if (drag.c && drag.keyboard) {   /* (moving by the keys: a click ends it, where it is) */
		frame_key_event(NULL);
		return;
	}
	int hit = frame_hit(c, e->x, e->y);
	client_raise(c);
	client_focus(c);
	unsigned mods = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
	if (settings.alt_drag && mods == Mod1Mask && (e->button == Button1 || e->button == Button3) && !c->fullscreen) {
		if (e->button == Button1 && (!c->maximized || settings.snap)) {
			begin_drag(c, HIT_TITLE, e->x_root, e->y_root, e->time);   /* (moved from wherever it was taken) */
			return;
		}
		if (e->button == Button3 && !c->maximized && !(c->maxw && c->maxw == c->minw && c->maxh == c->minh)) {
			int l, r, t, b;   /* (sized from the corner nearest the pointer) */
			frame_extents(c, &l, &r, &t, &b);
			int fx = e->x_root - (c->x - l), fy = e->y_root - (c->y - t);
			int fw = c->w + l + r, fh = c->h + t + b;
			int edge = (fx < fw / 2 ? HIT_W : HIT_E) | (fy < fh / 2 ? HIT_N : HIT_S);
			if (c->snapped)
				c->snapped = SNAP_NONE;   /* (sized by hand: not half the screen any more) */
			begin_drag(c, edge, e->x_root, e->y_root, e->time);
		}
		return;
	}
	if (e->button == Button3 && (hit == HIT_TITLE || hit == HIT_ICON)) {
		winmenu_open(c, e->x_root, e->y_root, 0);   /* (the window menu, as Windows') */
		return;
	}
	if (e->button != Button1)
		return;
	if (hit == HIT_ICON) {
		winmenu_icon(c, e->time);
		return;
	}
	if (hit == HIT_TITLE && drag.last_client == c && e->time - drag.last_click < (Time)input_double_click()) {
		drag.last_client = NULL;
		client_toggle_max(c);
		return;
	}
	if (hit == HIT_TITLE) {
		drag.last_click = e->time;
		drag.last_client = c;
		if (c->maximized && !settings.snap)
			return;   /* like Windows 2000: a maximized window doesn't move (with snapping, as 7: it comes away) */
	}
	if (hit == HIT_CLIENT || hit == HIT_NONE)
		return;
	if ((hit & 0xf0) && c->snapped)
		c->snapped = SNAP_NONE;   /* (sized by hand: not half the screen any more) */
	begin_drag(c, hit, e->x_root, e->y_root, e->time);
}

void frame_moveresize(Client *c, int x_root, int y_root, long direction)
{
	/* the spec's directions: 0-7 the edges clockwise from top-left, 8 move, (9, 10: keyboard), 11 cancel */
	static const int edges[8] = {HIT_N | HIT_W, HIT_N, HIT_N | HIT_E, HIT_E, HIT_S | HIT_E, HIT_S, HIT_S | HIT_W, HIT_W};
	if (direction == 11) {
		if (drag.c == c && drag.keyboard)
			keyboard_end(0);
		else if (drag.c == c) {
			snap_outline(0, 0, 0, 0);
			XUngrabPointer(dpy, CurrentTime);
			drag.c = NULL;
			c->pressed = c->hover = 0;
			client_apply(c);
		}
		return;
	}
	if (drag.c || c->fullscreen || c->maximized)   /* (a maximized window doesn't move or size, as above) */
		return;
	if (direction == 9 || direction == 10) {   /* (by the keys: sizing, moving) */
		client_raise(c);
		client_focus(c);
		frame_keyboard(c, direction == 9);
		return;
	}
	int hit;
	if (direction == 8)
		hit = HIT_TITLE;
	else if (direction >= 0 && direction < 8 && !(c->maxw && c->maxw == c->minw && c->maxh == c->minh))
		hit = edges[direction];
	else
		return;
	client_raise(c);
	client_focus(c);
	begin_drag(c, hit, x_root, y_root, CurrentTime);
	Window r, ch;
	int rx, ry, wx, wy;
	unsigned mask;
	if (drag.c == c && XQueryPointer(dpy, DefaultRootWindow(dpy), &r, &ch, &rx, &ry, &wx, &wy, &mask) &&
	    !(mask & (Button1Mask | Button2Mask | Button3Mask))) {   /* (a click, let go before this came: no drag, or
	                                                                it would follow the pointer until the next one) */
		XUngrabPointer(dpy, CurrentTime);
		drag.c = NULL;
		client_apply(c);
	}
}

/* the pointer off the frame's border: into the window (which, with no pointer of its own, shows the frame's) or
   away. The sizing arrow goes with it, else the window would go on showing it. */
void frame_leave(XCrossingEvent *e)
{
	Client *h = drag.c ? NULL : find_client(e->window);
	if (h && h->frame == e->window && h->cursor) {
		h->cursor = 0;
		XDefineCursor(dpy, h->frame, cursor_for(0));
	}
}

/* a point on some monitor (else the edge beside it is the screen's own: one the pointer stops at) */
static int on_a_monitor(int x, int y)
{
	int mx, my, mw, mh;
	monitor_rect(monitor_at(x, y), &mx, &my, &mw, &mh);
	return x >= mx && x < mx + mw && y >= my && y < my + mh;
}

/* where a window being dragged would snap, by the pointer at an outer edge of a monitor (not one shared with
   the next: the pointer only passes there): the outline shown */
static void snap_track(Client *c, int x, int y)
{
	int fixed = c->dialog || (c->maxw && c->maxw == c->minw && c->maxh == c->minh);
	int m = monitor_at(x, y), mx, my, mw, mh, snap = 0;
	monitor_rect(m, &mx, &my, &mw, &mh);
	if (settings.snap && !drag.keyboard && !fixed) {
		int at_left = x <= mx && !on_a_monitor(mx - 1, y);
		int at_right = x >= mx + mw - 1 && !on_a_monitor(mx + mw, y);
		int at_top = y <= my && !on_a_monitor(x, my - 1);
		if (at_left)
			snap = y <= my + SNAP_CORNER ? SNAP_TL : y >= my + mh - SNAP_CORNER ? SNAP_BL : SNAP_LEFT;
		else if (at_right)
			snap = y <= my + SNAP_CORNER ? SNAP_TR : y >= my + mh - SNAP_CORNER ? SNAP_BR : SNAP_RIGHT;
		else if (at_top)
			snap = x <= mx + SNAP_CORNER ? SNAP_TL : x >= mx + mw - SNAP_CORNER ? SNAP_TR : SNAP_MAX;
	}
	if (snap == drag.snap && m == drag.snap_mon)
		return;
	drag.snap = snap, drag.snap_mon = m;
	int ax, ay, aw, ah;
	monitor_area(m, &ax, &ay, &aw, &ah);
	int hw = aw / 2, rw = aw - hw, hh = ah / 2, bh = ah - hh;
	if (snap == SNAP_LEFT)
		snap_outline(ax, ay, hw, ah);
	else if (snap == SNAP_RIGHT)
		snap_outline(ax + hw, ay, rw, ah);
	else if (snap == SNAP_TL)
		snap_outline(ax, ay, hw, hh);
	else if (snap == SNAP_TR)
		snap_outline(ax + hw, ay, rw, hh);
	else if (snap == SNAP_BL)
		snap_outline(ax, ay + hh, hw, bh);
	else if (snap == SNAP_BR)
		snap_outline(ax + hw, ay + hh, rw, bh);
	else if (snap == SNAP_MAX)
		snap_outline(ax, ay, aw, ah);
	else
		snap_outline(0, 0, 0, 0);
}

void frame_motion(XMotionEvent *e)
{
	Client *c = drag.c;
	if (!c) {   /* not dragging: show the sizing cursor over the border */
		Client *h = find_client(e->window);
		if (h && h->frame == e->window) {
			int hit = frame_hit(h, e->x, e->y);
			int edge = (hit & 0xf0) ? hit & 0xf0 : 0;
			if (edge != h->cursor) {   /* only when it changes, not on every move */
				h->cursor = edge;
				XDefineCursor(dpy, h->frame, cursor_for(edge));
			}
		}
		return;
	}
	int dx = e->x_root - drag.px, dy = e->y_root - drag.py;
	if (drag.hit == HIT_CLOSE || drag.hit == HIT_MAX || drag.hit == HIT_MIN) {
		int hover = frame_hit(c, e->x, e->y) == drag.hit;
		if (hover != c->hover) {
			c->hover = hover;
			frame_draw(c);
		}
		return;
	}
	if (drag.hit == HIT_TITLE) {
		if (c->maximized || c->snapped) {
			if (dx * dx + dy * dy <= 36)
				return;   /* (not yet: a click, a wobble) */
			unsnap_under_pointer(c, e->x_root, e->y_root);   /* (as Windows 7: dragged out, its size back) */
			dx = dy = 0;
		}
		snap_track(c, e->x_root, e->y_root);
		c->x = drag.x + dx;
		c->y = drag.y + dy;
		/* keep a piece of the caption reachable */
		int ax, ay, aw, ah, l, r, t, b;
		workarea(&ax, &ay, &aw, &ah);
		frame_extents(c, &l, &r, &t, &b);
		if (c->y - t < ay)
			c->y = ay + t;
		if (c->y > ay + ah - 8)
			c->y = ay + ah - 8;
		XMoveWindow(dpy, c->frame, c->x - l, c->y - t);
		return;
	}
	if (!drag.hit)
		return;   /* (sizing by the keys, no edge chosen yet) */
	/* sizing: the edges that were grabbed follow the pointer */
	int x = drag.x, y = drag.y, w = drag.w, h = drag.h;
	if (drag.hit & HIT_E)
		w = drag.w + dx;
	if (drag.hit & HIT_S)
		h = drag.h + dy;
	if (drag.hit & HIT_W)
		w = drag.w - dx;
	if (drag.hit & HIT_N)
		h = drag.h - dy;
	client_constrain(c, &w, &h);
	if (drag.hit & HIT_W)
		x = drag.x + drag.w - w;
	if (drag.hit & HIT_N)
		y = drag.y + drag.h - h;
	if (x != c->x || y != c->y || w != c->w || h != c->h) {
		c->x = x, c->y = y, c->w = w, c->h = h;
		client_apply(c);
	}
}

void frame_button_release(XButtonEvent *e)
{
	Client *c = drag.c;
	if (!c)
		return;
	if (e->button > Button3)
		return;   /* (the wheel, turned meanwhile) */
	if (drag.keyboard)
		return;   /* (moving by the keys: a click ends it, as its press comes) */
	XUngrabPointer(dpy, e->time);
	int hit = drag.hit, snap = drag.snap;
	drag.c = NULL;
	if (hit == HIT_TITLE) {
		snap_outline(0, 0, 0, 0);
		if ((snap == SNAP_MAX && !c->maximized) || (snap >= SNAP_LEFT && snap <= SNAP_BR)) {
			if (snap == SNAP_MAX) {
				c->x = e->x_root - c->w / 2, c->y = e->y_root + TITLE_H;   /* (on the monitor it was dropped on) */
				client_toggle_max(c);
			} else
				client_snap(c, snap, drag.snap_mon);
			c->sx = drag.hx, c->sy = drag.hy;   /* (restored: where it was before, not where it was let go) */
		} else
			client_apply(c);   /* (tells the client where it ended up) */
		return;
	}
	if (hit & 0xf0) {
		client_apply(c);
		return;
	}
	if (hit == HIT_CLOSE || hit == HIT_MAX || hit == HIT_MIN) {
		int go = c->hover;
		c->pressed = 0;
		c->hover = 0;
		frame_draw(c);
		if (!go)
			return;
		if (hit == HIT_CLOSE)
			client_close(c);
		else if (hit == HIT_MAX)
			client_toggle_max(c);
		else
			client_iconify(c);
	}
}

/* ---- the window menu's Move and Size: by the arrow keys (Ctrl: a pixel at a time), the mouse too; Enter or a
   click keeps it, Esc puts it back ---- */

static void keyboard_end(int keep)
{
	Client *c = drag.c;
	drag.c = NULL;
	drag.keyboard = 0;
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	if (!c)
		return;
	if (!keep)
		c->x = drag.ox, c->y = drag.oy, c->w = drag.ow, c->h = drag.oh;
	client_apply(c);
}

/* the pointer to (x, y), and the drag going on from there */
static void keyboard_warp(Client *c, int x, int y)
{
	XWarpPointer(dpy, None, root, 0, 0, 0, 0, x, y);
	drag.px = x, drag.py = y;
	drag.x = c->x, drag.y = c->y, drag.w = c->w, drag.h = c->h;
}

/* the edge being sized: the pointer at its middle (two edges: their corner) */
static void keyboard_edge_point(Client *c, int *x, int *y)
{
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	*x = drag.hit & HIT_W ? c->x - l : drag.hit & HIT_E ? c->x + c->w + r - 1 : c->x + c->w / 2;
	*y = drag.hit & HIT_N ? c->y - t : drag.hit & HIT_S ? c->y + c->h + b - 1 : c->y + c->h / 2;
}

void frame_keyboard(Client *c, int size)
{
	if (!c || drag.c || c->maximized || c->fullscreen || c->iconic ||
	    (size && (c->dialog || (c->maxw && c->maxw == c->minw && c->maxh == c->minh))))
		return;
	if (!cursors[14])
		cursors[14] = XCreateFontCursor(dpy, XC_fleur);
	if (XGrabPointer(dpy, c->frame, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	                 GrabModeAsync, None, cursors[14], CurrentTime) != GrabSuccess)
		return;
	if (XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess) {
		XUngrabPointer(dpy, CurrentTime);
		return;
	}
	if (c->snapped)
		c->snapped = SNAP_NONE;   /* (moved or sized by hand: not half the screen any more) */
	drag.c = c;
	drag.keyboard = 1;
	drag.hit = size ? 0 : HIT_TITLE;
	drag.snap = 0;
	drag.ox = c->x, drag.oy = c->y, drag.ow = c->w, drag.oh = c->h;
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	if (size)   /* (the middle of the window, until an arrow chooses an edge) */
		keyboard_warp(c, c->x + c->w / 2, c->y + c->h / 2);
	else        /* (the middle of its caption) */
		keyboard_warp(c, c->x + c->w / 2, c->y - t + BORDER + TITLE_H / 2);
}

int frame_key_event(XEvent *e)
{
	if (!drag.c || !drag.keyboard)
		return 0;
	if (!e) {   /* (a click: kept) */
		keyboard_end(1);
		return 1;
	}
	if (e->type == ButtonPress) {
		keyboard_end(1);
		return 1;
	}
	if (e->type == KeyRelease)
		return 1;
	if (e->type != KeyPress)
		return 0;
	Client *c = drag.c;
	KeySym k = XLookupKeysym(&e->xkey, 0);
	int step = e->xkey.state & ControlMask ? 1 : 8, dx = 0, dy = 0;
	switch (k) {
	case XK_Escape: keyboard_end(0); return 1;
	case XK_Return: case XK_KP_Enter: keyboard_end(1); return 1;
	case XK_Left: case XK_KP_Left: dx = -step; break;
	case XK_Right: case XK_KP_Right: dx = step; break;
	case XK_Up: case XK_KP_Up: dy = -step; break;
	case XK_Down: case XK_KP_Down: dy = step; break;
	default: return 1;   /* (the keys are the move's while it lasts) */
	}
	int l, r, t, b, px, py;
	frame_extents(c, &l, &r, &t, &b);
	if (drag.hit == HIT_TITLE) {
		c->x += dx, c->y += dy;
		XMoveWindow(dpy, c->frame, c->x - l, c->y - t);
		keyboard_warp(c, drag.px + dx, drag.py + dy);
		return 1;
	}
	/* sizing: the first arrow chooses the edge, one across it adds the other (a corner); then they move it */
	int axis_x = dx != 0, edge = dx < 0 ? HIT_W : dx > 0 ? HIT_E : dy < 0 ? HIT_N : HIT_S;
	int have = drag.hit & (axis_x ? HIT_W | HIT_E : HIT_N | HIT_S);
	if (!have) {
		drag.hit |= edge;
		XChangeActivePointerGrab(dpy, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
		                         cursor_for(drag.hit), CurrentTime);
		keyboard_edge_point(c, &px, &py);
		keyboard_warp(c, px, py);
		return 1;
	}
	int x = c->x, y = c->y, w = c->w, h = c->h;
	if (have & HIT_E)
		w += dx;
	if (have & HIT_W)
		w -= dx;
	if (have & HIT_S)
		h += dy;
	if (have & HIT_N)
		h -= dy;
	client_constrain(c, &w, &h);
	if (have & HIT_W)
		x = c->x + c->w - w;
	if (have & HIT_N)
		y = c->y + c->h - h;
	c->x = x, c->y = y, c->w = w, c->h = h;
	client_apply(c);
	keyboard_edge_point(c, &px, &py);
	keyboard_warp(c, px, py);
	return 1;
}
