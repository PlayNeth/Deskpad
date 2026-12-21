/* deskpad-firewall: the Firewall window, laid out as Windows XP's was (General, Exceptions, Advanced), over ufw.
 * ufw is root's, even to look at: everything goes through deskpad-firewall-helper (pkexec), which answers with
 * ufw's own listings; they're read here. One thing at a time: a change, then the state read again. */
#define _GNU_SOURCE
#include "i18n.h"
#include "job.h"
#include "ui.h"
#include "version.h"

#include <ctype.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define W 460
#define H 470
enum { P_GENERAL, P_EXCEPTIONS, P_ADVANCED };
#define MAX_RULES 512
#define MAX_APPS 128

typedef struct { int number; char to[96], action[24], from[96]; int out; } Rule;

static UiWindow *win;
static Widget *tabs, *banner, *r_on, *r_off, *c_in, *c_out, *l_state;
static Widget *x_list, *x_add, *x_app, *x_del;
static Widget *a_log, *a_reset;
/* ufw's state, as last read */
static int known, active, pol_in, pol_out, log_level;   /* (policies: 0 allow, 1 deny, 2 reject) */
static Rule rules[MAX_RULES];
static int nrules;
static char apps[MAX_APPS][64];
static int napps;
static Job *job;
static int reads;          /* (how many times the state has been read) */
static char problem[400];   /* (why the state isn't known) */
static char **second_rule;  /* (a rule for UDP that waits for its TCP twin to be added) */

static const char *const pol_id[3] = {"allow", "deny", "reject"};
static const char *const log_id[4] = {"off", "low", "medium", "high"};

static void show(void);
static void read_state(void);

/* ---------- the helper ---------- */

static char **helper_argv(int n, ...)
{
	const char *dir = getenv("DESKPAD_HELPER_DIR");   /* (for trying it out from the source tree) */
	char h[PATH_MAX];
	snprintf(h, sizeof h, "%s/deskpad-firewall-helper", dir && *dir ? dir : DESKPAD_LIBDIR);
	int root = geteuid() == 0, k = 0;
	char **v = calloc((size_t)n + 3, sizeof *v);
	if (!v)
		return NULL;
	if (!root)
		v[k++] = strdup("pkexec");
	v[k++] = strdup(h);
	va_list ap;
	va_start(ap, n);
	for (int i = 0; i < n; i++)
		v[k++] = strdup(va_arg(ap, const char *));
	va_end(ap);
	for (int i = 0; i < k; i++)
		if (!v[i]) {
			argv_free(v);
			return NULL;
		}
	return v;
}

static char *trim(char *s)
{
	while (*s == ' ')
		s++;
	size_t n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\r'))
		s[--n] = 0;
	return s;
}

/* "[ 3] 25    DENY OUT    Anywhere    (out)": a rule */
static void parse_rule(char *line)
{
	if (nrules == MAX_RULES || line[0] != '[')
		return;
	char *end = strchr(line, ']');
	if (!end)
		return;
	Rule *r = &rules[nrules];
	memset(r, 0, sizeof *r);
	r->number = atoi(line + 1);
	static const char *const acts[] = {" ALLOW ", " DENY ", " REJECT ", " LIMIT "};
	char *act = NULL;
	size_t al = 0;
	for (int i = 0; i < 4 && !act; i++)
		if ((act = strstr(end, acts[i])))
			al = strlen(acts[i]);
	if (!act)
		return;
	*act = 0;
	snprintf(r->to, sizeof r->to, "%.95s", trim(end + 1));
	snprintf(r->action, sizeof r->action, "%.*s", (int)al - 2, act + 1);
	char *rest = act + al;
	rest = trim(rest);
	if (!strncmp(rest, "IN", 2) && (rest[2] == ' ' || !rest[2]))
		rest += 2;
	else if (!strncmp(rest, "OUT", 3) && (rest[3] == ' ' || !rest[3]))
		rest += 3, r->out = 1;
	else if (!strncmp(rest, "FWD", 3) && (rest[3] == ' ' || !rest[3]))
		rest += 3;
	char *tail = strstr(rest, "(out)");
	if (tail)
		*tail = 0;
	snprintf(r->from, sizeof r->from, "%.95s", trim(rest));
	nrules++;
}

static void status_read(int ok, const char *out, void *arg)
{
	(void)arg;
	int status = job_status(job);
	job = NULL;
	if (!ok) {
		known = 0;
		if (status == 126 || status == 127)
			snprintf(problem, sizeof problem, "%s", _("The firewall's settings are the administrator's: a password is needed to "
			                                          "see or change them."));
		else if (strstr(out, "isn't installed"))
			snprintf(problem, sizeof problem, "%s", _("ufw, the firewall this window works with, isn't installed.\n"
			                                          "Install the ufw package."));
		else {
			size_t n = strlen(out);
			snprintf(problem, sizeof problem, "%s\n%.200s", _("The firewall's state couldn't be read."),
			         out + (n > 200 ? n - 200 : 0));
		}
		show();
		return;
	}
	reads++;
	known = 1, active = 0, pol_in = 1, pol_out = 0, log_level = 0, nrules = napps = 0;
	problem[0] = 0;
	int part = 0;
	char *copy = strdup(out);
	for (char *save = NULL, *line = copy ? strtok_r(copy, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
		if (!strcmp(line, "--numbered--")) {
			part = 1;
			continue;
		}
		if (!strcmp(line, "--apps--")) {
			part = 2;
			continue;
		}
		if (part == 0) {
			if (!strncmp(line, "Status: ", 8))
				active = !strncmp(line + 8, "active", 6);
			else if (!strncmp(line, "Logging: ", 9)) {
				log_level = !strncmp(line + 9, "off", 3) ? 0 : strstr(line, "(medium)") ? 2 : strstr(line, "(high)") || strstr(line, "(full)") ? 3 : 1;
			} else if (!strncmp(line, "Default: ", 9)) {
				const char *in = strstr(line, "(incoming)"), *o = strstr(line, "(outgoing)");
				for (int i = 0; i < 3; i++) {
					size_t l = strlen(pol_id[i]);
					if (in && in - line > (long)l + 1 && !strncmp(in - l - 1, pol_id[i], l))
						pol_in = i;
					if (o && o - line > (long)l + 1 && !strncmp(o - l - 1, pol_id[i], l))
						pol_out = i;
				}
			}
		} else if (part == 1)
			parse_rule(line);
		else if (part == 2 && line[0] == ' ' && napps < MAX_APPS)
			snprintf(apps[napps++], sizeof apps[0], "%.63s", trim(line));
	}
	free(copy);
	show();
}

static void read_state(void)
{
	if (job)
		return;
	job = job_run(helper_argv(1, "status"), "/", NULL, 1, NULL, status_read, NULL);
	if (!job) {
		known = 0;
		snprintf(problem, sizeof problem, "%s", _("The firewall's helper couldn't be started."));
	}
	show();
}

static void changed(int ok, const char *out, void *arg)
{
	(void)arg;
	int status = job_status(job);
	job = NULL;
	if (!ok) {   /* (its twin isn't tried after it) */
		argv_free(second_rule);
		second_rule = NULL;
	}
	if (!ok && status != 126 && status != 127) {
		char t[700];
		size_t n = strlen(out);
		while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
			n--;
		size_t from = n > 300 ? n - 300 : 0;
		snprintf(t, sizeof t, "%s\n\n%.*s", _("The firewall couldn't be changed."), (int)(n - from), out + from);
		ui_message(_("Firewall"), t);
	}
	read_state();
}

static void change(char **argv)
{
	if (job) {
		argv_free(argv);
		return;
	}
	job = job_run(argv, "/", NULL, 0, NULL, changed, NULL);
	show();
}

/* ---------- General ---------- */

static void draw_banner(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	RGB c = !known ? (RGB){128, 128, 128} : active ? (RGB){0, 140, 60} : (RGB){200, 30, 30};
	fill(s->pm, wd->x + 2, wd->y + 2, 6, wd->h - 4, c);
	/* a wall of bricks, in the state's colour */
	int bx = wd->x + 20, by = wd->y + (wd->h - 30) / 2;
	fill(s->pm, bx, by, 32, 30, c);
	for (int r = 0; r <= 5; r++) {
		line(s->pm, bx, by + r * 6, bx + 31, by + r * 6, C_WINDOW);
		for (int k = r % 2 ? 8 : 0; k < 32 && r < 5; k += 16)
			line(s->pm, bx + k, by + r * 6, bx + k, by + r * 6 + 6, C_WINDOW);
	}
	BFont *f = ui_font(0), *fb = ui_font(1);
	const char *title = !known ? _("The firewall's state isn't known") : active ? _("The firewall is on") : _("The firewall is off");
	const char *text = !known ? (job ? _("Reading it...") : "")
	                   : active ? _("Connections from outside are handled as set below.")
	                            : _("Every connection is let through. Turning it on is recommended.");
	font_draw(fb, s, wd->x + 64, wd->y + 14 + font_ascent(fb), C_TEXT, title, -1);
	font_draw_fit(f, s, wd->x + 64, wd->y + 16 + font_height(fb) + font_ascent(f), wd->w - 72, C_TEXT, text);
}

static void onoff_changed(Widget *w)
{
	if (!w->value || !known)
		return;
	if ((w == r_on) != active)
		change(helper_argv(1, w == r_on ? "enable" : "disable"));
}

static void policy_changed(Widget *w)
{
	int out = w == c_out;
	/* (the lists' order: what's usual first. Incoming: block, refuse, allow; outgoing: allow, block, refuse) */
	static const int in_map[3] = {1, 2, 0}, out_map[3] = {0, 1, 2};
	if (!known || w->value < 0 || w->value > 2)
		return;
	int pol = out ? out_map[w->value] : in_map[w->value];
	if (pol != (out ? pol_out : pol_in))
		change(helper_argv(3, "default", out ? "outgoing" : "incoming", pol_id[pol]));
}

/* ---------- Exceptions ---------- */

static UiWindow *dlg;
static Widget *d_preset, *d_port, *d_proto, *d_action, *d_dir, *d_from, *d_apps;
static const char *const act_id[4] = {"allow", "deny", "reject", "limit"};

static const struct { const char *name, *port; int proto; } presets[] = {
    {NULL, "", 0},   /* ("(choose one, or type below)") */
    {"SSH", "22", 0}, {"HTTP", "80", 0}, {"HTTPS", "443", 0}, {"FTP", "21", 0}, {"Samba", "445", 0},
    {"Remote Desktop (RDP)", "3389", 0}, {"VNC", "5900", 0}, {"KDE Connect", "1714:1764", 2},
    {"Syncthing", "22000", 2}, {"Minecraft", "25565", 0}, {"BitTorrent", "6881:6889", 2},
};
#define NPRESETS ((int)(sizeof presets / sizeof *presets))

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

static void dlg_cancel(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

static void preset_chosen(Widget *w)
{
	if (w->value <= 0 || w->value >= NPRESETS)
		return;
	ui_set_text(d_port, presets[w->value].port);
	d_proto->value = presets[w->value].proto;
	ui_redraw(dlg);
}

static void port_ok(Widget *w)
{
	(void)w;
	if (job)   /* (one thing at a time: again when what's being done is) */
		return;
	const char *port = d_port->text, *from = *d_from->text ? d_from->text : "any";
	int bad = !*port, many = 0;
	for (const char *p = port; *p; p++) {
		bad |= !isdigit((unsigned char)*p) && *p != ':' && *p != ',';
		many |= *p == ':' || *p == ',';
	}
	if (bad) {
		ui_message(_("Add a Port"), _("Type a port number (22), a range (5000:5010) or several (80,443)."));
		return;
	}
	for (const char *p = from; *p; p++)
		if (!isxdigit((unsigned char)*p) && !strchr(":./ny", *p)) {
			ui_message(_("Add a Port"), _("Type an address (192.168.0.10), a network (192.168.0.0/24), or any."));
			return;
		}
	char **a, **b = NULL;
	const char *act = act_id[d_action->value], *dir = d_dir->value ? "out" : "in";
	/* (both protocols: one rule for a single port; ufw wants two for a range or a list) */
	if (d_proto->value == 2 && many) {
		a = helper_argv(6, "rule", act, dir, port, "tcp", from);
		b = helper_argv(6, "rule", act, dir, port, "udp", from);
	} else
		a = helper_argv(6, "rule", act, dir, port, d_proto->value == 0 ? "tcp" : d_proto->value == 1 ? "udp" : "any", from);
	ui_close(dlg);
	argv_free(second_rule);
	second_rule = b;   /* (it goes after the first: one thing at a time) */
	change(a);
}

static void add_port(Widget *w)
{
	(void)w;
	if (dlg || job || !known)
		return;
	int w_ = 360, h = 250;
	dlg = ui_window(_("Add a Port"), w_, h, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	int lx = 12, ex = 130, ew = w_ - ex - 12, y = 14;
	ui_add(dlg, UI_LABEL, lx, y + 4, 114, 16, _("Common services:"));
	d_preset = ui_add(dlg, UI_COMBO, ex, y, ew, 21, "");
	const char *names[NPRESETS];
	names[0] = _("(choose one, or type below)");
	for (int i = 1; i < NPRESETS; i++)
		names[i] = presets[i].name;
	ui_set_items(d_preset, names, NPRESETS);
	d_preset->value = 0;
	d_preset->on_change = preset_chosen;
	y += 30;
	ui_add(dlg, UI_LABEL, lx, y + 4, 114, 16, _("Port:"));
	d_port = ui_add(dlg, UI_EDIT, ex, y, 110, 21, "");
	d_proto = ui_add(dlg, UI_COMBO, ex + 116, y, ew - 116, 21, "");
	const char *const protos[] = {"TCP", "UDP", _("TCP and UDP")};
	ui_set_items(d_proto, protos, 3);
	d_proto->value = 0;
	y += 30;
	ui_add(dlg, UI_LABEL, lx, y + 4, 114, 16, _("Action:"));
	d_action = ui_add(dlg, UI_COMBO, ex, y, ew, 21, "");
	const char *const acts[] = {_("Allow"), _("Block (no answer)"), _("Refuse (answer no)"), _("Limit (allow, but not too often)")};
	ui_set_items(d_action, acts, 4);
	d_action->value = 0;
	y += 30;
	ui_add(dlg, UI_LABEL, lx, y + 4, 114, 16, _("Direction:"));
	d_dir = ui_add(dlg, UI_COMBO, ex, y, ew, 21, "");
	const char *const dirs[] = {_("Incoming"), _("Outgoing")};
	ui_set_items(d_dir, dirs, 2);
	d_dir->value = 0;
	y += 30;
	ui_add(dlg, UI_LABEL, lx, y + 4, 114, 16, _("From:"));
	d_from = ui_add(dlg, UI_EDIT, ex, y, ew, 21, "any");
	Widget *o = ui_add(dlg, UI_BUTTON, w_ - 12 - 75 - 6 - 75, h - 35, 75, 23, _("OK"));
	o->is_default = 1, o->on_change = port_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, w_ - 12 - 75, h - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	dlg->focus = d_port;
	XSetTransientForHint(ui_display(), dlg->xwin, win->xwin);
	ui_show(dlg);
}

static void app_ok(Widget *w)
{
	(void)w;
	int i = d_apps->value;
	if (job || i < 0 || i >= napps)
		return;
	char **a = helper_argv(3, "app", act_id[d_action->value], apps[i]);
	ui_close(dlg);
	change(a);
}

static void add_app(Widget *w)
{
	(void)w;
	if (dlg || job || !known || !napps)
		return;
	int w_ = 340, h = 320;
	dlg = ui_window(_("Add a Program"), w_, h, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 12, w_ - 24, 32, _("Programs that told the firewall which ports they use:"));
	d_apps = ui_add(dlg, UI_LIST, 12, 46, w_ - 24, h - 46 - 80, "");
	d_apps->view = UI_VIEW_PLAIN;
	const char *names[MAX_APPS];
	for (int i = 0; i < napps; i++)
		names[i] = apps[i];
	ui_set_items(d_apps, names, napps);
	d_apps->value = 0;
	d_apps->on_activate = app_ok;
	ui_add(dlg, UI_LABEL, 12, h - 70, 60, 16, _("Action:"));
	d_action = ui_add(dlg, UI_COMBO, 76, h - 74, w_ - 88, 21, "");
	const char *const acts[] = {_("Allow"), _("Block (no answer)"), _("Refuse (answer no)"), _("Limit (allow, but not too often)")};
	ui_set_items(d_action, acts, 4);
	d_action->value = 0;
	Widget *o = ui_add(dlg, UI_BUTTON, w_ - 12 - 75 - 6 - 75, h - 35, 75, 23, _("OK"));
	o->is_default = 1, o->on_change = app_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, w_ - 12 - 75, h - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	XSetTransientForHint(ui_display(), dlg->xwin, win->xwin);
	ui_show(dlg);
}

static int del_number, del_reads;   /* (the rule asked about, and which reading of the rules its number is from) */
static void delete_answered(int yes, void *arg)
{
	(void)arg;
	if (!yes || job || del_reads != reads)   /* (read again since: the numbers may be other rules' now) */
		return;
	char n[16];
	snprintf(n, sizeof n, "%d", del_number);
	change(helper_argv(2, "delete", n));
}

static void delete_rule(Widget *w)
{
	(void)w;
	if (x_list->value < 0 || x_list->value >= nrules || job)
		return;
	del_number = rules[x_list->value].number, del_reads = reads;
	ui_confirm(_("Firewall"), _("Delete this exception?"), "dialog-question", _("Yes"), _("No"), delete_answered, NULL);
}

static void rule_selected(Widget *w)
{
	x_del->disabled = job != NULL || w->value < 0 || w->value >= nrules;
	ui_redraw(win);
}

/* ---------- Advanced ---------- */

static void log_changed(Widget *w)
{
	if (known && w->value >= 0 && (size_t)w->value < sizeof log_id / sizeof *log_id && w->value != log_level)
		change(helper_argv(2, "logging", log_id[w->value]));
}

static void reset_answered(int yes, void *arg)
{
	(void)arg;
	if (yes)
		change(helper_argv(1, "reset"));
}

static void reset_clicked(Widget *w)
{
	(void)w;
	if (!job && known)
		ui_confirm(_("Firewall"), _("This deletes every exception and turns the firewall off, as it was when it was "
		                             "installed.\nDo you want to restore the defaults?"),
		           "dialog-warning", _("Yes"), _("No"), reset_answered, NULL);
}

/* ---------- the window ---------- */

static const char *action_name(const char *a)
{
	return !strcmp(a, "ALLOW") ? _("Allow") : !strcmp(a, "DENY") ? _("Block") : !strcmp(a, "REJECT") ? _("Refuse")
	       : !strcmp(a, "LIMIT") ? _("Limit") : a;
}

static void show(void)
{
	if (!job && second_rule) {
		char **v = second_rule;
		second_rule = NULL;
		change(v);
		return;
	}
	int busy = job != NULL, off = !known || busy;
	static const int in_pos[3] = {2, 0, 1}, out_pos[3] = {0, 1, 2};
	r_on->value = known && active, r_off->value = known && !active;
	r_on->disabled = r_off->disabled = c_in->disabled = c_out->disabled = off;
	c_in->value = known ? in_pos[pol_in] : -1;
	c_out->value = known ? out_pos[pol_out] : -1;
	ui_set_text(l_state, known ? "" : problem);
	char *items[MAX_RULES] = {0};
	const char *icons[MAX_RULES];
	int sel = x_list->value;
	for (int i = 0; i < nrules && known; i++) {
		if (asprintf(&items[i], "%s\t%s\t%s\t%s", rules[i].to, action_name(rules[i].action),
		             rules[i].out ? _("Outgoing") : _("Incoming"), !strcmp(rules[i].from, "Anywhere") ? _("Anywhere") : rules[i].from) < 0)
			items[i] = NULL;
		icons[i] = !strcmp(rules[i].action, "ALLOW") || !strcmp(rules[i].action, "LIMIT") ? "network-transmit-receive" : "dialog-error";
	}
	int n = known ? nrules : 0;
	ui_set_items(x_list, (const char *const *)items, n);
	ui_set_item_icons(x_list, icons, n);
	for (int i = 0; i < n; i++)
		free(items[i]);
	x_list->value = sel >= 0 && sel < n ? sel : -1;
	x_add->disabled = off;
	x_app->disabled = off || !napps;
	x_del->disabled = off || x_list->value < 0;
	a_log->disabled = a_reset->disabled = off;
	a_log->value = known ? log_level : -1;
	ui_redraw(win);
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, tabs, page);
	return w;
}

static void closed(UiWindow *uw)
{
	(void)uw;
	ui_quit();
}

static void close_clicked(Widget *w)
{
	(void)w;
	ui_quit();
}

static void retry_clicked(Widget *w)
{
	(void)w;
	read_state();
}

static void draw_icon(Drawable d, int x, int y, int arg)   /* a brick wall */
{
	(void)arg;
	fill(d, x + 2, y + 4, 28, 24, (RGB){190, 70, 40});
	for (int r = 0; r <= 4; r++) {
		line(d, x + 2, y + 4 + r * 6, x + 29, y + 4 + r * 6, (RGB){230, 220, 200});
		for (int k = r % 2 ? 7 : 0; k < 28 && r < 4; k += 14)
			line(d, x + 2 + k, y + 4 + r * 6, x + 2 + k, y + 10 + r * 6, (RGB){230, 220, 200});
	}
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-firewall");
	if (ui_init()) {
		fprintf(stderr, "deskpad-firewall: can't open the display\n");
		return 1;
	}
	win = ui_window(_("Firewall"), W, H, 1);
	if (!win)
		return 1;
	ui_window_icon(win, draw_icon, 0);
	win->on_close = closed;
	tabs = ui_add(win, UI_TABS, 8, 8, W - 16, H - 16 - 34, "");
	const char *const names[] = {_("General"), _("Exceptions"), _("Advanced")};
	ui_set_items(tabs, names, 3);
	Widget *cl = ui_add(win, UI_BUTTON, W - 8 - 75, H - 8 - 23, 75, 23, _("Close"));
	cl->on_change = close_clicked;
	int fw = ui_text_w(_("Refresh"), 0) + 16;
	Widget *again = ui_add(win, UI_BUTTON, 8, H - 8 - 23, fw < 90 ? 90 : fw, 23, _("Refresh"));
	again->on_change = retry_clicked;
	int px = 22, py = 42, pw = W - 44;
	/* General */
	banner = on(ui_add(win, UI_CUSTOM, px, py, pw, 60, ""), P_GENERAL);
	banner->draw = draw_banner;
	r_on = on(ui_add(win, UI_RADIO, px + 8, py + 76, pw - 16, 18, _("On (recommended)")), P_GENERAL);
	on(ui_add(win, UI_LABEL, px + 28, py + 96, pw - 36, 32,
	          _("Connections from outside are blocked, except the ones on the Exceptions tab.")), P_GENERAL);
	r_off = on(ui_add(win, UI_RADIO, px + 8, py + 136, pw - 16, 18, _("Off (not recommended)")), P_GENERAL);
	on(ui_add(win, UI_LABEL, px + 28, py + 156, pw - 36, 32,
	          _("Every connection is let through. Avoid this on networks you don't trust.")), P_GENERAL);
	r_on->group = r_off->group = 1;
	r_on->on_change = r_off->on_change = onoff_changed;
	on(ui_add(win, UI_GROUP, px, py + 198, pw, 92, _("Connections with no exception of their own")), P_GENERAL);
	on(ui_add(win, UI_LABEL, px + 14, py + 224, 120, 16, _("Incoming:")), P_GENERAL);
	c_in = on(ui_add(win, UI_COMBO, px + 140, py + 220, pw - 154, 21, ""), P_GENERAL);
	const char *const ins[] = {_("Block (recommended)"), _("Refuse (answer no)"), _("Allow")};
	ui_set_items(c_in, ins, 3);
	on(ui_add(win, UI_LABEL, px + 14, py + 254, 120, 16, _("Outgoing:")), P_GENERAL);
	c_out = on(ui_add(win, UI_COMBO, px + 140, py + 250, pw - 154, 21, ""), P_GENERAL);
	const char *const outs[] = {_("Allow (recommended)"), _("Block (no answer)"), _("Refuse (answer no)")};
	ui_set_items(c_out, outs, 3);
	c_in->on_change = c_out->on_change = policy_changed;
	l_state = on(ui_add(win, UI_LABEL, px, py + 302, pw, 60, ""), P_GENERAL);
	/* Exceptions */
	on(ui_add(win, UI_LABEL, px, py, pw, 32,
	          _("These connections are handled their own way, whatever the General tab says:")), P_EXCEPTIONS);
	x_list = on(ui_add(win, UI_LIST, px, py + 34, pw, H - 16 - 34 - py - 34 - 50, ""), P_EXCEPTIONS);
	x_list->view = UI_VIEW_DETAILS;
	x_list->full_row = 1;
	const char *const cols[] = {_("Port or Program"), _("Action"), _("Direction"), _("From")};
	const int widths[] = {150, 70, 80, 110}, right[] = {0, 0, 0, 0};
	ui_list_columns(x_list, cols, widths, right, 4);
	x_list->on_change = rule_selected;
	int by = H - 16 - 34 - 38;
	x_add = on(ui_add(win, UI_BUTTON, px, by, 100, 23, _("Add Port...")), P_EXCEPTIONS);
	x_add->on_change = add_port;
	x_app = on(ui_add(win, UI_BUTTON, px + 106, by, 116, 23, _("Add Program...")), P_EXCEPTIONS);
	x_app->on_change = add_app;
	x_del = on(ui_add(win, UI_BUTTON, px + pw - 90, by, 90, 23, _("Delete")), P_EXCEPTIONS);
	x_del->on_change = delete_rule;
	/* Advanced */
	on(ui_add(win, UI_GROUP, px, py, pw, 96, _("Security logging")), P_ADVANCED);
	on(ui_add(win, UI_LABEL, px + 14, py + 22, pw - 28, 32,
	          _("What the firewall blocks can be written to the system's log:")), P_ADVANCED);
	int lw = ui_text_w(_("Logging:"), 0) + 4;
	lw = lw < 80 ? 80 : lw;
	on(ui_add(win, UI_LABEL, px + 14, py + 62, lw, 16, _("Logging:")), P_ADVANCED);
	a_log = on(ui_add(win, UI_COMBO, px + 20 + lw, py + 58, 180, 21, ""), P_ADVANCED);
	const char *const logs[] = {_("Off"), _("Low"), _("Medium"), _("High")};
	ui_set_items(a_log, logs, 4);
	a_log->on_change = log_changed;
	on(ui_add(win, UI_GROUP, px, py + 110, pw, 96, _("Default settings")), P_ADVANCED);
	int rw = ui_text_w(_("Restore Defaults"), 0) + 16;
	rw = rw < 130 ? 130 : rw;
	on(ui_add(win, UI_LABEL, px + 14, py + 132, pw - 48 - rw, 60,
	          _("Deletes every exception and turns the firewall off, as it was when it was installed.")), P_ADVANCED);
	a_reset = on(ui_add(win, UI_BUTTON, px + pw - 14 - rw, py + 142, rw, 23, _("Restore Defaults")), P_ADVANCED);
	a_reset->on_change = reset_clicked;
	ui_show(win);
	read_state();
	ui_run();
	return 0;
}
