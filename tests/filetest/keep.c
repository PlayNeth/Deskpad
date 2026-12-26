/* What every program does with the user's files by the shared functions: settings and lists saved (through a link, with
   the permissions there were, on a full disk, over what couldn't be read), addresses escaped, the user's folders found,
   programs started, games and what starts with the session kept as they were written. Prints problems only. */
#define _GNU_SOURCE
#include "autostart.h"
#include "config.h"
#include "deskfile.h"
#include "games.h"
#include "recent.h"
#include "sys.h"
#include "util.h"
#include "winrules.h"

#include <errno.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("keep.c:%d ", __LINE__); printf(__VA_ARGS__); printf("\n"); bad = 1; } } while (0)

static void put(const char *path, const char *s)
{
	FILE *f = fopen(path, "w");
	if (f)
		fputs(s, f), fclose(f);
}

static int holds(const char *path, const char *s)
{
	char *t = config_read_text(path, 1 << 20);
	int same = t && !strcmp(t, s);
	free(t);
	return same;
}

static void saving(const char *home)
{
	char link[PATH_MAX], real[PATH_MAX], big[9000];
	struct stat st;
	config_path(link, sizeof link, "a.conf");
	config_make_dirs_for(link, 0755);
	snprintf(real, sizeof real, "%s/dotfiles.conf", home);
	put(real, "[a]\nx = 1\n"), chmod(real, 0600);
	CHECK(symlink(real, link) == 0, "no link could be made");
	Config *c = config_load(link);
	config_set(c, "a", "x", "2");
	CHECK(config_save(c, link) == 0 && holds(real, "[a]\nx = 2\n"), "a settings file that's a link: what it points at isn't written");
	config_free(c);
	CHECK(lstat(link, &st) == 0 && S_ISLNK(st.st_mode), "the link was replaced by a file");
	CHECK(stat(real, &st) == 0 && (st.st_mode & 0777) == 0600, "the permissions it had are gone: %o", st.st_mode & 0777);

	struct rlimit was, none;
	getrlimit(RLIMIT_NOFILE, &was), none = was, none.rlim_cur = 3;
	setrlimit(RLIMIT_NOFILE, &none);   /* (it's there, and can't be opened) */
	c = config_load(link);
	setrlimit(RLIMIT_NOFILE, &was);
	config_set(c, "b", "y", "1");
	CHECK(config_save(c, link) != 0 && holds(real, "[a]\nx = 2\n"), "settings that couldn't be read were saved over");
	config_free(c);

	memset(big, 'x', sizeof big);
	struct rlimit full = {4096, RLIM_INFINITY};
	getrlimit(RLIMIT_FSIZE, &was);
	signal(SIGXFSZ, SIG_IGN);
	setrlimit(RLIMIT_FSIZE, &full);   /* (as a disk that fills up) */
	int r = save_text(link, big, sizeof big), why = errno;
	full.rlim_cur = was.rlim_cur, setrlimit(RLIMIT_FSIZE, &full);
	CHECK(r != 0 && why == EFBIG, "a full disk isn't told of (%d, %s)", r, strerror(why));
	CHECK(holds(real, "[a]\nx = 2\n"), "a full disk cost the file there was");
}

static void folders(const char *home)
{
	char p[PATH_MAX], want[PATH_MAX], dirs[4][512];
	setenv("XDG_DATA_HOME", "not/whole", 1);   /* (the spec: one that isn't absolute isn't one) */
	config_data_path(p, sizeof p, "x"), snprintf(want, sizeof want, "%s/.local/share/x", home);
	CHECK(!strcmp(p, want), "the user's data: %s", p);
	unsetenv("XDG_DATA_HOME");
	setenv("XDG_CACHE_HOME", "/c", 1), config_cache_path(p, sizeof p, "x"), unsetenv("XDG_CACHE_HOME");
	CHECK(!strcmp(p, "/c/x"), "the user's cache: %s", p);
	setenv("XDG_DATA_DIRS", "/one:two:/three", 1);
	int n = config_data_dirs(dirs, 4, "sounds");
	unsetenv("XDG_DATA_DIRS");
	CHECK(n == 3 && !strcmp(dirs[1], "/one/sounds") && !strcmp(dirs[2], "/three/sounds"), "the data folders: %d", n);
}

static void addresses(void)
{
	static const char *const paths[] = {"/a b/100%2d.txt", "/ção/#1?.png", "/x%", "/tab\there", "/日本"};
	char e[300], b[300];
	for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
		url_escape(paths[i], e, sizeof e, ""), url_unescape(e, b, sizeof b, "");
		CHECK(!strcmp(paths[i], b) && !strpbrk(e, " #?\t"), "%s became %s, then %s", paths[i], e, b);
	}
	url_unescape("/a%00b%zz%4", b, sizeof b, "");
	CHECK(!strcmp(b, "/a%00b%zz%4"), "what isn't an escape: %s", b);
	size_t n = url_escape("áááááááá", e, 10, "");
	CHECK(n < 10 && !e[n] && n % 3 == 0, "cut in the middle of an escape: %s", e);
}

static void in_env(void *arg) { setenv("FROM_READY", arg, 1); }

static void started(const char *home)
{
	char out[PATH_MAX], want[PATH_MAX + 40], cmd[PATH_MAX + 200];
	snprintf(out, sizeof out, "%s/started", home);
	snprintf(cmd, sizeof cmd, "{ echo $FROM_READY; pwd; grep SigIgn /proc/self/status | tr -d '\\t'; } > '%s.t'; mv '%s.t' '%s'", out, out, out);
	signal(SIGPIPE, SIG_IGN), signal(SIGCHLD, SIG_IGN);
	char *argv[] = {"sh", "-c", cmd, NULL};
	CHECK(sys_spawn_in(argv, "/usr", in_env, "yes") == 0, "nothing started");
	for (int i = 0; i < 100 && access(out, F_OK) != 0; i++)
		usleep(50000);
	signal(SIGPIPE, SIG_DFL), signal(SIGCHLD, SIG_DFL);
	char *t = config_read_text(out, 4096), *ign = t ? strstr(t, "SigIgn:") : NULL;
	snprintf(want, sizeof want, "yes\n/usr\n");
	CHECK(t && !strncmp(t, want, strlen(want)), "what was started: %s", t ? t : "nothing");
	CHECK(ign && !(strtoull(ign + 7, NULL, 16) & (1ull << (SIGPIPE - 1) | 1ull << (SIGCHLD - 1))), "it started with signals ignored: %s", ign ? ign : "");
	free(t);
}

static void kept(const char *home)
{
	Games g = {0}, h;
	const char *exe = "C:\\new\\tomb.exe", *cmd = "wine \"C:\\games\\tomb\\x86\\run.exe\"";
	games_defaults(&g.global);
	games_add(&g, "Tomb", exe, cmd);
	CHECK(games_save(&g) == 0, "the games weren't saved");
	games_load(&h);
	CHECK(h.n == 1 && !strcmp(h.games[0].match, exe) && !strcmp(h.games[0].command, cmd), "a game's Windows path came back another");
	games_free(&g), games_free(&h);

	char p[PATH_MAX], f[PATH_MAX], b[3 * PATH_MAX];
	static Autostart a[64];
	config_user_file(p, sizeof p, "autostart/quoted.desktop"), config_make_dirs_for(p, 0755);
	put(p, "[Desktop Entry]\nType=Application\nName=Quoted\nExec=\"/bin/sh\" --quiet\n");
	int n = autostart_list(a, 64), at = -1;
	for (int i = 0; i < n; i++)
		at = !strcmp(a[i].id, "quoted.desktop") ? i : at;
	CHECK(at >= 0 && !a[at].missing, "a program whose path is in quotes counts as missing");

	config_data_path(p, sizeof p, "recently-used.xbel"), config_make_dirs_for(p, 0755);
	snprintf(f, sizeof f, "%s/Tom & Jerry's.txt", home), put(f, "x");
	snprintf(b, sizeof b, "<xbel>\n  <bookmark href=\"file://%s/Tom%%20&amp;%%20Jerry&apos;s.txt\" added=\"2026-01-01T00:00:00Z\" "
	         "modified=\"2026-01-01T00:00:00Z\" visited=\"x\">\n  </bookmark>\n</xbel>\n", home);
	put(p, b), chmod(p, 0600);
	static Recent r[8];
	CHECK(recent_list(r, 8) == 1 && !strcmp(r[0].path, f), "GTK's & and ' in a recent file's name: %s", r[0].path);
	recent_note(f, "Notepad", "deskpad-notepad %u");
	struct stat st;
	CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0600 && recent_list(r, 8) == 1, "the list of recent files: %o, %d in it",
	      st.st_mode & 0777, recent_list(r, 8));
}

/* programs' .desktop files, and the rules for their windows */
static void programs(void)
{
	char p[PATH_MAX], q[PATH_MAX], exec[256] = "";
	config_data_path(p, sizeof p, "applications/it.desktop"), config_make_dirs_for(p, 0755);
	config_data_path(q, sizeof q, "applications/it (2).desktop");
	put(p, "[Desktop Entry]\nName[xx]=No\n Name = It\\sis \nExec=sh -c \"echo \\\"hi\\\"\"\n[Desktop Action a]\nName=Other\nExec=no\n");
	DeskFile d;
	CHECK(deskfile_open(&d, p), "a .desktop file that's there isn't read");
	while (deskfile_next(&d))
		if (!strcmp(d.key, "Exec"))
			deskfile_unescape(d.value), snprintf(exec, sizeof exec, "%s", d.value);
	CHECK(!strcmp(d.name, "It is"), "its name: %s", d.name);
	CHECK(!strcmp(exec, "sh -c \"echo \\\"hi\\\"\""), "its command, with quotes inside quotes: %s", exec);
	struct stat st;
	CHECK(deskfile_copy(p, q, 1) == 0 && stat(q, &st) == 0 && (st.st_mode & 0777) == 0755, "its copy on the desktop");
	CHECK(deskfile_copy(p, q, 1) != 0, "a copy over one that's there");

	WinRule r[3];
	config_path(p, sizeof p, "rules.conf");
	put(p, "# mine\n[Gimp]\ndesktop = all\n no_frame=1\n[xterm]\nmonitor=2\ndesktop=3\n[c]\n[one too many]\nabove=1\n");
	int n = winrules_read(r, 3);
	CHECK(n == 3 && r[0].desktop == -1 && r[0].no_frame == 1 && r[0].above == -1 && r[1].monitor == 2 && r[1].desktop == 3 &&
	      r[2].above == -1, "the windows' rules: %d read", n);
	CHECK(winrules_write(r, 2) == 0 && holds(p, "# Per-application window rules (matched by WM_CLASS)\n[Gimp]\nno_frame = true\n"
	      "desktop = all\n[xterm]\ndesktop = 3\nmonitor = 2\n"), "the windows' rules as they're written");
}

int main(void)
{
	const char *home = getenv("HOME");
	saving(home), folders(home), addresses(), started(home), kept(home), programs();
	return bad;
}
