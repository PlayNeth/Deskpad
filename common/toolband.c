/* The toolbar band Explorer and the file dialogs share (see toolband.h). */
#include "toolband.h"
#include "font.h"
#include "icons.h"
#include "i18n.h"
#include "ui.h"

/* the band's colours (Windows 2000's grey, lit from above as later Windows' bars were) */
static const RGB band_top = {0xf3, 0xf2, 0xee}, band_bottom = {0xdc, 0xd8, 0xcf}, band_line = {0xa8, 0xa5, 0x9c},
                 lit_top = {0xff, 0xff, 0xff}, lit_bottom = {0xe3, 0xec, 0xf8}, lit_edge = {0xa6, 0xca, 0xf0},
                 down_top = {0xd6, 0xe3, 0xf4}, down_bottom = {0xe9, 0xf0, 0xfa}, down_edge = {0x7d, 0xa2, 0xce};

void band_glyph(int i, Surface *s, int x, int y, int on)
{
	static const char *const names[] = {[BAND_BACK] = "go-previous", [BAND_FWD] = "go-next", [BAND_UP] = "go-up", [BAND_CUT] = "edit-cut",
	                                    [BAND_COPY] = "edit-copy", [BAND_PASTE] = "edit-paste", [BAND_DELETE] = "edit-delete",
	                                    [BAND_NEWFOLDER] = "folder-new", [BAND_VIEWS] = "view-list"};
	(on ? icons_show : icons_show_off)(s, names[i], x, y, 20);
	if (i == BAND_VIEWS)   /* (its drop-down arrow) */
		for (int k = 0; k < 4; k++)
			line(s->pm, x + 24 + k, y + 8 + k, x + 30 - k, y + 8 + k, on ? (RGB){0x40, 0x40, 0x40} : (RGB){0x70, 0x70, 0x70});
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
	drect(d, draw_gc(), x, y, w - 1, 4);
}

void nav_hover(Drawable d, int x, int y, int w, int h)
{
	XSetForeground(draw_display(), draw_gc(), pixel(lit_edge));
	drect(d, draw_gc(), x, y, w - 1, h - 1);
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
