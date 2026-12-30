/* Users and Passwords, as Windows 2000 laid them out (ported from XControl's Users):
 *   Users:  the accounts on this computer (the regular ones: UID_MIN..UID_MAX of /etc/login.defs), and
 *           Add..., Remove, Properties (name, full name, login shell; administrator or not, and the optional
 *           groups: audio, video, storage...; the account's picture), Set Password...
 * Read from /etc/passwd and /etc/group; changed through deskpad-user-helper (pkexec asks for the password;
 * once is enough for a few minutes). Passwords go to it on its standard input, never on a command line. */
#define _GNU_SOURCE
#include "cpl.h"
#include "image.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HELPER DESKPAD_LIBDIR "/deskpad-user-helper"
#define MAX_USERS 128
#define MAX_GROUPS 16

static const char *const optional_groups[] = {"audio", "video", "input", "storage", "optical", "scanner", "lp", "games",
                                              "network", "rfkill", "uucp", "kvm", "libvirt", "docker", "wireshark"};
#define NOPT ((int)(sizeof optional_groups / sizeof *optional_groups))

typedef struct {
	char name[33], full[101], home[256], shell[128];
	char face[512];     /* the account's picture ("": none) */
	int uid, admin, me;
	int groups[NOPT];   /* (in each optional group) */
} User;

static UiSheet *sheet;
static Widget *list, *add_btn, *remove_btn, *props_btn, *pw_btn, *pw_group, *pw_label;
static User users[MAX_USERS];
static int nusers, group_exists[NOPT], has_wheel;

/* ---------- reading ---------- */

static void uid_range(int *lo, int *hi)
{
	*lo = 1000;
	*hi = 60000;
	FILE *f = fopen("/etc/login.defs", "r");
	char line[256], key[32];
	int v;
	while (f && fgets(line, sizeof line, f))
		if (sscanf(line, " %31s %d", key, &v) == 2) {
			if (!strcmp(key, "UID_MIN"))
				*lo = v;
			else if (!strcmp(key, "UID_MAX"))
				*hi = v;
		}
	if (f)
		fclose(f);
}

static int field(char *line, char **out, int max)   /* (split at ':', in place) */
{
	int n = 0;
	char *p = line;
	while (n < max) {
		out[n++] = p;
		char *c = strchr(p, ':');
		if (!c)
			break;
		*c = 0;
		p = c + 1;
	}
	return n;
}

static int in_list(const char *members, const char *name)
{
	size_t l = strlen(name);
	for (const char *p = members; (p = strstr(p, name)); p += l)
		if ((p == members || p[-1] == ',') && (p[l] == ',' || !p[l] || p[l] == '\n'))
			return 1;
	return 0;
}

static int by_name(const void *a, const void *b)
{
	return i18n_collate(((const User *)a)->name, ((const User *)b)->name);
}

static void load_users(void)
{
	int lo, hi;
	uid_range(&lo, &hi);
	nusers = 0;
	FILE *f = fopen("/etc/passwd", "r");
	char line[1024], *fl[8];
	while (f && nusers < MAX_USERS && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (field(line, fl, 8) < 7)
			continue;
		int uid = atoi(fl[2]);
		if (uid < lo || uid > hi || strstr(fl[6], "nologin") || !strcmp(fl[6], "/bin/false") ||
		    !strcmp(fl[6], "/usr/bin/false"))   /* (build accounts and the like: nobody logs in as them) */
			continue;
		User *u = &users[nusers++];
		memset(u, 0, sizeof *u);
		snprintf(u->name, sizeof u->name, "%.32s", fl[0]);
		snprintf(u->full, sizeof u->full, "%.*s", (int)strcspn(fl[4], ","), fl[4]);
		snprintf(u->home, sizeof u->home, "%s", fl[5]);
		snprintf(u->shell, sizeof u->shell, "%s", fl[6]);
		u->uid = uid;
		u->me = uid == (int)getuid();
	}
	if (f)
		fclose(f);
	memset(group_exists, 0, sizeof group_exists);
	has_wheel = 0;
	f = fopen("/etc/group", "r");
	char big[8192];
	while (f && fgets(big, sizeof big, f)) {
		big[strcspn(big, "\n")] = 0;
		char *g[5];
		if (field(big, g, 5) < 4)
			continue;
		int opt = -1;
		for (int i = 0; i < NOPT; i++)
			if (!strcmp(g[0], optional_groups[i]))
				opt = i;
		int wheel = !strcmp(g[0], "wheel");
		has_wheel |= wheel;
		if (opt >= 0)
			group_exists[opt] = 1;
		for (int k = 0; k < nusers && (wheel || opt >= 0); k++)
			if (in_list(g[3], users[k].name)) {
				if (wheel)
					users[k].admin = 1;
				else
					users[k].groups[opt] = 1;
			}
	}
	if (f)
		fclose(f);
	for (int k = 0; k < nusers; k++)
		userpic_get(users[k].name, users[k].home, users[k].me, users[k].face, sizeof users[k].face);
	qsort(users, (size_t)nusers, sizeof *users, by_name);
}

/* ---------- the helper: one command after another ---------- */

#define MAX_STEPS 8
typedef struct { char *argv[24]; char args[24][128]; char input[600]; int has_input; } Step;
static Step steps[MAX_STEPS];
static int nsteps, at_step, running;
static void (*steps_done)(void);

static Step *step_new(const char *cmd)
{
	if (nsteps >= MAX_STEPS)
		return NULL;
	Step *s = &steps[nsteps++];
	memset(s, 0, sizeof *s);
	s->argv[0] = "pkexec";
	s->argv[1] = HELPER;
	snprintf(s->args[0], sizeof s->args[0], "%s", cmd);
	s->argv[2] = s->args[0];
	return s;
}

static void step_arg(Step *s, const char *a)
{
	int n = 0;
	while (s->argv[n])
		n++;
	if (n >= 23)
		return;
	snprintf(s->args[n - 2], sizeof s->args[0], "%.127s", a);
	s->argv[n] = s->args[n - 2];
}

static void run_next(void);

static void step_finished(int code, const char *out, void *arg)
{
	(void)arg;
	explicit_bzero(steps[at_step].input, sizeof steps[at_step].input);   /* (the password: not kept) */
	if (code == 126 || code == 127) {   /* (the password dialog dismissed, or no pkexec) */
		running = 0;
		nsteps = 0;
		if (code == 127 && access(HELPER, X_OK) == 0)
			ui_message(_("Users and Passwords"), _("Changing accounts needs pkexec (polkit), which isn't installed."));
		return;
	}
	if (code != 0) {
		const char *msg = out;
		const char *pre = "deskpad-user-helper: ";
		const char *p = strstr(out, pre);
		if (p)
			msg = p + strlen(pre);
		char t[900];
		snprintf(t, sizeof t, _("The change couldn't be made:\n%s"), *msg ? msg : _("(no reason given)"));
		ui_message(_("Users and Passwords"), t);
		running = 0;
		nsteps = 0;
		if (steps_done)
			steps_done();
		return;
	}
	at_step++;
	run_next();
}

static void run_next(void)
{
	if (at_step >= nsteps) {
		running = 0;
		nsteps = 0;
		if (steps_done)
			steps_done();
		return;
	}
	Step *s = &steps[at_step];
	if (sys_run_bg_input(s->argv, s->has_input ? s->input : NULL, step_finished, NULL) != 0)
		step_finished(127, "", NULL);
}

static void run_steps(void (*done)(void))
{
	if (!nsteps || running)   /* (some under way: these come after them, not over them) */
		return;
	if (access(HELPER, X_OK) != 0) {
		ui_message(_("Users and Passwords"), _("Changing accounts needs deskpad-user-helper, which isn't installed."));
		nsteps = 0;
		return;
	}
	steps_done = done;
	at_step = 0;
	running = 1;
	run_next();
}

/* ---------- the list ---------- */

static User *selected_user(void)
{
	int i = list->value;
	return i >= 0 && i < nusers ? &users[i] : NULL;
}

static void show_selection(void)
{
	User *u = selected_user();
	char t[300];
	if (u)
		snprintf(t, sizeof t, _("To change the password for %s, click Set Password."), u->name);
	else
		snprintf(t, sizeof t, "%s", _("Select a user to change their password."));
	ui_set_text(pw_label, t);
	snprintf(t, sizeof t, _("Password for %s"), u ? u->name : "");
	ui_set_text(pw_group, u ? t : _("Password"));
	remove_btn->disabled = !u || u->me;
	props_btn->disabled = pw_btn->disabled = !u;
	ui_redraw(sheet->win);
}

static void fill_list(const char *keep)
{
	static char rows[MAX_USERS][200], inames[MAX_USERS][640];
	const char *items[MAX_USERS] = {0}, *icons[MAX_USERS] = {0};
	for (int i = 0; i < nusers; i++) {
		snprintf(rows[i], sizeof rows[i], "%.32s\t%.100s\t%s", users[i].name, users[i].full,
		         users[i].admin ? _("Administrators") : _("Users"));
		items[i] = rows[i];
		const char *pic = userpic_icon(users[i].face);
		snprintf(inames[i], sizeof inames[i], "%s", pic ? pic : "avatar-default");
		icons[i] = inames[i];
	}
	ui_list_refill(list, items, nusers);
	ui_set_item_icons(list, icons, nusers);
	list->value = -1;
	for (int i = 0; i < nusers; i++)
		if ((keep && !strcmp(users[i].name, keep)) || (!keep && users[i].me)) {
			list->value = i;
			ui_list_select(list, i, 1);
		}
	show_selection();
}

static char reselect[33];

static void reload(void)
{
	if (!sheet)
		return;
	load_users();
	fill_list(*reselect ? reselect : NULL);
}

static void picked(Widget *wd)
{
	(void)wd;
	show_selection();
}

/* ---------- small dialogs ---------- */

static int valid_name(const char *n)
{
	if (!*n || strlen(n) > 32 || !(islower((unsigned char)*n) || *n == '_'))
		return 0;
	for (const char *p = n; *p; p++)
		if (!islower((unsigned char)*p) && !isdigit((unsigned char)*p) && *p != '_' && *p != '-')
			return 0;
	return 1;
}

static int valid_full(const char *n)
{
	return strlen(n) <= 100 && !strpbrk(n, ":,=\n");
}

static UiWindow *dlg;
static Widget *d_name, *d_full, *d_pw, *d_pw2, *d_admin, *d_files;
static char d_user[33];

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	if (d_pw)   /* (the passwords typed: wiped) */
		memset(d_pw->text, 0, sizeof d_pw->text);
	if (d_pw2)
		memset(d_pw2->text, 0, sizeof d_pw2->text);
	dlg = NULL;
	d_name = d_full = d_pw = d_pw2 = d_admin = d_files = NULL;
}

static void dlg_cancel(Widget *wd)
{
	(void)wd;
	ui_close(dlg);
}

static UiWindow *dialog(const char *title, int w, int h, void (*ok)(Widget *))
{
	if (dlg)
		ui_close(dlg);
	dlg = ui_window(title, w, h, 1);
	if (!dlg)
		return NULL;
	dlg->on_destroy = dlg_gone;
	Widget *b = ui_add(dlg, UI_BUTTON, w - 12 - 75 * 2 - 6, h - 35, 75, 23, _("OK"));
	b->is_default = 1;
	b->on_change = ok;
	b = ui_add(dlg, UI_BUTTON, w - 12 - 75, h - 35, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = dlg_cancel;
	return dlg;
}

static int passwords_ok(void)
{
	if (!*d_pw->text) {
		ui_message(_("Users and Passwords"), _("Type a password."));
		return 0;
	}
	if (strcmp(d_pw->text, d_pw2->text)) {
		ui_message(_("Users and Passwords"), _("The passwords you typed do not match. Type the new password in both "
		                                       "boxes."));
		return 0;
	}
	return 1;
}

static Widget *row(UiWindow *w, int y, const char *label, int lw)
{
	ui_add(w, UI_LABEL, 12, y + 4, lw, 16, label);
	return ui_add(w, UI_EDIT, 12 + lw + 4, y, w->w - 28 - lw, 21, "");
}

/* Add... */
static void add_ok(Widget *wd)
{
	(void)wd;
	const char *n = d_name->text, *f = d_full->text;
	if (!valid_name(n)) {
		ui_message(_("Users and Passwords"), _("A user name is lowercase letters, digits, - and _ (starting with a "
		                                       "letter), 32 at most."));
		return;
	}
	if (!valid_full(f)) {
		ui_message(_("Users and Passwords"), _("The full name can't have : , or = in it."));
		return;
	}
	if (!passwords_ok())
		return;
	Step *s = step_new("add");
	step_arg(s, n);
	step_arg(s, f);
	step_arg(s, d_admin->value ? "1" : "0");
	snprintf(s->input, sizeof s->input, "%s\n", d_pw->text);
	s->has_input = 1;
	snprintf(reselect, sizeof reselect, "%.32s", n);
	ui_close(dlg);
	run_steps(reload);
}

static void open_add(Widget *wd)
{
	(void)wd;
	if (running || !dialog(_("Add New User"), 360, 220, add_ok))
		return;
	ui_add(dlg, UI_LABEL, 12, 12, 336, 16, _("Type the name and password for the new user."));
	d_name = row(dlg, 36, _("User name:"), 110);
	d_full = row(dlg, 62, _("Full name:"), 110);
	d_pw = row(dlg, 96, _("Password:"), 110);
	d_pw2 = row(dlg, 122, _("Confirm password:"), 110);
	d_pw->password = d_pw2->password = 1;
	d_admin = ui_add(dlg, UI_CHECK, 126, 152, 222, 18, _("Administrator"));
	d_admin->disabled = !has_wheel;
	dlg->focus = d_name;
	ui_show(dlg);
}

/* Set Password... */
static void pw_ok(Widget *wd)
{
	(void)wd;
	if (!passwords_ok())
		return;
	Step *s = step_new("password");
	step_arg(s, d_user);
	snprintf(s->input, sizeof s->input, "%s\n", d_pw->text);
	s->has_input = 1;
	snprintf(reselect, sizeof reselect, "%s", d_user);
	ui_close(dlg);
	run_steps(reload);
}

static void open_password(Widget *wd)
{
	(void)wd;
	User *u = selected_user();
	if (!u || running || !dialog(_("Set Password"), 340, 140, pw_ok))
		return;
	snprintf(d_user, sizeof d_user, "%s", u->name);
	d_pw = row(dlg, 14, _("New password:"), 120);
	d_pw2 = row(dlg, 42, _("Confirm new password:"), 120);
	d_pw->password = d_pw2->password = 1;
	dlg->focus = d_pw;
	ui_show(dlg);
}

/* Remove */
static void remove_ok(Widget *wd)
{
	(void)wd;
	Step *s = step_new("delete");
	step_arg(s, d_user);
	step_arg(s, d_files->value ? "remove" : "keep");
	reselect[0] = 0;
	ui_close(dlg);
	run_steps(reload);
}

static void open_remove(Widget *wd)
{
	(void)wd;
	User *u = selected_user();
	if (!u || u->me || running || !dialog(_("Users and Passwords"), 380, 150, remove_ok))
		return;
	snprintf(d_user, sizeof d_user, "%s", u->name);
	char t[300];
	snprintf(t, sizeof t, _("Are you sure you want to remove the user %s?"), u->name);
	ui_add(dlg, UI_LABEL, 12, 14, 356, 30, t);
	snprintf(t, sizeof t, _("Delete their files too (%s)"), u->home);
	d_files = ui_add(dlg, UI_CHECK, 12, 56, 356, 18, t);
	ui_show(dlg);
}

/* Properties: General (names, shell), Group Membership and Picture */
static UiSheet *props;
static Widget *p_name, *p_full, *p_shell, *p_std, *p_admin, *p_groups, *p_pics, *p_preview, *p_none;
static char p_user[33], p_was[33], shells[16][128];   /* (whose; and before a new name asked for, which may be refused) */
static int nshells, p_groups_idx[NOPT], np_groups;

/* Picture: the stock pictures (and the account's own, or one browsed to, first) */
#define MAX_PICS 64
static char pics[MAX_PICS + 1][512], p_face[512];
static int npics, p_face_changed;
static Pixmap p_face_pm;   /* (the preview, drawn once for each picture) */
static char p_face_drawn[512];

static void pic_done(const char *error, void *arg)
{
	(void)arg;
	if (error) {
		char t[700];
		snprintf(t, sizeof t, _("The picture couldn't be changed:\n%s"), error);
		ui_message(_("Users and Passwords"), t);
	}
	reload();
}

static void draw_face(Widget *wd, Surface *s)
{
	Display *dpy = ui_display();
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int x = wd->x + 2, y = wd->y + 2, w = wd->w - 4, h = wd->h - 4;
	if (!p_face_pm || strcmp(p_face_drawn, p_face)) {
		if (p_face_pm)
			XFreePixmap(dpy, p_face_pm);
		p_face_pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)dpx(w), (unsigned)dpx(h),
		                          (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
		draw_scratch_begin();   /* (the redraw's clip is in the window's coordinates, not these pixmaps') */
		fill(p_face_pm, 0, 0, w, h, C_WINDOW);
		Image img;
		if (*p_face && image_load(p_face, &img) == 0) {
			image_draw(dpy, p_face_pm, &img, FIT_FILL, 0, 0, w, h);
			free(img.px);
		} else {
			Picture p = icons_lookup("avatar-default", 48);
			if (p) {
				Surface t = {0};
				surface_ensure(&t, w, h);
				fill(t.pm, 0, 0, w, h, C_WINDOW);
				icons_draw(&t, p, (w - 48) / 2, (h - 48) / 2, 48);
				dcopy(t.pm, p_face_pm, draw_gc(), 0, 0, w, h, 0, 0);
				surface_free(&t);
			}
		}
		draw_scratch_end();
		snprintf(p_face_drawn, sizeof p_face_drawn, "%s", p_face);
	}
	draw_upright_begin(s, x, y, w, h);
	dcopy(p_face_pm, s->pm, draw_gc(), 0, 0, w, h, x, y);
	draw_upright(s, x, y, w, h);   /* (the picture the right way round, in a window laid out right to left) */
}

static void fill_pics(void)
{
	static char inames[MAX_PICS + 1][640], labels[MAX_PICS + 1][128];
	const char *items[MAX_PICS + 1] = {0}, *icons[MAX_PICS + 1] = {0};
	int sel = -1;
	for (int i = 0; i < npics; i++) {
		const char *b = strrchr(pics[i], '/');
		snprintf(labels[i], sizeof labels[i], "%.*s", (int)strcspn(b ? b + 1 : pics[i], "."), b ? b + 1 : pics[i]);
		const char *ic = userpic_icon(pics[i]);
		snprintf(inames[i], sizeof inames[i], "%s", ic ? ic : "image-x-generic");
		items[i] = labels[i], icons[i] = inames[i];
		if (!strcmp(pics[i], p_face))
			sel = i;
	}
	ui_set_items(p_pics, items, npics);
	ui_set_item_icons(p_pics, icons, npics);
	p_pics->value = sel;
	if (sel >= 0)
		ui_list_show(p_pics, sel);
	p_none->disabled = !*p_face;
}

static void face_chosen(const char *path)
{
	snprintf(p_face, sizeof p_face, "%s", path ? path : "");
	p_face_changed = 1;
	if (props)
		ui_sheet_changed(props);
}

static void pic_picked(Widget *wd)
{
	if (wd->value >= 0 && wd->value < npics)
		face_chosen(pics[wd->value]);
	p_none->disabled = !*p_face;
	ui_redraw(props->win);
}

static void pic_browsed(const char *path)
{
	if (!props)
		return;
	int at = -1;
	for (int i = 0; i < npics; i++)
		if (!strcmp(pics[i], path))
			at = i;
	if (at < 0) {   /* (first in the list: it's the one chosen) */
		memmove(pics[1], pics[0], sizeof *pics * (size_t)(npics < MAX_PICS ? npics : MAX_PICS));
		snprintf(pics[0], sizeof pics[0], "%s", path);
		if (npics < MAX_PICS + 1)
			npics++;
	}
	face_chosen(path);
	fill_pics();
	ui_redraw(props->win);
}

static void pic_browse(Widget *wd)
{
	(void)wd;
	char start[1024] = "";
	if (*p_face)
		snprintf(start, sizeof start, "%s", p_face);
	else
		config_user_dir("PICTURES", "Pictures", start, sizeof start);
	file_browse(props->win, start, image_exts, "image-x-generic", pic_browsed);
}

static void pic_none(Widget *wd)
{
	(void)wd;
	face_chosen("");
	p_pics->value = -1;
	fill_pics();
	ui_redraw(props->win);
}

static void props_apply(UiWindow *uw)
{
	(void)uw;
	User *u = NULL;
	for (int i = 0; i < nusers; i++)
		if (!strcmp(users[i].name, p_user))
			u = &users[i];
	for (int i = 0; !u && i < nusers; i++)
		if (!strcmp(users[i].name, p_was)) {
			u = &users[i];
			snprintf(p_user, sizeof p_user, "%s", p_was);
		}
	if (!u || running)
		return;
	if (p_face_changed) {
		p_face_changed = 0;
		if (userpic_set(u->name, u->home, u->me, p_face, pic_done, NULL) != 0)
			ui_message(_("Users and Passwords"), u->me ? _("The picture couldn't be saved.") :
			           _("Changing another user's picture needs AccountsService, which isn't running."));
	}
	const char *n = p_name->text, *f = p_full->text;
	if (strcmp(n, u->name) && !valid_name(n)) {
		ui_message(_("Users and Passwords"), _("A user name is lowercase letters, digits, - and _ (starting with a "
		                                       "letter), 32 at most."));
		return;
	}
	if (!valid_full(f)) {
		ui_message(_("Users and Passwords"), _("The full name can't have : , or = in it."));
		return;
	}
	Step *s;
	if (strcmp(f, u->full) && (s = step_new("realname"))) {
		step_arg(s, u->name);
		step_arg(s, f);
	}
	if (p_shell->value >= 0 && p_shell->value < nshells && strcmp(shells[p_shell->value], u->shell) &&
	    (s = step_new("shell"))) {
		step_arg(s, u->name);
		step_arg(s, shells[p_shell->value]);
	}
	if (has_wheel && p_admin->value != u->admin && (s = step_new("admin"))) {
		step_arg(s, u->name);
		step_arg(s, p_admin->value ? "1" : "0");
	}
	int sel[NOPT], ns = ui_list_selected(p_groups, sel, NOPT), changed = 0;
	int want[NOPT] = {0};
	for (int i = 0; i < ns; i++)
		want[p_groups_idx[sel[i]]] = 1;
	for (int i = 0; i < NOPT; i++)
		changed |= group_exists[i] && want[i] != u->groups[i];
	if (changed && (s = step_new("groups"))) {
		step_arg(s, u->name);
		for (int i = 0; i < NOPT; i++)
			if (want[i] && group_exists[i])
				step_arg(s, optional_groups[i]);
	}
	if (strcmp(n, u->name) && (s = step_new("rename"))) {   /* (last: the others name it as it was) */
		step_arg(s, u->name);
		step_arg(s, n);
		snprintf(p_was, sizeof p_was, "%s", p_user);
		snprintf(p_user, sizeof p_user, "%.32s", n);
	}
	snprintf(reselect, sizeof reselect, "%s", p_user);
	run_steps(reload);
}

static void props_changed(Widget *wd)
{
	(void)wd;
	if (props)
		ui_sheet_changed(props);
}

static void props_gone(UiWindow *uw)
{
	file_browse_close(uw);
	if (p_face_pm)
		XFreePixmap(ui_display(), p_face_pm);
	p_face_pm = None;
	props = NULL;
}

static void general_page(const User *u, int px, int py, int pw)
{
	UiWindow *w = props->win;
	ui_on_page(ui_add(w, UI_LABEL, px, py + 4, 90, 16, _("User name:")), props->tabs, 0);
	p_name = ui_add(w, UI_EDIT, px + 94, py, pw - 94, 21, u->name);
	p_name->disabled = u->me;   /* (can't be renamed while it's in use) */
	ui_on_page(ui_add(w, UI_LABEL, px, py + 34, 90, 16, _("Full name:")), props->tabs, 0);
	p_full = ui_add(w, UI_EDIT, px + 94, py + 30, pw - 94, 21, u->full);
	ui_on_page(ui_add(w, UI_LABEL, px, py + 64, 90, 16, _("Login shell:")), props->tabs, 0);
	p_shell = ui_add(w, UI_COMBO, px + 94, py + 60, pw - 94, 21, "");
	nshells = 0;
	FILE *f = fopen("/etc/shells", "r");
	char line[256];
	const char *names[17];
	int cur = -1;
	while (f && nshells < 16 && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (line[0] != '/')
			continue;
		int dup = 0;
		for (int i = 0; i < nshells; i++)
			dup |= !strcmp(shells[i], line);
		if (dup)
			continue;
		snprintf(shells[nshells], sizeof shells[0], "%.127s", line);
		names[nshells] = shells[nshells];
		if (!strcmp(line, u->shell))
			cur = nshells;
		nshells++;
	}
	if (f)
		fclose(f);
	if (cur < 0 && nshells < 16 && *u->shell) {   /* (one not in the list: kept) */
		snprintf(shells[nshells], sizeof shells[0], "%s", u->shell);
		names[nshells] = shells[nshells];
		cur = nshells++;
	}
	ui_set_items(p_shell, names, nshells);
	p_shell->value = cur;
	ui_on_page(ui_add(w, UI_LABEL, px, py + 98, 90, 16, _("Home folder:")), props->tabs, 0);
	Widget *home = ui_add(w, UI_LABEL, px + 94, py + 98, pw - 94, 30, u->home);
	home->clip = 1;
	ui_on_page(home, props->tabs, 0);
	ui_on_page(p_name, props->tabs, 0);
	ui_on_page(p_full, props->tabs, 0);
	ui_on_page(p_shell, props->tabs, 0);
	p_name->on_change = p_full->on_change = p_shell->on_change = props_changed;
}

static void groups_page(const User *u, int px, int py, int pw, int ph)
{
	UiWindow *w = props->win;
	ui_on_page(ui_add(w, UI_LABEL, px, py + 2, pw, 16, _("What level of access do you want to grant this user?")),
	           props->tabs, 1);
	p_std = ui_add(w, UI_RADIO, px + 8, py + 26, pw - 8, 18, _("Standard user (Users group)"));
	ui_on_page(ui_add(w, UI_LABEL, px + 28, py + 46, pw - 28, 30, _("Can use the computer and save documents, but "
	                                                               "can't change its settings.")), props->tabs, 1);
	p_admin = ui_add(w, UI_RADIO, px + 8, py + 80, pw - 8, 18, _("Administrator (wheel group)"));
	ui_on_page(ui_add(w, UI_LABEL, px + 28, py + 100, pw - 28, 30, _("Can change the computer's settings, with their "
	                                                                "own password.")), props->tabs, 1);
	p_std->group = p_admin->group = 1;
	p_admin->value = u->admin;
	p_std->value = !u->admin;
	p_std->disabled = p_admin->disabled = !has_wheel || (u->me && u->admin);   /* (not away from yourself) */
	p_std->on_change = p_admin->on_change = props_changed;
	ui_on_page(p_std, props->tabs, 1);
	ui_on_page(p_admin, props->tabs, 1);
	ui_on_page(ui_add(w, UI_LABEL, px, py + 138, pw, 16, _("Other groups (Ctrl+click for several):")), props->tabs, 1);
	p_groups = ui_add(w, UI_LIST, px, py + 156, pw, ph - 158, "");
	p_groups->view = UI_VIEW_LIST;
	p_groups->multi = 1;
	const char *gn[NOPT];
	np_groups = 0;
	for (int i = 0; i < NOPT; i++)
		if (group_exists[i]) {
			p_groups_idx[np_groups] = i;
			gn[np_groups++] = optional_groups[i];
		}
	ui_set_items(p_groups, gn, np_groups);
	for (int k = 0; k < np_groups; k++)
		if (u->groups[p_groups_idx[k]])
			ui_list_select(p_groups, k, 1);
	p_groups->on_change = props_changed;
	ui_on_page(p_groups, props->tabs, 1);
}

static void picture_page(const User *u, int px, int py, int pw, int ph)
{
	UiWindow *w = props->win;
	snprintf(p_face, sizeof p_face, "%s", u->face);
	p_face_changed = 0;
	npics = 0;
	if (*u->face)
		snprintf(pics[npics++], sizeof pics[0], "%s", u->face);
	npics += userpic_stock(pics + npics, MAX_PICS + 1 - npics);
	for (int i = 1; i < npics && *u->face; i++)   /* (the account's own, when it's one of them: once) */
		if (!strcmp(pics[i], u->face)) {
			memmove(pics[0], pics[1], sizeof *pics * (size_t)(npics - 1));
			npics--;
			break;
		}
	p_preview = ui_add(w, UI_CUSTOM, px, py + 2, 68, 68, "");
	p_preview->draw = draw_face;
	ui_on_page(p_preview, props->tabs, 2);
	char title[200];
	snprintf(title, sizeof title, _("The picture for %s, shown on the login screen."), u->name);
	ui_on_page(ui_add(w, UI_LABEL, px + 80, py + 4, pw - 80, 46, title), props->tabs, 2);
	ui_on_page(ui_add(w, UI_LABEL, px, py + 80, pw, 16, _("Pick a picture:")), props->tabs, 2);
	p_pics = ui_add(w, UI_LIST, px, py + 98, pw, ph - 98 - 32, "");
	p_pics->view = UI_VIEW_ICONS;
	p_pics->on_change = pic_picked;
	ui_on_page(p_pics, props->tabs, 2);
	Widget *x = ui_add(w, UI_BUTTON, px + pw - 86, py + ph - 25, 86, 23, _("Browse..."));
	x->on_change = pic_browse;
	ui_on_page(x, props->tabs, 2);
	p_none = ui_add(w, UI_BUTTON, px + pw - 86 * 2 - 6, py + ph - 25, 86, 23, _("No Picture"));
	p_none->on_change = pic_none;
	ui_on_page(p_none, props->tabs, 2);
	fill_pics();
}

static void open_props(Widget *wd)
{
	(void)wd;
	User *u = selected_user();
	if (!u)
		return;
	if (props)
		ui_close(props->win);
	snprintf(p_user, sizeof p_user, "%s", u->name);
	*p_was = 0;
	char title[200];
	snprintf(title, sizeof title, _("%s Properties"), u->name);
	const char *const tabs[] = {_("General"), _("Group Membership"), _("Picture")};
	props = ui_sheet(title, tabs, 3, 360, 340, props_apply);
	if (!props)
		return;
	UiWindow *w = props->win;
	w->on_destroy = props_gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(props, &px, &py, &pw, &ph);
	general_page(u, px, py, pw);
	groups_page(u, px, py, pw, ph);
	picture_page(u, px, py, pw, ph);
	w->focus = props->tabs;
	ui_show(w);
}

/* ---------- the sheet ---------- */

static void draw_users(Widget *wd, Surface *s)
{
	icons_show(s, "system-users", wd->x, wd->y, 32);
}

static void forget(UiWindow *uw)
{
	(void)uw;
	if (dlg)
		ui_close(dlg);
	if (props)
		ui_close(props->win);
	sheet = NULL;
}

void users_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Users")};
	sheet = ui_sheet(_("Users and Passwords"), tabs, 1, 400, 440, NULL);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "system-users");
	uw->on_destroy = forget;
	sheet->apply->hidden = 1;   /* (everything here is done at once: nothing waits for Apply) */
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	Widget *pic = ui_add(uw, UI_CUSTOM, px, py + 2, 32, 32, "");
	pic->draw = draw_users;
	ui_add(uw, UI_LABEL, px + 44, py, pw - 44, 46, _("Use the list below to add or remove the people who can use "
	                                               "this computer, and to change passwords and other settings."));
	ui_add(uw, UI_LABEL, px, py + 52, pw, 16, _("Users for this computer:"));
	list = ui_add(uw, UI_LIST, px, py + 70, pw, 150, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->sort_col = -1;
	const char *const cols[] = {_("User Name"), _("Full Name"), _("Group")};
	const int widths[] = {110, 140, 110}, right[] = {0, 0, 0};
	ui_list_columns(list, cols, widths, right, 3);
	list->on_change = picked;
	list->on_activate = open_props;
	add_btn = ui_add(uw, UI_BUTTON, px + pw - 86 * 3 - 12, py + 228, 86, 23, _("Add..."));
	remove_btn = ui_add(uw, UI_BUTTON, px + pw - 86 * 2 - 6, py + 228, 86, 23, _("Remove"));
	props_btn = ui_add(uw, UI_BUTTON, px + pw - 86, py + 228, 86, 23, _("Properties"));
	add_btn->on_change = open_add;
	remove_btn->on_change = open_remove;
	props_btn->on_change = open_props;
	pw_group = ui_add(uw, UI_GROUP, px, py + 262, pw, 84, "");
	pw_label = ui_add(uw, UI_LABEL, px + 12, py + 282, pw - 24, 30, "");
	int sw = ui_text_w(_("Set Password..."), 0) + 16;
	sw = sw < 110 ? 110 : sw;
	pw_btn = ui_add(uw, UI_BUTTON, px + pw - 12 - sw, py + 314, sw, 23, _("Set Password..."));
	pw_btn->on_change = open_password;
	load_users();
	reselect[0] = 0;
	fill_list(NULL);
	uw->focus = list;
	ui_show(uw);
}
