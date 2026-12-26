/* The taskbar: its menus (a button's, a group's window list, the bar's own) and the Start menu with its search. */
#include "taskbar_internal.h"
#include "applets.h"
#include "recent.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <unistd.h>
#include <sys/stat.h>

/* ---- context menus ---- */

static char ctx_id[512];         /* the app the open context menu is about */

static void ctx_pin(const MenuItem *it)
{
	(void)it;
	quicklaunch_add(ctx_id);
}

static void ctx_unpin(const MenuItem *it)
{
	(void)it;
	quicklaunch_remove(ctx_id);
}

static const char *pin_label(int pinned_now)
{
	if (settings.modern)
		return pinned_now ? _("Unpin from taskbar") : _("Pin to taskbar");
	return pinned_now ? _("Remove from Quick Launch") : _("Add to Quick Launch");
}

/* a right-click on an app (in Programs, or a Quick Launch button): open it, or pin/unpin it */
/* Send To > Desktop (create shortcut): the program's launcher copied to the desktop, trusted (it's the user's own
   doing), named as its file is ("firefox.desktop"; "firefox (2).desktop" when there's one) */
static void ctx_send_desktop(const MenuItem *it)
{
	(void)it;
	const char *src = apps_file(ctx_id);
	char desk[4096], to[4400];
	if (!src || !config_user_dir("DESKTOP", "Desktop", desk, sizeof desk))
		return;
	mkdir(desk, 0755);
	const char *base = strrchr(src, '/');
	base = base ? base + 1 : src;
	int stem = (int)(strlen(base) > 8 ? strlen(base) - 8 : strlen(base));   /* (without ".desktop") */
	snprintf(to, sizeof to, "%s/%s", desk, base);
	for (int k = 2; access(to, F_OK) == 0 && k < 100; k++)
		snprintf(to, sizeof to, "%s/%.*s (%d).desktop", desk, stem, base, k);
	FILE *in = fopen(src, "r");
	int fd = in ? open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0755) : -1;
	FILE *out = fd >= 0 ? fdopen(fd, "w") : NULL;
	char tb_buf[8192];
	size_t n;
	int ok = in && out;
	while (ok && (n = fread(tb_buf, 1, sizeof tb_buf, in)) > 0)
		ok = fwrite(tb_buf, 1, n, out) == n;
	if (in)
		fclose(in);
	if (out)
		ok &= fclose(out) == 0;
	else if (fd >= 0)
		close(fd);
	if (!ok && fd >= 0)
		unlink(to);
	else if (ok)
		chmod(to, 0755);   /* (trusted: opening it doesn't ask) */
}

void tb_app_context(const char *id, const char *command, int x, int y)
{
	static MenuItem items[5], send[1];
	static char cmd[4096];
	snprintf(ctx_id, sizeof ctx_id, "%s", id);
	snprintf(cmd, sizeof cmd, "%s", command ? command : "");
	int pin = quicklaunch_has(id);
	send[0] = (MenuItem){.label = _("Desktop (create shortcut)"), .action = ctx_send_desktop, .icon_name = "user-desktop"};
	items[0] = (MenuItem){.label = _("Open"), .command = cmd};
	items[1] = (MenuItem){.label = _("Send To"), .sub = send, .nsub = 1, .disabled = !apps_file(id)};
	items[2] = (MenuItem){.separator = 1};
	items[3] = (MenuItem){.label = pin_label(pin), .action = pin ? ctx_unpin : ctx_pin,
	                      .disabled = !pin && tb_npinned == MAX_PINNED};
	menu_popup(items, 4, x, y);
}

/* ---- the modern taskbar's menus ---- */

static char ctx_key[300];        /* the group the open menu is about */

static void pick_window(const MenuItem *it)
{
	Client *c = (Client *)it->data;
	if (client_alive(c))
		client_activate(c);
}

/* a program with several windows: a list of them (Windows 7 showed thumbnails; this is the list) */
static MenuItem wl_items[GROUP_WINS];
static int wl_n;

/* a window's icon going away: the open list of windows stops drawing it */
void taskbar_forget_icon(Picture p)
{
	for (int i = 0; p && i < wl_n; i++)
		if (wl_items[i].icon_pic == p)
			wl_items[i].icon_pic = 0;
}

/* a row's X: that window closed; its row gray until it's gone (it may ask to save first) */
static void close_window(const MenuItem *it)
{
	Client *c = (Client *)it->data;
	for (int i = 0; i < wl_n; i++)
		if (&wl_items[i] == it)
			wl_items[i].disabled = 1;
	if (client_alive(c))
		client_close(c);
}

void tb_window_list(const Group *g, int x)
{
	MenuItem *items = wl_items;
	static char titles[GROUP_WINS][256];   /* (copies: a window closing while the menu is open takes its title) */
	int n = 0;
	for (int i = 0; i < g->nwin; i++) {
		Client *c = g->win[i];
		snprintf(titles[n], sizeof titles[n], "%s", c->title);
		items[n] = (MenuItem){.label = titles[n], .action = pick_window, .data = c, .close = close_window,
		                      .icon_pic = c->icon ? c->icon : c->theme_icon, .icon = MENU_ICON_APP};
		n++;
	}
	wl_n = n;
	menu_popup(items, n, x, settings.tb_edge == EDGE_TOP ? TASKBAR_H : sh - TASKBAR_H);
}

static void ctx_launch(const MenuItem *it)
{
	(void)it;
	const char *name, *cmd, *icon;
	if (apps_find(ctx_id, &name, &cmd, &icon))
		spawn(cmd);
}

/* one of the windows of the group the menu's about: those on this desktop, as its button stands for them */
static int in_ctx_group(const Client *c)
{
	return c->group_key && !strcmp(c->group_key, ctx_key) && client_on_desktop(c, cur_desktop);
}

static void ctx_close_all(const MenuItem *it)
{
	(void)it;
	for (Client *c = clients, *nx; c; c = nx) {   /* (closing may take a client away: the next one first) */
		nx = c->next;
		if (in_ctx_group(c))
			client_close(c);
	}
}

/* its process ended (each one once: a program's windows mostly share it) */
static void ctx_end_all(const MenuItem *it)
{
	(void)it;
	long done[GROUP_WINS];
	int nd = 0;
	for (Client *c = clients, *nx; c; c = nx) {
		nx = c->next;
		if (!in_ctx_group(c))
			continue;
		long pid = 0;
		int seen = 0;
		if (client_pid(c, &pid))
			for (int i = 0; i < nd; i++)
				seen |= done[i] == pid;
		if (seen)
			continue;
		if (pid && nd < GROUP_WINS)
			done[nd++] = pid;
		client_end_process(c);
	}
}

/* the one of its windows used last (highest in the focus order) */
Client *tb_group_last_used(const Group *g)
{
	for (int i = 0; i < nstack; i++)
		for (int k = 0; k < g->nwin; k++)
			if (stack[i] == g->win[k])
				return stack[i];
	return g->win[g->nwin - 1];
}

/* ---- a program's files on its button's menu: pinned ones (~/.config/deskpad/pinned-files, "id<tab>path" a line),
 * then the ones it opened lately (recently-used.xbel) ---- */

enum { MAX_FREQUENT = 8 };   /* (of the programs used most, in the Start menu) */
#define MAX_JUMP_PINS 6
#define MAX_JUMP_RECENT 8

static int jump_pins(const char *id, char paths[][2048], int max)
{
	char file[1024], line[2400];
	config_path(file, sizeof file, "pinned-files");
	FILE *f = fopen(file, "r");
	int n = 0;
	size_t il = strlen(id);
	while (f && n < max && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, id, il) && line[il] == '\t' && line[il + 1] == '/' && access(line + il + 1, F_OK) == 0)
			snprintf(paths[n++], 2048, "%.2047s", line + il + 1);
	}
	if (f)
		fclose(f);
	return n;
}

/* pinned, or not any more: the file rewritten without it, or with it added */
static void jump_pin_toggle(const char *id, const char *path)
{
	char file[1024], tmp[1100], line[2400], want[2400];
	config_path(file, sizeof file, "pinned-files");
	snprintf(want, sizeof want, "%s\t%s", id, path);
	snprintf(tmp, sizeof tmp, "%s.tmp", file);
	FILE *in = fopen(file, "r"), *out = fopen(tmp, "w");
	if (!out) {
		if (in)
			fclose(in);
		return;
	}
	int had = 0;
	while (in && fgets(line, sizeof line, in)) {
		line[strcspn(line, "\n")] = 0;
		if (!strcmp(line, want))
			had = 1;
		else if (*line)
			fprintf(out, "%s\n", line);
	}
	if (!had)
		fprintf(out, "%s\n", want);
	if (in)
		fclose(in);
	if (fclose(out) == 0)
		rename(tmp, file);
	else
		unlink(tmp);
}

static char jump_path[MAX_JUMP_PINS + MAX_JUMP_RECENT][2048], jump_label[MAX_JUMP_PINS + MAX_JUMP_RECENT][256];
static char jump_cmd[MAX_JUMP_PINS + MAX_JUMP_RECENT][8600];
static int jump_x;

static void jump_pin_clicked(const MenuItem *it)
{
	const char *path = it->data;
	if (!path || !*ctx_id)
		return;
	jump_pin_toggle(ctx_id, path);
	menu_close();
	tb_build_groups();   /* (its windows may have come and gone since) */
	for (int i = 0; i < tb_ngroups; i++)
		if (!strcmp(tb_groups[i].key, ctx_key)) {   /* (the menu again, the file moved where it now belongs) */
			tb_group_context(&tb_groups[i], jump_x);
			break;
		}
	taskbar_draw();   /* (the buttons' places again) */
}

/* right-click on a program's button: its files, open another, pin or unpin, end its process, close its windows */
void tb_group_context(const Group *g, int x)
{
	static MenuItem items[12 + MAX_JUMP_PINS + MAX_JUMP_RECENT];
	jump_x = x;
	static char title[300];
	snprintf(ctx_key, sizeof ctx_key, "%s", g->key);
	snprintf(ctx_id, sizeof ctx_id, "%s", g->id ? g->id : "");
	snprintf(title, sizeof title, "%s", tb_group_name(g));
	const char *name, *cmd, *icon = NULL;
	int installed = g->id && apps_find(g->id, &name, &cmd, &icon);
	int n = 0;
	const char *bin = installed ? apps_bin(g->id) : NULL;
	if (installed && bin && *bin) {   /* its files: pinned, then lately */
		char pins[MAX_JUMP_PINS][2048];
		Recent rec[MAX_JUMP_RECENT + MAX_JUMP_PINS];
		int np = jump_pins(g->id, pins, MAX_JUMP_PINS), nr = recent_list_for(bin, rec, MAX_JUMP_RECENT + np), k = 0;
		for (int pass = 0; pass < 2; pass++) {
			int first = 1, shown = 0;
			for (int i = 0; i < (pass ? nr : np) && k < MAX_JUMP_PINS + MAX_JUMP_RECENT; i++) {
				const char *p = pass ? rec[i].path : pins[i];
				int pinned = 0;
				for (int j = 0; pass && j < np; j++)
					pinned |= !strcmp(pins[j], p);
				if (pinned || (pass && shown == MAX_JUMP_RECENT))
					continue;
				if (first)
					items[n++] = (MenuItem){.label = pass ? _("Recent") : _("Pinned"), .disabled = 1, .bold = 1};
				first = 0, shown++;
				const char *base = strrchr(p, '/');
				char q[4200];
				snprintf(jump_path[k], sizeof jump_path[k], "%.2047s", p);
				snprintf(jump_label[k], sizeof jump_label[k], "%.250s", base ? base + 1 : p);
				shell_quote(q, sizeof q, p);
				snprintf(jump_cmd[k], sizeof jump_cmd[k], "%.4300s %s", cmd, q);
				items[n++] = (MenuItem){.label = jump_label[k], .command = jump_cmd[k], .icon = MENU_ICON_APP,
				                        .icon_name = "text-x-generic", .data = jump_path[k], .close = jump_pin_clicked,
				                        .pin = pass ? 1 : 2};
				k++;
			}
		}
		if (n)
			items[n++] = (MenuItem){.separator = 1};
	}
	if (installed) {
		items[n++] = (MenuItem){.label = title, .action = ctx_launch, .icon_name = icon, .icon = MENU_ICON_APP};
		int pin = quicklaunch_has(g->id);
		items[n++] = (MenuItem){.label = pin_label(pin), .action = pin ? ctx_unpin : ctx_pin,
		                        .disabled = !pin && tb_npinned == MAX_PINNED};
	}
	if (g->nwin) {
		if (n)
			items[n++] = (MenuItem){.separator = 1};
		items[n++] = (MenuItem){.label = _("End Process"), .action = ctx_end_all};
		items[n++] = (MenuItem){.label = g->nwin > 1 ? _("Close all windows") : _("Close window"), .action = ctx_close_all};
	}
	if (n)
		menu_popup(items, n, x, settings.tb_edge == EDGE_TOP ? TASKBAR_H : sh - TASKBAR_H);
}

/* draws the program buttons from x up to `limit` */
void tb_draw_groups(Pixmap pm, int x, int limit, int by)
{
	tb_build_groups();
	for (int i = 0; i < tb_ngroups; i++) {
		Group *g = &tb_groups[i];
		if (x + GROUP_W > limit) {   /* (more than fit: the rest wait for room) */
			for (int k = i; k < tb_ngroups; k++)
				tb_groups[k].x = -1000;
			break;
		}
		g->x = x;
		int w = GROUP_W - 2, down = i == tb_g_pressed && i == tb_g_hover, lit = tb_group_active(g);
		if (!g->nwin) {   /* pinned, not running: flat, like a toolbar button */
			if (down)
				bevel(pm, x, by, w, TASK_H, BEVEL_THIN_IN);
			else if (i == tb_g_hover)
				bevel(pm, x, by, w, TASK_H, BEVEL_THIN_OUT);
		} else {          /* running: a raised button (pressed when it has the active window) */
			int bw = w;
			if (g->nwin > 1) {   /* several windows: stacked, a second button showing behind */
				bevel(pm, x + 4, by, w - 4, TASK_H, BEVEL_RAISED);
				bw = w - 4;
			}
			fill(pm, x, by, bw, TASK_H, C_FACE);
			if (lit && !down)
				dither(pm, x, by, bw, TASK_H);
			bevel(pm, x, by, bw, TASK_H, lit || down ? BEVEL_PRESSED : BEVEL_RAISED);
			for (int k = 0; k < g->nwin; k++)   /* (one of its windows wants to be looked at) */
				if (g->win[k]->attention) {
					fill(pm, x + 2, by + 2, bw - 4, TASK_H - 4, C_ACTIVE1);
					break;
				}
			down = lit || down;
		}
		/* the icon: the program's own, else its window's */
		const char *name, *cmd, *icon = NULL;
		Picture p = 0;
		if (g->id && apps_find(g->id, &name, &cmd, &icon) && icon)
			p = icons_lookup(icon, 16);
		if (!p && g->nwin)
			p = g->win[0]->icon ? g->win[0]->icon : g->win[0]->theme_icon;
		int iw = g->nwin > 1 ? w - 4 : w;
		int ix = x + (iw - 16) / 2 + down, iy = by + (TASK_H - 16) / 2 + down;
		if (p)
			icons_draw(&tb_buf, p, ix, iy, 16);
		else if (g->nwin)
			tb_task_icon(g->win[0], ix, iy);
		else {
			MenuItem it = {.icon = MENU_ICON_APP};
			menu_draw_icon(&it, &tb_buf, ix, iy);
		}
		x += GROUP_W;
	}
}

/* the Start menu's places, right-clicked: Open, and their Properties, as Windows had them (My Computer's: System
   Properties) */
static void place_context(const MenuItem *it, int x, int y)
{
	static MenuItem items[5];
	static char open[8600], props[8600], where[8600];
	char q[4200], dq[4200];
	const char *c = it->ctx;
	int n = 0;
	snprintf(open, sizeof open, "%s", it->command ? it->command : "");
	items[n++] = (MenuItem){.label = _("Open"), .command = open, .action = it->command ? NULL : it->action, .bold = 1};
	if (!strcmp(c, "computer")) {
		items[n++] = (MenuItem){.separator = 1};
		items[n++] = (MenuItem){.label = _("Properties"), .command = "exec deskpad-control system"};
	} else if (!strncmp(c, "dir:", 4) || !strncmp(c, "file:", 5)) {
		const char *path = strchr(c, ':') + 1;
		shell_quote(q, sizeof q, path);
		if (c[0] == 'f') {   /* (a document: where it is, too) */
			char dir[4096];
			snprintf(dir, sizeof dir, "%s", path);
			char *sl = strrchr(dir, '/');
			if (sl)
				*(sl == dir ? sl + 1 : sl) = 0;
			shell_quote(dq, sizeof dq, dir);
			snprintf(where, sizeof where,
			         "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer %s; else exec xdg-open %s; fi", dq,
			         dq);
			items[n++] = (MenuItem){.label = _("Open File Location"), .command = where};
		}
		snprintf(props, sizeof props, "exec deskpad-explorer --properties %s", q);
		items[n++] = (MenuItem){.separator = 1};
		items[n++] = (MenuItem){.label = _("Properties"), .command = props};
	} else if (!strcmp(c, "user")) {
		items[0].label = _("Change My Picture...");   /* (as Windows XP's picture did) */
	}
	menu_popup(items, n, x, y);
}

void tb_menu_context(const MenuItem *it, int x, int y)   /* (from the Start menu's items) */
{
	const char *name, *cmd, *icon;
	if (it->ctx)
		place_context(it, x, y);
	else if (it->data && it->command && apps_find(it->data, &name, &cmd, &icon))   /* (apps carry their desktop id; folders
	                                                                                  don't, and a program's files their paths) */
		tb_app_context(it->data, it->command, x, y);
}

/* the bar's own menu (a right-click on no button), as Windows had it */
static void bar_show_desktop(const MenuItem *it)
{
	(void)it;
	taskbar_show_desktop();
}

void tb_bar_menu(int x, int y)
{
	static MenuItem items[4];
	items[0] = (MenuItem){.label = _("Show the Desktop"), .action = bar_show_desktop};
	items[1] = (MenuItem){.separator = 1};
	items[2] = (MenuItem){.label = _("Task Manager"), .command = "exec deskpad-taskmgr"};
	items[3] = (MenuItem){.label = _("Properties"), .command = "exec deskpad-control taskbar"};
	menu_popup(items, 4, x, y);
}

/* ---- the Start menu ---- */


#define MAX_RECENT 15
static MenuItem doc_items[MAX_RECENT + 3];
static char doc_label[MAX_RECENT][128], doc_cmd[MAX_RECENT + 1][8600], doc_ctx[MAX_RECENT + 1][4200];

/* Documents: My Documents, then what was opened lately (recently-used.xbel, newest first) */
static int build_documents(void)
{
	char docs[2048], q[4200];
	config_user_dir("DOCUMENTS", "Documents", docs, sizeof docs);   /* (set to the home folder: that, then) */
	shell_quote(q, sizeof q, docs);
	snprintf(doc_cmd[MAX_RECENT], sizeof doc_cmd[0],
	         "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer %s; else exec xdg-open %s; fi", q, q);
	int n = 0;
	snprintf(doc_ctx[MAX_RECENT], sizeof doc_ctx[0], "dir:%.4190s", docs);
	doc_items[n++] = (MenuItem){.label = _("My Documents"), .command = doc_cmd[MAX_RECENT], .icon = MENU_ICON_FOLDER,
	                            .icon_name = "folder-documents", .ctx = doc_ctx[MAX_RECENT]};
	Recent found[MAX_RECENT];
	int nf = recent_list(found, MAX_RECENT);
	if (nf)
		doc_items[n++] = (MenuItem){.separator = 1};
	for (int i = 0; i < nf; i++) {
		const char *base = strrchr(found[i].path, '/');
		snprintf(doc_label[i], sizeof doc_label[i], "%.120s", base ? base + 1 : found[i].path);
		shell_quote(q, sizeof q, found[i].path);
		snprintf(doc_cmd[i], sizeof doc_cmd[i], "exec xdg-open %s", q);
		snprintf(doc_ctx[i], sizeof doc_ctx[i], "file:%.4190s", found[i].path);
		doc_items[n++] = (MenuItem){.label = doc_label[i], .command = doc_cmd[i], .icon = MENU_ICON_APP,
		                            .icon_name = "text-x-generic", .ctx = doc_ctx[i]};
	}
	return n;
}

static void ask_log_off(const MenuItem *it)
{
	(void)it;
	spawn("exec deskpad-control logoff");
}

static void ask_shut_down(const MenuItem *it)
{
	(void)it;
	spawn("exec deskpad-control shutdown");
}

/* ---- the Start menu's search: programs, then Control Panel's applets, then what was opened lately ---- */

#define FOUND_EACH 8
static MenuItem found_items[3 * (FOUND_EACH + 1) + 4];
static char applet_cmd[32][48];

/* how well a name answers what's typed: 0 it starts with it, 1 a word in it does, 2 it's somewhere in it;
   -1 not at all */
static int match_rank(const char *label, const char *q)
{
	char low[512];
	i18n_fold(label, low, sizeof low);
	const char *at = strstr(low, q);
	if (!at)
		return -1;
	if (at == low)
		return 0;
	for (const char *p = low; (p = strstr(p, q)); p++)
		if (p > low && (p[-1] == ' ' || p[-1] == '-' || p[-1] == '_' || p[-1] == '.' || p[-1] == '('))
			return 1;
	return 2;
}

typedef struct { const MenuItem *it; int rank; } Hit;

static int by_rank(const void *a, const void *b)
{
	const Hit *x = a, *y = b;
	return x->rank != y->rank ? x->rank - y->rank : i18n_collate(x->it->label, y->it->label);
}

/* the programs, through the folders of Programs (each once, by its name) */
static void collect_programs(const MenuItem *items, int n, const char *q, Hit *hits, int *nh, int max)
{
	for (int i = 0; i < n && *nh < max; i++) {
		const MenuItem *it = &items[i];
		if (it->sub) {
			collect_programs(it->sub, it->nsub, q, hits, nh, max);
			continue;
		}
		if (it->separator || !it->label || (!it->command && !it->action))
			continue;
		int r = match_rank(it->label, q), dup = 0;
		for (int k = 0; k < *nh && !dup; k++)
			dup = !strcmp(hits[k].it->label, it->label);
		if (r >= 0 && !dup)
			hits[(*nh)++] = (Hit){it, r};
	}
}

/* a section: its heading (grayed, as Windows 7 had "Programs"), then the best of what it found */
static int add_section(int n, const char *heading, Hit *hits, int nh)
{
	if (!nh)
		return n;
	qsort(hits, (size_t)nh, sizeof *hits, by_rank);
	found_items[n++] = (MenuItem){.label = heading, .disabled = 1};
	for (int i = 0; i < nh && i < FOUND_EACH; i++)
		found_items[n++] = *hits[i].it;
	return n;
}

int tb_start_search(const char *query, const MenuItem **out)
{
	static char shown[160];
	char q[256];
	i18n_fold(query, q, sizeof q);
	int n = 0;
	Hit hits[512];
	int nh = 0, nprog;
	const MenuItem *prog = apps_programs(&nprog);
	collect_programs(prog, nprog, q, hits, &nh, 512);
	n = add_section(n, _("Programs"), hits, nh);
	/* Control Panel's applets, by their names (in the user's language) */
	static MenuItem applet_items[32];
	struct { const char *name, *id, *icon; } applets[] = {
#define APPLET(name, id, desc, open, icon) {name, id, icon},
	    DESKPAD_APPLETS(APPLET)
#undef APPLET
	};
	nh = 0;
	for (size_t i = 0; i < sizeof applets / sizeof *applets && i < 32; i++) {
		snprintf(applet_cmd[i], sizeof applet_cmd[i], "exec deskpad-control %s", applets[i].id);
		applet_items[i] = (MenuItem){.label = _(applets[i].name), .command = applet_cmd[i], .icon = MENU_ICON_APP,
		                             .icon_name = applets[i].icon};
		int r = match_rank(applet_items[i].label, q);
		if (r >= 0)
			hits[nh++] = (Hit){&applet_items[i], r};
	}
	n = add_section(n, _("Control Panel"), hits, nh);
	/* what was opened lately */
	int ndocs = build_documents();
	nh = 0;
	for (int i = 1; i < ndocs; i++)   /* (past My Documents) */
		if (!doc_items[i].separator && doc_items[i].label) {
			int r = match_rank(doc_items[i].label, q);
			if (r >= 0)
				hits[nh++] = (Hit){&doc_items[i], r};
		}
	n = add_section(n, _("Documents"), hits, nh);
	if (!n)
		found_items[n++] = (MenuItem){.label = _("No items match your search."), .disabled = 1};
	snprintf(shown, sizeof shown, "%s", query);
	found_items[n++] = (MenuItem){.label = shown, .field = 1, .icon_name = "system-search", .column = 3};
	*out = found_items;
	return n;
}

/* the default web browser's desktop file id (x-scheme-handler/http in mimeapps.list), "" when none is set */
static void default_browser(char *out, size_t n)
{
	out[0] = 0;
	char paths[4][1024];
	const char *cfg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (cfg && *cfg == '/')
		snprintf(paths[0], sizeof paths[0], "%s/mimeapps.list", cfg);
	else
		snprintf(paths[0], sizeof paths[0], "%s/.config/mimeapps.list", home ? home : "");
	snprintf(paths[1], sizeof paths[1], "%s/.local/share/applications/mimeapps.list", home ? home : "");
	snprintf(paths[2], sizeof paths[2], "/etc/xdg/mimeapps.list");
	snprintf(paths[3], sizeof paths[3], "/usr/share/applications/mimeapps.list");
	for (int k = 0; k < 4 && !*out; k++) {
		FILE *f = fopen(paths[k], "r");
		char line[1024];
		int in_defaults = 0;
		while (f && !*out && fgets(line, sizeof line, f)) {
			if (*line == '[')
				in_defaults = !strncmp(line, "[Default Applications]", 22);
			else if (in_defaults && !strncmp(line, "x-scheme-handler/http=", 22)) {
				char *v = line + 22;
				v[strcspn(v, ";\r\n")] = 0;
				snprintf(out, n, "%.255s", v);
			}
		}
		if (f)
			fclose(f);
	}
}

static void open_cmd(char *out, size_t n, const char *path)
{
	char q[4200];
	shell_quote(q, sizeof q, path);
	snprintf(out, n, "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer %s; else exec xdg-open %s; fi",
	         q, q);
}

void taskbar_start_menu(void)
{
	if (menu_is_open()) {
		menu_close();
		return;
	}
	static MenuItem items[32];
	static char logoff_label[160], user_label[160], browser_id[256], freq_ids[MAX_FREQUENT][128];
	static char pic_cmd[8600], music_cmd[8600], pic_ctx[2100], music_ctx[2100], docs_ctx[2100], home_ctx[2100];
	const char *user = getenv("USER");
	if (!user || !*user) {
		struct passwd *pw = getpwuid(getuid());
		user = pw ? pw->pw_name : "";
	}
	snprintf(logoff_label, sizeof logoff_label, _("Log Off %s..."), user && *user ? user : "");
	snprintf(user_label, sizeof user_label, "%s", user && *user ? user : "");
	int nprog;
	const MenuItem *prog = apps_programs(&nprog);   /* (only rebuilt here, while no menu is open) */
	static MenuItem settings_items[3];
	settings_items[0] = (MenuItem){.label = _("Control Panel"), .command = "exec deskpad-control", .icon = MENU_ICON_FOLDER,
	                               .icon_name = "preferences-system"};
	settings_items[1] = (MenuItem){.label = _("Power Options"), .command = "exec deskpad-control power", .icon = MENU_ICON_APP,
	                               .icon_name = "preferences-system-power"};
	settings_items[2] = (MenuItem){.label = _("Taskbar and Start Menu..."), .command = "exec deskpad-control taskbar",
	                               .icon = MENU_ICON_APP};
	int ndocs = build_documents();
	char dir[2048];
	config_user_dir("PICTURES", "Pictures", dir, sizeof dir);
	open_cmd(pic_cmd, sizeof pic_cmd, dir);
	snprintf(pic_ctx, sizeof pic_ctx, "dir:%s", dir);
	config_user_dir("MUSIC", "Music", dir, sizeof dir);
	open_cmd(music_cmd, sizeof music_cmd, dir);
	snprintf(music_ctx, sizeof music_ctx, "dir:%s", dir);
	config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir);
	snprintf(docs_ctx, sizeof docs_ctx, "dir:%s", dir);
	const char *home = getenv("HOME");
	snprintf(home_ctx, sizeof home_ctx, "dir:%s", home && *home ? home : "/");
	/* the left column: the browser and Files, the programs used most; the right one: the places, then Settings,
	 * Printers, Help, Run, and All Programs at its foot, so that everything with a submenu is at the side it opens on;
	 * along the bottom the user, Log Off and Shut Down (Windows XP's layout, in Windows 2000's grey) */
	int n = 0;
	items[n++] = (MenuItem){.label = "", .field = 1, .column = 3, .icon_name = "system-search",
	                        .hint = _("Search programs and files")};
	const char *bname, *bcmd, *bicon;
	default_browser(browser_id, sizeof browser_id);
	if (*browser_id && apps_find(browser_id, &bname, &bcmd, &bicon))
		items[n++] = (MenuItem){.label = _("Internet"), .command = bcmd, .icon = MENU_ICON_APP, .bold = 1,
		                        .icon_name = bicon ? bicon : "web-browser", .data = browser_id};
	else
		browser_id[0] = 0;
	items[n++] = (MenuItem){.label = _("Files"), .command = "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer; else exec xdg-open \"$HOME\"; fi",
	                        .icon = MENU_ICON_FOLDER, .icon_name = "system-file-manager", .bold = 1, .ctx = home_ctx};
	items[n++] = (MenuItem){.separator = 1};
	/* the programs used most (as they start: frequent.c), else Deskpad's own to begin with: as many as the right column
	   has room for beside it */
	char got[16][128];
	int ng = frequent_list(got, 16), nf = 0;
	static const char *const starters[] = {"deskpad-notepad.desktop", "deskpad-write.desktop", "deskpad-paint.desktop",
	                                       "deskpad-media.desktop", "deskpad-calc.desktop", "deskpad-cmd.desktop",
	                                       "deskpad-sheet.desktop", "deskpad-taskmgr.desktop"};
	int most = MAX_FREQUENT - !settings.show_run - (*browser_id != 0);
	for (int pass = 0; pass < 2 && nf < most; pass++)
		for (int i = 0; i < (pass ? MAX_FREQUENT : ng) && nf < most; i++) {
			const char *id = pass ? starters[i] : got[i], *name, *cmd, *icon;
			int dup = !strcmp(id, browser_id) || !strcmp(id, "deskpad-explorer.desktop");
			for (int k = 0; k < nf && !dup; k++)
				dup = !strcmp(freq_ids[k], id);
			if (dup || !apps_find(id, &name, &cmd, &icon))
				continue;
			snprintf(freq_ids[nf], sizeof freq_ids[nf], "%s", id);
			items[n++] = (MenuItem){.label = name, .command = cmd, .icon = MENU_ICON_APP, .icon_name = icon,
			                        .data = freq_ids[nf]};
			nf++;
		}
	items[n++] = (MenuItem){.label = _("Documents"), .sub = doc_items, .nsub = ndocs, .icon = MENU_ICON_FOLDER,
	                        .icon_name = "folder-documents", .column = 1, .command = doc_cmd[MAX_RECENT], .ctx = docs_ctx};
	items[n++] = (MenuItem){.label = _("Pictures"), .command = pic_cmd, .icon = MENU_ICON_FOLDER,
	                        .icon_name = "folder-pictures", .column = 1, .ctx = pic_ctx};
	items[n++] = (MenuItem){.label = _("Music"), .command = music_cmd, .icon = MENU_ICON_FOLDER,
	                        .icon_name = "folder-music", .column = 1, .ctx = music_ctx};
	items[n++] = (MenuItem){.label = _("My Computer"), .command = "if command -v deskpad-explorer >/dev/null; then exec deskpad-explorer computer:///; else exec xdg-open /; fi",
	                        .icon = MENU_ICON_APP, .icon_name = "computer", .column = 1, .ctx = "computer"};
	items[n++] = (MenuItem){.separator = 1, .column = 1};
	items[n++] = (MenuItem){.label = _("Settings"), .sub = settings_items, .nsub = 3, .icon = MENU_ICON_FOLDER,
	                        .icon_name = "preferences-system", .column = 1};
	items[n++] = (MenuItem){.label = _("Printers"), .command = "exec deskpad-control printers", .icon = MENU_ICON_APP,
	                        .icon_name = "printer", .column = 1};
	items[n++] = (MenuItem){.label = _("Help"), .command = "exec deskpad-help", .icon = MENU_ICON_APP,
	                        .icon_name = "help-browser", .column = 1};
	if (settings.show_run)
		items[n++] = (MenuItem){.label = _("Run..."), .action = tb_open_run, .icon = MENU_ICON_APP, .icon_name = "system-run",
		                        .column = 1};
	items[n++] = (MenuItem){.separator = 1, .push_down = 1, .column = 1};
	items[n++] = (MenuItem){.label = _("All Programs"), .sub = prog, .nsub = nprog, .disabled = !nprog,
	                        .icon = MENU_ICON_FOLDER, .bold = 1, .column = 1};
	items[n++] = (MenuItem){.label = user_label, .face = 1, .column = 2, .command = "exec deskpad-control users",
	                        .ctx = "user"};
	if (settings.show_log_off)
		items[n++] = (MenuItem){.label = logoff_label, .action = ask_log_off, .icon = MENU_ICON_APP,
		                        .icon_name = "system-log-out", .column = 2};
	items[n++] = (MenuItem){.label = _("Shut Down..."), .action = ask_shut_down, .icon = MENU_ICON_APP,
	                        .icon_name = "system-shutdown", .column = 2};
	tb_start_down = 1;
	if (settings.auto_hide && tb_hidden) {
		tb_hidden = 0;
		tb_hide_due = -1;
		tb_bar_place();
	}
	XRaiseWindow(dpy, tb_bar);   /* (a taskbar windows may cover comes up with its Start menu) */
	taskbar_draw();
	int mx = 2, my = sh - TASKBAR_H + 2;
	if (wm_rtl)   /* (right to left: from Start at the right end, its right edge there) */
		mx = sw - 2;
	if (settings.tb_edge == EDGE_TOP)
		menu_popup(items, n, mx, TASKBAR_H);
	else if (settings.tb_edge == EDGE_LEFT)
		menu_popup(items, n, TASKBAR_SIDE_W, 2);
	else if (settings.tb_edge == EDGE_RIGHT)
		menu_open(items, n, wm_rtl ? sw - TASKBAR_SIDE_W : sw - TASKBAR_SIDE_W - 220, sh - 4, tb_start_closed);
	else
		menu_open(items, n, mx, my, tb_start_closed);
	if (settings.tb_edge == EDGE_TOP || settings.tb_edge == EDGE_LEFT) {
		tb_start_down = 0;
		taskbar_draw();
	}
}
