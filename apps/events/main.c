/* deskpad-events: Event Viewer, as Windows' is: the system's log, newest first, each event's type (error, warning,
 * information), when, where from and what it says; one opened in Event Properties. It's journald's log, read with
 * journalctl (JSON, newest first, the last few thousand): the system's or the user's own, one boot or all,
 * filtered by type and by what's typed in Find. */
#define _GNU_SOURCE
#include "clip.h"
#include "i18n.h"
#include "job.h"
#include "ui.h"
#include "util.h"
#include "version.h"

#include <X11/keysym.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MENU_H 20
#define BAR_H 32
#define STATUS_H 20
#define MAX_EVENTS 5000
#define MAX_BOOTS 64
#define MAX_TEXT 16384   /* (of what an event says) */

typedef struct {
	unsigned long long usec;   /* (when: microseconds since 1970) */
	int prio, pid, uid;
	char source[64], unit[96], host[64];
	char *msg;
} Event;

static Event *evs;
static int nevs;
static int *shown, nshown;
static char boots[MAX_BOOTS][40];      /* (journalctl's offsets: "0", "-1"...) */
static char boot_names[MAX_BOOTS][120];
static int nboots;
static Job *job;
static char problem[400];

static UiWindow *win;
static Widget *menubar, *log_c, *boot_c, *level_c, *find_e, *list, *status;

/* ---------- journalctl's JSON: one flat object a line ---------- */

static const char *skip_ws(const char *p)
{
	while (*p == ' ' || *p == '\t')
		p++;
	return p;
}

static void put_utf8(char **o, char *end, unsigned c)
{
	char b[4];
	int n = utf8_put(c, b);
	for (int i = 0; i < n && *o < end; i++)
		*(*o)++ = b[i];
}

/* a string (decoded into out, when out isn't NULL), from its opening quote; where it ends */
static const char *json_string(const char *p, char *out, size_t n)
{
	char *o = out, *end = out ? out + n - 1 : NULL;
	p++;
	while (*p && *p != '"') {
		unsigned c = (unsigned char)*p++;
		if (c == '\\' && *p) {
			char e = *p++;
			switch (e) {
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'u': {
				char hex[5] = {0};
				for (int i = 0; i < 4 && *p; i++)
					hex[i] = *p++;
				c = (unsigned)strtoul(hex, NULL, 16);
				if (c >= 0xd800 && c < 0xdc00 && p[0] == '\\' && p[1] == 'u' && p[2] && p[3] && p[4] && p[5]) {   /* (a surrogate pair) */
					char lo[5] = {p[2], p[3], p[4], p[5], 0};
					unsigned l = (unsigned)strtoul(lo, NULL, 16);
					if (l >= 0xdc00 && l < 0xe000) {
						c = 0x10000 + ((c - 0xd800) << 10) + (l - 0xdc00);
						p += 6;
					}
				}
				if (o)
					put_utf8(&o, end, c);
				continue;
			}
			default: c = (unsigned char)e;
			}
		}
		if (o && o < end)
			*o++ = (char)c;
	}
	if (o)
		*o = 0;
	return *p == '"' ? p + 1 : p;
}

/* a value of any kind, skipped; an array of numbers (journald's for text that isn't UTF-8) read as bytes into out */
static const char *json_value(const char *p, char *out, size_t n)
{
	p = skip_ws(p);
	if (out && n)
		*out = 0;
	if (*p == '"')
		return json_string(p, out, n);
	if (*p == '[') {
		size_t k = 0;
		p++;
		while (*p && *p != ']') {
			p = skip_ws(p);
			if (*p == '"')   /* (a field given more than once: its first) */
				p = json_string(p, k ? NULL : out, n);
			else {
				char *e;
				long v = strtol(p, &e, 10);
				if (e == p)
					break;
				if (out && k + 1 < n)
					out[k++] = v >= 0x20 || v == '\n' || v == '\t' ? (char)v : ' ';
				p = e;
			}
			p = skip_ws(p);
			if (*p == ',')
				p++;
		}
		if (out && k)
			out[k] = 0;
		return *p == ']' ? p + 1 : p;
	}
	const char *s = p;   /* (a number, null, true, false) */
	while (*p && *p != ',' && *p != '}')
		p++;
	if (out && n)
		setf(out, n, "%.*s", (int)(p - s), s);
	return p;
}

static int parse_event(const char *line, Event *ev)
{
	const char *p = skip_ws(line);
	if (*p != '{')
		return 0;
	p++;
	memset(ev, 0, sizeof *ev);
	ev->prio = 6, ev->pid = -1, ev->uid = -1;
	char key[64], val[MAX_TEXT], comm[64] = "", ident[64] = "";
	char *msg = NULL;
	while (*(p = skip_ws(p)) == '"') {
		p = json_string(p, key, sizeof key);
		p = skip_ws(p);
		if (*p != ':')
			break;
		p++;
		int want = !strcmp(key, "MESSAGE") || !strcmp(key, "__REALTIME_TIMESTAMP") || !strcmp(key, "PRIORITY") ||
		           !strcmp(key, "SYSLOG_IDENTIFIER") || !strcmp(key, "_COMM") || !strcmp(key, "_PID") ||
		           !strcmp(key, "_UID") || !strcmp(key, "_SYSTEMD_UNIT") || !strcmp(key, "_HOSTNAME");
		p = json_value(p, want ? val : NULL, sizeof val);
		if (!want) {
		} else if (!strcmp(key, "MESSAGE")) {
			free(msg);
			msg = strdup(val);
		} else if (!strcmp(key, "__REALTIME_TIMESTAMP"))
			ev->usec = strtoull(val, NULL, 10);
		else if (!strcmp(key, "PRIORITY"))
			ev->prio = atoi(val);
		else if (!strcmp(key, "SYSLOG_IDENTIFIER"))
			setf(ident, sizeof ident, "%s", val);
		else if (!strcmp(key, "_COMM"))
			setf(comm, sizeof comm, "%s", val);
		else if (!strcmp(key, "_PID"))
			ev->pid = atoi(val);
		else if (!strcmp(key, "_UID"))
			ev->uid = atoi(val);
		else if (!strcmp(key, "_SYSTEMD_UNIT"))
			setf(ev->unit, sizeof ev->unit, "%s", val);
		else if (!strcmp(key, "_HOSTNAME"))
			setf(ev->host, sizeof ev->host, "%s", val);
		p = skip_ws(p);
		if (*p == ',')
			p++;
	}
	setf(ev->source, sizeof ev->source, "%s", *ident ? ident : *comm ? comm : "kernel");
	ev->msg = msg ? msg : strdup("");
	return ev->msg != NULL;
}

/* ---------- reading ---------- */

static void free_events(void)
{
	for (int i = 0; i < nevs; i++)
		free(evs[i].msg);
	nevs = 0;
}

static const char *type_name(int prio)
{
	return prio <= 3 ? _("Error") : prio == 4 ? _("Warning") : _("Information");
}

static const char *type_icon(int prio)
{
	return prio <= 3 ? "dialog-error" : prio == 4 ? "dialog-warning" : "dialog-information";
}

static void when_text(unsigned long long usec, char *date, size_t dn, char *tim, size_t tn)
{
	time_t t = (time_t)(usec / 1000000);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(date, dn, "%x", &tm);
	char c[32];
	i18n_clock(c, sizeof c, &tm, 1);
	setf(tim, tn, "%s:%02d", c, tm.tm_sec);
}

static void props_follow(void);

static void fill_list(void)
{
	char want[256] = "";
	i18n_fold(find_e->text, want, sizeof want);
	int *ns = realloc(shown, (size_t)(nevs ? nevs : 1) * sizeof *ns);
	if (!ns)
		return;
	shown = ns;
	nshown = 0;
	static char low[MAX_TEXT + 1024];   /* (letters may take another byte in lower case) */
	for (int i = 0; i < nevs; i++) {
		if (*want) {   /* (Find: in what it says, or where it's from) */
			i18n_fold(evs[i].msg, low, sizeof low);
			int hit = strstr(low, want) != NULL;
			if (!hit) {
				i18n_fold(evs[i].source, low, sizeof low);
				hit = strstr(low, want) != NULL;
			}
			if (!hit)
				continue;
		}
		shown[nshown++] = i;
	}
	char **items = calloc((size_t)nshown + 1, sizeof *items);
	const char **icons = calloc((size_t)nshown + 1, sizeof *icons);
	for (int k = 0; items && icons && k < nshown; k++) {
		const Event *e = &evs[shown[k]];
		char d[64], t[32], first[200], pid[16] = "";
		when_text(e->usec, d, sizeof d, t, sizeof t);
		setf(first, sizeof first, "%.*s", (int)strcspn(e->msg, "\n\t"), e->msg);
		if (e->pid >= 0)
			setf(pid, sizeof pid, "%d", e->pid);
		if (asprintf(&items[k], "%s\t%s\t%s\t%s\t%s\t%s", type_name(e->prio), d, t, e->source, pid, first) < 0)
			items[k] = NULL;
		icons[k] = type_icon(e->prio);
	}
	if (items && icons) {
		ui_set_items(list, (const char *const *)items, nshown);
		ui_set_item_icons(list, icons, nshown);
		list->value = nshown ? 0 : -1;
		list->scroll = 0;
	}
	for (int k = 0; items && k < nshown; k++)
		free(items[k]);
	free(items), free(icons);
	props_follow();
	ui_redraw(win);
}

static unsigned reading;   /* (the read wanted now: an earlier one, cancelled, may still end after it began) */

static void read_done(int ok, const char *out, void *arg)
{
	if ((uintptr_t)arg != reading)
		return;
	job = NULL;
	free_events();
	*problem = 0;
	if (!evs)
		evs = malloc(MAX_EVENTS * sizeof *evs);
	for (const char *l = out; evs && l && *l && nevs < MAX_EVENTS;) {
		const char *e = strchr(l, '\n');
		size_t len = e ? (size_t)(e - l) : strlen(l);
		if (*l == '{') {
			char *line = strndup(l, len);
			if (line && parse_event(line, &evs[nevs]))
				nevs++;
			free(line);
		}
		l = e ? e + 1 : NULL;
	}
	if (!nevs && !ok) {
		const char *why = strstr(out, "command not found") || strstr(out, "No such file") ? _("journalctl isn't installed.")
		                                                                                      : out;
		setf(problem, sizeof problem, "%.300s", why);
	}
	fill_list();
}

static void read_log(void)
{
	if (job)
		job_cancel(job);
	static const char *const prio[] = {"6", "3", "4", "7"};   /* (All but debug; errors; warnings; everything) */
	char **argv = calloc(16, sizeof *argv);
	int k = 0;
	if (!argv)
		return;
	argv[k++] = strdup("journalctl");
	argv[k++] = strdup("--no-pager");
	argv[k++] = strdup("--reverse");
	argv[k++] = strdup("--output=json");
	/* (long messages too, which it leaves out otherwise; and no more of each event than what's read here) */
	argv[k++] = strdup("--all");
	argv[k++] = strdup("--output-fields=MESSAGE,PRIORITY,SYSLOG_IDENTIFIER,_COMM,_PID,_UID,_SYSTEMD_UNIT,_HOSTNAME");
	if (asprintf(&argv[k++], "--lines=%d", MAX_EVENTS) < 0)
		argv[k - 1] = NULL;
	if (asprintf(&argv[k++], "--priority=%s", prio[level_c->value >= 0 && level_c->value < 4 ? level_c->value : 0]) < 0)
		argv[k - 1] = NULL;
	if (log_c->value == 1)
		argv[k++] = strdup("--user");
	else if (log_c->value == 2)
		argv[k++] = strdup("--dmesg");
	int b = boot_c->value;
	if (b >= 0 && b < nboots && strcmp(boots[b], "all") && asprintf(&argv[k++], "--boot=%s", boots[b]) < 0)
		argv[k - 1] = NULL;
	for (int i = 0; i < k; i++)
		if (!argv[i]) {
			argv_free(argv);
			return;
		}
	setf(problem, sizeof problem, "%s", _("Reading the log..."));
	ui_damage(status);
	job = job_run(argv, "/", NULL, 1, NULL, read_done, (void *)(uintptr_t)++reading);
	if (!job)
		setf(problem, sizeof problem, "%s", _("journalctl couldn't be started."));
}

/* the boots the log has: journalctl --list-boots ("IDX BOOT-ID FIRST — LAST"), newest first */
static void boots_done(int ok, const char *out, void *arg)
{
	(void)arg, (void)ok;
	nboots = 0;
	setf(boots[nboots], sizeof boots[0], "0");
	setf(boot_names[nboots++], sizeof boot_names[0], "%s", _("Since the computer was started"));
	char found[MAX_BOOTS][120], idx[MAX_BOOTS][40];
	int nf = 0;
	for (const char *l = out; l && *l && nf < MAX_BOOTS - 2;) {
		const char *e = strchr(l, '\n');
		char line[512];
		setf(line, sizeof line, "%.*s", (int)(e ? e - l : (long)strlen(l)), l);
		char i[40], id[64];
		int used = 0;
		if (sscanf(line, " %39s %63s %n", i, id, &used) >= 2 && (i[0] == '-' || (i[0] >= '1' && i[0] <= '9')) &&
		    strlen(id) == 32) {   /* (an earlier boot: when it began) */
			char *dash = strstr(line + used, "\xe2\x80\x94");   /* (an em dash between first and last) */
			if (dash)
				*dash = 0;
			setf(idx[nf], sizeof idx[0], "%s", i);
			setf(found[nf++], sizeof found[0], _("Started %s"), line + used);
		}
		l = e ? e + 1 : NULL;
	}
	for (int k = nf - 1; k >= 0 && nboots < MAX_BOOTS - 1; k--)   /* (the newest first) */
		if (strcmp(idx[k], "0")) {
			setf(boots[nboots], sizeof boots[0], "%s", idx[k]);
			setf(boot_names[nboots++], sizeof boot_names[0], "%s", found[k]);
		}
	setf(boots[nboots], sizeof boots[0], "all");
	setf(boot_names[nboots++], sizeof boot_names[0], "%s", _("All boots"));
	const char *items[MAX_BOOTS];
	for (int k = 0; k < nboots; k++)
		items[k] = boot_names[k];
	ui_set_items(boot_c, items, nboots);
	boot_c->value = 0;
	ui_damage(boot_c);
	read_log();
}

static void list_boots(void)
{
	char **argv = calloc(4, sizeof *argv);
	if (argv) {
		argv[0] = strdup("journalctl");
		argv[1] = strdup("--no-pager");
		argv[2] = strdup("--list-boots");
		if (!argv[0] || !argv[1] || !argv[2]) {
			argv_free(argv);
			argv = NULL;
		}
	}
	if (!job_run(argv, "/", NULL, 1, NULL, boots_done, NULL))
		boots_done(0, "", NULL);
}

/* ---------- Event Properties ---------- */

/* (what Copy gives is what's shown: the log may be read again, or the list narrowed, behind the window. at: -1 when the
   event's no longer in the list) */
typedef struct { int at; unsigned long long usec; int pid; char *text; Widget *f[8], *desc; } Props;
static UiWindow *props_w;
static Props props;

/* text broken into lines that fit w (at spaces where it can), for a list to show */
static int wrap(const char *s, int w, char ***out)
{
	BFont *f = ui_font(0);
	int n = 0, cap = 16;
	char **v = malloc((size_t)cap * sizeof *v);
	while (v && *s) {
		int cut = (int)strcspn(s, "\n");
		if (cut > w && w > 0)   /* (no letter's narrower than a pixel: a long line isn't measured whole, over and over) */
			for (cut = w; cut > 1 && ((unsigned char)s[cut] & 0xc0) == 0x80;)
				cut--;
		while (font_width(f, s, cut) > w && cut > 1) {   /* (back to a space, else a character at a time) */
			int sp = cut - 1;
			while (sp > 0 && s[sp] != ' ')
				sp--;
			if (sp > 0)
				cut = sp;
			else {
				cut--;
				while (cut > 1 && ((unsigned char)s[cut] & 0xc0) == 0x80)
					cut--;
			}
		}
		if (n == cap) {
			char **nv = realloc(v, (size_t)(cap *= 2) * sizeof *nv);
			if (!nv)
				break;
			v = nv;
		}
		v[n++] = strndup(s, (size_t)cut);
		s += cut;
		if (*s == ' ' || *s == '\n')
			s++;
	}
	*out = v;
	return v ? n : 0;
}

static char *event_text(const Event *e)   /* (as it's copied) */
{
	char d[64], t[32], pid[20] = "", *s;
	when_text(e->usec, d, sizeof d, t, sizeof t);
	if (e->pid >= 0)
		setf(pid, sizeof pid, "[%d]", e->pid);
	return asprintf(&s, "%s %s  %s  %s%s\n%s\n", d, t, type_name(e->prio), e->source, pid, e->msg) >= 0 ? s : NULL;
}

static void props_show(void)
{
	if (!props_w || props.at < 0 || props.at >= nshown)
		return;
	const Event *e = &evs[shown[props.at]];
	props.usec = e->usec, props.pid = e->pid;
	free(props.text);
	props.text = event_text(e);
	char d[64], t[32], user[64] = "", pid[16] = "-";
	when_text(e->usec, d, sizeof d, t, sizeof t);
	struct passwd *pw = e->uid >= 0 ? getpwuid((uid_t)e->uid) : NULL;
	if (pw)
		setf(user, sizeof user, "%s", pw->pw_name);
	else if (e->uid >= 0)
		setf(user, sizeof user, "%d", e->uid);
	if (e->pid >= 0)
		setf(pid, sizeof pid, "%d", e->pid);
	const char *v[8] = {d, t, type_name(e->prio), *user ? user : _("N/A"), *e->host ? e->host : "-", e->source,
	                    *e->unit ? e->unit : "-", pid};
	for (int i = 0; i < 8; i++)
		ui_set_text(props.f[i], v[i]);
	char **lines;
	int n = wrap(e->msg, props.desc->w - 2 * 4 - 20, &lines);
	ui_set_items(props.desc, (const char *const *)lines, n);
	props.desc->value = -1;
	props.desc->scroll = 0;
	for (int i = 0; i < n; i++)
		free(lines[i]);
	free(lines);
	list->value = props.at;
	ui_list_show(list, props.at);
	ui_redraw(props_w);
	ui_redraw(win);
}

/* the event shown, where it is in the list now */
static void props_follow(void)
{
	if (!props_w)
		return;
	props.at = -1;
	for (int i = 0; i < nshown && props.at < 0; i++)
		if (evs[shown[i]].usec == props.usec && evs[shown[i]].pid == props.pid)
			props.at = i;
}

static void props_step(Widget *w)
{
	int at = props.at + (w->value ? 1 : -1);
	if (at >= 0 && at < nshown) {
		props.at = at;
		props_show();
	}
}

static void props_copy(Widget *w)
{
	(void)w;
	if (props.text)
		clip_set_text(props.text);
}

static void props_close(Widget *w)
{
	(void)w;
	ui_close(props_w);
}

static void props_gone(UiWindow *uw)
{
	(void)uw;
	props_w = NULL;
	free(props.text);
	props.text = NULL;
}

static void open_props(int at)
{
	if (at < 0 || at >= nshown)
		return;
	props.at = at;
	if (props_w) {
		props_show();
		XRaiseWindow(ui_display(), props_w->xwin);
		return;
	}
	int W = 440, H = 500;
	props_w = ui_window(_("Event Properties"), W, H, 1);
	if (!props_w)
		return;
	props_w->on_destroy = props_gone;
	const char *k[8] = {_("Date:"), _("Time:"), _("Type:"), _("User:"), _("Computer:"), _("Source:"), _("Unit:"),
	                    _("Process ID:")};
	for (int i = 0; i < 8; i++) {
		ui_add(props_w, UI_LABEL, 12, 14 + i * 20, 84, 16, k[i]);
		props.f[i] = ui_add(props_w, UI_LABEL, 100, 14 + i * 20, W - 12 - 80 - 8 - 100, 16, "");
	}
	const char *const bl[3] = {_("Previous"), _("Next"), _("Copy")};   /* (Windows' arrows, and its Copy) */
	for (int i = 0; i < 3; i++) {
		Widget *b = ui_add(props_w, UI_BUTTON, W - 12 - 80, 12 + i * 28, 80, 23, bl[i]);
		b->value = i;
		b->on_change = i < 2 ? props_step : props_copy;
	}
	ui_add(props_w, UI_LABEL, 12, 180, W - 24, 16, _("Description:"));
	props.desc = ui_add(props_w, UI_LIST, 12, 198, W - 24, H - 198 - 48, "");
	props.desc->view = UI_VIEW_PLAIN;
	Widget *ok = ui_add(props_w, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	ok->is_default = ok->is_cancel = 1;
	ok->on_change = props_close;
	props_w->focus = ok;
	props_show();
	ui_show(props_w);
}

/* ---------- the window ---------- */

enum { M_REFRESH = 1, M_PROPS, M_COPY, M_EXIT, M_ABOUT };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_REFRESH: read_log(); break;
	case M_PROPS: open_props(list->value); break;
	case M_COPY: {
		char *s = list->value >= 0 && list->value < nshown ? event_text(&evs[shown[list->value]]) : NULL;
		if (s)
			clip_set_text(s);
		free(s);
		break;
	}
	case M_EXIT: ui_quit(); break;
	case M_ABOUT: {
		char t[300];
		setf(t, sizeof t, _("Event Viewer\nDeskpad %s\n\nShows the system's log (journald)."), DESKPAD_VERSION);
		ui_message(_("About Event Viewer"), t);
		break;
	}
	}
}

static void menubar_clicked(Widget *w)
{
	UiMenuItem m[4];
	int sel = list->value >= 0 && list->value < nshown;
	if (w->value == 0) {
		m[0] = (UiMenuItem){.label = _("Exit"), .id = M_EXIT};
		ui_menubar_open(w, m, 1, menu_chosen);
	} else if (w->value == 1) {
		m[0] = (UiMenuItem){.label = _("Refresh\tF5"), .id = M_REFRESH};
		m[1] = (UiMenuItem){.label = _("Copy"), .id = M_COPY, .disabled = !sel};
		m[2] = (UiMenuItem){.separator = 1};
		m[3] = (UiMenuItem){.label = _("Properties"), .id = M_PROPS, .disabled = !sel, .bold = 1};
		ui_menubar_open(w, m, 4, menu_chosen);
	} else {
		m[0] = (UiMenuItem){.label = _("About Event Viewer"), .id = M_ABOUT};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
}

static void context(Widget *w, int item, int x, int y)
{
	if (item < 0)
		return;
	UiMenuItem m[] = {{.label = _("Copy"), .id = M_COPY}, {.separator = 1},
	                  {.label = _("Properties"), .id = M_PROPS, .bold = 1}};
	ui_menu(w->win, m, 3, x, y, menu_chosen);
}

static void activated(Widget *w)
{
	open_props(w->value);
}

static void log_changed(Widget *w)
{
	(void)w;
	list_boots();
}

static void filter_changed(Widget *w)
{
	(void)w;
	read_log();
}

static void find_typed(void *arg)
{
	(void)arg;
	fill_list();
}

static void find_changed(Widget *w)
{
	(void)w;
	ui_timer_cancel(find_typed, NULL);
	ui_timer(250, find_typed, NULL);
}

static void draw_status(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 3, BEVEL_THIN_IN);
	char t[500];
	if (job)
		setf(t, sizeof t, "%s", _("Reading the log..."));
	else if (*problem)
		setf(t, sizeof t, "%s", problem);
	else if (nshown != nevs)
		setf(t, sizeof t, P_("%d of %d event", "%d of %d events", nevs), nshown, nevs);
	else
		setf(t, sizeof t, P_("%d event", "%d events", nevs), nevs);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, w->x + 8, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), w->w - 16, C_TEXT, t);
}

static Widget *l_log, *l_boot, *l_level, *l_find;

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h, y = MENU_H + 6;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	BFont *f = ui_font(0);
	int x = 8;
	Widget *lab[4] = {l_log, l_boot, l_level, l_find}, *ctl[4] = {log_c, boot_c, level_c, find_e};
	const int cw[4] = {150, 230, 170, 0};
	for (int i = 0; i < 4; i++) {
		int lw = font_width(f, lab[i]->text, -1) + 6;   /* (a little over: a shaped word can measure wider cut short) */
		lab[i]->x = x, lab[i]->y = y + 3, lab[i]->w = lw, lab[i]->h = 16;
		x += lw + 4;
		int w = cw[i] ? cw[i] : W - 8 - x;
		if (w < 80)
			w = 80;
		ctl[i]->x = x, ctl[i]->y = y, ctl[i]->w = w, ctl[i]->h = 21;
		x += w + 12;
	}
	list->x = 0, list->y = MENU_H + BAR_H, list->w = W, list->h = H - MENU_H - BAR_H - STATUS_H;
	status->x = 0, status->y = H - STATUS_H, status->w = W, status->h = STATUS_H;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (sym == XK_F5) {
		read_log();
		return 1;
	}
	if ((sym == XK_f || sym == XK_F) && (state & ControlMask)) {
		win->focus = find_e;
		ui_redraw(win);
		return 1;
	}
	return sym == XK_Escape && win->focus != find_e;   /* (a window, not a dialog: Escape doesn't close it) */
}

static int hook(XEvent *e)
{
	return clip_event(e);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-events");
	if (ui_init()) {
		fprintf(stderr, "deskpad-events: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	win = ui_window(_("Event Viewer"), 900, 560, 0);
	if (!win)
		return 1;
	ui_main_window(win);
	ui_window_icon_named(win, "deskpad-events");
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Action"), _("Help")};
	ui_set_items(menubar, menus, 3);
	menubar->on_change = menubar_clicked;
	l_log = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Log:"));
	log_c = ui_add(win, UI_COMBO, 0, 0, 10, 10, "");
	const char *const logs[] = {_("System"), _("My programs"), _("Kernel")};
	ui_set_items(log_c, logs, 3);
	log_c->value = argc > 1 && !strcmp(argv[1], "--user") ? 1 : 0;
	log_c->on_change = log_changed;
	l_boot = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Boot:"));
	boot_c = ui_add(win, UI_COMBO, 0, 0, 10, 10, "");
	boot_c->on_change = filter_changed;
	l_level = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Show:"));
	level_c = ui_add(win, UI_COMBO, 0, 0, 10, 10, "");
	const char *const levels[] = {_("All events"), _("Errors"), _("Warnings and errors"), _("Everything (debug too)")};
	ui_set_items(level_c, levels, 4);
	level_c->value = 0;
	level_c->on_change = filter_changed;
	l_find = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Find:"));
	find_e = ui_add(win, UI_EDIT, 0, 0, 10, 10, "");
	find_e->on_change = find_changed;
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->sort_col = -1;
	const char *const cols[] = {_("Type"), _("Date"), _("Time"), _("Source"), _("PID"), _("Message")};
	const int widths[] = {110, 84, 70, 140, 60, 600}, right[] = {0, 0, 0, 0, 1, 0};
	ui_list_columns(list, cols, widths, right, 6);
	list->on_activate = activated;
	list->on_context = context;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	layout(win);
	win->focus = list;
	ui_show(win);
	list_boots();
	ui_run();
	clip_keep();
	return 0;
}
