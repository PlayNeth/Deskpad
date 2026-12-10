/* The user's folders (Desktop, Documents, Downloads, Music, Pictures, Videos, Templates, Public), made at login
 * when they're missing, as Windows had them from the start. xdg-user-dirs-update makes them when it's installed
 * (named in the user's language, and kept in ~/.config/user-dirs.dirs, where every program looks for them);
 * without it, Deskpad does the same: the names user-dirs.dirs gives, or the usual ones in the user's language
 * (those already there by their English names kept), written there for the others. */
#include "deskpad.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const struct { const char *key, *name; } dirs[] = {
    {"DESKTOP", N_("Desktop")},   {"DOWNLOAD", N_("Downloads")},   {"TEMPLATES", N_("Templates")},
    {"PUBLICSHARE", N_("Public")}, {"DOCUMENTS", N_("Documents")}, {"MUSIC", N_("Music")},
    {"PICTURES", N_("Pictures")}, {"VIDEOS", N_("Videos")},
};
#define NDIRS (sizeof dirs / sizeof *dirs)

static void mkdirs(const char *path)
{
	char p[4096];
	snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0755);
			*s = '/';
		}
	if (mkdir(p, 0755) != 0 && errno != EEXIST)
		fprintf(stderr, "deskpad: can't make %s: %s\n", p, strerror(errno));
}

/* xdg-user-dirs-update, waited for (it's quick): 0 when it ran */
static int run_update(void)
{
	struct sigaction sa = {.sa_handler = SIG_DFL}, old;
	sigemptyset(&sa.sa_mask);
	int restored = sigaction(SIGCHLD, &sa, &old) == 0;
	pid_t p = fork();
	if (p == 0) {
		execlp("xdg-user-dirs-update", "xdg-user-dirs-update", (char *)NULL);
		_exit(127);
	}
	int st = 0, ok = -1;
	if (p > 0) {
		while (waitpid(p, &st, 0) < 0 && errno == EINTR)
			;
		if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
			ok = 0;
	}
	if (restored)
		sigaction(SIGCHLD, &old, NULL);
	return ok;
}

void user_dirs_make(void)
{
	if (in_path("xdg-user-dirs-update") && run_update() == 0)
		return;
	const char *home = getenv("HOME");
	if (!home || !*home)
		return;
	char file[1024];
	config_user_file(file, sizeof file, "user-dirs.dirs");
	if (access(file, F_OK) != 0) {   /* (none yet: the usual names, in the user's language) */
		char dir[1024];
		snprintf(dir, sizeof dir, "%s", file);
		char *slash = strrchr(dir, '/');
		if (slash) {
			*slash = 0;
			mkdirs(dir);
		}
		FILE *f = fopen(file, "w");
		if (f) {
			fprintf(f, "# The user's folders (written by Deskpad; xdg-user-dirs-update reads it too)\n");
			for (size_t i = 0; i < NDIRS; i++) {
				/* (one already there by its English name, the desktop say, stays the one used: its files with it) */
				char en[4096];
				struct stat st;
				snprintf(en, sizeof en, "%s/%s", home, dirs[i].name);
				int keep = stat(en, &st) == 0 && S_ISDIR(st.st_mode);
				fprintf(f, "XDG_%s_DIR=\"$HOME/%s\"\n", dirs[i].key, keep ? dirs[i].name : _(dirs[i].name));
			}
			fclose(f);
		}
	}
	for (size_t i = 0; i < NDIRS; i++) {
		char p[4096];
		if (config_user_dir(dirs[i].key, _(dirs[i].name), p, sizeof p))   /* (one set to the home folder: off) */
			mkdirs(p);
	}
}
