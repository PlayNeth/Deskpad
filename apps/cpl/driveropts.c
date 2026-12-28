/* 3D Graphics > Advanced: the options the OpenGL driver says it has (Mesa's "driconf"), under its own headings, with what
 * the profile sets of them. The driver's asked in another process (common/drvopts.h), as the page is first opened.
 * RADV's and ANV's (Vulkan) aren't offered: those drivers can't be asked, and their options' names come and go from one
 * version of Mesa to the next, so nothing could say which of them do anything here. */
#define _GNU_SOURCE
#include "driveropts.h"
#include "cpl.h"
#include "drvopts.h"
#include "job.h"
#include "util.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ANSWER_MS 8000   /* (the helper gives up by itself before) */

/* what some of them do, for people (Mesa's descriptions are in English, for programmers) */
static const struct { const char *name, *text; } said[] = {
	{"mesa_glthread_driver", N_("OpenGL's work done in a thread of its own: faster in many games")},
	{"mesa_no_error", N_("No checks for a program's own errors: a little faster, but one that makes errors may crash")},
	{"allow_higher_compat_version", N_("Newer OpenGL versions (3.1 and later) for programs that ask for them with the old functions too")},
	{"force_compat_profile", N_("The old OpenGL functions kept for every program, even with a newer version")},
	{"force_glsl_version", N_("The shading language version for shaders that don't say theirs (130, 330...; 0: as usual)")},
	{"force_gl_vendor", N_("The card's maker, as told to programs")},
	{"force_gl_renderer", N_("The card's name, as told to programs")},
	{"override_vram_size", N_("The video memory told to programs, in MB (-1: what there is)")},
	{"glsl_zero_init", N_("Shader variables a program forgot to set start at zero: may cure flicker and garbage")},
	{"radeonsi_zerovram", N_("Video memory cleared before it's used: may cure garbage on the screen")},
	{"pp_jimenezmlaa", N_("Edges smoothed after each frame (0: off; 8: the usual quality)")},
};
static const char *const section_names[] = {N_("Debugging"), N_("Performance"), N_("Image Quality"), N_("Miscellaneous")};

typedef struct { int head, opt; const char *name; } Row;   /* (opt -1: one the driver doesn't have, by its name) */

static UiSheet *sheet;
static int page;
static GameSettings *set;
static DrvOptions drv;
static int asked, answered, opening;   /* (opening: which time the sheet's been opened, for an answer that comes late) */
static Job *job;
static Row *rows;
static char *heads, chosen[DRV_NAME];
static int nrows, filling;
static Widget *driver_l, *find_l, *find_e, *list, *no_list, *desc_l, *name_l, *set_l, *combo, *edit, *range_l, *restore_b, *restore_all_b;

static const char *described(const DrvOption *o)
{
	for (size_t i = 0; i < sizeof said / sizeof *said; i++)
		if (!strcmp(said[i].name, o->name))
			return _(said[i].text);
	return o->text;
}

static const char *section_name(const char *s)
{
	for (size_t i = 0; i < sizeof section_names / sizeof *section_names; i++)
		if (!strcmp(section_names[i], s))
			return _(section_names[i]);
	return *s ? s : _("Miscellaneous");
}

/* a value as it's shown: an enum's by its words, a number without the zeros after its point */
static const char *shown(const DrvOption *o, const char *v, char *out, size_t n)
{
	if (o->type == DRV_BOOL)
		return !strcmp(v, "true") ? _("Yes") : !strcmp(v, "false") ? _("No") : v;
	for (int i = 0; i < o->nchoices; i++)
		if (!strcmp(o->choices[i].value, v))
			return o->choices[i].text;
	if (o->type != DRV_FLOAT)
		return v;
	snprintf(out, n, "%s", v);
	if (strchr(out, '.')) {
		size_t l = strlen(out);
		while (l && out[l - 1] == '0')
			out[--l] = 0;
		if (l && out[l - 1] == '.')
			out[--l] = 0;
	}
	return out;
}

/* every word typed, in one of the n texts */
static int found(const char *const *hay, int n, char words[][64], int nw)
{
	for (int w = 0; w < nw; w++) {
		int in = 0;
		for (int h = 0; h < n && !in; h++) {
			char f[1024];
			i18n_fold(hay[h], f, sizeof f);
			in = strstr(f, words[w]) != NULL;
		}
		if (!in)
			return 0;
	}
	return 1;
}

static const Row *cur_row(void)
{
	int i = list->value;
	return i >= 0 && i < nrows && !rows[i].head ? &rows[i] : NULL;
}

static void put_row(char **items, Row r, const char *text, const char *value)
{
	char t[640];
	size_t l = snprintf(t, sizeof t, "%.400s", text) < 400 ? strlen(t) : 400;
	while (l && (t[l] & 0xc0) == 0x80)   /* (not half a letter) */
		l--;
	t[l] = 0;
	if (value) {
		char v[200];
		text_whole(v, sizeof v, value, strlen(value));
		for (char *c = v; *c; c++)
			if (*c == '\t' || *c == '\n')
				*c = ' ';
		snprintf(t + l, sizeof t - l, "\t%s", v);
	}
	items[nrows] = xstrdup(t);
	heads[nrows] = (char)r.head;
	rows[nrows++] = r;
}

/* the list again: what the find box lets through, each under its heading, then those the driver doesn't have */
static void fill_list(void)
{
	char typed[256], words[8][64], buf[128];
	int nw = 0, most = drv.n + drv.nsections + set->ndrv + 1;
	i18n_fold(find_e->text, typed, sizeof typed);
	for (char *save = NULL, *w = strtok_r(typed, " ", &save); w && nw < 8; w = strtok_r(NULL, " ", &save))
		snprintf(words[nw++], sizeof words[0], "%.63s", w);
	list->heads = NULL;   /* (while the items change) */
	rows = grown(rows, (size_t)most * sizeof *rows);
	heads = grown(heads, (size_t)most);
	char **items = grown(NULL, (size_t)most * sizeof *items);
	nrows = 0;
	int sec = -1;
	for (int i = 0; i < drv.n; i++) {
		const DrvOption *o = &drv.opts[i];
		const char *head = drv.sections[o->section], *const hay[] = {o->name, o->text, described(o), head, section_name(head)};
		if (!found(hay, 5, words, nw))
			continue;
		if (o->section != sec)
			put_row(items, (Row){1, -1, NULL}, section_name(head), NULL);
		sec = o->section;
		const char *v = games_driver_option(set, o->name);
		put_row(items, (Row){0, i, o->name}, described(o), v ? shown(o, v, buf, sizeof buf) : _("Default"));
	}
	for (int i = 0, first = 1; i < set->ndrv && drv.status == DRV_OK; i++)
		if (!drv_find(&drv, set->drv[i].name) && found((const char *const *)&set->drv[i].name, 1, words, nw)) {
			if (first)
				put_row(items, (Row){1, -1, NULL}, _("Not in this driver"), NULL);
			first = 0;
			put_row(items, (Row){0, -1, set->drv[i].name}, set->drv[i].name, set->drv[i].value);
		}
	ui_list_refill(list, (const char *const *)items, nrows);
	list->heads = heads;
	int at = -1;
	for (int i = 0; i < nrows; i++) {
		free(items[i]);
		if (!rows[i].head && (at < 0 || !strcmp(rows[i].name, chosen)))
			at = i;
	}
	free(items);
	list->value = at;
	/* (those that are set may be at the end, or be all there is: Restore All Defaults works with no list too) */
	restore_all_b->disabled = !set->ndrv;
}

/* the chosen one's words, and the control for its kind */
static void show(void)
{
	const Row *r = cur_row();
	const DrvOption *o = r && r->opt >= 0 ? &drv.opts[r->opt] : NULL;
	const char *v = r ? games_driver_option(set, r->name) : NULL;
	char t[512], d[160], buf[128];
	int lists = o && (o->type == DRV_BOOL || o->nchoices);
	filling = 1;
	restore_b->disabled = !v;
	combo->hidden = !lists, edit->hidden = range_l->hidden = lists, edit->disabled = !o;
	ui_set_text(range_l, "");
	if (!o) {
		ui_set_text(desc_l, r ? _("The driver has no option with this name (Mesa may have been updated since). It isn't used; "
		                          "Restore Default takes it out of this profile.") : "");
		ui_set_text(name_l, r ? r->name : "");
		ui_set_text(edit, v ? v : "");
		filling = 0;
		return;
	}
	ui_set_text(desc_l, described(o));
	const char *def = shown(o, o->def, buf, sizeof buf);
	text_whole(d, sizeof d, def, strlen(def));
	if (*d)
		snprintf(t, sizeof t, _("%s (default: %s)"), o->name, d);
	else
		snprintf(t, sizeof t, "%s", o->name);
	ui_set_text(name_l, t);
	if (lists) {
		int n = o->type == DRV_BOOL ? 2 : o->nchoices;
		const char **items = grown(NULL, (size_t)(n + 2) * sizeof *items);
		char dt[200];
		snprintf(dt, sizeof dt, _("Default (%s)"), d);
		items[0] = dt;
		int at = 0;
		for (int i = 0; i < n; i++) {
			const char *val = o->type == DRV_BOOL ? (i ? "false" : "true") : o->choices[i].value;
			items[i + 1] = o->type == DRV_BOOL ? (i ? _("No") : _("Yes")) : o->choices[i].text;
			if (v && !strcmp(v, val))
				at = i + 1;
		}
		if (v && !at)   /* (written by hand: it's shown as it is) */
			items[at = ++n] = v;
		ui_set_items(combo, items, n + 1);
		combo->value = at;
		free(items);
	} else {
		ui_set_text(edit, v ? v : "");
		char lo[64], hi[64];
		if (o->type != DRV_STRING && o->ranged) {
			snprintf(t, sizeof t, _("From %s to %s"), shown(o, o->lo_text, lo, sizeof lo), shown(o, o->hi_text, hi, sizeof hi));
			ui_set_text(range_l, t);
		}
	}
	filling = 0;
}

/* what there is to see: the list, or why there's none */
static void arrange(void)
{
	char t[512];
	const char *why = "";
	int ok = answered && drv.status == DRV_OK;
	if (!answered)
		why = _("Asking the OpenGL driver for its options...");
	else if (drv.status == DRV_NO_EGL)
		why = _("The driver can't be asked for its options: EGL (libEGL.so.1), which comes with Mesa or libglvnd, isn't installed.");
	else if (drv.status == DRV_NO_DISPLAY)
		why = _("The driver can't be asked for its options: OpenGL (EGL) doesn't start on this display.");
	else if (drv.status == DRV_NOT_MESA) {
		snprintf(t, sizeof t, _("The OpenGL driver here (%s) isn't one of Mesa's, and it has no options to be set this way."),
		         *drv.driver ? drv.driver : "?");
		why = t;
	} else if (drv.status == DRV_NO_ANSWER)
		why = _("The OpenGL driver didn't answer: it stopped or took too long, so its options can't be shown.");
	else if (!ok)
		why = _("The OpenGL driver's answer can't be understood, so its options can't be shown.");
	ui_set_text(no_list, why);
	no_list->hidden = ok;
	Widget *const with[] = {driver_l, find_l, find_e, list, desc_l, name_l, set_l, combo, edit, range_l, restore_b};
	for (size_t i = 0; i < sizeof with / sizeof *with; i++)
		with[i]->hidden = !ok;
	if (!ok) {
		restore_all_b->disabled = !set->ndrv;
		return;
	}
	snprintf(t, sizeof t, _("Driver: %s"), drv.driver);
	ui_set_text(driver_l, t);
	fill_list();
	show();
}

static void changed(void)
{
	fill_list();
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

static void row_chosen(Widget *wd)
{
	(void)wd;
	const Row *r = cur_row();
	if (r)
		snprintf(chosen, sizeof chosen, "%s", r->name);
	show();
	ui_redraw(sheet->win);
}

static void find_typed(Widget *wd)
{
	(void)wd;
	fill_list();
	show();
	ui_redraw(sheet->win);
}

static void combo_chosen(Widget *wd)
{
	const Row *r = cur_row();
	const DrvOption *o = r && r->opt >= 0 ? &drv.opts[r->opt] : NULL;
	int i = wd->value - 1;
	if (filling || !o)
		return;
	if (i >= (o->type == DRV_BOOL ? 2 : o->nchoices))
		return;   /* (the one written by hand, there already) */
	games_set_driver_option(set, o->name, i < 0 ? NULL : o->type == DRV_BOOL ? (i ? "false" : "true") : o->choices[i].value);
	snprintf(chosen, sizeof chosen, "%s", o->name);
	restore_b->disabled = i < 0;
	changed();
}

/* what's typed, once it's something the option can have (till then it keeps what it had) */
static void edit_typed(Widget *wd)
{
	const Row *r = cur_row();
	const DrvOption *o = r && r->opt >= 0 ? &drv.opts[r->opt] : NULL;
	char v[sizeof wd->text];
	if (filling || !o)
		return;
	snprintf(v, sizeof v, "%s", wd->text);
	if (o->type != DRV_STRING) {
		char *s = trimmed(v);
		memmove(v, s, strlen(s) + 1);
		for (char *c = v; *c && o->type == DRV_FLOAT; c++)   /* (a point, as Mesa wants it, in any language) */
			if (*c == ',')
				*c = '.';
	}
	if (*v && !drv_value_ok(o, v))
		return;
	snprintf(chosen, sizeof chosen, "%s", o->name);
	games_set_driver_option(set, o->name, *v ? v : NULL);
	restore_b->disabled = !*v;
	changed();
}

static void edit_left(Widget *wd)
{
	(void)wd;
	if (sheet && !list->hidden)
		show();   /* (something it can't have goes, and what it has is there again) */
}

static void restore(Widget *wd)
{
	(void)wd;
	const Row *r = cur_row();
	if (!r)
		return;
	char name[DRV_NAME];
	snprintf(name, sizeof name, "%s", r->name);   /* (r's is the setting's own) */
	games_set_driver_option(set, name, NULL);
	changed();
	show();
}

static void restore_all(Widget *wd)
{
	(void)wd;
	games_clear_driver_options(set);
	ui_sheet_changed(sheet);
	arrange();
	ui_redraw(sheet->win);
}

/* a changed one's setting, in bold */
static int draw_setting(Widget *wd, Surface *s, int item, int col, int x, int y, int w, int h)
{
	if (col != 1 || item < 0 || item >= nrows || rows[item].head || !games_driver_option(set, rows[item].name))
		return 0;
	const char *t = strchr(wd->items[item], '\t');
	BFont *f = ui_font(1);
	font_draw_fit(f, s, x + 6, y + (h - font_height(f)) / 2 + font_ascent(f), w - 12,
	              item == wd->value && wd->win->focus == wd ? C_SELTEXT : C_TEXT, t ? t + 1 : "");
	return 1;
}

static void answer_is(const char *text)
{
	drv_free(&drv);
	drv_parse(&drv, text);
	answered = 1;
	arrange();
	ui_redraw(sheet->win);
}

static void too_long(void *arg)
{
	(void)arg;
	Job *j = job;
	job = NULL;
	job_cancel(j);
	answer_is("");
}

static void done(int ok, const char *out, void *arg)
{
	(void)ok;
	if (!job || (intptr_t)arg != opening || !sheet)
		return;   /* (given up, or the sheet's been closed) */
	job = NULL;
	ui_timer_cancel(too_long, NULL);
	answer_is(out);
}

void driver_page_opened(void)
{
	if (asked)
		return;
	asked = 1;
	char prog[PATH_MAX + 16];
	drv_helper(prog, sizeof prog);
	char **argv = grown(NULL, 3 * sizeof *argv);
	argv[0] = xstrdup(prog), argv[1] = xstrdup("--driver-options"), argv[2] = NULL;
	job = job_run(argv, NULL, NULL, 1, NULL, done, (void *)(intptr_t)++opening);
	if (job)
		ui_timer(ANSWER_MS, too_long, NULL);
	else
		answer_is("");
}

void driver_page_show(GameSettings *s)
{
	set = s;
	arrange();
}

void driver_page_forget(void)
{
	if (job) {
		Job *j = job;
		job = NULL;
		ui_timer_cancel(too_long, NULL);
		job_cancel(j);
	}
	drv_free(&drv);
	free(rows), free(heads);
	rows = NULL, heads = NULL, nrows = 0;
	asked = answered = 0;
	*chosen = 0;
	sheet = NULL, set = NULL;
}

static Widget *put(UiType type, int x, int y, int w, int h, const char *text)
{
	Widget *wd = ui_add(sheet->win, type, x, y, w, h, text);
	ui_on_page(wd, sheet->tabs, page);
	return wd;
}

void driver_page_add(UiSheet *s, int tab)
{
	int px, py, pw, ph;
	sheet = s, page = tab;
	ui_sheet_page_rect(s, &px, &py, &pw, &ph);
	char warn[512], drirc[PATH_MAX];
	int n = snprintf(warn, sizeof warn, "%s", _("The OpenGL driver's own options, for getting round problems in particular programs. A "
	                                            "wrong one can keep a program from working."));
	snprintf(drirc, sizeof drirc, "%s/.drirc", env_or("HOME", "/"));
	if (access(drirc, F_OK) == 0 && n > 0 && (size_t)n < sizeof warn)
		snprintf(warn + n, sizeof warn - (size_t)n, " %s", _("What's set here wins over ~/.drirc."));
	int y = py + 20, wh = ui_label_h(warn, pw);
	put(UI_LABEL, px, y, pw, wh, warn);
	y += wh + 6;
	int bottom = py + ph;   /* (from the foot up: the buttons, the setting, its name and description; the list has the rest) */
	int bw = imax(ui_text_w(_("Restore Default"), 0), ui_text_w(_("Restore All Defaults"), 0)) + 20;
	bw = imin(bw, (pw - 6) / 2);
	restore_all_b = put(UI_BUTTON, px + pw - bw, bottom - 23, bw, 23, _("Restore All Defaults"));
	restore_all_b->on_change = restore_all;
	restore_b = put(UI_BUTTON, px + pw - 2 * bw - 6, bottom - 23, bw, 23, _("Restore Default"));
	restore_b->on_change = restore;
	int sy = bottom - 23 - 8 - 21, lw = ui_text_w(_("Setting:"), 0) + 8;
	set_l = put(UI_LABEL, px, sy + 4, lw, 16, _("Setting:"));
	combo = put(UI_COMBO, px + lw, sy, pw - lw, 21, "");
	combo->on_change = combo_chosen;
	edit = put(UI_EDIT, px + lw, sy, (pw - lw) / 2, 21, "");
	edit->on_change = edit_typed;
	edit->on_blur = edit_left;
	int rx = px + lw + (pw - lw) / 2 + 8;
	range_l = put(UI_LABEL, rx, sy + 4, px + pw - rx, 16, "");
	range_l->clip = 1;
	name_l = put(UI_LABEL, px, sy - 22, pw, 16, "");
	name_l->clip = 1;
	desc_l = put(UI_LABEL, px, sy - 22 - 46, pw, 44, "");
	desc_l->clip = 1;
	int fw = ui_text_w(_("Find:"), 0) + 8, top = y + 27;
	find_l = put(UI_LABEL, px, y + 4, fw, 16, _("Find:"));
	find_e = put(UI_EDIT, px + fw, y, (pw - fw) / 2, 21, "");
	find_e->on_change = find_typed;
	int dx = px + fw + (pw - fw) / 2 + 12;
	driver_l = put(UI_LABEL, dx, y + 4, px + pw - dx, 16, "");
	driver_l->clip = 1;
	no_list = put(UI_LABEL, px, y + 4, pw, 60, "");
	list = put(UI_LIST, px, top, pw, sy - 22 - 46 - 6 - top, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = list->row_select = 1;
	list->sort_col = -1;
	const char *const cols[] = {_("Option"), _("Setting")};
	const int widths[] = {pw - 20 - 110, 110}, right[] = {0, 0};
	ui_list_columns(list, cols, widths, right, 2);
	list->draw_cell = draw_setting;
	list->on_change = row_chosen;
}
