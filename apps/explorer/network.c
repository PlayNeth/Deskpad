/* Network Neighborhood / Map Network Drive (SMB and SFTP) for Explorer:
 * connects via `gio mount` (GVfs FUSE) or `sshfs` fallback, saves bookmarks in ~/.config/deskpad/network.conf,
 * and exposes mounted network paths to Explorer. */
#define _GNU_SOURCE
#include "explorer.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_NET_PLACES 32

typedef struct {
	char name[128];
	char uri[512];
} NetPlace;

static NetPlace places[MAX_NET_PLACES];
static int nplaces;
static UiWindow *dlg;
static Widget *e_uri, *e_name, *c_save, *l_saved, *b_conn, *b_rem, *b_disc;
static void (*on_open_cb)(const char *path);

static int has_cmd(const char *cmd)
{
	const char *path = getenv("PATH");
	if (!path)
		return 0;
	char buf[PATH_MAX];
	for (const char *p = path; *p;) {
		size_t l = strcspn(p, ":");
		snprintf(buf, sizeof buf, "%.*s/%s", (int)l, p, cmd);
		if (access(buf, X_OK) == 0)
			return 1;
		p += l + (p[l] == ':');
	}
	return 0;
}

static int run_sync(char *const argv[], char *err, size_t errn)
{
	if (err && errn)
		err[0] = 0;
	int p[2];
	if (pipe(p) != 0)
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		close(p[0]);
		dup2(p[1], 1);
		dup2(p[1], 2);
		close(p[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return -1;
	}
	size_t len = 0;
	char drain[256];
	for (;;) {
		ssize_t r = read(p[0], drain, sizeof drain);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		if (err && errn > 1 && len < errn - 1) {
			size_t take = (size_t)r < errn - 1 - len ? (size_t)r : errn - 1 - len;
			memcpy(err + len, drain, take);
			len += take;
		}
	}
	if (err && errn)
		err[len] = 0;
	close(p[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void net_load(void)
{
	nplaces = 0;
	char path[1024], line[700];
	config_path(path, sizeof path, "network.conf");
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	while (nplaces < MAX_NET_PLACES && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *tab = strchr(line, '\t');
		if (!tab || !*line || line[0] == '#')
			continue;
		*tab = 0;
		snprintf(places[nplaces].name, sizeof places[0].name, "%.127s", line);
		snprintf(places[nplaces].uri, sizeof places[0].uri, "%.511s", tab + 1);
		nplaces++;
	}
	fclose(f);
}

static void net_save(void)
{
	char path[1024], tmp[1100];
	config_path(path, sizeof path, "network.conf");
	char dir[1024];
	snprintf(dir, sizeof dir, "%s", path);
	char *sl = strrchr(dir, '/');
	if (sl) {
		*sl = '\0';
		mkdir(dir, 0755);
	}
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	fprintf(f, "# Saved network locations (name<TAB>uri)\n");
	for (int i = 0; i < nplaces; i++)
		fprintf(f, "%s\t%s\n", places[i].name, places[i].uri);
	if (fclose(f) != 0 || rename(tmp, path) != 0)
		unlink(tmp);
}

static int gvfs_kv_match(const char *name, const char *key, const char *val)
{
	if (!*val)
		return 1;
	size_t kl = strlen(key), vl = strlen(val);
	for (const char *p = name; (p = strcasestr(p, key)); p += kl) {
		if (p != name && p[-1] != ':' && p[-1] != ',')
			continue;
		const char *v = p + kl;
		if (!strncasecmp(v, val, vl) && (v[vl] == 0 || v[vl] == ','))
			return 1;
	}
	return 0;
}

static void gvfs_find_mount(const char *uri, char *out, size_t outn)
{
	out[0] = 0;
	const char *rtd = getenv("XDG_RUNTIME_DIR");
	if (!rtd || !*rtd)
		return;
	char gdir[PATH_MAX];
	snprintf(gdir, sizeof gdir, "%s/gvfs", rtd);
	int is_smb = !strncasecmp(uri, "smb://", 6);
	int is_sftp = !strncasecmp(uri, "sftp://", 7);
	const char *rest = uri + (is_smb ? 6 : is_sftp ? 7 : 0);
	const char *at = strchr(rest, '@');
	const char *host_p = at ? at + 1 : rest;
	char host[256], share[256] = "";
	size_t hlen = strcspn(host_p, ":/");
	snprintf(host, sizeof host, "%.*s", (int)hlen, host_p);
	if (is_smb) {
		const char *sl = strchr(host_p, '/');
		if (sl && sl[1])
			snprintf(share, sizeof share, "%.*s", (int)strcspn(sl + 1, "/"), sl + 1);
	}
	DIR *d = opendir(gdir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.')
			continue;
		if (is_smb && !strncmp(de->d_name, "smb-share:", 10)) {
			if (gvfs_kv_match(de->d_name, "server=", host) && gvfs_kv_match(de->d_name, "share=", share)) {
				snprintf(out, outn, "%s/%s", gdir, de->d_name);
				break;
			}
		} else if (is_sftp && !strncmp(de->d_name, "sftp:", 5)) {
			if (gvfs_kv_match(de->d_name, "host=", host)) {
				snprintf(out, outn, "%s/%s", gdir, de->d_name);
				break;
			}
		}
	}
	closedir(d);
}

static void sanitize_dir(const char *s, char *out, size_t n)
{
	size_t o = 0;
	for (; *s && o + 1 < n; s++) {
		char ch = isalnum((unsigned char)*s) || *s == '-' || *s == '_' || (*s == '.' && o > 0) ? *s : '_';
		out[o++] = ch;
	}
	out[o] = 0;
	if (!strcmp(out, ".") || !strcmp(out, ".."))
		snprintf(out, n, "net");
}

static void net_mount_base(char *out, size_t n)
{
	const char *rtd = getenv("XDG_RUNTIME_DIR");
	if (rtd && *rtd)
		snprintf(out, n, "%s/deskpad-net", rtd);
	else
		snprintf(out, n, "/tmp/deskpad-net-%lu", (unsigned long)getuid());
}

int network_mount_uri(const char *uri, char *mount_out, size_t mount_n, char *err, size_t errn)
{
	mount_out[0] = 0;
	if (err && errn)
		err[0] = 0;
	char norm[512];
	if (!strncasecmp(uri, "ssh://", 6)) {
		snprintf(norm, sizeof norm, "sftp://%s", uri + 6);
		uri = norm;
	}
	if (strncasecmp(uri, "smb://", 6) != 0 && strncasecmp(uri, "sftp://", 7) != 0) {
		if (err && errn)
			snprintf(err, errn, "%s", _("Enter an smb:// or sftp:// address."));
		return -1;
	}
	if (has_cmd("gio")) {
		char *argv[] = {"gio", "mount", "--", (char *)uri, NULL};
		char gerr[512] = "";
		int rc = run_sync(argv, gerr, sizeof gerr);
		gvfs_find_mount(uri, mount_out, mount_n);
		if (*mount_out)
			return 0;
		if (rc == 0) {
			if (err && errn)
				snprintf(err, errn, "%s", _("Mounted, but GVfs FUSE directory was not found."));
			return -1;
		}
		if (strncasecmp(uri, "smb://", 6) == 0) {
			if (err && errn)
				snprintf(err, errn, "%s\n\n%s",
				         _("Couldn't connect to the SMB share (install gvfs-smb if missing)."), gerr);
			return -1;
		}
	}
	if (strncasecmp(uri, "sftp://", 7) == 0 && has_cmd("sshfs")) {
		char base[PATH_MAX], tag[128], spec[600], hostpart[512], port[16] = "";
		net_mount_base(base, sizeof base);
		mkdir(base, 0700);
		sanitize_dir(uri + 7, tag, sizeof tag);
		snprintf(mount_out, mount_n, "%s/%s", base, *tag ? tag : "sftp");
		mkdir(mount_out, 0700);
		const char *rest = uri + 7, *sl = strchr(rest, '/');
		snprintf(hostpart, sizeof hostpart, "%.*s", sl ? (int)(sl - rest) : (int)strlen(rest), rest);
		char *at = strchr(hostpart, '@');
		char *col = strrchr(at ? at + 1 : hostpart, ':');
		if (col && col[1] && isdigit((unsigned char)col[1])) {
			snprintf(port, sizeof port, "%.15s", col + 1);
			*col = 0;
		}
		snprintf(spec, sizeof spec, "%s:%s", hostpart, sl ? sl : "/");
		char *argv[9];
		int ac = 0;
		argv[ac++] = "sshfs";
		argv[ac++] = "-o";
		argv[ac++] = "BatchMode=yes,ConnectTimeout=8";
		if (*port) {
			argv[ac++] = "-p";
			argv[ac++] = port;
		}
		argv[ac++] = "--";
		argv[ac++] = spec;
		argv[ac++] = mount_out;
		argv[ac] = NULL;
		if (run_sync(argv, err, errn) == 0)
			return 0;
		mount_out[0] = 0;
		return -1;
	}
	if (err && errn)
		snprintf(err, errn, "%s",
		         strncasecmp(uri, "smb://", 6) == 0 ? _("Install gvfs-smb to connect to Windows/SMB shares.")
		                                            : _("Install gvfs or sshfs to connect to SFTP locations."));
	return -1;
}

static int network_unmount_uri(const char *uri)
{
	char norm[512];
	if (!strncasecmp(uri, "ssh://", 6)) {
		snprintf(norm, sizeof norm, "sftp://%s", uri + 6);
		uri = norm;
	}
	if (has_cmd("gio")) {
		char *argv[] = {"gio", "mount", "-u", "--", (char *)uri, NULL};
		if (run_sync(argv, NULL, 0) == 0)
			return 0;
	}
	if (strncasecmp(uri, "sftp://", 7) == 0) {
		char base[PATH_MAX], tag[128], mp[PATH_MAX + 140];
		net_mount_base(base, sizeof base);
		sanitize_dir(uri + 7, tag, sizeof tag);
		snprintf(mp, sizeof mp, "%s/%s", base, *tag ? tag : "sftp");
		char *argv[] = {"fusermount3", "-u", "--", mp, NULL};
		if (run_sync(argv, NULL, 0) == 0)
			return 0;
	}
	return -1;
}

static void refresh_saved(void)
{
	char rows[MAX_NET_PLACES][680];
	const char *items[MAX_NET_PLACES];
	for (int i = 0; i < nplaces; i++) {
		snprintf(rows[i], sizeof rows[0], "%.127s\t%.511s", places[i].name, places[i].uri);
		items[i] = rows[i];
	}
	ui_set_items(l_saved, items, nplaces);
	int sel = l_saved->value;
	b_rem->disabled = sel < 0;
	b_disc->disabled = sel < 0;
}

static void saved_picked(Widget *w)
{
	int i = w->value;
	b_rem->disabled = i < 0;
	b_disc->disabled = i < 0;
	if (i >= 0 && i < nplaces) {
		ui_set_text(e_name, places[i].name);
		ui_set_text(e_uri, places[i].uri);
	}
	ui_redraw(dlg);
}

static void do_connect(Widget *w)
{
	(void)w;
	char uri[512], name[128], mp[PATH_MAX], err[600];
	snprintf(uri, sizeof uri, "%.511s", e_uri->text);
	snprintf(name, sizeof name, "%.127s", e_name->text);
	if (!*uri)
		return;
	if (!*name)
		snprintf(name, sizeof name, "%.127s", uri);
	if (c_save->value) {
		int found = -1;
		for (int i = 0; i < nplaces; i++)
			if (!strcmp(places[i].uri, uri)) {
				found = i;
				break;
			}
		if (found < 0 && nplaces < MAX_NET_PLACES)
			found = nplaces++;
		if (found >= 0) {
			snprintf(places[found].name, sizeof places[0].name, "%s", name);
			snprintf(places[found].uri, sizeof places[0].uri, "%s", uri);
			net_save();
			refresh_saved();
		}
	}
	if (network_mount_uri(uri, mp, sizeof mp, err, sizeof err) != 0) {
		ui_message(_("Map Network Drive"), *err ? err : _("Could not connect to the network location."));
		return;
	}
	void (*cb)(const char *) = on_open_cb;
	ui_close(dlg);
	if (cb)
		cb(mp);
}

static void do_remove(Widget *w)
{
	(void)w;
	int i = l_saved->value;
	if (i < 0 || i >= nplaces)
		return;
	memmove(places + i, places + i + 1, (size_t)(nplaces - i - 1) * sizeof *places);
	nplaces--;
	net_save();
	l_saved->value = -1;
	refresh_saved();
	ui_redraw(dlg);
}

static void do_disconnect(Widget *w)
{
	(void)w;
	int i = l_saved->value;
	if (i < 0 || i >= nplaces)
		return;
	if (network_unmount_uri(places[i].uri) == 0)
		ui_message(_("Map Network Drive"), _("The network location was disconnected."));
	else
		ui_message(_("Map Network Drive"), _("The network location isn't currently mounted."));
}

static void do_close(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

void network_open_dialog(UiWindow *owner, void (*on_mounted)(const char *path))
{
	on_open_cb = on_mounted;
	if (dlg) {
		XRaiseWindow(ui_display(), dlg->xwin);
		return;
	}
	net_load();
	int W = 450, H = 320;
	dlg = ui_window(_("Map Network Drive"), W, H, 1);
	if (!dlg)
		return;
	if (owner)
		XSetTransientForHint(ui_display(), dlg->xwin, owner->xwin);
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 12, W - 24, 30,
	       _("Connect to an SMB (Windows/Samba) or SFTP network folder and open it in Explorer."));
	ui_add(dlg, UI_LABEL, 12, 50, 76, 16, _("Address:"));
	e_uri = ui_add(dlg, UI_EDIT, 92, 47, W - 104, 21, "");
	e_uri->hint = "smb://server/share  |  sftp://user@host/path";
	e_uri->on_activate = do_connect;
	ui_add(dlg, UI_LABEL, 12, 78, 76, 16, _("Name:"));
	e_name = ui_add(dlg, UI_EDIT, 92, 75, W - 104, 21, "");
	c_save = ui_add(dlg, UI_CHECK, 92, 102, W - 104, 18, _("Save to network places"));
	c_save->value = 1;
	ui_add(dlg, UI_LABEL, 12, 128, W - 24, 16, _("Saved network locations:"));
	l_saved = ui_add(dlg, UI_LIST, 12, 146, W - 24, 122, "");
	l_saved->view = UI_VIEW_DETAILS;
	l_saved->full_row = 1;
	const char *const cols[] = {_("Name"), _("Address")};
	const int widths[] = {140, 270}, right[] = {0, 0};
	ui_list_columns(l_saved, cols, widths, right, 2);
	l_saved->on_change = saved_picked;
	l_saved->on_activate = do_connect;
	b_rem = ui_add(dlg, UI_BUTTON, 12, H - 35, 84, 23, _("Remove"));
	b_disc = ui_add(dlg, UI_BUTTON, 102, H - 35, 96, 23, _("Disconnect"));
	b_conn = ui_add(dlg, UI_BUTTON, W - 172, H - 35, 80, 23, _("Connect"));
	Widget *b_close = ui_add(dlg, UI_BUTTON, W - 86, H - 35, 74, 23, _("Close"));
	b_conn->is_default = 1;
	b_close->is_cancel = 1;
	b_rem->on_change = do_remove;
	b_disc->on_change = do_disconnect;
	b_conn->on_change = do_connect;
	b_close->on_change = do_close;
	refresh_saved();
	dlg->focus = e_uri;
	ui_show(dlg);
}
