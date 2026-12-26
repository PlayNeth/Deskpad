/* Scheduled Tasks (deskpad-control tasks): Windows 2000-style Scheduled Tasks manager backed by systemd --user
 * timers in ~/.config/systemd/user/. Supports creating, running, enabling/disabling and deleting tasks. */
#include "cpl.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_TASKS 128

typedef struct {
	char unit[128];       /* without .timer */
	char title[128];
	char schedule[128];
	char next_run[64];
	char command[256];
	int enabled;
	int ours;             /* starts with deskpad-task- */
} SchedTask;

static UiWindow *win, *new_win;
static Widget *tlist, *status_lbl;
static Widget *b_new, *b_run, *b_toggle, *b_del, *b_refresh;
static Widget *n_name, *n_cmd, *n_browse, *n_freq, *n_day, *n_time, *n_persist, *n_ok, *n_cancel;

static SchedTask tasks[MAX_TASKS];
static int ntasks;
static int has_systemctl;

static void user_unit_dir(char *out, size_t n)
{
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0])
		snprintf(out, n, "%s/systemd/user", xdg);
	else
		snprintf(out, n, "%s/.config/systemd/user", home ? home : "");
}

static void trim_nl(char *s)
{
	size_t l = strlen(s);
	while (l > 0 && (s[l - 1] == '\n' || s[l - 1] == '\r' || s[l - 1] == ' '))
		s[--l] = '\0';
}

/* what's typed, as a unit's value: a % begins one of systemd's own words there, and is written twice */
static void unit_escape(const char *in, char *out, size_t n)
{
	size_t o = 0;
	for (; *in && o + 2 < n; in++) {
		if (*in == '%')
			out[o++] = '%';
		out[o++] = *in;
	}
	out[o] = '\0';
}

/* (one of a unit's, as it was typed: its %% a % again) */
static void read_unit_key(const char *path, const char *key, char *out, size_t n)
{
	out[0] = '\0';
	FILE *f = fopen(path, "r");
	if (!f) return;
	size_t kl = strlen(key);
	char line[512];
	while (fgets(line, sizeof line, f)) {
		if (!strncmp(line, key, kl) && line[kl] == '=') {
			char *o = line + kl + 1;
			for (const char *p = o; *p; p++) {
				*o++ = *p;
				p += p[0] == '%' && p[1] == '%';
			}
			*o = '\0';
			snprintf(out, n, "%s", line + kl + 1);
			trim_nl(out);
			break;
		}
	}
	fclose(f);
}

static void set_status(const char *msg)
{
	if (status_lbl) {
		ui_set_text(status_lbl, msg);
		ui_damage(status_lbl);
	}
}

static void update_buttons(void)
{
	int sel = tlist ? tlist->value : -1;
	int valid = sel >= 0 && sel < ntasks;
	if (b_new) b_new->disabled = !has_systemctl;
	if (b_run) b_run->disabled = !valid || !has_systemctl;
	if (b_toggle) {
		b_toggle->disabled = !valid || !has_systemctl;
		ui_set_text(b_toggle, valid && tasks[sel].enabled ? _("Disable") : _("Enable"));
	}
	if (b_del) b_del->disabled = !valid || !tasks[sel].ours;
	if (win) ui_redraw(win);
}

static int by_title(const void *a, const void *b)
{
	return i18n_collate(((const SchedTask *)a)->title, ((const SchedTask *)b)->title);
}

static void refresh_tasks(void)
{
	ntasks = 0;
	has_systemctl = (access("/usr/bin/systemctl", X_OK) == 0 || access("/bin/systemctl", X_OK) == 0);
	char dir[PATH_MAX];
	user_unit_dir(dir, sizeof dir);

	DIR *d = opendir(dir);
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) && ntasks < MAX_TASKS) {
			size_t len = strlen(de->d_name);
			if (len <= 6 || strcmp(de->d_name + len - 6, ".timer") != 0)
				continue;
			SchedTask *t = &tasks[ntasks++];
			memset(t, 0, sizeof *t);
			size_t base = len - 6;
			if (base >= sizeof t->unit) base = sizeof t->unit - 1;
			memcpy(t->unit, de->d_name, base);
			t->unit[base] = '\0';
			t->ours = (strncmp(t->unit, "deskpad-task-", 13) == 0);

			char tpath[PATH_MAX + 160], spath[PATH_MAX + 160];
			snprintf(tpath, sizeof tpath, "%s/%s.timer", dir, t->unit);
			snprintf(spath, sizeof spath, "%s/%s.service", dir, t->unit);
			read_unit_key(tpath, "Description", t->title, sizeof t->title);
			if (!t->title[0])
				snprintf(t->title, sizeof t->title, "%s", t->ours ? t->unit + 13 : t->unit);
			read_unit_key(tpath, "OnCalendar", t->schedule, sizeof t->schedule);
			if (!t->schedule[0]) {
				char boot[64];
				read_unit_key(tpath, "OnStartupSec", boot, sizeof boot);
				if (boot[0])
					snprintf(t->schedule, sizeof t->schedule, "%s", _("At login"));
				else {
					read_unit_key(tpath, "OnUnitActiveSec", boot, sizeof boot);
					snprintf(t->schedule, sizeof t->schedule, "%s", boot[0] ? boot : "-");
				}
			}
			read_unit_key(spath, "ExecStart", t->command, sizeof t->command);

			if (has_systemctl) {
				char tunit[160], out[256];
				snprintf(tunit, sizeof tunit, "%s.timer", t->unit);
				char *av1[] = {"timeout", "3", "systemctl", "--user", "is-enabled", "--", tunit, NULL};
				sys_capture_argv(av1, out, sizeof out);
				trim_nl(out);
				t->enabled = (strcmp(out, "enabled") == 0 || strcmp(out, "static") == 0);

				char *av2[] = {"timeout", "3", "systemctl", "--user", "show",
				               "-p", "NextElapseUSecRealtime", "--value", "--", tunit, NULL};
				sys_capture_argv(av2, out, sizeof out);
				trim_nl(out);
				if (out[0] && strcmp(out, "n/a") != 0)
					snprintf(t->next_run, sizeof t->next_run, "%.63s", out);
				else
					snprintf(t->next_run, sizeof t->next_run, "%s", "-");
			} else {
				snprintf(t->next_run, sizeof t->next_run, "%s", "-");
			}
		}
		closedir(d);
	}

	if (ntasks > 1)
		qsort(tasks, (size_t)ntasks, sizeof *tasks, by_title);

	char rows[MAX_TASKS][512];
	const char *items[MAX_TASKS] = {0};
	int prev = tlist ? tlist->value : -1;
	for (int i = 0; i < ntasks; i++) {
		snprintf(rows[i], sizeof rows[0], "%s\t%s\t%s\t%s\t%s",
		         tasks[i].title,
		         tasks[i].schedule,
		         tasks[i].enabled ? _("Enabled") : _("Disabled"),
		         tasks[i].next_run,
		         tasks[i].command);
		items[i] = rows[i];
	}
	if (tlist) {
		ui_set_items(tlist, items, ntasks);
		tlist->value = (prev >= 0 && prev < ntasks) ? prev : (ntasks > 0 ? 0 : -1);
	}

	char st[160];
	if (!has_systemctl)
		snprintf(st, sizeof st, "%s", _("systemd user timers are not available on this system."));
	else if (ntasks == 0)
		snprintf(st, sizeof st, "%s", _("No scheduled tasks. Click New Task to create one."));
	else
		snprintf(st, sizeof st, P_("%d scheduled task", "%d scheduled tasks", ntasks), ntasks);
	set_status(st);
	update_buttons();
}

static void on_cmd_done(int code, const char *out, void *arg)
{
	const char *err_title = arg ? (const char *)arg : "";
	if (code != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, "%s\n\n%s",
		         err_title[0] ? err_title : _("The systemd command failed."),
		         out && out[0] ? out : "");
		ui_message(_("Scheduled Tasks"), msg);
	}
	if (win)
		refresh_tasks();
}

static void on_sel(Widget *wd)
{
	(void)wd;
	update_buttons();
}

static void on_run_now(Widget *wd)
{
	(void)wd;
	int sel = tlist->value;
	if (sel < 0 || sel >= ntasks) return;
	char svc[160];
	snprintf(svc, sizeof svc, "%s.service", tasks[sel].unit);
	char *argv[] = {"systemctl", "--user", "start", svc, NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not run the task."));
}

static void on_toggle(Widget *wd)
{
	(void)wd;
	int sel = tlist->value;
	if (sel < 0 || sel >= ntasks) return;
	char timer[160];
	snprintf(timer, sizeof timer, "%s.timer", tasks[sel].unit);
	char *action = tasks[sel].enabled ? "disable" : "enable";
	char *argv[] = {"systemctl", "--user", action, "--now", timer, NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not update task state."));
}

static void do_delete(int yes, void *arg)
{
	char *unit = arg;
	if (!yes || !unit || strncmp(unit, "deskpad-task-", 13) != 0) {
		free(unit);
		return;
	}

	char timer[160], out[128];
	snprintf(timer, sizeof timer, "%.140s.timer", unit);
	char *av_dis[] = {"timeout", "3", "systemctl", "--user", "disable", "--now", "--", timer, NULL};
	sys_capture_argv(av_dis, out, sizeof out);

	char dir[PATH_MAX], p[PATH_MAX + 256];
	user_unit_dir(dir, sizeof dir);
	snprintf(p, sizeof p, "%s/%s.timer", dir, unit);
	unlink(p);
	snprintf(p, sizeof p, "%s/%s.service", dir, unit);
	unlink(p);
	free(unit);

	char *argv[] = {"systemctl", "--user", "daemon-reload", NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not reload systemd user units."));
}

static void on_delete(Widget *wd)
{
	(void)wd;
	int sel = tlist->value;
	if (sel < 0 || sel >= ntasks || !tasks[sel].ours) return;
	char *unit = strdup(tasks[sel].unit);
	if (!unit) return;
	char msg[256];
	snprintf(msg, sizeof msg, _("Delete scheduled task \"%s\"?"), tasks[sel].title);
	ui_confirm(_("Delete Task"), msg, "dialog-warning", _("Delete"), _("Cancel"), do_delete, unit);
}

static void on_refresh(Widget *wd)
{
	(void)wd;
	refresh_tasks();
}

static void on_freq_change(Widget *wd)
{
	int v = wd->value;
	/* 0=Daily, 1=Weekly, 2=Hourly, 3=Every 15 min, 4=At login, 5=Custom */
	n_day->disabled = (v != 1);
	n_time->disabled = (v == 2 || v == 3 || v == 4);
	if (v == 0 || v == 1) {
		if (!n_time->text[0] || strchr(n_time->text, '*') || strchr(n_time->text, '-'))
			ui_set_text(n_time, "09:00");
	} else if (v == 5) {
		if (!n_time->text[0] || strlen(n_time->text) <= 5)
			ui_set_text(n_time, "*-*-* 09:00:00");
	}
	ui_redraw(new_win);
}

static void on_browse_done(const char *path)
{
	if (!path || !path[0] || !n_cmd)
		return;
	char cmd[sizeof n_cmd->text] = "\"";
	size_t o = 1;
	for (const char *p = path; *p && o + 4 < sizeof cmd; p++) {
		if (*p == '"' || *p == '\\')
			cmd[o++] = '\\';
		cmd[o++] = *p;
	}
	memcpy(cmd + o, "\"", 2);
	ui_set_text(n_cmd, strpbrk(path, " \t'\"\\") ? cmd : path);   /* (in quotes where systemd would split it) */
}

static void on_browse_cmd(Widget *wd)
{
	(void)wd;
	file_browse(new_win, "/usr/bin", NULL, NULL, on_browse_done);
}

static void on_new_ok(Widget *wd)
{
	(void)wd;
	const char *title = n_name->text;
	const char *exec_cmd = n_cmd->text;
	if (!title[0] || !exec_cmd[0]) {
		ui_message(_("New Scheduled Task"), _("Enter both a task name and a command to run."));
		return;
	}

	char slug[64];
	size_t j = 0;
	for (const char *p = title; *p && j < sizeof slug - 1; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c))
			slug[j++] = (char)tolower(c);
		else if ((c == ' ' || c == '-' || c == '_') && j > 0 && slug[j - 1] != '-')
			slug[j++] = '-';
	}
	while (j > 0 && slug[j - 1] == '-') j--;
	slug[j] = '\0';
	if (!slug[0]) snprintf(slug, sizeof slug, "task-%ld", (long)getpid());

	char dir[PATH_MAX], spath[PATH_MAX + 128], tpath[PATH_MAX + 128], unit[96];
	user_unit_dir(dir, sizeof dir);
	for (int i = 1; ; i++) {   /* (another task's name comes out the same: numbered, that one stays) */
		int k = snprintf(unit, sizeof unit, "deskpad-task-%s", slug);
		if (i > 1)
			snprintf(unit + k, sizeof unit - (size_t)k, "-%d", i);
		snprintf(spath, sizeof spath, "%s/%s.service", dir, unit);
		snprintf(tpath, sizeof tpath, "%s/%s.timer", dir, unit);
		if (access(spath, F_OK) != 0 && access(tpath, F_OK) != 0)
			break;
	}

	char trig[256];
	int freq = n_freq->value;
	static const char *const days[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
	const char *tm = n_time->text[0] ? n_time->text : "09:00";
	if (freq == 0) {
		snprintf(trig, sizeof trig, "OnCalendar=*-*-* %.128s", tm);
	} else if (freq == 1) {
		int d = n_day->value;
		if (d < 0 || d > 6) d = 0;
		snprintf(trig, sizeof trig, "OnCalendar=%s *-*-* %.128s", days[d], tm);
	} else if (freq == 2) {
		snprintf(trig, sizeof trig, "OnCalendar=hourly");
	} else if (freq == 3) {
		snprintf(trig, sizeof trig, "OnCalendar=*:0/15");
	} else if (freq == 4) {
		snprintf(trig, sizeof trig, "OnStartupSec=1min");
	} else {
		snprintf(trig, sizeof trig, "OnCalendar=%.200s", tm);
	}

	char svc_txt[2400], tmr_txt[1600], etitle[1024], ecmd[1024];
	unit_escape(title, etitle, sizeof etitle);
	unit_escape(exec_cmd, ecmd, sizeof ecmd);
	snprintf(svc_txt, sizeof svc_txt,
	         "[Unit]\nDescription=%s\n\n[Service]\nType=oneshot\nExecStart=%s\n",
	         etitle, ecmd);
	snprintf(tmr_txt, sizeof tmr_txt,
	         "[Unit]\nDescription=%s\n\n[Timer]\n%s\nPersistent=%s\n\n[Install]\nWantedBy=timers.target\n",
	         etitle, trig, n_persist->value ? "true" : "false");

	if (sys_write_file(spath, svc_txt) < 0) {
		ui_message(_("New Scheduled Task"), _("Could not save the timer unit files."));
		return;
	}
	if (sys_write_file(tpath, tmr_txt) < 0) {
		unlink(spath);
		ui_message(_("New Scheduled Task"), _("Could not save the timer unit files."));
		return;
	}

	ui_close(new_win);
	char *argv[] = {"sh", "-c", "systemctl --user daemon-reload && systemctl --user enable --now -- \"$1.timer\"",
	                "sh", unit, NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("The task was saved, but could not be enabled."));
}

static void on_new_cancel(Widget *wd)
{
	(void)wd;
	if (new_win) ui_close(new_win);
}

static void on_new_gone(UiWindow *uw)
{
	file_browse_close(uw);
	new_win = NULL;
}

static void on_new_open(Widget *wd)
{
	(void)wd;
	if (new_win) {
		XRaiseWindow(ui_display(), new_win->xwin);
		return;
	}
	new_win = ui_window(_("New Scheduled Task"), 450, 270, 1);
	if (!new_win) return;
	new_win->on_destroy = on_new_gone;
	ui_window_icon_named(new_win, "appointment-soon");

	int lx = 12, ex = 136, ew = 300, y = 12;
	ui_add(new_win, UI_LABEL, lx, y + 3, 120, 18, _("Task name:"));
	n_name = ui_add(new_win, UI_EDIT, ex, y, ew, 22, "");
	n_name->hint = _("e.g. Daily Backup");
	y += 30;

	ui_add(new_win, UI_LABEL, lx, y + 3, 120, 18, _("Command:"));
	n_cmd = ui_add(new_win, UI_EDIT, ex, y, ew - 84, 22, "");
	n_cmd->hint = "/usr/bin/backup.sh";
	n_browse = ui_add(new_win, UI_BUTTON, ex + ew - 78, y, 78, 22, _("Browse..."));
	n_browse->on_change = on_browse_cmd;
	y += 30;

	ui_add(new_win, UI_LABEL, lx, y + 3, 120, 18, _("Schedule:"));
	n_freq = ui_add(new_win, UI_COMBO, ex, y, ew, 22, "");
	const char *freqs[] = {
		_("Daily"), _("Weekly"), _("Hourly"), _("Every 15 minutes"),
		_("At login"), _("Custom (OnCalendar)")
	};
	ui_set_items(n_freq, freqs, 6);
	n_freq->value = 0;
	n_freq->on_change = on_freq_change;
	y += 30;

	ui_add(new_win, UI_LABEL, lx, y + 3, 120, 18, _("Day of week:"));
	n_day = ui_add(new_win, UI_COMBO, ex, y, 130, 22, "");
	const char *days[] = {
		_("Monday"), _("Tuesday"), _("Wednesday"), _("Thursday"),
		_("Friday"), _("Saturday"), _("Sunday")
	};
	ui_set_items(n_day, days, 7);
	n_day->value = 0;
	y += 30;

	ui_add(new_win, UI_LABEL, lx, y + 3, 120, 18, _("Time / spec:"));
	n_time = ui_add(new_win, UI_EDIT, ex, y, ew, 22, "09:00");
	y += 30;

	n_persist = ui_add(new_win, UI_CHECK, ex, y, ew, 20, _("Run missed task on next login"));
	n_persist->value = 1;

	int bw = 88;
	n_cancel = ui_add(new_win, UI_BUTTON, 450 - 12 - bw, 270 - 34, bw, 24, _("Cancel"));
	n_cancel->is_cancel = 1;
	n_cancel->on_change = on_new_cancel;
	n_ok = ui_add(new_win, UI_BUTTON, 450 - 12 - bw * 2 - 8, 270 - 34, bw, 24, _("Create"));
	n_ok->is_default = 1;
	n_ok->on_change = on_new_ok;

	on_freq_change(n_freq);
	new_win->focus = n_name;
	ui_show(new_win);
}

static void layout(UiWindow *uw)
{
	int pad = 10, bw = 128, bh = 24, gap = 6, sh = 20;
	int rx = uw->w - pad - bw;
	int lw = rx - pad * 2;
	if (lw < 260) lw = 260;

	tlist->x = pad; tlist->y = pad; tlist->w = lw; tlist->h = uw->h - sh - pad * 2;

	int by = pad;
	b_new->x = rx;     b_new->y = by;     b_new->w = bw;     b_new->h = bh;     by += bh + gap;
	b_run->x = rx;     b_run->y = by;     b_run->w = bw;     b_run->h = bh;     by += bh + gap;
	b_toggle->x = rx;  b_toggle->y = by;  b_toggle->w = bw;  b_toggle->h = bh;  by += bh + gap;
	b_del->x = rx;     b_del->y = by;     b_del->w = bw;     b_del->h = bh;     by += bh + gap + 6;
	b_refresh->x = rx; b_refresh->y = by; b_refresh->w = bw; b_refresh->h = bh;

	status_lbl->x = 2; status_lbl->y = uw->h - sh; status_lbl->w = uw->w - 4; status_lbl->h = sh - 2;
}

static void gone(UiWindow *uw)
{
	(void)uw;
	if (new_win) ui_close(new_win);
	win = NULL;
	tlist = status_lbl = b_new = b_run = b_toggle = b_del = b_refresh = NULL;
}

void tasks_applet_open(void)
{
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	win = ui_window(_("Scheduled Tasks"), 720, 400, 0);
	if (!win) return;
	ui_window_icon_named(win, "appointment-soon");
	win->on_destroy = gone;
	win->on_resize = layout;

	tlist = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	tlist->view = UI_VIEW_DETAILS;
	tlist->full_row = 1;
	const char *cols[] = {_("Task"), _("Schedule"), _("Status"), _("Next Run"), _("Command")};
	int cw[] = {120, 100, 70, 125, 130};
	int cr[] = {0, 0, 0, 0, 0};
	ui_list_columns(tlist, cols, cw, cr, 5);
	tlist->on_change = on_sel;

	b_new = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("New Task..."));
	b_new->on_change = on_new_open;
	b_run = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Run Now"));
	b_run->on_change = on_run_now;
	b_toggle = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Disable"));
	b_toggle->on_change = on_toggle;
	b_del = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Delete"));
	b_del->on_change = on_delete;
	b_refresh = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Refresh"));
	b_refresh->on_change = on_refresh;

	status_lbl = ui_add(win, UI_CUSTOM, 0, 0, 10, 18, "");
	status_lbl->draw = cpl_draw_status;

	layout(win);
	refresh_tasks();
	win->focus = tlist;
	ui_show(win);
}
