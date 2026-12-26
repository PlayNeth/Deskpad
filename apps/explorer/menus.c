/* The Explorer window's menus: the menu bar, the list's and the Folders bar's context menus, and what each
 * item does. */
#include "window.h"
#include "folderopts.h"
#include "openwith.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>

#define MI(l, i, d) {.label = l, .id = i, .disabled = d}
#define MB(l, i, d) {.label = l, .id = i, .disabled = d, .bold = 1}
#define MR(l, i, c) {.label = l, .id = i, .checked = c, .radio = 1}
#define MC(l, i, c) {.label = l, .id = i, .checked = c}
#define SEP {.separator = 1}
#define VIEW_ITEMS MR(_("Large Icons"), M_V_ICONS, view == UI_VIEW_ICONS), MR(_("Small Icons"), M_V_SMALL, view == UI_VIEW_SMALL), \
                   MR(_("List"), M_V_LIST, view == UI_VIEW_LIST), MR(_("Details"), M_V_DETAILS, view == UI_VIEW_DETAILS), \
                   MR(_("Thumbnails"), M_V_THUMBS, view == UI_VIEW_THUMBS)
static void tree_action(int id);

/* ---------- menus ---------- */


/* hidden files shown or not (View > Hidden Files, Ctrl+H, Folder Options) */
static void hidden_set(int on)
{
	if (on == show_hidden)
		return;
	show_hidden = on;
	save_prefs();
	tree_set_hidden(show_hidden);
	load(1);
}

/* Folder Options applied: its settings read again (it saved them) */
static void options_applied(void)
{
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	int hid = config_bool(c, "view", "hidden", show_hidden);
	config_free(c);
	options_load();
	hidden_set(hid);
	load(1);   /* (which program opens a file shows in its Type column's neighbours: read again) */
}

/* Open With: the programs for the selected files' type (the one set first), then Choose Program... */
#define MAX_WITH 12
static UiMenuItem with_items[MAX_WITH + 2];
static char with_ids[MAX_WITH][256], with_names[MAX_WITH][256], with_type[256];
static int nwith;

static int dirs_any(const int *sel, int n)
{
	for (int i = 0; i < n; i++)
		if (ents[sel[i]].dir)
			return 1;
	return 0;
}

static int with_menu(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	nwith = 0;
	if (n < 1)
		return 0;
	snprintf(with_type, sizeof with_type, "%s", ents[sel[0]].type ? ents[sel[0]].type : "application/octet-stream");
	const MimeApp *const *apps, *def = mime_default(with_type);
	int na = mime_apps(&apps);
	if (def) {
		snprintf(with_ids[nwith], sizeof with_ids[0], "%s", def->id);
		snprintf(with_names[nwith++], sizeof with_names[0], "%s", def->name);
	}
	for (int i = 0; i < na && nwith < MAX_WITH; i++)
		if (apps[i] != def && mime_opens(apps[i], with_type)) {
			snprintf(with_ids[nwith], sizeof with_ids[0], "%s", apps[i]->id);
			snprintf(with_names[nwith++], sizeof with_names[0], "%s", apps[i]->name);
		}
	int k = 0;
	for (int i = 0; i < nwith; i++)
		with_items[k++] = (UiMenuItem){.label = with_names[i], .id = M_OPENWITH + i, .bold = i == 0 && def};
	if (nwith)
		with_items[k++] = (UiMenuItem){.separator = 1};
	with_items[k++] = (UiMenuItem){.label = _("Choose Program..."), .id = M_CHOOSE};
	return k;
}

/* the selected files with a program (id), or (NULL) the Open With dialog */
static void open_with(const char *id)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), k = 0;
	char *files[256];   /* (as many as a program is given at once) */
	for (int i = 0; i < n && k < 256; i++) {
		char p[PATH_MAX];
		if (!ents[sel[i]].dir && (path_of(sel[i], p, sizeof p), (files[k] = strdup(p))))
			k++;
	}
	const MimeApp *a = id ? mime_app(id) : NULL;
	if (k && !id)
		openwith_open(with_type, (const char *const *)files, k, NULL);
	else if (k && a && mime_launch(a, (const char *const *)files, k) != 0) {
		char msg[600];
		snprintf(msg, sizeof msg, _("%s couldn't be started: its command isn't installed."), a->name);
		ui_message(_("Explorer"), msg);
	}
	for (int i = 0; i < k; i++)
		free(files[i]);
}

/* a launcher copied (small: in one go), keeping whether it's trusted (its x bit) */
static int copy_launcher(const char *from, const char *to)
{
	struct stat st;
	FILE *in = fopen(from, "r");
	if (!in || fstat(fileno(in), &st) != 0 || st.st_size > 1 << 20) {
		if (in)
			fclose(in);
		return -1;
	}
	int fd = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, st.st_mode & 0777);
	FILE *out = fd >= 0 ? fdopen(fd, "w") : NULL;
	char buf[8192];
	size_t n;
	int ok = out != NULL;
	while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
		ok = fwrite(buf, 1, n, out) == n;
	fclose(in);
	if (out)
		ok &= fclose(out) == 0;
	else if (fd >= 0)
		close(fd);
	if (!ok && fd >= 0)
		unlink(to);
	return ok ? 0 : -1;
}

/* Send To > Desktop (create shortcut): a shortcut to each selected item on the desktop. A launcher is copied
   (a link to it would show as the file, not as the program); anything else gets "Shortcut to X" */
static void send_to_desktop(void)
{
	char desk[PATH_MAX];
	if (!config_user_dir("DESKTOP", "Desktop", desk, sizeof desk))
		return;
	mkdir(desk, 0755);
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), failed = 0;
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX], name[NAME_MAX + 1], want[NAME_MAX + 1], to[PATH_MAX + NAME_MAX + 2];
		path_of(sel[i], p, sizeof p);
		if (!*p)
			continue;
		if (launcher_is(p)) {
			fs_unique(desk, ents[sel[i]].name, 0, name, sizeof name);
			snprintf(to, sizeof to, "%s/%s", desk, name);
			failed |= copy_launcher(p, to) != 0;
		} else {
			snprintf(want, sizeof want, _("Shortcut to %s"), ents[sel[i]].name);
			fs_unique(desk, want, 0, name, sizeof name);
			snprintf(to, sizeof to, "%s/%s", desk, name);
			failed |= symlink(p, to) != 0;
		}
	}
	if (failed)
		ui_message(_("Explorer"), _("The shortcut couldn't be made."));
}

void copy_quoted(char *const *v, int n)
{
	size_t cap = 1, len = 0;
	for (int i = 0; i < n; i++)
		cap += strlen(v[i]) + 3;   /* (the quotes, and the line's end) */
	char *buf = malloc(cap);
	if (!buf)
		return;
	for (int i = 0; i < n; i++)
		len += (size_t)snprintf(buf + len, cap - len, "%s\"%s\"", i ? "\n" : "", v[i]);
	if (len)
		ui_clip_copy_text(buf);
	free(buf);
}

static void do_copy_path(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), k = 0;
	char **v = n ? calloc((size_t)n, sizeof *v) : NULL;
	if (!v)
		return;
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX];
		path_of(sel[i], p, sizeof p);
		if ((v[k] = strdup(p)))
			k++;
	}
	copy_quoted(v, k);
	while (k)
		free(v[--k]);
	free(v);
}

static void net_mounted(const char *path)
{
	if (path && *path)
		navigate(path, 1);
}

static void invert_selection(void)
{
	for (int i = 0; list->sel && i < nents; i++)
		list->sel[i] = !list->sel[i];
	update_status();
	ui_damage(list);
	ui_damage(toolbar);
}

/* View > Large Icons and the others */
static void set_view(int id)
{
	int was = view;
	view = id == M_V_ICONS ? UI_VIEW_ICONS : id == M_V_SMALL ? UI_VIEW_SMALL : id == M_V_LIST ? UI_VIEW_LIST
	     : id == M_V_DETAILS ? UI_VIEW_DETAILS : UI_VIEW_THUMBS;
	list->view = view;
	list->scroll = list->hscroll = 0;
	if (shows_thumbs(was) != shows_thumbs(view))
		thumb_icons();   /* (the pictures in place of the icons, or back) */
	ui_list_show(list, list->value);
	views_store(in_computer || in_search ? "" : cwd);
	save_prefs();
	ui_redraw(win);
}

/* by that column; the same one again: the other way round */
static void sort_by_column(int id)
{
	int by = id - M_S_NAME;
	sort_desc = by == sort_by ? !sort_desc : 0;
	sort_by = by;
	views_store(in_computer || in_search ? "" : cwd);
	save_prefs();
	load(1);
}

static void toggle_pane(void)
{
	show_pane = !show_pane;
	save_prefs();
	layout(win);
	ui_redraw(win);
}

static void toggle_folders(void)
{
	show_tree = !show_tree;
	if (show_tree)
		tree_show_path(cwd);
	save_prefs();
	layout(win);
	ui_redraw(win);
}

static void refresh(void)
{
	if (in_quick)
		quick_show();
	else if (in_search)
		search_go();   /* (found again: what's changed since) */
	else {
		if (in_computer) {
			disks_refresh();
			imaging_refresh();
		}
		load(1);
	}
}

static void go_home(void)
{
	char home[PATH_MAX];
	snprintf(home, sizeof home, "%s", getenv("HOME") ? getenv("HOME") : "/");
	navigate(home, 1);
}

static void go_trash(void)
{
	char t[PATH_MAX - 8];
	fs_trash_dir(t, sizeof t);
	char files[PATH_MAX];
	snprintf(files, sizeof files, "%s/files", t);
	navigate(files, 1);   /* (made there if it isn't yet) */
}

static void open_terminal(void)
{
	if (in_computer)
		return;
	char t[1024];   /* (Default Programs' terminal: a command line, read by the shell) */
	mime_terminal(t, sizeof t);
	char *argv[] = {"/bin/sh", "-c", t, NULL};
	explorer_launch(argv, cwd);
}

/* the archiver, on the selected items */
static void archive_selected(int id)
{
	char **v;
	int n = selected_paths(&v);
	archive_run(id == M_EXTRACT_HERE ? "--extract-here" : id == M_EXTRACT_TO ? "--extract-to" : id == M_SCAN ? "--scan"
	                                                                                               : "--add", v, n);
	xsel_free_paths(v, n);
}

/* the selected pictures, on the desktop: one as its picture, or all of them in its slide show */
static void pictures_selected(int id)
{
	char **v;
	int n = selected_paths(&v);
	if (id == M_WALLPAPER && n == 1)
		picture_to_desktop(v[0]);
	else if (id == M_SLIDESHOW)
		pictures_to_show(v, n);
	xsel_free_paths(v, n);
}

/* the selected folders, each in a tab of its own */
static void open_in_tabs(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	for (int i = n - 1; i >= 0; i--)   /* (backwards: each goes right after the shown one) */
		list_middle(list, sel[i]);
}

static void open_file_location(void)
{
	int sel[2];
	if (selected(sel, 2) == 1)
		open_location(sel[0]);
}

/* Disk Management, its Format dialog open for the disk */
static void format_volume(void)
{
	int sel[2];
	const Volume *v = selected(sel, 2) == 1 ? volume_of(sel[0]) : NULL;
	if (v && !v->mtp) {
		char *argv[] = {"deskpad-disks", "--format", (char *)v->obj, NULL};
		explorer_launch(argv, NULL);
	}
}

void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_NEWFOLDER: new_folder(); break;
	case M_NEWTEXT: new_file(NULL); break;
	case M_OPEN: open_selected(); break;
	case M_DELETE: do_delete(0); break;
	case M_DELETE_FOREVER: do_delete(1); break;
	case M_RENAME: rename_selected(); break;
	case M_PROPS: show_properties(); break;
	case M_CLOSE: close_window(); break;
	case M_UNDO: undo_do(); break;
	case M_CUT: do_cut_copy(1); break;
	case M_COPY: do_cut_copy(0); break;
	case M_COPY_PATH: do_copy_path(); break;
	case M_PASTE: do_paste(); break;
	case M_SELALL: ui_list_select_all(list, 1); update_status(); ui_damage(list); ui_damage(toolbar); break;
	case M_INVERT: invert_selection(); break;
	case M_V_ICONS: case M_V_SMALL: case M_V_LIST: case M_V_DETAILS: case M_V_THUMBS: set_view(id); break;
	case M_S_NAME: case M_S_SIZE: case M_S_TYPE: case M_S_DATE: sort_by_column(id); break;
	case M_HIDDEN: hidden_set(!show_hidden); break;
	case M_PANE: toggle_pane(); break;
	case M_FOLDERS: toggle_folders(); break;
	case M_REFRESH: refresh(); break;
	case M_BACK: go_back(); break;
	case M_FWD: go_forward(); break;
	case M_UP: go_up(); break;
	case M_HOME: go_home(); break;
	case M_TRASH: go_trash(); break;
	case M_MAP_DRIVE: network_open_dialog(win, net_mounted); break;
	case M_TERMINAL: open_terminal(); break;
	case M_RESTORE: restore_selected(); break;
	case M_SEND_DESKTOP: send_to_desktop(); break;
	case M_EXTRACT_HERE: case M_EXTRACT_TO: case M_SCAN: case M_ARCHIVE: archive_selected(id); break;
	case M_WALLPAPER: case M_SLIDESHOW: pictures_selected(id); break;
	case M_OPTIONS: folderopts_open(0, options_applied); break;
	case M_NEWTAB: tab_open(cwd, 1); break;
	case M_COMPUTER: navigate(COMPUTER, 1); break;
	case M_UNMOUNT: volume_action(DISK_UNMOUNT); break;
	case M_EJECT: volume_action(DISK_EJECT); break;
	case M_POWEROFF: volume_action(DISK_POWEROFF); break;
	case M_CLOSETAB: tab_close(cur); break;
	case M_TAB_CLOSE: tab_menu_close(); break;
	case M_REOPENTAB: tab_reopen(); break;
	case M_OPENTAB: open_in_tabs(); break;
	case M_EMPTY: empty_trash(); break;
	case M_PIN: case M_UNPIN: tree_pin(pin_target, id == M_PIN); break;
	case M_LOCATION: open_file_location(); break;
	case M_FORMAT: format_volume(); break;
	case M_T_OPEN: case M_T_TAB: case M_T_WINDOW: case M_T_PROPS: case M_T_UNMOUNT: case M_T_EJECT: case M_T_POWEROFF:
	case M_T_FORMAT:
		tree_action(id);
		break;
	case M_ABOUT:
		ui_message(_("About Explorer"), _("Deskpad Explorer\n\nPart of Deskpad, the Windows 2000-style desktop."));
		break;
	default:
		if (id >= M_TEMPLATE && id < M_TEMPLATE + ntmpl)
			new_file(tmpl_path[id - M_TEMPLATE]);
		else if (id == M_CHOOSE || (id >= M_OPENWITH && id < M_OPENWITH + nwith))
			open_with(id == M_CHOOSE ? NULL : with_ids[id - M_OPENWITH]);
	}
}

void views_menu(int x_root, int y_root)
{
	UiMenuItem items[] = {VIEW_ITEMS};
	ui_menu(win, items, (int)(sizeof items / sizeof *items), x_root, y_root, menu_chosen);
}

#define OPEN_MENU(m) ui_menubar_open(wd, m, (int)(sizeof m / sizeof *m), menu_chosen)

void menubar_clicked(Widget *wd)
{
	int s2[2], n = selected(s2, 2), any = n > 0;
	int paste = can_paste();
	switch (wd->value) {
	case 0:
		if (in_computer) {
			int sel[2], one1 = selected(sel, 2) == 1;
			const Volume *v = one1 ? volume_of(sel[0]) : NULL;
			const Imager *im = one1 ? imager_of(sel[0]) : NULL;
			UiMenuItem m[] = {MB(im ? (im->camera ? _("Get Pictures") : _("Scan")) : _("Open"), M_OPEN, !im && (!v || v->empty)), MI(_("Open in New Tab"), M_OPENTAB, !v || !*v->mount), SEP,
			                  MI(_("Unmount"), M_UNMOUNT, !v || !*v->mount || v->system),
			                  MI(_("Eject"), M_EJECT, !v || !v->ejectable),
			                  MI(_("Safely Remove"), M_POWEROFF, !v || !v->can_poweroff), SEP,
			                  MI(_("New Tab"), M_NEWTAB, 0), MI(_("Close Tab"), M_CLOSETAB, ntabs < 2), MI(_("Close"), M_CLOSE, 0)};
			OPEN_MENU(m);
		} else if (in_trash) {
			UiMenuItem m[] = {MB(_("Restore"), M_RESTORE, !any), MI(_("Delete"), M_DELETE, !any), SEP,
			                  MI(_("Empty Trash"), M_EMPTY, !nents), SEP, MI(_("Properties"), M_PROPS, 0), SEP,
			                  MI(_("Close Tab"), M_CLOSETAB, ntabs < 2), MI(_("Close"), M_CLOSE, 0)};
			OPEN_MENU(m);
		} else {
			UiMenuItem m[] = {{.label = _("New"), .sub = new_items, .nsub = new_menu(), .disabled = in_search}, MI(_("New Tab"), M_NEWTAB, 0), SEP,
			                  MB(_("Open"), M_OPEN, !any), SEP,
			                  MI(_("Delete"), M_DELETE, !any), MI(_("Rename"), M_RENAME, !any), MI(_("Properties"), M_PROPS, 0),
			                  SEP, MI(_("Close Tab"), M_CLOSETAB, ntabs < 2), MI(_("Close"), M_CLOSE, 0)};
			OPEN_MENU(m);
		}
		break;
	case 1: {
		const char *undo = undo_label();
		UiMenuItem m[] = {MI(undo ? undo : _("Undo"), M_UNDO, !undo), SEP,
		                  MI(_("Cut"), M_CUT, !any), MI(_("Copy"), M_COPY, !any), MI(_("Paste"), M_PASTE, !paste), SEP,
		                  MI(_("Select All"), M_SELALL, !nents), MI(_("Invert Selection"), M_INVERT, !nents)};
		OPEN_MENU(m);
		break;
	}
	case 2: {
		UiMenuItem m[] = {VIEW_ITEMS, SEP,
		                  MR(_("Arrange by Name"), M_S_NAME, sort_by == SORT_NAME), MR(_("Arrange by Size"), M_S_SIZE, sort_by == SORT_SIZE),
		                  MR(_("Arrange by Type"), M_S_TYPE, sort_by == SORT_TYPE), MR(_("Arrange by Date"), M_S_DATE, sort_by == SORT_DATE),
		                  SEP, MC(_("Hidden Files"), M_HIDDEN, show_hidden), MC(_("Folders"), M_FOLDERS, show_tree), MC(_("Details Pane"), M_PANE, show_pane),
		                  SEP, MI(_("Refresh"), M_REFRESH, 0)};
		OPEN_MENU(m);
		break;
	}
	case 3: {
		UiMenuItem m[] = {MI(_("Back"), M_BACK, !nback), MI(_("Forward"), M_FWD, !nfwd), MI(_("Up One Level"), M_UP, !tb_enabled(TB_UP)),
		                  SEP, MI(_("Home Folder"), M_HOME, 0), MI(_("My Computer"), M_COMPUTER, 0), MI(_("Trash"), M_TRASH, 0)};
		OPEN_MENU(m);
		break;
	}
	case 4: {
		UiMenuItem m[] = {MI(_("Map Network Drive..."), M_MAP_DRIVE, 0), SEP,
		                  MI(_("Open Terminal Here"), M_TERMINAL, 0), SEP, MI(_("Folder Options..."), M_OPTIONS, 0)};
		OPEN_MENU(m);
		break;
	}
	case 5: {
		UiMenuItem m[] = {MI(_("About Explorer"), M_ABOUT, 0)};
		OPEN_MENU(m);
		break;
	}
	}
}

void list_context(Widget *wd, int item, int x_root, int y_root)
{
	int paste = can_paste();
	if (in_computer) {
		const Volume *v = item >= 0 ? volume_of(item) : NULL;
		const Imager *im = item >= 0 ? imager_of(item) : NULL;
		if (im) {   /* (a scanner or a camera: what the wizard does with it, and nothing else) */
			UiMenuItem m[] = {MB(im->camera ? _("Get Pictures") : _("Scan"), M_OPEN, 0)};
			ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
		} else if (v) {
			UiMenuItem m[] = {MB(_("Open"), M_OPEN, v->empty), MI(_("Open in New Tab"), M_OPENTAB, !*v->mount), SEP,
			                  MI(_("Format..."), M_FORMAT, v->system || v->optical || v->empty || v->mtp), SEP,
			                  MI(_("Unmount"), M_UNMOUNT, !*v->mount || v->system), MI(_("Eject"), M_EJECT, !v->ejectable),
			                  MI(_("Safely Remove"), M_POWEROFF, !v->can_poweroff), SEP, MI(_("Properties"), M_PROPS, 0)};
			ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
		} else {
			UiMenuItem m[] = {VIEW_ITEMS, SEP, MI(_("Refresh"), M_REFRESH, 0)};
			ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
		}
		return;
	}
	if (in_trash) {
		UiMenuItem t[] = {MB(_("Restore"), M_RESTORE, item < 0), SEP, MI(_("Delete"), M_DELETE, item < 0), SEP,
		                  MI(_("Empty Trash"), M_EMPTY, !nents), SEP, MI(_("Properties"), M_PROPS, 0)};
		ui_menu(wd->win, t, (int)(sizeof t / sizeof *t), x_root, y_root, menu_chosen);
		return;
	}
	if (item >= 0 && (ui_context_mods() & ShiftMask)) {
		if (wd->multi && wd->sel)
			memset(wd->sel, 0, (size_t)wd->nitems);
		wd->value = -1;
		ui_damage(wd);
		item = -1;
	}
	if (item >= 0) {
		int sel[MAX_SEL], n = selected(sel, MAX_SEL), one = n == 1, dirs = n > 0;
		for (int i = 0; i < n; i++)
			dirs &= ents[sel[i]].dir;
		int files = n > 0 && !dirs_any(sel, n), nw = files ? with_menu() : 0;
		static UiMenuItem send[1];
		send[0] = (UiMenuItem){.label = _("Desktop (create shortcut)"), .id = M_SEND_DESKTOP};
		int arcs = files, pics = files;   /* (archives alone: Extract; anything: Add to Archive; pictures alone: onto the desktop) */
		for (int i = 0; i < n; i++)
			arcs &= archive_is(ents[sel[i]].name), pics &= picture_is(ents[sel[i]].name);
		UiMenuItem m[26];
		int k = 0;
		m[k++] = (UiMenuItem)MB(_("Open"), M_OPEN, 0);
		if (in_search && one)
			m[k++] = (UiMenuItem)MI(_("Open File Location"), M_LOCATION, 0);
		m[k++] = dirs ? (UiMenuItem)MI(_("Open in New Tab"), M_OPENTAB, 0) :
		         (UiMenuItem){.label = _("Open With"), .sub = with_items, .nsub = nw, .disabled = !files};
		if (one && dirs) {   /* (a folder: to Quick access, or off it) */
			path_of(sel[0], pin_target, sizeof pin_target);
			int pinned = tree_pinned(pin_target);
			m[k++] = (UiMenuItem)MI(pinned ? _("Unpin from Quick access") : _("Pin to Quick access"), pinned ? M_UNPIN : M_PIN, 0);
		}
		if (pics && one)
			m[k++] = (UiMenuItem)MI(_("Set as Desktop Background"), M_WALLPAPER, 0);
		if (pics)
			m[k++] = (UiMenuItem)MI(_("Add to Slide Show"), M_SLIDESHOW, 0);
		m[k++] = (UiMenuItem)SEP;
		if (arcs) {
			m[k++] = (UiMenuItem)MI(_("Extract Here"), M_EXTRACT_HERE, 0);
			m[k++] = (UiMenuItem)MI(_("Extract To..."), M_EXTRACT_TO, 0);
		}
		m[k++] = (UiMenuItem)MI(_("Add to Archive..."), M_ARCHIVE, 0);
		m[k++] = (UiMenuItem)MI(_("Scan for Viruses"), M_SCAN, 0);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem){.label = _("Send To"), .sub = send, .nsub = 1};
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Cut"), M_CUT, 0);
		m[k++] = (UiMenuItem)MI(_("Copy"), M_COPY, 0);
		m[k++] = (UiMenuItem)MI(_("Copy as path"), M_COPY_PATH, 0);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Delete"), M_DELETE, 0);
		m[k++] = (UiMenuItem)MI(_("Rename"), M_RENAME, 0);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Properties"), M_PROPS, 0);
		ui_menu(wd->win, m, k, x_root, y_root, menu_chosen);
	} else if (in_search) {   /* (results: nothing's made or pasted among them) */
		UiMenuItem m[] = {VIEW_ITEMS, SEP, MI(_("Refresh"), M_REFRESH, 0)};
		ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
	} else {
		UiMenuItem m[] = {VIEW_ITEMS, SEP, MI(_("Refresh"), M_REFRESH, 0), SEP, MI(_("Paste"), M_PASTE, !paste),
		                  {.label = _("New"), .sub = new_items, .nsub = new_menu()}, SEP,
		                  MI(_("Open Terminal Here"), M_TERMINAL, 0), SEP,
		                  MI(_("Properties"), M_PROPS, 0)};
		ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
	}
}

/* ---------- the Folders bar's menu ---------- */

/* what was right-clicked in it, as Windows 10's navigation pane offers: Quick access's folders (pinned and
   unpinned), a folder's tab or window, a disk's unmounting and ejecting, the Trash emptied */
static char tctx_path[PATH_MAX];
static int tctx_kind;

static const Volume *tree_volume(const char *path)
{
	const Volume *v;
	int n = disks_list(&v);
	for (int i = 0; i < n; i++)
		if ((!strncmp(path, "disk:", 5) && !strcmp(v[i].obj, path + 5)) || (*v[i].mount && !strcmp(v[i].mount, path)))
			return &v[i];
	return NULL;
}

void tree_context(const char *path, int kind, int x_root, int y_root)
{
	snprintf(tctx_path, sizeof tctx_path, "%s", path);
	tctx_kind = kind;
	UiMenuItem m[16];
	int k = 0;
	if (kind == TREE_QUICK) {   /* (its view: the folders, and what was opened lately) */
		m[k++] = (UiMenuItem)MB(_("Open"), M_T_OPEN, 0);
		ui_menu(win, m, k, x_root, y_root, menu_chosen);
		return;
	}
	if (kind == TREE_TRASH) {
		m[k++] = (UiMenuItem)MB(_("Open"), M_T_OPEN, 0);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Empty Trash"), M_EMPTY, !tree_trash_check());
		ui_menu(win, m, k, x_root, y_root, menu_chosen);
		return;
	}
	const Volume *v = kind == TREE_DRIVE ? tree_volume(path) : NULL;
	int mounted = path[0] == '/' || kind == TREE_COMPUTER;
	m[k++] = (UiMenuItem)MB(_("Open"), M_T_OPEN, 0);
	m[k++] = (UiMenuItem)MI(_("Open in New Tab"), M_T_TAB, !mounted);
	m[k++] = (UiMenuItem)MI(_("Open in New Window"), M_T_WINDOW, !mounted);
	if (path[0] == '/') {
		snprintf(pin_target, sizeof pin_target, "%s", path);
		int pinned = tree_pinned(path);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(pinned ? _("Unpin from Quick access") : _("Pin to Quick access"), pinned ? M_UNPIN : M_PIN, 0);
	}
	if (v) {
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Format..."), M_T_FORMAT, v->system || v->optical || v->empty || v->mtp);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Unmount"), M_T_UNMOUNT, !*v->mount || v->system);
		m[k++] = (UiMenuItem)MI(_("Eject"), M_T_EJECT, !v->ejectable);
		m[k++] = (UiMenuItem)MI(_("Safely Remove"), M_T_POWEROFF, !v->can_poweroff);
	}
	if (path[0] == '/' || kind == TREE_DRIVE) {
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Properties"), M_T_PROPS, 0);
	}
	ui_menu(win, m, k, x_root, y_root, menu_chosen);
}

static void tree_action(int id)
{
	const char *p = tctx_path;
	switch (id) {
	case M_T_OPEN: tree_picked(p); break;
	case M_T_TAB: tab_open(p, 1); break;
	case M_T_WINDOW: {
		char *argv[] = {"deskpad-explorer", (char *)p, NULL};
		explorer_launch(argv, NULL);
		break;
	}
	case M_T_PROPS: {
		if (tctx_kind == TREE_DRIVE) {   /* (a disk's own: how full, its tools) */
			drive_properties(p);
			break;
		}
		char *argv[] = {"deskpad-explorer", "--properties", (char *)p, NULL};
		explorer_launch(argv, NULL);
		break;
	}
	case M_T_FORMAT: {
		const Volume *v = tree_volume(p);
		if (v && !v->mtp) {
			char *argv[] = {"deskpad-disks", "--format", (char *)v->obj, NULL};
			explorer_launch(argv, NULL);
		}
		break;
	}
	default: {
		int what = id == M_T_UNMOUNT ? DISK_UNMOUNT : id == M_T_EJECT ? DISK_EJECT : DISK_POWEROFF;
		const Volume *v = tree_volume(p);
		if (!v || disks_do(v, what, disk_done, (void *)(intptr_t)(what | (v->mtp ? 0x100 : 0))) != 0)
			ui_message(_("Explorer"), v && v->mtp ? _("The device couldn't be reached.") : _("The disk couldn't be reached."));
	}
	}
}
