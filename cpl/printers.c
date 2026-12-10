/* Printers (deskpad-control printers): classic printer and print-queue manager backed by CUPS CLI tools
 * (lpstat, lpadmin, lpinfo, cupsenable, cupsdisable, cancel, lp). Degrades gracefully when CUPS is absent. */
#include "cpl.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_PRINTERS 64
#define MAX_JOBS 128
#define MAX_DEVS 32

typedef struct {
	char name[128];
	char state[96];
	int paused;
	int is_default;
	int jobs;
} Printer;

typedef struct {
	char id[128];
	char printer[128];
	char user[64];
	char size[32];
	char date[64];
} PrintJob;

static UiWindow *win, *add_win;
static Widget *plist, *jlist, *status_lbl, *queue_lbl;
static Widget *b_add, *b_def, *b_pause, *b_test, *b_del, *b_cancel, *b_refresh;
static Widget *a_name, *a_dev, *a_uri, *a_model, *a_desc, *a_ok, *a_cancel;

static Printer printers[MAX_PRINTERS];
static int nprinters;
static PrintJob jobs[MAX_JOBS];
static int njobs;
static int job_map[MAX_JOBS];
static int njob_map;
static char dev_uris[MAX_DEVS][256];
static int ndevs;
static int cups_installed;

static int has_tool(const char *name)
{
	const char *dirs[] = {"/usr/bin", "/usr/sbin", "/bin", "/sbin", "/usr/local/bin", NULL};
	char p[256];
	for (int i = 0; dirs[i]; i++) {
		snprintf(p, sizeof p, "%s/%s", dirs[i], name);
		if (access(p, X_OK) == 0)
			return 1;
	}
	return 0;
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
	int sel = plist ? plist->value : -1;
	int valid = sel >= 0 && sel < nprinters;
	int jsel = jlist ? jlist->value : -1;
	int jvalid = jsel >= 0 && jsel < njob_map;

	if (b_add) b_add->disabled = !cups_installed;
	if (b_def) b_def->disabled = !valid || printers[sel].is_default;
	if (b_pause) {
		b_pause->disabled = !valid;
		ui_set_text(b_pause, valid && printers[sel].paused ? _("Resume") : _("Pause"));
	}
	if (b_test) b_test->disabled = !valid;
	if (b_del) b_del->disabled = !valid;
	if (b_cancel) b_cancel->disabled = !jvalid;
	if (win) ui_redraw(win);
}

static void rebuild_jobs_view(void)
{
	const char *sel_printer = (plist && plist->value >= 0 && plist->value < nprinters)
	                          ? printers[plist->value].name : NULL;
	char rows[MAX_JOBS][320];
	const char *items[MAX_JOBS];
	njob_map = 0;
	for (int i = 0; i < njobs && njob_map < MAX_JOBS; i++) {
		if (sel_printer && strcmp(jobs[i].printer, sel_printer) != 0)
			continue;
		snprintf(rows[njob_map], sizeof rows[0], "%.127s\t%.63s\t%.31s\t%.63s",
		         jobs[i].id, jobs[i].user[0] ? jobs[i].user : "-",
		         jobs[i].size[0] ? jobs[i].size : "-", jobs[i].date[0] ? jobs[i].date : "-");
		items[njob_map] = rows[njob_map];
		job_map[njob_map] = i;
		njob_map++;
	}
	if (jlist) {
		ui_set_items(jlist, items, njob_map);
		jlist->value = njob_map > 0 ? 0 : -1;
	}
	if (queue_lbl) {
		char hdr[192];
		if (sel_printer)
			snprintf(hdr, sizeof hdr, _("Print Queue — %s (%d)"), sel_printer, njob_map);
		else
			snprintf(hdr, sizeof hdr, _("Print Queue (%d)"), njob_map);
		ui_set_text(queue_lbl, hdr);
	}
}

static void refresh_printers(void)
{
	nprinters = 0;
	njobs = 0;
	cups_installed = has_tool("lpstat");
	if (!cups_installed) {
		if (plist) ui_set_items(plist, NULL, 0);
		if (jlist) ui_set_items(jlist, NULL, 0);
		set_status(_("CUPS is not installed. Install cups to manage printers."));
		update_buttons();
		return;
	}

	char def_name[128] = "";
	char out[16384];
	sys_capture("lpstat -d 2>/dev/null", out, sizeof out);
	char *colon = strchr(out, ':');
	if (colon) {
		char *p = colon + 1;
		while (*p == ' ' || *p == '\t') p++;
		size_t n = strcspn(p, "\r\n \t");
		if (n > 0 && n < sizeof def_name) {
			memcpy(def_name, p, n);
			def_name[n] = '\0';
		}
	}

	sys_capture("lpstat -o 2>/dev/null", out, sizeof out);
	for (char *line = out; *line && njobs < MAX_JOBS; ) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char id[128] = "", user[64] = "", sz[32] = "";
		int off = 0;
		if (sscanf(line, "%127s %63s %31s%n", id, user, sz, &off) >= 2) {
			PrintJob *j = &jobs[njobs++];
			memset(j, 0, sizeof *j);
			snprintf(j->id, sizeof j->id, "%s", id);
			snprintf(j->user, sizeof j->user, "%s", user);
			snprintf(j->size, sizeof j->size, "%s", sz);
			char *dash = strrchr(id, '-');
			if (dash && dash > id) {
				size_t pn = (size_t)(dash - id);
				if (pn >= sizeof j->printer) pn = sizeof j->printer - 1;
				memcpy(j->printer, id, pn);
				j->printer[pn] = '\0';
			}
			if (off > 0 && sz[0]) {
				char *rest = line + off;
				while (*rest == ' ' || *rest == '\t') rest++;
				snprintf(j->date, sizeof j->date, "%.63s", rest);
			}
		}
		if (!nl) break;
		line = nl + 1;
	}

	sys_capture("lpstat -p 2>/dev/null", out, sizeof out);
	for (char *line = out; *line && nprinters < MAX_PRINTERS; ) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		if (!strncmp(line, "printer ", 8)) {
			char *p = line + 8;
			char name[128] = "";
			size_t n = strcspn(p, " \t");
			if (n > 0 && n < sizeof name) {
				memcpy(name, p, n);
				name[n] = '\0';
				Printer *pr = &printers[nprinters++];
				memset(pr, 0, sizeof *pr);
				snprintf(pr->name, sizeof pr->name, "%s", name);
				pr->is_default = (def_name[0] && strcmp(name, def_name) == 0);
				char *rest = p + n;
				while (*rest == ' ') rest++;
				if (strstr(rest, "disabled")) {
					pr->paused = 1;
					snprintf(pr->state, sizeof pr->state, "%s", _("Paused"));
				} else if (strstr(rest, "printing")) {
					snprintf(pr->state, sizeof pr->state, "%s", _("Printing"));
				} else {
					snprintf(pr->state, sizeof pr->state, "%s", _("Ready"));
				}
				for (int k = 0; k < njobs; k++)
					if (strcmp(jobs[k].printer, pr->name) == 0)
						pr->jobs++;
			}
		}
		if (!nl) break;
		line = nl + 1;
	}

	char rows[MAX_PRINTERS][256];
	const char *items[MAX_PRINTERS];
	int prev = plist ? plist->value : -1;
	for (int i = 0; i < nprinters; i++) {
		snprintf(rows[i], sizeof rows[0], "%.127s\t%.95s\t%d\t%.31s",
		         printers[i].name, printers[i].state, printers[i].jobs,
		         printers[i].is_default ? _("Yes") : "");
		items[i] = rows[i];
	}
	if (plist) {
		ui_set_items(plist, items, nprinters);
		plist->value = (prev >= 0 && prev < nprinters) ? prev : (nprinters > 0 ? 0 : -1);
	}
	rebuild_jobs_view();

	char st[160];
	if (nprinters == 0) {
		sys_capture("lpstat -r 2>/dev/null", out, sizeof out);
		if (strstr(out, "not running"))
			snprintf(st, sizeof st, "%s", _("The CUPS scheduler is not running. Start cups.service to manage printers."));
		else
			snprintf(st, sizeof st, "%s", _("No printers configured. Click Add Printer to set one up."));
	} else {
		snprintf(st, sizeof st, P_("%d printer", "%d printers", nprinters), nprinters);
	}
	set_status(st);
	update_buttons();
}

static void on_cmd_done(int code, const char *out, void *arg)
{
	const char *action = arg ? (const char *)arg : "";
	if (code != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, "%s\n\n%s",
		         action[0] ? action : _("The printer command failed."),
		         out && out[0] ? out : _("Check that CUPS is running and you have permission."));
		ui_message(_("Printers"), msg);
	}
	if (win)
		refresh_printers();
}

static void on_printer_sel(Widget *wd)
{
	(void)wd;
	rebuild_jobs_view();
	update_buttons();
}

static void on_job_sel(Widget *wd)
{
	(void)wd;
	update_buttons();
}

static void on_set_default(Widget *wd)
{
	(void)wd;
	int sel = plist->value;
	if (sel < 0 || sel >= nprinters) return;
	char *argv[] = {"lpoptions", "-d", printers[sel].name, NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not set the default printer."));
}

static void on_toggle_pause(Widget *wd)
{
	(void)wd;
	int sel = plist->value;
	if (sel < 0 || sel >= nprinters) return;
	char *tool = printers[sel].paused ? "cupsenable" : "cupsdisable";
	char *argv[] = {"pkexec", tool, printers[sel].name, NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not change printer state."));
}

static void on_test_page(Widget *wd)
{
	(void)wd;
	int sel = plist->value;
	if (sel < 0 || sel >= nprinters) return;
	const char *sample = "/usr/share/cups/data/testprint";
	if (access(sample, R_OK) == 0) {
		char *argv[] = {"lp", "-d", printers[sel].name, (char *)sample, NULL};
		sys_run_bg(argv, on_cmd_done, (void *)_("Could not send the test page."));
	} else {
		char *argv[] = {"lp", "-d", printers[sel].name, "-t", "Deskpad Test Page", NULL};
		sys_run_bg_input(argv, "Deskpad Printer Test Page\n\nIf you can read this, printing works.\n",
		                 on_cmd_done, (void *)_("Could not send the test page."));
	}
}

static void do_remove_printer(int yes, void *arg)
{
	char *pname = arg;
	if (!yes || !pname) {
		free(pname);
		return;
	}
	char *argv[] = {"pkexec", "lpadmin", "-x", pname, NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not remove the printer."));
	free(pname);
}

static void on_remove(Widget *wd)
{
	(void)wd;
	int sel = plist->value;
	if (sel < 0 || sel >= nprinters) return;
	char *pname = strdup(printers[sel].name);
	if (!pname) return;
	char msg[256];
	snprintf(msg, sizeof msg, _("Remove printer \"%s\"?"), printers[sel].name);
	ui_confirm(_("Remove Printer"), msg, "printer", _("Remove"), _("Cancel"), do_remove_printer, pname);
}

static void on_cancel_job(Widget *wd)
{
	(void)wd;
	int sel = jlist->value;
	if (sel < 0 || sel >= njob_map) return;
	char *argv[] = {"cancel", jobs[job_map[sel]].id, NULL};
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not cancel the print job."));
}

static void on_refresh(Widget *wd)
{
	(void)wd;
	if (win)
		refresh_printers();
}

static void on_dev_pick(Widget *wd)
{
	int i = wd->value;
	if (i >= 0 && i < ndevs && a_uri)
		ui_set_text(a_uri, dev_uris[i]);
}

static void on_add_ok(Widget *wd)
{
	(void)wd;
	char name[128] = "", uri[256] = "", model[128] = "", desc[128] = "";
	snprintf(name, sizeof name, "%.127s", a_name->text);
	snprintf(uri, sizeof uri, "%.255s", a_uri->text);
	snprintf(model, sizeof model, "%.127s", a_model->text[0] ? a_model->text : "everywhere");
	snprintf(desc, sizeof desc, "%.127s", a_desc->text);

	/* sanitize spaces in queue name */
	for (char *p = name; *p; p++)
		if (isspace((unsigned char)*p) || *p == '/' || *p == '#')
			*p = '_';
	if (!name[0] || name[0] == '-' || !uri[0]) {
		ui_message(_("Add Printer"), _("Enter both a printer name and a device URI."));
		return;
	}
	char *argv[12];
	int ac = 0;
	argv[ac++] = "pkexec";
	argv[ac++] = "lpadmin";
	argv[ac++] = "-p"; argv[ac++] = name;
	argv[ac++] = "-E";
	argv[ac++] = "-v"; argv[ac++] = uri;
	argv[ac++] = "-m"; argv[ac++] = model;
	if (desc[0]) {
		argv[ac++] = "-D";
		argv[ac++] = desc;
	}
	argv[ac] = NULL;
	ui_close(add_win);
	sys_run_bg(argv, on_cmd_done, (void *)_("Could not add the printer."));
}

static void on_add_cancel(Widget *wd)
{
	(void)wd;
	if (add_win) ui_close(add_win);
}

static void on_add_gone(UiWindow *uw)
{
	(void)uw;
	add_win = NULL;
}

static void on_add_open(Widget *wd)
{
	(void)wd;
	if (add_win) {
		XRaiseWindow(ui_display(), add_win->xwin);
		return;
	}
	add_win = ui_window(_("Add Printer"), 430, 260, 1);
	if (!add_win) return;
	add_win->on_destroy = on_add_gone;
	glyph_set_window_icon(add_win, G_PRINTERS);

	ndevs = 0;
	char out[8192];
	const char *dev_items[MAX_DEVS];
	sys_capture("lpinfo -v 2>/dev/null", out, sizeof out);
	for (char *line = out; *line && ndevs < MAX_DEVS; ) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char cls[64] = "", uri[256] = "";
		if (sscanf(line, "%63s %255s", cls, uri) == 2 && strstr(uri, "://")) {
			snprintf(dev_uris[ndevs], sizeof dev_uris[0], "%s", uri);
			dev_items[ndevs] = dev_uris[ndevs];
			ndevs++;
		}
		if (!nl) break;
		line = nl + 1;
	}

	int y = 12, lx = 12, ex = 140, ew = 276;
	ui_add(add_win, UI_LABEL, lx, y + 3, 124, 18, _("Printer name:"));
	a_name = ui_add(add_win, UI_EDIT, ex, y, ew, 22, "");
	a_name->hint = _("e.g. Office_Laser");
	y += 30;

	ui_add(add_win, UI_LABEL, lx, y + 3, 124, 18, _("Detected devices:"));
	a_dev = ui_add(add_win, UI_COMBO, ex, y, ew, 22, "");
	if (ndevs > 0) {
		ui_set_items(a_dev, dev_items, ndevs);
		a_dev->value = 0;
	} else {
		const char *none[] = {_("(none detected — enter URI below)")};
		ui_set_items(a_dev, none, 1);
		a_dev->value = 0;
		a_dev->disabled = 1;
	}
	a_dev->on_change = on_dev_pick;
	y += 30;

	ui_add(add_win, UI_LABEL, lx, y + 3, 124, 18, _("Device URI:"));
	a_uri = ui_add(add_win, UI_EDIT, ex, y, ew, 22, ndevs > 0 ? dev_uris[0] : "");
	a_uri->hint = "ipp://192.168.1.50/ipp/print";
	y += 30;

	ui_add(add_win, UI_LABEL, lx, y + 3, 124, 18, _("Driver / model:"));
	a_model = ui_add(add_win, UI_EDIT, ex, y, ew, 22, "everywhere");
	y += 30;

	ui_add(add_win, UI_LABEL, lx, y + 3, 124, 18, _("Description:"));
	a_desc = ui_add(add_win, UI_EDIT, ex, y, ew, 22, "");
	y += 36;

	ui_add(add_win, UI_LABEL, lx, y, 404, 28,
	       _("Most modern network and USB printers work with the \"everywhere\" IPP driver."));

	int bw = 88;
	a_cancel = ui_add(add_win, UI_BUTTON, 430 - 12 - bw, 260 - 34, bw, 24, _("Cancel"));
	a_cancel->is_cancel = 1;
	a_cancel->on_change = on_add_cancel;
	a_ok = ui_add(add_win, UI_BUTTON, 430 - 12 - bw * 2 - 8, 260 - 34, bw, 24, _("Add"));
	a_ok->is_default = 1;
	a_ok->on_change = on_add_ok;

	add_win->focus = a_name;
	ui_show(add_win);
}

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, wd->x + 5, wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f),
	              wd->w - 10, C_TEXT, wd->text);
}

static void layout(UiWindow *uw)
{
	int pad = 10, bw = 136, bh = 24, gap = 6;
	int sh = 20;
	int rx = uw->w - pad - bw;
	int lw = rx - pad * 2;
	if (lw < 220) lw = 220;
	int avail_h = uw->h - sh - pad * 2;
	int top_h = (avail_h - 24) * 55 / 100;
	int bot_y = pad + top_h + 24;
	int bot_h = uw->h - sh - pad - bot_y;
	if (bot_h < 60) bot_h = 60;

	plist->x = pad; plist->y = pad; plist->w = lw; plist->h = top_h;
	queue_lbl->x = pad; queue_lbl->y = pad + top_h + 6; queue_lbl->w = lw; queue_lbl->h = 16;
	jlist->x = pad; jlist->y = bot_y; jlist->w = lw; jlist->h = bot_h;

	int by = pad;
	b_add->x = rx;     b_add->y = by;     b_add->w = bw;     b_add->h = bh;     by += bh + gap;
	b_def->x = rx;     b_def->y = by;     b_def->w = bw;     b_def->h = bh;     by += bh + gap;
	b_pause->x = rx;   b_pause->y = by;   b_pause->w = bw;   b_pause->h = bh;   by += bh + gap;
	b_test->x = rx;    b_test->y = by;    b_test->w = bw;    b_test->h = bh;    by += bh + gap;
	b_del->x = rx;     b_del->y = by;     b_del->w = bw;     b_del->h = bh;     by += bh + gap + 6;
	b_cancel->x = rx;  b_cancel->y = by;  b_cancel->w = bw;  b_cancel->h = bh;  by += bh + gap;
	b_refresh->x = rx; b_refresh->y = by; b_refresh->w = bw; b_refresh->h = bh;

	status_lbl->x = 2; status_lbl->y = uw->h - sh; status_lbl->w = uw->w - 4; status_lbl->h = sh - 2;
}

static void gone(UiWindow *uw)
{
	(void)uw;
	if (add_win) ui_close(add_win);
	win = NULL;
	plist = jlist = queue_lbl = status_lbl = NULL;
	b_add = b_def = b_pause = b_test = b_del = b_cancel = b_refresh = NULL;
}

void printers_applet_open(void)
{
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	win = ui_window(_("Printers"), 620, 410, 0);
	if (!win) return;
	glyph_set_window_icon(win, G_PRINTERS);
	win->on_destroy = gone;
	win->on_resize = layout;

	plist = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	plist->view = UI_VIEW_DETAILS;
	plist->full_row = 1;
	const char *pcols[] = {_("Printer"), _("Status"), _("Jobs"), _("Default")};
	int pw[] = {175, 90, 75, 70};
	int pr[] = {0, 0, 1, 0};
	ui_list_columns(plist, pcols, pw, pr, 4);
	plist->on_change = on_printer_sel;

	queue_lbl = ui_add(win, UI_LABEL, 0, 0, 10, 16, _("Print Queue"));
	queue_lbl->value = 1;

	jlist = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	jlist->view = UI_VIEW_DETAILS;
	jlist->full_row = 1;
	const char *jcols[] = {_("Job ID"), _("Owner"), _("Size"), _("Submitted")};
	int jw[] = {120, 90, 70, 130};
	int jr[] = {0, 0, 1, 0};
	ui_list_columns(jlist, jcols, jw, jr, 4);
	jlist->on_change = on_job_sel;

	b_add = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Add Printer..."));
	b_add->on_change = on_add_open;
	b_def = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Set as Default"));
	b_def->on_change = on_set_default;
	b_pause = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Pause"));
	b_pause->on_change = on_toggle_pause;
	b_test = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Print Test Page"));
	b_test->on_change = on_test_page;
	b_del = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Remove"));
	b_del->on_change = on_remove;
	b_cancel = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Cancel Job"));
	b_cancel->on_change = on_cancel_job;
	b_refresh = ui_add(win, UI_BUTTON, 0, 0, 10, 24, _("Refresh"));
	b_refresh->on_change = on_refresh;

	status_lbl = ui_add(win, UI_CUSTOM, 0, 0, 10, 18, "");
	status_lbl->draw = draw_status;

	layout(win);
	refresh_printers();
	win->focus = plist;
	ui_show(win);
}
