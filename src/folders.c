/* The folder windows that were open as the session ended, for them to be opened again as the next one starts (Folder Options >
 * View; off unless it's asked for). Explorer says which folders each of its windows has, in a property on it; where the window is,
 * is known here. What's open is written down a few seconds after it changes, not only as the session ends: the computer may be
 * shut down from elsewhere, or the session cut short. As it ends in the usual way what's open then is written, before the windows
 * are closed, and nothing after that. The list is ~/.local/state/deskpad/folders, only the user's to read; Explorer opens what's
 * in it (deskpad-explorer --restore), and looks for the folders there, so one on a slow disk keeps nothing waiting here. */
#include "deskpad.h"
#include "config.h"
#include "util.h"

#include <X11/Xatom.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAVE_MS 4000       /* (after it changed; changes meanwhile go with it) */
#define CLOSING_MS 120000  /* (the computer's being shut down: the windows going meanwhile aren't news) */
#define MOST 64            /* windows */

static Atom a_folders;
static unsigned long saved;   /* (how things stood as they were written last: 0, not yet) */
static long due, quiet_till;  /* (0: nothing to write; till when nothing's written, -1: for good) */

static void list_path(char *out, size_t n, const char *end)
{
	char name[32];
	snprintf(name, sizeof name, "folders%s", end);
	config_state_path(out, n, name);
}

static void forget(void)
{
	char path[1024];
	list_path(path, sizeof path, "");
	unlink(path);
	list_path(path, sizeof path, ".open");
	unlink(path);
}

void folders_client(Client *c)   /* (a new window, or its folders have changed) */
{
	static unsigned gen;
	Atom type;
	int fmt;
	unsigned long n = 0, after;
	unsigned char *data = NULL;
	if (!a_folders)
		a_folders = XInternAtom(dpy, "_DESKPAD_FOLDERS", False);
	c->folders = XGetWindowProperty(dpy, c->win, a_folders, 0, 0, False, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success &&
	             type != None ? ++gen : 0;
	if (data)
		XFree(data);
}

void folders_property(Client *c, Atom a)
{
	if (a_folders && a == a_folders)
		folders_client(c);
}

/* where a window is, as it's to be again: its own place when it's maximized or covers the screen */
static void place_of(const Client *c, int p[4])
{
	int own = c->maximized || c->fullscreen;
	p[0] = own ? c->sx : c->x, p[1] = own ? c->sy : c->y, p[2] = own ? c->sw : c->w, p[3] = own ? c->sh : c->h;
}

/* how things stand, in a number (never 0) */
static unsigned long standing(void)
{
	unsigned long h = 5381;
	for (const Client *c = clients; c; c = c->next)
		if (c->folders) {
			int p[4];
			place_of(c, p);
			const unsigned long v[] = {c->folders, (unsigned long)p[0], (unsigned long)p[1], (unsigned long)p[2], (unsigned long)p[3],
			                           (unsigned long)c->desktop, (unsigned long)(c->maximized * 2 + c->iconic)};
			for (int i = 0; i < LEN(v); i++)
				h = h * 1000003 ^ v[i];
		}
	return h ? h : 1;
}

/* a window's folders in the list: "which is shown", then for each the place its disk is mounted at, and the folder */
static void write_folders(Config *to, const char *section, const char *p, const char *end)
{
	char key[24];
	config_set(to, section, "shown", p);
	p += strlen(p) + 1;
	for (int i = 1; p < end && i <= MOST; i++) {
		const char *folder = p + strlen(p) + 1;
		if (folder >= end)
			break;
		snprintf(key, sizeof key, "mount%d", i);
		config_set(to, section, key, p);
		snprintf(key, sizeof key, "folder%d", i);
		config_set(to, section, key, folder);
		p = folder + strlen(folder) + 1;
	}
}

static void save(void)
{
	char path[1024];
	int n = 0;
	saved = standing(), due = 0;
	list_path(path, sizeof path, "");
	Config *to = config_load("");
	for (const Client *c = clients; c && n < MOST; c = c->next) {
		Atom type;
		int fmt, p[4];
		unsigned long len = 0, after;
		unsigned char *data = NULL;
		if (!c->folders || XGetWindowProperty(dpy, c->win, a_folders, 0, 65536, False, AnyPropertyType, &type, &fmt, &len, &after, &data) != Success)
			continue;
		if (data && fmt == 8 && len > 1 && !after) {   /* (Xlib puts a 0 after it) */
			char section[24], v[64];
			snprintf(section, sizeof section, "window%d", ++n);
			place_of(c, p);
			snprintf(v, sizeof v, "%d %d %d %d", p[0], p[1], p[2], p[3]);
			config_set(to, section, "place", v);
			config_set_int(to, section, "desktop", c->desktop);
			config_set_bool(to, section, "maximized", c->maximized);
			config_set_bool(to, section, "minimized", c->iconic);
			write_folders(to, section, (const char *)data, (const char *)data + len);
		}
		if (data)
			XFree(data);
	}
	if (n) {
		config_make_dirs_for(path, 0755);
		int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);   /* (there before it's written, for only the user to read: a file that's saved
		                                                                keeps who may) */
		if (fd >= 0 && fchmod(fd, 0600) == 0)
			config_save(to, path);
		if (fd >= 0)
			close(fd);
	} else
		unlink(path);
	config_free(to);
}

/* the settings were read */
void folders_apply(void)
{
	if (!settings.reopen_folders)
		forget(), saved = 0, due = 0;
}

/* the session starts: those of the last one, once (they're taken out of the list before they're opened) */
void folders_restore(void)
{
	char path[1024], open_path[1024];
	list_path(path, sizeof path, ""), list_path(open_path, sizeof open_path, ".open");
	if (settings.reopen_folders && rename(path, open_path) == 0)
		spawn("command -v deskpad-explorer >/dev/null 2>&1 && exec deskpad-explorer --restore");
}

/* the session's ending: as things are now, the windows still open; or it isn't after all */
void folders_ending(int is)
{
	if (!is) {
		quiet_till = 0;
		return;
	}
	if (settings.reopen_folders && !quiet_till)
		save();
	quiet_till = -1;
}

/* the computer's asked to shut down: were it to go on, it's written down as before after a while */
void folders_shutting_down(void)
{
	quiet_till = now_ms() + CLOSING_MS;
}

int folders_tick(void)
{
	if (!settings.reopen_folders || quiet_till < 0)
		return -1;
	long now = now_ms();
	if (quiet_till && now < quiet_till)
		return (int)(quiet_till - now);
	quiet_till = 0;
	if (standing() == saved) {
		due = 0;
		return -1;
	}
	if (!due)
		due = now + SAVE_MS;
	if (now >= due) {
		save();
		return -1;
	}
	return (int)(due - now);
}
