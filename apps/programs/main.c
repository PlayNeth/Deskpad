/* deskpad-programs: Add/Remove Programs: every package there is, to be put in and taken out (catalog.c), the updates, and what
 * can be cleaned up. `deskpad-programs updates|maintenance` opens on that page. */
#define _GNU_SOURCE
#include "programs.h"
#include "config.h"
#include "pkgcache.h"
#include "sys.h"
#include "util.h"

#include <X11/keysym.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { P_LIST, P_UPDATES, P_MAINT, NPAGES };
#define ROW_H 24
#define MAX_UPD_ROWS 4096

static UiWindow *win;
static int page;
static Widget *side, *status;
static int side_w = 112;

static PkgList installed;   /* (what's on the computer) */

/* the updates */
static PkgList updates;
static struct { int pkg; const char *head; } upd_rows[MAX_UPD_ROWS];
static int nupd_rows, upd_checked, upd_aur, upd_restart, upd_failed;
static time_t upd_when;
static Rows *upd_rows_w;
static Widget *upd_l, *check_b, *news_bar, *news_b, *note, *tray_l, *tray_c, *install_b;
static Job *check_job;
static NewsItem news_items[MAX_NEWS];
static int nnews, news_done_flag, news_ok;

/* maintenance: orphans and package caches */
static char **orphan_names;
static int norphans;
static int pac_folders;   /* (the folders pacman's downloads left behind in its cache) */
static long long orphan_bytes, pac_cache_bytes = -1, pac_free_bytes, yay_cache_bytes = -1;
static Rows *orphan_rows;
static Widget *orph_l, *orph_rm_all, *cache_g, *pac_cache_l, *pac_cache_d, *pac_clean_b;
static Widget *yay_cache_l, *yay_cache_d, *yay_clean_b;

static Widget *page_widgets[NPAGES][16];
static int npage_widgets[NPAGES];

static void show_page(int p);
static void layout(UiWindow *uw);
static void reload_maintenance(void);
static void check_updates(void);
static void refresh_news(void);

/* ---------- settings ---------- */

static void settings_path(char *out, size_t n)
{
	config_path(out, n, "programs.conf");
}

static void save_settings(void)
{
	char path[1024];
	settings_path(path, sizeof path);
	Config *c = config_load(path);
	catalog_save(c);
	config_set_int(c, "programs", "tray_mode", tray_c->value);
	config_set_bool(c, "programs", "tray_check", tray_c->value != TRAY_HIDE);
	config_save(c, path);
	config_free(c);
}

void programs_save(void) { save_settings(); }

/* ---------- helpers ---------- */

static void size_text(long long bytes, char *out, int n)
{
	if (bytes < 0)
		snprintf(out, (size_t)n, "-");
	else
		i18n_size(out, n, (unsigned long long)bytes);
}

/* text cut to fit, at (x, baseline) */
static void text(Surface *s, int x, int y, int w, RGB c, const char *t, int bold)
{
	BFont *f = ui_font(bold);
	font_draw_fit(f, s, x, y, w, c, t);
}

static int baseline(int y, int h)
{
	BFont *f = ui_font(0);
	return y + (h - font_height(f)) / 2 + font_ascent(f);
}

static void status_text(const char *t)
{
	ui_set_text(status, t);
}

void programs_size(long long bytes, char *out, int n) { size_text(bytes, out, n); }
void programs_status(const char *t) { status_text(t); ui_damage(status); }

/* ---------- the side bar ---------- */

static const char *const side_icons[NPAGES] = {"deskpad-programs", "deskpad-programs-update", "deskpad-cleanup"};

static const char *side_label(int i, char *buf, size_t n)
{
	switch (i) {
	case P_LIST: return _("Programs");
	case P_UPDATES:
		if (upd_checked && updates.n) {
			snprintf(buf, n, _("Updates (%d)"), updates.n);
			return buf;
		}
		return _("Updates");
	default:
		return _("Maintenance");
	}
}

/* wide enough for every page's name on two lines, broken where they come out shortest */
static void side_fit(void)
{
	side_w = 112;
	for (int i = 0; i < NPAGES; i++) {
		char buf[64], t[128];
		snprintf(t, sizeof t, "%s", side_label(i, buf, sizeof buf));
		int best = ui_text_w(t, 0);
		for (char *c = t; (c = strchr(c, ' ')); *c++ = ' ') {
			*c = 0;
			int a = ui_text_w(t, 0), b = ui_text_w(c + 1, 0);
			a = a > b ? a : b;
			best = a < best ? a : best;
		}
		side_w = best + 6 + 12 > side_w ? best + 6 + 12 : side_w;
	}
}

static void side_draw(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_SHADOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	BFont *f = ui_font(0);
	int lh = font_height(f) + 1;
	for (int i = 0; i < NPAGES; i++) {
		int bx = wd->x + 6, by = wd->y + 8 + i * 92, bw = wd->w - 12, bh = 84;
		if (i == page) {
			fill(s->pm, bx, by, bw, bh, (RGB){160, 160, 160});
			bevel(s->pm, bx, by, bw, bh, BEVEL_THIN_IN);
		}
		rows_icon(s, side_icons[i], bx + (bw - 32) / 2, by + 8, 32);
		char buf[64];
		const char *t = side_label(i, buf, sizeof buf);
		/* (two lines at most, each centred: the words wrapped where they fit) */
		char line[2][128] = {"", ""};
		int ln = 0;
		char copy[128];
		snprintf(copy, sizeof copy, "%s", t);
		char *save = NULL;
		for (char *w = strtok_r(copy, " ", &save); w; w = strtok_r(NULL, " ", &save)) {
			char trial[128];
			snprintf(trial, sizeof trial, "%s%s%s", line[ln], *line[ln] ? " " : "", w);
			if (*line[ln] && font_width(f, trial, -1) > bw - 6 && ln < 1)
				snprintf(line[++ln], sizeof line[0], "%s", w);
			else
				snprintf(line[ln], sizeof line[0], "%s", trial);
		}
		for (int k = 0; k <= ln && k < 2; k++) {
			int tw = font_width(f, line[k], -1);
			font_draw(f, s, bx + (bw - tw) / 2, by + 46 + k * lh + font_ascent(f), i == page ? C_TEXT : C_HILIGHT,
			          line[k], -1);
		}
	}
}

static int side_event(Widget *wd, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return e->type == ButtonPress;
	int rel = e->xbutton.y - wd->y - 8;
	if (rel < 0)
		return 1;
	int i = rel / 92;
	if (i >= 0 && i < NPAGES && rel % 92 < 84)
		show_page(i);
	return 1;
}

/* ---------- what's installed ---------- */

const PkgList *programs_installed(void) { return &installed; }

static void reload_installed(void)
{
	catalog_forget();
	pkgs_free(&installed);
	if (pkgdb_installed(&installed))
		status_text(_("pacman's list of installed packages couldn't be read."));
	catalog_reload();
	ui_redraw(win);
}

void programs_reload(void) { reload_installed(); }

/* ---------- Updates ---------- */

static int upd_count(void)
{
	return nupd_rows;
}

static int upd_selectable(int i)
{
	return !upd_rows[i].head;
}

static int upd_height(int i, int sel)
{
	(void)i, (void)sel;
	return ROW_H;
}

static const Pkg *installed_pkg(const char *name)
{
	return pkgs_find(&installed, name);
}

static void upd_draw(Surface *s, int i, int sel, int x, int y, int w, int h)
{
	BFont *f = ui_font(0);
	int bl = baseline(y, h);
	if (upd_rows[i].head) {
		fill(s->pm, x, y, w, h, (RGB){232, 230, 224});
		text(s, x + 6, bl, w / 2, C_TEXT, upd_rows[i].head, 1);
		const char *more = NULL;
		if (!strcmp(upd_rows[i].head, _("System")) && upd_restart)
			more = _("a restart finishes these");
		if (more) {
			int mw = font_width(f, more, -1);
			font_draw(f, s, x + w - 8 - mw, bl, C_GRAYTEXT, more, -1);
		}
		return;
	}
	const Pkg *p = &updates.v[upd_rows[i].pkg], *have = installed_pkg(p->name);
	RGB ink = sel ? C_SELTEXT : C_TEXT, dim = sel ? (RGB){200, 208, 232} : C_GRAYTEXT;
	rows_icon(s, have ? have->icon : NULL, x + 4, y + 4, 16);
	char v[220];
	snprintf(v, sizeof v, "%s  \xe2\x86\x92  %s", p->version, p->newver);
	int vx = x + w - 8 - 230;
	text(s, vx, bl, 230, dim, v, 0);
	int tx = x + 26, tw = vx - tx - 10;
	if (have && have->app) {
		text(s, tx, bl, tw, ink, have->app, 0);
		int nw = font_width(f, have->app, -1) + 6;
		char nm[160];
		snprintf(nm, sizeof nm, "(%s)", p->name);
		if (nw < tw)
			text(s, tx + nw, bl, tw - nw, dim, nm, 0);
	} else
		text(s, tx, bl, tw, ink, p->name, 0);
}

static int upd_width(int i)
{
	if (upd_rows[i].head)
		return 0;
	const Pkg *p = &updates.v[upd_rows[i].pkg], *have = installed_pkg(p->name);
	BFont *f = ui_font(0);
	int w = font_width(f, have && have->app ? have->app : p->name, -1);
	if (have && have->app) {
		char nm[160];
		snprintf(nm, sizeof nm, "(%s)", p->name);
		w += 6 + font_width(f, nm, -1);
	}
	return 26 + w + 10 + 230 + 8;
}

static const RowsKind upd_kind = {.count = upd_count, .height = upd_height, .selectable = upd_selectable,
                                  .draw = upd_draw, .width = upd_width};

static void fill_upd_rows(void)
{
	nupd_rows = 0;
	upd_restart = 0;
	static const char *heads[3];
	heads[0] = _("Programs"), heads[1] = _("System"), heads[2] = _("From the AUR");
	for (int kind = 0; kind < 3; kind++) {
		int first = 1;
		for (int i = 0; i < updates.n && nupd_rows < MAX_UPD_ROWS - 1; i++) {
			const Pkg *p = &updates.v[i], *have = installed_pkg(p->name);
			int aur = !strcmp(p->repo, "aur"), k = aur ? 2 : have && have->app ? 0 : 1;
			if (k != kind)
				continue;
			if (first) {
				upd_rows[nupd_rows].head = heads[kind];
				upd_rows[nupd_rows++].pkg = -1;
				first = 0;
			}
			upd_rows[nupd_rows].head = NULL;
			upd_rows[nupd_rows++].pkg = i;
			if (!aur && pkgdb_needs_restart(p->name))
				upd_restart = 1;
		}
	}
}

static void upd_show(void)
{
	char t[300];
	int repo = updates.n - upd_aur;
	if (!upd_checked)
		snprintf(t, sizeof t, "%s", _("Checking for updates..."));
	else if (upd_failed && !updates.n)
		snprintf(t, sizeof t, "%s", _("The updates couldn't be checked. Is the computer connected to the Internet?"));
	else if (!updates.n)
		snprintf(t, sizeof t, "%s", _("Your computer is up to date."));
	else if (updates.n == 1)
		snprintf(t, sizeof t, "%s", _("1 update is ready to install"));
	else
		snprintf(t, sizeof t, _("%d updates are ready to install"), updates.n);
	ui_set_text(upd_l, t);
	if (repo > 0)
		snprintf(t, sizeof t, _("On Arch, updates go in together: installing only some of them can break programs, "
		                        "so all %d are installed."), updates.n);
	else
		*t = 0;
	ui_set_text(note, t);
	note->hidden = page != P_UPDATES || !*t;
	install_b->disabled = !updates.n || run_busy() || check_job;
	check_b->disabled = check_job != NULL;
	fill_upd_rows();
	rows_reset(upd_rows_w);
	if (page == P_UPDATES) {
		if (upd_checked) {
			struct tm tm;
			char when[64];
			localtime_r(&upd_when, &tm);
			strftime(when, sizeof when, "%X", &tm);
			snprintf(t, sizeof t, _("Last checked at %s"), when);
			status_text(t);
		} else
			status_text(_("Checking..."));
	}
	ui_redraw(win);
}

static char *repo_said;   /* (the repositories' check, kept until the AUR's is in) */

/* a check made within the last half hour (the tray icon's, or this window's last time) with no package changed
 * since: its answer shown, without checking again. 1 when there was one. */
static int use_recent_check(void)
{
	char *repo, *aur;
	time_t when;
	if (check_job || run_busy() || !pkgdb_updates_load(&repo, &aur, &when))
		return 0;
	pkgs_free(&updates);
	pkgdb_parse_updates(repo, &updates, "");
	int before = updates.n;
	pkgdb_parse_updates(aur, &updates, "aur");
	upd_aur = updates.n - before;
	upd_failed = 0;
	upd_checked = 1;
	upd_when = when;
	free(repo), free(aur);
	upd_show();
	return 1;
}

static void aur_checked(int ok, const char *out, void *arg)
{
	(void)arg;
	int aur_ok = pkgdb_check_ok(1, ok, check_job ? job_status(check_job) : 0, out);
	if (!aur_ok)
		upd_failed = 1;
	if (!upd_failed)
		pkgdb_updates_save(repo_said ? repo_said : "", out);
	check_job = NULL;
	int before = updates.n;
	if (aur_ok)
		pkgdb_parse_updates(out, &updates, "aur");
	upd_aur = updates.n - before;
	upd_checked = 1;
	upd_when = time(NULL);
	upd_show();
}

static void repo_checked(int ok, const char *out, void *arg)
{
	(void)arg;
	upd_failed = !pkgdb_check_ok(0, ok, check_job ? job_status(check_job) : -1, out);
	check_job = NULL;
	pkgs_free(&updates);
	if (!upd_failed)
		pkgdb_parse_updates(out, &updates, "");
	free(repo_said);
	repo_said = strdup(out ? out : "");
	upd_aur = 0;
	if (pkgdb_has("yay")) {
		char **argv = pkgdb_check_argv(1);
		check_job = argv ? job_run(argv, "/", NULL, 1, NULL, aur_checked, NULL) : NULL;
		if (!check_job)
			aur_checked(0, "error", NULL);
		return;
	}
	aur_checked(1, "", NULL);
}

static void check_updates(void)
{
	if (check_job || run_busy())
		return;
	upd_checked = 0;
	pkgs_free(&updates);
	char **argv = pkgdb_check_argv(0);
	check_job = argv ? job_run(argv, "/", NULL, 1, NULL, repo_checked, NULL) : NULL;
	if (!check_job)
		repo_checked(0, "", NULL);
	upd_show();
}

static void check_clicked(Widget *w)
{
	(void)w;
	check_updates();
	if (!news_ok)
		refresh_news();
}

static void updated(int ok)
{
	(void)ok;
	reload_installed();
	check_updates();
	if (tray_c && tray_c->value != TRAY_HIDE)
		tray_notify_updated();
}

static void tray_toggled(Widget *w)
{
	(void)w;
	save_settings();
	tray_sync_setting(tray_c->value);
}

static void news_got(const NewsItem *items, int n, int ok)
{
	news_done_flag = 1;
	news_ok = ok;
	nnews = n < MAX_NEWS ? n : MAX_NEWS;
	if (nnews > 0)
		memcpy(news_items, items, (size_t)nnews * sizeof *items);
	if (news_b)
		news_b->disabled = nnews == 0;
	if (win)
		ui_redraw(win);
}

static void refresh_news(void)
{
	news_done_flag = 0;
	news_ok = 0;
	nnews = 0;
	if (news_b)
		news_b->disabled = 1;
	news_fetch(news_got);
}

static void news_clicked(Widget *w)
{
	(void)w;
	if (nnews > 0)
		news_open_dialog(news_items, nnews);
}

static void news_bar_draw(Widget *wd, Surface *s)
{
	int warn = nnews > 0 && news_items[0].alert;
	RGB bg = warn ? (RGB){255, 245, 200} : C_WINDOW;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, bg);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	int tx = wd->x + 6;
	if (warn) {
		rows_icon(s, "dialog-warning", wd->x + 5, wd->y + (wd->h - 16) / 2, 16);
		tx += 20;
	}
	char line[340];
	if (!news_done_flag)
		snprintf(line, sizeof line, "%s", _("Checking Arch Linux news..."));
	else if (!news_ok || !nnews)
		snprintf(line, sizeof line, "%s", _("Arch Linux news couldn't be loaded."));
	else if (*news_items[0].date)
		snprintf(line, sizeof line, _("Arch News (%s): %s"), news_items[0].date, news_items[0].title);
	else
		snprintf(line, sizeof line, _("Arch News: %s"), news_items[0].title);
	text(s, tx, baseline(wd->y, wd->h), wd->x + wd->w - tx - 6, news_ok && nnews ? C_TEXT : C_GRAYTEXT, line, warn);
}

static int news_bar_event(Widget *wd, XEvent *e)
{
	(void)wd;
	if (e->type == ButtonPress && e->xbutton.button == Button1 && nnews > 0) {
		news_open_dialog(news_items, nnews);
		return 1;
	}
	return 0;
}

static void install_updates(Widget *w)
{
	(void)w;
	if (!updates.n)
		return;
	int repo = updates.n - upd_aur;
	if (repo > 0)
		run_start(RUN_UPGRADE, NULL, 0, _("Installing Updates"), upd_aur > 0, updated);
	else
		run_start(RUN_AUR_UPGRADE, NULL, 0, _("Installing Updates"), 0, updated);
}

static void note_draw(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_INFO);
	fill(s->pm, wd->x, wd->y, wd->w, 1, C_TEXT);
	fill(s->pm, wd->x, wd->y + wd->h - 1, wd->w, 1, C_TEXT);
	fill(s->pm, wd->x, wd->y, 1, wd->h, C_TEXT);
	fill(s->pm, wd->x + wd->w - 1, wd->y, 1, wd->h, C_TEXT);
	text(s, wd->x + 8, baseline(wd->y, wd->h), wd->w - 16, C_TEXT, wd->text, 0);
}

/* ---------- Maintenance (orphans and package caches) ---------- */

static void orphans_free(void)
{
	for (int i = 0; i < norphans; i++)
		free(orphan_names[i]);
	free(orphan_names);
	orphan_names = NULL;
	norphans = 0;
	orphan_bytes = 0;
}

static int orph_count(void)
{
	return norphans;
}

static int orph_height(int i, int sel)
{
	(void)i;
	return sel ? ROW_H + 34 : ROW_H;
}

static void orph_draw(Surface *s, int i, int sel, int x, int y, int w, int h)
{
	(void)h;
	const char *nm = orphan_names[i];
	const Pkg *p = installed_pkg(nm);
	RGB ink = sel ? C_SELTEXT : C_TEXT, dim = sel ? (RGB){200, 208, 232} : C_GRAYTEXT;
	BFont *f = ui_font(0);
	rows_icon(s, p ? p->icon : NULL, x + 4, y + 4, 16);
	char sz[32];
	size_text(p ? p->size : -1, sz, sizeof sz);
	int sw = font_width(f, sz, -1), by = baseline(y, ROW_H);
	font_draw(f, s, x + w - 8 - sw, by, ink, sz, -1);
	int tx = x + 26, tw = w - 26 - sw - 18;
	text(s, tx, by, tw, ink, nm, sel);
	if (!sel && p && p->desc) {
		int nw = font_width(f, nm, -1) + 8;
		if (nw < tw)
			text(s, tx + nw, by, tw - nw, dim, p->desc, 0);
	}
	if (!sel)
		return;
	if (p && p->desc)
		text(s, tx, y + ROW_H + font_ascent(f), w - 26 - 100, dim, p->desc, 0);
	int bw = 75, bx = x + w - 8 - bw;
	rows_button(s, bx, y + ROW_H + 5, bw, 23, _("Remove"), 0, run_busy());
}

static void maint_done(int ok)
{
	(void)ok;
	reload_installed();
	reload_maintenance();
}

static void remove_one_orphan_sure(int yes, void *arg)
{
	char *name = arg;
	if (yes && name) {
		const char *names[1] = {name};
		run_start(RUN_REMOVE, names, 1, _("Removing Unused Packages"), 0, maint_done);
	}
	free(name);
}

static int orph_click(int i, int x, int y, int w, int h)
{
	(void)h;
	int bx = w - 8 - 75, by = ROW_H + 5;
	if (x >= bx && x < bx + 75 && y >= by && y < by + 23 && !run_busy()) {
		char t[300];
		snprintf(t, sizeof t, _("Remove unused dependency %s?"), orphan_names[i]);
		ui_confirm(_("Add/Remove Programs"), t, "dialog-question", _("Remove"), _("Cancel"),
		           remove_one_orphan_sure, strdup(orphan_names[i]));
		return 1;
	}
	return 0;
}

static const RowsKind orph_kind = {.count = orph_count, .height = orph_height, .draw = orph_draw, .click = orph_click};

static void remove_all_orphans_sure(int yes, void *arg)
{
	(void)arg;
	if (!yes || !norphans)
		return;
	run_start(RUN_REMOVE, (const char *const *)orphan_names, norphans, _("Removing Unused Packages"), 0, maint_done);
}

static void remove_all_orphans(Widget *w)
{
	(void)w;
	if (!norphans || run_busy())
		return;
	char sz[32], t[300];
	size_text(orphan_bytes, sz, sizeof sz);
	snprintf(t, sizeof t, P_("Remove %d unused dependency (%s)?", "Remove all %d unused dependencies (%s)?", norphans),
	         norphans, sz);
	ui_confirm(_("Add/Remove Programs"), t, "dialog-question", _("Remove"), _("Cancel"), remove_all_orphans_sure, NULL);
}

static void clean_pac_sure(int yes, void *arg)
{
	(void)arg;
	if (yes)
		run_start(RUN_CLEAN_CACHE, NULL, 0, _("Cleaning Package Cache"), 0, maint_done);
}

static void clean_pac_clicked(Widget *w)
{
	(void)w;
	if (run_busy())
		return;
	char sz[32], msg[600], local[PATH_MAX];
	pkgdb_local_dir(local, sizeof local);
	if (pkgcache_busy(local, "/proc")) {   /* (what it has just downloaded isn't installed yet) */
		ui_message(_("Add/Remove Programs"), _("pacman is running: its cache can't be cleaned now. Try again when it has finished."));
		return;
	}
	size_text(pac_free_bytes, sz, sizeof sz);
	if (pac_free_bytes <= 0)
		snprintf(msg, sizeof msg, "%s", _("Remove the folders that pacman's downloads left behind in its cache?"));
	else if (pkgdb_has("paccache"))
		snprintf(msg, sizeof msg, _("Free %s from pacman's cache? The 2 latest versions of each installed package "
		                            "are kept, and nothing of packages no longer installed."), sz);
	else
		snprintf(msg, sizeof msg, _("Free %s from pacman's cache? Only the installed version of each package is "
		                            "kept."), sz);
	size_t ml = strlen(msg);
	if (pac_free_bytes > 0 && pac_folders)
		snprintf(msg + ml, sizeof msg - ml, " %s", _("The folders its downloads left behind go too."));
	ui_confirm(_("Add/Remove Programs"), msg, "dialog-question", _("Clean Cache"), _("Cancel"), clean_pac_sure, NULL);
}

static void clean_yay_sure(int yes, void *arg)
{
	(void)arg;
	if (!yes)
		return;
	if (pkgdb_clean_yay_cache() != 0)
		ui_message(_("Add/Remove Programs"), _("Some files in the AUR build cache couldn't be removed."));
	reload_maintenance();
}

static void clean_yay_clicked(Widget *w)
{
	(void)w;
	if (run_busy())
		return;
	ui_confirm(_("Add/Remove Programs"), _("Remove all downloaded source and build files from yay's cache?"),
	           "dialog-question", _("Clean Cache"), _("Cancel"), clean_yay_sure, NULL);
}

static void reload_maintenance(void)
{
	orphans_free();
	norphans = pkgdb_orphans(&orphan_names);
	orphan_bytes = 0;
	for (int i = 0; i < norphans; i++) {
		const Pkg *p = installed_pkg(orphan_names[i]);
		if (p && p->size > 0)
			orphan_bytes += p->size;
	}
	char sz[32], t[256];
	if (norphans) {
		size_text(orphan_bytes, sz, sizeof sz);
		snprintf(t, sizeof t, P_("%d unused dependency (%s):", "%d unused dependencies (%s):", norphans), norphans, sz);
	} else
		snprintf(t, sizeof t, "%s", _("Unused dependencies (orphans):"));
	ui_set_text(orph_l, t);
	orph_rm_all->disabled = !norphans || run_busy();
	rows_set_empty(orphan_rows, _("No unused dependencies found."));
	rows_reset(orphan_rows);

	char dir[PATH_MAX];
	pkgdb_pacman_cache_dir(dir, sizeof dir);
	pac_cache_bytes = pkgdb_dir_size(dir);
	/* (what cleaning would free, counted as it will be done: nothing to free, nothing to click) */
	pac_free_bytes = pac_cache_bytes > 0 ? pkgdb_cache_freeable(dir, &installed, pkgdb_has("paccache") ? 2 : 0) : 0;
	pac_folders = pkgcache_folders(dir);
	if (pac_cache_bytes > 0 || pac_folders) {
		char fr[32];
		size_text(pac_cache_bytes > 0 ? pac_cache_bytes : 0, sz, sizeof sz);
		size_text(pac_free_bytes, fr, sizeof fr);
		if (pac_free_bytes > 0)
			snprintf(t, sizeof t, _("Pacman package cache: %s (%s can be freed)"), sz, fr);
		else if (pac_folders)
			snprintf(t, sizeof t, _("Pacman package cache: %s (folders left behind)"), sz);
		else
			snprintf(t, sizeof t, _("Pacman package cache: %s (nothing to free)"), sz);
	} else
		snprintf(t, sizeof t, "%s", _("Pacman package cache: empty"));
	ui_set_text(pac_cache_l, t);
	pac_clean_b->disabled = (pac_free_bytes <= 0 && !pac_folders) || run_busy();

	pkgdb_yay_cache_dir(dir, sizeof dir);
	yay_cache_bytes = pkgdb_dir_size(dir);
	if (yay_cache_bytes > 0) {
		size_text(yay_cache_bytes, sz, sizeof sz);
		snprintf(t, sizeof t, _("AUR build cache (yay): %s"), sz);
	} else
		snprintf(t, sizeof t, "%s", _("AUR build cache (yay): empty"));
	ui_set_text(yay_cache_l, t);
	yay_clean_b->disabled = yay_cache_bytes <= 0 || run_busy();

	if (page == P_MAINT) {
		long long tot = (orphan_bytes > 0 ? orphan_bytes : 0) + pac_free_bytes + (yay_cache_bytes > 0 ? yay_cache_bytes : 0);
		size_text(tot, sz, sizeof sz);
		if (tot > 0)
			snprintf(t, sizeof t, _("Orphans and caches: %s can be freed"), sz);
		else if (pac_folders)   /* (no space to speak of, but something to clean) */
			snprintf(t, sizeof t, "%.250s", pac_cache_l->text);
		else
			snprintf(t, sizeof t, "%s", _("Orphans and caches: nothing to free"));
		status_text(t);
	}
	ui_redraw(win);
}

/* ---------- the window ---------- */

static void status_draw(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	text(s, wd->x + 4, baseline(wd->y, wd->h), wd->w - 8, C_TEXT, wd->text, 0);
}

static void on_page(int p, Widget *w)
{
	page_widgets[p][npage_widgets[p]++] = w;
}

static void show_page(int p)
{
	page = p;
	for (int k = 0; k < NPAGES; k++)
		for (int i = 0; i < npage_widgets[k]; i++)
			page_widgets[k][i]->hidden = k != p;
	catalog_show(p == P_LIST);
	layout(win);
	switch (p) {
	case P_LIST:
		break;
	case P_UPDATES:
		if (!upd_checked && !check_job && !use_recent_check())
			check_updates();
		if (!news_done_flag)
			refresh_news();
		upd_show();
		win->focus = rows_widget(upd_rows_w);
		break;
	default:
		reload_maintenance();
		win->focus = rows_widget(orphan_rows);
		break;
	}
	ui_redraw(win);
}

static void layout(UiWindow *uw)
{
	side_fit();
	int W = uw->w, H = uw->h, sb = 20, mx = side_w + 10, mw = W - mx - 6, bottom = H - sb - 4;
	side->x = 6, side->y = 6, side->w = side_w, side->h = bottom - 6;
	status->x = 2, status->y = H - sb - 2, status->w = W - 4, status->h = sb;
	catalog_layout(mx, 8, mw, bottom - 8);
	/* Updates */
	int cbw = ui_text_w(check_b->text, 0) + 22;
	if (cbw < 90)
		cbw = 90;
	check_b->x = mx + mw - cbw, check_b->y = 7, check_b->w = cbw;
	upd_l->x = mx, upd_l->y = 11, upd_l->w = check_b->x - mx - 8;
	int nbw = ui_text_w(news_b->text, 0) + 22;
	if (nbw < 100)
		nbw = 100;
	news_b->x = mx + mw - nbw, news_b->y = 36, news_b->w = nbw;
	news_bar->x = mx, news_bar->y = 36, news_bar->w = news_b->x - mx - 6, news_bar->h = 23;
	Widget *ur = rows_widget(upd_rows_w);
	note->x = mx, note->y = bottom - 30 - 30, note->w = mw, note->h = 26;
	ur->x = mx, ur->y = 66, ur->w = mw, ur->h = note->y - 6 - 66;
	int ibw = ui_text_w(install_b->text, 0) + 24;
	if (ibw < 115)
		ibw = 115;
	install_b->x = mx + mw - ibw, install_b->y = bottom - 24, install_b->w = ibw;
	int tlw = ui_text_w(tray_l->text, 0);
	tray_l->x = mx, tray_l->y = bottom - 21, tray_l->w = tlw;
	int tcw = 0;
	for (int i = 0; i < tray_c->nitems; i++) {
		int w = ui_text_w(tray_c->items[i], 0) + 28;
		if (w > tcw)
			tcw = w;
	}
	int tavail = install_b->x - (mx + tlw + 6) - 10;
	if (tcw > tavail)
		tcw = tavail;
	if (tcw < 60)
		tcw = 60;
	tray_c->x = mx + tlw + 6, tray_c->y = bottom - 24, tray_c->w = tcw;
	/* Maintenance */
	int rbw = ui_text_w(orph_rm_all->text, 0) + 24;
	if (rbw < 105)
		rbw = 105;
	orph_rm_all->x = mx + mw - rbw, orph_rm_all->y = 7, orph_rm_all->w = rbw;
	orph_l->x = mx, orph_l->y = 11, orph_l->w = orph_rm_all->x - mx - 8;
	int cg_h = 122;
	cache_g->x = mx, cache_g->y = bottom - cg_h - 4, cache_g->w = mw, cache_g->h = cg_h;
	Widget *orr = rows_widget(orphan_rows);
	orr->x = mx, orr->y = 36, orr->w = mw, orr->h = cache_g->y - 8 - 36;
	int clw = ui_text_w(pac_clean_b->text, 0) + 24;
	if (clw < 105)
		clw = 105;
	int cx = mx + 12, cbx = mx + mw - 12 - clw, clen = cbx - cx - 8;
	pac_cache_l->x = cx, pac_cache_l->y = cache_g->y + 22, pac_cache_l->w = clen;
	pac_cache_d->x = cx, pac_cache_d->y = cache_g->y + 40, pac_cache_d->w = clen;
	pac_clean_b->x = cbx, pac_clean_b->y = cache_g->y + 27, pac_clean_b->w = clw;
	yay_cache_l->x = cx, yay_cache_l->y = cache_g->y + 70, yay_cache_l->w = clen;
	yay_cache_d->x = cx, yay_cache_d->y = cache_g->y + 88, yay_cache_d->w = clen;
	yay_clean_b->x = cbx, yay_clean_b->y = cache_g->y + 75, yay_clean_b->w = clw;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (sym == XK_F5) {
		catalog_again();
		reload_installed();
		if (page == P_UPDATES) {
			check_updates();
			refresh_news();
		} else if (page == P_MAINT)
			reload_maintenance();
		return 1;
	}
	if (sym == XK_Escape)   /* (as Windows': Esc doesn't close it, half-way through choosing something) */
		return 1;
	if ((state & Mod1Mask) && sym >= XK_1 && sym < XK_1 + NPAGES) {
		show_page((int)(sym - XK_1));
		return 1;
	}
	return 0;
}

static void closed(UiWindow *uw)
{
	if (run_busy()) {
		ui_message(_("Add/Remove Programs"), _("Wait until the changes being made are done."));
		return;
	}
	catalog_stop();
	if (check_job) {
		job_cancel(check_job);
		check_job = NULL;
	}
	ui_close(uw);
	ui_quit();
}

/* Updates */
static void make_updates(const Config *cf)
{
	upd_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, "");
	upd_l->value = 1;
	check_b = ui_add(win, UI_BUTTON, 0, 0, 90, 23, _("Check Now"));
	check_b->on_change = check_clicked;
	news_bar = ui_add(win, UI_CUSTOM, 0, 0, 10, 23, "");
	news_bar->draw = news_bar_draw;
	news_bar->event = news_bar_event;
	news_b = ui_add(win, UI_BUTTON, 0, 0, 100, 23, _("Read News..."));
	news_b->disabled = 1;
	news_b->on_change = news_clicked;
	upd_rows_w = rows_add(win, 0, 0, 10, 10, &upd_kind);
	rows_set_empty(upd_rows_w, "");
	note = ui_add(win, UI_CUSTOM, 0, 0, 10, 26, "");
	note->draw = note_draw;
	tray_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("System tray icon:"));
	tray_c = ui_add(win, UI_COMBO, 0, 0, 220, 21, "");
	const char *tmodes[] = {_("Only when updates are available"), _("Always show"), _("Hide")};
	ui_set_items(tray_c, tmodes, 3);
	tray_c->value = tray_mode_from_config(cf);
	tray_c->on_change = tray_toggled;
	install_b = ui_add(win, UI_BUTTON, 0, 0, 115, 23, _("Install Updates"));
	install_b->is_default = 1;
	install_b->on_change = install_updates;
	Widget *p2[] = {upd_l, check_b, news_bar, news_b, rows_widget(upd_rows_w), note, tray_l, tray_c, install_b};
	for (size_t i = 0; i < sizeof p2 / sizeof *p2; i++)
		on_page(P_UPDATES, p2[i]);
}

/* Maintenance */
static void make_maintenance(void)
{
	orph_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, "");
	orph_l->value = 1;
	orph_rm_all = ui_add(win, UI_BUTTON, 0, 0, 110, 23, _("Remove All"));
	orph_rm_all->disabled = 1;
	orph_rm_all->on_change = remove_all_orphans;
	orphan_rows = rows_add(win, 0, 0, 10, 10, &orph_kind);
	cache_g = ui_add(win, UI_GROUP, 0, 0, 10, 122, _("Package caches"));
	pac_cache_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, "");
	pac_cache_l->value = 1;
	pac_cache_d = ui_add(win, UI_LABEL, 0, 0, 10, 16,
	                     pkgdb_has("paccache") ? _("Keeps the 2 latest versions of each installed package, and nothing "
	                                               "of the others.")
	                                           : _("Keeps only the installed version of each package."));
	pac_clean_b = ui_add(win, UI_BUTTON, 0, 0, 110, 23, _("Clean Cache"));
	pac_clean_b->disabled = 1;
	pac_clean_b->on_change = clean_pac_clicked;
	yay_cache_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, "");
	yay_cache_l->value = 1;
	yay_cache_d = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("Downloaded source and build files kept by yay."));
	yay_clean_b = ui_add(win, UI_BUTTON, 0, 0, 110, 23, _("Clean Cache"));
	yay_clean_b->disabled = 1;
	yay_clean_b->on_change = clean_yay_clicked;
	Widget *p3[] = {orph_l, orph_rm_all, rows_widget(orphan_rows), cache_g, pac_cache_l, pac_cache_d, pac_clean_b,
	                yay_cache_l, yay_cache_d, yay_clean_b};
	for (size_t i = 0; i < sizeof p3 / sizeof *p3; i++)
		on_page(P_MAINT, p3[i]);
}

/* the page asked for on the command line */
static int first_page(int argc, char **argv)
{
	int first = P_LIST;
	if (argc > 1 && !strcmp(argv[1], "updates"))
		first = P_UPDATES;
	else if (argc > 1 && !strcmp(argv[1], "maintenance"))
		first = P_MAINT;
	return first;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "--tray"))
		return tray_main();
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-programs");
	if (ui_init()) {
		fprintf(stderr, "deskpad-programs: can't open the display\n");
		return 1;
	}
	if (!pkgdb_has("pacman")) {
		ui_message(_("Add/Remove Programs"), _("pacman isn't installed: Add/Remove Programs works with pacman's "
		                                       "packages (Arch Linux and the systems made from it)."));
		ui_run();
		return 1;
	}
	int W = 860, H = 578;   /* (no more than the screen has, big text and all) */
	int sw, sh;
	ui_monitor_size(&sw, &sh);
	W = W > sw - 20 ? sw - 20 : W, H = H > sh - 70 ? sh - 70 : H;
	win = ui_window(_("Add/Remove Programs"), W, H, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-programs");
	win->on_resize = layout;
	win->on_key = on_key;
	win->alt_keys = "123";   /* (Alt and a number: that page) */
	win->on_close = closed;
	char path[1024];
	settings_path(path, sizeof path);
	Config *cf = config_load(path);

	side = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	side->draw = side_draw;
	side->event = side_event;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = status_draw;

	catalog_make(win, cf);
	make_updates(cf);
	make_maintenance();
	config_free(cf);

	layout(win);
	reload_installed();
	show_page(first_page(argc, argv));
	ui_show(win);
	ui_run();
	orphans_free();
	return 0;
}
