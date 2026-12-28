/* 3D Graphics, laid out as the graphics cards' own Windows 2000 control panels were (ported from XControl's
 * Graphics):
 *   Profiles:         the global settings and a profile per game (a Steam game, or any program), the game's
 *                     name, what it applies to, and a command to start it from here, or from a shortcut on the desktop
 *   Anti-Aliasing:    multisampling, transparency anti-aliasing, Direct3D 8/9 through WineD3D, anisotropic
 *                     filtering
 *   Frame Rate:       vertical sync, a frame limiter, FreeSync
 *   Post-Processing:  vkBasalt's edge smoothing and sharpening
 *   Advanced:         the OpenGL driver's own options (driveropts.c)
 * Saved in ~/.config/deskpad/games.conf; deskpad-run puts them in a game's environment when it starts
 * (Steam: "deskpad-run %command%" as its launch options). See common/games.c. */
#define _GNU_SOURCE
#include "browse.h"
#include "cpl.h"
#include "driveropts.h"
#include "games.h"
#include "gameshort.h"
#include "icons.h"
#include "sys.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { P_PROFILES, P_AA, P_RATE, P_POST, P_DRIVER, N_PAGES };

static UiSheet *sheet;
static Games g;
static int cur = -1, loading;   /* (the profile shown: -1 the global settings) */
static Widget *prof_list, *del_btn, *name_e, *match_e, *cmd_e, *launch_btn, *short_btn, *game_widgets[8];
static Widget *heads[4], *msaa_app, *msaa_t, *traa_c, *d3d_c, *af_app, *af_t, *vsync_c, *fps_check, *fps_e,
    *freesync_c, *post_c, *sharpen_c;
static const int sharpen_values[] = {0, 25, 50, 75};

static GameSettings *settings(void)
{
	return cur >= 0 && cur < g.n ? &g.games[cur].s : &g.global;
}

static int index_of(const char *v, const char *const *list, int n)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(v, list[i]))
			return i;
	return 0;
}

/* ---------- the controls from the profile, and back ---------- */

static void show_profile(void)
{
	loading = 1;
	GameSettings *s = settings();
	char t[200];
	snprintf(t, sizeof t, _("Settings for: %s"), cur >= 0 ? g.games[cur].name : _("all games (global settings)"));
	for (int i = 0; i < 4; i++)
		ui_set_text(heads[i], t);
	for (int i = 0; game_widgets[i]; i++)
		game_widgets[i]->disabled = cur < 0;
	ui_set_text(name_e, cur >= 0 ? g.games[cur].name : "");
	ui_set_text(match_e, cur >= 0 ? g.games[cur].match : "");
	ui_set_text(cmd_e, cur >= 0 ? g.games[cur].command : "");
	launch_btn->disabled = cur < 0 || !*g.games[cur].command;
	short_btn->disabled = cur < 0 || !game_can_shortcut(&g.games[cur]);
	del_btn->disabled = cur < 0;
	msaa_app->value = s->msaa == 0;
	msaa_t->value = 0;
	for (int i = 0; i < 4; i++)
		if (games_msaa_values[i] == s->msaa)
			msaa_t->value = i;
	if (!s->msaa)
		msaa_t->value = 2;   /* (4x, waiting) */
	msaa_t->disabled = msaa_app->value;
	af_app->value = s->af == 0;
	af_t->value = 4;
	for (int i = 0; i < 5; i++)
		if (games_af_values[i] == s->af)
			af_t->value = i;
	af_t->disabled = af_app->value;
	traa_c->value = index_of(s->traa, games_traa, 3);
	d3d_c->value = index_of(s->d3d, games_d3d, 2);
	vsync_c->value = index_of(s->vsync, games_vsync, 5);
	fps_check->value = s->fps_limit > 0;
	snprintf(t, sizeof t, "%d", s->fps_limit > 0 ? s->fps_limit : 60);
	ui_set_text(fps_e, t);
	fps_e->disabled = !fps_check->value;
	freesync_c->value = index_of(s->freesync, games_freesync, 3);
	post_c->value = index_of(s->post_aa, games_post_aa, 3);
	sharpen_c->value = 0;
	for (int i = 0; i < 4; i++)
		if (abs(sharpen_values[i] - s->sharpen) < abs(sharpen_values[sharpen_c->value] - s->sharpen))
			sharpen_c->value = i;
	driver_page_show(s);
	loading = 0;
	ui_redraw(sheet->win);
}

static void read_controls(Widget *wd)
{
	(void)wd;
	if (loading)
		return;
	GameSettings *s = settings();
	msaa_t->disabled = msaa_app->value;
	af_t->disabled = af_app->value;
	s->msaa = msaa_app->value ? 0 : games_msaa_values[msaa_t->value];
	s->af = af_app->value ? 0 : games_af_values[af_t->value];
	snprintf(s->traa, sizeof s->traa, "%s", games_traa[traa_c->value >= 0 ? traa_c->value : 0]);
	snprintf(s->d3d, sizeof s->d3d, "%s", games_d3d[d3d_c->value >= 0 ? d3d_c->value : 0]);
	snprintf(s->vsync, sizeof s->vsync, "%s", games_vsync[vsync_c->value >= 0 ? vsync_c->value : 0]);
	fps_e->disabled = !fps_check->value;
	int fps = atoi(fps_e->text);
	s->fps_limit = fps_check->value ? (fps < 10 ? 10 : fps > 1000 ? 1000 : fps) : 0;
	snprintf(s->freesync, sizeof s->freesync, "%s", games_freesync[freesync_c->value >= 0 ? freesync_c->value : 0]);
	snprintf(s->post_aa, sizeof s->post_aa, "%s", games_post_aa[post_c->value >= 0 ? post_c->value : 0]);
	s->sharpen = sharpen_values[sharpen_c->value >= 0 ? sharpen_c->value : 0];
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

static void fill_profiles(int select)
{
	const char **names = calloc((size_t)g.n + 1, sizeof *names);
	const char **icons = calloc((size_t)g.n + 1, sizeof *icons);
	if (!names || !icons) {
		free(names);
		free(icons);
		return;
	}
	names[0] = _("Global settings (all games)");
	icons[0] = "input-gaming";
	for (int i = 0; i < g.n; i++) {
		names[i + 1] = g.games[i].name;
		icons[i + 1] = "input-gaming";
	}
	ui_set_items(prof_list, names, g.n + 1);
	ui_set_item_icons(prof_list, icons, g.n + 1);
	free(names);
	free(icons);
	prof_list->value = select + 1;
	ui_list_select(prof_list, select + 1, 1);
	ui_list_show(prof_list, select + 1);
	cur = select;
	show_profile();
}

static void profile_picked(Widget *wd)
{
	if (wd->value < 0)
		return;
	cur = wd->value - 1;
	show_profile();
}

static void details_edited(Widget *wd)
{
	(void)wd;
	if (loading || cur < 0)
		return;
	Game *x = &g.games[cur];
	const char *n = name_e->text;
	while (*n == ' ')
		n++;
	if (*n && strcmp(n, x->name)) {
		text_whole(x->name, sizeof x->name, n, strlen(n));
		int keep = cur, at = name_e->caret;
		loading = 1;
		fill_profiles(keep);   /* (its new name in the list) */
		loading = 0;
		if (at < name_e->caret)   /* (where it's being typed in: writing its text again took it to the end) */
			name_e->caret = at;
	}
	snprintf(x->match, sizeof x->match, "%s", match_e->text);
	snprintf(x->command, sizeof x->command, "%s", cmd_e->text);
	launch_btn->disabled = !*x->command;
	short_btn->disabled = !game_can_shortcut(x);
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

/* ---------- starting a program with the settings ---------- */

static void with_settings(void *arg) { games_apply_env(arg); }

static void start_with(const char *cmd)
{
	char dir[PATH_MAX];
	command_folder(cmd, dir, sizeof dir);
	GameSettings s = *settings();   /* (the ones shown now, saved or not) */
	char *argv[] = {"/bin/sh", "-c", (char *)cmd, NULL};
	sys_spawn_in(argv, *dir ? dir : NULL, with_settings, &s);
}

static void launch(Widget *wd)
{
	(void)wd;
	if (cur >= 0 && *g.games[cur].command)
		start_with(g.games[cur].command);
}

static int icon_there(const char *name)
{
	return *name && *name != '/' && icons_lookup(name, 32) != None;
}

/* a shortcut on the desktop that starts it with these settings, which are saved: it goes by its profile */
static void shortcut(Widget *wd)
{
	(void)wd;
	char dir[PATH_MAX], path[PATH_MAX + NAME_MAX + 32], t[700];
	if (cur < 0 || !game_can_shortcut(&g.games[cur]))
		return;
	const Game *x = &g.games[cur];
	if (games_save(&g) != 0) {
		ui_message(_("3D Graphics Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
		return;
	}
	if (!config_user_dir("DESKTOP", "Desktop", dir, sizeof dir) || game_shortcut(x, dir, icon_there, path, sizeof path) != 0) {
		ui_message(_("Create Shortcut"), _("The shortcut couldn't be made."));
		return;
	}
	snprintf(t, sizeof t, x->command[strspn(x->command, " \t")] ? _("A shortcut to %s is on the desktop. It starts it with this profile's settings.")
	                                  : _("A shortcut to %s is on the desktop. Steam starts it with this profile's settings once its launch options are:\ndeskpad-run %%command%%"),
	         x->name);
	ui_message(_("Create Shortcut"), t);
}

static void test_gl(Widget *wd)
{
	(void)wd;
	start_with("exec glxgears");
}

static void test_vk(Widget *wd)
{
	(void)wd;
	start_with("exec vkcube");
}

/* ---------- adding games ---------- */

static UiWindow *dlg;
static Widget *d_list, *d_name, *d_cmd;
static SteamGame *steam;
static int nsteam;

static void dlg_gone(UiWindow *uw)
{
	file_browse_close(uw);
	dlg = NULL;
	free(steam);
	steam = NULL;
}

static void dlg_cancel(Widget *wd)
{
	(void)wd;
	ui_close(dlg);
}

static void added(void)
{
	fill_profiles(g.n - 1);
	ui_sheet_changed(sheet);
}

static void steam_ok(Widget *wd)
{
	(void)wd;
	int i = d_list->value;
	if (i < 0 || i >= nsteam)
		return;
	char match[32];
	snprintf(match, sizeof match, "steam:%s", steam[i].appid);
	games_add(&g, steam[i].name, match, "");
	ui_close(dlg);
	added();
}

static void add_steam(Widget *wd)
{
	(void)wd;
	SteamGame *list = calloc(512, sizeof *list);
	int n = list ? games_steam(list, 512) : 0;
	if (!n) {
		free(list);
		ui_message(_("3D Graphics Properties"), _("No installed Steam games were found in the usual Steam folders. You "
		                                          "can still add one with Add Program, and type steam:APPID into "
		                                          "Applies to."));
		return;
	}
	if (dlg)
		ui_close(dlg);
	dlg = ui_window(_("Add Steam Game"), 360, 400, 1);
	if (!dlg) {
		free(list);
		return;
	}
	steam = list;
	nsteam = n;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 12, 336, 16, _("Choose the game (type its name to find it):"));
	d_list = ui_add(dlg, UI_LIST, 12, 32, 336, 316, "");
	d_list->view = UI_VIEW_DETAILS;
	d_list->full_row = 1;
	d_list->sort_col = -1;
	const char *const cols[] = {_("Game"), _("AppID")};
	const int widths[] = {240, 70}, right[] = {0, 1};
	ui_list_columns(d_list, cols, widths, right, 2);
	char **rows = calloc((size_t)n, sizeof *rows);
	for (int i = 0; rows && i < n; i++)
		if ((rows[i] = malloc(160)))
			snprintf(rows[i], 160, "%s\t%s", steam[i].name, steam[i].appid);
	int ok = rows != NULL;
	for (int i = 0; ok && i < n; i++)
		ok = rows[i] != NULL;
	if (ok)
		ui_set_items(d_list, (const char *const *)rows, n);
	for (int i = 0; rows && i < n; i++)
		free(rows[i]);
	free(rows);
	d_list->on_activate = steam_ok;
	Widget *b = ui_add(dlg, UI_BUTTON, 360 - 12 - 75 * 2 - 6, 362, 75, 23, _("Add"));
	b->is_default = 1;
	b->on_change = steam_ok;
	b = ui_add(dlg, UI_BUTTON, 360 - 12 - 75, 362, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = dlg_cancel;
	dlg->focus = d_list;
	ui_show(dlg);
}

static void program_ok(Widget *wd)
{
	(void)wd;
	const char *c = d_cmd->text;
	while (*c == ' ')
		c++;
	if (!*c)
		return;
	char prog[512];   /* (the profile applies to its file name: "game.exe" under Wine too) */
	command_program(c, prog, sizeof prog);
	const char *b = strrchr(prog, '/');
	const char *n = d_name->text;
	while (*n == ' ')
		n++;
	games_add(&g, *n ? n : b ? b + 1 : prog, b ? b + 1 : prog, c);
	ui_close(dlg);
	added();
}

static void program_picked(const char *path)
{
	char c[sizeof d_cmd->text], name[NAME_MAX + 1];
	if (!dlg)
		return;
	command_for_file(path, c, sizeof c);
	if (strlen(c) + 1 == sizeof c) {   /* (cut short: it'd start something else) */
		ui_message(_("Add Program"), strerror(ENAMETOOLONG));
		return;
	}
	ui_set_text(d_cmd, c);
	const char *b = strrchr(path, '/');
	snprintf(name, sizeof name, "%s", b ? b + 1 : path);
	char *dot = strrchr(name, '.');
	if (dot && dot != name)
		*dot = 0;
	if (!d_name->text[strspn(d_name->text, " ")])
		ui_set_text(d_name, name);
	dlg->focus = d_name;   /* (Enter adds it, and isn't Browse... again) */
	ui_edit_select(d_name, 0, (int)strlen(d_name->text));
	ui_redraw(dlg);
}

static void program_browse(Widget *wd)
{
	(void)wd;
	file_browse(dlg, NULL, NULL, "application-x-executable", program_picked);
}

static void add_program(Widget *wd)
{
	(void)wd;
	if (dlg)
		ui_close(dlg);
	dlg = ui_window(_("Add Program"), 380, 170, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 12, 356, 30, _("The command that starts the game, as you'd type it in a terminal (a "
	                                         "Windows game: wine game.exe)."));
	ui_add(dlg, UI_LABEL, 12, 54, 80, 16, _("Command:"));
	const char *br = _("Browse...");
	int bw = ui_text_w(br, 0) + 20;
	bw = bw < 75 ? 75 : bw;
	d_cmd = ui_add(dlg, UI_EDIT, 96, 50, 272 - bw - 6, 21, "");
	ui_add(dlg, UI_BUTTON, 380 - 12 - bw, 49, bw, 23, br)->on_change = program_browse;
	ui_add(dlg, UI_LABEL, 12, 84, 80, 16, _("Name:"));
	d_name = ui_add(dlg, UI_EDIT, 96, 80, 272, 21, "");
	Widget *b = ui_add(dlg, UI_BUTTON, 380 - 12 - 75 * 2 - 6, 132, 75, 23, _("Add"));
	b->is_default = 1;
	b->on_change = program_ok;
	b = ui_add(dlg, UI_BUTTON, 380 - 12 - 75, 132, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = dlg_cancel;
	dlg->focus = d_cmd;
	ui_show(dlg);
}

static void delete_answered(int yes, void *arg)
{
	int i = (int)(intptr_t)arg;   /* (the one asked about, whichever's chosen by now) */
	if (!yes || i >= g.n || !sheet)
		return;
	games_remove(&g, i);
	fill_profiles(-1);
	ui_sheet_changed(sheet);
}

static void delete_game(Widget *wd)
{
	(void)wd;
	if (cur < 0)
		return;
	char t[300];
	snprintf(t, sizeof t, _("Delete the profile %s?"), g.games[cur].name);
	ui_confirm(_("3D Graphics Properties"), t, "dialog-question", _("Yes"), _("No"), delete_answered, (void *)(intptr_t)cur);
}

/* ---------- the sheet ---------- */

static void apply(UiWindow *uw)
{
	(void)uw;
	if (games_save(&g) != 0)
		ui_message(_("3D Graphics Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, sheet->tabs, page);
	return w;
}

static Widget *combo(int page, int x, int y, int w, const char *const *labels, int n)
{
	Widget *c = on(ui_add(sheet->win, UI_COMBO, x, y, w, 21, ""), page);
	const char *tr[8];
	for (int i = 0; i < n; i++)
		tr[i] = _(labels[i]);
	ui_set_items(c, tr, n);
	c->on_change = read_controls;
	return c;
}

static Widget *slider(int page, int x, int y, int w, int max)
{
	Widget *t = on(ui_add(sheet->win, UI_TRACKBAR, x, y, w, 28, ""), page);
	t->min = 0;
	t->max = max;
	t->step = 1;
	t->on_change = read_controls;
	return t;
}

static void ticks(int page, int x, int y, int w, const char *const *labels, int n)   /* (under a slider's notches) */
{
	for (int i = 0; i < n; i++) {
		int cx = x + 11 + (w - 22) * i / (n - 1), tw = font_width(ui_font(0), labels[i], -1);
		on(ui_add(sheet->win, UI_LABEL, cx - tw / 2, y, tw + 4, 16, labels[i]), page);
	}
}

static int has_vkbasalt(void)
{
	static const char *const where[] = {"/usr/share/vulkan/implicit_layer.d/vkBasalt.json",
	                                    "/usr/share/vulkan/implicit_layer.d/vkBasalt.x86_64.json",
	                                    "/usr/lib/libvkbasalt.so", "/usr/lib64/libvkbasalt.so"};
	for (size_t i = 0; i < sizeof where / sizeof *where; i++)
		if (access(where[i], R_OK) == 0)
			return 1;
	return 0;
}

static void forget(UiWindow *uw)
{
	(void)uw;
	if (dlg)
		ui_close(dlg);
	driver_page_forget();
	games_free(&g);
	sheet = NULL;
}

static void profiles_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	on(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Profiles:")), P_PROFILES);
	const char *const blabel[4] = {_("Add Steam Game..."), _("Add Program..."), _("Delete"), _("Create Shortcut")};
	int bw = 112;   /* (as wide as the longest label needs: translations run longer) */
	for (int i = 0; i < 4; i++)
		if (font_width(ui_font(0), blabel[i], -1) + 16 > bw)
			bw = font_width(ui_font(0), blabel[i], -1) + 16;
	prof_list = on(ui_add(uw, UI_LIST, px, py + 18, pw - bw - 8, 120, ""), P_PROFILES);
	prof_list->view = UI_VIEW_SMALL;
	prof_list->on_change = profile_picked;
	Widget *b = on(ui_add(uw, UI_BUTTON, px + pw - bw, py + 18, bw, 23, blabel[0]), P_PROFILES);
	b->on_change = add_steam;
	b = on(ui_add(uw, UI_BUTTON, px + pw - bw, py + 46, bw, 23, blabel[1]), P_PROFILES);
	b->on_change = add_program;
	del_btn = on(ui_add(uw, UI_BUTTON, px + pw - bw, py + 74, bw, 23, blabel[2]), P_PROFILES);
	del_btn->on_change = delete_game;
	short_btn = on(ui_add(uw, UI_BUTTON, px + pw - bw, py + 115, bw, 23, blabel[3]), P_PROFILES);
	short_btn->on_change = shortcut;
	on(ui_add(uw, UI_GROUP, px, py + 148, pw, 116, _("Game")), P_PROFILES);
	int k = 0;
	game_widgets[k++] = on(ui_add(uw, UI_LABEL, px + 10, py + 172, 80, 16, _("Name:")), P_PROFILES);
	name_e = game_widgets[k++] = on(ui_add(uw, UI_EDIT, px + 94, py + 168, pw - 104, 21, ""), P_PROFILES);
	game_widgets[k++] = on(ui_add(uw, UI_LABEL, px + 10, py + 200, 80, 16, _("Applies to:")), P_PROFILES);
	match_e = game_widgets[k++] = on(ui_add(uw, UI_EDIT, px + 94, py + 196, pw - 104, 21, ""), P_PROFILES);
	game_widgets[k++] = on(ui_add(uw, UI_LABEL, px + 10, py + 228, 80, 16, _("Command:")), P_PROFILES);
	cmd_e = game_widgets[k++] = on(ui_add(uw, UI_EDIT, px + 94, py + 224, pw - 104 - 82, 21, ""), P_PROFILES);
	launch_btn = on(ui_add(uw, UI_BUTTON, px + pw - 86, py + 223, 76, 23, _("Launch")), P_PROFILES);
	launch_btn->on_change = launch;
	name_e->on_change = match_e->on_change = cmd_e->on_change = details_edited;
	on(ui_add(uw, UI_LABEL, px, py + 272, pw, 46, _("Applies to: steam:APPID for a Steam game, or a program's file "
	                                              "name (game.exe under Wine and Proton too); several, with commas.")),
	   P_PROFILES);
	on(ui_add(uw, UI_LABEL, px, py + 318, pw, 16, _("For Steam games, set the game's launch options to:")), P_PROFILES);
	on(ui_add(uw, UI_LABEL, px + 20, py + 336, pw - 20, 16, "deskpad-run %command%"), P_PROFILES);
	int tx = px;
	if (access("/usr/bin/glxgears", X_OK) == 0) {
		b = on(ui_add(uw, UI_BUTTON, tx, py + ph - 24, 130, 23, _("Test with glxgears")), P_PROFILES);
		b->on_change = test_gl;
		tx += 136;
	}
	if (access("/usr/bin/vkcube", X_OK) == 0) {
		b = on(ui_add(uw, UI_BUTTON, tx, py + ph - 24, 130, 23, _("Test with vkcube")), P_PROFILES);
		b->on_change = test_vk;
	}
}

static void aa_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	static const char *const factors4[] = {N_("Off"), "2x", "4x", "8x"}, *const factors5[] = {N_("Off"), "2x", "4x", "8x", "16x"};
	const char *f4[4], *f5[5];
	for (int i = 0; i < 4; i++)
		f4[i] = _(factors4[i]);
	for (int i = 0; i < 5; i++)
		f5[i] = _(factors5[i]);
	heads[0] = on(ui_add(uw, UI_LABEL, px, py, pw, 16, ""), P_AA);
	on(ui_add(uw, UI_GROUP, px, py + 22, pw, 170, _("Anti-aliasing")), P_AA);
	msaa_app = on(ui_add(uw, UI_CHECK, px + 10, py + 42, pw - 20, 18, _("Use application settings")), P_AA);
	msaa_app->on_change = read_controls;
	/* (the controls after the widest label, in this language) */
	const char *al[] = {_("Multisampling:"), _("Transparency:"), _("Direct3D 8/9:")};
	int ac = 94;
	for (int i = 0; i < 3; i++)
		ac = ui_text_w(al[i], 0) + 4 > ac ? ui_text_w(al[i], 0) + 4 : ac;
	on(ui_add(uw, UI_LABEL, px + 10, py + 72, ac, 16, al[0]), P_AA);
	msaa_t = slider(P_AA, px + 10 + ac, py + 66, pw - 30 - ac, 3);
	ticks(P_AA, px + 10 + ac, py + 94, pw - 30 - ac, f4, 4);
	static const char *const traa[] = {N_("Off"), N_("Multisample (alpha-to-coverage)"), N_("Supersample (best quality)")};
	on(ui_add(uw, UI_LABEL, px + 10, py + 128, ac, 16, al[1]), P_AA);
	traa_c = combo(P_AA, px + 10 + ac, py + 124, pw - 20 - ac, traa, 3);
	static const char *const d3d[] = {N_("DXVK (default)"), N_("WineD3D (needed for forced multisampling)")};
	on(ui_add(uw, UI_LABEL, px + 10, py + 158, ac, 16, al[2]), P_AA);
	d3d_c = combo(P_AA, px + 10 + ac, py + 154, pw - 20 - ac, d3d, 2);
	on(ui_add(uw, UI_GROUP, px, py + 202, pw, 96, _("Anisotropic filtering")), P_AA);
	af_app = on(ui_add(uw, UI_CHECK, px + 10, py + 222, pw - 20, 18, _("Use application settings")), P_AA);
	af_app->on_change = read_controls;
	af_t = slider(P_AA, px + 10 + ac, py + 242, pw - 30 - ac, 4);
	ticks(P_AA, px + 10 + ac, py + 270, pw - 30 - ac, f5, 5);
	const char *t = _("Forced multisampling works in OpenGL games, and with WineD3D in Direct3D 8/9 games that draw "
	                  "straight to the screen; games with their own post-processing ignore it (use theirs). Anisotropic "
	                  "filtering works in OpenGL, Vulkan and Proton games.");
	on(ui_add(uw, UI_LABEL, px, py + 306, pw, ui_label_h(t, pw) > 76 ? ui_label_h(t, pw) : 76, t), P_AA);
}

static int labels_w(void)   /* (the labels before Frame Rate's and Post-Processing's boxes: as wide as the widest, in this language) */
{
	const char *ll[] = {_("Vertical sync:"), _("FreeSync:"), _("Edge smoothing:"), _("Sharpening:")};
	int lw = 100;
	for (int i = 0; i < 4; i++)
		if (ui_text_w(ll[i], 0) + 6 > lw)
			lw = ui_text_w(ll[i], 0) + 6;
	return lw;
}

static void rate_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	heads[1] = on(ui_add(uw, UI_LABEL, px, py, pw, 16, ""), P_RATE);
	static const char *const vs[] = {N_("Application decides"), N_("Always off"), N_("Always on"),
	                                 N_("Fast sync (no tearing, uncapped; Vulkan)"), N_("Adaptive (tears below the refresh rate; Vulkan)")};
	int lw = labels_w();
	on(ui_add(uw, UI_LABEL, px, py + 32, lw, 16, _("Vertical sync:")), P_RATE);
	vsync_c = combo(P_RATE, px + lw + 4, py + 28, pw - lw - 4, vs, 5);
	int fw = ui_text_w(_("Limit the frame rate to"), 0) + 19;   /* (the box after its words, however long) */
	fw = fw < 170 ? 170 : fw;
	fps_check = on(ui_add(uw, UI_CHECK, px, py + 64, fw, 18, _("Limit the frame rate to")), P_RATE);
	fps_check->on_change = read_controls;
	fps_e = on(ui_add(uw, UI_EDIT, px + fw + 4, py + 62, 60, 21, "60"), P_RATE);
	fps_e->on_change = read_controls;
	on(ui_add(uw, UI_LABEL, px + fw + 70, py + 66, 60, 16, _("FPS")), P_RATE);
	static const char *const fs[] = {N_("Application decides"), N_("Always off"), N_("On for full-screen games")};
	on(ui_add(uw, UI_LABEL, px, py + 100, lw, 16, _("FreeSync:")), P_RATE);
	freesync_c = combo(P_RATE, px + lw + 4, py + 96, pw - lw - 4, fs, 3);
	const char *t = _("FreeSync works in full-screen OpenGL, Vulkan and Proton games on a FreeSync display, while the frame rate is "
	      "in its range; with a frame limit, set it a few FPS under the display's highest refresh rate. X has to allow "
	      "it too: Option \"VariableRefresh\" \"true\" in its Device section.");
	on(ui_add(uw, UI_LABEL, px, py + 132, pw, ui_label_h(t, pw) > 76 ? ui_label_h(t, pw) : 76, t), P_RATE);
}

static void post_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	int lw = labels_w();
	heads[2] = on(ui_add(uw, UI_LABEL, px, py, pw, 16, ""), P_POST);
	static const char *const pa[] = {N_("Off"), N_("FXAA (fastest, slightly softer)"), N_("SMAA (cleaner edges)")};
	on(ui_add(uw, UI_LABEL, px, py + 32, lw, 16, _("Edge smoothing:")), P_POST);
	post_c = combo(P_POST, px + lw + 4, py + 28, pw - lw - 4, pa, 3);
	static const char *const sh[] = {N_("Off"), N_("Low"), N_("Medium"), N_("High")};
	on(ui_add(uw, UI_LABEL, px, py + 62, lw, 16, _("Sharpening:")), P_POST);
	sharpen_c = combo(P_POST, px + lw + 4, py + 58, pw - lw - 4, sh, 4);
	int vb = has_vkbasalt();
	post_c->disabled = sharpen_c->disabled = !vb;
	const char *t = vb ? _("Applied by vkBasalt after the game draws each frame, so it works where forced multisampling can't: "
	           "Vulkan games, and Windows games through DXVK or VKD3D-Proton (not OpenGL). Press Home in the game to "
	           "compare.")
	       : _("Needs vkBasalt, which isn't installed. It smooths edges and sharpens the picture in Vulkan games, and "
	           "in Windows games through DXVK or VKD3D-Proton.");
	on(ui_add(uw, UI_LABEL, px, py + 96, pw, ui_label_h(t, pw) > 76 ? ui_label_h(t, pw) : 76, t), P_POST);
}

static void page_shown(Widget *tabs)
{
	if (tabs->value == P_DRIVER)
		driver_page_opened();
}

void graphics_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Profiles"), _("Anti-Aliasing"), _("Frame Rate"), _("Post-Processing"), _("Advanced")};
	sheet = ui_sheet(_("3D Graphics Properties"), tabs, N_PAGES, 460, 480, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "video-card");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	games_load(&g);
	memset(game_widgets, 0, sizeof game_widgets);
	profiles_page(px, py, pw, ph);
	aa_page(px, py, pw);
	rate_page(px, py, pw);
	post_page(px, py, pw);
	heads[3] = on(ui_add(uw, UI_LABEL, px, py, pw, 16, ""), P_DRIVER);
	driver_page_add(sheet, P_DRIVER);
	sheet->tabs->on_change = page_shown;
	fill_profiles(-1);
	uw->focus = sheet->tabs;
	ui_show(uw);
}
