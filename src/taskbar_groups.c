/* The taskbar: Quick Launch's pinned programs, the windows grouped by program, and Show Desktop. */
#include "taskbar_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- pinned programs: ~/.config/deskpad/pinned, one desktop file id a line. The modern taskbar's
 * pinned buttons, the classic one's Quick Launch: the same list ---- */

static int vis_idx[MAX_PINNED], nvis = -1;   /* the installed pins, worked out once per app list */
int tb_pin_press_x = -1, tb_pin_dragging;   /* a pin held: where; dragged along the bar to reorder it */
static unsigned vis_gen;

static void ql_path(char *out, size_t n)
{
	config_path(out, n, "pinned");
}

void tb_ql_load(void)
{
	char p[1024], line[512];
	ql_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) {   /* (from before: the Quick Launch list) */
		config_path(p, sizeof p, "quicklaunch");
		f = fopen(p, "r");
	}
	nvis = -1;
	if (!f)
		return;
	while (tb_npinned < MAX_PINNED && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		const char *id = apps_renamed(line);
		if (*id && !quicklaunch_has(id) && (tb_pinned[tb_npinned] = strdup(id)))
			tb_npinned++;
	}
	fclose(f);
}

void tb_ql_save(void)
{
	char p[1024];
	ql_path(p, sizeof p);
	config_save_lines(p, tb_pinned, tb_npinned);
}

int quicklaunch_has(const char *id)
{
	for (int i = 0; i < tb_npinned; i++)
		if (!strcmp(tb_pinned[i], id))
			return 1;
	return 0;
}

void quicklaunch_add(const char *id)
{
	if (quicklaunch_has(id) || tb_npinned == MAX_PINNED)
		return;
	char *s = strdup(id);
	if (!s)
		return;
	tb_pinned[tb_npinned++] = s;
	nvis = -1;
	tb_ql_save();
	taskbar_draw();
}

void quicklaunch_remove(const char *id)
{
	for (int i = 0; i < tb_npinned; i++)
		if (!strcmp(tb_pinned[i], id)) {
			free(tb_pinned[i]);
			memmove(tb_pinned + i, tb_pinned + i + 1, (size_t)(tb_npinned - i - 1) * sizeof *tb_pinned);
			tb_npinned--;
			nvis = -1;
			tb_ql_hover = tb_ql_pressed = -1;
			tb_ql_save();
			taskbar_draw();
			return;
		}
}

/* the pinned apps that are still installed, in order: their index in pinned[] */
int tb_ql_visible(int *idx)
{
	if (nvis < 0 || vis_gen != apps_generation()) {
		const char *name, *cmd, *icon;
		nvis = 0;
		vis_gen = apps_generation();
		for (int i = 0; i < tb_npinned; i++)
			if (apps_find(tb_pinned[i], &name, &cmd, &icon))
				vis_idx[nvis++] = i;
	}
	memcpy(idx, vis_idx, (size_t)nvis * sizeof *idx);
	return nvis;
}

/* a pin dragged from visible place a to b: moved in the list (the hidden ones keep their places) */
void tb_pin_move(int a, int b)
{
	int idx[MAX_PINNED], n = tb_ql_visible(idx);
	if (a == b || a < 0 || b < 0 || a >= n || b >= n)
		return;
	int ia = idx[a], ib = idx[b];
	char *x = tb_pinned[ia];
	if (ia < ib)
		memmove(tb_pinned + ia, tb_pinned + ia + 1, (size_t)(ib - ia) * sizeof *tb_pinned);
	else
		memmove(tb_pinned + ib + 1, tb_pinned + ib, (size_t)(ia - ib) * sizeof *tb_pinned);
	tb_pinned[ib] = x;
	nvis = -1;
}

/* where a dragged pin goes, for the pointer at x: a visible place (the pins only) */
int tb_pin_slot(int x, int first_x, int w)
{
	int idx[MAX_PINNED], n = tb_ql_visible(idx), i = (x - first_x) / w;
	return i < 0 ? 0 : i >= n ? n - 1 : i;
}

Group tb_groups[MAX_GROUPS];
int tb_ngroups, tb_g_hover = -1, tb_g_pressed = -1, tb_g_button;

void tb_build_groups(void)
{
	tb_ngroups = 0;
	int idx[MAX_PINNED], np = tb_ql_visible(idx);
	for (int i = 0; i < np && tb_ngroups < MAX_GROUPS; i++)
		tb_groups[tb_ngroups++] = (Group){.key = tb_pinned[idx[i]], .id = tb_pinned[idx[i]], .pinned = 1};
	for (Client *c = clients; c; c = c->next) {   /* (oldest first: new programs join at the end) */
		if (!client_on_desktop(c, cur_desktop))
			continue;
		client_app(c);
		Group *g = NULL;
		for (int i = 0; i < tb_ngroups && !g; i++)
			if (!strcmp(tb_groups[i].key, c->group_key))
				g = &tb_groups[i];
		if (!g) {
			if (tb_ngroups == MAX_GROUPS)
				continue;
			g = &tb_groups[tb_ngroups++];
			*g = (Group){.key = c->group_key, .id = c->app_id};
		}
		if (g->nwin < GROUP_WINS)
			g->win[g->nwin++] = c;
	}
}

int tb_group_at(int x, int y)
{
	int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;
	if (y < by || y >= by + TASK_H)
		return -1;
	for (int i = 0; i < tb_ngroups; i++)
		if (x >= tb_groups[i].x && x < tb_groups[i].x + GROUP_W - 2)
			return i;
	return -1;
}

const char *tb_group_name(const Group *g)
{
	const char *name, *cmd, *icon;
	if (g->id && apps_find(g->id, &name, &cmd, &icon))
		return name;
	return g->nwin ? g->win[0]->title : "";
}

void tb_group_launch(const Group *g)
{
	const char *name, *cmd, *icon;
	if (g->id && apps_find(g->id, &name, &cmd, &icon))
		spawn(cmd);
}

int tb_group_active(const Group *g)
{
	for (int i = 0; i < g->nwin; i++)
		if (g->win[i] == active && !g->win[i]->iconic)
			return 1;
	return 0;
}

int tb_ql_at(int x, int y)   /* the visible position under (x, y), or -1 */
{
	int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;
	if (!tb_npinned || !settings.show_quick_launch || y < by || y >= by + TASK_H || x < tb_ql_x)
		return -1;
	int idx[MAX_PINNED], n = tb_ql_visible(idx), i = (x - tb_ql_x) / QL_W;
	return i < n ? i : -1;
}

/* ---- show desktop ---- */

static void minimize_shown(void)
{
	tb_nhidden = 0;
	/* (top of the stack first, so they come back in the same order) */
	for (int i = 0; i < nstack && tb_nhidden < 256; i++)
		if (!stack[i]->iconic && !stack[i]->on_desktop && client_on_desktop(stack[i], cur_desktop))
			tb_hidden_by_desk[tb_nhidden++] = stack[i];
	for (int i = 0; i < tb_nhidden; i++)
		client_iconify(tb_hidden_by_desk[i]);
}

static void restore_hidden(void)
{
	for (int i = tb_nhidden - 1; i >= 0; i--) {   /* (bottom first: the top one ends up on top again) */
		Client *c = tb_hidden_by_desk[i];
		int tb_alive = 0;
		for (Client *k = clients; k; k = k->next)
			tb_alive |= k == c;
		if (tb_alive && c->iconic)
			client_activate(c);
	}
	tb_nhidden = 0;
}

/* everything shown gets minimized; a second press (with nothing shown since) brings those back. What belongs on
 * the desktop (the sticky notes) stays: the desktop is what's being shown. */
void taskbar_show_desktop(void)
{
	int shown = 0;
	for (Client *c = clients; c; c = c->next)
		shown += !c->iconic && !c->on_desktop && client_on_desktop(c, cur_desktop);
	if (shown)
		minimize_shown();
	else
		restore_hidden();
}

/* Win+M minimizes all shown windows; Win+Shift+M restores them */
void taskbar_minimize_all(int restore)
{
	if (restore) {
		restore_hidden();
		return;
	}
	int shown = 0;
	for (Client *c = clients; c; c = c->next)
		shown += !c->iconic && !c->on_desktop && client_on_desktop(c, cur_desktop);
	if (shown)
		minimize_shown();
}

int tb_desk_at(int x, int y)
{
	return x >= wm_lg(sw) - DESK_W && y >= TOP_PAD - 2;   /* (logical, as the taskbar is drawn) */
}
