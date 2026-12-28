/* deskpad-firewall: the Firewall window, laid out as Windows XP's was (General, Exceptions, Advanced), over ufw.
 * ufw is root's, even to look at: everything goes through deskpad-firewall-helper (pkexec), which answers with
 * ufw's own listings; they're read here. One thing at a time: a change, then the state read again. */
#define _GNU_SOURCE
#include "config.h"
#include "i18n.h"
#include "job.h"
#include "ufw.h"
#include "ui.h"
#include "util.h"
#include "version.h"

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

static UiWindow *win;
static Widget *tabs, *banner, *r_on, *r_off, *c_in, *c_out, *l_state, *b_theirs;
static Widget *x_list, *x_add, *x_app, *x_del;
static Widget *a_log, *a_reset;
/* ufw's state, as last read */
static int known;
static Ufw fw;
static Job *job;
static int reads;          /* (how many times the state has been read) */
static char problem[400];   /* (why the state isn't known) */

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

/* the end of what was printed, whole characters of it */
static const char *last_of(const char *s, size_t most)
{
	size_t n = strlen(s);
	s += n > most ? n - most : 0;
	while (((unsigned char)*s & 0xc0) == 0x80)
		s++;
	return s;
}

static void status_read(int ok, const char *out, void *arg)
{
	(void)arg;
	int status = job_status(job);
	job = NULL;
	if (!ok || !ufw_read(&fw, out)) {
		known = 0;
		if (status == 126 || status == 127)
			snprintf(problem, sizeof problem, "%s", _("The firewall's settings are the administrator's: a password is needed to "
			                                          "see or change them."));
		else if (strstr(out, "isn't installed"))
			snprintf(problem, sizeof problem, "%s", _("ufw, the firewall this window works with, isn't installed.\n"
			                                          "Install the ufw package."));
		else {
			snprintf(problem, sizeof problem, "%s\n%.200s", _("The firewall's state couldn't be read."), last_of(out, 200));
		}
		show();
		return;
	}
	reads++;
	known = 1;
	problem[0] = 0;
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
	if (!ok && status != 126 && status != 127) {
		char t[700];
		const char *end = last_of(out, 300);
		size_t n = strlen(end);
		while (n && (end[n - 1] == '\n' || end[n - 1] == ' '))
			n--;
		snprintf(t, sizeof t, "%s\n\n%.*s", _("The firewall couldn't be changed."), (int)n, end);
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

/* another firewall's the one that's on (firewalld, or rules written by hand), not ufw */
static int theirs(void)
{
	return *fw.other && !(known && fw.active);
}

static void draw_banner(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	RGB c = theirs() ? (RGB){210, 140, 0} : !known ? (RGB){128, 128, 128} : fw.active ? (RGB){0, 140, 60} : (RGB){200, 30, 30};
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
	const char *title = !known ? _("The firewall's state isn't known") : fw.active ? _("The firewall is on") : _("The firewall is off");
	char file[200];
	setf(file, sizeof file, _("Its rules are written by hand, in %s."), !strcmp(fw.other, "iptables") ? "/etc/iptables/iptables.rules" : "/etc/nftables.conf");
	if (theirs())
		title = _("Another firewall is on");
	const char *text = theirs() ? (strcmp(fw.other, "firewalld") ? file : _("It's firewalld, which has settings of its own."))
	                   : !known ? (job ? _("Reading it...") : "")
	                   : fw.active ? _("Connections from outside are handled as set below.")
	                            : _("Every connection is let through. Turning it on is recommended.");
	font_draw(fb, s, wd->x + 64, wd->y + 14 + font_ascent(fb), C_TEXT, title, -1);
	font_draw_fit(f, s, wd->x + 64, wd->y + 16 + font_height(fb) + font_ascent(f), wd->w - 72, C_TEXT, text);
}

static void on_answered(int yes, void *arg)
{
	(void)arg;
	if (yes && !job && known && !fw.active)
		change(helper_argv(1, "enable"));
	else
		show();
}

static void onoff_changed(Widget *w)
{
	if (!w->value || !known)
		return;
	if (w == r_on && theirs()) {
		char t[700];
		snprintf(t, sizeof t, _("This computer already has a firewall on: %s. With two at once, what one lets through the other can still block, and it's hard to tell which.\n"
		                        "It's best to turn that one off first. Turn this one on anyway?"), fw.other);
		ui_confirm(_("Firewall"), t, "dialog-warning", _("Yes"), _("No"), on_answered, NULL);
	} else if ((w == r_on) != fw.active)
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
	if (pol != (out ? fw.out : fw.in))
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

static void action_combo(int x, int y, int w)
{
	d_action = ui_add(dlg, UI_COMBO, x, y, w, 21, "");
	const char *const acts[] = {_("Allow"), _("Block (no answer)"), _("Refuse (answer no)"), _("Limit (allow, but not too often)")};
	ui_set_items(d_action, acts, 4);
	d_action->value = 0;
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
	if (!ufw_ports_ok(port)) {
		ui_message(_("Add a Port"), _("Type a port number (22), a range (5000:5010) or several (80,443)."));
		return;
	}
	if (!ufw_address_ok(from)) {
		ui_message(_("Add a Port"), _("Type an address (192.168.0.10), a network (192.168.0.0/24), or any."));
		return;
	}
	char **a = helper_argv(6, "rule", act_id[d_action->value], d_dir->value ? "out" : "in", port,
	                       d_proto->value == 0 ? "tcp" : d_proto->value == 1 ? "udp" : "any", from);
	ui_close(dlg);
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
	action_combo(ex, y, ew);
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
	if (job || i < 0 || i >= fw.napps)
		return;
	char **a = helper_argv(3, "app", act_id[d_action->value], fw.apps[i]);
	ui_close(dlg);
	change(a);
}

static void add_app(Widget *w)
{
	(void)w;
	if (dlg || job || !known || !fw.napps)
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
	for (int i = 0; i < fw.napps; i++)
		names[i] = fw.apps[i];
	ui_set_items(d_apps, names, fw.napps);
	d_apps->value = 0;
	d_apps->on_activate = app_ok;
	ui_add(dlg, UI_LABEL, 12, h - 70, 60, 16, _("Action:"));
	action_combo(76, h - 74, w_ - 88);
	Widget *o = ui_add(dlg, UI_BUTTON, w_ - 12 - 75 - 6 - 75, h - 35, 75, 23, _("OK"));
	o->is_default = 1, o->on_change = app_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, w_ - 12 - 75, h - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	XSetTransientForHint(ui_display(), dlg->xwin, win->xwin);
	ui_show(dlg);
}

static Rule del_rule;   /* (the one asked about, and which reading of the rules it's from) */
static int del_reads;
static void delete_answered(int yes, void *arg)
{
	(void)arg;
	if (!yes || job || del_reads != reads)   /* (read again since: the numbers may be other rules' now) */
		return;
	char n[16];
	snprintf(n, sizeof n, "%d", del_rule.number);
	if (del_rule.number)   /* (with its line: another program may have changed them since) */
		change(helper_argv(3, "delete", n, del_rule.line));
	else
		change(helper_argv(2, "delete-added", del_rule.line));
}

static void delete_rule(Widget *w)
{
	(void)w;
	if (x_list->value < 0 || x_list->value >= fw.nrules || job)
		return;
	del_rule = fw.rules[x_list->value], del_reads = reads;
	ui_confirm(_("Firewall"), _("Delete this exception?"), "dialog-question", _("Yes"), _("No"), delete_answered, NULL);
}

static void rule_selected(Widget *w)
{
	x_del->disabled = job != NULL || w->value < 0 || w->value >= fw.nrules;
	ui_redraw(win);
}

/* ---------- Advanced ---------- */

static void log_changed(Widget *w)
{
	if (known && w->value >= 0 && (size_t)w->value < sizeof log_id / sizeof *log_id && w->value != fw.log)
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

/* a place as ufw words it: "Anywhere", "Anywhere (v6)", "Anywhere on eth0" */
static const char *place_name(const char *s, char *t, size_t n)
{
	size_t l = strlen("Anywhere");
	if (strncmp(s, "Anywhere", l) || (s[l] && !strchr(" /", s[l])))
		return s;
	setf(t, n, "%s%s", _("Anywhere"), s + l);
	return t;
}

static void show(void)
{
	int busy = job != NULL, off = !known || busy;
	char both[400] = "";
	static const int in_pos[3] = {2, 0, 1}, out_pos[3] = {0, 1, 2};
	r_on->value = known && fw.active, r_off->value = known && !fw.active && !theirs();
	r_on->disabled = r_off->disabled = c_in->disabled = c_out->disabled = off;
	r_off->disabled |= theirs();   /* (it's off, and the other one isn't for us to turn off) */
	c_in->value = known ? in_pos[fw.in] : -1;
	c_out->value = known ? out_pos[fw.out] : -1;
	if (known && *fw.other)
		setf(both, sizeof both, fw.active ? _("%s is on too. With two firewalls at once, what one lets through the other can still block: it's best to keep only one.")
		                                  : _("This window sets up ufw, which is off. To use it instead, turn %s off first."), fw.other);
	ui_set_text(l_state, known ? both : problem);
	b_theirs->hidden = strcmp(fw.other, "firewalld") || !config_in_path("firewall-config");
	char *items[MAX_RULES] = {0};
	const char *icons[MAX_RULES];
	int sel = x_list->value;
	for (int i = 0; i < fw.nrules && known; i++) {
		const Rule *r = &fw.rules[i];
		char to[200], from[260];
		/* TRANSLATORS: Forwarded: the direction of a rule for what this computer passes on, as a router */
		if (asprintf(&items[i], "%s\t%s\t%s\t%s", place_name(r->to, to, sizeof to), action_name(r->action),
		             r->way == TO_OUT ? _("Outgoing") : r->way == TO_THROUGH ? _("Forwarded") : _("Incoming"),
		             place_name(r->from, from, sizeof from)) < 0)
			items[i] = NULL;
		icons[i] = !strcmp(r->action, "ALLOW") || !strcmp(r->action, "LIMIT") ? "network-transmit-receive" : "dialog-error";
	}
	int n = known ? fw.nrules : 0;
	ui_list_refill(x_list, (const char *const *)items, n);
	ui_set_item_icons(x_list, icons, n);
	for (int i = 0; i < n; i++)
		free(items[i]);
	x_list->value = sel >= 0 && sel < n ? sel : -1;
	x_add->disabled = off;
	x_app->disabled = off || !fw.napps;
	x_del->disabled = off || x_list->value < 0;
	a_log->disabled = a_reset->disabled = off;
	a_log->value = known ? fw.log : -1;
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

static void theirs_clicked(Widget *w)
{
	(void)w;
	sys_spawn((char *const[]){"firewall-config", NULL});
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
	ui_window_icon_named(win, "deskpad-firewall");
	win->on_close = closed;
	tabs = ui_add(win, UI_TABS, 8, 8, W - 16, H - 16 - 34, "");
	const char *const names[] = {_("General"), _("Exceptions"), _("Advanced")};
	ui_set_items(tabs, names, 3);
	Widget *cl = ui_add(win, UI_BUTTON, W - 8 - 75, H - 8 - 23, 75, 23, _("Close"));
	cl->on_change = close_clicked;
	int rfw = ui_text_w(_("Refresh"), 0) + 16;
	Widget *again = ui_add(win, UI_BUTTON, 8, H - 8 - 23, rfw < 90 ? 90 : rfw, 23, _("Refresh"));
	again->on_change = retry_clicked;
	b_theirs = ui_add(win, UI_BUTTON, 8 + again->w + 6, H - 8 - 23, ui_text_w(_("firewalld's Settings"), 0) + 16, 23, _("firewalld's Settings"));
	b_theirs->on_change = theirs_clicked, b_theirs->hidden = 1;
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
	x_list->sort_col = -1;   /* (in the firewall's own order, which counts: no heading sorts) */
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
