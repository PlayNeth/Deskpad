/* The Applications tab, laid out as later Windows have it: the programs with windows (_NET_CLIENT_LIST, one row a
 * program, opened to show its windows and the processes it started), then the user's other processes, each with
 * what it takes of the processor, memory, disks, network (TCP's) and graphics card, shaded the more it takes, and
 * the whole computer's share in each heading. Whether a window is answering is asked with _NET_WM_PING; End Task,
 * Switch To and New Task, as Windows 2000 had them. */
#define _GNU_SOURCE
#include "taskmgr.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <dirent.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define PING_LATE 5.0   /* (seconds without an answer: Not Responding) */

typedef struct {
	Window w;
	double ping_sent, pong;   /* (monotonic seconds; ping_sent 0: none waiting) */
	int pings;                /* (it takes _NET_WM_PING) */
	int iconed, has_icon;     /* (its icon looked for, and registered for the list) */
	pid_t pid;                /* (_NET_WM_PID: 0 not said) */
	char res_name[64], res_class[64];
	int seen;
} AppWin;

/* the list's rows */
enum { R_HEAD, R_APP, R_WIN, R_PROC };
enum { C_NAME, C_STATUS, C_CPU, C_MEM, C_DISK, C_NET, C_GPU, NCOLS };

typedef struct {
	int kind;
	pid_t pid;          /* (an app's: its main process; 0 for a window whose process isn't known) */
	Window win;         /* (R_WIN, and an R_APP whose process isn't known: its window) */
	double v[NCOLS];    /* (the figures: -1 where there's none) */
} Row;

static Widget *list, *end_btn, *switch_btn, *new_btn;
static AppWin *wins;
static int nwins;
static Row *rows;
static int nrows;
static char *levels, *expand, *heads;
static Atom a_client_list, a_net_name, a_utf8, a_type, a_state, a_skip, a_protocols, a_ping, a_pid, a_icon,
    a_active, a_close, a_max_v, a_max_h;

/* the programs opened to show what's in them (by process, or by window when that isn't known) */
typedef struct {
	pid_t pid;
	Window win;
} Key;
static Key *opened;
static int nopened;

static void atoms(void)
{
	Display *d = ui_display();
	if (a_client_list)
		return;
	a_client_list = XInternAtom(d, "_NET_CLIENT_LIST", False);
	a_net_name = XInternAtom(d, "_NET_WM_NAME", False);
	a_utf8 = XInternAtom(d, "UTF8_STRING", False);
	a_type = XInternAtom(d, "_NET_WM_WINDOW_TYPE", False);
	a_state = XInternAtom(d, "_NET_WM_STATE", False);
	a_skip = XInternAtom(d, "_NET_WM_STATE_SKIP_TASKBAR", False);
	a_protocols = XInternAtom(d, "WM_PROTOCOLS", False);
	a_ping = XInternAtom(d, "_NET_WM_PING", False);
	a_pid = XInternAtom(d, "_NET_WM_PID", False);
	a_icon = XInternAtom(d, "_NET_WM_ICON", False);
	a_active = XInternAtom(d, "_NET_ACTIVE_WINDOW", False);
	a_close = XInternAtom(d, "_NET_CLOSE_WINDOW", False);
	a_max_v = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_VERT", False);
	a_max_h = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
}

static unsigned char *prop(Window w, Atom a, Atom type, unsigned long *n)
{
	Atom at;
	int fmt;
	unsigned long after;
	unsigned char *data = NULL;
	*n = 0;
	if (XGetWindowProperty(ui_display(), w, a, 0, 1 << 20, False, type, &at, &fmt, n, &after, &data) != Success || !data ||
	    fmt != (type == a_utf8 ? 8 : 32)) {   /* (a window can say anything: only what's the size it's read as) */
		if (data)
			XFree(data);
		*n = 0;
		return NULL;
	}
	return data;
}

static int has_atom(Window w, Atom a, Atom which)
{
	unsigned long n;
	Atom *v = (Atom *)prop(w, a, XA_ATOM, &n);
	int r = 0;
	for (unsigned long i = 0; i < n; i++)
		if (v[i] == which)
			r = 1;
	if (v)
		XFree(v);
	return r;
}

/* a program's window: not a panel, the desktop, a menu or a dialog, nor one asking to be left off the taskbar */
static int listed(Window w)
{
	static const char *const skip[] = {"_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_DOCK",
	                                   "_NET_WM_WINDOW_TYPE_TOOLBAR", "_NET_WM_WINDOW_TYPE_MENU",
	                                   "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_UTILITY",
	                                   "_NET_WM_WINDOW_TYPE_NOTIFICATION"};
	Window owner;
	if (has_atom(w, a_state, a_skip) || (XGetTransientForHint(ui_display(), w, &owner) && owner))
		return 0;   /* (dialogs belong to their window: not listed, as Windows left owned windows out) */
	for (size_t i = 0; i < sizeof skip / sizeof *skip; i++)
		if (has_atom(w, a_type, XInternAtom(ui_display(), skip[i], False)))
			return 0;
	return 1;
}

static void title_of(Window w, char *out, size_t n)
{
	unsigned long len;
	unsigned char *t = prop(w, a_net_name, a_utf8, &len);
	char *name = NULL;
	if (t && len)
		snprintf(out, n, "%.*s", (int)len, t);
	else if (XFetchName(ui_display(), w, &name) && name)
		snprintf(out, n, "%s", name);
	else
		*out = 0;
	if (t)
		XFree(t);
	if (name)
		XFree(name);
	for (char *c = out; *c; c++)   /* (one line, in one column of the list) */
		if (*c == '\t' || *c == '\n')
			*c = ' ';
}

static pid_t pid_of(Window w)
{
	unsigned long n;
	unsigned long *v = (unsigned long *)prop(w, a_pid, XA_CARDINAL, &n);
	pid_t p = n ? (pid_t)v[0] : 0;
	if (v)
		XFree(v);
	return p;
}

/* the window's own icon, the smallest of its sizes that's at least 16 (registered as "#w<id>") */
static void register_icon(AppWin *a)
{
	unsigned long n;
	unsigned long *v = (unsigned long *)prop(a->w, a_icon, XA_CARDINAL, &n);
	a->iconed = 1;
	if (!v)
		return;
	unsigned long best = 0, bw = 0, i = 0;
	while (i + 2 <= n) {
		unsigned long w = v[i], h = v[i + 1];
		if (!w || !h || w > 1024 || h > 1024 || i + 2 + w * h > n)
			break;
		if (!bw || (w >= 16 && (bw < 16 || w < bw)) || (bw < 16 && w > bw))
			best = i, bw = w;
		i += 2 + w * h;
	}
	if (bw) {
		unsigned long w = v[best], h = v[best + 1];
		uint32_t *px = malloc(w * h * sizeof *px);
		if (px) {
			icons_from_longs(v + best + 2, px, w * h);
			char name[32];
			snprintf(name, sizeof name, "#w%lx", a->w);
			icons_register(name, 16, px, (int)w, (int)h);
			a->has_icon = 1;
			free(px);
		}
	}
	XFree(v);
}

/* ---------- the programs' names and pictures: their .desktop files ---------- */

typedef struct {
	char *id, *name, *icon, *wmclass, *bin;
} Entry;

static Entry *entries;
static int nentries;

static char *dup_or_null(const char *s)
{
	return s && *s ? strdup(s) : NULL;
}

/* one file: its name in the user's language, its picture, its window class and its program */
static void read_entry(const char *path, const char *id, const char *lang, const char *lang2)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[1024], name[256] = "", lname[256] = "", lname2[256] = "", icon[256] = "", wmclass[128] = "",
	                 exec[512] = "", type[32] = "";
	int in_entry = 0;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '[') {
			in_entry = !strcmp(line, "[Desktop Entry]");
			continue;
		}
		char *eq = strchr(line, '=');
		if (!in_entry || !eq)
			continue;
		*eq = 0;
		const char *k = line, *v = eq + 1;
		char lk[64];
		if (!strcmp(k, "Name"))
			snprintf(name, sizeof name, "%s", v);
		else if (*lang && (snprintf(lk, sizeof lk, "Name[%s]", lang), !strcmp(k, lk)))
			snprintf(lname, sizeof lname, "%s", v);
		else if (*lang2 && (snprintf(lk, sizeof lk, "Name[%s]", lang2), !strcmp(k, lk)))
			snprintf(lname2, sizeof lname2, "%s", v);
		else if (!strcmp(k, "Icon"))
			snprintf(icon, sizeof icon, "%s", v);
		else if (!strcmp(k, "StartupWMClass"))
			snprintf(wmclass, sizeof wmclass, "%s", v);
		else if (!strcmp(k, "Exec"))
			snprintf(exec, sizeof exec, "%s", v);
		else if (!strcmp(k, "Type"))
			snprintf(type, sizeof type, "%s", v);
	}
	fclose(f);
	if (strcmp(type, "Application") || !*name)
		return;
	/* (the program Exec runs: its first word that isn't env or a VAR=value, by its file name) */
	char bin[256] = "";
	for (char *t = strtok(exec, " \t"); t; t = strtok(NULL, " \t")) {
		if (!strcmp(t, "env") || strchr(t, '='))
			continue;
		const char *b = strrchr(t, '/');
		snprintf(bin, sizeof bin, "%s", b ? b + 1 : t);
		bin[strcspn(bin, "\"'")] = 0;
		break;
	}
	/* (a launcher or an interpreter runs many things: by it, every shell would be named after one program) */
	static const char *const launchers[] = {"sh", "bash", "dash", "zsh", "fish", "flatpak", "snap", "python", "python3",
	                                        "perl", "java", "wine", "gtk-launch", "xdg-open", "pkexec", "sudo",
	                                        "gio", "dbus-launch", "nice", "ionice", "systemd-run"};
	for (size_t i = 0; i < sizeof launchers / sizeof *launchers; i++)
		if (!strcmp(bin, launchers[i]))
			bin[0] = 0;
	Entry *g = realloc(entries, (size_t)(nentries + 1) * sizeof *g);
	if (!g)
		return;
	entries = g;
	entries[nentries++] = (Entry){strdup(id), strdup(*lname ? lname : *lname2 ? lname2 : name),
	                              icon[0] == '/' ? NULL : dup_or_null(icon), dup_or_null(wmclass), dup_or_null(bin)};
}

static int have_entry(const char *id)
{
	for (int i = 0; i < nentries; i++)
		if (!strcmp(entries[i].id, id))
			return 1;
	return 0;
}

/* every applications folder, the user's first (the first of an id found wins, as the menus have it) */
static void load_entries(void)
{
	static int loaded;
	if (loaded)
		return;
	loaded = 1;
	char lang[32] = "", lang2[16] = "";
	const char *lc = i18n_language();
	if (strcmp(lc, "C") && strcmp(lc, "POSIX")) {
		snprintf(lang, sizeof lang, "%.*s", (int)strcspn(lc, ".@"), lc);   /* pt_BR */
		snprintf(lang2, sizeof lang2, "%.*s", (int)strcspn(lang, "_"), lang);   /* pt */
		if (!strcmp(lang, lang2))
			lang2[0] = 0;
	}
	char dirs[8192] = "", d[4096];
	const char *home = getenv("HOME"), *xh = getenv("XDG_DATA_HOME"), *xd = getenv("XDG_DATA_DIRS");
	if (xh && *xh)
		snprintf(dirs, sizeof dirs, "%s:", xh);
	else if (home)
		snprintf(dirs, sizeof dirs, "%s/.local/share:", home);
	size_t u = strlen(dirs);
	snprintf(dirs + u, sizeof dirs - u, "%s", xd && *xd ? xd : "/usr/local/share:/usr/share");
	for (const char *p = dirs; *p;) {
		size_t l = strcspn(p, ":");
		snprintf(d, sizeof d, "%.*s/applications", (int)l, p);
		p += l + (p[l] == ':');
		DIR *dir = opendir(d);
		struct dirent *de;
		while (dir && (de = readdir(dir))) {
			size_t n = strlen(de->d_name);
			if (n < 9 || strcmp(de->d_name + n - 8, ".desktop"))
				continue;
			char id[256], path[PATH_MAX + 256];
			snprintf(id, sizeof id, "%.*s", (int)(n - 8), de->d_name);
			if (have_entry(id))
				continue;
			snprintf(path, sizeof path, "%s/%s", d, de->d_name);
			read_entry(path, id, lang, lang2);
		}
		if (dir)
			closedir(dir);
	}
}

/* a window's program: by its class, as the file says or as the file is named, else by the program it runs */
static const Entry *entry_for(const char *res_name, const char *res_class, const char *bin)
{
	load_entries();
	for (int i = 0; i < nentries; i++)
		if (entries[i].wmclass && ((*res_class && !strcasecmp(entries[i].wmclass, res_class)) ||
		                           (*res_name && !strcasecmp(entries[i].wmclass, res_name))))
			return &entries[i];
	for (int i = 0; i < nentries; i++) {
		const char *id = entries[i].id, *last = strrchr(id, '.');   /* (org.gnome.Nautilus: Nautilus) */
		if ((*res_class && (!strcasecmp(id, res_class) || (last && !strcasecmp(last + 1, res_class)))) ||
		    (*res_name && !strcasecmp(id, res_name)))
			return &entries[i];
	}
	if (bin && *bin)
		for (int i = 0; i < nentries; i++)
			if (entries[i].bin && !strcmp(entries[i].bin, bin))
				return &entries[i];
	return NULL;
}

/* ---------- not responding ---------- */

static void ping(AppWin *a)
{
	if (!a->pings || a->ping_sent)
		return;
	Display *d = ui_display();
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = a->w;
	e.xclient.message_type = a_protocols;
	e.xclient.format = 32;
	e.xclient.data.l[0] = (long)a_ping;
	e.xclient.data.l[1] = CurrentTime;
	e.xclient.data.l[2] = (long)a->w;
	XSendEvent(d, a->w, False, NoEventMask, &e);
	a->ping_sent = now_s();
}

static int hung(const AppWin *a)
{
	return a->ping_sent && now_s() - a->ping_sent > PING_LATE;
}

/* the answers come to the root window (every program's: the window manager's own pings' too) */
int apps_event(XEvent *e)
{
	if (e->type != ClientMessage || e->xclient.message_type != a_protocols || (Atom)e->xclient.data.l[0] != a_ping ||
	    e->xclient.window != DefaultRootWindow(ui_display()))
		return 0;
	for (int i = 0; i < nwins; i++)
		if (wins[i].w == (Window)e->xclient.data.l[2]) {
			wins[i].ping_sent = 0;
			wins[i].pong = now_s();
		}
	return 0;
}

static AppWin *find(Window w)
{
	for (int i = 0; i < nwins; i++)
		if (wins[i].w == w)
			return &wins[i];
	return NULL;
}

/* the windows on the taskbar now: new ones taken in, gone ones forgotten */
static void read_windows(void)
{
	Display *d = ui_display();
	unsigned long n;
	Window *cl = (Window *)prop(DefaultRootWindow(d), a_client_list, XA_WINDOW, &n);
	for (int i = 0; i < nwins; i++)
		wins[i].seen = 0;
	for (unsigned long i = 0; i < n; i++) {
		AppWin *a = find(cl[i]);
		if (!a) {
			if (!listed(cl[i]))
				continue;
			AppWin *g = realloc(wins, (size_t)(nwins + 1) * sizeof *wins);
			if (!g)
				break;
			wins = g;
			a = &wins[nwins++];
			memset(a, 0, sizeof *a);
			a->w = cl[i];
			a->pings = has_atom(cl[i], a_protocols, a_ping);
			a->pid = pid_of(cl[i]);
			XClassHint ch = {0};
			if (XGetClassHint(d, cl[i], &ch)) {
				snprintf(a->res_name, sizeof a->res_name, "%s", ch.res_name ? ch.res_name : "");
				snprintf(a->res_class, sizeof a->res_class, "%s", ch.res_class ? ch.res_class : "");
				if (ch.res_name)
					XFree(ch.res_name);
				if (ch.res_class)
					XFree(ch.res_class);
			}
		}
		a->seen = 1;
	}
	if (cl)
		XFree(cl);
	for (int i = 0; i < nwins; i++)
		if (!wins[i].seen) {
			memmove(&wins[i], &wins[i + 1], (size_t)(nwins - i - 1) * sizeof *wins);
			nwins--, i--;
		}
	for (int i = 0; i < nwins; i++) {
		if (!wins[i].iconed)
			register_icon(&wins[i]);
		ping(&wins[i]);
	}
}

/* ---------- the rows ---------- */

static int is_opened(pid_t pid, Window w)
{
	for (int i = 0; i < nopened; i++)
		if (pid ? opened[i].pid == pid : opened[i].win == w)
			return 1;
	return 0;
}

static void set_opened(pid_t pid, Window w, int on)
{
	for (int i = 0; i < nopened; i++)
		if (pid ? opened[i].pid == pid : opened[i].win == w) {
			if (!on)
				opened[i] = opened[--nopened];
			return;
		}
	if (!on)
		return;
	Key *g = realloc(opened, (size_t)(nopened + 1) * sizeof *g);
	if (g)
		opened = g, opened[nopened++] = (Key){pid, pid ? None : w};
}

/* the figures of a process (and, for a program, of everything it started, added up) */
static void proc_figures(const Proc *p, double v[NCOLS])
{
	v[C_CPU] += p->cpu;
	v[C_MEM] += (double)p->mem;
	if (p->io_known)
		v[C_DISK] = (v[C_DISK] < 0 ? 0 : v[C_DISK]) + p->disk_bps;
	v[C_NET] += p->net_bps;
	if (p->gpu >= 0)
		v[C_GPU] = (v[C_GPU] < 0 ? 0 : v[C_GPU]) + p->gpu;
}

static void no_figures(double v[NCOLS])
{
	for (int c = 0; c < NCOLS; c++)
		v[c] = -1;
}

static void zero_figures(double v[NCOLS])
{
	no_figures(v);
	v[C_CPU] = v[C_MEM] = v[C_NET] = 0;
}

static int sort_col_now(void)
{
	return list && list->sort_col >= 0 ? list->sort_col : C_NAME;
}

/* rows compared for the column sorted by: within a group only (names: as Explorer sorts them) */
static const char **row_names;
static int cmp_rows(const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b, c = sort_col_now(), r = 0;
	if (c >= C_CPU) {
		double vx = rows[x].v[c], vy = rows[y].v[c];
		r = (vx > vy) - (vx < vy);
	}
	if (!r)
		r = i18n_natural(row_names[x], row_names[y]);
	if (!r)
		r = (rows[x].pid > rows[y].pid) - (rows[x].pid < rows[y].pid);
	return list->sort_desc ? -r : r;
}

/* a process's own name for show: its program's, from its .desktop file, else the process's */
static const char *proc_label(const Proc *p, const char **icon)
{
	const Entry *e = entry_for("", "", p->name);
	*icon = e && e->icon ? e->icon : "application-x-executable";
	return e ? e->name : p->name;
}

/* "1,5%", "27,7 MB", "0,1 MB/s", "0,1 Mbps", as later Windows show them (none: nothing) */
static void figure_text(char *out, size_t n, int col, double v)
{
	char t[32];
	if (v < 0) {
		*out = 0;
		return;
	}
	switch (col) {
	case C_CPU: case C_GPU: snprintf(out, n, "%s%%", i18n_number(t, sizeof t, v, v >= 0.05 ? 1 : 0)); break;
	case C_MEM: size_text(out, n, v); break;
	case C_DISK: v /= 1e6; snprintf(out, n, "%s MB/s", i18n_number(t, sizeof t, v, v >= 0.05 && v < 100 ? 1 : 0)); break;
	default: v = v * 8 / 1e6; snprintf(out, n, "%s Mbps", i18n_number(t, sizeof t, v, v >= 0.05 && v < 100 ? 1 : 0));
	}
}

typedef struct {
	char **items, **icons;
	int n, cap;
} Out;

static void out_row(Out *o, const Row *r, int level, int exp, int head, const char *name, const char *status,
                    const char *icon)
{
	if (o->n == o->cap) {
		int c = o->cap ? o->cap * 2 : 64;
		char **ni = realloc(o->items, (size_t)c * sizeof *ni);
		if (ni)
			o->items = ni;
		char **nc = realloc(o->icons, (size_t)c * sizeof *nc);
		if (nc)
			o->icons = nc;
		Row *nr = realloc(rows, (size_t)c * sizeof *nr);
		if (nr)
			rows = nr;
		char *nl = realloc(levels, (size_t)c), *ne = realloc(expand, (size_t)c), *nh = realloc(heads, (size_t)c);
		if (nl)
			levels = nl;
		if (ne)
			expand = ne;
		if (nh)
			heads = nh;
		if (!ni || !nc || !nr || !nl || !ne || !nh)
			return;
		o->cap = c;
	}
	char t[600], f[NCOLS][48];
	for (int c = C_CPU; c < NCOLS; c++)
		figure_text(f[c], sizeof f[c], c, r->v[c]);
	snprintf(t, sizeof t, "%s\t%s\t%s\t%s\t%s\t%s\t%s", name, status, f[C_CPU], f[C_MEM], f[C_DISK], f[C_NET], f[C_GPU]);
	o->items[o->n] = strdup(t);
	o->icons[o->n] = icon ? strdup(icon) : NULL;
	rows[o->n] = *r;
	levels[o->n] = (char)level;
	expand[o->n] = (char)exp;
	heads[o->n] = (char)head;
	o->n++;
}

/* one program: its windows (by process: a program with three windows is one row), the processes under it */
typedef struct {
	pid_t pid;
	int first_win;     /* (its first window, in wins) */
	int nw, hung;
	Row row;
	char name[256], icon[128];
} App;

/* the programs: one per process with windows (a window whose process isn't known: one of its own) */
static int group_windows(App *apps)
{
	int napps = 0;
	for (int i = 0; i < nwins && apps; i++) {
		int k = -1;
		for (int j = 0; j < napps && k < 0; j++)
			if (wins[i].pid > 0 && apps[j].pid == wins[i].pid)
				k = j;
		if (k < 0) {
			k = napps++;
			apps[k].pid = wins[i].pid > 0 ? wins[i].pid : 0;
			apps[k].first_win = i;
		}
		apps[k].nw++;
		apps[k].hung |= hung(&wins[i]);
	}
	return napps;
}

/* each of the user's processes: the program it belongs to (the nearest one up its parents), or none (-1) */
static void find_owners(int *owner, const App *apps, int napps, uid_t me)
{
	for (int i = 0; i < nprocs && owner; i++) {
		owner[i] = -1;
		if (procs[i].uid != me)
			continue;
		pid_t p = procs[i].pid;
		for (int depth = 0; p > 1 && depth < 64 && owner[i] < 0; depth++) {
			for (int j = 0; j < napps; j++)
				if (apps[j].pid == p)
					owner[i] = j;
			const Proc *q = proc_find(p);
			p = q ? q->ppid : 0;
		}
	}
}

/* program j's row, its processes' figures added up, its name and icon */
static void app_row(App *a, int j, const int *owner)
{
	zero_figures(a->row.v);
	a->row.kind = R_APP;
	a->row.pid = a->pid;
	a->row.win = a->pid ? None : wins[a->first_win].w;
	int nproc = 0;
	for (int i = 0; i < nprocs && owner; i++)
		if (owner[i] == j)
			proc_figures(&procs[i], a->row.v), nproc++;
	if (a->row.v[C_GPU] > 100)
		a->row.v[C_GPU] = 100;
	const AppWin *w = &wins[a->first_win];
	const Proc *p = a->pid ? proc_find(a->pid) : NULL;
	const Entry *e = entry_for(w->res_name, w->res_class, p ? p->name : "");
	char title[300];
	title_of(w->w, title, sizeof title);
	const char *nm = e ? e->name : a->nw == 1 && *title ? title : p ? p->name : title;
	if (nproc > 1)   /* ("Firefox (8)": how many processes it is) */
		snprintf(a->name, sizeof a->name, "%.200s (%d)", nm, nproc);
	else
		snprintf(a->name, sizeof a->name, "%.200s", nm);
	if (w->has_icon)
		snprintf(a->icon, sizeof a->icon, "#w%lx", w->w);
	else
		snprintf(a->icon, sizeof a->icon, "%s", e && e->icon ? e->icon : "applications-other");
}

/* the order: the column sorted by, within each group (the programs, then the nbg processes of no program). Sorting goes
   through rows[]: theirs are put there first, in to, and laid out after */
static void sort_rows(const App *apps, int napps, const int *owner, int nbg, uid_t me, Row *to, const char **names,
                      const char **icons, int *ord)
{
	Row *saved = rows;
	rows = to;
	row_names = names;
	for (int j = 0; j < napps; j++)
		rows[j] = apps[j].row, names[j] = apps[j].name, icons[j] = apps[j].icon, ord[j] = j;
	int bi = napps;
	for (int i = 0; i < nprocs; i++)
		if (procs[i].uid == me && owner[i] < 0) {
			zero_figures(rows[bi].v);
			proc_figures(&procs[i], rows[bi].v);
			rows[bi].kind = R_PROC, rows[bi].pid = procs[i].pid, rows[bi].win = None;
			names[bi] = proc_label(&procs[i], &icons[bi]);
			ord[bi] = bi;
			bi++;
		}
	qsort(ord, (size_t)napps, sizeof *ord, cmp_rows);
	qsort(ord + napps, (size_t)nbg, sizeof *ord, cmp_rows);
	rows = saved;
	row_names = NULL;
}

/* what's under program j, open: its windows, then its processes */
static void out_children(Out *o, const App *a, int j, const int *owner)
{
	for (int i = 0; i < nwins; i++)
		if (a->pid ? wins[i].pid == a->pid : i == a->first_win) {
			char title[300];
			title_of(wins[i].w, title, sizeof title);
			Row wr = {.kind = R_WIN, .pid = a->pid, .win = wins[i].w};
			no_figures(wr.v);
			char ic[32];
			snprintf(ic, sizeof ic, "#w%lx", wins[i].w);
			out_row(o, &wr, 1, 0, 0, *title ? title : a->name, hung(&wins[i]) ? _("Not Responding") : "",
			        wins[i].has_icon ? ic : a->icon);
		}
	for (int i = 0; i < nprocs; i++)
		if (owner[i] == j) {
			Row pr = {.kind = R_PROC, .pid = procs[i].pid};
			zero_figures(pr.v);
			proc_figures(&procs[i], pr.v);
			const char *ic;
			const char *nm = proc_label(&procs[i], &ic);
			out_row(o, &pr, 1, 0, 0, nm, procs[i].state == 'T' ? _("Suspended") : "", ic);
		}
}

/* the items made the list's, what was chosen chosen again */
static void show_rows(Out *o, const Row *was)
{
	int sel = -1;
	for (int i = 0; i < o->n && was->kind > R_HEAD && sel < 0; i++)   /* (a heading: not chosen again) */
		if (rows[i].kind == was->kind && rows[i].pid == was->pid && rows[i].win == was->win)
			sel = i;
	int scroll = list->scroll;
	list->levels = list->expand = list->heads = NULL;   /* (while the items change: never longer than them) */
	ui_set_items(list, (const char *const *)o->items, o->n);
	ui_set_item_icons(list, (const char *const *)o->icons, o->n);
	nrows = o->n;
	list->levels = levels, list->expand = expand, list->heads = heads;
	list->value = sel;
	list->scroll = scroll;
	for (int i = 0; i < o->n; i++)
		free(o->items[i]), free(o->icons[i]);
	free(o->items);
	free(o->icons);
	int k = sel >= 0 ? rows[sel].kind : R_HEAD;
	end_btn->disabled = k == R_HEAD;
	switch_btn->disabled = k != R_APP && k != R_WIN;
	ui_damage(list);
	ui_damage(end_btn);
	ui_damage(switch_btn);
}

void apps_refresh(void)
{
	atoms();
	read_windows();
	/* what was chosen, to choose it again */
	Row was = {.kind = -1};
	if (list->value >= 0 && list->value < nrows)
		was = rows[list->value];
	App *apps = calloc((size_t)(nwins ? nwins : 1), sizeof *apps);
	int napps = apps ? group_windows(apps) : 0;
	uid_t me = getuid();
	int *owner = malloc((size_t)(nprocs ? nprocs : 1) * sizeof *owner);
	if (owner)
		find_owners(owner, apps, napps, me);
	for (int j = 0; j < napps; j++)
		app_row(&apps[j], j, owner);
	Out o = {0};
	int nbg = 0;
	for (int i = 0; i < nprocs && owner; i++)
		nbg += procs[i].uid == me && owner[i] < 0;
	int *ord = malloc((size_t)(napps + nbg + 1) * sizeof *ord);
	Row *keep_rows = NULL;
	if (!apps || !owner || !ord)
		goto done;
	keep_rows = malloc((size_t)(napps + nbg + 1) * sizeof *keep_rows);
	const char **names = malloc((size_t)(napps + nbg + 1) * sizeof *names);
	const char **icons = malloc((size_t)(napps + nbg + 1) * sizeof *icons);
	if (!keep_rows || !names || !icons) {
		free(names);
		free(icons);
		goto done;
	}
	sort_rows(apps, napps, owner, nbg, me, keep_rows, names, icons, ord);
	char head[96];
	Row hr = {.kind = R_HEAD};
	no_figures(hr.v);
	snprintf(head, sizeof head, _("Apps (%d)"), napps);
	out_row(&o, &hr, 0, 0, 1, head, "", NULL);
	for (int k = 0; k < napps; k++) {
		int j = ord[k];
		App *a = &apps[j];
		int open = is_opened(a->pid, a->row.win);   /* (always something under it: its window, at least) */
		out_row(&o, &keep_rows[j], 0, open ? 2 : 1, 0, a->name,
		        a->hung ? _("Not Responding") : "", a->icon);
		if (open)
			out_children(&o, a, j, owner);
	}
	snprintf(head, sizeof head, _("Background processes (%d)"), nbg);
	out_row(&o, &hr, 0, 0, 1, head, "", NULL);
	for (int k = 0; k < nbg; k++) {
		int j = ord[napps + k];
		const Proc *p = proc_find(keep_rows[j].pid);
		out_row(&o, &keep_rows[j], 0, 0, 0, names[j], p && p->state == 'T' ? _("Suspended") : "", icons[j]);
	}
	free(names);
	free(icons);
done:
	free(keep_rows);
	free(ord);
	free(owner);
	free(apps);
	show_rows(&o, &was);
}

/* ---------- the figures: shaded, and the whole computer's share in the headings ---------- */

/* how much of "a lot" a figure is, 0..1: what the shading goes by */
static double heat(int col, double v)
{
	double top;
	switch (col) {
	case C_CPU: top = 25; break;                                        /* (a quarter of the computer) */
	case C_MEM: top = st.mem.total ? (double)st.mem.total / 8 : 1e9; break;
	case C_DISK: top = 50e6; break;                                     /* (50 MB/s) */
	case C_NET: top = 100e6 / 8; break;                                 /* (100 Mbps) */
	default: top = 50;
	}
	double f = v / top;
	return f < 0 ? 0 : f > 1 ? 1 : f;
}

static RGB heat_rgb(double f)
{
	static const RGB stop[4] = {{255, 244, 196}, {255, 228, 150}, {252, 190, 90}, {244, 132, 80}};
	static const double at[4] = {0, 0.35, 0.7, 1};
	int k = 0;
	while (k < 2 && f > at[k + 1])
		k++;
	double t = (f - at[k]) / (at[k + 1] - at[k]);
	return (RGB){(unsigned char)(stop[k].r + (stop[k + 1].r - stop[k].r) * t),
	             (unsigned char)(stop[k].g + (stop[k + 1].g - stop[k].g) * t),
	             (unsigned char)(stop[k].b + (stop[k + 1].b - stop[k].b) * t)};
}

static int draw_cell(Widget *wd, Surface *s, int item, int col, int x, int y, int w, int h)
{
	if (col < C_CPU || item < 0 || item >= nrows)
		return 0;
	const Row *r = &rows[item];
	if (r->kind == R_HEAD || r->kind == R_WIN)
		return 1;   /* (headings and windows: nothing in the figures' columns) */
	int chosen = wd->value == item;
	if (!chosen)
		fill(s->pm, x, y, w, h, heat_rgb(heat(col, r->v[col])));
	char t[48];
	figure_text(t, sizeof t, col, r->v[col]);
	BFont *f = ui_font(0);
	int tw = font_width(f, t, -1);
	RGB tc = chosen && wd->win->focus == wd ? C_SELTEXT : C_TEXT;
	font_draw_fit(f, s, x + w - 6 - (tw < w - 12 ? tw : w - 12), y + (h - font_height(f)) / 2 + font_ascent(f), w - 12,
	              tc, t);
	return 1;
}

/* the computer's share in each: the processor's, memory in use, the busiest disk, adapter and graphics card */
static double share(int col)
{
	double v = 0;
	switch (col) {
	case C_CPU: return st.cpu.total;
	case C_MEM: return st.mem.total ? 100.0 * (double)(st.mem.total - st.mem.avail) / (double)st.mem.total : 0;
	case C_DISK:
		for (int i = 0; i < st.ndisk; i++)
			if (st.disk[i].active > v)
				v = st.disk[i].active;
		return v;
	case C_NET:
		for (int i = 0; i < st.nnet; i++) {
			const NetIf *n = &st.net[i];
			double cap = n->speed_mbps > 0 ? n->speed_mbps * 1e6 : n->bitrate_kbps > 0 ? n->bitrate_kbps * 1e3 : 0;
			if (n->up && !n->vpn && cap > 0 && 100 * (n->rxbps + n->txbps) / cap > v)
				v = 100 * (n->rxbps + n->txbps) / cap;
		}
		return v > 100 ? 100 : v;
	default:
		for (int i = 0; i < st.ngpu; i++)
			if (st.gpu[i].util > v)
				v = st.gpu[i].util;
		return v;
	}
}

static int draw_head(Widget *wd, Surface *s, int col, int x, int y, int w, int h)
{
	BFont *f = ui_font(0), *b = ui_font(1);
	const char *name = wd->cols[col] ? wd->cols[col] : "";
	int lh = font_height(f), base2 = y + h - 4 - lh + font_ascent(f);
	if (col == wd->sort_col && w > 24) {   /* (the arrow at the top, as later Windows have it: left of the share) */
		int ax = x + 9, ay = y + 6;
		for (int k = 0; k < 4; k++) {
			int yy = wd->sort_desc ? ay + k : ay + 3 - k;
			line(s->pm, ax - 3 + k, yy, ax + 3 - k, yy, C_SHADOW);
		}
	}
	if (col < C_CPU) {
		font_draw_fit(f, s, x + 6, base2, w - 12, C_TEXT, name);
		return 1;
	}
	char t[32], n[32];
	snprintf(t, sizeof t, "%s%%", i18n_number(n, sizeof n, share(col), 0));
	int tw = font_width(b, t, -1), nw = font_width(f, name, -1);
	font_draw_fit(b, s, x + w - 6 - (tw < w - 12 ? tw : w - 12), y + 3 + font_ascent(b), w - 12, C_TEXT, t);
	font_draw_fit(f, s, x + w - 6 - (nw < w - 12 ? nw : w - 12), base2, w - 12, C_TEXT, name);
	return 1;
}

/* ---------- what's done with them ---------- */

static void root_message(Window w, Atom type, long a0, long a1, long a2, long a3)
{
	Display *d = ui_display();
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = w;
	e.xclient.message_type = type;
	e.xclient.format = 32;
	e.xclient.data.l[0] = a0;
	e.xclient.data.l[1] = a1;
	e.xclient.data.l[2] = a2;
	e.xclient.data.l[3] = a3;
	XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(d);
}

/* a row's window: its own, or a program's first */
static Window row_window(const Row *r)
{
	if (r->kind == R_WIN || (r->kind == R_APP && !r->pid))
		return r->win;
	if (r->kind == R_APP)
		for (int i = 0; i < nwins; i++)
			if (wins[i].pid == r->pid)
				return wins[i].w;
	return None;
}

static const Row *picked_row(void)
{
	return list->value >= 0 && list->value < nrows ? &rows[list->value] : NULL;
}

/* Switch To: that window up (and Task Manager out of the way, with Minimize On Use) */
static void activate(Window x)
{
	if (!x)
		return;
	root_message(x, a_active, 2, CurrentTime, 0, 0);
	if (minimize_on_use()) {
		XIconifyWindow(ui_display(), win->xwin, DefaultScreen(ui_display()));
		XFlush(ui_display());
	}
}

/* End Now: a program that doesn't answer is stopped (its process), as Windows offered */
static void end_now(int yes, void *arg)
{
	pid_t p = (pid_t)(intptr_t)arg;
	if (yes && p > 1 && kill(p, SIGKILL) != 0)
		ui_message(_("Task Manager"), _("The program could not be ended: access is denied."));
}

static void ask_end_now(Window w)
{
	char title[300], t[900];
	title_of(w, title, sizeof title);
	pid_t p = pid_of(w);
	if (p <= 1) {
		ui_message(title, _("This program is not responding, and which process it is can't be told."));
		return;
	}
	snprintf(t, sizeof t, _("This program is not responding.\n\n%s\n\nTo return to Deskpad and check the status of the "
	                        "program, click Cancel.\n\nIf you choose to end the program immediately, you will lose any "
	                        "unsaved data. To end the program now, click End Now."),
	         title);
	ui_confirm(_("End Program"), t, "dialog-warning", _("End Now"), _("Cancel"), end_now, (void *)(intptr_t)p);
}

static void close_check(void *arg)
{
	Window w = (Window)(uintptr_t)arg;
	AppWin *a = find(w);
	if (a && hung(a))   /* (still there, and not answering: it's stuck) */
		ask_end_now(w);
}

static void end_window(Window w)
{
	AppWin *a = find(w);
	if (!a)
		return;
	if (hung(a)) {
		ask_end_now(w);
		return;
	}
	root_message(w, a_close, CurrentTime, 2, 0, 0);
	ui_timer((int)(PING_LATE * 1000) + 1500, close_check, (void *)(uintptr_t)w);
}

/* End Task: a window closed, a program's windows closed (each asks about what isn't saved), a process ended */
static void end_row(const Row *r)
{
	if (!r)
		return;
	if (r->kind == R_WIN || (r->kind == R_APP && !r->pid))
		end_window(r->win);
	else if (r->kind == R_APP) {
		Window ws[64];
		int n = 0;
		for (int i = 0; i < nwins && n < 64; i++)
			if (wins[i].pid == r->pid)
				ws[n++] = wins[i].w;
		for (int i = 0; i < n; i++)   /* (copied first: closing one can change the list) */
			end_window(ws[i]);
	} else if (r->kind == R_PROC && r->pid > 0) {
		pid_t p = r->pid;
		kill_ask(&p, 1, NULL);
	}
}

static void end_task(Widget *wd)
{
	(void)wd;
	end_row(picked_row());
}

void apps_key_delete(void)
{
	end_task(NULL);
}

static void switch_to(Widget *w)
{
	(void)w;
	const Row *r = picked_row();
	if (r)
		activate(row_window(r));
}

static void go_to_process(pid_t p)
{
	if (p <= 0)
		return;
	tabs->value = TAB_PROCS;
	if (tabs->on_change)
		tabs->on_change(tabs);
	procs_select(p);
}

/* double-click or Enter: a window or program up front, a process found in Processes, a group opened */
static void activated(Widget *w)
{
	const Row *r = picked_row();
	if (!r)
		return;
	if (r->kind == R_PROC)
		go_to_process(r->pid);
	else if (r->kind != R_HEAD)
		switch_to(w);
}

static void new_task_btn(Widget *w)
{
	(void)w;
	new_task();
}

static void picked(Widget *w)
{
	int k = w->value >= 0 && w->value < nrows ? rows[w->value].kind : R_HEAD;
	end_btn->disabled = k == R_HEAD;
	switch_btn->disabled = k != R_APP && k != R_WIN;
	ui_damage(end_btn);
	ui_damage(switch_btn);
}

static void expanded(Widget *w, int item)
{
	(void)w;
	if (item < 0 || item >= nrows || rows[item].kind != R_APP)
		return;
	const Row *r = &rows[item];
	set_opened(r->pid, r->win, !is_opened(r->pid, r->win));
	apps_refresh();
}

static void header(Widget *w, int col)
{
	if (w->sort_col == col)
		w->sort_desc = !w->sort_desc;
	else {
		w->sort_col = col;
		w->sort_desc = col >= C_CPU;   /* (the figures: biggest first) */
	}
	apps_refresh();
	settings_save();   /* (the column chosen kept: the next run sorts by it too) */
}

enum { M_SWITCH = 1, M_MIN, M_MAX, M_END, M_PROC, M_OPEN, M_LOCATION, M_AFFINITY };
static Row menu_row;

static int row_alive(const Row *r)
{
	for (int i = 0; i < nrows; i++)
		if (rows[i].kind == r->kind && rows[i].pid == r->pid && rows[i].win == r->win)
			return 1;
	return 0;
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	Display *d = ui_display();
	const Row *r = &menu_row;
	if (!row_alive(r))
		return;
	Window w = row_window(r);
	pid_t p = r->kind == R_APP || r->kind == R_PROC ? r->pid : w ? pid_of(w) : 0;
	switch (id) {
	case M_SWITCH: activate(w); break;
	case M_MIN:
		for (int i = 0; i < nwins; i++)
			if (wins[i].w == w || (r->kind == R_APP && r->pid && wins[i].pid == r->pid))
				XIconifyWindow(d, wins[i].w, DefaultScreen(d));
		XFlush(d);
		break;
	case M_MAX: root_message(w, a_state, 1, (long)a_max_v, (long)a_max_h, 2); break;
	case M_END: end_row(r); break;
	case M_PROC: go_to_process(p); break;
	case M_OPEN: set_opened(r->pid, r->win, !is_opened(r->pid, r->win)), apps_refresh(); break;
	case M_LOCATION: proc_open_location(p); break;
	case M_AFFINITY: proc_set_affinity(p); break;
	}
}

static void context(Widget *w, int item, int x, int y)
{
	(void)w;
	if (item < 0 || item >= nrows || rows[item].kind == R_HEAD)
		return;
	menu_row = rows[item];
	const Row *r = &menu_row;
	pid_t p = r->kind == R_WIN ? pid_of(r->win) : r->pid;
	if (r->kind == R_PROC) {
		UiMenuItem m[] = {{.label = _("End Task"), .id = M_END, .bold = 1}, {.separator = 1},
		                  {.label = _("Go To Process"), .id = M_PROC}, {.label = _("Set Affinity..."), .id = M_AFFINITY},
		                  {.separator = 1}, {.label = _("Open File Location"), .id = M_LOCATION}};
		ui_menu(win, m, (int)(sizeof m / sizeof *m), x, y, menu_chosen);
		return;
	}
	int open = r->kind == R_APP && is_opened(r->pid, r->win);
	UiMenuItem m[] = {{.label = _("Switch To"), .id = M_SWITCH, .bold = 1},
	                  {.label = open ? _("Collapse") : _("Expand"), .id = M_OPEN, .disabled = r->kind != R_APP},
	                  {.separator = 1}, {.label = _("Minimize"), .id = M_MIN}, {.label = _("Maximize"), .id = M_MAX},
	                  {.separator = 1}, {.label = _("End Task"), .id = M_END}, {.separator = 1},
	                  {.label = _("Go To Process"), .id = M_PROC, .disabled = p <= 0},
	                  {.label = _("Open File Location"), .id = M_LOCATION, .disabled = p <= 0}};
	ui_menu(win, m, (int)(sizeof m / sizeof *m), x, y, menu_chosen);
}

void apps_page(Widget *t, int page)
{
	atoms();
	/* (pings are answered to the root: heard there) */
	XWindowAttributes wa;
	Display *d = ui_display();
	if (XGetWindowAttributes(d, DefaultRootWindow(d), &wa))
		XSelectInput(d, DefaultRootWindow(d), wa.your_event_mask | SubstructureNotifyMask);
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->row_select = 1;
	list->value = -1;
	list->sort_col = -1;
	list->head_h = 2 * font_height(ui_font(0)) + 8;   /* (the share above each column's name) */
	ui_on_page(list, t, page);
	const char *cols[NCOLS] = {_("Name"), _("Status"), _("CPU"), _("Memory"), _("Disk"), _("Network"), _("GPU")};
	const int widths[NCOLS] = {200, 92, 54, 72, 66, 72, 50}, right[NCOLS] = {0, 0, 1, 1, 1, 1, 1};
	ui_list_columns(list, cols, widths, right, NCOLS);
	list->on_change = picked;
	list->on_activate = activated;
	list->on_context = context;
	list->on_expand = expanded;
	list->on_header = header;
	list->draw_cell = draw_cell;
	list->draw_head = draw_head;
	end_btn = ui_add(win, UI_BUTTON, 0, 0, 80, 23, _("End Task"));
	end_btn->on_change = end_task;
	switch_btn = ui_add(win, UI_BUTTON, 0, 0, 80, 23, _("Switch To"));
	switch_btn->on_change = switch_to;
	new_btn = ui_add(win, UI_BUTTON, 0, 0, 80, 23, _("New Task..."));
	new_btn->on_change = new_task_btn;
	Widget *b[] = {end_btn, switch_btn, new_btn};
	for (int i = 0; i < 3; i++)
		ui_on_page(b[i], t, page);
	end_btn->disabled = switch_btn->disabled = 1;
}

Widget *apps_list(void)
{
	return list;
}

void apps_layout(int x, int y, int w, int h)
{
	list->x = x, list->y = y, list->w = w, list->h = h - 33;
	int rest = 0;   /* (the name takes what the others leave, by the scroll bar) */
	for (int c = 1; c < NCOLS; c++)
		rest += list->col_w[c];
	list->col_w[0] = w - rest - 22 > 140 ? w - rest - 22 : 140;
	Widget *b[] = {new_btn, switch_btn, end_btn};   /* (right to left, each as wide as its words need) */
	int bx = x + w;
	for (int i = 0; i < 3; i++) {
		int bw = ui_text_w(b[i]->text, 0) + 20;
		b[i]->w = bw < 80 ? 80 : bw;
		bx -= b[i]->w;
		b[i]->x = bx, b[i]->y = y + h - 23;
		bx -= 6;
	}
}
