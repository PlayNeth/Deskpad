/* Opening things, for Explorer's windows and the desktop alike:
 *   a file: Windows programs through Wine (Folder Options), the rest with the program set for their type;
 *   a launcher (a .desktop file: Windows' shortcuts): its program, or its address. One that isn't marked as
 *   trusted (allowed to run) is asked about first, as file managers do: a launcher can run anything, and one
 *   that came in a download shouldn't run unseen. Trusting it marks it as allowed to run. */
#define _GNU_SOURCE
#include "explorer.h"
#include "openwith.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

void explorer_launch(char *const argv[], const char *dir)
{
	pid_t p = fork();
	if (p == 0) {   /* (a double fork: nothing left to wait for, nothing inherited to wait on) */
		if (fork() == 0) {
			setsid();
			if (dir && chdir(dir) != 0)
				_exit(126);
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
}

/* archives (zip, 7z, rar, tar...): by their names' endings, for the menu's Extract Here and Extract To */
int archive_is(const char *name)
{
	static const char *const ends[] = {".zip", ".7z", ".rar", ".tar", ".tar.gz", ".tgz", ".tar.bz2", ".tbz2", ".tar.xz",
	                                   ".txz", ".tar.zst", ".tzst", ".tar.lz4", ".tar.lzma", ".gz", ".bz2", ".xz", ".zst",
	                                   ".lz4", ".lzma", ".jar", ".iso", ".cab", ".arj", ".lzh", ".cpio", ".cbz", ".cbr"};
	size_t n = strlen(name);
	for (size_t i = 0; i < sizeof ends / sizeof *ends; i++) {
		size_t l = strlen(ends[i]);
		if (n > l && !strcasecmp(name + n - l, ends[i]))
			return 1;
	}
	return 0;
}

/* Archives started on these paths: mode "--extract-here", "--extract-to" or "--add"; the Security Center: "--scan" */
void archive_run(const char *mode, char **paths, int n)
{
	if (n < 1)
		return;
	char **argv = calloc((size_t)n + 3, sizeof *argv);
	if (!argv)
		return;
	argv[0] = !strcmp(mode, "--scan") ? "deskpad-security" : "deskpad-archive";
	argv[1] = (char *)mode;
	for (int i = 0; i < n; i++)
		argv[2 + i] = paths[i];
	explorer_launch(argv, NULL);
	free(argv);
}

int launcher_is(const char *path)
{
	size_t n = strlen(path);
	return n > 8 && !strcasecmp(path + n - 8, ".desktop");
}

static void lang_of(char *full, size_t fn, char *lang, size_t ln)
{
	const char *l = getenv("LC_ALL");
	if (!l || !*l)
		l = getenv("LC_MESSAGES");
	if (!l || !*l)
		l = getenv("LANG");
	snprintf(full, fn, "%s", l ? l : "");
	full[strcspn(full, ".@")] = 0;   /* ("pt_BR.UTF-8" -> "pt_BR") */
	snprintf(lang, ln, "%.15s", full);
	lang[strcspn(lang, "_")] = 0;
}

static char *trim(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	return s;
}

int launcher_read(const char *path, Launcher *l)
{
	memset(l, 0, sizeof *l);
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	char full[32], lang[16], line[4096], want_full[48], want_lang[48], name_full[256] = "", name_lang[256] = "";
	lang_of(full, sizeof full, lang, sizeof lang);
	snprintf(want_full, sizeof want_full, "Name[%s]", full);
	snprintf(want_lang, sizeof want_lang, "Name[%s]", lang);
	int in = 0;
	while (fgets(line, sizeof line, f)) {
		char *s = trim(line);
		if (*s == '[') {
			in = !strcmp(s, "[Desktop Entry]");
			continue;
		}
		char *eq = strchr(s, '=');
		if (!in || !eq || *s == '#')
			continue;
		*eq = 0;
		char *k = trim(s), *v = trim(eq + 1);
		if (!strcmp(k, "Name"))
			snprintf(l->name, sizeof l->name, "%s", v);
		else if (*full && !strcmp(k, want_full))
			snprintf(name_full, sizeof name_full, "%s", v);
		else if (*lang && !strcmp(k, want_lang))
			snprintf(name_lang, sizeof name_lang, "%s", v);
		else if (!strcmp(k, "Type"))
			snprintf(l->type, sizeof l->type, "%s", v);
		else if (!strcmp(k, "Exec"))
			snprintf(l->exec, sizeof l->exec, "%s", v);
		else if (!strcmp(k, "URL"))
			snprintf(l->url, sizeof l->url, "%s", v);
		else if (!strcmp(k, "Icon"))
			snprintf(l->icon, sizeof l->icon, "%s", v);
		else if (!strcmp(k, "Path"))
			snprintf(l->dir, sizeof l->dir, "%s", v);
		else if (!strcmp(k, "Terminal"))
			l->terminal = !strcmp(v, "true");
		else if (!strcmp(k, "Hidden"))
			l->hidden = !strcmp(v, "true");
	}
	fclose(f);
	if (*name_full)
		snprintf(l->name, sizeof l->name, "%s", name_full);
	else if (*name_lang)
		snprintf(l->name, sizeof l->name, "%s", name_lang);
	return *l->type ? 0 : -1;
}

/* runs it, trusted (or not needing to be: a folder or an address is only opened) */
static void launcher_start(const char *path, const Launcher *l)
{
	if (!strcmp(l->type, "Link") && *l->url) {   /* (an address: what opens it) */
		char *argv[] = {"xdg-open", (char *)l->url, NULL};
		explorer_launch(argv, NULL);
		return;
	}
	if (!strcmp(l->type, "Directory")) {
		char *argv[] = {"deskpad-explorer", (char *)path, NULL};
		explorer_launch(argv, NULL);
		return;
	}
	MimeApp a = {.id = "", .name = (char *)l->name, .exec = (char *)l->exec, .icon = (char *)l->icon,
	             .categories = "", .terminal = l->terminal};
	char was[4096] = "";
	int moved = *l->dir && getcwd(was, sizeof was) && chdir(l->dir) == 0;   /* (Path=: where it starts) */
	int r = *l->exec ? mime_launch(&a, NULL, 0) : -1;
	if (moved && chdir(was) != 0)
		was[0] = 0;   /* (gone meanwhile: nothing to go back to) */
	if (r != 0) {
		char t[700];
		snprintf(t, sizeof t, _("The program this shortcut starts can't be found:\n%s"), *l->exec ? l->exec : "-");
		ui_message(l->name, t);
	}
}

typedef struct {
	char path[4096];
	Launcher l;
} Ask;

static void trusted(int yes, void *arg)
{
	Ask *a = arg;
	struct stat st;
	if (yes) {
		if (stat(a->path, &st) == 0)   /* (marked as allowed to run: asked no more) */
			chmod(a->path, (st.st_mode | S_IXUSR) & 07777);
		launcher_start(a->path, &a->l);
	}
	free(a);
}

static int jar_is(const char *path, const char *type)
{
	size_t n = strlen(path);
	if (n > 4 && !strcasecmp(path + n - 4, ".jar"))
		return 1;
	return type && (!strcmp(type, "application/x-java-archive") || !strcmp(type, "application/java-archive"));
}

static int elf_exec_is(const char *path)
{
	/* (skip shared libraries: libfoo.so / libfoo.so.1) */
	const char *b = strrchr(path, '/');
	b = b ? b + 1 : path;
	size_t n = strlen(b);
	if ((n > 3 && !strcmp(b + n - 3, ".so")) || strstr(b, ".so."))
		return 0;
	unsigned char hdr[20];
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	int ok = fread(hdr, 1, sizeof hdr, f) == sizeof hdr && hdr[0] == 0x7f && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F';
	fclose(f);
	if (!ok)
		return 0;
	unsigned etype = hdr[5] == 2 ? ((unsigned)hdr[16] << 8 | hdr[17]) : ((unsigned)hdr[17] << 8 | hdr[16]);
	return etype == 2 || etype == 3;   /* (ET_EXEC or ET_DYN/PIE; skips ET_REL .o files) */
}

static void parent_dir(const char *path, char *out, size_t n)
{
	const char *sl = strrchr(path, '/');
	if (!sl || !n) {
		if (n)
			*out = 0;
		return;
	}
	if (sl == path) {
		snprintf(out, n, "/");
		return;
	}
	size_t l = (size_t)(sl - path);
	if (l >= n)
		l = n - 1;
	memcpy(out, path, l);
	out[l] = 0;
}

void explorer_open(const char *path)
{
	if (launcher_is(path)) {
		Launcher l;
		if (launcher_read(path, &l) == 0) {
			struct stat st;
			int runs = !strcmp(l.type, "Application");
			if (runs && (stat(path, &st) != 0 || !(st.st_mode & S_IXUSR))) {
				Ask *a = calloc(1, sizeof *a);
				if (!a)
					return;
				snprintf(a->path, sizeof a->path, "%s", path);
				a->l = l;
				char t[1200];
				snprintf(t, sizeof t, _("The shortcut \"%s\" isn't marked as trusted. It starts:\n%s\n\nRun it only if "
				                        "you know where it came from."),
				         *l.name ? l.name : path, *l.exec ? l.exec : "-");
				ui_confirm(_("Untrusted Shortcut"), t, "dialog-warning", _("Trust and Run"), _("Cancel"), trusted, a);
				return;
			}
			launcher_start(path, &l);
			return;
		}
	}
	Entry e = {0};
	fs_describe(path, 0, &e);
	const char *b = strrchr(path, '/');
	int kind = windows_kind(e.type, b ? b + 1 : path);
	if (kind) {
		char err[512];
		if (windows_run(path, kind, err, sizeof err) != 0 && *err)
			ui_message(_("Explorer"), err);
		return;
	}
	/* (marked as allowed to run in Properties: .jar runs with java -jar, ELF binaries/AppImages run directly) */
	struct stat st;
	if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR)) {
		char dir[4096];
		parent_dir(path, dir, sizeof dir);
		if (jar_is(path, e.type)) {
			if (!config_in_path("java")) {
				ui_message(_("Explorer"),
				           _("Java isn't installed. Install a Java runtime (for example, jre-openjdk) to run .jar programs."));
				return;
			}
			char *argv[] = {"java", "-jar", (char *)path, NULL};
			explorer_launch(argv, *dir ? dir : NULL);
			return;
		}
		if (elf_exec_is(path)) {
			char *argv[] = {(char *)path, NULL};
			explorer_launch(argv, *dir ? dir : NULL);
			return;
		}
	}
	char err[600];   /* (the program set in Folder Options; none yet: Open With asks, as Windows did) */
	const char *files[] = {path};
	if (openwith_launch(e.type, files, 1, err, sizeof err) != 0)
		ui_message(_("Explorer"), err);
}
