/* The file dialog: renaming in place, New Folder, deleting to the Trash, and picking: opening, saving, the menus
 * and the keys. */
#define _GNU_SOURCE   /* (renameat2) */
#include "browse_internal.h"
#include "config.h"
#include "i18n.h"
#include "util.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---------- inline rename, new folder, and delete to Trash ---------- */

/* a file given another name, never over one that's there */
static int rename_free(const char *from, const char *to)
{
	struct stat st;
	if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
		return 0;
	if ((errno != EINVAL && errno != ENOSYS) || lstat(to, &st) == 0)   /* (a disk that can't be asked so, a network's say: looked first) */
		return -1;
	return rename(from, to);
}

void b_end_rename(int commit)
{
	if (b_rename_idx < 0 || !b_rename)
		return;
	int idx = b_rename_idx;
	b_rename_idx = -1;
	b_rename->hidden = 1;
	b_list->editing = -1;
	if (commit && idx < b_n && !b_ents[idx].path) {
		char nname[512];
		snprintf(nname, sizeof nname, "%s", b_rename->text);
		/* trim whitespace */
		char *s = nname;
		while (*s == ' ')
			s++;
		size_t l = strlen(s);
		while (l && s[l - 1] == ' ')
			s[--l] = 0;
		if (*s && !strchr(s, '/') && strcmp(s, ".") && strcmp(s, "..") && strcmp(s, b_ents[idx].name)) {
			char oldp[2048], newp[2048];
			b_entry_full_path(idx, oldp, sizeof oldp);
			snprintf(newp, sizeof newp, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", s);
			if (rename_free(oldp, newp) != 0)
				ui_message(_("Rename"), _("Couldn't rename the item. A file with that name may already exist."));
			else {
				b_browse_fill(s);
				b_win->focus = b_list;
				return;
			}
		}
	}
	b_win->focus = b_list;
	ui_redraw(b_win);
}

void b_rename_enter(Widget *w)
{
	(void)w;
	b_end_rename(1);
}

void b_rename_escape(Widget *w)
{
	(void)w;
	b_end_rename(0);
}

void b_rename_blur(Widget *w)
{
	(void)w;
	b_end_rename(1);
}

static void start_rename(int idx)
{
	if (idx < 0 || idx >= b_n || b_ents[idx].path || !b_rename)
		return;
	b_list->value = idx;
	ui_list_show(b_list, idx);
	int rx, ry, rw, rh;
	if (!ui_list_item_rect(b_list, idx, &rx, &ry, &rw, &rh))
		return;
	if (rw < 140)
		rw = 140;
	if (rx + rw > b_list->x + b_list->w - UI_SCROLL_W - 2)
		rw = b_list->x + b_list->w - UI_SCROLL_W - 2 - rx;
	if (rw < 60)
		rw = 60;
	b_rename->x = rx;
	b_rename->y = ry - 2;
	b_rename->w = rw;
	b_rename->h = rh + 4 < 21 ? 21 : rh + 4;
	ui_set_text(b_rename, b_ents[idx].name);
	b_rename->hidden = 0;
	b_rename_idx = idx;
	b_list->editing = idx;
	b_win->focus = b_rename;
	const char *dot = !b_ents[idx].dir ? strrchr(b_ents[idx].name, '.') : NULL;
	if (dot && dot != b_ents[idx].name)
		ui_edit_select(b_rename, 0, (int)(dot - b_ents[idx].name));
	else
		b_rename->all_selected = 1;
	ui_redraw(b_win);
}

void b_create_new_folder(void)
{
	if (!strcmp(b_dir, COMPUTER_DIR))
		return;
	const char *base = _("New Folder");
	char name[256], path[2048];
	snprintf(name, sizeof name, "%s", base);
	snprintf(path, sizeof path, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", name);
	struct stat st;
	for (int k = 2; stat(path, &st) == 0 && k < 1000; k++) {
		snprintf(name, sizeof name, "%s (%d)", base, k);
		snprintf(path, sizeof path, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", name);
	}
	if (mkdir(path, 0755) != 0) {
		ui_message(_("New Folder"), _("Couldn't create the folder here."));
		return;
	}
	b_browse_fill(name);
	if (b_list->value >= 0)
		start_rename(b_list->value);
}

/* a folder that's there or can be made, the user's own (or root's, on a disk mounted without our uid), and no link: what's
   thrown away isn't sent somewhere else */
static int own_dir(const char *p)
{
	struct stat st;
	if (mkdir(p, 0700) != 0 && errno != EEXIST)
		return 0;
	return lstat(p, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_uid == getuid() || st.st_uid == 0) && access(p, W_OK | X_OK) == 0;
}

/* the Trash of the disk a file's on (abs: its whole path), at the top of it: .Trash/UID, where the administrator made
   .Trash, else .Trash-UID; top: how much of the path the disk's top is. 0 when there is one */
static int disk_trash(const char *abs, dev_t dev, char *out, size_t n, size_t *top)
{
	char p[2048];
	struct stat st;
	snprintf(p, sizeof p, "%s", abs);
	size_t len = 0;
	for (char *sl; (sl = strrchr(p, '/'));) {   /* (up to the last folder that's still on it) */
		*sl = 0;
		if (stat(*p ? p : "/", &st) != 0 || st.st_dev != dev)
			break;
		len = (size_t)(sl - p);
		if (!len)
			break;
	}
	*top = len;
	snprintf(out, n, "%.*s/.Trash", (int)len, abs);
	if (lstat(out, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX)) {
		snprintf(out, n, "%.*s/.Trash/%u", (int)len, abs, (unsigned)getuid());
		if (own_dir(out))
			return 0;
	}
	snprintf(out, n, "%.*s/.Trash-%u", (int)len, abs, (unsigned)getuid());
	return own_dir(out) ? 0 : -1;
}

int file_trash(const char *path)
{
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	char dir[2048], real[PATH_MAX], abs[2048], trash[2200], sub[2300];
	struct stat st, ts;
	/* (its whole path: the folder's links undone, a link itself kept as the link it is) */
	const char *base = path_name(path);
	snprintf(dir, sizeof dir, "%.*s", (int)(base - path), path);
	if (!realpath(*dir ? dir : ".", real) ||
	    snprintf(abs, sizeof abs, "%s/%s", strcmp(real, "/") ? real : "", base) >= (int)sizeof abs || lstat(abs, &st) != 0)
		return -1;
	if (dh && *dh)
		snprintf(trash, sizeof trash, "%s/Trash", dh);
	else if (home && *home)
		snprintf(trash, sizeof trash, "%s/.local/share/Trash", home);
	else
		return -1;
	size_t top = 0;   /* (what the note of where it was leaves out: on another disk, it's from its top) */
	if (config_make_dirs(trash, 0700, 0700) != 0)
		return -1;
	if (stat(trash, &ts) != 0 || ts.st_dev != st.st_dev) {
		if (disk_trash(abs, st.st_dev, trash, sizeof trash, &top) != 0)
			return -1;
		top++;
	}
	snprintf(sub, sizeof sub, "%s/files", trash);
	int ok = own_dir(sub);
	snprintf(sub, sizeof sub, "%s/info", trash);
	if (!ok || !own_dir(sub))
		return -1;
	/* a name free in both folders: the note's made first, and only if there's none, which claims it */
	char dst[2600], info[2600];
	int fd = -1;
	for (int k = 0; k < 1000 && fd < 0; k++) {
		char num[16] = "";
		if (k)
			snprintf(num, sizeof num, ".%d", k);
		snprintf(dst, sizeof dst, "%s/files/%s%s", trash, base, num);
		snprintf(info, sizeof info, "%s/info/%s%s.trashinfo", trash, base, num);
		if (lstat(dst, &ts) == 0)
			continue;
		if ((fd = open(info, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0 && errno != EEXIST)
			return -1;
	}
	FILE *fp = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (!fp)
		return -1;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	char dt[32];
	strftime(dt, sizeof dt, "%Y-%m-%dT%H:%M:%S", &tm);
	fprintf(fp, "[Trash Info]\nPath=");
	for (const unsigned char *p = (const unsigned char *)abs + top; *p; p++) {
		if (isalnum(*p) || strchr("/-_.~", *p))
			fputc(*p, fp);
		else
			fprintf(fp, "%%%02X", *p);
	}
	fprintf(fp, "\nDeletionDate=%s\n", dt);
	int bad = ferror(fp);
	if ((fclose(fp) | bad) == 0 && rename(abs, dst) == 0)
		return 0;
	int err = errno;
	unlink(info);
	errno = err;
	return -1;
}

static void delete_answered(int yes, void *arg)
{
	(void)arg;
	if (!yes || !b_win || !*b_del_path)
		return;
	if (file_trash(b_del_path) != 0)
		ui_message(_("Delete"), _("Couldn't delete the selected item."));
	b_del_path[0] = 0;
	b_browse_fill(NULL);
}

static void delete_selected(void)
{
	int i = b_list->value;
	if (i < 0 || i >= b_n || b_ents[i].path)
		return;
	b_entry_full_path(i, b_del_path, sizeof b_del_path);
	char q[1024];
	snprintf(q, sizeof q, _("Are you sure you want to send '%s' to the Recycle Bin?"), b_ents[i].name);
	ui_confirm(_("Confirm Delete"), q, "dialog-warning", _("Yes"), _("No"), delete_answered, NULL);
}

/* ---------- picking, saving, and actions ---------- */

static void pick(const char *path)
{
	void (*cb)(const char *) = b_picked;
	char p[2048];
	snprintf(p, sizeof p, "%s", path);
	b_remember_dir(p);
	ui_close(b_win);
	if (cb)
		cb(p);
}

/* the files selected, when there are several: 1 when they were taken */
static int pick_many(void)
{
	int *at = b_list->multi && b_n ? malloc((size_t)b_n * sizeof *at) : NULL;
	int n = at ? ui_list_selected(b_list, at, b_n) : 0, k = 0;
	char **path = n > 1 ? calloc((size_t)n, sizeof *path) : NULL;
	for (int i = 0; path && i < n; i++)
		if (!b_ents[at[i]].dir && !b_ents[at[i]].dev) {
			char p[2048];
			b_entry_full_path(at[i], p, sizeof p);
			if ((path[k] = strdup(p)))
				k++;
		}
	free(at);
	if (k > 1) {
		void (*cb)(const char *) = b_picked;
		b_remember_dir(path[0]);
		ui_close(b_win);
		for (int i = 0; cb && i < k; i++)
			cb(path[i]);
	}
	for (int i = 0; i < k; i++)
		free(path[i]);
	free(path);
	return k > 1;
}

static void saved(const char *path)
{
	void (*cb)(const char *, int) = b_saved;
	int type = b_type ? b_type->value : 0;
	char p[2048];
	snprintf(p, sizeof p, "%s", path);
	b_remember_dir(p);
	ui_close(b_win);
	if (cb)
		cb(p, type);
}

static void replace_answered(int yes, void *arg)
{
	(void)arg;
	if (yes && b_win)
		saved(b_replace_path);
}

void b_open_item(Widget *w)
{
	int i = w->value;
	if (i < 0 || i >= b_n)
		return;
	char p[2048];
	b_entry_full_path(i, p, sizeof p);
	if (b_ents[i].dev) {   /* a disk that isn't mounted: mounted, then gone into */
		b_mount_start(b_ents[i].dev);
	} else if (b_ents[i].dir) {
		b_navigate_to(p, 1);
	} else if (b_save) {
		ui_set_text(b_name, b_searching ? p : b_ents[i].name);
		b_save_clicked(NULL);
	} else {
		pick(p);
	}
}

void b_item_chosen(Widget *w)
{
	b_ac_hide();
	int i = w->value;
	if (i < 0 || i >= b_n)
		return;
	if (b_ents[i].dev)
		return;   /* (not a folder yet) */
	if (b_folder) {
		if (b_ents[i].dir && b_name) {
			ui_set_text(b_name, b_ents[i].name);
			ui_redraw(b_win);
		}
	} else if (!b_ents[i].dir && b_name) {
		char p[2048];   /* (a search's result: by where it is, since it may not be in the folder shown) */
		b_entry_full_path(i, p, sizeof p);
		b_ac_suppress = 1;
		ui_set_text(b_name, b_searching ? p : b_ents[i].name);
		b_ac_suppress = 0;
		ui_redraw(b_win);
	}
}

void b_save_clicked(Widget *w)
{
	(void)w;
	b_end_rename(1);
	const char *raw = b_name->text;
	if (!*raw)
		return;
	char name[1024];
	b_expand_tilde(raw, name, sizeof name);
	if (!strcmp(b_dir, COMPUTER_DIR) && name[0] != '/') {
		if (b_list->value >= 0 && b_list->value < b_n && b_ents[b_list->value].dir)
			b_open_item(b_list);
		return;
	}
	char p[2048];
	if (name[0] == '/')
		snprintf(p, sizeof p, "%s", name);
	else
		snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", name);
	struct stat st;
	if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
		ui_set_text(b_name, "");
		b_navigate_to(p, 1);
		return;
	}
	const char *base = strrchr(p, '/') ? strrchr(p, '/') + 1 : p;
	const char *ext = b_type && b_type->value >= 0 && b_type->value < 16 ? b_save_exts[b_type->value] : "";
	if (!strchr(base, '.') && ext && *ext && strlen(p) + strlen(ext) < sizeof p)
		strcat(p, ext);
	char *slash = strrchr(p, '/');
	if (slash && slash != p) {
		*slash = 0;
		int ok = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
		*slash = '/';
		if (!ok) {
			ui_message(_("Save As"), _("The folder isn't there. Check the name and try again."));
			return;
		}
	}
	if (stat(p, &st) == 0) {
		snprintf(b_replace_path, sizeof b_replace_path, "%s", p);
		char q[2300];
		snprintf(q, sizeof q, _("%s already exists.\nDo you want to replace it?"), base);
		ui_confirm(_("Save As"), q, "dialog-warning", _("Yes"), _("No"), replace_answered, NULL);
		return;
	}
	saved(p);
}

void b_ok_clicked(Widget *w)
{
	(void)w;
	b_end_rename(1);
	if (b_save) {
		b_save_clicked(NULL);
		return;
	}
	if (b_folder) {
		char p[2048];
		int i = b_list->value;
		if (i >= 0 && i < b_n && b_ents[i].dev) {   /* (a disk that isn't mounted: no folder yet) */
			b_open_item(b_list);
			return;
		}
		if (i >= 0 && i < b_n && b_ents[i].dir) {
			b_entry_full_path(i, p, sizeof p);
			pick(p);
			return;
		}
		if (b_name && *b_name->text) {
			char exp[1024];
			b_expand_tilde(b_name->text, exp, sizeof exp);
			if (exp[0] == '/')
				snprintf(p, sizeof p, "%s", exp);
			else if (strcmp(b_dir, COMPUTER_DIR) != 0)
				snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", exp);
			else
				p[0] = 0;
			struct stat st;
			if (*p && stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
				pick(p);
				return;
			}
		}
		if (strcmp(b_dir, COMPUTER_DIR) != 0)
			pick(b_dir);
		return;
	}
	if (pick_many())
		return;
	/* Open mode: if a wildcard was typed in File name, filter by it */
	const char *raw = b_name ? b_name->text : "";
	if (*raw && (strchr(raw, '*') || strchr(raw, '?'))) {
		snprintf(b_glob, sizeof b_glob, "%.127s", raw);
		b_browse_fill(NULL);
		return;
	}
	if (*raw) {
		char exp[1024], p[2048];
		b_expand_tilde(raw, exp, sizeof exp);
		if (exp[0] == '/')
			snprintf(p, sizeof p, "%s", exp);
		else if (strcmp(b_dir, COMPUTER_DIR) != 0)
			snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", exp);
		else
			p[0] = 0;
		struct stat st;
		if (*p && stat(p, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				ui_set_text(b_name, "");
				b_navigate_to(p, 1);
				return;
			}
			pick(p);
			return;
		}
	}
	if (*raw && b_list->value < 0)
		ui_message(_("Open"), _("The path doesn't exist."));
	else
		b_open_item(b_list);
}

void b_type_changed(Widget *w)
{
	if (b_save) {
		const char *ext = w->value >= 0 && w->value < 16 ? b_save_exts[w->value] : "";
		b_filter[0] = ext && *ext ? ext : NULL;
		b_exts = b_filter[0] ? b_filter : NULL;
		char *sl = strrchr(b_name->text, '/');
		char *dot = strrchr(b_name->text, '.');
		if (dot && (!sl || dot > sl) && ext && *ext) {
			char n[512];
			snprintf(n, sizeof n, "%.*s%s", (int)(dot - b_name->text), b_name->text, ext);
			ui_set_text(b_name, n);
		}
	} else {
		b_open_all = !b_has_open_exts || w->value > 0;
		b_glob[0] = 0;
	}
	b_browse_fill(NULL);
}

void b_path_entered(Widget *w)
{
	if (!*w->text)
		return;
	if (!strcasecmp(w->text, _("My Computer")) || !strcmp(w->text, COMPUTER_DIR)) {
		b_navigate_to(COMPUTER_DIR, 1);
		return;
	}
	char typed[1024], exp[2048];
	b_expand_tilde(w->text, typed, sizeof typed);
	if (typed[0] == '/' || !strcmp(b_dir, COMPUTER_DIR))
		snprintf(exp, sizeof exp, "%s", typed);
	else   /* (from the folder that's shown) */
		snprintf(exp, sizeof exp, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", typed);
	struct stat st;
	if (stat(exp, &st) != 0) {
		ui_message(b_save ? _("Save As") : _("Open"), _("The path doesn't exist."));
		return;
	}
	if (S_ISDIR(st.st_mode))
		b_navigate_to(exp, 1);
	else if (!b_save && !b_folder)
		pick(exp);
}

void b_cancel_clicked(Widget *w)
{
	(void)w;
	ui_close(b_win);
}

void b_header_clicked(Widget *w, int col)
{
	(void)w;
	b_sort_desc = b_list->sort_col == col ? !b_sort_desc : 0;
	b_sort_col = col;
	if (b_searching) {
		b_search_sort();
		return;
	}
	const char *cur = b_list->value >= 0 && b_list->value < b_n ? b_ents[b_list->value].name : NULL;
	char keep[256];
	snprintf(keep, sizeof keep, "%s", cur ? cur : "");
	b_browse_fill(*keep ? keep : NULL);
}

void b_menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (!b_win)
		return;
	switch (id) {
	case BM_OPEN:
		b_open_item(b_list);
		break;
	case BM_NEWFOLDER:
		b_create_new_folder();
		break;
	case BM_RENAME:
		start_rename(b_list->value);
		break;
	case BM_DELETE:
		delete_selected();
		break;
	case BM_REFRESH:
		b_browse_fill(NULL);
		break;
	case BM_HIDDEN:
		b_hidden = !b_hidden;
		b_prefs_save();
		b_browse_fill(NULL);
		break;
	case BM_VIEW_ICONS:
	case BM_VIEW_SMALL:
	case BM_VIEW_LIST:
	case BM_VIEW_DETAILS:
		b_view = id == BM_VIEW_ICONS ? UI_VIEW_ICONS
		       : id == BM_VIEW_SMALL ? UI_VIEW_SMALL
		       : id == BM_VIEW_LIST  ? UI_VIEW_LIST
		                             : UI_VIEW_DETAILS;
		b_prefs_save();
		b_browse_fill(NULL);
		break;
	case BM_SORT_NAME:
	case BM_SORT_SIZE:
	case BM_SORT_TYPE:
	case BM_SORT_DATE:
		b_header_clicked(b_list, id - BM_SORT_NAME);
		break;
	}
}

void b_list_context(Widget *wd, int item, int x_root, int y_root)
{
	(void)wd;
	b_end_rename(0);
	int in_comp = !strcmp(b_dir, COMPUTER_DIR);
	if (item >= 0 && !in_comp && (ui_context_mods() & ShiftMask)) {
		b_list->value = -1;
		ui_damage(b_list);
		item = -1;
	}
	if (item >= 0 && item < b_n)
		b_list->value = item;
	static UiMenuItem view_sub[4];
	view_sub[0] = (UiMenuItem){.label = _("Large Icons"), .id = BM_VIEW_ICONS, .radio = 1, .checked = b_view == UI_VIEW_ICONS};
	view_sub[1] = (UiMenuItem){.label = _("Small Icons"), .id = BM_VIEW_SMALL, .radio = 1, .checked = b_view == UI_VIEW_SMALL};
	view_sub[2] = (UiMenuItem){.label = _("List"), .id = BM_VIEW_LIST, .radio = 1, .checked = b_view == UI_VIEW_LIST};
	view_sub[3] = (UiMenuItem){.label = _("Details"), .id = BM_VIEW_DETAILS, .radio = 1, .checked = b_view == UI_VIEW_DETAILS};

	static UiMenuItem sort_sub[4];
	sort_sub[0] = (UiMenuItem){.label = _("Name"), .id = BM_SORT_NAME, .radio = 1, .checked = b_sort_col == 0};
	sort_sub[1] = (UiMenuItem){.label = _("Size"), .id = BM_SORT_SIZE, .radio = 1, .checked = b_sort_col == 1};
	sort_sub[2] = (UiMenuItem){.label = _("Type"), .id = BM_SORT_TYPE, .radio = 1, .checked = b_sort_col == 2};
	sort_sub[3] = (UiMenuItem){.label = _("Date Modified"), .id = BM_SORT_DATE, .radio = 1, .checked = b_sort_col == 3};

	UiMenuItem m[16];
	int n = 0;
	if (item >= 0 && item < b_n) {
		m[n++] = (UiMenuItem){.label = b_ents[item].dir || !b_save ? _("Open") : _("Select"), .id = BM_OPEN, .bold = 1};
		if (!in_comp) {
			m[n++] = (UiMenuItem){.separator = 1};
			m[n++] = (UiMenuItem){.label = _("New Folder"), .id = BM_NEWFOLDER};
			m[n++] = (UiMenuItem){.label = _("Rename"), .id = BM_RENAME};
			m[n++] = (UiMenuItem){.label = _("Delete"), .id = BM_DELETE};
		}
		m[n++] = (UiMenuItem){.separator = 1};
	}
	m[n++] = (UiMenuItem){.label = _("View"), .sub = view_sub, .nsub = 4};
	if (!in_comp)
		m[n++] = (UiMenuItem){.label = _("Sort By"), .sub = sort_sub, .nsub = 4};
	m[n++] = (UiMenuItem){.separator = 1};
	if (!in_comp && item < 0)
		m[n++] = (UiMenuItem){.label = _("New Folder"), .id = BM_NEWFOLDER};
	m[n++] = (UiMenuItem){.label = _("Show Hidden Files"), .id = BM_HIDDEN, .checked = b_hidden};
	m[n++] = (UiMenuItem){.label = _("Refresh"), .id = BM_REFRESH};
	ui_menu(b_win, m, n, x_root, y_root, b_menu_chosen);
}

int b_on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	int ctrl = (state & ControlMask) != 0;
	int alt = (state & Mod1Mask) != 0;
	int shift = (state & ShiftMask) != 0;
	if (b_ac && !b_ac->hidden && uw->focus == b_name && b_ac_n > 0) {
		if (sym == XK_Down) {
			b_ac_sel = (b_ac_sel + 1) % b_ac_n;
			int idx = b_ac_idx[b_ac_sel];
			if (idx >= 0 && idx < b_n)
				b_ac_set_name(b_ents[idx].name);
			ui_redraw(uw);
			return 1;
		}
		if (sym == XK_Up) {
			b_ac_sel = b_ac_sel <= 0 ? b_ac_n - 1 : b_ac_sel - 1;
			int idx = b_ac_idx[b_ac_sel];
			if (idx >= 0 && idx < b_n)
				b_ac_set_name(b_ents[idx].name);
			ui_redraw(uw);
			return 1;
		}
		if (sym == XK_Tab) {
			int pick_i = b_ac_sel >= 0 ? b_ac_sel : 0;
			int idx = b_ac_idx[pick_i];
			if (idx >= 0 && idx < b_n)
				b_ac_set_name(b_ents[idx].name);
			b_ac_hide();
			return 1;
		}
		if (sym == XK_Escape) {
			b_ac_hide();
			return 1;
		}
		if (sym == XK_Return || sym == XK_KP_Enter) {
			if (b_ac_sel >= 0) {
				int idx = b_ac_idx[b_ac_sel];
				if (idx >= 0 && idx < b_n)
					b_ac_set_name(b_ents[idx].name);
				b_ac_hide();
				return 1;
			}
			b_ac_hide();
			return 0;
		}
	}
	if (b_rename_idx >= 0) {
		if (sym == XK_Escape) {
			b_end_rename(0);
			return 1;
		}
		return 0;
	}
	if (sym == XK_F5) {
		b_browse_fill(NULL);
		return 1;
	}
	if (sym == XK_F2 && b_list->value >= 0 && strcmp(b_dir, COMPUTER_DIR) != 0) {
		start_rename(b_list->value);
		return 1;
	}
	if (sym == XK_Delete && uw->focus == b_list && b_list->value >= 0 && strcmp(b_dir, COMPUTER_DIR) != 0) {
		delete_selected();
		return 1;
	}
	if (sym == XK_slash && !ctrl && !alt && uw->focus == b_list) {   /* (no name starts with one: it's a path, for the box) */
		uw->focus = b_name;
		b_ac_set_name("/");
		ui_redraw(uw);
		return 1;
	}
	if (alt && sym == XK_Left) {
		b_go_back();
		return 1;
	}
	if (alt && sym == XK_Right) {
		b_go_forward();
		return 1;
	}
	if (alt && sym == XK_Up) {
		b_go_up();
		return 1;
	}
	if (sym == XK_BackSpace && uw->focus == b_list) {
		b_go_up();
		return 1;
	}
	if (ctrl && shift && (sym == XK_N || sym == XK_n)) {
		b_create_new_folder();
		return 1;
	}
	if (ctrl && (sym == XK_h || sym == XK_H)) {
		b_hidden = !b_hidden;
		b_prefs_save();
		b_browse_fill(NULL);
		return 1;
	}
	if (ctrl && (sym == XK_l || sym == XK_L)) {
		uw->focus = b_path;
		b_path->all_selected = 1;
		ui_redraw(uw);
		return 1;
	}
	return 0;
}
