/* Developer mode's toolbar: its buttons, the document's language, encoding and line endings, and beside the bottom tabs
 * the tool that builds it. */
#define _GNU_SOURCE
#include "dev_internal.h"
#include "i18n.h"
#include "toolband.h"

#include <limits.h>
#include <stdio.h>

/* ---------- the toolbar ---------- */

static const char *const btn_icons[NB] = {"document-new", "document-open", "document-save", "applications-development",
                                          "system-run", "media-playback-start"};

static const char *btn_label(Dev *dv, int i)
{
	switch (i) {
	case B_COMPILE: return _("Compile");
	case B_BUILD: return _("Build");
	case B_RUN: return dv->pid > 0 ? _("Stop") : _("Run");
	default: return NULL;
	}
}

static int btn_enabled(Dev *dv, int i)
{
	if (i == B_COMPILE)
		return dev_can(dv, DEV_COMPILE);
	if (i == B_BUILD)
		return dev_can(dv, DEV_BUILD);
	if (i == B_RUN)
		return dv->pid > 0 || dev_can(dv, DEV_RUN);
	return 1;
}

void band_layout(Dev *dv)
{
	BFont *f = ui_font(0);
	int x = dv->band->x + 4;
	for (int i = 0; i < NB; i++) {
		if (i == B_COMPILE)
			x += 8;   /* (a groove between the groups) */
		const char *l = btn_label(dv, i);
		int w = l ? 6 + 16 + 5 + font_width(f, i == B_RUN ? (font_width(f, _("Stop"), -1) > font_width(f, _("Run"), -1) ? _("Stop") : _("Run")) : l, -1) + 7 : 28;
		dv->bx[i] = x, dv->bw[i] = w;
		x += w + 1;
	}
	x += 10;
	Widget *c[3] = {dv->lang_c, dv->enc_c, dv->eol_c};
	const char *labels[3] = {_("Language:"), _("Encoding:"), _("Line endings:")};
	static const int cw[3] = {110, 150, 124};
	int cy = dv->band->y + (BAND_H - 1 - 21) / 2;
	for (int i = 0; i < 3; i++) {
		dv->label_x[i] = x;
		x += font_width(f, labels[i], -1) + 5;
		c[i]->x = x, c[i]->y = cy, c[i]->w = cw[i], c[i]->h = 21;
		c[i]->hidden = !dv->on || x + cw[i] > dv->band->x + dv->band->w - 4;
		x += cw[i] + 10;
	}
}

void draw_band(Widget *w, Surface *s)
{
	Dev *dv = w->data;
	band_draw(s, w->x, w->y, w->w, w->h);
	BFont *f = ui_font(0);
	int by = w->y + (BAND_H - 1 - BAND_BTN_H) / 2;
	for (int i = 0; i < NB; i++) {
		int x = dv->bx[i], bw = dv->bw[i], on = btn_enabled(dv, i);
		if (i == B_COMPILE)
			band_sep(s->pm, x - 6, by + 4, BAND_BTN_H - 8);
		if (on && (dv->hover == i || dv->pressed == i))
			band_button(s, x, by, bw, BAND_BTN_H, dv->pressed == i && dv->hover == i);
		const char *icon = i == B_RUN && dv->pid > 0 ? "process-stop" : btn_icons[i];
		Picture p = icons_lookup(icon, 16);
		int ix = btn_label(dv, i) ? x + 6 : x + (bw - 16) / 2, iy = by + (BAND_BTN_H - 16) / 2;
		if (p)
			icons_draw(s, p, ix, iy, 16);
		if (!on)   /* (greyed: every other pixel of it the band's) */
			for (int yy = 0; yy < 16; yy++)
				for (int xx = (yy & 1); xx < 16; xx += 2)
					fill(s->pm, ix + xx, iy + yy, 1, 1, (RGB){216, 214, 208});
		const char *l = btn_label(dv, i);
		if (l)
			font_draw(f, s, x + 6 + 16 + 5, by + (BAND_BTN_H - font_height(f)) / 2 + font_ascent(f),
			          on ? C_TEXT : band_text_off(), l, -1);
	}
	const char *labels[3] = {_("Language:"), _("Encoding:"), _("Line endings:")};
	Widget *c[3] = {dv->lang_c, dv->enc_c, dv->eol_c};
	for (int i = 0; i < 3; i++)
		if (!c[i]->hidden)
			font_draw(f, s, dv->label_x[i], w->y + (BAND_H - 1 - font_height(f)) / 2 + font_ascent(f), C_TEXT, labels[i], -1);
}

static int band_btn_at(Dev *dv, int x, int y)
{
	int by = dv->band->y + (BAND_H - 1 - BAND_BTN_H) / 2;
	if (y < by || y >= by + BAND_BTN_H)
		return -1;
	for (int i = 0; i < NB; i++)
		if (x >= dv->bx[i] && x < dv->bx[i] + dv->bw[i])
			return i;
	return -1;
}

int band_event(Widget *w, XEvent *e)
{
	Dev *dv = w->data;
	if (e->type == MotionNotify || e->type == LeaveNotify) {
		int h = e->type == LeaveNotify ? -1 : band_btn_at(dv, e->xmotion.x, e->xmotion.y);
		if (h != dv->hover) {
			dv->hover = h;
			ui_damage(w);
		}
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int h = band_btn_at(dv, e->xbutton.x, e->xbutton.y);
		dv->pressed = h >= 0 && btn_enabled(dv, h) ? h : -1;
		dv->hover = h;
		ui_damage(w);
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int h = band_btn_at(dv, e->xbutton.x, e->xbutton.y), p = dv->pressed;
		dv->pressed = -1;
		ui_damage(w);
		if (h != p || h < 0)
			return 1;
		switch (h) {
		case B_NEW: np_command(dv->uw, NPC_NEW); break;
		case B_OPEN: np_command(dv->uw, NPC_OPEN); break;
		case B_SAVE: np_command(dv->uw, NPC_SAVE); break;
		case B_COMPILE: dev_command(dv, DEV_COMPILE); break;
		case B_BUILD: dev_command(dv, DEV_BUILD); break;
		case B_RUN: dev_command(dv, dv->pid > 0 ? DEV_STOP : DEV_RUN); break;
		}
		return 1;
	}
	return 1;
}

/* the toolbar's boxes and the tool beside the bottom tabs, as the document is */
void band_update(Dev *dv)
{
	Doc *d = np_doc(dv->uw);
	if (!d)
		return;
	dv->lang_c->value = d->lang;
	dv->enc_c->value = d->enc;
	dv->eol_c->value = d->eol;
	/* (the tool the document's Build, else Compile, else Run uses) */
	char prog[256] = "", path[PATH_MAX];
	for (int w = DEV_BUILD;; w = w == DEV_BUILD ? DEV_COMPILE : DEV_RUN) {
		cmd_prog(doc_cmd(d, w), prog, sizeof prog);
		if (*prog || w == DEV_RUN)
			break;
	}
	dv->tool_missing = 0;
	if (!*prog)
		*dv->tool = 0;
	else if (on_path(prog, path, sizeof path)) {
		const char *v = dev_tool_version(prog);
		snprintf(dv->tool, sizeof dv->tool, "%.60s%s%.40s \xc2\xb7 %.180s", prog, *v ? " " : "", v, path);
	} else {
		snprintf(dv->tool, sizeof dv->tool, _("%s isn't installed: install it to build %s files"), prog, lang_name(d->lang));
		dv->tool_missing = 1;
	}
	band_layout(dv);
	ui_damage(dv->band);
	ui_damage(dv->tool_w);
}

void draw_tool(Widget *w, Surface *s)
{
	Dev *dv = w->data;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	BFont *f = ui_font(0);
	int tw = font_width(f, dv->tool, -1);
	int x = w->x + w->w - tw - 4;
	if (x < w->x)
		x = w->x;
	draw_clip(s, w->x, w->y, w->w, w->h);
	font_draw(f, s, x, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), dv->tool_missing ? (RGB){160, 0, 0} : C_GRAYTEXT,
	          dv->tool, -1);
	draw_unclip(s);
}

void lang_chosen(Widget *w)
{
	Dev *dv = dev_of(w->win);
	Doc *d = dv ? np_doc(dv->uw) : NULL;
	if (!d || w->value < 0)
		return;
	d->lang = w->value;
	d->lang_chosen = 1;
	view_recolor(np_view(dv->uw));
	dv->sym_doc = NULL;
	dev_doc_shown(dv);
	np_doc_changed(dv->uw);
}

void enc_chosen(Widget *w)
{
	Dev *dv = dev_of(w->win);
	Doc *d = dv ? np_doc(dv->uw) : NULL;
	if (!d || w->value < 0 || w->value == d->enc)
		return;
	d->enc = w->value;
	text_dirty(d->text);
	np_doc_changed(dv->uw);
}

void eol_chosen(Widget *w)
{
	Dev *dv = dev_of(w->win);
	Doc *d = dv ? np_doc(dv->uw) : NULL;
	if (!d || w->value < 0 || w->value == d->eol)
		return;
	d->eol = w->value;
	text_dirty(d->text);
	np_doc_changed(dv->uw);
}
