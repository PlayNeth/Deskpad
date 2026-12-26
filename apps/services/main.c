/* deskpad-services: Services, as Windows' is: systemd's services (the system's, or the user's own) with their
 * state and how each starts; Start, Stop and Restart; each one's Properties (General: its startup type;
 * Dependencies). Through systemd's own D-Bus interface: the system's changes are polkit's to allow (it asks for a
 * password), the user's need none. Automatic is enabled, Manual disabled, Disabled masked. */
#define _GNU_SOURCE
#include "bus.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"
#include "version.h"

#include <X11/keysym.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SD "org.freedesktop.systemd1"
#define SD_PATH "/org/freedesktop/systemd1"
#define SD_MGR "org.freedesktop.systemd1.Manager"
#define MENU_H 20
#define STATUS_H 20
#define PANE_W 190

typedef struct {
	char id[160];       /* sshd.service */
	char desc[200];     /* "OpenSSH Daemon" */
	char active[24], sub[24], file_state[24];
	char path[200];     /* (its object: "" when it isn't loaded) */
	char file[400];     /* (its unit file) */
} Svc;

static Svc *svcs;
static int nsvcs, csvcs;
static int *order;        /* (the list's rows: indexes into svcs, sorted) */
static int user_view;     /* (1: the user's own services) */
static int sort_col, sort_desc;
static UiWindow *win;
static Widget *menubar, *list, *status, *p_name, *p_start, *p_stop, *p_restart, *p_desc;
static char problem[300];

static sd_bus *bus(void)
{
	return user_view ? bus_session() : bus_system();
}

static Svc *find(const char *id)
{
	for (int i = 0; i < nsvcs; i++)
		if (!strcmp(svcs[i].id, id))
			return &svcs[i];
	return NULL;
}

static Svc *add(const char *id)
{
	Svc *s = find(id);
	if (s)
		return s;
	if (nsvcs == csvcs) {
		int c = csvcs ? csvcs * 2 : 256;
		Svc *n = realloc(svcs, (size_t)c * sizeof *n);
		if (!n)
			return NULL;
		svcs = n, csvcs = c;
	}
	s = &svcs[nsvcs++];
	memset(s, 0, sizeof *s);
	setf(s->id, sizeof s->id, "%s", id);
	return s;
}

static int is_service(const char *id)   /* (a service, not a template: foo@.service has no state of its own) */
{
	size_t l = strlen(id);
	return l > 8 && !strcmp(id + l - 8, ".service") && !strstr(id, "@.service");
}

/* Description= from a unit file, for the services systemd hasn't loaded (it only knows what it's loaded) */
static void file_desc(Svc *s)
{
	FILE *f = *s->file ? fopen(s->file, "r") : NULL;
	char line[512];
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, "Description=", 12)) {
			line[strcspn(line, "\n")] = 0;
			setf(s->desc, sizeof s->desc, "%s", line + 12);
			break;
		}
	if (f)
		fclose(f);
}

static void load(void)
{
	nsvcs = 0;
	*problem = 0;
	sd_bus *b = bus();
	sd_bus_message *r = NULL;
	sd_bus_error e = SD_BUS_ERROR_NULL;
	if (!b) {
		setf(problem, sizeof problem, "%s", _("systemd can't be reached."));
		return;
	}
	/* the unit files: every service there is, and how it starts */
	if (sd_bus_call_method(b, SD, SD_PATH, SD_MGR, "ListUnitFiles", &e, &r, "") >= 0 &&
	    sd_bus_message_enter_container(r, 'a', "(ss)") >= 0) {
		const char *path, *state;
		while (sd_bus_message_read(r, "(ss)", &path, &state) > 0) {
			const char *id = strrchr(path, '/');
			id = id ? id + 1 : path;
			if (!is_service(id))
				continue;
			Svc *s = add(id);
			if (s) {
				setf(s->file_state, sizeof s->file_state, "%s", state);
				setf(s->file, sizeof s->file, "%s", path);
			}
		}
	} else
		setf(problem, sizeof problem, _("systemd's services couldn't be read: %s"), e.message ? e.message : e.name);
	sd_bus_message_unref(r);
	sd_bus_error_free(&e);
	r = NULL;
	/* the loaded ones: their state now (and template instances, which have no file of their own) */
	if (sd_bus_call_method(b, SD, SD_PATH, SD_MGR, "ListUnits", &e, &r, "") >= 0 &&
	    sd_bus_message_enter_container(r, 'a', "(ssssssouso)") >= 0) {
		const char *id, *desc, *loadst, *active, *sub, *follow, *path, *jt, *jp;
		uint32_t job;
		while (sd_bus_message_read(r, "(ssssssouso)", &id, &desc, &loadst, &active, &sub, &follow, &path, &job, &jt,
		                           &jp) > 0) {
			if (!is_service(id) || !strcmp(loadst, "not-found"))
				continue;
			Svc *s = add(id);
			if (!s)
				continue;
			setf(s->desc, sizeof s->desc, "%s", desc);
			setf(s->active, sizeof s->active, "%s", active);
			setf(s->sub, sizeof s->sub, "%s", sub);
			setf(s->path, sizeof s->path, "%s", path);
		}
	}
	sd_bus_message_unref(r);
	sd_bus_error_free(&e);
	for (int i = 0; i < nsvcs; i++)
		if (!*svcs[i].desc)
			file_desc(&svcs[i]);
	bus_kick();
}

static const char *status_text(const Svc *s)
{
	if (!strcmp(s->active, "active"))
		return !strcmp(s->sub, "exited") ? _("Started") : _("Running");
	if (!strcmp(s->active, "reloading"))
		return _("Running");
	if (!strcmp(s->active, "failed"))
		return _("Failed");
	if (!strcmp(s->active, "activating"))
		return _("Starting");
	if (!strcmp(s->active, "deactivating"))
		return _("Stopping");
	return "";
}

/* 0 Automatic (enabled), 1 Manual (disabled), 2 Disabled (masked), 3 Static (started by others: it can't be
   enabled), 4 the rest (generated, transient: systemd's own) */
static int startup(const Svc *s)
{
	const char *f = s->file_state;
	if (!strncmp(f, "enabled", 7) || !strcmp(f, "alias"))
		return 0;
	if (!strcmp(f, "disabled") || !strncmp(f, "linked", 6))   /* (linked: its file's known, and nothing starts it) */
		return 1;
	if (!strncmp(f, "masked", 6))
		return 2;
	if (!strcmp(f, "static") || !strcmp(f, "indirect"))
		return 3;
	return 4;
}

static const char *startup_text(int k)
{
	static const char *const t[5] = {N_("Automatic"), N_("Manual"), N_("Disabled"), N_("Manual (Static)"), N_("Manual")};
	return _(t[k]);
}

static const char *name_of(const Svc *s)
{
	return *s->desc ? s->desc : s->id;
}

static char short_id[160];
static const char *bare(const Svc *s)   /* ("sshd": the id without .service) */
{
	setf(short_id, sizeof short_id, "%.*s", (int)strlen(s->id) - 8, s->id);
	return short_id;
}

static int cmp(const void *a, const void *b)
{
	const Svc *x = &svcs[*(const int *)a], *y = &svcs[*(const int *)b];
	int r = 0;
	switch (sort_col) {
	case 1: r = strcmp(x->id, y->id); break;
	case 2: r = strcmp(status_text(x), status_text(y)); break;
	case 3: r = startup(x) - startup(y); break;
	}
	if (!r)
		r = i18n_collate(name_of(x), name_of(y));
	return sort_desc ? -r : r;
}

static const Svc *chosen(void)
{
	return list && list->value >= 0 && list->value < nsvcs ? &svcs[order[list->value]] : NULL;
}

static void show_pane(void)
{
	const Svc *s = chosen();
	char t[900] = "";
	ui_set_text(p_name, s ? name_of(s) : "");
	if (s)
		setf(t, sizeof t, "%s\n\n%s\n%s", _("Description:"), s->id, s->file);
	ui_set_text(p_desc, t);
	int running = s && (!strcmp(s->active, "active") || !strcmp(s->active, "activating") || !strcmp(s->active, "reloading"));
	p_start->disabled = !s || running || startup(s) == 2;
	p_stop->disabled = !s || !running;
	p_restart->disabled = !s || startup(s) == 2;
	ui_redraw(win);
}

static void fill_list(const char *keep)   /* (the service to be chosen in it: "" for none) */
{
	int *no = realloc(order, (size_t)(nsvcs ? nsvcs : 1) * sizeof *no);
	if (!no)
		return;
	order = no;
	for (int i = 0; i < nsvcs; i++)
		order[i] = i;
	qsort(order, (size_t)nsvcs, sizeof *order, cmp);
	char **items = calloc((size_t)nsvcs + 1, sizeof *items);
	const char **icons = calloc((size_t)nsvcs + 1, sizeof *icons);
	int want = -1;
	for (int i = 0; items && icons && i < nsvcs; i++) {
		const Svc *s = &svcs[order[i]];
		if (asprintf(&items[i], "%s\t%s\t%s\t%s\t%s", name_of(s), bare(s), status_text(s), startup_text(startup(s)),
		             user_view ? _("Me") : _("System")) < 0)
			items[i] = NULL;
		icons[i] = "deskpad-services";
		if (*keep && !strcmp(keep, s->id))
			want = i;
	}
	if (items && icons) {
		int sc = list->scroll;
		ui_set_items(list, (const char *const *)items, nsvcs);
		ui_set_item_icons(list, icons, nsvcs);
		list->scroll = sc;
		list->value = want >= 0 ? want : list->value < nsvcs ? list->value : -1;
	}
	for (int i = 0; items && i < nsvcs; i++)
		free(items[i]);
	free(items), free(icons);
	show_pane();
}

static void refresh(void)
{
	char keep[160] = "";   /* (looked at first: the rows are of the services as they were read) */
	if (chosen())
		setf(keep, sizeof keep, "%s", chosen()->id);
	load();
	fill_list(keep);
}

static void (*after_refresh)(void);   /* (the Properties shown, brought up to date) */

static void later(void *arg)
{
	(void)arg;
	refresh();
	if (after_refresh)
		after_refresh();
}

/* ---------- doing things ---------- */

static sd_bus_message *call(const char *method)
{
	sd_bus *b = bus();
	sd_bus_message *m = NULL;
	if (!b || sd_bus_message_new_method_call(b, &m, SD, SD_PATH, SD_MGR, method) < 0)
		return NULL;
	sd_bus_message_set_allow_interactive_authorization(m, 1);
	return m;
}

static void done(const char *error, void *arg)
{
	char *what = arg;
	if (error && !strstr(error, "Interactive authentication") && !strstr(error, "cancel")) {
		char t[600];
		setf(t, sizeof t, _("%s couldn't be changed:\n\n%s"), what, error);
		ui_message(_("Services"), t);
	}
	free(what);
	ui_timer_cancel(later, NULL);
	ui_timer(400, later, NULL);   /* (its state once the job's under way, then once it's likely done) */
	ui_timer(2500, later, NULL);
}

static void unit_job(const Svc *s, const char *method)   /* StartUnit, StopUnit, RestartUnit */
{
	sd_bus_message *m = call(method);
	if (m && sd_bus_message_append(m, "ss", s->id, "replace") < 0)
		m = sd_bus_message_unref(m);
	char *what = strdup(name_of(s));
	if (bus_send_async_for(m, 120, done, what) < 0)
		free(what);
}

static void after_files(const char *error, void *arg);

/* the startup type: enabled, disabled, masked (the files changed, then systemd told to read them again) */
static void set_startup(const Svc *s, int k)
{
	const char *method = k == 0 ? "EnableUnitFiles" : k == 1 ? "DisableUnitFiles" : "MaskUnitFiles";
	int was_masked = startup(s) == 2;
	if (was_masked && k != 2) {   /* (unmasked first: then enabled, or left disabled) */
		sd_bus_message *m = call("UnmaskUnitFiles");
		if (m && (sd_bus_message_append_strv(m, (char *[]){(char *)s->id, NULL}) < 0 ||
		          sd_bus_message_append(m, "b", 0) < 0))
			m = sd_bus_message_unref(m);
		char *arg = NULL;
		if (k == 0 && asprintf(&arg, "%s", s->id) < 0)
			arg = NULL;
		if (bus_send_async_for(m, 120, after_files, arg) < 0)
			free(arg);
		return;
	}
	sd_bus_message *m = call(method);
	int r = m ? sd_bus_message_append_strv(m, (char *[]){(char *)s->id, NULL}) : -1;
	if (r >= 0)
		r = k == 1 ? sd_bus_message_append(m, "b", 0) : sd_bus_message_append(m, "bb", 0, 1);
	if (r < 0)
		m = sd_bus_message_unref(m);
	bus_send_async_for(m, 120, after_files, NULL);
}

static void after_files(const char *error, void *arg)
{
	char *enable_next = arg;   /* (unmasked: now enabled) */
	if (error) {
		free(enable_next);
		done(error, strdup(_("The startup type")));
		return;
	}
	if (enable_next) {
		Svc *s = find(enable_next);
		free(enable_next);
		if (s) {
			setf(s->file_state, sizeof s->file_state, "disabled");
			set_startup(s, 0);
			return;
		}
	}
	sd_bus_message *m = call("Reload");
	char *what = strdup(_("The startup type"));
	if (bus_send_async_for(m, 120, done, what) < 0)
		free(what);
}

/* ---------- Properties ---------- */

typedef struct { char id[160]; Widget *type_c, *state_l, *btn[3]; int type_was, user; UiSheet *sh; } Props;
#define MAX_PROPS 16
static Props *props_open[MAX_PROPS];   /* (the Properties shown: their state kept up to date) */

static void props_update(Props *p)
{
	const Svc *s = p->user == user_view ? find(p->id) : NULL;
	if (!s)
		return;
	const char *stt = status_text(s);
	ui_set_text(p->state_l, *stt ? stt : _("Stopped"));
	int running = !strcmp(s->active, "active") || !strcmp(s->active, "activating");
	for (int i = 0; i < 3; i++)
		p->btn[i]->disabled = startup(s) == 2 || (i == 0 && running) || (i == 1 && !running);
	ui_redraw(p->sh->win);
}

static void props_update_all(void)
{
	for (int i = 0; i < MAX_PROPS; i++)
		if (props_open[i])
			props_update(props_open[i]);
}

/* what's chosen (the combo's items: Automatic, Manual, Disabled; a static service's: Manual, Disabled, and they stay those
   once it's disabled) */
static int type_chosen(const Props *p)
{
	return p->type_c->nitems == 2 ? p->type_c->value + 1 : p->type_c->value;
}

static void props_apply(UiWindow *uw)
{
	Props *p = uw->data;
	Svc *s = p && p->user == user_view ? find(p->id) : NULL;
	if (!s)
		return;
	int want = type_chosen(p);
	if (want != p->type_was) {
		set_startup(s, want);
		p->type_was = want;
	}
}

static void props_changed(Widget *w)
{
	Props *p = w->win->data;
	if (p)
		ui_sheet_changed(p->sh);
}

static void props_job(Widget *w)
{
	Props *p = w->win->data;
	Svc *s = p && p->user == user_view ? find(p->id) : NULL;
	if (s)
		unit_job(s, w->value == 0 ? "StartUnit" : w->value == 1 ? "StopUnit" : "RestartUnit");
}

static void props_gone(UiWindow *uw)
{
	for (int i = 0; i < MAX_PROPS; i++)
		if (props_open[i] == uw->data)
			props_open[i] = NULL;
	free(uw->data);
	uw->data = NULL;
}

static char **strv_prop(const Svc *s, const char *prop)
{
	char **v = NULL;
	if (*s->path && bus())
		sd_bus_get_property_strv(bus(), SD, s->path, "org.freedesktop.systemd1.Unit", prop, NULL, &v);
	return v;
}

/* what ExecStart= runs: the first command's line */
static void exec_line(const Svc *s, char *out, size_t n)
{
	*out = 0;
	sd_bus_message *r = NULL;
	if (!*s->path || !bus() || sd_bus_get_property(bus(), SD, s->path, "org.freedesktop.systemd1.Service", "ExecStart",
	                                               NULL, &r, "a(sasbttttuii)") < 0)
		return;
	const char *path;
	if (sd_bus_message_enter_container(r, 'a', "(sasbttttuii)") > 0 &&
	    sd_bus_message_enter_container(r, 'r', "sasbttttuii") > 0 && sd_bus_message_read(r, "s", &path) > 0 &&
	    sd_bus_message_enter_container(r, 'a', "s") > 0) {
		const char *a;
		size_t k = 0;
		int first = 1;
		while (sd_bus_message_read(r, "s", &a) > 0)   /* (argv[0] is the path again: the path shown instead) */
			if (k + 2 < n) {
				k += (size_t)snprintf(out + k, n - k, "%s%s", k ? " " : "", first ? path : a);
				first = 0;
			}
		if (k >= n)
			out[n - 1] = 0;
	}
	sd_bus_message_unref(r);
}

static void join_lines(char **v, const char **out, int *n, int max)
{
	for (int i = 0; v && v[i] && *n < max; i++)
		if (is_service(v[i]) || strstr(v[i], ".target") || strstr(v[i], ".socket") || strstr(v[i], ".mount"))
			out[(*n)++] = v[i];
}

static void strv_free_all(char **v)
{
	for (int i = 0; v && v[i]; i++)
		free(v[i]);
	free(v);
}

static void properties(const Svc *s)
{
	Props *p = calloc(1, sizeof *p);
	if (!p)
		return;
	setf(p->id, sizeof p->id, "%s", s->id);
	p->user = user_view;
	char title[300];
	setf(title, sizeof title, _("%s Properties"), name_of(s));
	const char *const tabs[] = {_("General"), _("Dependencies")};
	UiSheet *sh = ui_sheet(title, tabs, 2, 420, 440, props_apply);
	if (!sh) {
		free(p);
		return;
	}
	p->sh = sh;
	UiWindow *uw = sh->win;
	uw->data = p;
	uw->on_destroy = props_gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(sh, &px, &py, &pw, &ph);
	Widget *t = sh->tabs;
	const char *k[] = {_("Service name:"), _("Display name:"), _("Path to executable:")};
	char exe[1024];
	exec_line(s, exe, sizeof exe);
	const char *v[] = {bare(s), name_of(s), *exe ? exe : s->file};
	int y = py;
	for (int i = 0; i < 3; i++) {
		ui_on_page(ui_add(uw, UI_LABEL, px, y + (i == 2 ? 0 : 4), i == 2 ? pw : 110, 16, k[i]), t, 0);
		Widget *e = ui_add(uw, UI_EDIT, i == 2 ? px : px + 114, i == 2 ? y + 18 : y, i == 2 ? pw : pw - 114, 21, v[i]);
		e->disabled = 1;
		ui_on_page(e, t, 0);
		y += i == 1 ? 30 : 30;
	}
	y += 24;
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 4, 110, 16, _("Startup type:")), t, 0);
	p->type_c = ui_add(uw, UI_COMBO, px + 114, y, pw - 114, 21, "");
	int st = startup(s);
	if (st == 3 || st == 4) {   /* (static: it can't be made Automatic) */
		const char *items[] = {_("Manual"), _("Disabled")};
		ui_set_items(p->type_c, items, 2);
		p->type_c->value = 0;
		p->type_was = 1;
	} else {
		const char *items[] = {_("Automatic"), _("Manual"), _("Disabled")};
		ui_set_items(p->type_c, items, 3);
		p->type_c->value = st;
		p->type_was = st;
	}
	p->type_c->on_change = props_changed;
	ui_on_page(p->type_c, t, 0);
	y += 40;
	y += 10;
	ui_on_page(ui_add(uw, UI_LABEL, px, y, 110, 16, _("Service status:")), t, 0);
	const char *stt = status_text(s);
	p->state_l = ui_add(uw, UI_LABEL, px + 114, y, pw - 114, 16, *stt ? stt : _("Stopped"));
	ui_on_page(p->state_l, t, 0);
	y += 28;
	const char *bl[] = {_("Start"), _("Stop"), _("Restart")};
	int running = !strcmp(s->active, "active") || !strcmp(s->active, "activating");
	for (int i = 0; i < 3; i++) {
		Widget *b = ui_add(uw, UI_BUTTON, px + i * 92, y, 86, 23, bl[i]);
		b->value = i;
		b->on_change = props_job;
		b->disabled = st == 2 || (i == 0 && running) || (i == 1 && !running);
		ui_on_page(b, t, 0);
		p->btn[i] = b;
	}
	y += 36;
	ui_on_page(ui_add(uw, UI_LABEL, px, y, pw, 48,
	                  _("The startup type and the buttons ask for an administrator's password for the system's "
	                    "services.")), t, 0);
	/* Dependencies */
	char **req = strv_prop(s, "Requires"), **wants = strv_prop(s, "Wants"), **by = strv_prop(s, "RequiredBy"),
	     **wby = strv_prop(s, "WantedBy");
	const char *a[128], *b[128];
	int na = 0, nb = 0;
	join_lines(req, a, &na, 128);
	join_lines(wants, a, &na, 128);
	join_lines(by, b, &nb, 128);
	join_lines(wby, b, &nb, 128);
	int lh = (ph - 60) / 2;
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("This service depends on these:")), t, 1);
	Widget *la = ui_add(uw, UI_LIST, px, py + 18, pw, lh, "");
	la->view = UI_VIEW_PLAIN;
	ui_set_items(la, a, na);
	la->value = -1;
	ui_on_page(la, t, 1);
	ui_on_page(ui_add(uw, UI_LABEL, px, py + 30 + lh, pw, 16, _("These depend on this service:")), t, 1);
	Widget *lb = ui_add(uw, UI_LIST, px, py + 48 + lh, pw, lh, "");
	lb->view = UI_VIEW_PLAIN;
	ui_set_items(lb, b, nb);
	lb->value = -1;
	ui_on_page(lb, t, 1);
	if (!*s->path)
		ui_on_page(ui_add(uw, UI_LABEL, px, py + ph - 20, pw, 16, _("(It isn't loaded: systemd hasn't read it yet.)")), t, 1);
	strv_free_all(req), strv_free_all(wants), strv_free_all(by), strv_free_all(wby);
	for (int i = 0; i < MAX_PROPS; i++)
		if (!props_open[i]) {
			props_open[i] = p;
			break;
		}
	after_refresh = props_update_all;
	ui_show(uw);
}

/* ---------- the window ---------- */

enum { M_START = 1, M_STOP, M_RESTART, M_REFRESH, M_PROPS, M_EXIT, M_SYSTEM, M_USER, M_ABOUT };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	const Svc *s = chosen();
	switch (id) {
	case M_START: if (s) unit_job(s, "StartUnit"); break;
	case M_STOP: if (s) unit_job(s, "StopUnit"); break;
	case M_RESTART: if (s) unit_job(s, "RestartUnit"); break;
	case M_REFRESH: refresh(); break;
	case M_PROPS: if (s) properties(s); break;
	case M_EXIT: ui_quit(); break;
	case M_SYSTEM:
	case M_USER:
		if (user_view != (id == M_USER)) {
			user_view = id == M_USER;
			list->value = -1, list->scroll = 0;
			refresh();
		}
		break;
	case M_ABOUT: {
		char t[300];
		setf(t, sizeof t, _("Services\nDeskpad %s\n\nStarts, stops and sets up systemd's services."), DESKPAD_VERSION);
		ui_message(_("About Services"), t);
		break;
	}
	}
}

static int action_menu(UiMenuItem *m)
{
	const Svc *s = chosen();
	int k = 0;
	m[k++] = (UiMenuItem){.label = _("Start"), .id = M_START, .disabled = p_start->disabled};
	m[k++] = (UiMenuItem){.label = _("Stop"), .id = M_STOP, .disabled = p_stop->disabled};
	m[k++] = (UiMenuItem){.label = _("Restart"), .id = M_RESTART, .disabled = p_restart->disabled};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("Refresh\tF5"), .id = M_REFRESH};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("Properties"), .id = M_PROPS, .disabled = !s, .bold = 1};
	return k;
}

static void menubar_clicked(Widget *w)
{
	UiMenuItem m[8];
	if (w->value == 0) {
		m[0] = (UiMenuItem){.label = _("Exit"), .id = M_EXIT};
		ui_menubar_open(w, m, 1, menu_chosen);
	} else if (w->value == 1)
		ui_menubar_open(w, m, action_menu(m), menu_chosen);
	else if (w->value == 2) {
		m[0] = (UiMenuItem){.label = _("System services"), .id = M_SYSTEM, .radio = 1, .checked = !user_view};
		m[1] = (UiMenuItem){.label = _("My services"), .id = M_USER, .radio = 1, .checked = user_view};
		ui_menubar_open(w, m, 2, menu_chosen);
	} else {
		m[0] = (UiMenuItem){.label = _("About Services"), .id = M_ABOUT};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
}

static void context(Widget *w, int item, int x, int y)
{
	if (item < 0)
		return;
	UiMenuItem m[8];
	ui_menu(w->win, m, action_menu(m), x, y, menu_chosen);
}

static void selected(Widget *w)
{
	(void)w;
	show_pane();
}

static void activated(Widget *w)
{
	(void)w;
	if (chosen())
		properties(chosen());
}

static void pane_clicked(Widget *w)
{
	menu_chosen(win, w == p_start ? M_START : w == p_stop ? M_STOP : M_RESTART);
}

static void header(Widget *w, int col)
{
	(void)w;
	if (col == sort_col)
		sort_desc = !sort_desc;
	else
		sort_col = col, sort_desc = 0;
	list->sort_col = sort_col, list->sort_desc = sort_desc;
	const Svc *s = chosen();
	fill_list(s ? s->id : "");
}

static void draw_status(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 3, BEVEL_THIN_IN);
	char t[400];
	int running = 0;
	for (int i = 0; i < nsvcs; i++)
		running += !strcmp(svcs[i].active, "active") && strcmp(svcs[i].sub, "exited");
	if (*problem)
		setf(t, sizeof t, "%s", problem);
	else
		setf(t, sizeof t, P_("%d service, %d running", "%d services, %d running", nsvcs), nsvcs, running);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, w->x + 8, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), w->w - 16, C_TEXT, t);
}

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	int top = MENU_H + 2, bottom = H - STATUS_H;
	p_name->x = 10, p_name->y = top + 10, p_name->w = PANE_W - 20, p_name->h = 34;
	Widget *b[3] = {p_start, p_stop, p_restart};
	int bw = 100;   /* (as wide as the longest word needs, within the pane) */
	for (int i = 0; i < 3; i++)
		bw = ui_text_w(b[i]->text, 0) + 16 > bw ? ui_text_w(b[i]->text, 0) + 16 : bw;
	bw = bw < PANE_W - 20 ? bw : PANE_W - 20;
	for (int i = 0; i < 3; i++)
		b[i]->x = 10, b[i]->y = top + 52 + i * 28, b[i]->w = bw, b[i]->h = 23;
	p_desc->x = 10, p_desc->y = top + 52 + 3 * 28 + 10, p_desc->w = PANE_W - 20, p_desc->h = bottom - p_desc->y - 6;
	list->x = PANE_W, list->y = top, list->w = W - PANE_W, list->h = bottom - top;
	status->x = 0, status->y = bottom, status->w = W, status->h = STATUS_H;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym == XK_F5) {
		refresh();
		return 1;
	}
	return sym == XK_Escape;   /* (a window, not a dialog: Escape doesn't close it) */
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-services");
	if (ui_init()) {
		fprintf(stderr, "deskpad-services: can't open the display\n");
		return 1;
	}
	user_view = argc > 1 && !strcmp(argv[1], "--user");
	win = ui_window(_("Services"), 900, 540, 0);
	if (!win)
		return 1;
	ui_main_window(win);
	ui_window_icon_named(win, "deskpad-services");
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Action"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	p_name = ui_add(win, UI_LABEL, 0, 0, 10, 10, "");
	p_name->value = 1;   /* (bold) */
	p_start = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("Start"));
	p_stop = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("Stop"));
	p_restart = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("Restart"));
	p_start->on_change = p_stop->on_change = p_restart->on_change = pane_clicked;
	p_desc = ui_add(win, UI_LABEL, 0, 0, 10, 10, "");
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	const char *const cols[] = {_("Name"), _("Service"), _("Status"), _("Startup Type"), _("Log On As")};
	const int widths[] = {220, 130, 90, 140, 110}, right[] = {0, 0, 0, 0, 0};
	ui_list_columns(list, cols, widths, right, 5);
	list->on_change = selected;
	list->on_activate = activated;
	list->on_context = context;
	list->on_header = header;
	list->value = -1;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	layout(win);
	refresh();
	win->focus = list;
	ui_show(win);
	ui_run();
	return 0;
}
