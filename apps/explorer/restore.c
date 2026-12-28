/* The folder windows opened again as they were in the last session (Folder Options > View). Each window tells the window manager
 * which folders it has (a property: _DESKPAD_FOLDERS), which knows where it is and keeps the list (src/folders.c); as the next
 * session starts, that calls `deskpad-explorer --restore`, which becomes a process for each window in it. Each looks for its
 * folders first, in processes of their own and for a few seconds at most: those that are gone, or on a disk that isn't there now,
 * are left out without a word, and a network that doesn't answer keeps only itself waiting. */
#define _GNU_SOURCE
#include "window.h"
#include "config.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <dirent.h>
#include <fcntl.h>
#include <mntent.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MOST_WINDOWS 64
#define MOST_TABS 16
#define LOOK_MS 8000    /* (for a folder that's slow to answer) */
#define SLOW_MS 1000    /* (after which the windows after this one don't wait for it) */
#define TURN_MS 10000   /* (for the window before this one in the list, so they come up in the order they were opened: starting takes a
                           while when the disk has just begun to turn) */

/* the place a folder's disk is mounted at: the deepest there is over it */
static void mount_of(const char *path, char *out, size_t n)
{
	size_t best = 0;
	setf(out, n, "/");
	FILE *f = setmntent("/proc/self/mounts", "r");
	struct mntent *m;
	while (f && (m = getmntent(f))) {
		size_t l = strlen(m->mnt_dir);
		if (l > best && l > 1 && !strncmp(path, m->mnt_dir, l) && (!path[l] || path[l] == '/'))
			best = l, setf(out, n, "%s", m->mnt_dir);
	}
	if (f)
		endmntent(f);
}

/* ---------- what this window has ---------- */

void folders_tell(void)
{
	static char *told;       /* (which is shown, and the folders, as they were told last) */
	static size_t told_n;
	const char *folder[MOST_TABS];
	if (props_only || !win || !*cwd)
		return;
	int n = tab_folders(folder, LEN(folder));
	char *now = NULL, *list = NULL, mount[PATH_MAX];
	size_t now_n = 0, list_n = 0;
	FILE *f = open_memstream(&now, &now_n);
	if (!f)
		return;
	fprintf(f, "%d%c", cur + 1, 0);
	for (int i = 0; i < n; i++)
		fprintf(f, "%s%c", folder[i], 0);
	if (fclose(f) != 0 || (told && now_n == told_n && !memcmp(now, told, now_n))) {   /* (asked at every change of the window's size too) */
		free(now);
		return;
	}
	free(told);
	told = now, told_n = now_n;
	if (!(f = open_memstream(&list, &list_n)))
		return;
	fprintf(f, "%d%c", cur + 1, 0);
	for (int i = 0; i < n; i++) {
		if (strcmp(folder[i], COMPUTER))
			mount_of(folder[i], mount, sizeof mount);
		else
			*mount = 0;
		fprintf(f, "%s%c%s%c", mount, 0, folder[i], 0);
	}
	Display *d = ui_display();
	if (fclose(f) == 0)
		XChangeProperty(d, win->xwin, XInternAtom(d, "_DESKPAD_FOLDERS", False), XInternAtom(d, "UTF8_STRING", False), 8, PropModeReplace,
		                (unsigned char *)list, (int)list_n);
	free(list);
}

/* ---------- and had ---------- */

static char *folders[MOST_TABS];
static int nfolders, shown;
static int place[4], placed, desktop, maximized, minimized;
static int turn = -1, next_turn = -1;   /* (pipes: the window before this one is up when its end's closed; and this one's own) */

static void my_turn_over(void)
{
	if (next_turn >= 0)
		close(next_turn);
	next_turn = -1;
}

/* is that folder there, on the disk it was on? Asked in a process that nobody waits for: 1 written to fd when it is */
static void look(const char *path, const char *mount, int fd)
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() != 0)
			_exit(0);
		my_turn_over();
		struct stat st;
		char now[PATH_MAX], real[PATH_MAX];
		DIR *d;
		if (realpath(path, real) && stat(real, &st) == 0 && S_ISDIR(st.st_mode) && (d = opendir(real))) {   /* (opened: what mounts itself when it's
			                                                                                                asked for is, by then) */
			closedir(d);
			mount_of(real, now, sizeof now);
			if (!*mount || !strcmp(now, mount))
				(void)!write(fd, "1", 1);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

static int read_window(const Config *c, const char *section)
{
	char key[24], *path[MOST_TABS];
	int fd[MOST_TABS], there[MOST_TABS] = {0}, n = 0;
	int was = config_int(c, section, "shown", 1) - 1;
	for (int i = 0; i < MOST_TABS; i++) {
		snprintf(key, sizeof key, "folder%d", i + 1);
		const char *f = config_get(c, section, key, "");
		snprintf(key, sizeof key, "mount%d", i + 1);
		if (!*f)
			break;
		path[n] = xstrdup(f), fd[n] = -1;
		int p[2];
		if (!strcmp(f, COMPUTER))
			there[n] = 1;
		else if (*f == '/' && strlen(f) < PATH_MAX && pipe2(p, O_CLOEXEC) == 0) {
			fd[n] = p[0];
			look(f, config_get(c, section, key, ""), p[1]);
			close(p[1]);
		}
		n++;
	}
	long long began = now_ms();
	for (int i = 0; i < n; i++) {
		if (fd[i] < 0)
			continue;
		struct pollfd w = {fd[i], POLLIN, 0};
		char yes;
		int came = poll(&w, 1, imax((int)(began + SLOW_MS - now_ms()), 0));
		if (came == 0) {
			my_turn_over();
			came = poll(&w, 1, imax((int)(began + LOOK_MS - now_ms()), 0));
		}
		there[i] = came == 1 && read(fd[i], &yes, 1) == 1;
		close(fd[i]);
	}
	for (int i = 0; i < n; i++) {
		if (!there[i]) {
			free(path[i]);
			continue;
		}
		if (i <= was)   /* (the one that was shown; gone, the one before it) */
			shown = nfolders;
		folders[nfolders++] = path[i];
	}
	placed = sscanf(config_get(c, section, "place", ""), "%d %d %d %d", &place[0], &place[1], &place[2], &place[3]) == 4 &&
	         place[2] > 0 && place[3] > 0 && place[2] < 32768 && place[3] < 32768 && abs(place[0]) < 32768 && abs(place[1]) < 32768;
	desktop = clampi(config_int(c, section, "desktop", 0), -1, 100);
	maximized = config_bool(c, section, "maximized", 0), minimized = config_bool(c, section, "minimized", 0);
	return nfolders > 0;
}

int restore_main(void)
{
	char path[PATH_MAX];
	struct stat st;
	config_state_path(path, sizeof path, "folders.open");
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 8 << 20)
		return 0;
	Config *c = config_load(path);
	unlink(path);   /* (once: whatever becomes of them) */
	for (int i = 1; i <= MOST_WINDOWS; i++) {
		char section[24];
		int p[2];
		snprintf(section, sizeof section, "window%d", i);
		if (!*config_get(c, section, "folder1", "") || pipe2(p, O_CLOEXEC) != 0)
			break;
		pid_t pid = fork();
		if (pid == 0) {
			close(p[0]);
			next_turn = p[1];
			int any = read_window(c, section);
			config_free(c);
			if (!any)
				_exit(0);
			return 1;
		}
		close(p[1]);
		if (turn >= 0)
			close(turn);
		turn = p[0];
	}
	config_free(c);
	return 0;
}

const char *restore_first(void)
{
	return folders[shown];
}

void restore_place(void)
{
	Display *d = ui_display();
	Window w = win->xwin;
	tabs_again(folders, nfolders, shown);
	for (int i = 0; i < nfolders; i++)
		free(folders[i]);
	nfolders = 0;
	if (placed) {
		XSizeHints h = {0};
		long given;
		XGetWMNormalHints(d, w, &h, &given);
		h.flags |= USPosition | USSize;   /* (as if the user had said where: it isn't put anywhere else) */
		XSetWMNormalHints(d, w, &h);
		XMoveResizeWindow(d, w, place[0], place[1], (unsigned)place[2], (unsigned)place[3]);
	}
	long on = desktop;
	XChangeProperty(d, w, XInternAtom(d, "_NET_WM_DESKTOP", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&on, 1);
	if (maximized) {
		Atom both[2] = {XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_VERT", False), XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_HORZ", False)};
		XChangeProperty(d, w, XInternAtom(d, "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)both, 2);
	}
	XWMHints *wh = minimized ? XGetWMHints(d, w) : NULL;
	if (minimized && (wh || (wh = XAllocWMHints()))) {
		wh->flags |= StateHint, wh->initial_state = IconicState;
		XSetWMHints(d, w, wh);
		XFree(wh);
	}
	struct pollfd before = {turn, 0, 0};   /* (its other end closed: POLLHUP) */
	if (turn >= 0) {
		poll(&before, 1, TURN_MS);
		close(turn);
	}
}

void restore_shown(void)
{
	XSync(ui_display(), False);
	my_turn_over();
}
