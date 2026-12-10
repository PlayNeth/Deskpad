/* What Folder Options (common/folderopts.c) sets that the rest of Explorer asks about: how Windows programs
 * (.exe, .msi, .bat) are run, and whether removable disks are mounted when they're plugged in. They go through Wine (or what's set instead: a Wine of one's own, umu-run for
 * Proton), started in the program's own folder: many games look for their files next to themselves.
 * explorer.conf:
 *   [windows] command = wine           (a command line: words, quotes and VAR=value as the shell reads them)
 *             prefix = ~/Games/wine     (WINEPREFIX; empty: Wine's own, ~/.wine) */
#define _GNU_SOURCE
#include "explorer.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define DEFAULT_COMMAND "wine"

static char command[1024] = DEFAULT_COMMAND, prefix[PATH_MAX];
static int automount_on;

void options_load(void)
{
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	const char *v = config_get(c, "windows", "command", DEFAULT_COMMAND);
	snprintf(command, sizeof command, "%s", *v ? v : DEFAULT_COMMAND);
	snprintf(prefix, sizeof prefix, "%s", config_get(c, "windows", "prefix", ""));
	automount_on = config_bool(c, "disks", "automount", 0);
	config_free(c);
}

int options_automount(void)
{
	return automount_on;
}

/* ---------- Windows programs ---------- */

int windows_kind(const char *type, const char *name)
{
	static const char *const exe[] = {"application/x-msdownload", "application/x-ms-dos-executable",
	                                  "application/vnd.microsoft.portable-executable", "application/x-dosexec",
	                                  "application/x-ms-ne-executable"};
	for (size_t i = 0; type && i < sizeof exe / sizeof *exe; i++)
		if (!strcmp(type, exe[i]))
			return WIN_EXE;
	if (type && !strcmp(type, "application/x-msi"))
		return WIN_MSI;
	const char *dot = name ? strrchr(name, '.') : NULL;
	if ((type && !strcmp(type, "application/x-bat")) || (dot && !strcasecmp(dot, ".cmd")))
		return WIN_BAT;
	return 0;
}

/* ~ and ~/ at the start, as the shell would */
static void expand_home(const char *in, char *out, size_t n)
{
	const char *home = getenv("HOME");
	if (in[0] == '~' && (in[1] == '/' || !in[1]))
		snprintf(out, n, "%s%s", home ? home : "", in + 1);
	else
		snprintf(out, n, "%s", in);
}

/* the program the command line runs (past VAR=value and env), found on PATH: 0 when it isn't */
static int command_found(const char *cmd)
{
	char words[1024], *save = NULL;
	snprintf(words, sizeof words, "%s", cmd);
	for (char *w = strtok_r(words, " \t", &save); w; w = strtok_r(NULL, " \t", &save)) {
		if (strchr(w, '=') || !strcmp(w, "env"))
			continue;
		if (*w == '"' || *w == '\'')   /* (quoted: the shell's business; taken as there) */
			return 1;
		char p[PATH_MAX];
		expand_home(w, p, sizeof p);
		if (strchr(p, '/'))
			return access(p, X_OK) == 0;
		const char *path = getenv("PATH");
		char dirs[4096], *s2 = NULL;
		snprintf(dirs, sizeof dirs, "%s", path && *path ? path : "/usr/local/bin:/usr/bin:/bin");
		for (char *d = strtok_r(dirs, ":", &s2); d; d = strtok_r(NULL, ":", &s2)) {
			char full[PATH_MAX + 256];
			snprintf(full, sizeof full, "%s/%s", *d ? d : ".", w);
			if (access(full, X_OK) == 0)
				return 1;
		}
		return 0;
	}
	return 0;
}

int windows_run(const char *path, int kind, char *err, size_t en)
{
	if (err && en)
		*err = 0;
	if (!command_found(command)) {
		if (err && en)
			snprintf(err, en, !strcmp(command, DEFAULT_COMMAND) ?
			         _("Windows programs are run with Wine, which isn't installed.\n\nInstall Wine, or choose another "
			           "program for them in Tools > Folder Options.") :
			         _("'%s', set in Tools > Folder Options to run Windows programs, wasn't found."), command);
		return -1;
	}
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash)
		*(slash == dir ? slash + 1 : slash) = 0;
	else
		snprintf(dir, sizeof dir, ".");
	/* the command line is the user's own, read by the shell; the file goes in as an argument, never in it
	   (no 'exec' prefix so leading VAR=value assignments work cleanly under POSIX /bin/sh) */
	char script[1200];
	snprintf(script, sizeof script, "%s %s\"$@\"", command,
	         kind == WIN_MSI ? "msiexec /i " : kind == WIN_BAT ? "cmd /c " : "");
	char *argv[] = {"/bin/sh", "-c", script, "deskpad-explorer", (char *)path, NULL};
	char wp[PATH_MAX];
	expand_home(prefix, wp, sizeof wp);
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			if (*wp)
				setenv("WINEPREFIX", wp, 1);
			if (chdir(dir) != 0)
				_exit(126);
			execv(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
	return p > 0 ? 0 : -1;
}
