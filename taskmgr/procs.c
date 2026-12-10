/* The Processes tab: every process (/proc), with its user, how much of the processors it takes, its memory and
 * threads, sortable by any column; End Process (and its tree), its priority, where its program is. */
#define _GNU_SOURCE
#include "taskmgr.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define PF_KTHREAD 0x00200000   /* (the kernel's own threads: not shown, as Windows doesn't list its drivers) */

Proc *procs;
int nprocs;
static Widget *list, *all_users, *end_btn;
static pid_t *shown;            /* the list's rows: whose they are (0: System Idle Process) */
static int nshown;

/* ---------- sampling ---------- */

static const char *user_name(uid_t uid)
{
	static struct { uid_t uid; char name[32]; } cache[64];
	static int n;
	for (int i = 0; i < n; i++)
		if (cache[i].uid == uid)
			return cache[i].name;
	struct passwd *pw = getpwuid(uid);
	int i = n < 64 ? n++ : (int)(uid % 64);
	cache[i].uid = uid;
	if (pw)
		snprintf(cache[i].name, sizeof cache[i].name, "%s", pw->pw_name);
	else
		snprintf(cache[i].name, sizeof cache[i].name, "%u", (unsigned)uid);
	return cache[i].name;
}

static int by_pid(const void *a, const void *b)
{
	pid_t x = ((const Proc *)a)->pid, y = ((const Proc *)b)->pid;
	return (x > y) - (x < y);
}

const Proc *proc_find(pid_t pid)
{
	Proc key = {.pid = pid};
	if (!procs || nprocs <= 0)   /* (before the first sample) */
		return NULL;
	return bsearch(&key, procs, (size_t)nprocs, sizeof *procs, by_pid);
}

/* one process: 0 when it was read (a kernel thread, or one gone meanwhile: -1) */
static int read_proc(pid_t pid, Proc *p)
{
	char path[64], buf[1024];
	snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	size_t len = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[len] = 0;
	char *lp = strchr(buf, '('), *rp = strrchr(buf, ')');   /* (a name can hold ')' itself: the last one ends it) */
	if (!lp || !rp || rp < lp)
		return -1;
	memset(p, 0, sizeof *p);
	p->pid = pid;
	snprintf(p->name, sizeof p->name, "%.*s", (int)(rp - lp - 1 < 63 ? rp - lp - 1 : 63), lp + 1);
	char state;
	int ppid;
	unsigned flags;
	unsigned long long ut, stt, start;
	long nice, threads;
	/* (after the name: 3 state, 4 ppid, 9 flags, 14 utime, 15 stime, 19 nice, 20 threads, 22 starttime) */
	if (sscanf(rp + 2, "%c %d %*d %*d %*d %*d %u %*u %*u %*u %*u %llu %llu %*d %*d %*d %ld %ld %*d %llu", &state, &ppid,
	           &flags, &ut, &stt, &nice, &threads, &start) != 8)
		return -1;
	if (flags & PF_KTHREAD || pid == 2)
		return -1;
	p->state = state;
	p->ppid = ppid;
	p->ticks = ut + stt;
	p->nice = (int)nice;
	p->threads = (int)threads;
	p->start = start;
	snprintf(path, sizeof path, "/proc/%d/statm", (int)pid);
	f = fopen(path, "r");
	if (f) {
		unsigned long long size, res, shared;
		if (fscanf(f, "%llu %llu %llu", &size, &res, &shared) == 3 && res >= shared)
			p->mem = (res - shared) * (uint64_t)sysconf(_SC_PAGESIZE);
		fclose(f);
	}
	struct stat sb;
	snprintf(path, sizeof path, "/proc/%d", (int)pid);
	if (stat(path, &sb) == 0)
		p->uid = sb.st_uid;
	snprintf(p->user, sizeof p->user, "%s", user_name(p->uid));
	/* the kernel keeps 15 characters of the name: the program's own, when that was cut */
	if (strlen(p->name) == 15) {
		snprintf(path, sizeof path, "/proc/%d/cmdline", (int)pid);
		f = fopen(path, "r");
		if (f) {
			len = fread(buf, 1, sizeof buf - 1, f);
			fclose(f);
			buf[len] = 0;
			const char *b = strrchr(buf, '/');
			b = b ? b + 1 : buf;
			if (!strncmp(b, p->name, 15))
				snprintf(p->name, sizeof p->name, "%.63s", b);
		}
	}
	return 0;
}

void procs_sample(double dt)
{
	DIR *d = opendir("/proc");
	if (!d)
		return;
	Proc *now = NULL;
	int n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] < '1' || de->d_name[0] > '9')
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 512;
			Proc *g = realloc(now, (size_t)cap * sizeof *now);
			if (!g)
				break;
			now = g;
		}
		if (read_proc((pid_t)atoi(de->d_name), &now[n]) == 0)
			n++;
	}
	closedir(d);
	if (n)
		qsort(now, (size_t)n, sizeof *now, by_pid);
	/* how busy each was since the last time: its processor time, of all the processors' */
	long hz = sysconf(_SC_CLK_TCK);
	int ncpu = st.cpu.n ? st.cpu.n : 1;
	for (int i = 0; i < n; i++) {
		const Proc *o = proc_find(now[i].pid);
		if (o && o->start == now[i].start && dt > 0 && now[i].ticks >= o->ticks) {
			now[i].cpu = (double)(now[i].ticks - o->ticks) / (double)hz / dt / ncpu * 100;
			if (now[i].cpu > 100)
				now[i].cpu = 100;
		}
	}
	free(procs);
	procs = now;
	nprocs = n;
}

/* ---------- the tab ---------- */

static int show_all(void)
{
	return all_users && all_users->value;
}

static int cmp_rows(const void *a, const void *b)
{
	int ix = *(const int *)a, iy = *(const int *)b;
	if (ix < 0 || iy < 0)   /* (System Idle Process: always first) */
		return (ix >= 0) - (iy >= 0);
	const Proc *p = &procs[ix], *q = &procs[iy];
	int r = 0;
	switch (list->sort_col) {
	case 0: r = i18n_natural(p->name, q->name); break;
	case 1: r = (p->pid > q->pid) - (p->pid < q->pid); break;
	case 2: r = i18n_collate(p->user, q->user); break;
	case 3: r = (p->cpu > q->cpu) - (p->cpu < q->cpu); break;
	case 4: r = (p->mem > q->mem) - (p->mem < q->mem); break;
	case 5: r = (p->threads > q->threads) - (p->threads < q->threads); break;
	}
	if (!r)
		r = (p->pid > q->pid) - (p->pid < q->pid);
	return list->sort_desc ? -r : r;
}

/* "12,345 K", as Windows 2000 gave Mem Usage */
static void kb_text(char *out, size_t n, uint64_t bytes)
{
	char d[32], g[40];
	snprintf(d, sizeof d, "%llu", (unsigned long long)(bytes / 1024));
	const char *sep = i18n_thousands();
	int l = (int)strlen(d), o = 0;
	for (int i = 0; i < l && o < (int)sizeof g - 4; i++) {
		if (i && (l - i) % 3 == 0)
			o += snprintf(g + o, sizeof g - (size_t)o, "%s", sep);
		g[o++] = d[i];
	}
	g[o] = 0;
	snprintf(out, n, "%s K", g);
}

void procs_refresh(void)
{
	if (!list)
		return;
	pid_t was = list->value >= 0 && list->value < nshown ? shown[list->value] : -1;
	int *idxs = malloc((size_t)(nprocs + 1) * sizeof *idxs);
	pid_t *rows = malloc((size_t)(nprocs + 1) * sizeof *rows);
	if (!idxs || !rows) {
		free(idxs);
		free(rows);
		return;
	}
	int n = 0;
	uid_t me = getuid();
	if (show_all())
		idxs[n++] = -1;
	for (int i = 0; i < nprocs; i++)
		if (show_all() || procs[i].uid == me)
			idxs[n++] = i;
	qsort(idxs, (size_t)n, sizeof *idxs, cmp_rows);
	char **items = calloc((size_t)(n ? n : 1), sizeof *items);
	if (!items) {
		free(idxs);
		free(rows);
		return;
	}
	int sel = -1;
	for (int i = 0; i < n; i++) {
		char t[256], mem[48];
		if (idxs[i] < 0) {
			rows[i] = 0;
			kb_text(mem, sizeof mem, 0);
			int idle = (int)(100 - st.cpu.total + 0.5);
			snprintf(t, sizeof t, "%s\t0\t%s\t%02d\t%s\t%d", _("System Idle Process"), "SYSTEM", idle > 99 ? 99 : idle, mem,
			         st.cpu.n);
		} else {
			const Proc *p = &procs[idxs[i]];
			rows[i] = p->pid;
			kb_text(mem, sizeof mem, p->mem);
			int c = (int)(p->cpu + 0.5);
			snprintf(t, sizeof t, "%s\t%d\t%s\t%02d\t%s\t%d", p->name, (int)p->pid, p->user, c > 99 ? 99 : c, mem,
			         p->threads);
		}
		items[i] = strdup(t);
		if (rows[i] == was)
			sel = i;
	}
	free(idxs);
	int scroll = list->scroll;
	ui_set_items(list, (const char *const *)items, n);
	list->value = sel;
	list->scroll = scroll;
	for (int i = 0; i < n; i++)
		free(items[i]);
	free(items);
	free(shown);
	shown = rows;
	nshown = n;
	end_btn->disabled = sel < 0 || !rows[sel];
	ui_damage(list);
	ui_damage(end_btn);
}

void procs_select(pid_t pid)
{
	const Proc *p = list ? proc_find(pid) : NULL;
	if (!p)
		return;
	if (p->uid != getuid() && !show_all()) {   /* (someone else's: shown with everyone's) */
		all_users->value = 1;
		ui_damage(all_users);
	}
	procs_refresh();
	for (int i = 0; i < nshown; i++)
		if (shown[i] == pid) {
			list->value = i;
			ui_list_show(list, i);
			end_btn->disabled = 0;
		}
	ui_redraw(win);
}

static pid_t picked_pid(void)
{
	return list->value >= 0 && list->value < nshown ? shown[list->value] : 0;
}

static void end_process(Widget *w)
{
	(void)w;
	pid_t p = picked_pid();
	if (p > 0)
		kill_ask(&p, 1, NULL);
}

void procs_key_delete(void)
{
	end_process(NULL);
}

/* End Process Tree: it and everything it started, and theirs */
static void end_tree(pid_t root)
{
	pid_t *all = malloc((size_t)(nprocs + 1) * sizeof *all);
	if (!all)
		return;
	int n = 0;
	all[n++] = root;
	for (int k = 0; k < n; k++)
		for (int i = 0; i < nprocs; i++)
			if (procs[i].ppid == all[k] && n < nprocs + 1) {
				int dup = 0;
				for (int j = 0; j < n && !dup; j++)
					dup = all[j] == procs[i].pid;
				if (!dup)
					all[n++] = procs[i].pid;
			}
	const Proc *p = proc_find(root);
	kill_ask(all, n, p ? p->name : "");
	free(all);
}

/* a process's priority: each of its threads' (Linux keeps one per thread) */
static void set_nice(pid_t pid, int nice)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%d/task", (int)pid);
	DIR *d = opendir(path);
	int err = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)))
			if (de->d_name[0] >= '1' && de->d_name[0] <= '9' &&
			    setpriority(PRIO_PROCESS, (id_t)atoi(de->d_name), nice) != 0 && !err)
				err = errno;
		closedir(d);
	} else if (setpriority(PRIO_PROCESS, (id_t)pid, nice) != 0)
		err = errno;
	if (err) {
		char t[300];
		snprintf(t, sizeof t, "%s\n\n%s", _("The operation could not be completed."),
		         err == EACCES || err == EPERM ? _("Access is denied. Raising a priority, or changing another "
		                                           "user's, needs an administrator.")
		                                       : strerror(err));
		ui_message(_("Unable to Change Priority"), t);
	}
}

enum { M_END = 1, M_TREE, M_LOCATION, M_PRIO = 100 };
static const int nices[] = {-10, -5, 0, 5, 19};
static pid_t menu_pid;

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	pid_t p = menu_pid;
	if (!proc_find(p))
		return;
	if (id == M_END)
		kill_ask(&p, 1, NULL);
	else if (id == M_TREE)
		end_tree(p);
	else if (id == M_LOCATION) {
		char path[64], exe[PATH_MAX];
		snprintf(path, sizeof path, "/proc/%d/exe", (int)p);
		ssize_t l = readlink(path, exe, sizeof exe - 1);
		if (l <= 0) {
			ui_message(_("Task Manager"), _("Where this program is can't be found (it may be someone else's)."));
			return;
		}
		exe[l] = 0;
		char *s = strrchr(exe, '/');
		if (s)
			*(s == exe ? s + 1 : s) = 0;
		char *argv[] = {"deskpad-explorer", exe, NULL};
		launch(argv);
	} else if (id >= M_PRIO && id < M_PRIO + 5)
		set_nice(p, nices[id - M_PRIO]);
}

static void context(Widget *w, int item, int x, int y)
{
	(void)w;
	if (item < 0 || item >= nshown || !shown[item])
		return;
	menu_pid = shown[item];
	const Proc *p = proc_find(menu_pid);
	int cur = -1;
	for (int i = 0; i < 5; i++)
		if (p && p->nice <= nices[i] && cur < 0)
			cur = i;
	static UiMenuItem prio[5];
	static const char *const names[5] = {N_("High"), N_("Above Normal"), N_("Normal"), N_("Below Normal"), N_("Low")};
	for (int i = 0; i < 5; i++)
		prio[i] = (UiMenuItem){.label = _(names[i]), .id = M_PRIO + i, .radio = 1, .checked = i == cur};
	UiMenuItem m[] = {{.label = _("End Process"), .id = M_END, .bold = 1}, {.label = _("End Process Tree"), .id = M_TREE},
	                  {.separator = 1}, {.label = _("Set Priority"), .sub = prio, .nsub = 5}, {.separator = 1},
	                  {.label = _("Open File Location"), .id = M_LOCATION}};
	ui_menu(win, m, (int)(sizeof m / sizeof *m), x, y, menu_chosen);
}

static void header(Widget *w, int col)
{
	if (w->sort_col == col)
		w->sort_desc = !w->sort_desc;
	else {
		w->sort_col = col;
		w->sort_desc = col >= 3;   /* (the numbers: biggest first) */
	}
	procs_refresh();
}

static void picked(Widget *w)
{
	end_btn->disabled = w->value < 0 || w->value >= nshown || !shown[w->value];
	ui_damage(end_btn);
}

static void all_toggled(Widget *w)
{
	(void)w;
	procs_refresh();
	list->scroll = 0;
	ui_damage(list);
}

void procs_page(Widget *t, int page)
{
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->value = -1;
	ui_on_page(list, t, page);
	const char *cols[] = {_("Image Name"), _("PID"), _("User Name"), _("CPU"), _("Mem Usage"), _("Threads")};
	const int widths[] = {160, 55, 90, 45, 90, 65}, right[] = {0, 1, 0, 1, 1, 1};
	ui_list_columns(list, cols, widths, right, 6);
	list->on_header = header;
	list->on_context = context;
	list->on_change = picked;
	all_users = ui_add(win, UI_CHECK, 0, 0, 10, 16, _("Show processes from all users"));
	all_users->value = 1;
	all_users->on_change = all_toggled;
	ui_on_page(all_users, t, page);
	int ew = ui_text_w(_("End Process"), 0) + 16;
	end_btn = ui_add(win, UI_BUTTON, 0, 0, ew < 90 ? 90 : ew, 23, _("End Process"));
	end_btn->on_change = end_process;
	end_btn->disabled = 1;
	ui_on_page(end_btn, t, page);
}

void procs_layout(int x, int y, int w, int h)
{
	list->x = x, list->y = y, list->w = w, list->h = h - 33;
	all_users->x = x, all_users->y = y + h - 20, all_users->w = w - end_btn->w - 20;
	end_btn->x = x + w - end_btn->w, end_btn->y = y + h - 23;
}
