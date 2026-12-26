/* Regional Options, as Windows 2000 laid them out (ported from XControl's Date & Language):
 *   General:  the language of menus and dialogs, and the locale numbers, money, dates and times are shown in
 *             (with samples of each); for you alone, or for everyone on this computer; and Set Up More
 *             Languages (locale-gen, through deskpad-locale-helper and pkexec).
 *   Spelling: spelling.c's: the languages words are checked in, and your dictionary.
 * Yours: ~/.config/locale.conf (Deskpad reads it when the session starts, so every program it starts has it)
 * and ~/.config/environment.d (programs systemd starts for you). Everyone's: localed (org.freedesktop.locale1),
 * polkit asking for the password. Either takes effect when you log in again. */
#define _GNU_SOURCE
#include "cpl.h"

#include <ctype.h>
#include <langinfo.h>
#include <locale.h>
#include <monetary.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef DESKPAD_LIBDIR
#define DESKPAD_LIBDIR "/usr/lib/deskpad"
#endif
#define HELPER DESKPAD_LIBDIR "/deskpad-locale-helper"
#define LD "org.freedesktop.locale1", "/org/freedesktop/locale1", "org.freedesktop.locale1"
#define MAX_LOCALES 512

static const char *const format_vars[] = {"LC_TIME", "LC_NUMERIC", "LC_MONETARY", "LC_MEASUREMENT", "LC_PAPER"};
#define NFMT 5
static const char *const all_vars[] = {"LANG", "LANGUAGE", "LC_TIME", "LC_NUMERIC", "LC_MONETARY", "LC_MEASUREMENT",
                                       "LC_PAPER", "LC_COLLATE", "LC_CTYPE", "LC_MESSAGES", "LC_ADDRESS",
                                       "LC_TELEPHONE", "LC_NAME", "LC_IDENTIFICATION"};
#define NALL 14

static UiSheet *sheet;
static Widget *lang_c, *fmt_c, *me_r, *all_r, *samples[5], *note, *more_btn;
typedef struct { char code[64], name[128]; } Loc;
static Loc locs[MAX_LOCALES];
static int nlocs, dirty;

/* ---------- the languages ---------- */

static void normalize(const char *in, char *out, size_t n)   /* "pt_BR.utf8" -> "pt_BR.UTF-8" */
{
	char base[64], mod[32] = "";
	snprintf(base, sizeof base - 2, "%s", in);
	char *at = strchr(base, '@');
	if (at) {
		snprintf(mod, sizeof mod, "%s", at);
		*at = 0;
	}
	char *dot = strchr(base, '.');
	if (dot && (!strcasecmp(dot + 1, "utf8") || !strcasecmp(dot + 1, "utf-8")))
		strcpy(dot, ".UTF-8");   /* (a byte longer than "utf8": base has the room) */
	snprintf(out, n, "%s%s", base, mod);
}

/* "Portuguese (Brazil)": from the locale's own source (not needing it generated), else its code */
static void describe(const char *code, char *out, size_t n)
{
	char src[64], path[200], line[256], lang[96] = "", terr[96] = "";
	snprintf(src, sizeof src, "%s", code);
	char *dot = strchr(src, '.');
	if (dot) {   /* (pt_BR.UTF-8@x: pt_BR@x) */
		char *at = strchr(dot, '@');
		memmove(dot, at ? at : dot + strlen(dot), strlen(at ? at : dot + strlen(dot)) + 1);
	}
	snprintf(path, sizeof path, "/usr/share/i18n/locales/%s", src);
	FILE *f = fopen(path, "r");
	for (int k = 0; f && k < 300 && fgets(line, sizeof line, f) && !(*lang && *terr); k++) {
		char *q;
		if (!strncmp(line, "language", 8) && isspace((unsigned char)line[8]) && (q = strchr(line, '"')))
			snprintf(lang, sizeof lang, "%.*s", (int)strcspn(q + 1, "\""), q + 1);
		else if (!strncmp(line, "territory", 9) && isspace((unsigned char)line[9]) && (q = strchr(line, '"')))
			snprintf(terr, sizeof terr, "%.*s", (int)strcspn(q + 1, "\""), q + 1);
	}
	if (f)
		fclose(f);
	if (*lang && *terr)
		snprintf(out, n, "%s (%s)", lang, terr);
	else
		snprintf(out, n, "%s", *lang ? lang : code);
}

static int by_name(const void *a, const void *b)
{
	return i18n_collate(((const Loc *)a)->name, ((const Loc *)b)->name);
}

static int has(const Loc *list, int n, const char *code)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i].code, code))
			return 1;
	return 0;
}

static void load_installed(void)   /* the UTF-8 languages ready to use (locale -a) */
{
	char out[16384];
	sys_capture("locale -a", out, sizeof out);
	nlocs = 0;
	for (char *save, *t = strtok_r(out, "\n", &save); t && nlocs < MAX_LOCALES; t = strtok_r(NULL, "\n", &save)) {
		char low[64];
		snprintf(low, sizeof low, "%s", t);
		for (char *p = low; *p; p++)
			*p = (char)tolower((unsigned char)*p);
		if (!strstr(low, "utf8") && !strstr(low, "utf-8"))
			continue;
		if (!strncmp(t, "C.", 2) || !strncmp(t, "POSIX", 5))
			continue;
		char code[64];
		normalize(t, code, sizeof code);
		if (has(locs, nlocs, code))
			continue;
		snprintf(locs[nlocs].code, sizeof locs[0].code, "%s", code);
		describe(code, locs[nlocs].name, sizeof locs[0].name);
		nlocs++;
	}
	qsort(locs, (size_t)nlocs, sizeof *locs, by_name);
}

/* ---------- what's set: yours or everyone's ---------- */

typedef struct { char v[NALL][64]; } Vars;

static int var_index(const char *k)
{
	for (int i = 0; i < NALL; i++)
		if (!strcmp(all_vars[i], k))
			return i;
	return -1;
}

static void parse_line(Vars *out, const char *line)
{
	char k[64], v[128];
	const char *eq = strchr(line, '=');
	if (!eq || eq - line >= (int)sizeof k)
		return;
	snprintf(k, sizeof k, "%.*s", (int)(eq - line), line);
	snprintf(v, sizeof v, "%s", eq + 1);
	v[strcspn(v, "\r\n")] = 0;
	char *val = v;
	size_t l = strlen(val);
	if (l >= 2 && (val[0] == '"' || val[0] == '\'') && val[l - 1] == val[0]) {
		val[l - 1] = 0;
		val++;
	}
	int i = var_index(k);
	if (i >= 0)
		snprintf(out->v[i], sizeof out->v[i], "%.63s", val);
}

static void user_conf(char *out, size_t n)
{
	config_user_file(out, n, "locale.conf");
}

static void read_user(Vars *out)
{
	memset(out, 0, sizeof *out);
	char path[1100], line[256];
	user_conf(path, sizeof path);
	FILE *f = fopen(path, "r");
	while (f && fgets(line, sizeof line, f))
		if (line[0] != '#')
			parse_line(out, line);
	if (f)
		fclose(f);
}

static void read_system(Vars *out)
{
	memset(out, 0, sizeof *out);
	char **v = NULL;
	if (bus_get_strv(LD, "Locale", &v) == 0) {
		for (char **p = v; p && *p; p++) {
			parse_line(out, *p);
			free(*p);
		}
		free(v);
		return;
	}
	FILE *f = fopen("/etc/locale.conf", "r");   /* (no localed: its file) */
	char line[256];
	while (f && fgets(line, sizeof line, f))
		if (line[0] != '#')
			parse_line(out, line);
	if (f)
		fclose(f);
}

/* ---------- the combos and the samples ---------- */

static Vars had;                     /* (what's set, as it was read) */
/* what's neither the language's nor the formats', in the order of all_vars: LC_COLLATE, LC_CTYPE, LC_ADDRESS... kept as it
   was (LANGUAGE and LC_MESSAGES would win over the language chosen: they go) */
static int kept(int i) { return i >= 7 && strcmp(all_vars[i], "LC_MESSAGES") && *had.v[i]; }

static Loc shown[MAX_LOCALES + 1];   /* (the combos' entries: the installed ones, and the current one if it isn't) */
static int nshown;

static void fill_combo(Widget *c, const char *current, const char *first_label)
{
	const char *names[MAX_LOCALES + 2];
	int n = 0, off = first_label ? 1 : 0;
	if (first_label)
		names[n++] = first_label;
	for (int i = 0; i < nshown; i++)
		names[n++] = shown[i].name;
	ui_set_items(c, names, n);
	c->value = 0;
	for (int i = 0; current && *current && i < nshown; i++)
		if (!strcmp(shown[i].code, current))
			c->value = i + off;
}

static void fill_all(const Vars *v)
{
	nshown = 0;
	for (int i = 0; i < nlocs; i++)
		shown[nshown++] = locs[i];
	const char *cur[] = {v->v[0], v->v[2]};
	for (int k = 0; k < 2; k++) {   /* (a language set but not installed: kept as a choice, marked) */
		char code[64];
		normalize(cur[k], code, sizeof code);
		if (*code && !has(shown, nshown, code) && nshown < MAX_LOCALES + 1) {
			snprintf(shown[nshown].code, sizeof shown[0].code, "%s", code);
			char d[100];
			describe(code, d, sizeof d);
			snprintf(shown[nshown].name, sizeof shown[0].name, _("%s (not installed)"), d);
			nshown++;
		}
	}
	char lc[64], fc[64];
	normalize(v->v[0], lc, sizeof lc);
	normalize(v->v[2], fc, sizeof fc);
	fill_combo(lang_c, *lc ? lc : NULL, nshown ? NULL : _("(none installed)"));
	if (!*lc)
		lang_c->value = -1;
	fill_combo(fmt_c, *fc ? fc : NULL, _("Same as the language"));
	if (!*fc)
		fmt_c->value = 0;
}

static const char *chosen_lang(void)
{
	return lang_c->value >= 0 && lang_c->value < nshown ? shown[lang_c->value].code : "";
}

static const char *chosen_fmt(void)   /* ("": the language's) */
{
	return fmt_c->value >= 1 && fmt_c->value <= nshown ? shown[fmt_c->value - 1].code : "";
}

static void show_samples(void)
{
	const char *code = *chosen_fmt() ? chosen_fmt() : chosen_lang();
	char text[5][200];
	locale_t l = *code ? newlocale(LC_ALL_MASK, code, (locale_t)0) : (locale_t)0;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	if (l) {
		locale_t old = uselocale(l);
		snprintf(text[0], sizeof text[0], "%'.2f", 123456789.0);
		if (strfmon_l(text[1], sizeof text[1], l, "%n", 123456789.0) < 0)
			text[1][0] = 0;
		strftime_l(text[2], sizeof text[2], "%X", &tm, l);
		strftime_l(text[3], sizeof text[3], "%x", &tm, l);
		strftime_l(text[4], sizeof text[4], "%A, %x", &tm, l);
		uselocale(old);
		freelocale(l);
	} else
		for (int i = 0; i < 5; i++)
			snprintf(text[i], sizeof text[i], "%s", _("(this language isn't installed)"));
	for (int i = 0; i < 5; i++)
		ui_set_text(samples[i], text[i]);
	ui_redraw(sheet->win);
}

static void show_note(void)
{
	char t[600];
	const char *sess = getenv("LANG");
	snprintf(t, sizeof t, "%s%s%s", all_r->value ? _("Changes take effect for everyone the next time they log in.") :
	                                                _("Changes take effect the next time you log in."),
	         sess && *sess ? "  " : "", "");
	if (sess && *sess) {
		size_t l = strlen(t);
		snprintf(t + l, sizeof t - l, _("This session runs in %s."), sess);
	}
	if (all_r->value) {
		Vars u;
		read_user(&u);
		if (*u.v[0] || *u.v[2]) {
			size_t l = strlen(t);
			snprintf(t + l, sizeof t - l, "  %s", _("Your own settings win over these for you."));
		}
	}
	ui_set_text(note, t);
}

static void load_scope(void)
{
	Vars v;
	if (all_r->value)
		read_system(&v);
	else {
		read_user(&v);
		if (!*v.v[0]) {   /* (nothing of your own yet: what you have now) */
			Vars s;
			read_system(&s);
			v = s;
		}
	}
	had = v;
	fill_all(&v);
	show_samples();
	show_note();
	dirty = 0;
}

static void picked(Widget *wd)
{
	(void)wd;
	dirty = 1;
	show_samples();
	ui_sheet_changed(sheet);
}

static void scope_chosen(Widget *wd)
{
	(void)wd;
	load_scope();
	ui_redraw(sheet->win);
}

/* ---------- applying ---------- */

static void system_done(const char *error, void *arg)
{
	(void)arg;
	if (error) {
		char msg[600];
		snprintf(msg, sizeof msg, _("The language couldn't be changed for everyone:\n%s"), error);
		ui_message(_("Regional Options"), msg);
	}
}

static void apply(UiWindow *uw)
{
	(void)uw;
	spelling_page_apply();
	if (!dirty)
		return;
	const char *lang = chosen_lang(), *fmt = chosen_fmt();
	if (!*lang)
		return;
	if (all_r->value) {
		sd_bus_message *m = bus_new_call(LD, "SetLocale");
		char vals[NALL][96];
		const char *strv[NALL + 1];
		int n = 0;
		snprintf(vals[n], sizeof vals[n], "LANG=%s", lang);
		strv[n] = vals[n];
		n++;
		for (int i = 0; *fmt && i < NFMT; i++) {
			snprintf(vals[n], sizeof vals[n], "%s=%s", format_vars[i], fmt);
			strv[n] = vals[n];
			n++;
		}
		for (int i = 0; i < NALL; i++)
			if (kept(i)) {
				snprintf(vals[n], sizeof vals[n], "%s=%s", all_vars[i], had.v[i]);
				strv[n] = vals[n];
				n++;
			}
		strv[n] = NULL;
		if (!m || sd_bus_message_append_strv(m, (char **)strv) < 0 || sd_bus_message_append(m, "b", 1) < 0 ||
		    bus_send_async(m, system_done, NULL) != 0) {
			if (m)
				sd_bus_message_unref(m);
			ui_message(_("Regional Options"), _("The language can't be changed for everyone: localed (systemd) isn't answering."));
			return;
		}
	} else {
		char body[2048], path[1100];
		int len = snprintf(body, sizeof body, "# Your language and formats (Control Panel > Regional Options). Read when "
		                   "you log in.\nLANG=%s\n", lang);
		for (int i = 0; *fmt && i < NFMT; i++)
			len += snprintf(body + len, sizeof body - (size_t)len, "%s=%s\n", format_vars[i], fmt);
		for (int i = 0; i < NALL; i++)
			if (kept(i))
				len += snprintf(body + len, sizeof body - (size_t)len, "%s=%s\n", all_vars[i], had.v[i]);
		user_conf(path, sizeof path);
		int bad = sys_write_file(path, body) < 0;
		config_user_file(path, sizeof path, "environment.d/90-deskpad-locale.conf");   /* (programs systemd starts) */
		bad |= sys_write_file(path, body) < 0;
		if (bad)
			ui_message(_("Regional Options"), _("The settings couldn't be saved.\nCheck that ~/.config can be written to."));
	}
	dirty = 0;
	show_note();
}

/* ---------- Set Up More Languages ---------- */

static UiWindow *more;
static Widget *more_list;
static Loc *avail;
static int navail;

static void more_gone(UiWindow *uw)
{
	(void)uw;
	more = NULL;
	free(avail);
	avail = NULL;
}

static void enabled(int code, const char *out, void *arg)
{
	(void)arg;
	if (more_btn) {
		more_btn->disabled = 0;
		ui_set_text(more_btn, _("Set Up More Languages..."));
	}
	if (code == 126 || code == 127)   /* (the password dialog dismissed, or no pkexec) */
		return;
	if (code != 0) {
		char msg[900];
		snprintf(msg, sizeof msg, _("The languages couldn't be added.\n\n%s"), out);
		ui_message(_("Regional Options"), msg);
		return;
	}
	if (sheet) {
		load_installed();
		int was = dirty;
		Vars v;
		v = (Vars){0};
		snprintf(v.v[0], sizeof v.v[0], "%s", chosen_lang());
		snprintf(v.v[2], sizeof v.v[2], "%s", chosen_fmt());
		fill_all(&v);
		show_samples();
		dirty = was;
	}
}

static void more_add(Widget *wd)
{
	(void)wd;
	int sel[64], n = ui_list_selected(more_list, sel, 64);
	if (!n)
		return;
	char *argv[72] = {"pkexec", HELPER, "enable"};
	int k = 3;
	for (int i = 0; i < n && k < 70; i++)
		argv[k++] = avail[sel[i]].code;
	argv[k] = NULL;
	if (sys_run_bg(argv, enabled, NULL) == 0 && more_btn) {
		more_btn->disabled = 1;
		ui_set_text(more_btn, _("Adding languages..."));
		ui_redraw(sheet->win);
	}
	ui_close(more);
}

static void more_cancel(Widget *wd)
{
	(void)wd;
	ui_close(more);
}

static void open_more(Widget *wd)
{
	(void)wd;
	if (more) {
		XRaiseWindow(ui_display(), more->xwin);
		return;
	}
	if (access(HELPER, X_OK) != 0) {
		ui_message(_("Regional Options"), _("Adding languages needs deskpad-locale-helper, which isn't installed."));
		return;
	}
	FILE *f = fopen("/usr/share/i18n/SUPPORTED", "r");
	if (!f) {
		ui_message(_("Regional Options"), _("This system has no list of languages to add (/usr/share/i18n/SUPPORTED)."));
		return;
	}
	avail = calloc(1024, sizeof *avail);
	navail = 0;
	char line[256], code[64], cs[32];
	while (avail && navail < 1024 && fgets(line, sizeof line, f))
		if (sscanf(line, "%63s %31s", code, cs) == 2 && !strcmp(cs, "UTF-8") && !has(locs, nlocs, code) &&
		    !has(avail, navail, code)) {
			snprintf(avail[navail].code, sizeof avail[0].code, "%s", code);
			describe(code, avail[navail].name, sizeof avail[0].name);
			navail++;
		}
	fclose(f);
	if (!avail)
		return;
	qsort(avail, (size_t)navail, sizeof *avail, by_name);
	more = ui_window(_("Set Up More Languages"), 400, 380, 1);
	if (!more)
		return;
	more->on_destroy = more_gone;
	ui_add(more, UI_LABEL, 12, 12, 376, 46, _("Choose the languages to make available (Ctrl+click for several). "
	                                         "They're made for the whole computer, which can take a few minutes."));
	more_list = ui_add(more, UI_LIST, 12, 62, 376, 270, "");
	more_list->view = UI_VIEW_DETAILS;
	more_list->multi = 1;
	more_list->full_row = 1;
	more_list->sort_col = -1;
	const char *const cols[] = {_("Language"), _("Code")};
	const int widths[] = {240, 110}, right[] = {0, 0};
	ui_list_columns(more_list, cols, widths, right, 2);
	char **rows = calloc((size_t)(navail ? navail : 1), sizeof *rows);
	for (int i = 0; rows && i < navail; i++)
		if ((rows[i] = malloc(200)))
			snprintf(rows[i], 200, "%s\t%s", avail[i].name, avail[i].code);
	int ok = rows != NULL;
	for (int i = 0; ok && i < navail; i++)
		ok = rows[i] != NULL;
	if (ok)
		ui_set_items(more_list, (const char *const *)rows, navail);
	for (int i = 0; rows && i < navail; i++)
		free(rows[i]);
	free(rows);
	Widget *b = ui_add(more, UI_BUTTON, 400 - 12 - 75 * 2 - 6, 344, 75, 23, _("Add"));
	b->is_default = 1;
	b->on_change = more_add;
	b = ui_add(more, UI_BUTTON, 400 - 12 - 75, 344, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = more_cancel;
	more->focus = more_list;
	ui_show(more);
}

/* ---------- the sheet ---------- */

static void forget(UiWindow *uw)
{
	(void)uw;
	if (more)
		ui_close(more);
	sheet = NULL;
	more_btn = NULL;
	spelling_page_gone();
}

/* (its Spelling page shown: Languages and Dictionary..., from the programs that check) */
void regional_spelling_open(void)
{
	regional_applet_open();
	if (sheet) {
		sheet->tabs->value = 1;
		ui_redraw(sheet->win);
	}
}

void regional_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("General"), _("Spelling")};
	/* (taller by as much as the locale's label takes a second line) */
	const char *loc_t = _("Your locale (numbers, currency, dates and times):");
	int dy = ui_label_h(loc_t, 400 - 30 - 24) - 16;
	sheet = ui_sheet(_("Regional Options"), tabs, 2, 400, 470 + dy, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-desktop-locale");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	Widget *before = uw->last;
	load_installed();
	ui_add(uw, UI_GROUP, px, py, pw, 152 + dy, _("Language and formats"));
	ui_add(uw, UI_LABEL, px + 12, py + 20, pw - 24, 16, _("Language for menus and dialogs:"));
	lang_c = ui_add(uw, UI_COMBO, px + 12, py + 38, pw - 24, 21, "");
	ui_add(uw, UI_LABEL, px + 12, py + 68, pw - 24, 16 + dy, loc_t);
	py += dy;
	fmt_c = ui_add(uw, UI_COMBO, px + 12, py + 86, pw - 24, 21, "");
	lang_c->on_change = fmt_c->on_change = picked;
	int cw = ui_text_w(_("Change it for:"), 0) + 4, mw = ui_text_w(_("Just me"), 0) + 19;   /* (as long as their words) */
	cw = cw < 90 ? 90 : cw, mw = mw < 100 ? 100 : mw;
	ui_add(uw, UI_LABEL, px + 12, py + 122, cw, 16, _("Change it for:"));
	me_r = ui_add(uw, UI_RADIO, px + 14 + cw, py + 120, mw, 18, _("Just me"));
	all_r = ui_add(uw, UI_RADIO, px + 14 + cw + mw, py + 120, pw - 26 - cw - mw, 18, _("Everyone"));
	me_r->group = all_r->group = 1;
	me_r->value = 1;
	me_r->on_change = all_r->on_change = scope_chosen;
	ui_add(uw, UI_GROUP, px, py + 162, pw, 130, _("Samples"));
	static const char *const labels[] = {N_("Number:"), N_("Currency:"), N_("Time:"), N_("Short date:"), N_("Long date:")};
	int sw = 90;
	for (int i = 0; i < 5; i++)
		sw = ui_text_w(_(labels[i]), 0) + 4 > sw ? ui_text_w(_(labels[i]), 0) + 4 : sw;
	for (int i = 0; i < 5; i++) {
		ui_add(uw, UI_LABEL, px + 12, py + 182 + i * 21, sw, 16, _(labels[i]));
		samples[i] = ui_add(uw, UI_LABEL, px + 14 + sw, py + 182 + i * 21, pw - 26 - sw, 16, "");
	}
	note = ui_add(uw, UI_LABEL, px, py + 302, pw, 46, "");
	py -= dy;   /* (the button at the page's foot, which grew as much) */
	more_btn = ui_add(uw, UI_BUTTON, px + pw - 170, py + ph - 24, 170, 23, _("Set Up More Languages..."));
	more_btn->on_change = open_more;
	for (Widget *w = before->next; w; w = w->next)
		ui_on_page(w, sheet->tabs, 0);
	spelling_page(sheet, 1);
	load_scope();
	uw->focus = sheet->tabs;
	ui_show(uw);
}
