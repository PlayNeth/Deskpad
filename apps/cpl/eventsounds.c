/* Sounds and Multimedia > Sounds: the sound each event plays (deskpad.conf [sounds]; see evsound.h), chosen from
 * the sound theme or any file, tried with Play, and the schemes: Deskpad Default, No Sounds. */
#define _GNU_SOURCE
#include "cpl.h"
#include "evsound.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_NAMES 160

static UiSheet *sheet;
static int tab, changed;
static Widget *ev_list, *name_c, *browse_b, *play_b, *scheme_c, *default_b;
static char values[32][512];   /* each event's, as it will be saved ("" none) */
static char names[MAX_NAMES][64];   /* the theme's */
static int nnames;
static char extra[512];   /* (a file picked with Browse, in the combo after the theme's) */

enum { SCHEME_DEFAULT, SCHEME_NONE, SCHEME_CUSTOM };

static const char *const snd_exts[] = {".oga", ".ogg", ".wav", ".flac", ".mp3", NULL};

static Widget *on(Widget *w)
{
	ui_on_page(w, sheet->tabs, tab);
	return w;
}

static int scheme_now(void)
{
	int def = 1, none = 1;
	for (int i = 0; i < nsound_events; i++) {
		def &= !strcmp(values[i], sound_events[i].def);
		none &= !*values[i];
	}
	return def ? SCHEME_DEFAULT : none ? SCHEME_NONE : SCHEME_CUSTOM;
}

/* the list's speaker: on the events that have a sound */
static void list_icons(void)
{
	for (int i = 0; i < nsound_events; i++)
		ui_list_set_icon(ev_list, i, *values[i] ? "audio-volume-high" : NULL);
}

/* the combo: (None), the theme's sounds, then a file of one's own; the event's chosen */
static void fill_names(void)
{
	int ev = ev_list->value;
	const char *v = ev >= 0 ? values[ev] : "";
	if (strchr(v, '/'))
		snprintf(extra, sizeof extra, "%s", v);
	const char *items[MAX_NAMES + 2];
	int n = 0;
	items[n++] = _("(None)");
	for (int i = 0; i < nnames; i++)
		items[n++] = names[i];
	if (*extra)
		items[n++] = extra;
	ui_set_items(name_c, items, n);
	/* (a default with alternatives, "desktop-login|service-login": the one the theme has) */
	char file[1024];
	int sel = 0;
	char alts[512];
	snprintf(alts, sizeof alts, "%s", v);
	for (char *save = NULL, *a = strtok_r(alts, "|", &save); a && !sel; a = strtok_r(NULL, "|", &save))
		for (int i = 0; i < nnames && !sel; i++)   /* (a name the list has as it is: one for each time of day) */
			if (!strcmp(names[i], a))
				sel = 1 + i;
	if (!sel && *v && strchr(v, '/'))
		sel = n - 1;
	else if (!sel && *v && sound_find(v, file, sizeof file)) {
		const char *b = strrchr(file, '/'), *dot = strrchr(file, '.');
		for (int i = 0; b && dot && dot > b && i < nnames; i++)
			if ((int)strlen(names[i]) == (int)(dot - b - 1) && !strncmp(names[i], b + 1, (size_t)(dot - b - 1)))
				sel = 1 + i;
	}
	name_c->value = sel;
	name_c->disabled = browse_b->disabled = ev < 0;
	play_b->disabled = ev < 0 || !*v;
}

static void touched(void)
{
	changed = 1;
	scheme_c->value = scheme_now();
	if (default_b)
		default_b->disabled = scheme_c->value == SCHEME_DEFAULT;
	list_icons();
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

static void event_picked(Widget *w)
{
	(void)w;
	fill_names();
	ui_redraw(sheet->win);
}

static void name_chosen(Widget *w)
{
	int ev = ev_list->value;
	if (ev < 0)
		return;
	if (w->value <= 0)
		*values[ev] = 0;
	else if (w->value <= nnames)
		snprintf(values[ev], sizeof values[ev], "%s", names[w->value - 1]);
	else
		snprintf(values[ev], sizeof values[ev], "%s", extra);
	play_b->disabled = !*values[ev];
	touched();
}

static void picked(const char *path)
{
	if (!sheet || !path)
		return;
	int ev = ev_list->value;
	if (ev < 0 || ev >= nsound_events)
		return;
	snprintf(values[ev], sizeof values[ev], "%s", path);
	snprintf(extra, sizeof extra, "%s", path);
	fill_names();
	touched();
}

static void browse_clicked(Widget *w)
{
	(void)w;
	int ev = ev_list->value;
	char start[1024] = "";
	if (ev >= 0 && strchr(values[ev], '/'))
		snprintf(start, sizeof start, "%s", values[ev]);
	else if (!config_user_dir("MUSIC", "Music", start, sizeof start))
		*start = 0;
	file_browse(sheet->win, start, snd_exts, "audio-x-generic", picked);
}

static void play_clicked(Widget *w)
{
	(void)w;
	char file[1024];
	int ev = ev_list->value;
	if (ev >= 0 && sound_find(values[ev], file, sizeof file))
		sound_play_file(file);
}

static void scheme_chosen(Widget *w)
{
	if (w->value == SCHEME_CUSTOM)
		return;
	for (int i = 0; i < nsound_events; i++)
		snprintf(values[i], sizeof values[i], "%s", w->value == SCHEME_DEFAULT ? sound_events[i].def : "");
	*extra = 0;
	fill_names();
	touched();
}

static void default_clicked(Widget *w)
{
	(void)w;
	for (int i = 0; i < nsound_events; i++)
		snprintf(values[i], sizeof values[i], "%s", sound_events[i].def);
	*extra = 0;
	fill_names();
	touched();
}

void event_sounds_page_add(UiSheet *s, int t)
{
	sheet = s, tab = t;
	UiWindow *uw = sheet->win;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	nnames = sound_theme_names(names, MAX_NAMES);
	*extra = 0;
	for (int i = 0; i < nsound_events && i < (int)(sizeof values / sizeof *values); i++)
		sound_event_value(sound_events[i].id, values[i], sizeof values[i]);

	on(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Sound Events:")));
	ev_list = on(ui_add(uw, UI_LIST, px, py + 18, pw, 168, ""));
	ev_list->view = UI_VIEW_DETAILS;
	ev_list->full_row = 1;
	ev_list->sort_col = -1;
	const char *const cols[] = {_("Event")};
	const int widths[] = {pw - 24}, right[] = {0};
	ui_list_columns(ev_list, cols, widths, right, 1);
	const char *items[32];
	for (int i = 0; i < nsound_events; i++)
		items[i] = _(sound_events[i].name);
	ui_set_items(ev_list, items, nsound_events);
	ev_list->value = 0;
	ev_list->on_change = event_picked;
	list_icons();

	int gy = py + 196;
	on(ui_add(uw, UI_GROUP, px, gy, pw, 70, _("Sound")));
	on(ui_add(uw, UI_LABEL, px + 12, gy + 20, pw - 24, 16, _("Name:")));
	int bw = 75, pbw = ui_text_w(_("Play"), 0) + 16, bbw = ui_text_w(_("Browse..."), 0) + 16;
	pbw = pbw < bw ? bw : pbw, bbw = bbw < bw ? bw : bbw;   /* (wider where their words need it) */
	name_c = on(ui_add(uw, UI_COMBO, px + 12, gy + 38, pw - 24 - pbw - bbw - 12, 21, ""));
	name_c->on_change = name_chosen;
	play_b = on(ui_add(uw, UI_BUTTON, px + pw - 12 - bbw - 6 - pbw, gy + 37, pbw, 23, _("Play")));
	play_b->on_change = play_clicked;
	browse_b = on(ui_add(uw, UI_BUTTON, px + pw - 12 - bbw, gy + 37, bbw, 23, _("Browse...")));
	browse_b->on_change = browse_clicked;

	on(ui_add(uw, UI_GROUP, px, gy + 80, pw, 56, _("Schemes")));
	int dw = ui_text_w(_("Default"), 0) + 20;
	if (dw < bw)
		dw = bw;
	scheme_c = on(ui_add(uw, UI_COMBO, px + 12, gy + 102, pw - 24 - dw - 6, 21, ""));
	const char *const schemes[] = {_("Deskpad Default"), _("No Sounds"), _("(Custom)")};
	ui_set_items(scheme_c, schemes, 3);
	scheme_c->value = scheme_now();
	scheme_c->on_change = scheme_chosen;
	default_b = on(ui_add(uw, UI_BUTTON, px + pw - 12 - dw, gy + 101, dw, 23, _("Default")));
	default_b->on_change = default_clicked;
	default_b->disabled = scheme_c->value == SCHEME_DEFAULT;
	fill_names();
	changed = 0;
}

void event_sounds_apply(void)
{
	if (!changed)
		return;
	changed = 0;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	for (int i = 0; i < nsound_events; i++) {
		if (!strcmp(values[i], sound_events[i].def))
			config_unset(c, "sounds", sound_events[i].id);   /* (the default: follows Deskpad's, as it changes) */
		else
			config_set(c, "sounds", sound_events[i].id, *values[i] ? values[i] : "none");
	}
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Sounds and Multimedia"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
}

void event_sounds_forget(void)
{
	if (sheet)
		file_browse_close(sheet->win);
	sheet = NULL;
}
