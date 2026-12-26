/* Display > Appearance > Advanced...: the fonts of Deskpad's own windows, by item, as Windows 2000's Appearance
 * tab had them: title bars (bold or not), menus, the names under icons, and the text in windows (fontpref.h).
 * A preview draws a little desktop with each in its font; OK writes deskpad.conf [appearance] and tells Deskpad,
 * whose title bars and menus change at once (programs take the rest when they're next started). */
#include "cpl.h"
#include "fontpref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static UiWindow *dlg;
static Widget *preview, *item_c, *fam_c, *size_c, *bold_chk;
static FontPref prefs[FP_COUNT];
static BFont *shown[FP_COUNT][2];   /* (what the preview draws with: opened as the choices change) */
static char **fams;
static int nfams, cur_item;
static int sizes[16], nsizes;

/* (the bold one may be the plain one itself: closed once) */
static void close_font(int it)
{
	BFont *p = shown[it][0], *b = shown[it][1];
	if (p)
		font_close(p);
	if (b && b != p)
		font_close(b);
	shown[it][0] = shown[it][1] = NULL;
}

static void close_fonts(void)
{
	for (int i = 0; i < FP_COUNT; i++)
		close_font(i);
}

static void open_font(int it)
{
	close_font(it);
	char pat[512];
	fontpref_pattern(&prefs[it], it == FP_TITLE ? prefs[it].bold : 0, pat, sizeof pat);
	shown[it][0] = font_open(ui_display(), pat);
	if (it == FP_WINDOW) {
		fontpref_pattern(&prefs[it], 1, pat, sizeof pat);
		shown[it][1] = font_open(ui_display(), pat);
	}
	if (!shown[it][1])
		shown[it][1] = shown[it][0];
}

static BFont *pf(int it, int bold)
{
	BFont *f = shown[it][bold];
	return f ? f : ui_font(bold);
}

/* a little desktop: a window behind, one in front with a menu bar and text, an icon with its name */
static void draw_preview(Widget *w, Surface *s)
{
	Drawable pm = s->pm;
	int x = w->x, y = w->y, ww = w->w, wh = w->h;
	fill(pm, x, y, ww, wh, C_DESKTOP);
	bevel(pm, x, y, ww, wh, BEVEL_SUNKEN);
	BFont *tf = pf(FP_TITLE, 0), *mf = pf(FP_MENU, 0), *wf = pf(FP_WINDOW, 0), *icf = pf(FP_ICON, 0);
	int th = font_height(tf) + 4;
	th = th < 18 ? 18 : th;
	/* the window behind */
	int bx = x + 14, by = y + 12, bw = ww - 120, bh = 70;
	fill(pm, bx, by, bw, bh, C_FACE);
	bevel(pm, bx, by, bw, bh, BEVEL_WINDOW);
	gradient(s, bx + 3, by + 3, bw - 6, th, C_INACTIVE1, C_INACTIVE2, 0);
	font_draw_fit(tf, s, bx + 6, by + 3 + (th - font_height(tf)) / 2 + font_ascent(tf), bw - 12, C_INCAPTEXT,
	              _("Inactive Window"));
	/* the one in front */
	int fx = x + 30, fy = by + th + 16, fw = ww - 120, fh = wh - (fy - y) - 12;
	fill(pm, fx, fy, fw, fh, C_FACE);
	bevel(pm, fx, fy, fw, fh, BEVEL_WINDOW);
	gradient(s, fx + 3, fy + 3, fw - 6, th, C_ACTIVE1, C_ACTIVE2, 0);
	font_draw_fit(tf, s, fx + 6, fy + 3 + (th - font_height(tf)) / 2 + font_ascent(tf), fw - 12, C_CAPTEXT,
	              _("Active Window"));
	int my = fy + 3 + th + 1, mh = font_height(mf) + 6;
	mh = mh < 19 ? 19 : mh;
	const char *mi[3] = {_("Normal"), _("Disabled"), _("Selected")};
	int mx = fx + 6;
	for (int i = 0; i < 3; i++) {
		int tw = font_width(mf, mi[i], -1) + 12;
		if (mx + tw > fx + fw - 6)
			break;
		if (i == 2)
			fill(pm, mx, my, tw, mh, C_SELECT);
		RGB c = i == 1 ? C_GRAYTEXT : i == 2 ? C_SELTEXT : C_TEXT;
		if (i == 1)
			font_draw(mf, s, mx + 7, my + (mh - font_height(mf)) / 2 + font_ascent(mf), C_HILIGHT, mi[i], -1);
		font_draw(mf, s, mx + 6, my + (mh - font_height(mf)) / 2 + font_ascent(mf) - (i == 1), c, mi[i], -1);
		mx += tw;
	}
	int ty = my + mh + 2, tbh = fy + fh - 6 - ty;
	if (tbh > 8) {
		fill(pm, fx + 6, ty, fw - 12, tbh, C_WINDOW);
		bevel(pm, fx + 6, ty, fw - 12, tbh, BEVEL_SUNKEN);
		font_draw_fit(wf, s, fx + 10, ty + 4 + font_ascent(wf), fw - 20, C_TEXT, _("Window Text"));
		if (tbh > 2 * font_height(wf) + 8)
			font_draw_fit(pf(FP_WINDOW, 1), s, fx + 10, ty + 4 + font_height(wf) + 2 + font_ascent(wf), fw - 20, C_TEXT,
			              _("Bold Text"));
	}
	/* an icon, its name under it */
	int ix = x + ww - 70;
	Picture p = icons_lookup("computer", 32);
	if (p)
		icons_draw(s, p, ix + 19, y + 24, 32);
	const char *nm = _("My Computer");   /* (two lines where it's long, as the desktop has it) */
	const char *sp = font_width(icf, nm, -1) > 66 ? strrchr(nm, ' ') : NULL;
	for (int k = 0; k < (sp ? 2 : 1); k++) {
		const char *t = k ? sp + 1 : nm;
		int len = sp && !k ? (int)(sp - nm) : -1;
		int nw = font_width(icf, t, len);
		nw = nw > 66 ? 66 : nw;
		int by = y + 24 + 32 + 3 + k * font_height(icf) + font_ascent(icf);
		if (len < 0)
			font_draw_fit(icf, s, ix + (70 - nw) / 2, by, 66, (RGB){255, 255, 255}, t);
		else
			font_draw(icf, s, ix + (70 - nw) / 2, by, (RGB){255, 255, 255}, t, len);
	}
}

/* the boxes as the chosen item has it */
static void show_item(void)
{
	FontPref *p = &prefs[cur_item];
	int fi = -1;
	for (int i = 0; i < nfams && fi < 0; i++)
		if (!strcmp(fams[i], p->family))
			fi = i;
	if (fi < 0) {   /* (a family that isn't installed: listed as it's set, so it's what's shown) */
		char **nf = realloc(fams, (size_t)(nfams + 1) * sizeof *nf);
		if (nf && (nf[nfams] = strdup(p->family)))
			fams = nf, fi = nfams++;
		else if (nf)
			fams = nf;
		ui_set_items(fam_c, (const char **)fams, nfams);
	}
	fam_c->value = fi;
	char txt[16][8];
	const char *items[16];
	nsizes = 0;
	int si = 0;
	for (int pt = fontpref_min(cur_item); pt <= fontpref_max(cur_item) && nsizes < 16; pt++) {
		snprintf(txt[nsizes], sizeof txt[nsizes], "%d", pt);
		items[nsizes] = txt[nsizes];
		if (pt == p->size)
			si = nsizes;
		sizes[nsizes++] = pt;
	}
	ui_set_items(size_c, items, nsizes);
	size_c->value = si;
	bold_chk->value = p->bold;
	bold_chk->disabled = cur_item != FP_TITLE;
	if (cur_item != FP_TITLE)
		bold_chk->value = 0;
	ui_redraw(dlg);
}

static void item_chosen(Widget *w)
{
	cur_item = w->value >= 0 && w->value < FP_COUNT ? w->value : 0;
	show_item();
}

static void font_chosen(Widget *w)
{
	(void)w;
	FontPref *p = &prefs[cur_item];
	if (fam_c->value >= 0 && fam_c->value < nfams)
		snprintf(p->family, sizeof p->family, "%s", fams[fam_c->value]);
	if (size_c->value >= 0 && size_c->value < nsizes)
		p->size = sizes[size_c->value];
	if (cur_item == FP_TITLE)
		p->bold = bold_chk->value;
	open_font(cur_item);
	ui_redraw(dlg);
}

static void defaults_clicked(Widget *w)
{
	(void)w;
	for (int i = 0; i < FP_COUNT; i++) {
		snprintf(prefs[i].family, sizeof prefs[i].family, "%s", FP_FAMILY);
		prefs[i].size = FP_SIZE;
		prefs[i].bold = i == FP_TITLE;
		open_font(i);
	}
	show_item();
}

static void ok_clicked(Widget *w)
{
	(void)w;
	char path[1024], k[48];
	Config *c = cpl_deskpad_config(path, sizeof path);
	for (int i = 0; i < FP_COUNT; i++) {
		int deflt = !strcmp(prefs[i].family, FP_FAMILY) && prefs[i].size == FP_SIZE;
		snprintf(k, sizeof k, "font_%s", fontpref_key(i));
		if (deflt)   /* (as it comes: not written, so a later default is followed) */
			config_unset(c, "appearance", k);
		else
			config_set(c, "appearance", k, prefs[i].family);
		snprintf(k, sizeof k, "font_%s_size", fontpref_key(i));
		if (deflt)
			config_unset(c, "appearance", k);
		else
			config_set_int(c, "appearance", k, prefs[i].size);
	}
	if (prefs[FP_TITLE].bold)
		config_unset(c, "appearance", "font_title_bold");
	else
		config_set_bool(c, "appearance", "font_title_bold", 0);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok) {
		ui_message(_("Advanced Appearance"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be "
		                                       "written to."));
		return;
	}
	ui_deskpad_command("reload");
	ui_close(dlg);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	close_fonts();
	dlg = NULL;
}

void winfonts_dialog(UiWindow *owner)
{
	if (dlg) {
		XRaiseWindow(ui_display(), dlg->xwin);
		return;
	}
	if (!fams)
		nfams = fontpref_families(&fams);   /* (its own list: it's added to) */
	for (int i = 0; i < FP_COUNT; i++)
		fontpref_get(i, &prefs[i]);
	int W = 420, x = 12, w = W - 24;
	const char *il = _("Item:"), *fl = _("Font:"), *sl = _("Size:");
	int lw = ui_text_w(il, 0), t;
	lw = (t = ui_text_w(fl, 0)) > lw ? t : lw;
	lw += 8;
	int H = 12 + 150 + 12 + 28 + 28 + 26 + 48 + 8 + 35;
	dlg = ui_window(_("Advanced Appearance"), W, H, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	XSetTransientForHint(ui_display(), dlg->xwin, owner->xwin);
	ui_window_icon_named(dlg, "preferences-desktop-display");
	int y = 12;
	preview = ui_add(dlg, UI_CUSTOM, x, y, w, 150, "");
	preview->draw = draw_preview;
	y += 150 + 12;
	ui_add(dlg, UI_LABEL, x, y + 4, lw, 16, il);
	item_c = ui_add(dlg, UI_COMBO, x + lw, y, w - lw, 21, "");
	const char *items[FP_COUNT] = {_("Window text"), _("Title bars"), _("Menus"), _("Icons")};
	ui_set_items(item_c, items, FP_COUNT);
	item_c->value = cur_item = FP_TITLE;
	item_c->on_change = item_chosen;
	y += 28;
	int sw = ui_text_w(sl, 0) + 8, szw = 56;
	ui_add(dlg, UI_LABEL, x, y + 4, lw, 16, fl);
	fam_c = ui_add(dlg, UI_COMBO, x + lw, y, w - lw - sw - szw - 8, 21, "");
	ui_set_items(fam_c, (const char **)fams, nfams);
	fam_c->on_change = font_chosen;
	ui_add(dlg, UI_LABEL, x + w - szw - sw, y + 4, sw, 16, sl);
	size_c = ui_add(dlg, UI_COMBO, x + w - szw, y, szw, 21, "");
	size_c->on_change = font_chosen;
	y += 28;
	bold_chk = ui_add(dlg, UI_CHECK, x + lw, y, w - lw, 18, _("Bold"));
	bold_chk->on_change = font_chosen;
	y += 26;
	ui_add(dlg, UI_LABEL, x, y, w, 44,
	       _("Deskpad's title bars and menus change at once; programs use the new fonts when they're next started. "
	         "For bigger text everywhere, use the text size in Accessibility Options."));
	y += 48;
	const char *dl = _("Default");
	int dw = ui_text_w(dl, 0) + 20;
	dw = dw < 75 ? 75 : dw;
	Widget *d = ui_add(dlg, UI_BUTTON, x, H - 35, dw, 23, dl);
	d->on_change = defaults_clicked;
	Widget *ok = ui_add(dlg, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = ok_clicked;
	Widget *ca = ui_add(dlg, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	ca->is_cancel = 1;
	ca->on_change = cancel_clicked;
	for (int i = 0; i < FP_COUNT; i++)
		open_font(i);
	show_item();
	ui_show(dlg);
}
