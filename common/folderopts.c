/* Folder Options, as Explorer's Tools menu and the Control Panel both open it:
 *   View              hidden files; the folder windows opened again at log on; removable disks mounted when they're plugged in
 *   File Types        every type a program opens, and which one does (Change...: another)
 *   Default Programs  the usual kinds at once (web browser, pictures, music...), and the terminal
 *   Windows Programs  what runs .exe, .msi and .bat files (Wine), and its prefix
 * Explorer's own settings go to explorer.conf ([view] hidden and reopen, [disks] automount, [windows] command/prefix);
 * which program opens what goes to ~/.config/mimeapps.list (and xdg-terminals.list), for every program. */
#define _GNU_SOURCE
#include "folderopts.h"
#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "mime.h"
#include "openwith.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_COMMAND "wine"

/* the kinds Default Programs sets at once: their types (the first one decides what's shown as chosen) */
static const struct { const char *label; int all; const char *types[16]; } kinds[] = {
    {N_("Web browser"), 1,
     {"x-scheme-handler/http", "x-scheme-handler/https", "text/html", "application/xhtml+xml", "x-scheme-handler/about",
      "x-scheme-handler/unknown"}},
    {N_("Email"), 0, {"x-scheme-handler/mailto", "message/rfc822"}},
    {N_("Files and folders"), 0, {"inode/directory"}},
    {N_("Text files"), 0,
     {"text/plain", "text/markdown", "text/x-log", "application/x-shellscript", "text/x-csrc", "text/x-python",
      "application/json", "application/xml", "application/toml", "application/x-yaml"}},
    {N_("Pictures"), 0,
     {"image/png", "image/jpeg", "image/gif", "image/webp", "image/bmp", "image/tiff", "image/svg+xml", "image/avif",
      "image/heic", "image/x-xcf", "image/jxl"}},
    {N_("Videos"), 0,
     {"video/mp4", "video/x-matroska", "video/webm", "video/quicktime", "video/x-msvideo", "video/mpeg", "video/ogg",
      "video/x-flv", "video/3gpp", "video/mp2t"}},
    {N_("Music"), 0,
     {"audio/mpeg", "audio/flac", "audio/x-flac", "audio/ogg", "audio/x-vorbis+ogg", "audio/opus", "audio/x-wav",
      "audio/wav", "audio/aac", "audio/mp4", "audio/x-m4a", "audio/x-ms-wma", "audio/x-mpegurl", "audio/x-scpls"}},
    {N_("PDF documents"), 0,
     {"application/pdf", "application/epub+zip", "image/vnd.djvu", "application/vnd.comicbook+zip"}},
    {N_("Archives"), 0,
     {"application/zip", "application/x-tar", "application/x-compressed-tar", "application/x-xz-compressed-tar",
      "application/x-zstd-compressed-tar", "application/x-bzip2-compressed-tar", "application/gzip",
      "application/x-7z-compressed", "application/vnd.rar", "application/x-rar", "application/x-xz", "application/zstd"}},
    {N_("Documents"), 0,
     {"application/vnd.oasis.opendocument.text", "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
      "application/msword", "application/rtf"}},
    {N_("Spreadsheets"), 0,
     {"application/vnd.oasis.opendocument.spreadsheet", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
      "application/vnd.ms-excel", "text/csv"}},
    {N_("Presentations"), 0,
     {"application/vnd.oasis.opendocument.presentation",
      "application/vnd.openxmlformats-officedocument.presentationml.presentation", "application/vnd.ms-powerpoint",
      "application/vnd.openxmlformats-officedocument.presentationml.slideshow"}},
};
#define NKINDS ((int)(sizeof kinds / sizeof *kinds))
#define MAX_CHOICES 64

static UiSheet *sheet;
static void (*applied)(void);
static Widget *hidden_on, *hidden_off, *reopen_check, *automount_check, *cmd_edit, *prefix_edit;
static Widget *types_list, *opens_label, *change_btn, *broken_label, *broken_btn, *kind_combo[NKINDS], *term_combo;
static char *choice_id[NKINDS + 1][MAX_CHOICES];   /* (each combo's programs, by desktop id; copies, as are the types below: Open With's
                                                      Other... has the programs read again) */
static int nchoices[NKINDS + 1], was_choice[NKINDS + 1];
static char **types;   /* (File Types' rows: mime_all_types()'s, by extension as Windows listed them) */
static int ntypes;

static int by_extension(const void *a, const void *b)
{
	const char *x = *(const char *const *)a, *y = *(const char *const *)b;
	const char *ex = mime_extension(x), *ey = mime_extension(y);
	if (!*ex != !*ey)   /* (the ones with no extension after) */
		return *ex ? -1 : 1;
	return *ex ? i18n_collate(ex, ey) : i18n_collate(mime_describe(x), mime_describe(y));
}

static void changed(Widget *wd)
{
	(void)wd;
	if (sheet)
		ui_sheet_changed(sheet);
}

static char *kept(char *was, const char *s)   /* (s kept in place of was; NULL: nothing) */
{
	free(was);
	return s ? strdup(s) : NULL;
}

/* ---------- File Types ---------- */

static void fill_types(void)
{
	int keep = types_list->value;
	const char *const *all;
	int n = mime_all_types(&all);
	for (int i = 0; i < ntypes; i++)
		free(types[i]);
	free(types);
	types = malloc((size_t)(n ? n : 1) * sizeof *types);
	ntypes = 0;
	for (int i = 0; types && i < n; i++)
		if ((types[ntypes] = strdup(all[i])))
			ntypes++;
	if (ntypes)
		qsort(types, (size_t)ntypes, sizeof *types, by_extension);
	char **rows = calloc((size_t)(ntypes ? ntypes : 1), sizeof *rows);
	for (int i = 0; rows && i < ntypes; i++) {
		const MimeApp *a = mime_default(types[i]);
		const char *ext = mime_extension(types[i]);
		char up[32];
		snprintf(up, sizeof up, "%s", ext);
		for (char *p = up; *p; p++)   /* (as Windows listed them: "PNG") */
			if (*p >= 'a' && *p <= 'z')
				*p = (char)(*p - 'a' + 'A');
		size_t len = strlen(up) + strlen(mime_describe(types[i])) + (a ? strlen(a->name) : 0) + 4;
		if ((rows[i] = malloc(len)))
			snprintf(rows[i], len, "%s\t%s\t%s", up, mime_describe(types[i]), a ? a->name : "");
	}
	if (rows) {
		ui_list_refill(types_list, (const char *const *)rows, ntypes);
		for (int i = 0; i < ntypes; i++)
			free(rows[i]);
		free(rows);
	}
	if (keep >= 0 && keep < ntypes) {
		ui_list_select(types_list, keep, 1);
		types_list->value = keep;
	}
}

static void show_opens(void)
{
	int i = types_list->value;
	char t[300];
	if (i < 0 || i >= ntypes) {
		snprintf(t, sizeof t, "%s", _("Select a file type to see which program opens it."));
		change_btn->disabled = 1;
	} else {
		const MimeApp *a = mime_default(types[i]);
		snprintf(t, sizeof t, _("Opens with: %s"), a ? a->name : _("(nothing chosen)"));
		change_btn->disabled = 0;
	}
	ui_set_text(opens_label, t);
	ui_damage(opens_label);
	ui_damage(change_btn);
}

static void type_picked(Widget *wd)
{
	(void)wd;
	show_opens();
}

static void type_changed(void)   /* (Open With saves at once, as Windows did: shown here at once too) */
{
	if (!sheet)
		return;
	fill_types();
	show_opens();
	ui_redraw(sheet->win);
}

static void open_with(Widget *wd)
{
	(void)wd;
	int i = types_list->value;
	if (i >= 0 && i < ntypes)
		openwith_open(types[i], NULL, 0, type_changed);
}

static void clean_broken(Widget *wd)
{
	(void)wd;
	int n = mime_clean_broken();
	if (n < 0)
		ui_message(_("Folder Options"), _("~/.config/mimeapps.list couldn't be written."));
	broken_label->hidden = broken_btn->hidden = 1;
	fill_types();
	show_opens();
	ui_redraw(sheet->win);
}

/* ---------- Default Programs ---------- */

/* a kind's programs: the ones that open most of its types first; (the current choice among them, chosen) */
static void fill_kind(int k)
{
	const MimeApp *const *apps;
	int n = mime_apps(&apps), cnt[1024] = {0}, idx[1024], m = 0;
	for (int i = 0; i < n && i < 1024; i++) {
		for (int t = 0; kinds[k].types[t]; t++)
			cnt[i] += mime_opens(apps[i], kinds[k].types[t]);
		if (cnt[i])
			idx[m++] = i;
	}
	for (int a = 1; a < m; a++)   /* (by how many: insertion sort, keeping the names' order among equals) */
		for (int b = a; b > 0 && cnt[idx[b]] > cnt[idx[b - 1]]; b--) {
			int t = idx[b];
			idx[b] = idx[b - 1];
			idx[b - 1] = t;
		}
	const MimeApp *cur = mime_default(kinds[k].types[0]);
	const char *names[MAX_CHOICES];
	int c = 0, sel = -1;
	for (int i = 0; i < m && c < MAX_CHOICES; i++) {
		names[c] = apps[idx[i]]->name;
		choice_id[k][c] = kept(choice_id[k][c], apps[idx[i]]->id);
		if (apps[idx[i]] == cur)
			sel = c;
		c++;
	}
	if (sel < 0 && cur && c < MAX_CHOICES) {   /* (chosen by hand for a type it doesn't list: shown all the same) */
		names[c] = cur->name;
		choice_id[k][c] = kept(choice_id[k][c], cur->id);
		sel = c++;
	}
	if (!c) {
		names[0] = _("(no program installed for these)");
		choice_id[k][0] = kept(choice_id[k][0], NULL);
		c = 1;
		sel = 0;
	}
	nchoices[k] = c;
	ui_set_items(kind_combo[k], names, c);
	kind_combo[k]->value = sel;
	kind_combo[k]->disabled = !choice_id[k][0];
	was_choice[k] = sel;
}

static void fill_terminal(void)
{
	const MimeApp *const *apps;
	int n = mime_apps(&apps), c = 0, sel = 0;
	char chosen[256];
	mime_terminal_id(chosen, sizeof chosen);
	const char *names[MAX_CHOICES];
	names[c] = _("Automatic ($TERMINAL, or Command Prompt)");
	choice_id[NKINDS][c] = kept(choice_id[NKINDS][c], "");
	c++;
	for (int i = 0; i < n && c < MAX_CHOICES; i++) {
		const char *cats = apps[i]->categories;
		if (!strstr(cats, "TerminalEmulator"))
			continue;
		if (!strcmp(apps[i]->id, chosen))
			sel = c;
		names[c] = apps[i]->name;
		choice_id[NKINDS][c] = kept(choice_id[NKINDS][c], apps[i]->id);
		c++;
	}
	if (*chosen && !sel && c < MAX_CHOICES) {   /* (chosen, and gone since: kept, said so) */
		static char gone[300];
		snprintf(gone, sizeof gone, _("%s (not installed)"), chosen);
		names[c] = gone;
		choice_id[NKINDS][c] = kept(choice_id[NKINDS][c], NULL);
		sel = c++;
	}
	nchoices[NKINDS] = c;
	ui_set_items(term_combo, names, c);
	term_combo->value = sel;
	was_choice[NKINDS] = sel;
}

/* ---------- Apply ---------- */

static void apply(UiWindow *uw)
{
	(void)uw;
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	const char *t = cmd_edit->text;
	while (*t == ' ')
		t++;
	config_set_bool(c, "view", "hidden", hidden_on->value);
	config_set_bool(c, "view", "reopen", reopen_check->value);   /* (Deskpad keeps the list: src/folders.c) */
	config_set(c, "windows", "command", *t ? t : DEFAULT_COMMAND);
	config_set(c, "windows", "prefix", prefix_edit->text);
	config_set_bool(c, "disks", "automount", automount_check->value);
	int ok = config_save(c, path) == 0;
	config_free(c);
	/* the kinds whose program was changed: set for their types (the browser's all of them; the others, the
	   types the program says it opens, and the first one whatever it says) */
	for (int k = 0; k < NKINDS; k++) {
		int v = kind_combo[k]->value;
		if (v == was_choice[k] || v < 0 || v >= nchoices[k] || !choice_id[k][v])
			continue;
		const MimeApp *a = mime_app(choice_id[k][v]);
		const char *set[16];
		int n = 0;
		for (int i = 0; kinds[k].types[i]; i++)
			if (kinds[k].all || !i || mime_opens(a, kinds[k].types[i]))
				set[n++] = kinds[k].types[i];
		ok = mime_set_default(set, n, choice_id[k][v]) == 0 && ok;
		was_choice[k] = v;
	}
	int v = term_combo->value;
	if (v != was_choice[NKINDS] && v >= 0 && v < nchoices[NKINDS] && choice_id[NKINDS][v]) {
		ok = mime_set_terminal(choice_id[NKINDS][v]) == 0 && ok;
		was_choice[NKINDS] = v;
	}
	if (!ok)
		ui_message(_("Folder Options"), _("Some settings couldn't be saved.\nCheck that ~/.config can be written to."));
	fill_types();
	show_opens();
	ui_deskpad_command("reload");   /* (Deskpad's Start menu terminal follows, and the list of folder windows) */
	if (applied)
		applied();
}

static void use_default(Widget *wd)
{
	(void)wd;
	ui_set_text(cmd_edit, DEFAULT_COMMAND);
	ui_set_text(prefix_edit, "");
	ui_damage(cmd_edit);
	ui_damage(prefix_edit);
	changed(NULL);
}

static void gone(UiWindow *uw)
{
	(void)uw;
	sheet = NULL;
	openwith_close();
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, sheet->tabs, page);
	return w;
}

void folderopts_open(int page, void (*on_applied)(void))
{
	applied = on_applied;
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	mime_reload();   /* (programs installed since: offered too) */
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	const char *const tabs[] = {_("View"), _("File Types"), _("Default Programs"), _("Windows Programs")};
	sheet = ui_sheet(_("Folder Options"), tabs, 4, 460, 470, apply);
	if (!sheet) {
		config_free(c);
		return;
	}
	UiWindow *uw = sheet->win;
	uw->on_destroy = gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);

	/* View */
	int hid = config_bool(c, "view", "hidden", 0);
	on(ui_add(uw, UI_GROUP, px, py, pw, 76, _("Hidden files and folders")), 0);
	hidden_off = on(ui_add(uw, UI_RADIO, px + 12, py + 22, pw - 24, 18, _("Do not show hidden files and folders")), 0);
	hidden_on = on(ui_add(uw, UI_RADIO, px + 12, py + 44, pw - 24, 18, _("Show hidden files and folders")), 0);
	hidden_off->group = hidden_on->group = 1;
	hidden_on->value = hid;
	hidden_off->value = !hid;
	hidden_on->on_change = hidden_off->on_change = changed;
	on(ui_add(uw, UI_LABEL, px, py + 88, pw, 32,
	          _("Hidden files are the ones whose names start with a dot (.): settings, mostly.")), 0);
	on(ui_add(uw, UI_GROUP, px, py + 130, pw, 76, _("Removable disks")), 0);
	automount_check = on(ui_add(uw, UI_CHECK, px + 12, py + 152, pw - 24, 18, _("Mount them when they're plugged in")), 0);
	automount_check->value = config_bool(c, "disks", "automount", 0);
	automount_check->on_change = changed;
	on(ui_add(uw, UI_LABEL, px + 12, py + 174, pw - 24, 30,
	          _("(while an Explorer window is open; they show in My Computer)")), 0);

	const char *again = _("Restore previous folder windows at logon");
	reopen_check = on(ui_add(uw, UI_CHECK, px + 12, py + 220, pw - 24, ui_check_h(again, pw - 24), again), 0);
	reopen_check->value = config_bool(c, "view", "reopen", 0);
	reopen_check->on_change = changed;

	/* File Types */
	on(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Registered file types:")), 1);
	types_list = on(ui_add(uw, UI_LIST, px, py + 20, pw, 230, ""), 1);
	types_list->view = UI_VIEW_DETAILS;
	types_list->full_row = 1;
	const char *const cols[] = {_("Extension"), _("File Type"), _("Opens With")};
	const int widths[] = {72, 210, 150}, right[] = {0, 0, 0};
	ui_list_columns(types_list, cols, widths, right, 3);
	types_list->on_change = type_picked;
	types_list->on_activate = open_with;
	fill_types();
	on(ui_add(uw, UI_GROUP, px, py + 260, pw, 60, _("Details")), 1);
	opens_label = on(ui_add(uw, UI_LABEL, px + 12, py + 284, pw - 24 - 96, 30, ""), 1);
	change_btn = on(ui_add(uw, UI_BUTTON, px + pw - 12 - 86, py + 282, 86, 23, _("Change...")), 1);
	change_btn->on_change = open_with;
	show_opens();
	char example[128];
	int nb = mime_broken(example, sizeof example);
	char bt[300] = "";
	if (nb > 0)
		snprintf(bt, sizeof bt, P_("%d file type opens with a program that's no longer installed (%s).",
		                           "%d file types open with programs that are no longer installed (e.g. %s).", nb), nb, example);
	broken_label = on(ui_add(uw, UI_LABEL, px, py + 330, pw - 96, 30, bt), 1);
	broken_btn = on(ui_add(uw, UI_BUTTON, px + pw - 86, py + 330, 86, 23, _("Clean Up")), 1);
	broken_btn->on_change = clean_broken;
	broken_label->hidden = broken_btn->hidden = nb <= 0;

	/* Default Programs */
	on(ui_add(uw, UI_LABEL, px, py, pw, 30, _("The program that opens each kind of file, in Explorer and in every other "
	                                          "program that asks (saved in ~/.config/mimeapps.list).")), 2);
	int y = py + 38, col = 150;
	if (ui_text_w(_("Automatic ($TERMINAL, or Command Prompt)"), 0) + 24 > pw - 154) {
		/* (the combo boxes nearer their labels where the terminal's first choice needs the room) */
		col = ui_text_w(_("Terminal"), 0) + 8;
		for (int k = 0; k < NKINDS; k++)
			col = ui_text_w(_(kinds[k].label), 0) + 8 > col ? ui_text_w(_(kinds[k].label), 0) + 8 : col;
		col = col < 150 ? col : 150;
	}
	for (int k = 0; k < NKINDS; k++, y += 26) {
		Widget *l = on(ui_add(uw, UI_LABEL, px, y + 3, col, 16, _(kinds[k].label)), 2);
		(void)l;
		kind_combo[k] = on(ui_add(uw, UI_COMBO, px + col + 4, y, pw - col - 4, 21, ""), 2);
		kind_combo[k]->on_change = changed;
		fill_kind(k);
	}
	on(ui_add(uw, UI_LABEL, px, y + 3, col, 16, _("Terminal")), 2);
	term_combo = on(ui_add(uw, UI_COMBO, px + col + 4, y, pw - col - 4, 21, ""), 2);
	term_combo->on_change = changed;
	fill_terminal();

	/* Windows Programs */
	on(ui_add(uw, UI_LABEL, px, py, pw, 46,
	          _("Windows programs (.exe), installers (.msi) and batch files (.bat) are run through Wine. "
	            "They start in their own folder, where they look for their files.")), 3);
	on(ui_add(uw, UI_GROUP, px, py + 56, pw, 196, _("Run them with")), 3);
	on(ui_add(uw, UI_LABEL, px + 12, py + 78, pw - 24, 16, _("Command:")), 3);
	cmd_edit = on(ui_add(uw, UI_EDIT, px + 12, py + 96, pw - 24, 21, config_get(c, "windows", "command", DEFAULT_COMMAND)), 3);
	cmd_edit->on_change = changed;
	on(ui_add(uw, UI_LABEL, px + 12, py + 120, pw - 24, 30,
	          _("For example: wine, umu-run (Proton), or a Wine of your own with its full path.")), 3);
	on(ui_add(uw, UI_LABEL, px + 12, py + 156, pw - 24, 16, _("Wine prefix (WINEPREFIX):")), 3);
	prefix_edit = on(ui_add(uw, UI_EDIT, px + 12, py + 174, pw - 24, 21, config_get(c, "windows", "prefix", "")), 3);
	prefix_edit->on_change = changed;
	on(ui_add(uw, UI_LABEL, px + 12, py + 198, pw - 24, 16, _("Empty: Wine's own (~/.wine).")), 3);
	int dw = ui_text_w(_("Restore Defaults"), 0) + 16;
	dw = dw < 110 ? 110 : dw;
	Widget *def = on(ui_add(uw, UI_BUTTON, px + pw - 12 - dw, py + 220, dw, 23, _("Restore Defaults")), 3);
	def->on_change = use_default;
	config_free(c);

	if (page > 0 && page < 4)
		sheet->tabs->value = page;
	uw->focus = sheet->tabs;
	ui_show(uw);
}
