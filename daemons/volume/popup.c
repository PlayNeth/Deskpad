/* What a click on the speaker shows, all there is to set of the volume: Windows 2000's slider with its Mute box, and beside it,
 * as its Volume Control had, one for each program playing, with the balance of each. Over them the device it all plays on, and
 * under each program its own, both to be changed there. It grows and shrinks as programs start and stop; past four of them,
 * the rest are scrolled to. */
#define _GNU_SOURCE
#include "volume.h"
#include "mime.h"
#include "monitors.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SHOWN 4       /* programs side by side */
#define EDGE 10
#define COMBO_H 21
#define GROOVE 2

/* a column's rows, from its top */
#define Y_NAME 19
#define Y_SLIDER 38
#define Y_PCT 137
#define Y_MUTE 156
#define Y_BAL 182
#define Y_OUT 230

typedef struct {
	int used, app;
	uint32_t index;
	char name[128], icon[128];
	Widget *head, *vol, *pct, *mute, *bal_label, *bal, *out;   /* (out: a program's device) */
} Column;

static UiWindow *pop;
static const TrayIcon *from;     /* (NULL: no speaker by the clock, it's by the pointer) */
static int at_x, at_y;
static Widget *frame, *out, *groove, *scroll;
static Column cols[1 + SHOWN];   /* (the device's own first) */
static UiBar bar;                /* (sideways, in pixels: how far the programs are scrolled) */
static int bar_held;
static Sound last;
static struct { char name[128]; uint32_t index; } outs[MAX_SINKS];   /* (the devices as the lists show them) */

static Window tip;               /* (the whole of a name that's cut short) */
static int tip_col = -1;

static void arrange(void);

/* ---------- which is which ---------- */

static Column *col_of(const Widget *wd)
{
	return &cols[(intptr_t)wd->data];
}

static const Node *node_of(const Column *c)
{
	if (!c->used)
		return NULL;
	const Node *list = c->app ? last.inputs : last.sinks;
	for (int i = 0; i < (c->app ? last.ninputs : last.nsinks); i++)
		if (list[i].index == c->index)
			return &list[i];
	return NULL;
}

/* the launcher that starts a command: the one named as it is ("firefox.desktop"), or whose command it is. What runs others'
 * programs says nothing of which it's running */
static const MimeApp *launcher(const char *prog)
{
	static const char *const runs[] = {"python", "electron", "java", "wine"};
	char id[80];
	for (size_t i = 0; i < sizeof runs / sizeof *runs; i++)
		if (!strncmp(prog, runs[i], strlen(runs[i])))
			return NULL;
	snprintf(id, sizeof id, "%s.desktop", prog);
	const MimeApp *a = mime_app(id), *const *apps;
	int n = a || !*prog ? 0 : mime_apps(&apps);
	for (int i = 0; i < n; i++) {   /* ("/usr/lib/firefox/firefox %u": firefox) */
		const char *e = apps[i]->exec + (*apps[i]->exec == '"');
		size_t len = strcspn(e, e > apps[i]->exec ? "\"" : " \t");
		const char *slash = memrchr(e, '/', len);
		if (slash)
			len -= (size_t)(slash + 1 - e), e = slash + 1;
		if (len == strlen(prog) && !strncmp(e, prog, len))
			return apps[i];
	}
	return a;
}

/* a program's icon: the one it says, its launcher's, one named as it is, or a sound's */
static void find_icon(const Node *n, char *icon, size_t size)
{
	char low[128];
	snprintf(icon, size, "%s", n->icon);
	if (icons_lookup(icon, 16))
		return;
	const MimeApp *a = launcher(n->prog);
	snprintf(icon, size, "%s", a ? a->icon : "");
	if (icons_lookup(icon, 16))
		return;
	snprintf(icon, size, "%s", n->prog);
	if (icons_lookup(icon, 16))
		return;
	size_t k = 0;   /* ("Google Chrome": google-chrome) */
	for (const char *c = n->desc; *c && k < sizeof low - 1; c++)
		low[k++] = *c == ' ' ? '-' : (char)tolower((unsigned char)*c);
	low[k] = 0;
	snprintf(icon, size, "%s", icons_lookup(low, 16) ? low : "audio-x-generic");
}

/* ---------- what's done in it ---------- */

static void slid(Widget *wd)
{
	Column *c = col_of(wd);
	const Node *n = node_of(c);
	ui_damage(c->pct);   /* (the number follows the slider at once) */
	if (!n)
		return;
	sound_set_volume(c->app, c->index, wd->value, n->balance);
	if (!c->app)   /* (not a program's own, which has its own sound playing) */
		volume_ding();
}

static void muted(Widget *wd)
{
	Column *c = col_of(wd);
	if (node_of(c))
		sound_set_mute(c->app, c->index, wd->value);
}

static void balanced(Widget *wd)
{
	Column *c = col_of(wd);
	const Node *n = node_of(c);
	if (n)   /* (the volume as it is: the loudest side keeps it) */
		sound_set_volume(c->app, c->index, n->volume, wd->value);
}

static void out_chosen(Widget *wd)   /* what everything plays on, or a program */
{
	if (wd->value < 0 || wd->value >= MAX_SINKS || !*outs[wd->value].name)
		return;
	if (wd == out)
		sound_set_default(outs[wd->value].name);
	else if (node_of(col_of(wd)))
		sound_move(col_of(wd)->index, outs[wd->value].index);
}

static int key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym != XK_Escape && sym != XK_Return && sym != XK_KP_Enter)
		return 0;
	popup_close();
	return 1;
}

/* ---------- drawing ---------- */

static void draw_frame(Widget *wd, Surface *s)
{
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_WINDOW);
}

static void draw_groove(Widget *wd, Surface *s)   /* (between the device's column and the programs') */
{
	line(s->pm, wd->x, wd->y, wd->x, wd->y + wd->h - 1, C_SHADOW);
	line(s->pm, wd->x + 1, wd->y, wd->x + 1, wd->y + wd->h - 1, C_HILIGHT);
}

static void draw_head(Widget *wd, Surface *s)   /* the icon, and the name under it */
{
	const Column *c = col_of(wd);
	BFont *f = ui_font(!c->app);
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	icons_show(s, c->icon, wd->x + (wd->w - 16) / 2, wd->y, 16);
	int w = font_width(f, c->name, -1), y = wd->y + Y_NAME + font_ascent(f);
	if (w <= wd->w)
		font_draw(f, s, wd->x + (wd->w - w) / 2, y, C_TEXT, c->name, -1);
	else
		font_draw_fit(f, s, wd->x, y, wd->w, C_TEXT, c->name);
}

static void draw_percent(Widget *wd, Surface *s)
{
	const Column *c = col_of(wd);
	const Node *n = node_of(c);
	BFont *f = ui_font(0);
	char t[16];
	/* (between two of the slider's notches, or past its end: what it is) */
	snprintf(t, sizeof t, "%d%%", n && volume_snap(n->volume) == c->vol->value ? n->volume : c->vol->value);
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	font_draw(f, s, wd->x + (wd->w - font_width(f, t, -1)) / 2, wd->y + font_ascent(f), c->vol->disabled ? C_GRAYTEXT : C_TEXT, t, -1);
}

static void draw_scroll(Widget *wd, Surface *s)
{
	ui_hscrollbar(s->pm, wd->x, wd->y, wd->w, bar.first, bar.vis, bar.total);
}

/* ---------- the programs scrolled ---------- */

static void scrolled(void) { arrange(); }

static void scroll_by(int columns)
{
	bar.first += columns * bar.line;
	ui_bar_clamp(&bar);
	arrange();
}

static int scroll_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify) {
		if (bar_held)
			ui_bar_motion(&bar, e->xmotion.x - wd->x);
	} else if (e->type == ButtonRelease) {
		if (bar_held)
			ui_bar_release(&bar);
		bar_held = 0;
	} else if (e->type == ButtonPress) {
		int b = (int)e->xbutton.button;
		if (b == Button1) {
			bar_held = 1;
			ui_bar_press(&bar, e->xbutton.x - wd->x, wd->w);
		} else if (b == Button4 || b == Button5 || b == 6 || b == 7)
			scroll_by(b == Button4 || b == 6 ? -1 : 1);
	}
	return 1;
}

static int head_event(Widget *wd, XEvent *e)   /* (the wheel over the names scrolls them too) */
{
	(void)wd;
	int b = e->type == ButtonPress ? (int)e->xbutton.button : 0;
	if (b == Button4 || b == Button5 || b == 6 || b == 7)
		scroll_by(b == Button4 || b == 6 ? -1 : 1);
	return 1;
}

/* ---------- a name that's cut short, whole ---------- */

static void tip_show(void *arg)
{
	(void)arg;
	if (!pop || tip_col < 0 || tip || ui_dropped())
		return;
	Column *c = &cols[tip_col];
	int x, y;
	ui_root_pos(c->head, &x, &y);
	if (ui_right_to_left())
		x -= c->head->w;
	tip = trayicon_tip_at(c->name, x, y + Y_NAME + font_height(ui_font(0)) + 4);
}

static void tip_hide(void)
{
	ui_timer_cancel(tip_show, NULL);
	if (tip)
		XDestroyWindow(ui_display(), tip);
	tip = None;
	tip_col = -1;
}

static void tip_pointer(int x, int y)   /* the pointer's there, in the pop-up's own terms (-1: nowhere in it) */
{
	int at = -1;
	for (int i = 0; i < 1 + SHOWN; i++) {
		const Column *c = &cols[i];
		if (c->used && x >= c->head->x && x < c->head->x + c->head->w && y >= c->head->y && y < c->head->y + c->head->h &&
		    font_width(ui_font(!c->app), c->name, -1) > c->head->w)
			at = i;
	}
	if (at == tip_col)
		return;
	tip_hide();
	tip_col = at;
	if (at >= 0)
		ui_timer(500, tip_show, NULL);
}

/* ---------- where it all goes ---------- */

static int col_w(void)   /* (as wide as its words need) */
{
	int w = ui_text_w(_("Mute"), 0) + 19 + 8, v = ui_text_w(_("Volume"), 1) + 8, b = ui_text_w(_("Balance:"), 0) + 8;
	w = w > v ? w : v;
	w = w > b ? w : b;
	return w > 96 ? w : 96;
}

static void place(Widget *wd, int x, int y, int w, int h)
{
	wd->x = x, wd->y = y, wd->w = w, wd->h = h;
}

static void column_at(Column *c, int x, int y, int w)
{
	int mw = ui_text_w(_("Mute"), 0) + 19;
	place(c->head, x + 2, y, w - 4, Y_NAME + font_height(ui_font(1)) + 1);
	place(c->vol, x + w / 2 - 12, y + Y_SLIDER, 30, 96);
	place(c->pct, x + 2, y + Y_PCT, w - 4, 15);
	place(c->mute, x + (w - mw) / 2, y + Y_MUTE, mw, 18);
	int bw = ui_text_w(_("Balance:"), 0);
	place(c->bal_label, x + (w - bw) / 2, y + Y_BAL, bw + 2, 16);
	place(c->bal, x + (w - 76) / 2, y + Y_BAL + 16, 76, 26);
	place(c->out, x + 4, y + Y_OUT, w - 8, COMBO_H);
	c->head->hidden = c->vol->hidden = c->pct->hidden = c->mute->hidden = c->bal_label->hidden = c->bal->hidden = !c->used;
	c->out->hidden = !c->used || !c->app || last.nsinks < 2;   /* (one device: nothing to choose) */
}

static int out_w(void)   /* (the devices' list, wide enough for the longest name, but no wider than three programs make it) */
{
	int w = last.nsinks ? 130 : ui_text_w(_("No sound devices were found."), 0) + 28, most = GROOVE + 4 * col_w();
	for (int i = 0; i < last.nsinks; i++) {
		int need = ui_text_w(last.sinks[i].desc, 0) + 28;
		w = need > w ? need : w;
	}
	return w > most ? most : w;
}

static void lay_out(void)
{
	int n = 0, cw = col_w(), many = last.ninputs > SHOWN;
	for (int i = 1; i <= SHOWN; i++)
		n += cols[i].used;
	int inner = cw + (n ? GROOVE + n * cw : 0), w = out_w(), y = EDGE;
	w = inner > w ? inner : w;
	int col_h = n && last.nsinks > 1 ? Y_OUT + COMBO_H : Y_BAL + 42;
	place(out, EDGE, y, w, COMBO_H);
	y += COMBO_H + 10;
	int x = EDGE + (w - inner) / 2, px = x + cw + GROOVE;
	column_at(&cols[0], x, y, cw);
	place(groove, x + cw, y, GROOVE, col_h);
	groove->hidden = !n;
	for (int i = 1; i <= SHOWN; i++)
		column_at(&cols[i], px + (i - 1) * cw, y, cw);
	y += col_h;
	bar.vis = n * cw, bar.total = last.ninputs * cw, bar.line = cw;
	place(scroll, px, y + 8, n * cw, UI_SCROLL_W);
	scroll->hidden = !many;
	if (many)
		y += 8 + UI_SCROLL_W;
	y += EDGE;
	w += 2 * EDGE;
	place(frame, 0, 0, w, y);
	if (from)
		trayicon_place(from, w, y, 6, &x, &px);   /* (above the icon, as from a taskbar at the bottom) */
	else {
		MonRect m = mon_at(ui_display(), dpx(at_x), dpx(at_y));
		int right = dlx(m.x + m.w) - w, bottom = dlx(m.y + m.h) - y, left = dlx(m.x), top = dlx(m.y);
		x = at_x - w / 2, px = at_y - y / 2;
		x = x > right ? right : x, px = px > bottom ? bottom : px;
		x = x < left ? left : x, px = px < top ? top : px;
	}
	XMoveResizeWindow(ui_display(), pop->xwin, dpx(x), dpx(px), (unsigned)dpx(w), (unsigned)dpx(y));
	pop->w = w, pop->h = y;
}

/* the columns' values: what the server says, unless a slider's being dragged right now */
static void values(void)
{
	const char *names[MAX_SINKS];
	const Node *def = sound_default(&last);
	int lists = !ui_dropped();   /* (one that's open stays as it is till something's chosen) */
	if (lists) {
		names[0] = _("No sound devices were found.");
		for (int i = 0; i < MAX_SINKS; i++) {
			snprintf(outs[i].name, sizeof outs[i].name, "%s", i < last.nsinks ? last.sinks[i].name : "");
			if (i < last.nsinks)
				names[i] = last.sinks[i].desc, outs[i].index = last.sinks[i].index;
		}
		ui_set_items(out, names, last.nsinks ? last.nsinks : 1);
		out->value = def ? (int)(def - last.sinks) : last.nsinks ? -1 : 0;
		out->disabled = !last.nsinks;
	}
	for (int i = 0; i < 1 + SHOWN; i++) {
		Column *c = &cols[i];
		const Node *n = node_of(c);
		if (pop->pressed != c->vol)
			c->vol->value = n ? volume_snap(n->volume) : 0;
		c->mute->value = n && n->mute;
		if (pop->pressed != c->bal)
			c->bal->value = n ? (n->balance + (n->balance < 0 ? -5 : 5)) / 10 * 10 : 0;
		c->vol->disabled = c->mute->disabled = !n;
		c->bal->disabled = c->bal_label->disabled = !n || n->channels < 2;
		if (!lists)
			continue;
		ui_set_items(c->out, names, last.nsinks);
		c->out->value = -1;
		for (int k = 0; n && k < last.nsinks; k++)
			if (last.sinks[k].index == n->sink)
				c->out->value = k;
	}
	ui_redraw(pop);
}

static void arrange_later(void *arg)
{
	(void)arg;
	arrange();
}

/* the columns put to what there is: the device, and the programs from the one scrolled to */
static void arrange(void)
{
	ui_timer_cancel(arrange_later, NULL);
	if (!pop)
		return;
	Widget *held = pop->pressed;
	if ((held && held != scroll) || ui_dropped()) {   /* (nothing moves from under the pointer: once it's let go) */
		values();
		ui_timer(100, arrange_later, NULL);
		return;
	}
	const Node *def = sound_default(&last);
	int cw = col_w(), shown = last.ninputs < SHOWN ? last.ninputs : SHOWN;
	bar.vis = shown * cw, bar.total = last.ninputs * cw, bar.line = cw;
	ui_bar_clamp(&bar);
	int first = (bar.first + cw / 2) / cw;
	cols[0].used = 1, cols[0].index = def ? def->index : UINT32_MAX;
	snprintf(cols[0].name, sizeof cols[0].name, "%s", _("Volume"));
	snprintf(cols[0].icon, sizeof cols[0].icon, "audio-speakers");
	for (int i = 0; i < SHOWN; i++) {
		Column *c = &cols[1 + i];
		c->app = 1;
		c->used = i < shown;
		if (!c->used)
			continue;
		const Node *n = &last.inputs[first + i];
		c->index = n->index;
		snprintf(c->name, sizeof c->name, "%s", n->desc);
		find_icon(n, c->icon, sizeof c->icon);
	}
	tip_hide();
	lay_out();
	values();
	if (pop->focus && pop->focus->hidden)   /* (its program's gone) */
		pop->focus = cols[0].vol;
}

/* ---------- there, or not ---------- */

static void gone(UiWindow *uw)
{
	(void)uw;
	tip_hide();
	ui_timer_cancel(arrange_later, NULL);
	if (bar_held)
		ui_bar_release(&bar);
	bar_held = 0;
	pop = NULL;
}

void popup_close(void)
{
	if (!pop)
		return;
	ui_hold(pop, 0);
	ui_close(pop);   /* (its on_destroy forgets it) */
}

void popup_update(const Sound *s)
{
	last = *s;
	arrange();
}

static Widget *custom(void (*draw)(Widget *, Surface *))
{
	Widget *wd = ui_add(pop, UI_CUSTOM, 0, 0, 0, 0, "");
	wd->draw = draw;
	return wd;
}

void popup_open(const TrayIcon *icon, const Sound *s)
{
	if (pop)
		return;
	from = icon, last = *s;
	Window r, c;
	int wx, wy;
	unsigned mask;
	XQueryPointer(ui_display(), DefaultRootWindow(ui_display()), &r, &c, &at_x, &at_y, &wx, &wy, &mask);
	at_x = dlx(at_x), at_y = dlx(at_y);
	pop = ui_window(_("Volume"), 150, 290, 1);
	if (!pop)
		return;
	XSetWindowAttributes a = {.override_redirect = True};
	XChangeWindowAttributes(ui_display(), pop->xwin, CWOverrideRedirect, &a);
	ui_window_icon_named(pop, "audio-volume-high");
	pop->on_destroy = gone;
	pop->on_key = key;
	frame = custom(draw_frame);
	out = ui_add(pop, UI_COMBO, 0, 0, 0, 0, "");
	out->on_change = out_chosen;
	for (int i = 0; i < 1 + SHOWN; i++) {
		Column *c = &cols[i];
		c->head = custom(draw_head);
		c->head->event = head_event;
		c->vol = ui_add(pop, UI_TRACKBAR, 0, 0, 0, 0, "");
		c->vol->view = 1;
		c->vol->min = 0, c->vol->max = 100, c->vol->step = VOLUME_STEP;
		c->vol->on_change = slid;
		c->pct = custom(draw_percent);
		c->mute = ui_add(pop, UI_CHECK, 0, 0, 0, 0, _("Mute"));
		c->mute->on_change = muted;
		c->bal_label = ui_add(pop, UI_LABEL, 0, 0, 0, 0, _("Balance:"));
		c->bal = ui_add(pop, UI_TRACKBAR, 0, 0, 0, 0, "");
		c->bal->min = -100, c->bal->max = 100, c->bal->step = 20;
		c->bal->on_change = balanced;
		c->out = ui_add(pop, UI_COMBO, 0, 0, 0, 0, "");
		c->out->on_change = out_chosen;
		c->head->data = c->vol->data = c->pct->data = c->mute->data = c->bal->data = c->out->data = (void *)(intptr_t)i;
	}
	groove = custom(draw_groove);
	scroll = custom(draw_scroll);
	scroll->event = scroll_event;
	bar = (UiBar){.owner = scroll, .moved = scrolled};
	pop->focus = cols[0].vol;
	arrange();
	ui_show(pop);
	ui_hold(pop, 1);
}

int popup_there(void) { return pop != NULL; }

int popup_event(XEvent *e, Window icon)
{
	if (!pop || ui_dropped())
		return 0;
	if (e->type == MotionNotify && e->xmotion.window == pop->xwin)
		tip_pointer(e->xmotion.state & Button1Mask ? -1 : e->xmotion.x, e->xmotion.y);
	if (e->type != ButtonPress || e->xbutton.window == icon)
		return 0;
	tip_hide();
	if (e->xbutton.window == pop->xwin && e->xbutton.x >= 0 && e->xbutton.y >= 0 && e->xbutton.x < pop->w && e->xbutton.y < pop->h)
		return 0;
	popup_close();   /* (a click anywhere else closes it, and does nothing more) */
	return 1;
}
