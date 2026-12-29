/* deskpad-programs: Add/Remove Programs, as Windows 2000's: the programs installed (each with its size, its
 * version and a Remove button), new ones to add (found by searching pacman's repositories, and the AUR with
 * yay, or by package group) and the updates. `deskpad-programs add|updates` opens on that page. */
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

enum { P_INSTALLED, P_ADD, P_UPDATES, P_MAINT, NPAGES };
#define TEXT_X (26 + ROWS_CHECK)   /* (a row's text, past its check box and its icon) */
#define ROW_H 24
#define MAX_UPD_ROWS 4096

static UiWindow *win;
static int page;
static Widget *side, *status;
static int side_w = 112;

/* the programs installed */
static PkgList installed;
static int shown[16384], nshown;
static Rows *inst_rows;
static Widget *inst_l, *sort_l, *sort_c, *apps_only, *inst_total, *take_b;
static Ticks to_take;           /* (those ticked, to be removed together) */

/* adding: what there is, what's shown of it, the groups */
static PkgList all;             /* (the repositories' packages, in the order chosen: read once, and narrowed down as something's typed) */
static PkgList others;          /* (the chosen group's; or the AUR's answer to what's typed) */
static const Pkg **found;       /* (those shown, of either) */
static int nfound;
static long long all_when = -1; /* (when the lists they were read from last changed; -1: to be read) */
static Words typed;
static Group *groups;
static int ngroups;
static int groups_stale = 1;   /* (asked of pacman when they're first looked at, not as the window opens) */
static Rows *found_rows, *group_rows;
static Widget *find_l, *find_e, *find_b, *aur_c, *groups_l, *group_sum, *group_b, *asort_l, *asort_c, *put_b;
static Ticks to_put;            /* (those ticked, to be installed together) */
static Ticks going;             /* (and those of either, as they were when the button was pressed) */
static Job *all_job, *aur_job;
static char searched[256], found_group[96];   /* (what's typed; the group chosen, "" none) */
static char aur_asked[256];                    /* (what the AUR was last asked for) */
static int aur_due;                            /* (and it's to be asked again, once that's over) */
static long long sel_download = -2;   /* (the chosen result's download: -2 not worked out yet) */
static int sel_download_n;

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
static void reload_installed(void);
static void reload_maintenance(void);
static void read_all(void);
static void group_summary(void);
static void check_updates(void);
static void refresh_news(void);
static void ticks_shown(void);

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
	config_set_bool(c, "programs", "start_menu_only", apps_only->value);
	config_set_int(c, "programs", "sort", sort_c->value);
	config_set_bool(c, "programs", "search_aur", aur_c->value);
	config_set_int(c, "programs", "add_sort", asort_c->value);
	config_set_int(c, "programs", "tray_mode", tray_c->value);
	config_set_bool(c, "programs", "tray_check", tray_c->value != TRAY_HIDE);
	config_save(c, path);
	config_free(c);
}

/* ---------- helpers ---------- */

static const char *title_of(const Pkg *p)
{
	return p->app ? p->app : p->name;
}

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

/* ---------- the side bar ---------- */

static const char *const side_icons[NPAGES] = {"deskpad-programs", "deskpad-programs-add",
                                               "deskpad-programs-update", "deskpad-cleanup"};

static const char *side_label(int i, char *buf, size_t n)
{
	switch (i) {
	case P_INSTALLED: return _("Change or Remove Programs");
	case P_ADD: return _("Add New Programs");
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

/* ---------- Change or Remove Programs ---------- */

static int cmp_shown(const void *a, const void *b)
{
	const Pkg *p = &installed.v[*(const int *)a], *q = &installed.v[*(const int *)b];
	switch (sort_c ? sort_c->value : 0) {
	case 1:
		if (p->size != q->size)
			return p->size < q->size ? 1 : -1;
		break;
	case 2:
		if (p->installed_on != q->installed_on)
			return p->installed_on < q->installed_on ? 1 : -1;
		break;
	case 3:   /* (installed by you first, then what came as something's dependency) */
		if (p->explicit_ != q->explicit_)
			return q->explicit_ - p->explicit_;
		break;
	}
	return i18n_natural(title_of(p), title_of(q));
}

static void fill_shown(void)
{
	nshown = 0;
	long long total = 0;
	for (int i = 0; i < installed.n && nshown < (int)(sizeof shown / sizeof *shown); i++) {
		const Pkg *p = &installed.v[i];
		if (apps_only->value && (!p->app || !p->explicit_))   /* (unticked: every package, dependencies too) */
			continue;
		shown[nshown++] = i;
		total += p->size;
	}
	qsort(shown, (size_t)nshown, sizeof *shown, cmp_shown);
	char sz[32], t[160];
	size_text(total, sz, sizeof sz);
	snprintf(t, sizeof t, apps_only->value ? _("%d programs, %s") : _("%d packages, %s"), nshown, sz);
	ui_set_text(inst_total, t);
	if (win->w > 0)
		layout(win);   /* (it goes right, under the sizes: as wide as it is now) */
	rows_reset(inst_rows);
}

static int inst_count(void)
{
	return nshown;
}

#define INST_BUTTON_Y (ROW_H + 68)   /* (the chosen one's Remove button, under its four lines of details) */

static int inst_height(int i, int sel)
{
	(void)i;
	return sel ? INST_BUTTON_Y + 30 : ROW_H;
}

static void inst_draw(Surface *s, int i, int sel, int x, int y, int w, int h)
{
	(void)h;
	const Pkg *p = &installed.v[shown[i]];
	RGB ink = sel ? C_SELTEXT : C_TEXT, dim = sel ? (RGB){200, 208, 232} : C_GRAYTEXT;
	rows_check(s, x + 4, y + 5, ticks_at(&to_take, p->name) >= 0);
	rows_icon(s, p->icon, x + 4 + ROWS_CHECK, y + 4, 16);
	char sz[32];
	size_text(p->size, sz, sizeof sz);
	BFont *f = ui_font(0);
	int sw = font_width(f, sz, -1), kw = font_width(f, _("Size"), -1), by = baseline(y, ROW_H);
	font_draw(f, s, x + w - 8 - sw, by, ink, sz, -1);
	font_draw(f, s, x + w - 8 - 70 - kw, by, ink, _("Size"), -1);
	int tx = x + TEXT_X, tw = w - TEXT_X - 90;
	if (p->app && !sel)
		text(s, tx, by, tw, ink, p->app, 0);
	else if (!sel && p->desc) {   /* (a package that isn't a program: what it is, gray, after its name) */
		char t[300];
		if (!p->explicit_)   /* (and that it came as a dependency) */
			snprintf(t, sizeof t, "%s  (%s)", p->desc, _("dependency"));
		text(s, tx, by, tw, ink, p->name, 0);
		int nw = font_width(f, p->name, -1) + 8;
		if (nw < tw)
			text(s, tx + nw, by, tw - nw, dim, p->explicit_ ? p->desc : t, 0);
	} else
		text(s, tx, by, tw, ink, title_of(p), sel);
	if (!sel)
		return;
	/* its details, right-aligned under the size as Windows had them; then the button */
	char date[64] = "-", src[64];
	if (p->installed_on) {
		struct tm tm;
		localtime_r(&p->installed_on, &tm);
		strftime(date, sizeof date, "%x", &tm);
	}
	snprintf(src, sizeof src, "%s", !*p->repo ? "-" : strcmp(p->repo, "aur") ? p->repo : _("the AUR"));
	const char *keys[4] = {_("Version"), _("Installed on"), _("Installed"), _("From")},
	           *vals[4] = {p->version, date, p->explicit_ ? _("by you") : _("as a dependency"), src};
	for (int k = 0; k < 4; k++) {
		int ly = y + ROW_H + k * 16 + font_ascent(f);
		int vw = 110;
		font_draw_fit(f, s, x + w - 8 - vw, ly, vw, ink, vals[k]);
		font_draw(f, s, x + w - 8 - vw - 8 - font_width(f, keys[k], -1), ly, ink, keys[k], -1);
	}
	if (p->desc)
		text(s, tx, y + ROW_H + font_ascent(f), w - TEXT_X - 260, dim, p->desc, 0);
	if (p->app && strcmp(p->app, p->name))
		text(s, tx, y + ROW_H + 16 + font_ascent(f), w - TEXT_X - 260, dim, p->name, 0);
	const char *hint = _("To remove this program from your computer, click Remove.");
	int bw = 75, bx = x + w - 8 - bw, bby = y + INST_BUTTON_Y;
	int hw = font_width(f, hint, -1);
	if (bx - 10 - hw > tx)
		font_draw(f, s, bx - 10 - hw, bby + 4 + font_ascent(f), ink, hint, -1);
	rows_button(s, bx, bby, bw, 23, _("Remove"), 0, run_busy());
}

static void removed(int ok)
{
	(void)ok;
	reload_installed();
}

static void remove_sure(int yes, void *arg)
{
	char *name = arg;
	if (yes && name) {
		const char *names[1] = {name};
		run_start(RUN_REMOVE, names, 1, _("Removing a Program"), 0, removed);
	}
	free(name);
}

/* what goes with them: those pacman takes out too, that aren't of them ("": none, or it can't be told) */
static void goes_too(const char *const *names, int n, char *out, size_t size)
{
	char *also = pkgdb_removes(names, n);
	Ticks them = {0}, others_too = {0};
	for (int i = 0; i < n; i++)
		ticks_set(&them, names[i], 0, 1);
	for (char *rest = also, *ln; (ln = pkgdb_line(&rest));)
		if (*ln && ticks_at(&them, ln) < 0)
			ticks_set(&others_too, ln, 0, 1);
	ticks_say(&others_too, out, size);
	free(them.v), free(others_too.v), free(also);
}

static void ask_remove(const Pkg *p)
{
	char t[2400], list[1800];
	goes_too((const char *const[]){p->name}, 1, list, sizeof list);
	if (*list)
		snprintf(t, sizeof t,
		         _("Remove %s from your computer?\n\nWhat was installed only for it goes too: %s."), title_of(p), list);
	else
		snprintf(t, sizeof t, _("Remove %s from your computer?"), title_of(p));
	ui_confirm(_("Add/Remove Programs"), t, "dialog-question", _("Remove"), _("Cancel"), remove_sure,
	           strdup(p->name));
}

/* those ticked, together */
static void take_sure(int yes, void *arg)
{
	(void)arg;
	int n;
	const char **names = yes ? ticks_names(&going, -1, &n) : NULL;
	if (names && n)
		run_start(RUN_REMOVE, names, n, _("Removing Programs"), 0, removed);
	free(names);
}

static void take_clicked(Widget *w)
{
	(void)w;
	const Pkg *one = to_take.n ? pkgs_find(&installed, to_take.v[0].name) : NULL;
	if (!one || run_busy())
		return;
	if (to_take.n == 1) {
		ask_remove(one);
		return;
	}
	ticks_copy(&going, &to_take);
	int n;
	const char **names = ticks_names(&going, -1, &n);
	if (!names)
		return;
	char t[4000], these[1800], list[1800];
	ticks_say(&going, these, sizeof these);
	goes_too(names, n, list, sizeof list);
	free(names);
	int l = snprintf(t, sizeof t, _("Remove these programs from your computer?\n\n%s."), these);
	if (*list) {
		l += snprintf(t + l, sizeof t - (size_t)l, "\n\n");
		snprintf(t + l, sizeof t - (size_t)l, _("What was installed only for them goes too: %s."), list);
	}
	ui_confirm(_("Add/Remove Programs"), t, "dialog-question", _("Remove"), _("Cancel"), take_sure, NULL);
}

static int inst_check(int i)
{
	const char *name = installed.v[shown[i]].name;
	ticks_set(&to_take, name, 0, ticks_at(&to_take, name) < 0);
	ticks_shown();
	return 1;
}

static int inst_click(int i, int x, int y, int w, int h)
{
	(void)h;
	int bx = w - 8 - 75, by = INST_BUTTON_Y;
	if (x >= bx && x < bx + 75 && y >= by && y < by + 23 && !run_busy()) {
		ask_remove(&installed.v[shown[i]]);
		return 1;
	}
	return 0;
}

/* how wide a row's content is: its icon, its name (and what it is), the size's columns */
static int inst_width(int i)
{
	const Pkg *p = &installed.v[shown[i]];
	BFont *f = ui_font(0);
	int w = font_width(f, title_of(p), -1);
	if (!p->app && p->desc) {
		char t[400];
		snprintf(t, sizeof t, p->explicit_ ? "%s" : "%s  (%s)", p->desc, _("dependency"));
		w += 8 + font_width(f, t, -1);
	}
	return TEXT_X + w + 20 + 90;
}

static const RowsKind inst_kind = {.count = inst_count, .height = inst_height, .draw = inst_draw, .click = inst_click,
                                   .check = inst_check, .width = inst_width};

static void inst_options(Widget *w)
{
	(void)w;
	save_settings();
	fill_shown();
}

/* which of them are on the computer, since when, and as what */
static void mark_installed(PkgList *l)
{
	for (int i = 0; i < l->n; i++) {
		Pkg *p = &l->v[i];
		const Pkg *have = pkgs_find(&installed, p->name);
		p->installed = have != NULL;
		p->explicit_ = have && have->explicit_;
		p->installed_on = have ? have->installed_on : 0;
		if (have && !p->app && have->app)
			p->app = strdup(have->app);
		if (have && !p->icon && have->icon)
			p->icon = strdup(have->icon);
	}
}

static void reload_installed(void)
{
	pkgs_free(&installed);
	if (pkgdb_installed(&installed))
		rows_set_empty(inst_rows, _("pacman's list of installed packages couldn't be read."));
	fill_shown();
	char t[200];
	snprintf(t, sizeof t, _("%d packages installed"), installed.n);
	if (page == P_INSTALLED)
		status_text(t);
	/* (what's marked installed among the results, and the groups' counts, follow) */
	mark_installed(&all);
	mark_installed(&others);
	for (int i = to_put.n - 1; i >= 0; i--)   /* (what's in by now, or gone, is no longer ticked) */
		if (pkgs_find(&installed, to_put.v[i].name))
			ticks_set(&to_put, to_put.v[i].name, 0, 0);
	for (int i = to_take.n - 1; i >= 0; i--)
		if (!pkgs_find(&installed, to_take.v[i].name))
			ticks_set(&to_take, to_take.v[i].name, 0, 0);
	ticks_shown();
	if (page == P_ADD)
		read_all();
	groups_stale = 1;
	ui_redraw(win);
}

/* the groups and how much of each is installed: three questions to pacman, put off until the list is shown */
static void need_groups(void)
{
	if (!groups_stale)
		return;
	groups_stale = 0;
	free(groups);
	ngroups = pkgdb_groups(&groups);
}

/* ---------- Add New Programs ---------- */

static int found_count(void)
{
	return nfound;
}

static int found_height(int i, int sel)
{
	(void)i;
	return sel ? ROW_H + 64 : ROW_H;
}

static void found_draw(Surface *s, int i, int sel, int x, int y, int w, int h)
{
	(void)h;
	const Pkg *p = found[i];
	RGB ink = sel ? C_SELTEXT : C_TEXT, dim = sel ? (RGB){200, 208, 232} : C_GRAYTEXT;
	BFont *f = ui_font(0), *b = ui_font(1);
	if (!p->installed)
		rows_check(s, x + 4, y + 5, ticks_at(&to_put, p->name) >= 0);
	rows_icon(s, p->icon, x + 4 + ROWS_CHECK, y + 4, 16);
	int by = baseline(y, ROW_H), tx = x + TEXT_X;
	const char *right = p->installed ? _("Installed") : p->version;
	int rw = font_width(f, right, -1);
	font_draw(f, s, x + w - 8 - rw, by, p->installed ? dim : ink, right, -1);
	int tw = w - TEXT_X - rw - 20;
	font_draw_fit(sel ? b : f, s, tx, by, tw, ink, p->name);
	int nw = font_width(sel ? b : f, p->name, -1) + 8;
	if (!strcmp(p->repo, "aur") && nw + 40 < tw) {   /* (the AUR's: a tag) */
		const char *tag = "AUR";
		int gw = font_width(f, tag, -1) + 6;
		fill(s->pm, tx + nw, y + 5, gw, ROW_H - 10, sel ? C_SELECT : (RGB){244, 242, 236});
		bevel(s->pm, tx + nw, y + 5, gw, ROW_H - 10, BEVEL_THIN_IN);
		font_draw(f, s, tx + nw + 3, by, sel ? C_SELTEXT : C_TEXT, tag, -1);
		nw += gw + 8;
	}
	if (p->desc && nw < tw)
		text(s, tx + nw, by, tw - nw, dim, p->desc, 0);
	if (!sel)
		return;
	char l1[300], l2[300];
	if (!strcmp(p->repo, "aur")) {
		snprintf(l1, sizeof l1, _("Version %s, from the AUR: %d votes, popularity %.2f"), p->version, p->votes,
		         p->popularity);
		snprintf(l2, sizeof l2, "%s", p->out_of_date ? _("Flagged out of date by its users.")
		                                             : _("Built on your computer from its source."));
	} else {
		snprintf(l1, sizeof l1, _("Version %s, from %s"), p->version, *p->repo ? p->repo : "?");
		char sz[32];
		size_text(sel_download, sz, sizeof sz);
		if (p->installed)
			snprintf(l2, sizeof l2, "%s", _("It's already installed."));
		else if (sel_download < 0)
			snprintf(l2, sizeof l2, "%s", _("The download size couldn't be worked out."));
		else if (sel_download_n > 1)
			snprintf(l2, sizeof l2, _("Download: %s, with the %d packages it needs"), sz, sel_download_n - 1);
		else
			snprintf(l2, sizeof l2, _("Download: %s"), sz);
	}
	text(s, tx, y + ROW_H + font_ascent(f), w - TEXT_X - 100, ink, l1, 0);
	text(s, tx, y + ROW_H + 16 + font_ascent(f), w - TEXT_X - 100, p->out_of_date ? (RGB){255, 210, 120} : ink, l2, 0);
	int bw = 75, bx = x + w - 8 - bw;
	rows_button(s, bx, y + ROW_H + 34, bw, 23, p->installed ? _("Installed") : _("Install"), 0,
	            p->installed || run_busy());
}

static void installed_done(int ok)
{
	(void)ok;
	reload_installed();
}

static void aur_go(const char *name)
{
	const char *names[1] = {name};
	run_start(RUN_AUR_INSTALL, names, 1, _("Installing a Program"), 0, installed_done);
}

static int found_click(int i, int x, int y, int w, int h)
{
	(void)h;
	const Pkg *p = found[i];
	int bx = w - 8 - 75, by = ROW_H + 34;
	if (x < bx || x >= bx + 75 || y < by || y >= by + 23 || p->installed || run_busy())
		return 0;
	if (!strcmp(p->repo, "aur"))
		aur_review(p->name, aur_go);
	else {
		const char *names[1] = {p->name};
		run_start(RUN_INSTALL, names, 1, _("Installing a Program"), 0, installed_done);
	}
	return 1;
}

/* those ticked, together: the AUR's build scripts read one after another first, then the repositories' put in, then the AUR's */
static void put_aur(void)
{
	int n;
	const char **names = ticks_names(&going, 1, &n);
	if (names && n)
		run_start(RUN_AUR_INSTALL, names, n, _("Installing Programs"), 0, installed_done);
	free(names);
}

static void put_done(int ok)
{
	installed_done(ok);
	if (ok)
		put_aur();
}

static void put_next(const char *read_)   /* (the script just read; NULL: none yet) */
{
	int i = read_ ? ticks_at(&going, read_) + 1 : 0;
	while (i < going.n && !going.v[i].aur)
		i++;
	if (i < going.n) {
		aur_review(going.v[i].name, put_next);
		return;
	}
	int n;
	const char **names = ticks_names(&going, 0, &n);
	if (names && n)
		run_start(RUN_INSTALL, names, n, _("Installing Programs"), 0, put_done);
	else
		put_aur();
	free(names);
}

static void put_sure(int yes, void *arg)
{
	(void)arg;
	if (yes && !run_busy())
		put_next(NULL);
}

static void put_clicked(Widget *w)
{
	(void)w;
	if (!to_put.n || run_busy())
		return;
	ticks_copy(&going, &to_put);
	if (going.n == 1) {
		put_next(NULL);
		return;
	}
	int n, c = 0;
	const char **names = ticks_names(&going, 0, &n);
	long long dl = names && n ? pkgdb_download(names, n, &c) : -1;
	free(names);
	char t[2400], these[1800], sz[32];
	ticks_say(&going, these, sizeof these);
	int l = snprintf(t, sizeof t, _("Install these programs?\n\n%s."), these);
	if (dl >= 0) {
		size_text(dl, sz, sizeof sz);
		l += snprintf(t + l, sizeof t - (size_t)l, "\n\n");
		snprintf(t + l, sizeof t - (size_t)l, _("Download: %s"), sz);
	}
	ui_confirm(_("Add/Remove Programs"), t, "dialog-question", _("Install"), _("Cancel"), put_sure, NULL);
}

static int found_check(int i)
{
	const Pkg *p = found[i];
	if (p->installed)
		return 0;
	ticks_set(&to_put, p->name, !strcmp(p->repo, "aur"), ticks_at(&to_put, p->name) < 0);
	ticks_shown();
	return 1;
}

static void found_changed(int i)
{
	const Pkg *p = found[i];
	sel_download = -2, sel_download_n = 0;
	if (strcmp(p->repo, "aur") && !p->installed) {
		const char *names[1] = {p->name};
		sel_download = pkgdb_download(names, 1, &sel_download_n);
	}
}

static int found_width(int i)
{
	const Pkg *p = found[i];
	BFont *f = ui_font(0), *b = ui_font(1);
	int w = font_width(b, p->name, -1) + 8 + (strcmp(p->repo, "aur") ? 0 : font_width(f, "AUR", -1) + 14);
	if (p->desc)
		w += font_width(f, p->desc, -1);
	return TEXT_X + w + 20 + font_width(f, p->installed ? _("Installed") : p->version, -1) + 8;
}

static const RowsKind found_kind = {.count = found_count, .height = found_height, .draw = found_draw,
                                    .click = found_click, .changed = found_changed, .check = found_check, .width = found_width};

/* the results' order: by name (naturally: 0ad first, pkg2 before pkg10); how they're installed (by you, as a
   dependency, not at all); when they were installed (newest first); their repository, in pacman's order */
static int repo_rank(const char *r)
{
	static const char *const order[] = {"core", "extra", "multilib"};
	for (int i = 0; i < 3; i++)
		if (!strcmp(r, order[i]))
			return i;
	return strcmp(r, "aur") ? 3 : 4;
}

static int cmp_pkgs(const void *a, const void *b)
{
	const Pkg *p = a, *q = b;
	switch (asort_c ? asort_c->value : 0) {
	case 1: {
		int rp = p->installed ? !p->explicit_ : 2, rq = q->installed ? !q->explicit_ : 2;
		if (rp != rq)
			return rp - rq;
		break;
	}
	case 2:
		if (p->installed_on != q->installed_on)
			return p->installed_on < q->installed_on ? 1 : -1;
		break;
	case 3: {
		int rp = repo_rank(p->repo), rq = repo_rank(q->repo);
		if (rp != rq)
			return rp - rq;
		if (rp == 3 && strcmp(p->repo, q->repo))
			return strcmp(p->repo, q->repo);
		break;
	}
	}
	return i18n_natural(p->name, q->name);
}

static int cmp_found(const void *a, const void *b)
{
	return cmp_pkgs(*(const Pkg *const *)a, *(const Pkg *const *)b);
}

static void sort_all(void)
{
	if (all.n > 1)
		qsort(all.v, (size_t)all.n, sizeof *all.v, cmp_pkgs);
}

enum { NAME_N = sizeof ((Pkg *)0)->name };

static void chosen(char *name)   /* (which one is: "" none) */
{
	int i = rows_selected(found_rows);
	snprintf(name, NAME_N, "%s", i >= 0 ? found[i]->name : "");
}

static int place_shown(const char *name)   /* (-1: it isn't) */
{
	for (int i = 0; i < nfound; i++)
		if (!strcmp(found[i]->name, name))
			return i;
	return -1;
}

/* what's shown: the chosen group's; or of all there is, what has every word that's typed, and what the AUR has said to
   that. was: the one that's to stay chosen, if it's still there */
static void show_found(const char *was)
{
	int in_group = *found_group != 0, asking = aur_job && !job_cancelled(aur_job);
	const Pkg **v = realloc(found, (size_t)(all.n + others.n + 1) * sizeof *v);
	nfound = 0;
	if (v) {
		found = v;
		for (int i = 0; !in_group && i < all.n; i++)
			if (pkgdb_matches(&all.v[i], &typed))
				found[nfound++] = &all.v[i];
		for (int i = 0; i < others.n; i++)
			found[nfound++] = &others.v[i];
		if (others.n && nfound > 1)   /* (the rest is in order) */
			qsort(found, (size_t)nfound, sizeof *found, cmp_found);
	}
	rows_reset(found_rows);
	sel_download = -2;
	if (*was)
		rows_select(found_rows, place_shown(was));
	char t[300];
	if (in_group)
		snprintf(t, sizeof t, _("The %s group: %d packages"), found_group, nfound);
	else if (all_job && !all.n)
		snprintf(t, sizeof t, "%s", _("Reading the list of packages..."));
	else if (asking)
		snprintf(t, sizeof t, "%s", _("Searching the AUR..."));
	else if (typed.n)
		snprintf(t, sizeof t, _("%d found for \"%s\""), nfound, searched);
	else
		snprintf(t, sizeof t, _("%d packages in pacman's repositories"), nfound);
	if (page == P_ADD)
		status_text(t);
	rows_set_empty(found_rows, all_job && !all.n ? _("Reading the list of packages...")
	                           : !all.n          ? _("pacman's repositories couldn't be read.")
	                           : asking          ? _("Searching the AUR...")
	                                             : _("Nothing was found. Try other words, or a group on the right."));
	ui_redraw(win);
}

static void asort_changed(Widget *w)
{
	(void)w;
	char was[NAME_N];
	chosen(was);
	save_settings();
	sort_all();
	show_found(was);
}

static void all_read(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	all_job = NULL;
	char was[NAME_N];
	chosen(was);
	nfound = 0;   /* (they're about to go) */
	pkgs_free(&all);
	pkgdb_parse_search(out, &all, &installed);
	mark_installed(&all);
	sort_all();
	show_found(was);
}

/* the repositories' packages, when they aren't known or their lists have changed since */
static void read_all(void)
{
	long long when = pkgdb_synced();
	if (all_job || when == all_when)
		return;
	all_when = when;
	char **argv = pkgdb_all_argv();
	all_job = argv ? job_run(argv, "/", NULL, 1, NULL, all_read, NULL) : NULL;
	if (!all_job)
		all_read(0, "", NULL);
	else if (!all.n)
		show_found("");
}

static void ask_aur(void *arg);

static void aur_read(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	int old = job_cancelled(aur_job);
	aur_job = NULL;
	if (old) {   /* (something else is typed by now) */
		if (aur_due)
			ask_aur(NULL);
		return;
	}
	char was[NAME_N];
	chosen(was);
	pkgs_free(&others);
	pkgdb_parse_search(out, &others, &installed);
	mark_installed(&others);
	show_found(was);
}

/* what's typed looked for in the AUR too, when that's asked for (over the network: once it's been typed, not at each letter) */
static void ask_aur(void *arg)
{
	(void)arg;
	ui_timer_cancel(ask_aur, NULL);
	aur_due = 0;
	if (*found_group || !typed.n || !aur_c->value || aur_c->disabled || !strcmp(aur_asked, searched))
		return;
	if (aur_job) {   /* (the one before it, told to end: then) */
		job_cancel(aur_job), aur_due = 1;
		return;
	}
	snprintf(aur_asked, sizeof aur_asked, "%s", searched);
	char **argv = pkgdb_aur_argv(&typed);
	aur_job = argv ? job_run(argv, "/", NULL, 1, NULL, aur_read, NULL) : NULL;
	if (aur_job) {
		char was[NAME_N];
		chosen(was);
		show_found(was);
	}
}

/* the group chosen, or the AUR's answer, no longer what's shown */
static void drop_others(void)
{
	nfound = 0;
	pkgs_free(&others);
	*found_group = 0;
	*aur_asked = 0;
	if (aur_job)
		job_cancel(aur_job);
	rows_mark(group_rows, 0);
	group_summary();
}

/* at each letter: the list narrowed down to it, of every package whatever group was chosen */
static void typing(Widget *w)
{
	(void)w;
	const char *q = find_e->text + strspn(find_e->text, " \t");
	if (!strcmp(q, searched))
		return;
	snprintf(searched, sizeof searched, "%s", q);
	words_of(&typed, searched);
	drop_others();
	read_all();
	show_found("");
	ui_timer_cancel(ask_aur, NULL);
	if (typed.n && strlen(searched) > 2)
		ui_timer(700, ask_aur, NULL);
}

static void search(Widget *w)   /* (Enter, or the button: the AUR now) */
{
	typing(w);
	if (!aur_job && !others.n)   /* (nothing came the last time: perhaps the network's back) */
		*aur_asked = 0;
	ask_aur(NULL);
}

static void aur_toggled(Widget *w)
{
	(void)w;
	save_settings();
	if (aur_c->value)
		ask_aur(NULL);
	else if (!*found_group) {
		drop_others();
		show_found("");
	}
}

/* every package again: no group, and nothing typed */
static void show_all(void)
{
	ui_set_text(find_e, "");
	*searched = 0, typed.n = 0;
	drop_others();
	read_all();
	show_found("");
}

/* the groups, every package before them: a box filled (all of it installed), half (some) or empty, the name, how many it has */
static int group_count(void)
{
	if (page == P_ADD)   /* (asked for the list's sake when it isn't shown, too: answered then with what's known) */
		need_groups();
	return ngroups + 1;
}

static int group_height(int i, int sel)
{
	(void)i, (void)sel;
	return 20;
}

static void group_draw(Surface *s, int i, int sel, int x, int y, int w, int h)
{
	if (i < 0 || i > ngroups)
		return;
	RGB ink = sel ? C_SELTEXT : C_TEXT;
	if (!i) {
		text(s, x + 4, baseline(y, h), w - 10, ink, _("All packages"), 0);
		return;
	}
	const Group *g = &groups[i - 1];
	int bx = x + 4, by = y + (h - 11) / 2;
	fill(s->pm, bx, by, 11, 11, C_WINDOW);
	if (g->have >= g->total && g->total)
		fill(s->pm, bx + 2, by + 2, 7, 7, C_SELECT);
	else if (g->have)
		for (int k = 0; k < 7; k++)
			fill(s->pm, bx + 2, by + 2 + k, 7 - k, 1, C_SELECT);
	bevel(s->pm, bx, by, 11, 11, BEVEL_THIN_IN);
	char n[16];
	snprintf(n, sizeof n, "%d", g->total);
	BFont *f = ui_font(0);
	int nw = font_width(f, n, -1), bl = baseline(y, h);
	font_draw(f, s, x + w - 6 - nw, bl, sel ? C_SELTEXT : C_GRAYTEXT, n, -1);
	text(s, x + 20, bl, w - 20 - nw - 12, ink, g->name, 0);
}

static void group_summary(void)
{
	int gi = rows_selected(group_rows) - 1;
	need_groups();
	if (gi < 0 || gi >= ngroups) {
		ui_set_text(group_sum, _("Choose a group to see its packages."));
		group_b->disabled = 1;
		return;
	}
	const Group *g = &groups[gi];
	const char *missing[512];
	int nm = 0;
	for (int i = 0; i < nfound && nm < 512; i++)
		if (!found[i]->installed)
			missing[nm++] = found[i]->name;
	char t[300], sz[32];
	if (!nm)
		snprintf(t, sizeof t, _("%s: all %d installed."), g->name, nfound);
	else {
		int c = 0;
		long long dl = pkgdb_download(missing, nm, &c);
		size_text(dl, sz, sizeof sz);
		snprintf(t, sizeof t, _("%s: %d of %d installed. The other %d: %s to download."), g->name, nfound - nm,
		         nfound, nm, sz);
	}
	ui_set_text(group_sum, t);
	group_b->disabled = !nm || run_busy();
}

static void group_changed(int i)
{
	need_groups();
	if (i < 1 || i > ngroups) {
		show_all();
		return;
	}
	ui_set_text(find_e, "");
	*searched = 0, typed.n = 0;
	drop_others();
	rows_mark(group_rows, i);
	snprintf(found_group, sizeof found_group, "%s", groups[i - 1].name);
	pkgdb_group_members(found_group, &others);
	pkgdb_fill_info(&others);
	mark_installed(&others);
	show_found("");
	group_summary();
}

static int group_click(int i, int x, int y, int w, int h)
{
	(void)x, (void)y, (void)w, (void)h;
	if (!i && typed.n)   /* (chosen while something's looked for: of all of them, those) */
		show_all();
	return !i;
}

static const RowsKind group_kind = {.count = group_count, .height = group_height, .draw = group_draw,
                                    .changed = group_changed, .click = group_click};

static void group_installed(int ok)
{
	(void)ok;
	reload_installed();
	if (*found_group) {
		need_groups();
		for (int i = 0; i < ngroups; i++)
			if (!strcmp(groups[i].name, found_group)) {
				rows_select(group_rows, i + 1);
				break;
			}
	}
}

static void group_install(Widget *w)
{
	(void)w;
	const char *missing[512];
	int nm = 0;
	for (int i = 0; i < nfound && nm < 512; i++)
		if (!found[i]->installed)
			missing[nm++] = found[i]->name;
	if (nm)
		run_start(RUN_INSTALL, missing, nm, _("Installing Programs"), 0, group_installed);
}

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

/* the buttons for those ticked, there while some are: "Install (3)" */
static void ticks_shown(void)
{
	char t[100];
	snprintf(t, sizeof t, "%s (%d)", _("Install"), to_put.n);
	ui_set_text(put_b, t);
	snprintf(t, sizeof t, "%s (%d)", _("Remove"), to_take.n);
	ui_set_text(take_b, t);
	put_b->hidden = page != P_ADD || !to_put.n;
	take_b->hidden = page != P_INSTALLED || !to_take.n;
	layout(win);
	ui_redraw(win);
}

static void show_page(int p)
{
	page = p;
	for (int k = 0; k < NPAGES; k++)
		for (int i = 0; i < npage_widgets[k]; i++)
			page_widgets[k][i]->hidden = k != p;
	ticks_shown();
	char t[200], was[NAME_N];
	switch (p) {
	case P_INSTALLED:
		snprintf(t, sizeof t, _("%d packages installed"), installed.n);
		status_text(t);
		win->focus = rows_widget(inst_rows);
		break;
	case P_ADD:
		win->focus = find_e;
		if (rows_selected(group_rows) < 0)
			rows_mark(group_rows, 0);
		read_all();
		chosen(was);
		show_found(was);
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
	/* Change or Remove */
	sort_c->x = W - 6 - 190, sort_c->y = 8, sort_c->w = 190;
	sort_l->x = sort_c->x - 6 - ui_text_w(_("Sort by:"), 0), sort_l->y = 11, sort_l->w = ui_text_w(_("Sort by:"), 0);
	inst_l->x = mx, inst_l->y = 11, inst_l->w = sort_l->x - mx - 8;
	Widget *ir = rows_widget(inst_rows);
	ir->x = mx, ir->y = 36, ir->w = mw, ir->h = bottom - 30 - 36;
	apps_only->x = mx, apps_only->y = bottom - 24, apps_only->w = mw - 200;
	int tw = ui_text_w(inst_total->text, 0);
	int tkw = ui_text_w(take_b->text, 0) + 24, pbw = ui_text_w(put_b->text, 0) + 24;
	tkw = tkw < 90 ? 90 : tkw, pbw = pbw < 90 ? 90 : pbw;
	take_b->x = mx + mw - tkw, take_b->y = bottom - 25, take_b->w = tkw;
	inst_total->x = mx + mw - 8 - tw - (to_take.n ? tkw + 4 : 0), inst_total->y = bottom - 22, inst_total->w = tw + 8;
	/* Add New */
	int gw = 200, rw = mw - gw - 8;
	int flw = ui_text_w(_("Find:"), 0) + 6, aw = ui_text_w(aur_c->text, 0) + 22;
	find_l->x = mx, find_l->y = 11, find_l->w = flw;
	find_b->x = mx + mw - 80, find_b->y = 7;
	aur_c->x = find_b->x - 10 - aw, aur_c->y = 9, aur_c->w = aw;
	find_e->x = mx + flw, find_e->y = 8, find_e->w = aur_c->x - 10 - (mx + flw);
	Widget *fr = rows_widget(found_rows), *gr = rows_widget(group_rows);
	fr->x = mx, fr->y = 36, fr->w = rw, fr->h = bottom - 30 - 36;
	int slw = ui_text_w(_("Sort by:"), 0);
	asort_l->x = mx, asort_l->y = bottom - 21, asort_l->w = slw;
	put_b->x = mx + rw - pbw, put_b->y = bottom - 25, put_b->w = pbw;
	asort_c->x = mx + slw + 6, asort_c->y = bottom - 24, asort_c->w = 190;
	if (to_put.n && asort_c->x + asort_c->w > put_b->x - 8)
		asort_c->w = put_b->x - 8 - asort_c->x;
	groups_l->x = mx + rw + 8, groups_l->y = 38, groups_l->w = gw;
	gr->x = mx + rw + 8, gr->y = 56, gr->w = gw, gr->h = bottom - 56 - 84;
	group_sum->x = gr->x, group_sum->y = bottom - 78, group_sum->w = gw, group_sum->h = 46;
	group_b->x = gr->x + gw - 90, group_b->y = bottom - 23, group_b->w = 90;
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

static void sort_changed(Widget *w)
{
	(void)w;
	save_settings();
	fill_shown();
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (sym == XK_F5) {
		all_when = -1;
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
	if ((state & Mod1Mask) && sym >= XK_1 && sym <= XK_4) {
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
	Job **jobs[] = {&all_job, &aur_job};
	for (int i = 0; i < LEN(jobs); i++)
		if (*jobs[i]) {
			job_cancel(*jobs[i]);
			*jobs[i] = NULL;
		}
	if (check_job) {
		job_cancel(check_job);
		check_job = NULL;
	}
	ui_close(uw);
	ui_quit();
}

/* Change or Remove Programs */
static void make_installed(const Config *cf)
{
	inst_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("Currently installed programs:"));
	inst_l->value = 1;
	sort_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("Sort by:"));
	sort_c = ui_add(win, UI_COMBO, 0, 0, 10, 21, "");
	const char *sorts[] = {_("Name"), _("Size"), _("Date installed"), _("Installed by you first")};
	ui_set_items(sort_c, sorts, 4);
	sort_c->value = config_int(cf, "programs", "sort", 0);
	sort_c->value = sort_c->value < 0 || sort_c->value > 3 ? 0 : sort_c->value;
	sort_c->on_change = sort_changed;
	inst_rows = rows_add(win, 0, 0, 10, 10, &inst_kind);
	apps_only = ui_add(win, UI_CHECK, 0, 0, 10, 18, _("Show only programs in the Start menu"));
	apps_only->value = config_bool(cf, "programs", "start_menu_only", 1);
	apps_only->on_change = inst_options;
	inst_total = ui_add(win, UI_LABEL, 0, 0, 10, 16, "");
	take_b = ui_add(win, UI_BUTTON, 0, 0, 90, 23, "");
	take_b->on_change = take_clicked;
	Widget *p0[] = {inst_l, sort_l, sort_c, rows_widget(inst_rows), apps_only, inst_total, take_b};
	for (size_t i = 0; i < sizeof p0 / sizeof *p0; i++)
		on_page(P_INSTALLED, p0[i]);
}

/* Add New Programs */
static void make_add(const Config *cf)
{
	find_l = ui_add(win, UI_LABEL, 0, 0, 40, 16, _("Find:"));
	find_e = ui_add(win, UI_EDIT, 0, 0, 10, 21, "");
	find_e->hint = _("A program's name, or what it does");
	find_e->on_change = typing;
	find_e->on_activate = search;
	int yay = pkgdb_has("yay");
	aur_c = ui_add(win, UI_CHECK, 0, 0, 10, 18, yay ? _("Search the AUR") : _("Search the AUR (needs yay)"));
	aur_c->value = yay && config_bool(cf, "programs", "search_aur", 0);
	aur_c->disabled = !yay;
	aur_c->on_change = aur_toggled;
	find_b = ui_add(win, UI_BUTTON, 0, 0, 80, 23, _("Search"));
	find_b->on_change = search;
	found_rows = rows_add(win, 0, 0, 10, 10, &found_kind);
	groups_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("Package groups:"));
	groups_l->value = 1;
	group_rows = rows_add(win, 0, 0, 10, 10, &group_kind);
	group_sum = ui_add(win, UI_LABEL, 0, 0, 10, 46, _("Choose a group to see its packages."));
	group_b = ui_add(win, UI_BUTTON, 0, 0, 90, 23, _("Install All"));
	group_b->disabled = 1;
	group_b->on_change = group_install;
	asort_l = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("Sort by:"));
	asort_c = ui_add(win, UI_COMBO, 0, 0, 190, 21, "");
	const char *asorts[] = {_("Name"), _("Installed by you first"), _("Date installed"), _("Repository")};
	ui_set_items(asort_c, asorts, 4);
	asort_c->value = config_int(cf, "programs", "add_sort", 0);
	asort_c->value = asort_c->value < 0 || asort_c->value > 3 ? 0 : asort_c->value;
	asort_c->on_change = asort_changed;
	put_b = ui_add(win, UI_BUTTON, 0, 0, 90, 23, "");
	put_b->on_change = put_clicked;
	Widget *p1[] = {find_l, find_e, aur_c, find_b, rows_widget(found_rows), groups_l, rows_widget(group_rows),
	                group_sum, group_b, asort_l, asort_c, put_b};
	for (size_t i = 0; i < sizeof p1 / sizeof *p1; i++)
		on_page(P_ADD, p1[i]);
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
	int first = P_INSTALLED;
	if (argc > 1 && !strcmp(argv[1], "add"))
		first = P_ADD;
	else if (argc > 1 && !strcmp(argv[1], "updates"))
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
	int W = 760, H = 520;
	win = ui_window(_("Add/Remove Programs"), W, H, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-programs");
	win->on_resize = layout;
	win->on_key = on_key;
	win->alt_keys = "1234";   /* (Alt and a number: that page) */
	win->on_close = closed;
	char path[1024];
	settings_path(path, sizeof path);
	Config *cf = config_load(path);

	side = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	side->draw = side_draw;
	side->event = side_event;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = status_draw;

	make_installed(cf);
	make_add(cf);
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
