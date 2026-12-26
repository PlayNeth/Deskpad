/* The wizard's device page: the scanners SANE knows of (scanimage -f, its list in a form we choose) and the cameras
 * gPhoto2 finds (gphoto2 --auto-detect), both looked for at once in the background, the list filled when both have
 * answered. A device given on the command line is chosen in it from the start. */
#define _GNU_SOURCE
#include "scanner.h"
#include "i18n.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Widget *list, *status, *note, *bar, *refresh_b;
static Device found[MAX_DEVICES];
static int nfound;
static Device pre;
static int have_pre;
static Job *scan_job, *cam_job;
static int looking;   /* (how many of the two are still out) */
static int by_hand;   /* (one was clicked on: kept chosen as the list's filled again) */

const char *line_field(const char *line, int n, char *out, size_t size)
{
	const char *p = line;
	for (int k = 0;; k++) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		size_t len = strcspn(p, " \t");
		if (k == n) {
			snprintf(out, size, "%.*s", (int)len, p);
			return out;
		}
		p += len;
	}
	*out = 0;
	return NULL;
}

int devices_chosen(void)
{
	return list->value >= 0 && list->value < list->nitems && !looking;
}

static int same(const Device *a, const Device *b)
{
	return a->camera == b->camera && !strcmp(a->id, b->id);
}

/* the chosen one is the wizard's device now: another than before, and what was known of the last is forgotten */
static void chosen(Widget *w)
{
	(void)w;
	int i = list->value;
	by_hand = 1;
	if (i >= 0 && i < nfound && !same(&found[i], &device)) {
		scan_forget();
		camera_forget();
		device = found[i];
	}
	wizard_update();
}

static void activated(Widget *w)
{
	(void)w;
	chosen(w);
	if (devices_chosen())
		wizard_go(device.camera ? PG_CAMERA : PG_SCAN);
}

static void add(const Device *d)
{
	for (int i = 0; i < nfound; i++)
		if (same(&found[i], d)) {
			if (*d->name)   /* (what it calls itself, over what the command line said) */
				snprintf(found[i].name, sizeof found[i].name, "%s", d->name);
			return;
		}
	if (nfound >= MAX_DEVICES)
		return;
	int at = nfound;   /* (the scanners first, then the cameras, each as they were found) */
	if (!d->camera)
		while (at > 0 && found[at - 1].camera)
			at--;
	memmove(&found[at + 1], &found[at], (size_t)(nfound - at) * sizeof *found);
	found[at] = *d;
	nfound++;
}

static void show(void)
{
	char *items[MAX_DEVICES] = {0};
	const char *icons[MAX_DEVICES] = {0};
	char rows[MAX_DEVICES][520];
	int pick = -1;
	for (int i = 0; i < nfound; i++) {
		snprintf(rows[i], sizeof rows[i], "%s\t%s\t%s", found[i].name, found[i].camera ? _("Digital camera") : _("Scanner"),
		         found[i].id);
		items[i] = rows[i];
		icons[i] = found[i].camera ? "camera-photo" : "scanner";
		if ((by_hand || have_pre) && *device.id && same(&found[i], &device))
			pick = i;
	}
	if (pick < 0 && nfound)
		pick = 0;
	ui_set_items(list, (const char *const *)items, nfound);
	ui_set_item_icons(list, icons, nfound);
	list->value = pick;
	if (pick >= 0) {
		ui_list_select(list, pick, 1);
		if (!same(&found[pick], &device)) {
			scan_forget();
			camera_forget();
		}
		device = found[pick];
	}
	char t[300];
	if (looking)
		snprintf(t, sizeof t, "%s", _("Looking for scanners and cameras..."));
	else if (!nfound)
		snprintf(t, sizeof t, "%s", _("No scanner or camera was found. Make sure it's plugged in and turned on, then click Refresh."));
	else
		snprintf(t, sizeof t, P_("%d device was found.", "%d devices were found.", nfound), nfound);
	ui_set_text(status, t);
	char n[400] = "";
	if (!tool_installed("scanimage"))
		snprintf(n, sizeof n, "%s", _("To use scanners, install the sane package."));
	if (!tool_installed("gphoto2"))
		snprintf(n + strlen(n), sizeof n - strlen(n), "%s%s", *n ? " " : "", _("To use digital cameras, install the gphoto2 package."));
	ui_set_text(note, n);
	bar->hidden = !looking || wizard_page() != PG_DEVICE;
	status->x = bar->hidden ? bar->x : bar->x + bar->w + 8;
	status->w = refresh_b->x - 8 - status->x;
	refresh_b->disabled = looking > 0;
	wizard_update();
}

static void spin(void *arg)
{
	(void)arg;
	if (!looking)
		return;
	bar->value++;
	if (wizard_page() == PG_DEVICE)
		ui_damage(bar);
	ui_timer(120, spin, NULL);
}

/* scanimage -f "%d\t%v %m\t%t%n": a line for each, the device's name, what it's called, what kind it is */
static void scanners_found(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	scan_job = NULL;
	looking--;
	if (quitting)
		return;
	for (const char *p = out; *p;) {
		size_t len = strcspn(p, "\n");
		char ln[600];
		snprintf(ln, sizeof ln, "%.*s", (int)(len < sizeof ln - 1 ? len : sizeof ln - 1), p);
		p += len + (p[len] == '\n');
		char *t1 = strchr(ln, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
		if (!t1)
			continue;
		*t1 = 0;
		if (t2)
			*t2 = 0;
		Device d = {0};
		snprintf(d.id, sizeof d.id, "%.255s", ln);
		const char *name = t1 + 1;
		while (*name == ' ')
			name++;
		snprintf(d.name, sizeof d.name, "%.191s", *name ? name : ln);
		if (*d.id)
			add(&d);
	}
	show();
}

/* gphoto2 --auto-detect: a heading, a line of dashes, then "<model>   <port>" for each */
static void cameras_found(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	cam_job = NULL;
	looking--;
	if (quitting)
		return;
	int past = 0;
	for (const char *p = out; *p;) {
		size_t len = strcspn(p, "\n");
		char ln[600];
		snprintf(ln, sizeof ln, "%.*s", (int)(len < sizeof ln - 1 ? len : sizeof ln - 1), p);
		p += len + (p[len] == '\n');
		if (!strncmp(ln, "----", 4)) {
			past = 1;
			continue;
		}
		size_t n = strlen(ln);
		while (n && (ln[n - 1] == ' ' || ln[n - 1] == '\r'))
			ln[--n] = 0;
		char *sp = strrchr(ln, ' ');
		if (!past || !sp)
			continue;
		Device d = {.camera = 1};
		if (strlen(sp + 1) >= sizeof d.id)
			continue;
		strcpy(d.id, sp + 1);
		while (sp > ln && sp[-1] == ' ')
			sp--;
		*sp = 0;
		text_whole(d.name, sizeof d.name, ln, strlen(ln));
		if (*d.id && *d.name && strchr(d.id, ':'))
			add(&d);
	}
	show();
}

void devices_find(void)
{
	if (looking)
		return;
	nfound = 0;
	if (have_pre)
		add(&pre);
	if (tool_installed("scanimage")) {
		/* (the list in a form of our own: the device's name, then the maker's and the model's, apart by tabs) */
		scan_job = job_run(tool_args("scanimage", "-f", "%d\t%v %m\t%t%n", NULL), NULL, NULL, 1, NULL, scanners_found, NULL);
		looking += scan_job != NULL;
	}
	if (tool_installed("gphoto2")) {
		cam_job = job_run(tool_args("gphoto2", "--auto-detect", NULL), NULL, NULL, 1, NULL, cameras_found, NULL);
		looking += cam_job != NULL;
	}
	if (looking) {
		bar->value = 0;
		ui_timer_cancel(spin, NULL);
		ui_timer(120, spin, NULL);
	}
	show();
}

static void refresh_clicked(Widget *w)
{
	(void)w;
	devices_find();
}

void devices_cancel(void)
{
	job_cancel(scan_job);
	job_cancel(cam_job);
	if (quitting) {
		job_wait(&scan_job, 3000);
		job_wait(&cam_job, 3000);
	}
}

void devices_entered(void)
{
	show();
	win->focus = list;
}

void devices_preselect(const Device *d)
{
	pre = *d;
	have_pre = 1;
	device = *d;
	add(d);
}

void devices_page(void)
{
	int x = 22, y = BODY_Y + 4, w = WIN_W - 2 * x;
	Widget *l = ui_add(win, UI_LABEL, x, y, w, 16, _("Scanners and cameras connected to this computer:"));
	list = ui_add(win, UI_LIST, x, y + 20, w, 196, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->value = -1;
	const char *cols[] = {_("Name"), _("Type"), _("Connected to")};
	const int widths[] = {250, 110, w - 250 - 110 - 20}, right[] = {0, 0, 0};
	ui_list_columns(list, cols, widths, right, 3);
	list->on_change = chosen;
	list->on_activate = activated;
	int bw = ui_text_w(_("Refresh"), 0) + 24;
	if (bw < 75)
		bw = 75;
	refresh_b = ui_add(win, UI_BUTTON, x + w - bw, y + 224, bw, 23, _("Refresh"));
	refresh_b->on_change = refresh_clicked;
	bar = ui_add(win, UI_PROGRESS, x, y + 227, 120, 17, "");
	status = ui_add(win, UI_LABEL, x, y + 228, w - bw - 8, 32, "");
	note = ui_add(win, UI_LABEL, x, y + 262, w, 16, "");
	Widget *ws[] = {l, list, refresh_b, bar, status, note};
	for (size_t i = 0; i < sizeof ws / sizeof *ws; i++)
		page_add(PG_DEVICE, ws[i]);
}
