/* The slide being worked on: drawn, its shapes chosen, moved, sized, turned, made; and where typing goes. */
#include "../../common/i18n.h"
#include "../../common/proof.h"
#include "show.h"

#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int sel[MAX_SEL], nsel, in_text = IN_NONE, at_end;
Pos caret, anchor;

enum { EDGE = 16, UP = 26 };             /* (round the slide; how far off a shape's turning handle is) */
static int sx, sy;
static UiBar vbar, hbar;
static int armed = -1, armed_arrow;
static char armed_geom[40];
static struct { int what, i, handle, moved, x, y, mode, col; double x0, y0, x1, y1; Shape *was; int nwas; double gx[2], gy[2]; int ng, nh; Pos a, b; } drag;
enum { D_NONE, D_MOVE, D_SIZE, D_TURN, D_ADJ, D_BAND, D_TEXT, D_NEW, D_COL, D_VBAR, D_HBAR };

static const RGB desk = {128, 128, 128}, shade = {80, 80, 80}, white = {255, 255, 255}, black = {0, 0, 0}, yellow = {255, 220, 60}, green = {90, 220, 90}, guide_c = {230, 40, 90};

/* ---------- where it is ---------- */

static int wide(void) { return view->w - (zoom ? UI_SCROLL_W : 0); }
static int tall(void) { return view->h - (zoom ? UI_SCROLL_W : 0); }

double stage_scale(void)
{
	if (zoom)
		return zoom / 75.0;
	double a = (view->w - 2 * EDGE) / deck->w, b = (view->h - 2 * EDGE) / deck->h, k = a < b ? a : b;
	return k < 0.05 ? 0.05 : k;
}

static int slide_x(void)
{
	int w = (int)(deck->w * stage_scale()), x = (wide() - w) / 2;
	return view->x + (x < EDGE ? EDGE : x) - (zoom ? sx : 0);
}
static int slide_y(void)
{
	int h = (int)(deck->h * stage_scale()), y = (tall() - h) / 2;
	return view->y + (y < EDGE ? EDGE : y) - (zoom ? sy : 0);
}
static int X(double x) { return slide_x() + (int)floor(x * stage_scale() + 0.5); }
static int Y(double y) { return slide_y() + (int)floor(y * stage_scale() + 0.5); }

static void down(void) { sy = vbar.first; }
static void across(void) { sx = hbar.first; }
static void bars(void)
{
	double k = stage_scale();
	int tw = (int)(deck->w * k) + 2 * EDGE, th = (int)(deck->h * k) + 2 * EDGE;
	hbar.first = sx, hbar.vis = wide(), hbar.total = tw > wide() ? tw : wide(), hbar.line = 40, hbar.owner = view, hbar.moved = across;
	vbar.first = sy, vbar.vis = tall(), vbar.total = th > tall() ? th : tall(), vbar.line = 40, vbar.owner = view, vbar.moved = down;
	ui_bar_clamp(&vbar), ui_bar_clamp(&hbar);
	sx = hbar.first, sy = vbar.first;
}

void stage_reset(void) { sx = sy = 0; }

static void turned(const Shape *s, double fx, double fy, double *x, double *y)   /* (a point of it, by parts of its width and height, on the slide) */
{
	double a = s->turn * M_PI / 180, dx = (fx - 0.5) * s->w, dy = (fy - 0.5) * s->h;
	*x = s->x + s->w / 2 + dx * cos(a) - dy * sin(a), *y = s->y + s->h / 2 + dx * sin(a) + dy * cos(a);
}

static void local(const Shape *s, double x, double y, double *u, double *v)   /* (and back: from its corner) */
{
	double a = -s->turn * M_PI / 180, dx = x - s->x - s->w / 2, dy = y - s->y - s->h / 2;
	*u = s->w / 2 + dx * cos(a) - dy * sin(a), *v = s->h / 2 + dx * sin(a) + dy * cos(a);
}

static void bounds(const Shape *s, double q[4])   /* (left, top, right, bottom, as it's turned) */
{
	q[0] = q[1] = 1e9, q[2] = q[3] = -1e9;
	for (int i = 0; i < 4; i++) {
		double x, y;
		turned(s, i & 1, i >> 1, &x, &y);
		q[0] = fmin(q[0], x), q[1] = fmin(q[1], y), q[2] = fmax(q[2], x), q[3] = fmax(q[3], y);
	}
}

void picked_box(double *x, double *y, double *w, double *h)
{
	double a[4] = {1e9, 1e9, -1e9, -1e9};
	for (int i = 0; i < nsel; i++) {
		double q[4];
		bounds(shape_at(sel[i]), q);
		a[0] = fmin(a[0], q[0]), a[1] = fmin(a[1], q[1]), a[2] = fmax(a[2], q[2]), a[3] = fmax(a[3], q[3]);
	}
	*x = a[0], *y = a[1], *w = a[2] - a[0], *h = a[3] - a[1];
}

/* ---------- what's chosen ---------- */

int is_picked(int i)
{
	for (int k = 0; k < nsel; k++)
		if (sel[k] == i)
			return 1;
	return 0;
}

void picked_only(int i) { nsel = 0; if (i >= 0) sel[nsel++] = i; }

static void pick_turn(int i)
{
	for (int k = 0; k < nsel; k++)
		if (sel[k] == i) {
			memmove(&sel[k], &sel[k + 1], (size_t)(--nsel - k) * sizeof *sel);
			return;
		}
	if (nsel < MAX_SEL)
		sel[nsel++] = i;
}

int caret_shown_at(int *cx, int *cy, int *ch)   /* (in the window, for a shape that isn't turned; 0: it's in the notes) */
{
	double x, y, h, a, k = stage_scale();
	TextLay t = {0};
	if (in_text < 0 || !words_place(caret, at_end, &x, &y, &h, &a))
		return 0;
	words_lay(&t);
	const Shape *s = shape_at(in_text);
	*cx = X(s->x + t.x + x * t.k), *cy = Y(s->y + t.y + y * t.k), *ch = (int)(h * t.k * k) + 1;
	free(t.l);
	return 1;
}

static void link_tip(const char *to);
static void drag_end(void);
static int drag_opened(void);

int stage_dragging(void) { return drag.what != D_NONE; }

/* what's being dragged stays where it is: its place in the slide, or the slide itself, is about to be another */
void stage_let_go(void)
{
	link_tip("");
	if (drag_opened())
		deck_end(deck);
	drag_end();
}

void leave_text(void)
{
	stage_let_go();
	int i = in_text;
	in_text = IN_NONE, caret = anchor = (Pos){0, 0}, at_end = 0, pen_set(0xffff);
	if (i < 0 || i >= slide()->n)
		return;
	const Shape *s = shape_at(i);
	if (s->kind == SH_SHAPE && !s->hold && !s->fill.kind && s->line == AUTO_COLOR && !s->link && shape_blank(s)) {   /* (a text box nothing was typed in; one with a link is a place to click on) */
		deck_begin(deck, _("Text Box"));
		slide_cut(own(), i);
		deck_end(deck);
		nsel = 0;
	}
}

void enter_text(int i, int all)
{
	const Shape *s = shape_at(i);
	if (s->kind != SH_SHAPE && s->kind != SH_TABLE)
		return;
	if (in_text != i) {
		int had = slide()->n, was = in_text;
		leave_text();
		if (slide()->n < had && was < i)   /* (an empty text box went, from under it) */
			i--;
		s = shape_at(i);
	}
	if (!s->text.n) {
		const Design *g = &deck->design[slide()->design];
		Shape *o = &own()->s[i];
		Para *p = text_push(&o->text);
		Set st = {.line = 240, .align = A_CENTER, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
		p->look = plain_look(deck, g, 36), p->set = doc_set(deck->pool, &st);
		s = o;
	}
	in_text = i, picked_only(i), at_end = 0, pen_set(0xffff);
	const Text *t = &s->text;
	anchor = (Pos){0, 0}, caret = (Pos){t->n - 1, t->p[t->n - 1].n};
	if (s->table)
		caret = anchor;
	if (!all)
		anchor = caret;
	win->focus = view;
	refresh();
}

/* ---------- drawn ---------- */

static void dot(Surface *s, int x, int y, RGB c, int round_)
{
	if (round_)
		fill(s->pm, x - 2, y - 4, 5, 9, black), fill(s->pm, x - 4, y - 2, 9, 5, black), fill(s->pm, x - 3, y - 3, 7, 7, black), fill(s->pm, x - 2, y - 3, 5, 7, c), fill(s->pm, x - 3, y - 2, 7, 5, c);
	else
		fill(s->pm, x - 3, y - 3, 7, 7, black), fill(s->pm, x - 2, y - 2, 5, 5, c);
}

static int is_line(const Shape *s) { return s->kind == SH_LINE && !s->npath; }

static void frame(Surface *s, const Shape *o, int typing)
{
	Paper *p = paper_screen(s, slide_x(), slide_y(), stage_scale());
	double q[8], k = stage_scale();
	for (int i = 0; i < 4; i++)
		turned(o, i == 1 || i == 2, i > 1, &q[2 * i], &q[2 * i + 1]);
	for (int i = 0; i < 4; i++) {
		const double *a = &q[2 * i], *b = &q[2 * ((i + 1) % 4)];
		if (typing)
			paper_line(p, a[0], a[1], b[0], b[1], 1 / k, LINE_DASHED, (RGB){60, 60, 60});
		else
			paper_line(p, a[0], a[1], b[0], b[1], 1 / k, LINE_SOLID, (RGB){110, 110, 110});
	}
	paper_free(p);
}

static int handle_xy(const Shape *s, int i, int *x, int *y)   /* (0 to 8 round it, 4 the one that turns it; a line's: 0 and 8, its ends) */
{
	double u, v;
	if (is_line(s)) {
		if (i != 0 && i != 8)
			return 0;
		turned(s, (i == 8) != s->flipx, (i == 8) != s->flipy, &u, &v);
	} else if (i == 4) {
		if (s->kind == SH_TABLE || s->kind == SH_CHART)
			return 0;
		double a = s->turn * M_PI / 180;
		turned(s, 0.5, 0, &u, &v);
		*x = X(u) + (int)(sin(a) * UP), *y = Y(v) - (int)(cos(a) * UP);
		return 1;
	} else
		turned(s, i % 3 / 2.0, i / 3 / 2.0, &u, &v);
	*x = X(u), *y = Y(v);
	return 1;
}

static int adj_xy(const Shape *s, int i, int *x, int *y)
{
	double u, v, p, q;
	if (!geom_handle(s, i, &u, &v))
		return 0;
	turned(s, s->w > 0 ? u / s->w : 0, s->h > 0 ? v / s->h : 0, &p, &q);
	*x = X(p), *y = Y(q);
	return 1;
}

static void waves(Surface *s, const Shape *o, int i)   /* (the words that aren't right) */
{
	static TextLay t;
	double k = stage_scale();
	int nw = 0, of = -1;
	if (!proof_kinds() || o->turn != 0 || !o->text.n)
		return;
	text_lay(deck, o, deck->at, &t);
	for (int c = 0; c < t.n; c++) {
		const Para *p = &o->text.p[t.l[c].p];
		static ProofSpan w[PROOF_MAX];
		if (!p->n || !p->laid)
			continue;
		const Laid *l = p->laid;
		const Line *q = &l->line[t.l[c].line];
		if (of != t.l[c].p)
			of = t.l[c].p, nw = proof_spans(p->t, p->n, proof_kinds(), w, PROOF_MAX);
		for (int j = 0; j < nw; j++) {
			int f = w[j].at > q->from ? w[j].at : q->from, e = w[j].at + w[j].len < q->to ? w[j].at + w[j].len : q->to;
			if (f >= e || (i == in_text && t.l[c].p == caret.p && caret.at == w[j].at + w[j].len && !marked()))
				continue;
			float xa = line_x(deck->pool, p, l, t.l[c].line, f), xb = line_x(deck->pool, p, l, t.l[c].line, e);
			double ox = o->x + t.x, oy = o->y + t.y;
			proof_wave(s->pm, slide_x() + (int)((ox + (t.l[c].x + fminf(xa, xb)) * t.k) * k), slide_x() + (int)((ox + (t.l[c].x + fmaxf(xa, xb)) * t.k) * k), slide_y() + (int)((oy + (t.l[c].y + q->asc) * t.k) * k) + 2, proof_colour(w[j].kind, 0));
		}
	}
}

void stage_draw(Widget *w, Surface *s)
{
	static TextLay t;
	bars();
	double k = stage_scale();
	int x = slide_x(), y = slide_y(), W = (int)(deck->w * k), H = (int)(deck->h * k);
	const Slide *o = slide();
	draw_clip(s, w->x, w->y, wide(), tall());
	fill(s->pm, w->x, w->y, wide(), tall(), desk);
	fill(s->pm, x + 3, y + H, W, 3, shade), fill(s->pm, x + W, y + 3, 3, H, shade), fill(s->pm, x - 1, y - 1, W + 2, H + 2, black);
	Paper *p = paper_screen(s, x, y, k);
	draw_clip(s, x, y, W, H);
	slide_draw(p, deck, o, deck->at, DRAW_EDIT);
	draw_unclip(s);
	for (int i = 0; i < o->n; i++)
		waves(s, &o->s[i], i);
	if (in_text >= 0) {
		const Shape *e = shape_at(in_text);
		words_lay(&t);
		paper_push(p, e->x, e->y, 1, e->turn, e->w, e->h), paper_push(p, t.x, t.y, t.k, 0, 0, 0);
		words_over(p, &t, &e->text, ui_caret_shown(view));
		int cx, cy, ch;
		if (!marked()) {
			if (e->turn || !caret_shown_at(&cx, &cy, &ch))   /* (aslant: all of it) */
				ui_caret_is(view, w->x, w->y, w->w, w->h);
			else
				ui_caret_is(view, cx - 4, cy - ch / 2, 12, 2 * ch);
		}
		paper_pop(p), paper_pop(p);
	}
	paper_free(p);
	for (int i = 0; i < nsel; i++) {
		const Shape *e = shape_at(sel[i]);
		int hx, hy;
		if (!is_line(e))
			frame(s, e, sel[i] == in_text);
		if (drag.what == D_MOVE && drag.moved)
			continue;
		if (nsel == 1 && handle_xy(e, 4, &hx, &hy) && !is_line(e)) {
			int tx, ty;
			handle_xy(e, 1, &tx, &ty);
			line(s->pm, tx, ty, hx, hy, (RGB){110, 110, 110}), dot(s, hx, hy, green, 1);
		}
		for (int j = 0; j < 9; j++)
			if (j != 4 && handle_xy(e, j, &hx, &hy))
				dot(s, hx, hy, white, 0);
		for (int j = 0; j < 2 && nsel == 1; j++)
			if (adj_xy(e, j, &hx, &hy))
				dot(s, hx, hy, yellow, 1);
	}
	for (int i = 0; i < drag.ng; i++)
		fill(s->pm, X(drag.gx[i]), y, 1, H, guide_c);
	for (int i = 0; i < drag.nh; i++)
		fill(s->pm, x, Y(drag.gy[i]), W, 1, guide_c);
	if ((drag.what == D_BAND || drag.what == D_NEW) && drag.moved) {
		int a = X(fmin(drag.x0, drag.x1)), b = Y(fmin(drag.y0, drag.y1)), c = X(fmax(drag.x0, drag.x1)), e = Y(fmax(drag.y0, drag.y1));
		if (drag.what == D_NEW && armed == SH_LINE)
			line(s->pm, X(drag.x0), Y(drag.y0), X(drag.x1), Y(drag.y1), black);
		else {
			for (int i = a; i < c; i += 4)
				fill(s->pm, i, b, 2, 1, black), fill(s->pm, i, e, 2, 1, black), fill(s->pm, i + 2, b, 2, 1, white), fill(s->pm, i + 2, e, 2, 1, white);
			for (int i = b; i < e; i += 4)
				fill(s->pm, a, i, 1, 2, black), fill(s->pm, c, i, 1, 2, black), fill(s->pm, a, i + 2, 1, 2, white), fill(s->pm, c, i + 2, 1, 2, white);
		}
	}
	draw_unclip(s);
	if (zoom) {
		ui_scrollbar(s->pm, w->x + wide(), w->y, tall(), vbar.first, vbar.vis, vbar.total);
		ui_hscrollbar(s->pm, w->x, w->y + tall(), wide(), hbar.first, hbar.vis, hbar.total);
		fill(s->pm, w->x + wide(), w->y + tall(), UI_SCROLL_W, UI_SCROLL_W, C_FACE);
	}
}

/* ---------- made ---------- */

void stage_arm(int kind, const char *geom, int arrow)
{
	armed = kind, armed_arrow = arrow;
	memset(armed_geom, 0, sizeof armed_geom);
	strncpy(armed_geom, geom ? geom : "rect", sizeof armed_geom - 1);
	if (kind >= 0)
		leave_text(), nsel = 0;
	refresh();
}
int stage_armed(void) { return armed; }
const char *stage_geom(void) { return armed_geom; }

void thing_new(int kind, const char *geom, int arrow, double x, double y, double w, double h)
{
	const Design *g = &deck->design[slide()->design];
	int text_box = kind == SH_SHAPE && !strcmp(geom, "text");
	deck_begin(deck, text_box ? _("Text Box") : _("Shape"));
	Shape s = shape_new(kind, x, y, w, h);
	Set st = {.line = 240, .align = text_box ? A_START : A_CENTER, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	if (kind == SH_LINE) {
		s.line = g->color[C_DARK1], s.line_w = 1.5f, s.tip1 = arrow ? TIP_ARROW : 0;
		s.flipx = w < 0, s.flipy = h < 0, s.x = w < 0 ? x + w : x, s.y = h < 0 ? y + h : y, s.w = fabs(w), s.h = fabs(h);
		memset(s.geom, 0, sizeof s.geom), strncpy(s.geom, geom, sizeof s.geom - 1);
	} else {
		if (!text_box) {
			memset(s.geom, 0, sizeof s.geom), strncpy(s.geom, geom, sizeof s.geom - 1);
			s.fill = geom_open(geom) ? (Paint){0} : paint_solid(g->color[C_ACCENT1]), s.line = g->color[C_DARK2] == g->color[C_ACCENT1] ? g->color[C_DARK1] : g->color[C_DARK2], s.line_w = 1, s.valign = 1;
		} else
			s.fit = FIT_GROW;
		Para *p = text_push(&s.text);
		uint32_t c = s.fill.c;
		const uint16_t plain = plain_look(deck, g, 36);   /* (first: it may make one, and move them all) */
		Look l = deck->pool->look[plain];
		if (s.fill.kind)   /* (light on dark, dark on light) */
			l.color = (c >> 16 & 255) * 3 + (c >> 8 & 255) * 6 + (c & 255) < 1400 ? 0xffffff : 0x202020;
		p->look = doc_look(deck->pool, &l), p->set = doc_set(deck->pool, &st);
	}
	Slide *o = own();
	slide_add(o, s);
	if (text_box)
		shape_settle(deck, &o->s[o->n - 1]);
	deck_end(deck);
	picked_only(slide()->n - 1);
	if (text_box)
		enter_text(slide()->n - 1, 0);
	refresh();
}

/* ---------- pointed at ---------- */

static void cursor(int which)
{
	static Cursor c[12];
	static int now = -1;
	static const unsigned shape[] = {XC_left_ptr, XC_xterm, XC_sb_h_double_arrow, XC_sb_v_double_arrow, XC_bottom_right_corner, XC_bottom_left_corner, XC_fleur, XC_crosshair, XC_exchange, XC_hand2};
	if (which == now)
		return;
	now = which;
	if (!c[which])
		c[which] = XCreateFontCursor(ui_display(), shape[which]);
	XDefineCursor(ui_display(), win->xwin, c[which]);
}

static double inside_line(const double *q, int n, double x, double y, int closed)   /* (how far a point is from a line) */
{
	double near = 1e18;
	for (int i = 0; i + 1 < n + closed; i++) {
		const double *a = &q[2 * i], *b = &q[2 * ((i + 1) % n)];
		double dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy, t = l > 0 ? ((x - a[0]) * dx + (y - a[1]) * dy) / l : 0;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		near = fmin(near, hypot(x - a[0] - t * dx, y - a[1] - t * dy));
	}
	return near;
}

enum { ON_NONE, ON_EDGE, ON_BODY, ON_TEXT };
static int on_shape(const Shape *s, double x, double y)
{
	double u, v, k = stage_scale(), slack = 5 / k;
	local(s, x, y, &u, &v);
	if (u < -slack || v < -slack || u > s->w + slack || v > s->h + slack)
		return ON_NONE;
	if (s->kind == SH_TABLE)
		return u < slack || v < slack || u > s->w - slack || v > s->h - slack ? ON_EDGE : ON_TEXT;
	if (s->kind == SH_PIC || s->kind == SH_CHART)
		return ON_BODY;
	int solid = s->fill.kind != PAINT_NONE && !geom_open(s->geom), typed = s->text.n && (s->hold || !shape_blank(s));
	if (!solid && s->kind == SH_SHAPE && !strcmp(s->geom, "rect") && s->line == AUTO_COLOR)   /* (a text box: its edges move it, the rest is typed in) */
		return u < slack || v < slack || u > s->w - slack || v > s->h - slack ? ON_EDGE : ON_TEXT;
	Path g = {0};
	int at = ON_NONE;
	geom_path(s, &g);
	double near = 1e18;
	int in = 0;
	for (int i = 0; i < g.nsub; i++) {
		int f = g.sub[i].from, n = (i + 1 < g.nsub ? g.sub[i + 1].from : g.n) - f;
		near = fmin(near, inside_line(g.xy + 2 * f, n, u, v, g.sub[i].closed != 0));
		if (g.sub[i].closed)
			for (int j = 0; j < n; j++) {
				const double *a = &g.xy[2 * (f + j)], *b = &g.xy[2 * (f + (j + 1) % n)];
				if ((a[1] <= v) != (b[1] <= v) && u < a[0] + (v - a[1]) / (b[1] - a[1]) * (b[0] - a[0]))
					in ^= 1;
			}
	}
	free(g.xy);
	if (solid && in)
		at = ON_BODY;
	else if (near < slack)
		at = ON_EDGE;
	if (typed && at != ON_EDGE) {   /* (on its words themselves) */
		static TextLay t;
		text_lay(deck, s, deck->at, &t);
		for (int i = 0; i < t.n; i++) {
			const Laid *l = s->text.p[t.l[i].p].laid;
			const Line *q = &l->line[t.l[i].line];
			double a = (u - t.x) / t.k - t.l[i].x, b = (v - t.y) / t.k - t.l[i].y;
			if (b >= 0 && b < q->h && q->npiece) {
				const Piece *f = &l->piece[q->piece], *e = &l->piece[q->piece + q->npiece - 1];
				if (a >= f->x - 3 && a <= e->x + e->w + 3)
					return ON_TEXT;
			}
		}
	}
	return at;
}

static int under(double x, double y, int *how)
{
	for (int i = slide()->n - 1; i >= 0; i--)
		if ((*how = on_shape(shape_at(i), x, y)))
			return i;
	return -1;
}

static int handle_at(int x, int y, int *i)   /* (a handle of a chosen one: 0 to 8; 10, 11 the yellow ones; -1) */
{
	int hx, hy;
	for (int k = nsel - 1; k >= 0; k--) {
		const Shape *s = shape_at(sel[k]);
		*i = sel[k];
		for (int j = 0; j < 2 && nsel == 1; j++)
			if (adj_xy(s, j, &hx, &hy) && abs(x - hx) < 6 && abs(y - hy) < 6)
				return 10 + j;
		for (int j = 0; j < 9; j++)
			if ((j != 4 || nsel == 1) && handle_xy(s, j, &hx, &hy) && abs(x - hx) < 6 && abs(y - hy) < 6)
				return j;
	}
	return -1;
}

static int column_at(double x, double y, int *i)   /* (a table's line between two columns) */
{
	for (int k = slide()->n - 1; k >= 0; k--) {
		const Shape *s = shape_at(k);
		if (!s->table || y < s->y || y > s->y + s->h)
			continue;
		double at = s->x;
		for (int c = 0; c < s->table->cols - 1; c++) {
			at += s->table->width[c] / 20.0;
			if (fabs(x - at) * stage_scale() < 3.5) {
				*i = k;
				return c;
			}
		}
	}
	return -1;
}

static void text_point(int i, double x, double y, double *u, double *v)
{
	static TextLay t;
	local(shape_at(i), x, y, u, v);
	words_lay(&t);
	*u = (*u - t.x) / t.k, *v = (*v - t.y) / t.k;
}

/* ---------- links ---------- */

static int leads(const char *to, int page) { return *to && (*to != '#' || link_goes(deck, to, page) >= 0); }

/* the link of a shape's letter there, "" when none: only on the letter itself, not in what's empty beside the line; one that
   goes nowhere is none. */
static const char *text_link_at(const Shape *s, int page, double x, double y)
{
	static TextLay t;
	double u, v;
	if (!s->text.n)
		return "";
	local(s, x, y, &u, &v), text_lay(deck, s, page, &t);
	for (int i = 0; i < t.n; i++) {
		const Laid *l = s->text.p[t.l[i].p].laid;
		const Line *q = &l->line[t.l[i].line];
		double a = (u - t.x) / t.k - t.l[i].x, b = (v - t.y) / t.k - t.l[i].y;
		for (int k = 0; b >= 0 && b < q->h && k < q->npiece; k++) {
			const Piece *f = &l->piece[q->piece + k];
			const char *to = deck->pool->look[f->look].link ? deck->pool->word[deck->pool->look[f->look].link] : "";
			if (a >= f->x && a < f->x + f->w && leads(to, page))
				return to;
		}
	}
	return "";
}

/* its text's, or else the shape's own */
static const char *link_at(const Shape *s, int page, double x, double y)
{
	const char *to = text_link_at(s, page, x, y), *own = s->link ? deck->pool->word[s->link] : "";
	return !*to && leads(own, page) && on_shape(s, x, y) != ON_NONE ? own : to;
}

/* the topmost of so many shapes with one there; *over: 1 when what's there is under something */
static const char *link_among(const Shape *s, int n, int page, double x, double y, int *over)
{
	for (int i = n - 1; i >= 0 && !*over; i--) {
		const char *to = link_at(&s[i], page, x, y);
		if (*to)
			return to;
		*over = (s[i].kind == SH_PIC || s[i].kind == SH_CHART || (s[i].fill.kind != PAINT_NONE && !geom_open(s[i].geom))) && on_shape(&s[i], x, y) != ON_NONE;
	}
	return "";
}

const char *link_shown(int i, double x, double y)
{
	const Slide *s = deck->slide[i];
	const Design *g = s->design < deck->ndesign && !s->plain ? &deck->design[s->design] : NULL;
	int over = 0;
	const char *to = link_among(s->s, s->n, i, x, y, &over);
	return *to || !g ? to : link_among(g->s, g->n, i, x, y, &over);
}

void link_says(const char *to, char *out, size_t n)
{
	static const char *const says[JUMPS] = {N_("Next slide"), N_("Previous slide"), N_("First slide"), N_("Last slide"), N_("The show's end")};
	char t[200];
	int i = *to == '#' ? link_goes(deck, to, deck->at) : -1;
	for (int k = 0; k < JUMPS; k++)
		if (!strcmp(to, jumps[k].to)) {
			snprintf(out, n, "%s", _(says[k]));
			return;
		}
	if (i >= 0 && i < deck->n)
		snprintf(out, n, "%d  %s", i + 1, slide_title(deck->slide[i], t, sizeof t));
	else
		snprintf(out, n, "%s", to);
}

void link_follow(const char *to)
{
	if (*to == '#')
		slide_go(link_goes(deck, to, deck->at));   /* (the show's end isn't one) */
	else
		follow_link(to);
}

static char *pointed;                    /* (the link under the pointer; NULL: none) */

static void link_tip(const char *to)     /* (and its address in the status bar) */
{
	char t[640] = "", at_[400];
	if (!strcmp(pointed ? pointed : "", to))
		return;
	free(pointed);
	if (!(pointed = strdup(to)))
		abort();
	if (*pointed)
		link_says(pointed, at_, sizeof at_), snprintf(t, sizeof t, _("Ctrl+click to open %s"), at_);
	status_tip(t);
}

const char *link_here(void)
{
	if (in_text == IN_NONE)
		return pointed ? pointed : "";
	const Para *p = &words()->p[caret.p];
	int k = p->n ? (int)deck->pool->look[para_look_at(p, caret.at < p->n ? caret.at : p->n - 1)].link : 0;
	return k ? deck->pool->word[k] : "";
}

/* ---------- dragged ---------- */

static void drag_begin(int what, int i, int handle, double x, double y)
{
	drag.what = what, drag.i = i, drag.handle = handle, drag.moved = 0, drag.x0 = drag.x1 = x, drag.y0 = drag.y1 = y, drag.ng = drag.nh = 0;
}

static void drag_keep(void)   /* (what's to be changed, as it is now) */
{
	drag.nwas = nsel;
	if (!(drag.was = calloc((size_t)nsel + 1, sizeof *drag.was)))
		abort();
	for (int i = 0; i < nsel; i++)
		drag.was[i] = shape_copy(shape_at(sel[i]));
}

/* (its shapes are being changed: a change begun and not ended) */
static int drag_opened(void) { return drag.moved && (drag.what == D_MOVE || drag.what == D_SIZE || drag.what == D_TURN || drag.what == D_ADJ || drag.what == D_COL); }

static void drag_end(void)
{
	for (int i = 0; i < drag.nwas; i++)
		shape_free(&drag.was[i]);
	free(drag.was);
	ui_bar_release(&vbar), ui_bar_release(&hbar);
	drag.was = NULL, drag.nwas = 0, drag.what = D_NONE, drag.ng = drag.nh = 0, drag.moved = 0;
}

/* to a line of the slide's or another shape's, when it's nearly there */
static double snap(double lo, double hi, int down, double *guide, int *n)
{
	double best = 5.5 / stage_scale(), by = 0, mine[3] = {lo, (lo + hi) / 2, hi};
	*n = 0;
	for (int i = -1; i < slide()->n; i++) {
		double q[4] = {0, 0, deck->w, deck->h}, a, b;
		if (i >= 0) {
			if (is_picked(i) || is_line(shape_at(i)))
				continue;
			bounds(shape_at(i), q);
		}
		a = q[down], b = q[down + 2];
		const double to[3] = {a, (a + b) / 2, b};
		for (int m = 0; m < 3; m++)
			for (int t = 0; t < 3; t++)
				if (fabs(to[t] - mine[m]) < best - 0.01)
					best = fabs(to[t] - mine[m]), by = to[t] - mine[m], *guide = to[t], *n = 1;
	}
	return by;
}

static void size_to(double x, double y, unsigned st)
{
	const Shape *o = &drag.was[0];
	Shape *s = &own()->s[drag.i];
	int h = drag.handle;
	if (is_line(o)) {   /* (one end; Shift: straight, or at 45 degrees) */
		double ax, ay, bx, by;
		turned(o, o->flipx, o->flipy, &ax, &ay), turned(o, !o->flipx, !o->flipy, &bx, &by);
		double *px = h ? &bx : &ax, *py = h ? &by : &ay, qx = h ? ax : bx, qy = h ? ay : by;
		if (st & ShiftMask) {
			double a = atan2(y - qy, x - qx), len = hypot(x - qx, y - qy);
			a = floor(a / (M_PI / 4) + 0.5) * M_PI / 4, x = qx + cos(a) * len, y = qy + sin(a) * len;
		}
		*px = x, *py = y;
		s->x = fmin(ax, bx), s->y = fmin(ay, by), s->w = fabs(bx - ax), s->h = fabs(by - ay), s->flipx = bx < ax, s->flipy = by < ay, s->turn = 0;
		return;
	}
	double fx = h % 3 / 2.0, fy = h / 3 / 2.0, a = o->turn * M_PI / 180, ax, ay;
	turned(o, 1 - fx, 1 - fy, &ax, &ay);   /* (what's across from it stays where it is) */
	double dx = x - ax, dy = y - ay, u = dx * cos(a) + dy * sin(a), v = -dx * sin(a) + dy * cos(a), w = o->w, t = o->h;
	if (h % 3 != 1)
		w = h % 3 ? u : -u;
	if (h / 3 != 1)
		t = h / 3 ? v : -v;
	int corner = h % 3 != 1 && h / 3 != 1, keep = corner && ((st & ShiftMask) != 0) != (o->kind == SH_PIC);
	w = fmax(w, 4), t = fmax(t, 4);
	if (keep && o->w > 0 && o->h > 0) {
		double k = fmax(w / o->w, t / o->h);
		w = o->w * k, t = o->h * k;
	}
	if (o->table) {
		int32_t *had = o->table->width;
		for (int c = 0; c < s->table->cols; c++)
			s->table->width[c] = (int32_t)fmax(had[c] * w / fmax(o->w, 1), 120);
		double *row = malloc((size_t)o->table->rows * sizeof *row);
		if (!row)
			abort();
		table_heights(deck, o, deck->at, row);
		for (int r = 0; r < s->table->rows; r++)
			s->table->height[r] = h / 3 != 1 ? (int32_t)fmax(row[r] * 20 * t / fmax(o->h, 1), 80) : o->table->height[r];
		free(row);
		shape_settle(deck, s), w = s->w, t = s->h;
	}
	double cx = (0.5 - (1 - fx)) * w, cy = (0.5 - (1 - fy)) * t;
	double mx = ax + cx * cos(a) - cy * sin(a), my = ay + cx * sin(a) + cy * cos(a);
	s->w = w, s->h = t, s->x = mx - w / 2, s->y = my - t / 2;
	if (s->fit == FIT_GROW && !s->table) {
		s->wrap = 1;
		shape_settle(deck, s);
	}
}

static void drag_to(int px, int py, unsigned st)
{
	double k = stage_scale(), x = (px - slide_x()) / k, y = (py - slide_y()) / k;
	drag.x1 = x, drag.y1 = y;
	if (!drag.moved && abs(px - drag.x) < 4 && abs(py - drag.y) < 4 && drag.what != D_TEXT)
		return;
	if (!drag.moved) {
		drag.moved = 1;
		if (drag_opened()) {
			deck_begin(deck, drag.what == D_MOVE ? _("Move") : drag.what == D_TURN ? _("Turn") : C_("to resize", "Size"));
			if (drag.what == D_MOVE && st & ControlMask) {   /* (a copy goes; what was there stays) */
				Slide *o = own();
				for (int i = 0; i < nsel; i++)
					slide_add(o, shape_copy(&o->s[sel[i]])), sel[i] = o->n - 1;
			}
			drag_keep();
			own();
		}
	}
	double dx = x - drag.x0, dy = y - drag.y0;
	switch (drag.what) {
	case D_MOVE: {
		if (st & ShiftMask)
			*(fabs(dx) > fabs(dy) ? &dy : &dx) = 0;
		Slide *o = own();
		for (int i = 0; i < nsel; i++)
			o->s[sel[i]].x = drag.was[i].x + dx, o->s[sel[i]].y = drag.was[i].y + dy;
		drag.ng = drag.nh = 0;
		if (!(st & Mod1Mask)) {
			double bx, by, bw, bh, gx = 0, gy = 0;
			picked_box(&bx, &by, &bw, &bh);
			gx = snap(bx, bx + bw, 0, &drag.gx[0], &drag.ng), gy = snap(by, by + bh, 1, &drag.gy[0], &drag.nh);
			for (int i = 0; i < nsel; i++)
				o->s[sel[i]].x += gx, o->s[sel[i]].y += gy;
		}
		break;
	}
	case D_SIZE:
		drag.ng = drag.nh = 0;
		if (!(st & (Mod1Mask | ShiftMask)) && drag.was[0].turn == 0) {   /* (the edge that moves: to the others') */
			double g = snap(x, x, 0, &drag.gx[0], &drag.ng), e = snap(y, y, 1, &drag.gy[0], &drag.nh);
			if (drag.handle % 3 == 1 && !is_line(&drag.was[0]))
				drag.ng = 0;
			else
				x += g;
			if (drag.handle / 3 == 1 && !is_line(&drag.was[0]))
				drag.nh = 0;
			else
				y += e;
		}
		size_to(x, y, st);
		break;
	case D_TURN: {
		const Shape *o = &drag.was[0];
		double a = atan2(y - o->y - o->h / 2, x - o->x - o->w / 2) * 180 / M_PI + 90;
		a = st & ShiftMask ? floor(a / 15 + 0.5) * 15 : fabs(a - floor(a / 45 + 0.5) * 45) < 3 ? floor(a / 45 + 0.5) * 45 : floor(a + 0.5);
		own()->s[drag.i].turn = fmod(a + 720, 360);
		break;
	}
	case D_ADJ: {
		double u, v;
		Shape *s = &own()->s[drag.i];
		local(s, x, y, &u, &v), geom_drag(s, drag.handle - 10, u, v);
		break;
	}
	case D_COL: {
		Shape *s = &own()->s[drag.i];
		const int32_t *had = drag.was[0].table->width;
		int c = drag.col, by = (int)(dx * 20), low = 200 - had[c], top = had[c + 1] - 200;
		by = by < low ? low : by > top ? top : by;
		s->table->width[c] = had[c] + by, s->table->width[c + 1] = had[c + 1] - by;
		shape_settle(deck, s);
		break;
	}
	case D_TEXT: {
		double u, v;
		int end;
		text_point(drag.i, x, y, &u, &v);
		Pos p = words_at(u, v, &end);
		if (drag.mode == 1)
			caret = p, at_end = end;
		else {   /* (whole words, or paragraphs) */
			words_choose(p, drag.mode == 3);
			Pos a = first(), b = last();
			anchor = pos_cmp(a, drag.a) < 0 ? drag.b : drag.a, caret = pos_cmp(a, drag.a) < 0 ? a : b;
		}
		break;
	}
	default: break;
	}
	refresh();
}

static void drop(unsigned st)
{
	int what = drag.what, moved = drag.moved;
	double x = drag.x0, y = drag.y0, w = drag.x1 - drag.x0, h = drag.y1 - drag.y0;
	if (drag_opened())
		deck_end(deck);
	if (what == D_BAND && moved) {
		double a = fmin(x, x + w), b = fmin(y, y + h), c = fmax(x, x + w), e = fmax(y, y + h);
		if (!(st & (ShiftMask | ControlMask)))
			nsel = 0;
		for (int i = 0; i < slide()->n && nsel < MAX_SEL; i++) {
			double q[4];
			bounds(shape_at(i), q);
			if (q[0] >= a && q[1] >= b && q[2] <= c && q[3] <= e && !is_picked(i))
				sel[nsel++] = i;
		}
	}
	int i = drag.i, how = drag.mode;
	drag_end();
	if (what == D_NEW) {
		int kind = armed, arrow = armed_arrow, text_box = !strcmp(armed_geom, "text");
		char g[40];
		memcpy(g, armed_geom, sizeof g);
		armed = -1;
		if (kind != SH_LINE) {
			if (moved && st & ShiftMask) {
				double m = fmax(fabs(w), fabs(h));
				w = w < 0 ? -m : m, h = h < 0 ? -m : m;
			}
			if (!moved)
				w = text_box ? 180 : 120, h = text_box ? 30 : 90;
			x = w < 0 ? x + w : x, y = h < 0 ? y + h : y, w = fabs(w), h = fabs(h);
			w = fmax(w, 8), h = fmax(h, 8);
		} else if (!moved)
			w = 140, h = 0;
		else if (st & ShiftMask) {
			double a = floor(atan2(h, w) / (M_PI / 4) + 0.5) * M_PI / 4, len = hypot(w, h);
			w = cos(a) * len, h = sin(a) * len;
		}
		thing_new(kind, g, arrow, x, y, w, h);
		return;
	}
	if (what == D_MOVE && !moved && how == 9)   /* (clicked again, not dragged: typed in) */
		enter_text(i, 0);
	refresh();
}

static void pressed(XButtonEvent *e)
{
	double k = stage_scale(), x = (e->x - slide_x()) / k, y = (e->y - slide_y()) / k;
	int i, how = 0, h, add = (e->state & (ShiftMask | ControlMask)) != 0;
	static Time last_t;
	static int lx, ly, clicks;
	clicks = e->time - last_t < 400 && abs(e->x - lx) < 4 && abs(e->y - ly) < 4 ? clicks % 3 + 1 : 1;
	last_t = e->time, lx = e->x, ly = e->y;
	win->focus = view;
	stage_let_go();
	if (in_text == IN_NOTES)
		leave_text();
	drag.x = e->x, drag.y = e->y;
	if (armed >= 0) {
		drag_begin(D_NEW, -1, 0, x, y);
		return;
	}
	if ((h = handle_at(e->x, e->y, &i)) >= 0 && clicks == 1) {
		picked_only(i);
		if (in_text != IN_NONE && in_text != i)
			leave_text();
		drag_begin(h >= 10 ? D_ADJ : h == 4 ? D_TURN : D_SIZE, i, h, x, y);
		refresh();
		return;
	}
	if ((h = column_at(x, y, &i)) >= 0) {
		if (in_text != i)   /* (an empty text box may go with that: found again) */
			leave_text(), h = column_at(x, y, &i);
		picked_only(i), drag_begin(D_COL, i, 0, x, y), drag.col = h;
		refresh();
		return;
	}
	i = under(x, y, &how);
	if (i >= 0 && clicks == 2 && !add && shape_at(i)->chart) {
		leave_text(), picked_only(i), refresh(), chart_edit();
		return;
	}
	if (i < 0) {
		leave_text();
		if (!add)
			nsel = 0;
		drag_begin(D_BAND, -1, 0, x, y);
		refresh();
		return;
	}
	const char *to = clicks == 1 && e->state & ControlMask ? link_at(shape_at(i), deck->at, x, y) : "";
	if (*to) {
		link_tip(to), link_follow(to);
		return;
	}
	int typing = in_text == i, dbl = clicks > 1 && !add && (shape_at(i)->kind == SH_SHAPE || shape_at(i)->kind == SH_TABLE);
	int text = !add && (how == ON_TEXT || (typing && how == ON_BODY) || dbl);
	if (text) {
		if (!typing)
			enter_text(i, 0);
		double u, v;
		int end;
		text_point(i, x, y, &u, &v);
		Pos p = words_at(u, v, &end);
		pen_set(0xffff);
		if (clicks > 1)
			words_choose(p, clicks == 3);
		else {
			caret = p, at_end = end;
			if (!(e->state & ShiftMask))
				anchor = p;
		}
		drag_begin(D_TEXT, i, 0, x, y), drag.mode = clicks, drag.a = first(), drag.b = last();
		ui_caret_restart();
		refresh();
		return;
	}
	if (in_text != IN_NONE) {
		int gone = slide()->n;
		leave_text();
		if (slide()->n != gone)   /* (an empty text box went: they've all moved) */
			i = under(x, y, &how);
		if (i < 0)
			return;
	}
	int again = nsel == 1 && sel[0] == i && !add && shape_at(i)->kind == SH_SHAPE && how == ON_BODY;
	if (add && e->state & ShiftMask)
		pick_turn(i);
	else if (!is_picked(i)) {
		if (!add)
			nsel = 0;
		if (nsel < MAX_SEL)
			sel[nsel++] = i;
	}
	if (nsel && is_picked(i))
		drag_begin(D_MOVE, i, 0, x, y), drag.mode = again ? 9 : 0;
	refresh();
}

static int cursor_for(int px, int py, const char **to)   /* (to: the link there) */
{
	double k = stage_scale(), x = (px - slide_x()) / k, y = (py - slide_y()) / k;
	int i, how = 0, h;
	*to = "";
	if (armed >= 0)
		return 7;
	if ((h = handle_at(px, py, &i)) >= 0) {
		const Shape *s = shape_at(i);
		int side = (int)floor(s->turn / 45 + 0.5) % 4;   /* (which way it goes, as it's turned) */
		static const int dir[9] = {0, 1, 2, 3, -1, 3, 2, 1, 0}, cur[4] = {4, 3, 5, 2};
		return h >= 10 ? 9 : h == 4 ? 8 : is_line(s) ? 7 : cur[(dir[h] + side) % 4];
	}
	if (column_at(x, y, &i) >= 0)
		return 2;
	if ((i = under(x, y, &how)) < 0)
		return 0;
	if (*(*to = link_at(shape_at(i), deck->at, x, y)))
		return 9;
	return how == ON_TEXT || (i == in_text && how == ON_BODY) ? 1 : 6;
}

static void hover(int px, int py)
{
	const char *to;
	int c = cursor_for(px, py, &to);
	cursor(c), link_tip(to);
}

int stage_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button != Button1 && drag.what)   /* (no menu, no other slide, with something held) */
		return 1;
	if (zoom) {
		int in_v = e->xbutton.x >= w->x + wide(), in_h = e->xbutton.y >= w->y + tall();
		if (e->type == ButtonPress && e->xbutton.button == Button1 && (in_v || in_h)) {
			drag.what = in_v ? D_VBAR : D_HBAR;
			if (in_v)
				ui_bar_press(&vbar, e->xbutton.y - w->y, tall());
			else
				ui_bar_press(&hbar, e->xbutton.x - w->x, wide());
			return 1;
		}
		if ((drag.what == D_VBAR || drag.what == D_HBAR) && (e->type == MotionNotify || e->type == ButtonRelease)) {
			if (drag.what == D_VBAR)
				e->type == MotionNotify ? ui_bar_motion(&vbar, e->xmotion.y - w->y) : ui_bar_release(&vbar);
			else
				e->type == MotionNotify ? ui_bar_motion(&hbar, e->xmotion.x - w->x) : ui_bar_release(&hbar);
			if (e->type == ButtonRelease)
				drag.what = D_NONE;
			return 1;
		}
	}
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		int by = e->xbutton.button == Button4 ? -1 : 1;
		if (e->xbutton.state & ControlMask) {
			int z = (int)(stage_scale() * 75 + 0.5);
			set_zoom(by < 0 ? z * 5 / 4 : z * 4 / 5);
		} else if (zoom && !(vbar.total <= vbar.vis) && !(by < 0 ? sy <= 0 : sy >= vbar.total - vbar.vis))
			sy += by * 60, ui_damage(view);
		else if (deck->at + by >= 0 && deck->at + by < deck->n)
			slide_go(deck->at + by);
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		pressed(&e->xbutton);
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button3) {
		double k = stage_scale(), x = (e->xbutton.x - slide_x()) / k, y = (e->xbutton.y - slide_y()) / k;
		int how = 0, i;
		if (armed >= 0) {
			stage_arm(-1, NULL, 0);
			return 1;
		}
		i = under(x, y, &how);
		win->focus = view;
		if (i >= 0 && i == in_text) {
			double u, v;
			int end;
			text_point(i, x, y, &u, &v);
			Pos p = words_at(u, v, &end);
			if (!marked() || pos_cmp(p, first()) < 0 || pos_cmp(p, last()) > 0)
				words_go(p, 0);
		} else {
			leave_text();
			i = under(x, y, &how);
			if (i < 0)
				nsel = 0;
			else if (!is_picked(i))
				picked_only(i);
			link_tip(i < 0 ? "" : link_at(shape_at(i), deck->at, x, y));   /* (for the menu) */
		}
		refresh();
		context_menu(e->xbutton.x_root, e->xbutton.y_root);
		return 1;
	}
	if (e->type == MotionNotify) {
		if (drag.what)
			drag_to(e->xmotion.x, e->xmotion.y, e->xmotion.state);
		else
			hover(e->xmotion.x, e->xmotion.y);
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1 && drag.what) {
		drop(e->xbutton.state);
		return 1;
	}
	if (e->type == LeaveNotify && !drag.what)
		cursor(0), link_tip("");
	return 0;
}

int stage_key(Widget *w, KeySym k, const char *s, int n, unsigned st)
{
	(void)w;
	int ctrl = (st & ControlMask) != 0, sh = (st & ShiftMask) != 0;
	if (drag.what)
		return 1;
	if (k == XK_Escape) {
		if (armed >= 0)
			stage_arm(-1, NULL, 0);
		else if (in_text != IN_NONE) {
			int i = in_text, had = slide()->n;
			leave_text();
			picked_only(i >= 0 && slide()->n == had ? i : -1);
		} else
			nsel = 0;
		refresh();
		return 1;
	}
	if (k == XK_Prior || k == XK_KP_Prior || k == XK_Next || k == XK_KP_Next) {
		int to = deck->at + (k == XK_Prior || k == XK_KP_Prior ? -1 : 1);
		if (to >= 0 && to < deck->n)
			slide_go(to);
		return 1;
	}
	if (in_text != IN_NONE)
		return words_key(k, s, n, st);
	if (st & Mod1Mask)
		return 0;
	double by = ctrl ? 1 : 6;
	switch (k) {
	case XK_Left: case XK_KP_Left: if (nsel) nudge(-by, 0); else if (deck->at > 0) slide_go(deck->at - 1); return 1;
	case XK_Right: case XK_KP_Right: if (nsel) nudge(by, 0); else if (deck->at < deck->n - 1) slide_go(deck->at + 1); return 1;
	case XK_Up: case XK_KP_Up: if (nsel) nudge(0, -by); else if (deck->at > 0) slide_go(deck->at - 1); return 1;
	case XK_Down: case XK_KP_Down: if (nsel) nudge(0, by); else if (deck->at < deck->n - 1) slide_go(deck->at + 1); return 1;
	case XK_Delete: case XK_KP_Delete: case XK_BackSpace: delete_picked(); return 1;
	case XK_Tab: case XK_ISO_Left_Tab: {   /* (from one shape to the next) */
		int back = sh || k == XK_ISO_Left_Tab, m = slide()->n;
		if (m)
			picked_only(nsel ? (sel[0] + (back ? m - 1 : 1)) % m : back ? m - 1 : 0), refresh();
		return 1;
	}
	case XK_Return: case XK_KP_Enter: case XK_F2:
		if (ctrl)
			return 0;
		if (chart_now() >= 0)
			chart_edit();
		else if (nsel == 1)
			enter_text(sel[0], 1);
		return 1;
	default: break;
	}
	if (!ctrl && n > 0 && (unsigned char)*s >= 32 && *s != 127 && nsel == 1 && shape_at(sel[0])->kind == SH_SHAPE) {
		enter_text(sel[0], 0);
		return words_key(k, s, n, st);
	}
	return 0;
}
