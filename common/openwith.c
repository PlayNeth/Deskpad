/* Open With, as Windows 2000 had it: the programs that say they open the type (or every one), "Always use
 * this program to open these files", and Other...: a command of one's own. See openwith.h. */
#define _GNU_SOURCE
#include "openwith.h"
#include "i18n.h"
#include "mime.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES 256
#define MAX_APPS 1024

static UiWindow *ow, *other;
static Widget *list, *all_check, *always_check, *cmd_edit;
static char type[256], ids[MAX_APPS][256];   /* (ids, not pointers: a new command reloads the programs) */
static int nids;
static char *files[MAX_FILES];
static int nfiles;
static void (*done_cb)(void);

static void forget_files(void)
{
	for (int i = 0; i < nfiles; i++)
		free(files[i]);
	nfiles = 0;
}

static void fill_list(const char *select)
{
	const MimeApp *const *apps;
	int n = mime_apps(&apps), k = 0;
	static const char *names[MAX_APPS], *icons[MAX_APPS];
	const MimeApp *cur = mime_default(type);
	for (int pass = 0; pass < 2; pass++)   /* (the ones for this type first, then the rest when all are shown) */
		for (int i = 0; i < n && k < MAX_APPS; i++) {
			int opens = mime_opens(apps[i], type);
			if (pass == 0 ? !opens : (opens || !all_check->value || apps[i]->hidden))
				continue;
			snprintf(ids[k], sizeof ids[k], "%s", apps[i]->id);
			names[k] = apps[i]->name;
			icons[k] = apps[i]->icon;
			k++;
		}
	nids = k;
	ui_set_items(list, names, k);
	ui_set_item_icons(list, icons, k);
	list->value = -1;
	const char *want = select ? select : cur ? cur->id : NULL;
	for (int i = 0; want && i < k; i++)
		if (!strcmp(ids[i], want)) {
			ui_list_select(list, i, 1);
			list->value = list->anchor = i;
			ui_list_show(list, i);
		}
	ui_redraw(ow);
}

static void toggled(Widget *wd)
{
	(void)wd;
	fill_list(list->value >= 0 && list->value < nids ? ids[list->value] : NULL);
}

static void ok(Widget *wd)
{
	(void)wd;
	int i = list->value;
	if (i < 0 || i >= nids)
		return;
	const MimeApp *a = mime_app(ids[i]);
	if (!a)
		return;
	if (!nfiles || always_check->value) {
		const char *t[] = {type};
		if (mime_set_default(t, 1, a->id) != 0)
			ui_message(_("Open With"), _("The choice couldn't be saved in ~/.config/mimeapps.list."));
	}
	if (nfiles && mime_launch(a, (const char *const *)files, nfiles) != 0) {
		char msg[600];
		snprintf(msg, sizeof msg, _("%s couldn't be started: its command isn't installed."), a->name);
		ui_message(_("Open With"), msg);
	}
	void (*cb)(void) = done_cb;
	openwith_close();
	if (cb)
		cb();
}

static void cancel(Widget *wd)
{
	(void)wd;
	openwith_close();
}

static void gone(UiWindow *uw)
{
	(void)uw;
	ow = NULL;
	if (other)
		ui_close(other);
	forget_files();
}

/* Other...: a command */
static void other_ok(Widget *wd)
{
	(void)wd;
	char id[256];
	const char *c = cmd_edit->text;
	while (*c == ' ')
		c++;
	if (!*c)
		return;
	if (mime_add_command(type, c, id, sizeof id) != 0) {
		ui_message(_("Open With"), _("That program wasn't found. Type its command as you would in a terminal, "
		                             "for example: java -jar"));
		return;
	}
	ui_close(other);
	if (ow) {
		all_check->value = 0;
		fill_list(id);
	}
}

static void other_cancel(Widget *wd)
{
	(void)wd;
	ui_close(other);
}

static void other_gone(UiWindow *uw)
{
	(void)uw;
	other = NULL;
}

static void open_other(Widget *wd)
{
	(void)wd;
	if (other) {
		XRaiseWindow(ui_display(), other->xwin);
		return;
	}
	other = ui_window(_("Other Program"), 380, 150, 1);
	if (!other)
		return;
	other->on_destroy = other_gone;
	ui_add(other, UI_LABEL, 12, 12, 356, 32, _("Type the command that opens these files (the file is added at the "
	                                         "end), for example:  java -jar"));
	ui_add(other, UI_LABEL, 12, 56, 70, 16, _("Command:"));
	cmd_edit = ui_add(other, UI_EDIT, 86, 52, 282, 21, "");
	Widget *b = ui_add(other, UI_BUTTON, 380 - 12 - 75 * 2 - 6, 112, 75, 23, _("OK"));
	b->is_default = 1;
	b->on_change = other_ok;
	b = ui_add(other, UI_BUTTON, 380 - 12 - 75, 112, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = other_cancel;
	other->focus = cmd_edit;
	ui_show(other);
}

void openwith_close(void)
{
	if (ow)
		ui_close(ow);
}

void openwith_open(const char *t, const char *const *fs, int n, void (*done)(void))
{
	openwith_close();
	snprintf(type, sizeof type, "%s", t);
	done_cb = done;
	ow = ui_window(_("Open With"), 380, 420, 1);
	if (!ow)
		return;
	ow->on_destroy = gone;
	for (int i = 0; i < n && nfiles < MAX_FILES; i++)
		if ((files[nfiles] = strdup(fs[i])))
			nfiles++;
	char msg[600];
	if (nfiles == 1) {
		const char *b = strrchr(files[0], '/');
		snprintf(msg, sizeof msg, _("Click the program you want to use to open the file '%s'."), b ? b + 1 : files[0]);
	} else
		snprintf(msg, sizeof msg, _("Choose the program you want to use to open this kind of file:\n%s (%s)"),
		         mime_describe(type), type);
	ui_add(ow, UI_LABEL, 12, 12, 356, 30, msg);
	ui_add(ow, UI_LABEL, 12, 48, 356, 16, _("Programs:"));
	list = ui_add(ow, UI_LIST, 12, 66, 356, 238, "");
	list->view = UI_VIEW_LIST;
	list->on_activate = ok;
	all_check = ui_add(ow, UI_CHECK, 12, 312, 240, 18, _("Show all programs"));
	all_check->on_change = toggled;
	Widget *b = ui_add(ow, UI_BUTTON, 380 - 12 - 75, 310, 75, 23, _("Other..."));
	b->on_change = open_other;
	always_check = ui_add(ow, UI_CHECK, 12, 338, 356, 18, _("Always use this program to open these files"));
	always_check->value = !mime_default(type);   /* (nothing opens them yet: this becomes it, as Windows did) */
	always_check->hidden = !nfiles;
	b = ui_add(ow, UI_BUTTON, 380 - 12 - 75 * 2 - 6, 382, 75, 23, _("OK"));
	b->is_default = 1;
	b->on_change = ok;
	b = ui_add(ow, UI_BUTTON, 380 - 12 - 75, 382, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = cancel;
	fill_list(NULL);
	ow->focus = list;
	ui_show(ow);
}

int openwith_launch(const char *t, const char *const *fs, int n, char *err, size_t en)
{
	const MimeApp *a = mime_default(t);
	if (!a) {
		openwith_open(t, fs, n, NULL);
		return 0;
	}
	if (mime_launch(a, fs, n) == 0)
		return 0;
	snprintf(err, en, _("%s couldn't be started: its command isn't installed."), a->name);
	return -1;
}
