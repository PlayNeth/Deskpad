/* A mouse's own settings (Mouse Properties > Hardware > Settings), kept in the mouse itself, for every one libratbag knows
 * (common/ratbag.c), with what it says it can do:
 *   General:      the mouse and its profile, the polling rate, the buttons' debounce, angle snapping
 *   Sensitivity:  its DPI stages: each one's DPI, which is in use, which is when it's turned on
 *   Buttons:      what each button does (another button, the wheel, DPI..., keys)
 *   Lighting:     each light's effect, colour, brightness and speed
 * What's changed is changed here (`mice`), and sent and written to the mouse by OK or Apply. */
#define _GNU_SOURCE
#include "cpl.h"
#include "font.h"
#include "icons.h"
#include "ratbag.h"

#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { P_GENERAL, P_STAGES, P_BUTTONS, P_LIGHTS };
#define LOGITECH "046d"

static UiSheet *sheet;
static RbMice *mice;            /* (as they're being changed) */
static RbDevice *was;           /* (each as it was read, and since as it was saved) */
static RbDevice *now;           /* (the mouse shown) */
static int cur, prof;           /* (which it is, and which of its profiles) */
static Widget *dev_c, *dev_l, *prof_c, *rate_c, *debounce_c, *snap_c, *row_l[3], *kept_l;
static Widget *use_r[RB_STAGES], *first_r[RB_STAGES], *dpi_e[RB_STAGES], *on_c[RB_STAGES], *stage_l[RB_STAGES], *range_l;
static Widget *btn_list, *does_c, *led_c, *mode_c, *color_w, *hex_e, *bright_t, *bright_l, *speed_t, *speed_l, *all_c, *led_note, *light_l[5];
static Widget *status_l;
static UiWindow *keys_win;
static RbMap keys_map;

static RbProfile *P(void) { return &now->profile[prof]; }

static void touched(void)
{
	ui_set_text(status_l, "");
	ui_sheet_changed(sheet);
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, sheet->tabs, page);
	return w;
}

static Widget *label(int page, int x, int y, int w, const char *t)
{
	return on(ui_add(sheet->win, UI_LABEL, x, y, w, ui_label_h(t, w), t), page);
}

/* ---------- General ---------- */

static void show_all(void);

static void device_chosen(Widget *w)
{
	if (w->value < 0 || w->value == cur)
		return;
	cur = w->value;
	now = &mice->dev[cur];
	prof = 0;
	for (int i = 0; i < now->nprofiles; i++)
		if (now->profile[i].active)
			prof = i;
	show_all();
}

/* the profiles that can be used: those turned on (all of them when none says it is) */
static int usable(int *list)
{
	int n = 0;
	for (int i = 0; i < now->nprofiles; i++)
		if (!now->profile[i].off)
			list[n++] = i;
	for (int i = 0; !n && i < now->nprofiles; i++)
		list[i] = i;
	return n ? n : now->nprofiles;
}

static void profile_chosen(Widget *w)
{
	int list[RB_PROFILES], n = usable(list);
	if (w->value < 0 || w->value >= n)
		return;
	prof = list[w->value];
	for (int i = 0; i < now->nprofiles; i++)
		now->profile[i].active = i == prof;
	show_all();
	touched();
}

static void general_changed(Widget *w)
{
	RbProfile *p = P();
	if (w == rate_c && w->value >= 0 && w->value < p->nrates)
		p->rate = p->rates[w->value];
	else if (w == debounce_c && w->value >= 0 && w->value < p->ndebounces)
		p->debounce = (int)p->debounces[w->value];
	else if (w == snap_c)
		p->snapping = w->value;
	touched();
}

static void general_show(void)
{
	RbProfile *p = P();
	char text[RB_PROFILES > 24 ? RB_PROFILES : 24][80];
	const char *items[24];
	int list[RB_PROFILES], n = usable(list);
	for (int i = 0; i < n; i++) {
		const RbProfile *q = &now->profile[list[i]];
		if (*q->name)
			snprintf(text[i], sizeof text[i], "%s", q->name);
		else
			snprintf(text[i], sizeof text[i], _("Profile %d"), list[i] + 1);
		items[i] = text[i];
		if (list[i] == prof)
			prof_c->value = i;
	}
	int at = prof_c->value;
	ui_set_items(prof_c, items, n);
	prof_c->value = at;
	prof_c->hidden = n < 2;
	at = -1;
	for (int i = 0; i < p->nrates; i++) {
		char ms[16];
		snprintf(ms, sizeof ms, "%g", p->rates[i] ? 1000.0 / p->rates[i] : 0);
		snprintf(text[i], sizeof text[i], _("%u Hz (every %s ms)"), p->rates[i], ms);
		items[i] = text[i];
		if (p->rates[i] == p->rate)
			at = i;
	}
	ui_set_items(rate_c, items, p->nrates);
	rate_c->value = at;
	rate_c->hidden = !p->nrates;
	rate_c->disabled = p->nrates < 2;
	at = -1;
	for (int i = 0; i < p->ndebounces; i++) {
		snprintf(text[i], sizeof text[i], _("%u ms"), p->debounces[i]);
		items[i] = text[i];
		if ((int)p->debounces[i] == p->debounce)
			at = i;
	}
	ui_set_items(debounce_c, items, p->ndebounces);
	debounce_c->value = at;
	debounce_c->hidden = !p->ndebounces || p->debounce < 0;
	snap_c->value = p->snapping > 0;
	snap_c->hidden = p->snapping < 0;
	/* (what it hasn't got isn't shown, and the rest moves up) */
	Widget *const box[] = {prof_c, rate_c, debounce_c};
	int y = dev_c->y + 45;
	for (int i = 0; i < 3; i++) {
		row_l[i]->hidden = box[i]->hidden;
		row_l[i]->y = y + 4, box[i]->y = y;
		y += box[i]->hidden ? 0 : 30;
	}
	snap_c->y = y + 4;
	kept_l->y = y + 12 + (snap_c->hidden ? 0 : snap_c->h + 6);
	ui_set_text(dev_l, now->name);
}

static void draw_mouse(Widget *wd, Surface *s)
{
	icons_show(s, "input-mouse", wd->x, wd->y, 32);
}

static void general_page(int px, int py, int pw)
{
	UiWindow *w = sheet->win;
	on(ui_add(w, UI_CUSTOM, px, py, 32, 32, ""), P_GENERAL)->draw = draw_mouse;
	const char *names[RB_DEVICES];
	for (int i = 0; i < mice->n; i++)
		names[i] = mice->dev[i].name;
	dev_c = on(ui_add(w, UI_COMBO, px + 44, py + 5, pw - 44, 21, ""), P_GENERAL);
	ui_set_items(dev_c, names, mice->n);
	dev_c->value = cur;
	dev_c->hidden = mice->n < 2;
	dev_l = label(P_GENERAL, px + 44, py + 9, pw - 44, " ");
	dev_l->value = 1;
	dev_l->hidden = !dev_c->hidden;
	dev_c->on_change = device_chosen;
	const char *const l[] = {_("Profile:"), _("Polling rate:"), _("Button debounce:")};
	int lw = 0;
	for (int i = 0; i < 3; i++)
		lw = ui_text_w(l[i], 0) > lw ? ui_text_w(l[i], 0) : lw;
	lw += 10;
	Widget **c[] = {&prof_c, &rate_c, &debounce_c};
	for (int i = 0; i < 3; i++) {
		row_l[i] = label(P_GENERAL, px, py + 54 + i * 30, lw, l[i]);
		*c[i] = on(ui_add(w, UI_COMBO, px + lw, py + 50 + i * 30, pw - lw, 21, ""), P_GENERAL);
		(*c[i])->on_change = i ? general_changed : profile_chosen;
	}
	const char *t = _("Straighten lines that are nearly straight (angle snapping)");
	snap_c = on(ui_add(w, UI_CHECK, px, py + 146, pw, ui_check_h(t, pw), t), P_GENERAL);
	snap_c->on_change = general_changed;
	kept_l = label(P_GENERAL, px, py + 146 + snap_c->h + 14, pw,
	      _("All of these settings are kept in the mouse itself: they stay the same on any computer it's plugged into."));
}

/* ---------- Sensitivity ---------- */

static void stage_changed(Widget *w)
{
	RbProfile *p = P();
	for (int i = 0; i < p->nstages; i++) {
		RbStage *s = &p->stage[i];
		if (w == use_r[i])
			for (int k = 0; k < p->nstages; k++)
				p->stage[k].active = k == i;
		else if (w == first_r[i])
			for (int k = 0; k < p->nstages; k++)
				p->stage[k].first = k == i;
		else if (w == on_c[i]) {
			if (!w->value && (s->active || s->first)) {   /* (the one that's used stays) */
				w->value = 1;
				ui_damage(w);
				return;
			}
			s->off = !w->value;
			use_r[i]->disabled = first_r[i]->disabled = dpi_e[i]->disabled = s->off;
			ui_redraw(sheet->win);
		}
	}
	touched();
}

static void dpi_typed(Widget *w)
{
	(void)w;
	touched();
}

/* what was typed, made one the mouse has (when it's left, and before it's sent) */
static void dpi_left(Widget *w)
{
	RbProfile *p = P();
	for (int i = 0; i < p->nstages; i++)
		if (w == dpi_e[i]) {
			RbStage *s = &p->stage[i];
			long v = strtol(w->text, NULL, 10);
			if (v > 0)
				s->dpi = ratbag_nearest(s, (unsigned)(v > 1000000 ? 1000000 : v));
			char t[16];
			snprintf(t, sizeof t, "%u", s->dpi);
			ui_set_text(w, t);
		}
}

static void stages_show(void)
{
	RbProfile *p = P();
	unsigned lo = 0, hi = 0;
	for (int i = 0; i < RB_STAGES; i++) {
		const RbStage *s = &p->stage[i];
		int there = i < p->nstages;
		char t[16] = "";
		if (there) {
			snprintf(t, sizeof t, "%u", s->dpi);
			if (s->nchoices)
				lo = s->choices[0], hi = s->choices[s->nchoices - 1];
		}
		stage_l[i]->hidden = use_r[i]->hidden = first_r[i]->hidden = dpi_e[i]->hidden = !there;
		on_c[i]->hidden = !there || !s->can_off;
		use_r[i]->value = there && s->active;
		first_r[i]->value = there && s->first;
		ui_set_text(dpi_e[i], t);
		on_c[i]->value = there && !s->off;
		use_r[i]->disabled = first_r[i]->disabled = there && s->off;
		dpi_e[i]->disabled = there && (s->off || s->nchoices < 2);
	}
	char t[256] = "";
	if (hi)
		snprintf(t, sizeof t, _("Each stage can be from %u to %u DPI. A button set to change the DPI goes through the stages turned on; "
		                        "saving puts the mouse in the one in use."), lo, hi);
	ui_set_text(range_l, t);
	range_l->y = dpi_e[0]->y + p->nstages * 26 + 8;
}

static void stages_page(int px, int py, int pw)
{
	UiWindow *w = sheet->win;
	const char *const heads[] = {_("In use"), _("When turned on"), _("DPI"), _("On")};
	int x[4] = {px + 74}, y = py;
	for (int i = 0; i < 3; i++)
		x[i + 1] = x[i] + (i == 2 ? 66 : ui_text_w(heads[i], 0) + 18);
	for (int i = 0; i < 4; i++)
		label(P_STAGES, x[i], y, ui_text_w(heads[i], 0) + 4, heads[i]);
	for (int i = 0; i < RB_STAGES; i++) {
		int r = py + 22 + i * 26;
		char t[48];
		snprintf(t, sizeof t, _("Stage %d"), i + 1);
		stage_l[i] = label(P_STAGES, px, r + 3, 72, t);
		use_r[i] = on(ui_add(w, UI_RADIO, x[0], r + 2, 18, 18, ""), P_STAGES);
		first_r[i] = on(ui_add(w, UI_RADIO, x[1], r + 2, 18, 18, ""), P_STAGES);
		use_r[i]->group = 1, first_r[i]->group = 2;
		dpi_e[i] = on(ui_add(w, UI_EDIT, x[2], r, 54, 21, ""), P_STAGES);
		on_c[i] = on(ui_add(w, UI_CHECK, x[3], r + 2, 18, 18, ""), P_STAGES);
		use_r[i]->on_change = first_r[i]->on_change = on_c[i]->on_change = stage_changed;
		dpi_e[i]->on_change = dpi_typed;
		dpi_e[i]->on_blur = dpi_left;
		dpi_e[i]->on_activate = dpi_left;
	}
	range_l = on(ui_add(w, UI_LABEL, px, py + 22 + RB_STAGES * 26 + 6, pw, 58, ""), P_STAGES);
}

/* ---------- Buttons ---------- */

static const char *const specials[] = {   /* (libratbag's, from 1) */
    NULL, N_("Double-click"), N_("Wheel left"), N_("Wheel right"), N_("Wheel up"), N_("Wheel down"), N_("Free or notched wheel"),
    N_("DPI: next, going round"), N_("DPI: previous, going round"), N_("DPI: higher"), N_("DPI: lower"),
    N_("DPI: another one while held"), N_("DPI: the one when turned on"), N_("Profile: next, going round"),
    N_("Profile: previous, going round"), N_("Profile: next"), N_("Profile: previous"), N_("Second set of buttons while held"),
    N_("Show the battery's charge")};
#define NSPECIAL ((unsigned)(sizeof specials / sizeof *specials))
static const char *const clicks[] = {NULL, N_("Left click"), N_("Right click"), N_("Middle click"), N_("Back"), N_("Forward")};
#define NBUTTON 10   /* (the buttons one can be made: more than any program looks at) */

/* a key of the kernel's, by the name on this keyboard */
static void key_name(unsigned code, char *out, size_t n)
{
	static const struct { unsigned code; const char *name; } mods[] = {{29, "Ctrl"}, {97, "Ctrl"}, {42, "Shift"}, {54, "Shift"},
	                                                                   {56, "Alt"}, {100, "AltGr"}, {125, "Win"}, {126, "Win"}};
	for (size_t i = 0; i < sizeof mods / sizeof *mods; i++)
		if (mods[i].code == code) {
			snprintf(out, n, "%s", mods[i].name);
			return;
		}
	KeySym k = code < 248 ? XkbKeycodeToKeysym(ui_display(), (KeyCode)(code + 8), 0, 0) : NoSymbol;
	const char *s = k != NoSymbol ? XKeysymToString(k) : NULL;
	if (s && !strncmp(s, "XF86", 4))
		s += 4;
	snprintf(out, n, "%s", s ? s : "?");
	if (out[0] >= 'a' && out[0] <= 'z' && !out[1])
		out[0] = (char)(out[0] - 32);
}

static void map_name(const RbMap *m, char *out, size_t n)
{
	if (m->kind == RB_NONE)
		snprintf(out, n, "%s", _("Nothing"));
	else if (m->kind == RB_BUTTON && m->value >= 1 && m->value < sizeof clicks / sizeof *clicks)
		snprintf(out, n, "%s", _(clicks[m->value]));
	else if (m->kind == RB_BUTTON)
		snprintf(out, n, _("Button %d"), (int)m->value);
	else if (m->kind == RB_SPECIAL && m->value >= 1 && m->value < NSPECIAL)
		snprintf(out, n, "%s", _(specials[m->value]));
	else if (m->kind == RB_KEY || m->kind == RB_MACRO) {
		char keys[160] = "", one[48];
		size_t len = 0;
		int steps = m->kind == RB_KEY ? 1 : m->nsteps;
		for (int i = 0; i < steps && len + 50 < sizeof keys; i++) {
			if (m->kind == RB_MACRO && m->step[i][0] != RB_PRESS)
				continue;
			key_name(m->kind == RB_KEY ? m->value : m->step[i][1], one, sizeof one);
			len += (size_t)snprintf(keys + len, sizeof keys - len, "%s%s", len ? "+" : "", one);
		}
		snprintf(out, n, _("Keys: %s"), keys);
	} else
		snprintf(out, n, "%s", _("Something else"));
}

static RbMap offers[NBUTTON + 32];   /* (what the box under the list offers, as listed) */
static int noffers, keys_at;

static void offers_show(void)
{
	RbProfile *p = P();
	int i = btn_list->value;
	noffers = 0;
	keys_at = -1;
	does_c->disabled = i < 0 || i >= p->nbuttons;
	static char text[NBUTTON + 34][192];
	const char *items[NBUTTON + 34];
	int at = -1, n = 0;
	if (!does_c->disabled) {
		const RbButton *b = &p->button[i];
		for (unsigned k = 1; k <= NBUTTON && b->kinds & 1u << RB_BUTTON; k++)
			offers[noffers++] = (RbMap){.kind = RB_BUTTON, .value = k};
		for (unsigned k = 1; k < NSPECIAL && b->kinds & 1u << RB_SPECIAL; k++)
			offers[noffers++] = (RbMap){.kind = RB_SPECIAL, .value = k};
		if (b->kinds & 1u << RB_NONE)
			offers[noffers++] = (RbMap){.kind = RB_NONE};
		for (int k = 0; k < noffers && at < 0; k++)
			if (offers[k].kind == b->map.kind && (b->map.kind == RB_NONE || offers[k].value == b->map.value))
				at = k;
		if (at < 0)   /* (keys, or something not known: kept, and listed as it is) */
			offers[at = noffers++] = b->map;
		for (n = 0; n < noffers; n++)
			map_name(&offers[n], text[n], sizeof text[n]), items[n] = text[n];
		if (b->kinds & (1u << RB_MACRO | 1u << RB_KEY))
			items[keys_at = n++] = _("Keys...");
	}
	ui_set_items(does_c, items, n);
	does_c->value = at;
	ui_damage(does_c);
}

static void buttons_show(void)
{
	RbProfile *p = P();
	static char text[RB_BUTTONS][256];
	const char *items[RB_BUTTONS];
	int keep = btn_list->value, top = btn_list->scroll;
	for (int i = 0; i < p->nbuttons; i++) {
		char name[192], num[64];
		map_name(&p->button[i].map, name, sizeof name);
		snprintf(num, sizeof num, _("Button %d"), i + 1);
		snprintf(text[i], sizeof text[i], "%s\t%s", num, name);
		items[i] = text[i];
	}
	ui_set_items(btn_list, items, p->nbuttons);
	btn_list->value = p->nbuttons ? keep >= 0 && keep < p->nbuttons ? keep : 0 : -1;
	btn_list->scroll = top;
	offers_show();
}

static void button_set(const RbMap *m)
{
	RbProfile *p = P();
	int i = btn_list->value, lefts = 0;
	if (i < 0 || i >= p->nbuttons)
		return;
	RbMap was = p->button[i].map;
	p->button[i].map = *m;
	for (int k = 0; k < p->nbuttons; k++)
		lefts += p->button[k].map.kind == RB_BUTTON && p->button[k].map.value == 1;
	if (!lefts && was.kind == RB_BUTTON && was.value == 1) {
		p->button[i].map = was;
		ui_message(_("Mouse Properties"), _("One of the buttons has to be the left click: give it to another one first."));
	} else
		touched();
	buttons_show();
	ui_redraw(sheet->win);
}

static void keys_gone(UiWindow *uw) { (void)uw, keys_win = NULL; }
static void keys_cancel(Widget *w) { (void)w, ui_close(keys_win); }

static void keys_ok(Widget *w)
{
	(void)w;
	RbMap m = keys_map;
	ui_close(keys_win);
	if (sheet && m.kind)
		button_set(&m);
}

/* the keys pressed, as the mouse is to press them: the ones held down first */
static int keys_pressed(UiWindow *uw, KeySym sym, unsigned state)
{
	if (IsModifierKey(sym))
		return 1;
	unsigned code = XKeysymToKeycode(ui_display(), sym);
	if (code < 9)
		return 1;
	static const struct { unsigned mask, code; } mods[] = {{ControlMask, 29}, {ShiftMask, 42}, {Mod1Mask, 56}, {Mod4Mask, 125}};
	RbMap m = {.kind = RB_MACRO};
	for (int down = 1; down >= 0; down--) {
		for (int i = 0; down && i < 4; i++)
			if (state & mods[i].mask)
				m.step[m.nsteps][0] = RB_PRESS, m.step[m.nsteps++][1] = mods[i].code;
		m.step[m.nsteps][0] = down ? RB_PRESS : RB_RELEASE, m.step[m.nsteps++][1] = code - 8;
		for (int i = 3; !down && i >= 0; i--)
			if (state & mods[i].mask)
				m.step[m.nsteps][0] = RB_RELEASE, m.step[m.nsteps++][1] = mods[i].code;
	}
	const RbProfile *p = P();
	int b = btn_list->value;
	if (b >= 0 && b < p->nbuttons && !(p->button[b].kinds & 1u << RB_MACRO)) {   /* (one key at a time, this one) */
		memset(&m, 0, sizeof m);
		m.kind = RB_KEY, m.value = code - 8;
	}
	keys_map = m;
	char name[192];
	map_name(&m, name, sizeof name);
	ui_set_text(uw->data, name);
	return 1;
}

static void keys_open(void)
{
	if (keys_win)
		return;
	const char *t = _("Press the key, or the keys together, that this button is to press.");
	keys_win = ui_window(_("Keys"), 320, 140, 1);
	if (!keys_win)
		return;
	memset(&keys_map, 0, sizeof keys_map);
	ui_window_icon_named(keys_win, "input-keyboard");
	keys_win->on_destroy = keys_gone;
	keys_win->on_key = keys_pressed;
	ui_add(keys_win, UI_LABEL, 14, 14, 292, ui_label_h(t, 292), t);
	Widget *shown = ui_add(keys_win, UI_LABEL, 14, 62, 292, 16, _("(nothing yet)"));
	shown->value = 1;
	keys_win->data = shown;
	Widget *ok = ui_add(keys_win, UI_BUTTON, 320 - 14 - 75 * 2 - 6, 106, 75, 23, _("OK"));
	Widget *no = ui_add(keys_win, UI_BUTTON, 320 - 14 - 75, 106, 75, 23, _("Cancel"));
	ok->on_change = keys_ok;
	no->on_change = keys_cancel;
	XSetTransientForHint(ui_display(), keys_win->xwin, sheet->win->xwin);
	ui_show(keys_win);
}

static void does_chosen(Widget *w)
{
	if (w->value >= 0 && w->value == keys_at) {
		offers_show();   /* (as it was, until there are keys) */
		keys_open();
	} else if (w->value >= 0 && w->value < noffers) {
		RbMap m = offers[w->value];
		button_set(&m);
	}
}

static void button_chosen(Widget *w)
{
	(void)w;
	offers_show();
}

static void buttons_page(int px, int py, int pw, int ph)
{
	UiWindow *w = sheet->win;
	btn_list = on(ui_add(w, UI_LIST, px, py, pw, ph - 34, ""), P_BUTTONS);
	btn_list->view = UI_VIEW_DETAILS;
	btn_list->full_row = 1;
	btn_list->sort_col = -1;
	const char *const cols[] = {_("Button"), _("What it does")};
	const int widths[] = {110, pw - 130}, right[] = {0, 0};
	ui_list_columns(btn_list, cols, widths, right, 2);
	btn_list->value = 0;
	btn_list->on_change = button_chosen;
	const char *l = _("Change it to:");
	int lw = ui_text_w(l, 0) + 8;
	label(P_BUTTONS, px, py + ph - 21, lw, l);
	does_c = on(ui_add(w, UI_COMBO, px + lw, py + ph - 25, pw - lw, 21, ""), P_BUTTONS);
	does_c->on_change = does_chosen;
}

/* ---------- Lighting ---------- */

static const char *const modes[] = {N_("Off"), N_("Steady"), N_("Going through the colors"), N_("Breathing")};
static int led;

static void led_show(void);

/* the light chosen changed (all of them, when they're kept the same: what each can) */
static void led_apply(void)
{
	RbProfile *p = P();
	const RbLed *a = &p->led[led];
	for (int i = 0; all_c->value && i < p->nleds; i++) {
		RbLed *b = &p->led[i];
		if (a->mode < 32 && b->modes & 1u << a->mode)
			b->mode = a->mode;
		if (b->depth)
			memcpy(b->rgb, a->rgb, 3);
		b->bright = a->bright, b->ms = a->ms;
	}
	touched();
}

static void led_chosen(Widget *w)
{
	led = w->value < 0 ? 0 : w->value;
	led_show();
	ui_redraw(sheet->win);
}

static int mode_list[8], nmodes;

static void led_changed(Widget *w)
{
	RbProfile *p = P();
	if (led >= p->nleds)
		return;
	RbLed *d = &p->led[led];
	if (w == mode_c && w->value >= 0 && w->value < nmodes)
		d->mode = (unsigned)mode_list[w->value];
	else if (w == bright_t)
		d->bright = (unsigned)(w->value * 255 / 100);
	else if (w == speed_t)
		d->ms = (unsigned)w->value * 500;
	else if (w == hex_e) {
		unsigned r, g, b;
		if (sscanf(w->text + (*w->text == '#'), "%2x%2x%2x", &r, &g, &b) != 3 || strlen(w->text + (*w->text == '#')) != 6)
			return;   /* (not all typed yet) */
		d->rgb[0] = (unsigned char)r, d->rgb[1] = (unsigned char)g, d->rgb[2] = (unsigned char)b;
		ui_damage(color_w);
		led_apply();
		return;
	}
	led_apply();
	led_show();
	ui_redraw(sheet->win);
}

#define SWATCH 34   /* (the colour as it is, beside the field they're picked from) */

/* the field's colour at x, y of w x h: every hue across, from white at the top through the full colour to black */
static RGB field_color(int x, int y, int w, int h)
{
	double hue = 6.0 * x / (w > 1 ? w - 1 : 1), v = (double)y / (h > 1 ? h - 1 : 1);
	double c[3] = {fabs(hue - 3) - 1, 2 - fabs(hue - 2), 2 - fabs(hue - 4)};
	unsigned char o[3];
	for (int i = 0; i < 3; i++) {
		double k = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
		k = v < 0.5 ? 1 - (1 - k) * v * 2 : k * (1 - v) * 2;
		o[i] = (unsigned char)(k * 255 + 0.5);
	}
	return (RGB){o[0], o[1], o[2]};
}

static void draw_colors(Widget *wd, Surface *s)
{
	const RbProfile *p = P();
	const RbLed *d = led < p->nleds ? &p->led[led] : NULL;
	int fw = wd->w - SWATCH - 10;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	for (int k = 0; k < 2; k++)
		bevel(s->pm, k ? wd->x + fw + 10 : wd->x, wd->y, k ? SWATCH : fw, k ? SWATCH : wd->h, BEVEL_SUNKEN);
	if (!d || wd->disabled)
		return;
	const int cell = 4;
	for (int y = 2; y < wd->h - 2; y += cell)
		for (int x = 2; x < fw - 2; x += cell)
			fill(s->pm, wd->x + x, wd->y + y, x + cell > fw - 2 ? fw - 2 - x : cell, y + cell > wd->h - 2 ? wd->h - 2 - y : cell,
			     field_color(x - 2, y - 2, fw - 4, wd->h - 4));
	fill(s->pm, wd->x + fw + 12, wd->y + 2, SWATCH - 4, SWATCH - 4, (RGB){d->rgb[0], d->rgb[1], d->rgb[2]});
}

static int color_event(Widget *wd, XEvent *e)
{
	RbProfile *p = P();
	int x, y, fw = wd->w - SWATCH - 10;
	if (e->type == ButtonPress && e->xbutton.button == Button1)
		x = e->xbutton.x, y = e->xbutton.y;
	else if (e->type == MotionNotify && e->xmotion.state & Button1Mask)
		x = e->xmotion.x, y = e->xmotion.y;
	else
		return 0;
	if (wd->disabled || led >= p->nleds || (e->type == ButtonPress && x - wd->x >= fw))
		return 0;
	x -= wd->x + 2, y -= wd->y + 2;
	x = x < 0 ? 0 : x > fw - 5 ? fw - 5 : x, y = y < 0 ? 0 : y > wd->h - 5 ? wd->h - 5 : y;
	RGB c = field_color(x, y, fw - 4, wd->h - 4);
	RbLed *d = &p->led[led];
	d->rgb[0] = c.r, d->rgb[1] = c.g, d->rgb[2] = c.b;
	for (int i = 0; d->depth == 1 && i < 3; i++)
		d->rgb[i] = d->rgb[i] > 127 ? 255 : 0;
	char t[16];
	snprintf(t, sizeof t, "#%02X%02X%02X", d->rgb[0], d->rgb[1], d->rgb[2]);
	ui_set_text(hex_e, t);
	ui_damage(hex_e);
	ui_damage(wd);
	led_apply();
	return 1;
}

static void led_show(void)
{
	RbProfile *p = P();
	char text[RB_LEDS][64];
	const char *items[RB_LEDS];
	if (led >= p->nleds)
		led = 0;
	for (int i = 0; i < p->nleds; i++)
		snprintf(text[i], sizeof text[i], _("Light %d"), i + 1), items[i] = text[i];
	ui_set_items(led_c, items, p->nleds);
	led_c->value = p->nleds ? led : -1;
	led_c->disabled = p->nleds < 2;
	all_c->disabled = p->nleds < 2;
	const RbLed none = {0}, *d = p->nleds ? &p->led[led] : &none;
	const char *names[8];
	int at = -1;
	nmodes = 0;
	for (int i = 0; i < 4; i++)
		if (d->modes & 1u << i) {
			if (d->mode == (unsigned)i)
				at = nmodes;
			names[nmodes] = _(modes[i]);
			mode_list[nmodes++] = i;
		}
	ui_set_items(mode_c, names, nmodes);
	mode_c->value = at;
	mode_c->disabled = nmodes < 2;
	int colored = d->depth && (d->mode == RB_LED_ON || d->mode == RB_LED_BREATHING);
	int moving = d->mode == RB_LED_CYCLE || d->mode == RB_LED_BREATHING;
	/* (Logitech's mice keep a brightness for the moving effects alone: set for a steady light, it's lost on saving) */
	int dim = d->mode != RB_LED_OFF && !(d->mode == RB_LED_ON && !strncmp(now->model, "usb:" LOGITECH, 8));
	color_w->disabled = hex_e->disabled = !colored;
	bright_t->hidden = light_l[3]->hidden = !p->nleds || !dim;
	speed_t->hidden = light_l[4]->hidden = !moving;
	bright_t->value = (int)(d->bright * 100 + 127) / 255 / 5 * 5;
	speed_t->value = d->ms < 500 ? 1 : d->ms > 10000 ? 20 : (int)(d->ms + 250) / 500;
	char t[32];
	snprintf(t, sizeof t, "#%02X%02X%02X", d->rgb[0], d->rgb[1], d->rgb[2]);
	ui_set_text(hex_e, colored ? t : "");
	snprintf(t, sizeof t, "%d%%", bright_t->value);
	ui_set_text(bright_l, dim ? t : "");
	char secs[16];
	snprintf(secs, sizeof secs, "%d%s%d", speed_t->value / 2, i18n_radix(), speed_t->value % 2 * 5);
	snprintf(t, sizeof t, _("%s s"), secs);
	ui_set_text(speed_l, moving ? t : "");
	ui_set_text(led_note, !p->nleds ? _("This mouse has no lights that can be changed.") :
	                      d->mode == RB_LED_ON && !dim ? _("A steady light has no brightness of its own on this mouse: a darker color makes it dimmer.") : "");
}

static void lights_page(int px, int py, int pw)
{
	UiWindow *w = sheet->win;
	const char *const l[] = {_("Light:"), _("Effect:"), _("Color:"), _("Brightness:"), _("Each round takes:")};
	int lw = 0;
	for (int i = 0; i < 5; i++)
		lw = ui_text_w(l[i], 0) > lw ? ui_text_w(l[i], 0) : lw;
	lw += 10;
	const int y[] = {0, 56, 88, 212, 244};
	for (int i = 0; i < 5; i++)
		light_l[i] = label(P_LIGHTS, px, py + y[i] + 4, lw, l[i]);
	int x = px + lw, cw = pw - lw;
	led_c = on(ui_add(w, UI_COMBO, x, py, cw, 21, ""), P_LIGHTS);
	all_c = on(ui_add(w, UI_CHECK, x, py + 27, cw, 18, _("The same for every light")), P_LIGHTS);
	mode_c = on(ui_add(w, UI_COMBO, x, py + y[1], cw, 21, ""), P_LIGHTS);
	color_w = on(ui_add(w, UI_CUSTOM, x, py + y[2], cw, 84, ""), P_LIGHTS);
	color_w->draw = draw_colors;
	color_w->event = color_event;
	color_w->keep_ltr = 1;
	hex_e = on(ui_add(w, UI_EDIT, x, py + y[2] + 90, 72, 21, ""), P_LIGHTS);
	bright_t = on(ui_add(w, UI_TRACKBAR, x - 4, py + y[3], cw - 40, 28, ""), P_LIGHTS);
	bright_t->min = 0, bright_t->max = 100, bright_t->step = 5;
	bright_l = on(ui_add(w, UI_LABEL, x + cw - 36, py + y[3] + 4, 40, 16, ""), P_LIGHTS);
	speed_t = on(ui_add(w, UI_TRACKBAR, x - 4, py + y[4], cw - 40, 28, ""), P_LIGHTS);
	speed_t->min = 1, speed_t->max = 20, speed_t->step = 1;
	speed_l = on(ui_add(w, UI_LABEL, x + cw - 36, py + y[4] + 4, 40, 16, ""), P_LIGHTS);
	led_note = on(ui_add(w, UI_LABEL, px, py + 280, pw, 44, ""), P_LIGHTS);
	led_c->on_change = led_chosen;
	mode_c->on_change = bright_t->on_change = speed_t->on_change = hex_e->on_change = all_c->on_change = led_changed;
}

/* ---------- the sheet ---------- */

static void show_all(void)
{
	const RbProfile *p = P();
	all_c->value = p->nleds > 1;   /* (kept the same when they are) */
	for (int i = 1; i < p->nleds; i++) {
		const RbLed *a = &p->led[0], *b = &p->led[i];
		if (a->mode != b->mode || memcmp(a->rgb, b->rgb, 3) || a->bright != b->bright || a->ms != b->ms)
			all_c->value = 0;
	}
	general_show();
	stages_show();
	buttons_show();
	led_show();
	ui_redraw(sheet->win);
}

static void saved(const char *error, void *arg)
{
	(void)arg;
	if (sheet) {
		ui_set_text(status_l, error ? "" : _("Saved in the mouse."));
		ui_redraw(sheet->win);
	}
	if (error) {
		char t[512];
		snprintf(t, sizeof t, _("The mouse didn't take every setting.\n%s"), error);
		ui_message(_("Mouse Properties"), t);
	}
}

static void apply(UiWindow *uw)
{
	(void)uw;
	for (int i = 0; i < P()->nstages; i++)
		dpi_left(dpi_e[i]);
	ui_set_text(status_l, _("Saving in the mouse..."));
	for (int i = 0; i < mice->n; i++) {   /* (nothing's sent to one that's as it was) */
		ratbag_save(&was[i], &mice->dev[i], saved, NULL);
		was[i] = mice->dev[i];   /* (the lists of DPIs are the same ones) */
	}
}

static void gone(UiWindow *uw)
{
	(void)uw;
	if (keys_win)
		ui_close(keys_win);
	sheet = NULL;
	ratbag_free(mice);
	free(was);
	mice = NULL, was = now = NULL;
}

void mousedev_open(RbMice *found)
{
	if (sheet) {
		ratbag_free(found);
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("General"), _("Sensitivity"), _("Buttons"), _("Lighting")};
	was = malloc((size_t)found->n * sizeof *was);
	sheet = was ? ui_sheet(_("Mouse Settings"), tabs, 4, 400, 460, apply) : NULL;
	if (!sheet) {
		free(was);
		was = NULL;
		ratbag_free(found);
		return;
	}
	mice = found;
	memcpy(was, found->dev, (size_t)found->n * sizeof *was);
	sheet->win->on_destroy = gone;
	ui_window_icon_named(sheet->win, "input-mouse");
	cur = -1, led = 0;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	general_page(px, py, pw);
	stages_page(px, py, pw);
	buttons_page(px, py, pw, ph);
	lights_page(px, py, pw);
	status_l = ui_add(sheet->win, UI_LABEL, 12, sheet->ok->y + 4, sheet->ok->x - 20, 16, "");
	dev_c->value = 0;
	device_chosen(dev_c);
	sheet->win->focus = sheet->tabs;
	ui_show(sheet->win);
}
