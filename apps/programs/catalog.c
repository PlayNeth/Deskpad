/* The Programs page of Add/Remove Programs: one list of every package there is, in the repositories, on the computer and, when
 * something's looked for, in the AUR. A tick is what's on the computer: ticked or unticked, a package is marked to be put in
 * or taken out, and nothing's done till Apply, which does it all together. Under the list, tabs: what's known of the one
 * chosen, its files, what's marked, and how it's going. */
#define _GNU_SOURCE
#include "programs.h"
#include "config.h"
#include "i18n.h"
#include "input.h"
#include "sys.h"
#include "util.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ROW 20
#define HEAD 18
#define MAX_FILES 20000

enum { T_INFO, T_FILES, T_MARKS, T_OUTPUT };
enum { S_ALL, S_IN, S_MENU, S_OUT, S_MARKED };               /* (what's shown) */
enum { C_TICK, C_NAME, C_VERSION, C_FROM, C_SIZE, C_STATE, NCOLS };
enum { M_AUR = 1, M_OUT = 2 };                               /* (a mark's) */
enum { L_WEB = 1, L_PACKAGE, L_UNDO };                       /* (the pages' links) */

static UiWindow *win;
static int on;                   /* (the page is the one shown) */

static PkgList all;              /* (the repositories') */
static PkgList others;           /* (the AUR's answer to what's typed) */
static long long all_when = -1;  /* (when the lists they were read from last changed; -1: to be read) */
static int sized;                /* (their sizes are known: read after them, as it takes longer) */
static const Pkg **order;        /* (all, and what's installed from elsewhere, sorted) */
static int norder;
static const Pkg **shown;        /* (those of them that are looked for, with the AUR's) */
static int nshown;
static Words typed;
static char searched[256], aur_asked[256];
static int aur_due;
static Job *all_job, *size_job, *aur_job, *info_job, *files_job;

static Group *groups;
static int ngroups, groups_stale = 1;
static char group[96];           /* (the one chosen, "" none) */
static PkgList in_group;         /* (its packages' names) */

static Ticks marks;              /* (to be put in, if they weren't there; taken out, if they were: M_OUT) */
static Ticks going_in, going_out;   /* (as Apply found them) */
static char sel[128];            /* (the package chosen) */
static int sort_by = C_NAME, sort_down;

static Widget *find_l, *find_e, *aur_c, *show_l, *show_c, *table, *tabs, *files, *groups_l, *mark_all, *sum_l, *undo_b, *apply_b;
static Widget *now_l, *going_bar, *log_l, *term_b;
static Rows *group_rows;
static Doc *info, *trans;
static UiBar bar;
static int on_bar;

static void refilter(int keep);
static void show_info(void);
static void show_files(void);
static void show_marks(void);
static void marks_changed(void);
static void ask_aur(void *arg);

/* ---------- colours that can be told from the text on light and dark ---------- */

static int dark(void) { return C_WINDOW.r * 3 + C_WINDOW.g * 6 + C_WINDOW.b < 1280; }
RGB programs_link(void) { return dark() ? (RGB){140, 180, 255} : (RGB){0, 0, 128}; }
RGB programs_in(void) { return dark() ? (RGB){130, 185, 255} : (RGB){0, 60, 156}; }
RGB programs_out(void) { return dark() ? (RGB){255, 140, 120} : (RGB){160, 24, 0}; }

static RGB tinted(RGB c)   /* (the window's, a seventh of the way to it) */
{
	return (RGB){(unsigned char)((C_WINDOW.r * 6 + c.r) / 7), (unsigned char)((C_WINDOW.g * 6 + c.g) / 7),
	             (unsigned char)((C_WINDOW.b * 6 + c.b) / 7)};
}

/* ---------- the packages ---------- */

static int is_aur(const Pkg *p) { return !strcmp(p->repo, "aur"); }
static int marked(const Pkg *p) { return ticks_at(&marks, p->name) >= 0; }

static const Pkg *find_pkg(const char *name)
{
	for (int i = 0; i < norder; i++)
		if (!strcmp(order[i]->name, name))
			return order[i];
	for (int i = 0; i < others.n; i++)
		if (!strcmp(others.v[i].name, name))
			return &others.v[i];
	return NULL;
}

static const char *version_of(const Pkg *p)   /* (the one that's on the computer, if it is) */
{
	const Pkg *have = p->installed ? pkgs_find(programs_installed(), p->name) : NULL;
	return have ? have->version : p->version;
}

static void know_installed(PkgList *l)   /* which of them are on the computer, since when, and as what */
{
	for (int i = 0; i < l->n; i++) {
		Pkg *p = &l->v[i];
		const Pkg *have = pkgs_find(programs_installed(), p->name);
		p->installed = have != NULL;
		p->explicit_ = have && have->explicit_;
		p->installed_on = have ? have->installed_on : 0;
		if (have && have->size)
			p->size = have->size;
		free(p->app), free(p->icon);
		p->app = have && have->app ? strdup(have->app) : NULL;
		p->icon = have && have->icon ? strdup(have->icon) : NULL;
	}
}

static int repo_rank(const char *r)
{
	static const char *const known[] = {"core", "extra", "multilib"};
	for (int i = 0; i < 3; i++)
		if (!strcmp(r, known[i]))
			return i;
	return strcmp(r, "aur") ? *r ? 3 : 5 : 4;
}

static int state_rank(const Pkg *p)   /* (marked, installed by you, as a dependency, not at all) */
{
	return marked(p) ? 0 : p->installed ? p->explicit_ ? 1 : 2 : 3;
}

static int by_name(const Pkg *p, const Pkg *q) { return i18n_natural(p->name, q->name); }

static int cmp(const void *a, const void *b)
{
	const Pkg *p = *(const Pkg *const *)a, *q = *(const Pkg *const *)b;
	int d = 0;
	switch (sort_by) {
	case C_VERSION: d = pkgdb_vercmp(p->version, q->version); break;
	case C_FROM:
		d = repo_rank(p->repo) - repo_rank(q->repo);
		d = d ? d : strcmp(p->repo, q->repo);
		break;
	case C_SIZE: d = p->size == q->size ? 0 : p->size < q->size ? 1 : -1; break;   /* (the biggest first) */
	case C_STATE:
		d = state_rank(p) - state_rank(q);
		if (!d && p->installed_on != q->installed_on)
			d = p->installed_on < q->installed_on ? 1 : -1;   /* (the newest first) */
		break;
	default: d = by_name(p, q); break;
	}
	if (sort_down)
		d = -d;
	return d ? d : by_name(p, q);
}

/* every package known, sorted: the repositories', and those installed that aren't in them */
static void reorder(void)
{
	const PkgList *have = programs_installed();
	const Pkg **v = realloc(order, (size_t)(all.n + have->n + 1) * sizeof *v);
	norder = 0;
	if (!v)
		return;
	order = v;
	for (int i = 0; i < all.n; i++)
		order[norder++] = &all.v[i];
	for (int i = 0; i < have->n; i++)
		if (!pkgs_find(&all, have->v[i].name))
			order[norder++] = &have->v[i];
	qsort(order, (size_t)norder, sizeof *order, cmp);
}

static int wanted(const Pkg *p)
{
	switch (show_c->value) {
	case S_IN: if (!p->installed) return 0; break;
	case S_MENU: if (!p->installed || !p->app) return 0; break;
	case S_OUT: if (p->installed) return 0; break;
	case S_MARKED: if (!marked(p)) return 0; break;
	}
	return (!*group || pkgs_find(&in_group, p->name)) && pkgdb_matches(p, &typed);
}

static int row_of(const char *name)
{
	for (int i = 0; i < nshown; i++)
		if (!strcmp(shown[i]->name, name))
			return i;
	return -1;
}

static void say_status(void)
{
	char t[300], end[80];
	int asking = aur_job && !job_cancelled(aur_job);
	snprintf(end, sizeof end, _("%d packages installed"), programs_installed()->n);
	if (all_job && !all.n)
		snprintf(t, sizeof t, "%s", _("Reading the list of packages..."));
	else if (asking)
		snprintf(t, sizeof t, "%s", _("Searching the AUR..."));
	else if (typed.n)
		snprintf(t, sizeof t, _("%d found for \"%s\""), nshown, searched);
	else if (*group)
		snprintf(t, sizeof t, _("The %s group: %d packages"), group, nshown);
	else
		snprintf(t, sizeof t, _("%d packages, %s"), nshown, end);
	if (on)
		programs_status(t);
}

static void keep_in_view(int i)
{
	int y = i * ROW;
	if (i < 0)
		return;
	if (y < bar.first)
		bar.first = y;
	else if (y + ROW > bar.first + bar.vis)
		bar.first = y + ROW - bar.vis;
}

/* what's shown worked out again; keep: the list stays where it was */
static void refilter(int keep)
{
	const Pkg **v = realloc(shown, (size_t)(norder + others.n + 1) * sizeof *v);
	nshown = 0;
	if (v) {
		shown = v;
		for (int i = 0; i < norder; i++)
			if (wanted(order[i]))
				shown[nshown++] = order[i];
		int n = nshown;
		for (int i = 0; i < others.n; i++)   /* (one that's installed is there already) */
			if (!*group && show_c->value != S_IN && show_c->value != S_MENU && !others.v[i].installed &&
			    (show_c->value != S_MARKED || marked(&others.v[i])))
				shown[nshown++] = &others.v[i];
		if (nshown > n)
			qsort(shown, (size_t)nshown, sizeof *shown, cmp);
	}
	if (!keep)
		bar.first = 0;
	bar.total = nshown * ROW;
	say_status();
	ui_damage(table);
}

static void forget_shown(void) { nshown = norder = 0; }   /* (the packages they point to are about to go) */

static Pkg *size_of;   /* (whose lines are being read) */

static void size_line(const char *line, void *arg)   /* a line of pacman -Si: each one's name, and then its installed size */
{
	(void)arg;
	const char *v = strstr(line, " : ");
	double n;
	char unit[8];
	if (!v)
		return;
	if (!strncmp(line, "Name ", 5))
		size_of = (Pkg *)pkgs_find(&all, v + 3);
	else if (size_of && !size_of->installed && !strncmp(line, "Installed Size", 14) && sscanf(v + 3, "%lf %7s", &n, unit) == 2)
		size_of->size = (long long)(n * (*unit == 'K' ? 1024 : *unit == 'M' ? 1048576 : *unit == 'G' ? 1073741824 : 1));
}

static void read_sizes(void);

static void sizes_read(int ok, const char *out, void *arg)
{
	(void)out, (void)arg;
	int old = job_cancelled(size_job);
	size_job = NULL;
	if (old) {   /* (the list's another by now) */
		read_sizes();
		return;
	}
	sized = ok;
	if (sort_by == C_SIZE) {
		forget_shown();
		reorder();
		refilter(1);
	}
	ui_damage(table);
	if (tabs->value == T_MARKS)
		show_marks();
}

static void read_sizes(void)
{
	if (sized || size_job || !all.n)
		return;
	char **argv = pkgdb_argv((const char *const[]){"pacman", "-Si", NULL});
	size_job = argv ? job_run(argv, "/", NULL, 0, size_line, sizes_read, NULL) : NULL;
}

static void all_read(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	all_job = NULL;
	if (size_job)
		job_cancel(size_job);
	sized = 0, size_of = NULL;
	forget_shown();
	pkgs_free(&all);
	pkgdb_parse_search(out, &all, NULL);
	know_installed(&all);
	reorder();
	refilter(0);
	keep_in_view(row_of(sel));
	show_info();
	if (!size_job)
		read_sizes();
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
}

/* ---------- the AUR ---------- */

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
	nshown = 0;
	pkgs_free(&others);
	pkgdb_parse_search(out, &others, NULL);
	know_installed(&others);
	refilter(1);
}

/* what's typed looked for there too, when that's asked for (over the network: once it's been typed, not at each letter) */
static void ask_aur(void *arg)
{
	(void)arg;
	ui_timer_cancel(ask_aur, NULL);
	aur_due = 0;
	if (!typed.n || !aur_c->value || aur_c->disabled || !strcmp(aur_asked, searched))
		return;
	if (aur_job) {   /* (the one before it, told to end: then) */
		job_cancel(aur_job), aur_due = 1;
		return;
	}
	snprintf(aur_asked, sizeof aur_asked, "%s", searched);
	char **argv = pkgdb_aur_argv(&typed);
	aur_job = argv ? job_run(argv, "/", NULL, 1, NULL, aur_read, NULL) : NULL;
	say_status();
}

static void drop_aur(void)
{
	nshown = 0;
	pkgs_free(&others);
	*aur_asked = 0;
	if (aur_job)
		job_cancel(aur_job);
}

/* ---------- what's looked for ---------- */

static void no_group(void)
{
	*group = 0;
	pkgs_free(&in_group);
	rows_mark(group_rows, 0);
	mark_all->disabled = 1;
	ui_damage(mark_all);
}

static void typing(Widget *w)   /* at each letter: narrowed down to it, of every package whatever group was chosen */
{
	(void)w;
	const char *q = find_e->text + strspn(find_e->text, " \t");
	if (!strcmp(q, searched))
		return;
	snprintf(searched, sizeof searched, "%s", q);
	words_of(&typed, searched);
	drop_aur();
	no_group();
	refilter(0);
	ui_timer_cancel(ask_aur, NULL);
	if (typed.n && strlen(searched) > 2)
		ui_timer(700, ask_aur, NULL);
}

static void search_now(Widget *w)   /* (Enter: the AUR now) */
{
	typing(w);
	if (!aur_job && !others.n)   /* (nothing came the last time: perhaps the network's back) */
		*aur_asked = 0;
	ask_aur(NULL);
}

static void aur_toggled(Widget *w)
{
	(void)w;
	programs_save();
	if (aur_c->value)
		ask_aur(NULL);
	else {
		drop_aur();
		refilter(0);
	}
}

static void show_changed(Widget *w)
{
	(void)w;
	refilter(0);
}

static void need_groups(void)   /* (three questions to pacman, put off until they're looked at) */
{
	if (!groups_stale)
		return;
	groups_stale = 0;
	free(groups);
	groups = NULL;
	ngroups = pkgdb_groups(&groups);
}

static int group_count(void)
{
	if (on)
		need_groups();
	return ngroups + 1;
}

static int group_height(int i, int s)
{
	(void)i, (void)s;
	return 19;
}

static void group_draw(Surface *s, int i, int chosen, int x, int y, int w, int h)
{
	if (i < 0 || i > ngroups)
		return;
	BFont *f = ui_font(0);
	int bl = y + (h - font_height(f)) / 2 + font_ascent(f), nw = 0;
	if (i) {   /* (how many of it are on the computer, of how many) */
		const Group *g = &groups[i - 1];
		char n[32];
		if (g->have)
			snprintf(n, sizeof n, "%d/%d", g->have, g->total);
		else
			snprintf(n, sizeof n, "%d", g->total);
		nw = font_width(f, n, -1);
		font_draw(f, s, x + w - 6 - nw, bl, chosen ? C_SELTEXT : C_GRAYTEXT, n, -1);
	}
	font_draw_fit(f, s, x + 6, bl, w - 18 - nw, chosen ? C_SELTEXT : C_TEXT, i ? groups[i - 1].name : _("All packages"));
}

static void group_changed(int i)
{
	need_groups();
	ui_set_text(find_e, "");
	*searched = 0, typed.n = 0;
	drop_aur();
	*group = 0;
	pkgs_free(&in_group);
	if (i > 0 && i <= ngroups) {
		snprintf(group, sizeof group, "%s", groups[i - 1].name);
		pkgdb_group_members(group, &in_group);
	}
	refilter(0);
	mark_all->disabled = !*group || run_busy();
	ui_redraw(win);
}

static int group_click(int i, int x, int y, int w, int h)
{
	(void)x, (void)y, (void)w, (void)h;
	if (!i && typed.n)   /* (chosen while something's looked for: of all of them, those) */
		group_changed(0);
	return !i;
}

static const RowsKind group_kind = {.count = group_count, .height = group_height, .draw = group_draw, .changed = group_changed,
                                    .click = group_click};

static void mark_group(Widget *w)   /* every one of the group that isn't on the computer yet */
{
	(void)w;
	for (int i = 0; i < norder; i++)
		if (!order[i]->installed && pkgs_find(&in_group, order[i]->name))
			ticks_set(&marks, order[i]->name, 0, 1);
	marks_changed();
}

/* ---------- the list ---------- */

static int col_w(int c)
{
	static int w[NCOLS];
	if (!w[C_TICK]) {
		const char *const names[NCOLS] = {"", "", _("Version"), _("From"), _("Size"), _("Status")};
		const int least[NCOLS] = {24, 0, 100, 60, 68, 70};
		for (int i = 0; i < NCOLS; i++) {
			int t = i > C_NAME ? ui_text_w(names[i], 0) + 26 : 0;
			w[i] = t > least[i] ? t : least[i];
		}
		const char *const states[] = {_("Installed"), _("Install"), _("Remove")};
		for (int i = 0; i < 3; i++) {
			int t = ui_text_w(states[i], i > 0) + 12;
			w[C_STATE] = t > w[C_STATE] ? t : w[C_STATE];
		}
	}
	return w[c];
}

static int col_x(int c, int *w)   /* (within the list; where it is, and how wide) */
{
	int inner = table->w - 4 - UI_SCROLL_W, x = 0, rest = inner;
	int version = inner >= 440;   /* (no room: without it) */
	for (int i = 0; i < NCOLS; i++)
		rest -= i == C_VERSION && !version ? 0 : col_w(i);
	for (int i = 0; i < NCOLS; i++) {
		int cw = i == C_NAME ? rest : i == C_VERSION && !version ? 0 : col_w(i);
		if (i == c) {
			*w = cw;
			return x;
		}
		x += cw;
	}
	*w = 0;
	return x;
}

static void draw_heads(Surface *s)
{
	const char *const names[NCOLS] = {"", _("Name"), _("Version"), _("From"), _("Size"), _("Status")};
	BFont *f = ui_font(0);
	int x0 = table->x + 2, y = table->y + 2, w;
	fill(s->pm, x0, y, table->w - 4, HEAD, C_FACE);
	for (int c = 0; c < NCOLS; c++) {
		int x = x0 + col_x(c, &w);
		if (!w)
			continue;
		bevel(s->pm, x, y, w, HEAD, BEVEL_RAISED);
		font_draw_fit(f, s, x + 6, y + (HEAD - font_height(f)) / 2 + font_ascent(f), w - 10, C_TEXT, names[c]);
		if (c == sort_by) {
			int ax = x + 6 + font_width(f, names[c], -1) + 8, ay = y + HEAD / 2;
			for (int k = 0; k < 4 && ax + 4 < x + w - 2; k++)
				line(s->pm, ax - k, ay + (sort_down ? 2 - k : k - 2), ax + k, ay + (sort_down ? 2 - k : k - 2), C_SHADOW);
		}
	}
}

static void draw_row(Surface *s, const Pkg *p, int y)
{
	int chosen = !strcmp(p->name, sel), m = marked(p), w, x0 = table->x + 2;
	BFont *f = ui_font(0), *b = m ? ui_font(1) : f;
	RGB ink = chosen ? C_SELTEXT : C_TEXT, dim = chosen ? C_SELTEXT : C_GRAYTEXT;
	RGB change = chosen ? C_SELTEXT : p->installed ? programs_out() : programs_in();
	int bl = y + (ROW - font_height(f)) / 2 + font_ascent(f), full = table->w - 4 - UI_SCROLL_W;
	fill(s->pm, x0, y, full, ROW, C_WINDOW);
	col_x(C_TICK, &w);
	if (chosen || m)
		fill(s->pm, x0 + w, y, full - w, ROW, chosen ? C_SELECT : tinted(p->installed ? programs_out() : programs_in()));
	int tx = x0 + (w - 13) / 2, ty = y + (ROW - 13) / 2;
	fill(s->pm, tx, ty, 13, 13, C_WINDOW);
	bevel(s->pm, tx, ty, 13, 13, BEVEL_SUNKEN);
	if (p->installed != m)
		ui_check_mark(s->pm, tx + 3, ty + 3, C_TEXT);
	int x = x0 + col_x(C_NAME, &w);
	rows_icon(s, p->icon, x + 4, y + 2, 16);
	int nw = font_width(b, p->name, -1);
	font_draw_fit(b, s, x + 25, bl, w - 29, ink, p->name);
	const char *what = p->app && strcasecmp(p->app, p->name) ? p->app : p->desc;   /* (and what it is, if there's room) */
	if (what && nw + 25 + 60 < w)
		font_draw_fit(f, s, x + 25 + nw + 8, bl, w - 25 - nw - 14, dim, what);
	x = x0 + col_x(C_VERSION, &w);
	if (w)
		font_draw_fit(f, s, x + 6, bl, w - 10, ink, version_of(p));
	x = x0 + col_x(C_FROM, &w);
	font_draw_fit(f, s, x + 6, bl, w - 10, ink, is_aur(p) ? "AUR" : *p->repo ? p->repo : "-");
	x = x0 + col_x(C_SIZE, &w);
	if (p->size > 0) {
		char sz[32];
		programs_size(p->size, sz, sizeof sz);
		font_draw(f, s, x + w - 8 - font_width(f, sz, -1), bl, ink, sz, -1);
	}
	x = x0 + col_x(C_STATE, &w);
	const char *state = m ? p->installed ? _("Remove") : _("Install") : p->installed ? _("Installed") : "";
	font_draw_fit(b, s, x + 6, bl, w - 8, m ? change : dim, state);
}

static void table_draw(Widget *wd, Surface *s)
{
	int top = wd->y + 2 + HEAD, h = wd->h - 4 - HEAD;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bar.owner = wd, bar.vis = h, bar.total = nshown * ROW, bar.line = ROW;
	ui_bar_clamp(&bar);
	draw_clip(s, wd->x + 2, top, wd->w - 4, h);
	for (int i = bar.first / ROW; i < nshown && i * ROW - bar.first < h; i++)
		draw_row(s, shown[i], top + i * ROW - bar.first);
	if (!nshown) {
		BFont *f = ui_font(0);
		const char *t = all_job && !all.n ? _("Reading the list of packages...")
		                : !norder         ? _("pacman's repositories couldn't be read.")
		                : aur_job         ? _("Searching the AUR...")
		                                  : _("Nothing was found. Try other words, or a group on the right.");
		int room = wd->w - 24 - UI_SCROLL_W, tw = font_width(f, t, -1);
		font_draw_fit(f, s, wd->x + 12 + (tw < room ? (room - tw) / 2 : 0), top + 24, room, C_GRAYTEXT, t);
	}
	draw_unclip(s);
	draw_heads(s);
	ui_scrollbar(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, top, h, bar.first, bar.vis, bar.total > bar.vis ? bar.total : bar.vis);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
}

static void toggle(const Pkg *p)
{
	if (run_busy())
		return;
	ticks_set(&marks, p->name, (is_aur(p) ? M_AUR : 0) | (p->installed ? M_OUT : 0), !marked(p));
	marks_changed();
}

static void choose(int i)
{
	if (i < 0 || i >= nshown)
		return;
	snprintf(sel, sizeof sel, "%s", shown[i]->name);
	keep_in_view(i);
	ui_damage(table);
	if (tabs->value == T_FILES)
		show_files();
	else if (tabs->value == T_MARKS || (tabs->value == T_OUTPUT && !run_busy())) {
		tabs->value = T_INFO;
		ui_redraw(win);
	}
	show_info();
}

static void head_clicked(int x)
{
	for (int c = C_NAME; c < NCOLS; c++) {
		int w, cx = col_x(c, &w);
		if (x < cx || x >= cx + w)
			continue;
		sort_down = c == sort_by && !sort_down;
		sort_by = c;
		programs_save();
		nshown = 0;
		reorder();
		refilter(0);
		keep_in_view(row_of(sel));
	}
}

static int table_event(Widget *wd, XEvent *e)
{
	int top = wd->y + 2 + HEAD;
	if (e->type == MotionNotify) {
		if (on_bar)
			ui_bar_motion(&bar, e->xmotion.y - top);
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (on_bar)
			ui_bar_release(&bar);
		on_bar = 0;
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	int b = (int)e->xbutton.button, x = e->xbutton.x - wd->x - 2, w;
	if (b == Button4 || b == Button5) {
		bar.first += (b == Button4 ? -3 : 3) * ROW;
		ui_bar_clamp(&bar);
		ui_damage(wd);
		return 1;
	}
	if (b != Button1)
		return 1;
	if (x >= wd->w - 4 - UI_SCROLL_W) {
		if (e->xbutton.y >= top) {
			on_bar = 1;
			ui_bar_press(&bar, e->xbutton.y - top, wd->h - 4 - HEAD);
		}
		return 1;
	}
	if (e->xbutton.y < top) {
		head_clicked(x);
		return 1;
	}
	int i = (e->xbutton.y - top + bar.first) / ROW;
	if (i >= nshown)
		return 1;
	col_x(C_TICK, &w);
	if (x < w)
		toggle(shown[i]);
	else
		choose(i);
	return 1;
}

static int table_text(Widget *wd, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)wd, (void)chars, (void)n, (void)state;
	int i = row_of(sel), page = bar.vis / ROW > 1 ? bar.vis / ROW - 1 : 1, to;
	switch (sym) {
	case XK_Up: to = i - 1; break;
	case XK_Down: to = i + 1; break;
	case XK_Page_Up: to = i - page; break;
	case XK_Page_Down: to = i + page; break;
	case XK_Home: to = 0; break;
	case XK_End: to = nshown - 1; break;
	case XK_space:
		if (i >= 0)
			toggle(shown[i]);
		return 1;
	default: return 0;
	}
	choose(to < 0 ? 0 : to >= nshown ? nshown - 1 : to);
	return 1;
}

/* ---------- Information ---------- */

static void field(const char *name)
{
	doc_put(info, 0, DOC_BOLD, name, 0, NULL);
}

#define VALUE_X 130

/* pacman's names, "glibc>=2.40  libfoo.so=1-64": each a link to its package, if it's one that's listed */
static void put_names(const char *v)
{
	char one[256];
	int first = 1;
	while (*(v += strspn(v, " "))) {
		int n = (int)strcspn(v, " "), k;
		snprintf(one, sizeof one, "%.*s", n, v);
		k = (int)strcspn(one, "<>=:");
		char name[256];
		snprintf(name, sizeof name, "%.*s", k, one);
		int known = find_pkg(name) != NULL;
		doc_put(info, first ? VALUE_X : -1, DOC_PLAIN, one, known ? L_PACKAGE : 0, name);
		doc_put(info, -1, DOC_PLAIN, "  ", 0, NULL);
		first = 0, v += n;
	}
	doc_newline(info, 0);
}

static void put_field(const char *key, const char *v)
{
	static const struct { const char *key, *name; int names; } known[] = {
		{"URL", N_("Website"), 0}, {"Licenses", N_("License"), 0}, {"Groups", N_("Groups"), 0}, {"Depends On", N_("Needs"), 1},
		{"Required By", N_("Needed by"), 1}, {"Conflicts With", N_("Can't be with"), 1}, {"Download Size", N_("Download"), 0},
	};
	if (!*v || !strcmp(v, "None"))
		return;
	for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
		if (strcmp(known[i].key, key))
			continue;
		field(_(known[i].name));
		if (known[i].names)
			put_names(v);
		else {
			doc_put(info, VALUE_X, DOC_PLAIN, v, i ? 0 : L_WEB, v);
			doc_newline(info, 0);
		}
	}
}

/* one of those it can use: "name: what for [installed]" */
static void put_optional(const char *v, int first)
{
	char name[256];
	int k = (int)strcspn(v, ":<>= ");
	if (!strcmp(v, "None"))
		return;
	snprintf(name, sizeof name, "%.*s", k, v);
	if (first)
		field(_("Can use"));
	doc_put(info, VALUE_X, DOC_PLAIN, name, find_pkg(name) ? L_PACKAGE : 0, name);
	doc_put(info, -1, DOC_PLAIN, v + k, 0, NULL);
	doc_newline(info, 0);
}

/* what's known of it from the lists, before pacman (or yay) says the rest */
static void put_known(const Pkg *p)
{
	char t[300], sz[32];
	doc_clear(info, 1);
	doc_put(info, 0, DOC_TITLE, p->name, 0, NULL);
	if (p->app && strcasecmp(p->app, p->name))
		snprintf(t, sizeof t, "   %s", p->app), doc_put(info, -1, DOC_DIM, t, 0, NULL);
	doc_newline(info, 0);
	if (p->desc)
		doc_put(info, 0, DOC_PLAIN, p->desc, 0, NULL);
	doc_newline(info, 6);
	const Pkg *have = p->installed ? pkgs_find(programs_installed(), p->name) : NULL;
	field(_("Version"));
	doc_put(info, VALUE_X, DOC_PLAIN, version_of(p), 0, NULL);
	if (have && strcmp(have->version, p->version) && *p->version)
		snprintf(t, sizeof t, "   (%s: %s)", is_aur(p) ? "AUR" : p->repo, p->version), doc_put(info, -1, DOC_DIM, t, 0, NULL);
	doc_newline(info, 0);
	field(_("From"));
	doc_put(info, VALUE_X, DOC_PLAIN, is_aur(p) ? _("the AUR") : *p->repo ? p->repo : "-", 0, NULL);
	if (is_aur(p) && !p->installed) {
		snprintf(t, sizeof t, _(": %d votes, popularity %.2f"), p->votes, p->popularity);
		doc_put(info, -1, DOC_PLAIN, t, 0, NULL);
		doc_newline(info, 0);
		doc_put(info, VALUE_X, p->out_of_date ? DOC_OUT : DOC_PLAIN,
		        p->out_of_date ? _("Flagged out of date by its users.") : _("Built on your computer from its source."), 0, NULL);
	}
	doc_newline(info, 0);
	field(_("Status"));
	if (have) {
		char date[64] = "";
		if (have->installed_on) {
			struct tm tm;
			localtime_r(&have->installed_on, &tm);
			strftime(date, sizeof date, "%x", &tm);
		}
		snprintf(t, sizeof t, "%s %s%s%s", _("Installed"), have->explicit_ ? _("by you") : _("as a dependency"), *date ? ", " : "", date);
		doc_put(info, VALUE_X, DOC_PLAIN, t, 0, NULL);
	} else
		doc_put(info, VALUE_X, DOC_PLAIN, _("Not installed"), 0, NULL);
	doc_newline(info, 0);
	if (p->size > 0) {
		programs_size(p->size, sz, sizeof sz);
		field(_("Size"));
		doc_put(info, VALUE_X, DOC_PLAIN, sz, 0, NULL);
		doc_newline(info, 0);
	}
}

static char info_of[128];   /* (whose the answer coming is) */

static void ask_info(void *arg);

static void info_read(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	info_job = NULL;
	if (strcmp(info_of, sel)) {   /* (another's been chosen since) */
		show_info();
		return;
	}
	ui_timer_cancel(ask_info, NULL);   /* (chosen once more meanwhile: this is its answer too) */
	char *copy = out ? strdup(out) : NULL, key[40] = "";
	for (char *rest = copy, *ln; (ln = pkgdb_line(&rest));) {
		pkgdb_strip_color(ln);
		char *colon = strstr(ln, " : ");
		if (*ln != ' ' && colon) {
			snprintf(key, sizeof key, "%.*s", (int)(colon - ln), ln);
			for (char *e = key + strlen(key); e > key && e[-1] == ' ';)
				*--e = 0;
			const char *v = colon + 3 + strspn(colon + 3, " ");
			if (!strcmp(key, "Optional Deps"))
				put_optional(v, 1);
			else
				put_field(key, v);
		} else if (*ln == ' ' && !strcmp(key, "Optional Deps"))   /* (another of them, on a line of its own) */
			put_optional(ln + strspn(ln, " "), 0);
	}
	free(copy);
	doc_done(info);
}

static void ask_info(void *arg)
{
	(void)arg;
	const Pkg *p = find_pkg(sel);
	if (!p || info_job)   /* (the one going: its end asks for this one) */
		return;
	snprintf(info_of, sizeof info_of, "%s", sel);
	char **argv = pkgdb_argv((const char *const[]){is_aur(p) && !p->installed ? "yay" : "pacman", p->installed ? "-Qi" : "-Si", "--", sel, NULL});
	info_job = argv ? job_run(argv, "/", NULL, 1, NULL, info_read, NULL) : NULL;
}

static void show_info(void)
{
	const Pkg *p = find_pkg(sel);
	ui_timer_cancel(ask_info, NULL);
	if (!p) {
		doc_clear(info, 1);
		doc_put(info, 0, DOC_DIM, _("Choose a package to see what it is."), 0, NULL);
		doc_done(info);
		return;
	}
	put_known(p);
	doc_done(info);
	ui_timer(60, ask_info, NULL);   /* (not at every one passed with the arrows) */
}

/* ---------- Files ---------- */

static char files_of[128];

static void files_read(int ok, const char *out, void *arg)
{
	(void)arg;
	files_job = NULL;
	if (strcmp(files_of, sel)) {
		show_files();
		return;
	}
	char *copy = ok && out ? strdup(out) : NULL;
	const char **v = malloc(MAX_FILES * sizeof *v);
	int n = 0;
	for (char *rest = v ? copy : NULL, *ln; n < MAX_FILES && (ln = pkgdb_line(&rest));)
		if (*ln && ln[strlen(ln) - 1] != '/')   /* (the folders themselves left out) */
			v[n++] = ln;
	const Pkg *p = find_pkg(sel);
	const char *none = p && p->installed ? _("It has no files of its own.")
	                   : _("What's in a package that isn't installed is only known once pacman has its lists of files (pacman -Fy).");
	ui_set_items(files, n ? v : &none, n ? n : 1);
	files->scroll = 0;
	free(v), free(copy);
	ui_damage(files);
}

static void show_files(void)
{
	const Pkg *p = find_pkg(sel);
	if (tabs->value != T_FILES || files_job || !strcmp(files_of, sel))
		return;
	snprintf(files_of, sizeof files_of, "%s", sel);
	ui_set_items(files, NULL, 0);
	files->value = -1;
	ui_damage(files);
	if (!p)
		return;
	if (is_aur(p) && !p->installed) {   /* (it's not made yet) */
		const char *none = _("Built on your computer from its source.");
		ui_set_items(files, &none, 1);
		ui_damage(files);
		return;
	}
	char **argv = pkgdb_argv((const char *const[]){"pacman", p->installed ? "-Qlq" : "-Flq", "--", sel, NULL});
	files_job = argv ? job_run(argv, "/", NULL, 1, NULL, files_read, NULL) : NULL;
}

/* ---------- Transaction: what's marked ---------- */

/* the marks, those to be put in from those to be taken out */
static void split_marks(Ticks *in, Ticks *out)
{
	in->n = out->n = 0;
	for (int i = 0; i < marks.n; i++)
		ticks_set(marks.v[i].aur & M_OUT ? out : in, marks.v[i].name, marks.v[i].aur & M_AUR, 1);
}

/* what goes with those taken out: what pacman removes too ("" when it can't be told) */
static void goes_too(const Ticks *out, Ticks *too)
{
	too->n = 0;
	int n;
	const char **names = ticks_names(out, -1, &n);
	char *also = names && n ? pkgdb_removes(names, n) : NULL;
	for (char *rest = also, *ln; (ln = pkgdb_line(&rest));)
		if (*ln && ticks_at(out, ln) < 0)
			ticks_set(too, ln, 0, 1);
	free(names), free(also);
}

static void put_part(const char *title, int style, const Ticks *t, int undo)
{
	char line[200], sz[32];
	if (!t->n)
		return;
	snprintf(line, sizeof line, "%s (%d)", title, t->n);
	doc_put(trans, 0, style, line, 0, NULL);
	doc_newline(trans, 2);
	int w = doc_widget(trans)->w - 24 - UI_SCROLL_W, at = w - 170 > 160 ? w - 170 : 160;
	for (int i = 0; i < t->n; i++) {
		const Pkg *p = find_pkg(t->v[i].name);
		doc_put_icon(trans, 12, p ? p->icon : NULL, t->v[i].name);
		if (t->v[i].aur && undo)
			doc_put(trans, -1, DOC_DIM, "  (AUR)", 0, NULL);
		*sz = 0;
		if (p && p->size > 0)
			programs_size(p->size, sz, sizeof sz);
		doc_put(trans, at, DOC_PLAIN, *sz ? sz : " ", 0, NULL);
		if (undo)
			doc_put(trans, at + 80, DOC_PLAIN, _("Undo"), L_UNDO, t->v[i].name);
		doc_newline(trans, 2);
	}
	doc_newline(trans, -8);
}

static void show_marks(void)
{
	Ticks in = {0}, out = {0}, too = {0};
	split_marks(&in, &out);
	goes_too(&out, &too);
	doc_clear(trans, 0);
	if (!marks.n)
		doc_put(trans, 0, DOC_DIM, _("Nothing is marked. Tick what you want to install; untick what you want to remove."), 0, NULL);
	put_part(_("Install"), DOC_IN, &in, 1);
	int n, c = 0;
	const char **names = ticks_names(&in, 0, &n);
	long long dl = names && n ? pkgdb_download(names, n, &c) : -1;
	free(names);
	if (dl >= 0) {
		char t[200], sz[32];
		programs_size(dl, sz, sizeof sz);
		if (c > n)
			snprintf(t, sizeof t, _("Download: %s, with the %d packages they need"), sz, c - n);
		else
			snprintf(t, sizeof t, _("Download: %s"), sz);
		doc_put(trans, 12, DOC_DIM, t, 0, NULL);
		doc_newline(trans, 8);
	}
	put_part(_("Remove"), DOC_OUT, &out, 1);
	put_part(_("Removed with them: nothing else needs it"), DOC_BOLD, &too, 0);
	doc_done(trans);
	free(in.v), free(out.v), free(too.v);
}

static void marks_changed(void)
{
	Ticks in = {0}, out = {0};
	split_marks(&in, &out);
	char t[200], a[60], b[60];
	snprintf(a, sizeof a, "%s (%d)", _("Install"), in.n);
	snprintf(b, sizeof b, "%s (%d)", _("Remove"), out.n);
	if (!marks.n)
		snprintf(t, sizeof t, "%s", _("Tick what you want to install; untick what you want to remove."));
	else
		snprintf(t, sizeof t, "%s%s%s", in.n ? a : "", in.n && out.n ? ", " : "", out.n ? b : "");
	ui_set_text(sum_l, t);
	sum_l->value = marks.n > 0;
	undo_b->disabled = apply_b->disabled = !marks.n || run_busy();
	char name[80];
	if (marks.n)
		snprintf(name, sizeof name, "%s (%d)", _("Transaction"), marks.n);
	else
		snprintf(name, sizeof name, "%s", _("Transaction"));
	const char *const names[] = {_("Information"), _("Files"), name, _("Output")};
	ui_set_items(tabs, names, 4);
	free(in.v), free(out.v);
	if (tabs->value == T_MARKS)
		show_marks();
	ui_redraw(win);
}

static void undo_all(Widget *w)
{
	(void)w;
	marks.n = 0;
	if (show_c->value == S_MARKED)
		refilter(0);
	marks_changed();
}

static void tab_changed(Widget *w)
{
	if (w->value == T_FILES)
		show_files();
	else if (w->value == T_MARKS)
		show_marks();
	ui_redraw(win);
}

/* a link in Information or in Transaction */
static void link_clicked(int link, const char *arg)
{
	if (link == L_WEB) {
		if (!strncmp(arg, "http://", 7) || !strncmp(arg, "https://", 8))
			sys_spawn((char *const[]){"xdg-open", (char *)arg, NULL});
	} else if (link == L_UNDO) {
		if (!run_busy())
			ticks_set(&marks, arg, 0, 0);
		marks_changed();
	} else if (link == L_PACKAGE) {
		if (row_of(arg) < 0) {   /* (not among those shown: all of them, then) */
			ui_set_text(find_e, "");
			*searched = 0, typed.n = 0;
			drop_aur();
			no_group();
			show_c->value = S_ALL;
			refilter(0);
			ui_redraw(win);
		}
		choose(row_of(arg));
	}
}

/* ---------- Apply: what's to go taken out, what's to come put in, the repositories' first and then the AUR's ---------- */

static void begin(void)
{
	tabs->value = T_OUTPUT;
	marks_changed();
}

static void done(int ok)
{
	(void)ok;
	programs_reload();
}

static void put_aur(int ok)
{
	programs_reload();
	int n;
	const char **names = ok ? ticks_names(&going_in, 1, &n) : NULL;
	if (names && n) {
		run_start(RUN_AUR_INSTALL, names, n, NULL, 0, done);
		begin();
	}
	free(names);
}

static void put_in(int ok)
{
	programs_reload();
	int n = 0;
	const char **names = ok ? ticks_names(&going_in, 0, &n) : NULL;
	if (names && n) {
		run_start(RUN_INSTALL, names, n, NULL, 0, put_aur);
		begin();
	} else
		put_aur(ok);
	free(names);
}

static void read_next(const char *was)   /* (the AUR's build scripts read, one after another; was: the one just read) */
{
	int i = was ? ticks_at(&going_in, was) + 1 : 0;
	while (i < going_in.n && !going_in.v[i].aur)
		i++;
	if (i < going_in.n) {
		aur_review(going_in.v[i].name, read_next);
		return;
	}
	int n = 0;
	const char **names = ticks_names(&going_out, -1, &n);
	if (names && n) {
		run_start(RUN_REMOVE, names, n, NULL, 0, put_in);
		begin();
	} else
		put_in(1);
	free(names);
}

static void apply_sure(int yes, void *arg)
{
	(void)arg;
	if (yes && !run_busy() && !aur_reviewing())
		read_next(NULL);
}

static void apply(Widget *w)
{
	(void)w;
	if (!marks.n || run_busy() || aur_reviewing())
		return;
	split_marks(&going_in, &going_out);
	Ticks too = {0};
	goes_too(&going_out, &too);
	char t[6000] = "", list[1600];
	const struct { const char *title; const Ticks *t; } part[] = {
		{_("Install"), &going_in}, {_("Remove"), &going_out}, {_("Removed with them: nothing else needs it"), &too}};
	size_t l = (size_t)snprintf(t, sizeof t, "%s", _("Make these changes?"));
	for (int i = 0; i < 3; i++)
		if (part[i].t->n) {
			ticks_say(part[i].t, list, sizeof list);
			l += (size_t)snprintf(t + l, sizeof t - l, "\n\n%s:\n%s", part[i].title, list);
		}
	free(too.v);
	ui_confirm(_("Add/Remove Programs"), t, "dialog-question", _("Apply"), _("Cancel"), apply_sure, NULL);
}

/* ---------- the page ---------- */

void catalog_reload(void)   /* what's installed has been read again */
{
	for (int i = marks.n - 1; i >= 0; i--) {   /* (those that are as they were to be aren't marked any more) */
		const char *name = marks.v[i].name;
		int have = pkgs_find(programs_installed(), name) != NULL;
		if (have != !!(marks.v[i].aur & M_OUT))
			ticks_set(&marks, name, 0, 0);
	}
	know_installed(&all);
	know_installed(&others);
	reorder();
	refilter(1);
	groups_stale = 1;
	*files_of = 0;
	if (on) {
		read_all();
		show_info();
		show_files();
	}
	marks_changed();
}

void catalog_forget(void) { forget_shown(); }

void catalog_show(int yes)
{
	Widget *w[] = {find_l, find_e, aur_c, show_l, show_c, table, tabs, doc_widget(info), files, doc_widget(trans), now_l, going_bar, log_l,
	               term_b, groups_l, rows_widget(group_rows), mark_all, sum_l, undo_b, apply_b};
	on = yes;
	for (size_t i = 0; i < sizeof w / sizeof *w; i++)
		w[i]->hidden = !yes;
	if (!yes)
		return;
	read_all();
	if (rows_selected(group_rows) < 0)
		rows_mark(group_rows, 0);
	win->focus = find_e;
	say_status();
	show_info();
	marks_changed();
}

static void place(Widget *wd, int x, int y, int w, int h)
{
	wd->x = x, wd->y = y, wd->w = w, wd->h = h;
}

void catalog_layout(int x, int y, int w, int h)
{
	int lw = ui_text_w(find_l->text, 0) + 6, aw = ui_text_w(aur_c->text, 0) + 22, sw = ui_text_w(show_l->text, 0) + 6, cw = 0;
	for (int i = 0; i < show_c->nitems; i++) {
		int iw = ui_text_w(show_c->items[i], 0) + 28;
		cw = iw > cw ? iw : cw;
	}
	place(show_c, x + w - cw, y, cw, 21);
	place(show_l, show_c->x - sw, y + 3, sw, 16);
	place(aur_c, show_l->x - 10 - aw, y + 1, aw, 18);
	place(find_l, x, y + 3, lw, 16);
	place(find_e, x + lw, y, aur_c->x - 10 - x - lw, 21);
	y += 27, h -= 27;
	int gw = w >= 600 ? 156 : 0, foot = 29;   /* (a small screen, big text: the groups give way to the list) */
	place(groups_l, x + w - gw, y, gw, 16);
	place(rows_widget(group_rows), x + w - gw, y + 18, gw, h - 18 - foot - 27);
	place(mark_all, x + w - gw, y + h - foot - 23, gw, 23);
	groups_l->hidden = rows_widget(group_rows)->hidden = mark_all->hidden = !on || !gw;
	int tw = w - (gw ? gw + 8 : 0), th = (h - foot) * 54 / 100;
	th = (th - 4 - HEAD) / ROW * ROW + 4 + HEAD;
	place(table, x, y, tw, th);
	int ty = y + th + 6, bh = y + h - foot - ty;
	place(tabs, x, ty, tw, bh);
	int px = x + 8, py = ty + 18 + 8, pw = tw - 16, ph = bh - 18 - 16;
	place(doc_widget(info), px, py, pw, ph);
	place(doc_widget(trans), px, py, pw, ph);
	place(files, px, py, pw, ph);
	int bw = ui_text_w(term_b->text, 0) + 24;
	place(now_l, px, py + 3, pw - bw - 8, 16);
	place(term_b, px + pw - bw, py - 2, bw, 23);
	place(going_bar, px, py + 24, pw, 18);
	place(log_l, px, py + 48, pw, ph - 48);
	int ub = ui_text_w(undo_b->text, 0) + 24, ab = ui_text_w(apply_b->text, 0) + 24;
	ub = ub < 100 ? 100 : ub, ab = ab < 100 ? 100 : ab;
	place(apply_b, x + w - ab, y + h - 23, ab, 23);
	place(undo_b, apply_b->x - 6 - ub, y + h - 23, ub, 23);
	place(sum_l, x, y + h - 19, undo_b->x - x - 8, 16);
}

void catalog_again(void)   /* F5 */
{
	all_when = -1;
}

void catalog_stop(void)
{
	Job **jobs[] = {&all_job, &size_job, &aur_job, &info_job, &files_job};
	for (size_t i = 0; i < sizeof jobs / sizeof *jobs; i++)
		if (*jobs[i])
			job_cancel(*jobs[i]);
}

void catalog_save(Config *c)
{
	config_set_bool(c, "programs", "search_aur", aur_c->value);
	config_set_int(c, "programs", "list_sort", sort_by);
	config_set_bool(c, "programs", "list_sort_down", sort_down);
}

void catalog_make(UiWindow *uw, const Config *cf)
{
	win = uw;
	sort_by = config_int(cf, "programs", "list_sort", C_NAME);
	sort_by = sort_by < C_NAME || sort_by >= NCOLS ? C_NAME : sort_by;
	sort_down = config_bool(cf, "programs", "list_sort_down", 0);
	find_l = ui_add(uw, UI_LABEL, 0, 0, 40, 16, _("Find:"));
	find_e = ui_add(uw, UI_EDIT, 0, 0, 10, 21, "");
	find_e->hint = _("A program's name, or what it does");
	find_e->on_change = typing;
	find_e->on_activate = search_now;
	int yay = pkgdb_has("yay");
	aur_c = ui_add(uw, UI_CHECK, 0, 0, 10, 18, yay ? _("Search the AUR") : _("Search the AUR (needs yay)"));
	aur_c->value = yay && config_bool(cf, "programs", "search_aur", 0);
	aur_c->disabled = !yay;
	aur_c->on_change = aur_toggled;
	show_l = ui_add(uw, UI_LABEL, 0, 0, 40, 16, _("Show:"));
	show_c = ui_add(uw, UI_COMBO, 0, 0, 120, 21, "");
	const char *const shows[] = {_("All"), _("Installed ones"), _("In the Start menu"), _("Not installed"), _("Marked")};
	ui_set_items(show_c, shows, 5);
	show_c->value = S_ALL;
	show_c->on_change = show_changed;
	table = ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, "");
	table->draw = table_draw;
	table->event = table_event;
	table->on_text = table_text;
	tabs = ui_add(uw, UI_TABS, 0, 0, 10, 10, "");
	tabs->on_change = tab_changed;
	info = doc_add(uw, link_clicked);
	trans = doc_add(uw, link_clicked);
	files = ui_add(uw, UI_LIST, 0, 0, 10, 10, "");
	files->view = UI_VIEW_PLAIN;
	now_l = ui_add(uw, UI_LABEL, 0, 0, 10, 16, _("Nothing has been changed yet."));
	now_l->clip = 1;
	going_bar = ui_add(uw, UI_PROGRESS, 0, 0, 10, 18, "");
	going_bar->max = 1;
	log_l = ui_add(uw, UI_LIST, 0, 0, 10, 10, "");
	log_l->view = UI_VIEW_PLAIN;
	term_b = ui_add(uw, UI_BUTTON, 0, 0, 130, 23, _("Open in Terminal"));
	ui_on_page(doc_widget(info), tabs, T_INFO);
	ui_on_page(files, tabs, T_FILES);
	ui_on_page(doc_widget(trans), tabs, T_MARKS);
	Widget *going[] = {now_l, going_bar, log_l, term_b};
	for (int i = 0; i < 4; i++)
		ui_on_page(going[i], tabs, T_OUTPUT);
	run_in(uw, now_l, going_bar, log_l, term_b);
	groups_l = ui_add(uw, UI_LABEL, 0, 0, 10, 16, _("Package groups:"));
	groups_l->value = 1;
	group_rows = rows_add(uw, 0, 0, 10, 10, &group_kind);
	mark_all = ui_add(uw, UI_BUTTON, 0, 0, 100, 23, _("Mark the Whole Group"));
	mark_all->disabled = 1;
	mark_all->on_change = mark_group;
	sum_l = ui_add(uw, UI_LABEL, 0, 0, 10, 16, "");
	undo_b = ui_add(uw, UI_BUTTON, 0, 0, 100, 23, _("Undo All"));
	undo_b->on_change = undo_all;
	apply_b = ui_add(uw, UI_BUTTON, 0, 0, 100, 23, _("Apply"));
	apply_b->on_change = apply;
}
