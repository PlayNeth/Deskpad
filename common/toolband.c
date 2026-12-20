/* The toolbar band Explorer and the file dialogs share (see toolband.h). */
#include "toolband.h"
#include "font.h"
#include "i18n.h"
#include "ui.h"

/* the band's colours (Windows 2000's grey, lit from above as later Windows' bars were) */
static const RGB band_top = {0xf3, 0xf2, 0xee}, band_bottom = {0xdc, 0xd8, 0xcf}, band_line = {0xa8, 0xa5, 0x9c},
                 lit_top = {0xff, 0xff, 0xff}, lit_bottom = {0xe3, 0xec, 0xf8}, lit_edge = {0xa6, 0xca, 0xf0},
                 down_top = {0xd6, 0xe3, 0xf4}, down_bottom = {0xe9, 0xf0, 0xfa}, down_edge = {0x7d, 0xa2, 0xce};

static void poly(Drawable d, const XPoint *pt, int n, RGB in, RGB edge)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(in));
	XFillPolygon(dp, d, draw_gc(), (XPoint *)pt, n, Nonconvex, CoordModeOrigin);
	XSetForeground(dp, draw_gc(), pixel(edge));
	XDrawLines(dp, d, draw_gc(), (XPoint *)pt, n, CoordModeOrigin);
}

static void thick(Drawable d, int x1, int y1, int x2, int y2, int w, RGB c)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(c));
	XSetLineAttributes(dp, draw_gc(), (unsigned)w, LineSolid, CapRound, JoinRound);
	XDrawLine(dp, d, draw_gc(), x1, y1, x2, y2);
	XSetLineAttributes(dp, draw_gc(), 0, LineSolid, CapButt, JoinMiter);
}

static void frame(Drawable d, int x, int y, int w, int h, RGB c)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(c));
	XDrawRectangle(dp, d, draw_gc(), x, y, (unsigned)w - 1, (unsigned)h - 1);
}

void band_glyph(int i, Drawable d, int x, int y, int on)
{
	const RGB navy = {0x0a, 0x24, 0x6a}, blue = {0x3a, 0x6e, 0xa5}, pale = {0xa6, 0xca, 0xf0}, gold = {0xf2, 0xd3, 0x6e},
	          brown = {0x8a, 0x6d, 0x1a}, red = {0xb8, 0x32, 0x2a}, dark = {0x40, 0x40, 0x40}, mid = {0x60, 0x60, 0x60},
	          gfill = {0xa0, 0xa0, 0xa0}, gedge = {0x70, 0x70, 0x70}, white = {0xff, 0xff, 0xff};
	switch (i) {
	case BAND_BACK:
	case BAND_FWD: {   /* a block arrow (Forward: Back's, mirrored) */
		int m = i == BAND_BACK ? 1 : -1, ox = i == BAND_BACK ? x : x + 19;
		XPoint pt[] = {{ox + m * 2, y + 10}, {ox + m * 9, y + 3}, {ox + m * 9, y + 7}, {ox + m * 17, y + 7},
		               {ox + m * 17, y + 13}, {ox + m * 9, y + 13}, {ox + m * 9, y + 17}, {ox + m * 2, y + 10}};
		poly(d, pt, 8, on ? blue : gfill, on ? navy : gedge);
		break;
	}
	case BAND_UP: {    /* a folder, an arrow up on it */
		XPoint f[] = {{x + 2, y + 5}, {x + 8, y + 5}, {x + 10, y + 7}, {x + 18, y + 7}, {x + 18, y + 17}, {x + 2, y + 17},
		              {x + 2, y + 5}};
		poly(d, f, 7, on ? gold : C_FACE, on ? brown : gedge);
		RGB a = on ? navy : gedge;
		thick(d, x + 10, y + 15, x + 10, y + 10, 2, a);
		thick(d, x + 7, y + 12, x + 10, y + 9, 2, a);
		thick(d, x + 13, y + 12, x + 10, y + 9, 2, a);
		break;
	}
	case BAND_CUT:     /* scissors */
		line(d, x + 6, y + 3, x + 14, y + 13, on ? dark : gedge);
		line(d, x + 7, y + 3, x + 15, y + 13, on ? dark : gedge);
		line(d, x + 14, y + 3, x + 6, y + 13, on ? dark : gedge);
		line(d, x + 13, y + 3, x + 5, y + 13, on ? dark : gedge);
		XSetForeground(draw_display(), draw_gc(), pixel(on ? blue : gedge));
		XSetLineAttributes(draw_display(), draw_gc(), 2, LineSolid, CapButt, JoinMiter);
		XDrawArc(draw_display(), d, draw_gc(), x + 3, y + 13, 5, 5, 0, 360 * 64);
		XDrawArc(draw_display(), d, draw_gc(), x + 12, y + 13, 5, 5, 0, 360 * 64);
		XSetLineAttributes(draw_display(), draw_gc(), 0, LineSolid, CapButt, JoinMiter);
		break;
	case BAND_COPY:    /* two pages */
		fill(d, x + 3, y + 2, 8, 11, white);
		frame(d, x + 3, y + 2, 9, 12, on ? mid : gedge);
		fill(d, x + 8, y + 6, 9, 12, white);
		frame(d, x + 8, y + 6, 10, 13, on ? navy : gedge);
		line(d, x + 10, y + 10, x + 15, y + 10, on ? pale : C_FACE);
		line(d, x + 10, y + 13, x + 15, y + 13, on ? pale : C_FACE);
		break;
	case BAND_PASTE:   /* a clipboard, a page on it */
		fill(d, x + 3, y + 4, 12, 14, on ? (RGB){0xc8, 0xa4, 0x6a} : C_FACE);
		frame(d, x + 3, y + 4, 13, 15, on ? (RGB){0x7a, 0x5a, 0x2a} : gedge);
		fill(d, x + 6, y + 2, 6, 4, C_FACE);
		frame(d, x + 6, y + 2, 7, 5, on ? mid : gedge);
		fill(d, x + 9, y + 8, 9, 10, white);
		frame(d, x + 9, y + 8, 10, 11, on ? navy : gedge);
		break;
	case BAND_DELETE:  /* a red cross */
		thick(d, x + 5, y + 5, x + 15, y + 15, 3, on ? red : gedge);
		thick(d, x + 15, y + 5, x + 5, y + 15, 3, on ? red : gedge);
		break;
	case BAND_NEWFOLDER: {   /* a folder, a green plus over it */
		XPoint f[] = {{x + 2, y + 5}, {x + 8, y + 5}, {x + 10, y + 7}, {x + 18, y + 7}, {x + 18, y + 17}, {x + 2, y + 17},
		              {x + 2, y + 5}};
		poly(d, f, 7, on ? gold : C_FACE, on ? brown : gedge);
		RGB g2 = on ? (RGB){0x2a, 0x7a, 0x3a} : gedge;
		thick(d, x + 14, y + 1, x + 14, y + 8, 2, g2);
		thick(d, x + 11, y + 4, x + 17, y + 4, 2, g2);
		break;
	}
	case BAND_VIEWS:   /* a list, little squares and lines; then the drop-down arrow */
		for (int k = 0; k < 3; k++) {
			fill(d, x + 3, y + 4 + k * 5, 4, 4, on ? pale : C_FACE);
			frame(d, x + 3, y + 4 + k * 5, 4, 4, on ? navy : gedge);
			line(d, x + 9, y + 5 + k * 5, x + 17, y + 5 + k * 5, on ? navy : gedge);
		}
		for (int k = 0; k < 4; k++)
			line(d, x + 24 + k, y + 9 + k, x + 30 - k, y + 9 + k, on ? dark : gedge);
		break;
	}
}

void band_button(Surface *s, int x, int y, int w, int h, int down)
{
	gradient(s, x + 1, y + 1, w - 2, h - 2, down ? down_top : lit_top, down ? down_bottom : lit_bottom, 1);
	RGB e = down ? down_edge : lit_edge;
	line(s->pm, x + 2, y, x + w - 3, y, e);
	line(s->pm, x + 2, y + h - 1, x + w - 3, y + h - 1, e);
	line(s->pm, x, y + 2, x, y + h - 3, e);
	line(s->pm, x + w - 1, y + 2, x + w - 1, y + h - 3, e);
	fill(s->pm, x + 1, y + 1, 1, 1, e);
	fill(s->pm, x + w - 2, y + 1, 1, 1, e);
	fill(s->pm, x + 1, y + h - 2, 1, 1, e);
	fill(s->pm, x + w - 2, y + h - 2, 1, 1, e);
}

void band_draw(Surface *s, int x, int y, int w, int h)
{
	gradient(s, x, y, w, h - 1, band_top, band_bottom, 1);
	line(s->pm, x, y + h - 1, x + w - 1, y + h - 1, band_line);
}

void band_sep(Drawable d, int x, int y, int h)
{
	line(d, x, y, x, y + h - 1, band_line);
	line(d, x + 1, y, x + 1, y + h - 1, C_HILIGHT);
}

RGB band_text_off(void)
{
	return (RGB){0x90, 0x90, 0x90};
}

/* ---- the folder trees' bits ---- */

void nav_arrow(Drawable d, int x, int cy, int open, RGB c)
{
	if (open)   /* (pointing down) */
		for (int k = 0; k < 5; k++)
			line(d, x + k, cy - 2 + k, x + 8 - k, cy - 2 + k, c);
	else        /* (pointing right) */
		for (int k = 0; k < 5; k++)
			line(d, x + 2 + k, cy - 4 + k, x + 2 + k, cy + 4 - k, c);
}

void nav_pin(Drawable d, int x, int y, int lit, RGB c)
{
	RGB pc = lit ? c : (RGB){(unsigned char)(255 - (255 - c.r) * 35 / 100), (unsigned char)(255 - (255 - c.g) * 35 / 100),
	                         (unsigned char)(255 - (255 - c.b) * 35 / 100)};   /* (a third of the way from white) */
	line(d, x + 1, y, x + 6, y, pc);
	line(d, x + 2, y, x + 2, y + 4, pc);
	line(d, x + 5, y, x + 5, y + 4, pc);
	line(d, x + 1, y + 5, x + 6, y + 5, pc);
	line(d, x, y + 6, x + 7, y + 6, pc);
	line(d, x + 3, y + 7, x + 3, y + 11, pc);
	line(d, x + 4, y + 7, x + 4, y + 11, pc);
}

void nav_usage(Drawable d, int x, int y, int w, double used, int sel)
{
	fill(d, x, y, w, 5, (RGB){0xe6, 0xe3, 0xdc});
	fill(d, x + 1, y + 1, (int)(used * (w - 2) + 0.5), 3, used > 0.9 ? (RGB){0xb8, 0x32, 0x2a} : (RGB){0x3a, 0x6e, 0xa5});
	XSetForeground(draw_display(), draw_gc(), pixel(sel ? C_SELTEXT : (RGB){0xa0, 0xa0, 0xa0}));
	XDrawRectangle(draw_display(), d, draw_gc(), x, y, (unsigned)w - 1, 4);
}

void nav_hover(Drawable d, int x, int y, int w, int h)
{
	XSetForeground(draw_display(), draw_gc(), pixel(lit_edge));
	XDrawRectangle(draw_display(), d, draw_gc(), x, y, (unsigned)w - 1, (unsigned)h - 1);
}

static int tab_w(int k, int which)
{
	const char *names[] = {_("Folders"), _("History")};
	return font_width(ui_font(k == which), names[k], -1) + 20;
}

void nav_tabs(Surface *s, int x0, int y0, int w, int which)
{
	Pixmap pm = s->pm;
	fill(pm, x0, y0, w, TREE_TAB_H - 1, C_FACE);
	const char *names[] = {_("Folders"), _("History")};
	int x = x0 + 3;
	for (int k = 0; k < 2; k++) {
		int on = k == which, tw = tab_w(k, which), y = y0 + (on ? 2 : 4), h = y0 + TREE_TAB_H - 2 - y;
		BFont *f = ui_font(on);
		if (on)
			fill(pm, x, y, tw, h + 2, C_WINDOW);
		line(pm, x, y, x + tw - 2, y, C_HILIGHT);
		line(pm, x, y, x, y + h, C_HILIGHT);
		line(pm, x + tw - 1, y + 1, x + tw - 1, y + h, on ? C_DKSHADOW : C_SHADOW);
		font_draw(f, s, x + 10, y + (h - font_height(f)) / 2 + font_ascent(f) + 1, on ? C_TEXT : (RGB){0x40, 0x40, 0x40},
		          names[k], -1);
		x += tw - 1;
	}
}

int nav_tab_at(int x0, int x, int which)
{
	int tx = x0 + 3;
	for (int k = 0; k < 2; k++) {
		int tw = tab_w(k, which);
		if (x >= tx && x < tx + tw)
			return k;
		tx += tw - 1;
	}
	return -1;
}
