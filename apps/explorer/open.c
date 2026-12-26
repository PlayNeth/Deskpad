/* Opening things, for Explorer's windows and the desktop alike:
 *   a file: Windows programs through Wine (Folder Options), the rest with the program set for their type;
 *   a launcher (a .desktop file: Windows' shortcuts): its program, or its address. One that isn't marked as
 *   trusted (allowed to run) is asked about first, as file managers do: a launcher can run anything, and one
 *   that came in a download shouldn't run unseen. Trusting it marks it as allowed to run. */
#define _GNU_SOURCE
#include "explorer.h"
#include "browse.h"
#include "image.h"
#include "openwith.h"
#include "slides.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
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

int picture_is(const char *name) { return file_has_ext(name, image_exts); }

static void desktop_told(int kept, int show)
{
	if (show)
		ui_deskpad_command("reload");
	if (!kept)
		ui_message(_("Explorer"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
}

void picture_to_desktop(const char *path) { desktop_told(wallpaper_set(path, NULL) == 0, 1); }

void pictures_to_show(char **paths, int n)
{
	int on = 0, kept = n < 1 || slides_put(paths, n, &on) == 0;
	desktop_told(kept, on);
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

/* the x bit as a sign the user let a file run: not on a removable disk (/run/media, /media: whoever made the stick
   set it), nor where the mount says noexec, nor on FAT, exFAT or NTFS, which give it to every file. (Not nosuid:
   /tmp and systemd-homed's homes have it; nor /mnt, where a computer's own second disk usually is) */
static int exec_bit_counts(const char *path)
{
	char real[PATH_MAX], line[8192], best_type[64] = "", best_opts[520] = "";
	if (!realpath(path, real))
		return 0;
	FILE *f = fopen("/proc/self/mountinfo", "r");
	if (!f)
		return 0;
	size_t best = 0;
	while (fgets(line, sizeof line, f)) {
		char mnt[PATH_MAX], opts[512], type[64];
		const char *dash = strstr(line, " - ");
		if (!dash || sscanf(line, "%*s %*s %*s %*s %4095s %511s", mnt, opts) != 2 || sscanf(dash + 3, "%63s", type) != 1)
			continue;
		char *o = mnt;   /* (\040 and the like: a space, a tab...) */
		for (const char *m = mnt; *m; m++)
			if (*m == '\\' && m[1] >= '0' && m[1] <= '3' && m[2] >= '0' && m[2] <= '7' && m[3] >= '0' && m[3] <= '7') {
				*o++ = (char)((m[1] - '0') << 6 | (m[2] - '0') << 3 | (m[3] - '0'));
				m += 3;
			} else
				*o++ = *m;
		*o = 0;
		size_t ml = strlen(mnt);
		if (ml == 1 ? *real != '/' : strncmp(real, mnt, ml) || (real[ml] && real[ml] != '/'))
			continue;
		if (ml >= best) {   /* (the deepest; the last of a stack mounted on one place) */
			best = ml;
			snprintf(best_type, sizeof best_type, "%s", type);
			snprintf(best_opts, sizeof best_opts, ",%s,", opts);
		}
	}
	fclose(f);
	static const char *const removable[] = {"/run/media/", "/media/"};
	static const char *const modeless[] = {"vfat", "msdos", "exfat", "ntfs", "ntfs3", "fuseblk"};
	if (!best || strstr(best_opts, ",noexec,"))
		return 0;
	for (size_t i = 0; i < sizeof removable / sizeof *removable; i++)
		if (!strncmp(real, removable[i], strlen(removable[i])))
			return 0;
	for (size_t i = 0; i < sizeof modeless / sizeof *modeless; i++)
		if (!strcmp(best_type, modeless[i]))
			return 0;
	return 1;
}

static int marked_to_run(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR) && exec_bit_counts(path);
}

int launcher_read(const char *path, Launcher *l)
{
	memset(l, 0, sizeof *l);
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	char full[32], lang[16], *line = NULL, want_full[48], want_lang[48], name_full[256] = "", name_lang[256] = "";
	size_t cap = 0;
	lang_of(full, sizeof full, lang, sizeof lang);
	snprintf(want_full, sizeof want_full, "Name[%s]", full);
	snprintf(want_lang, sizeof want_lang, "Name[%s]", lang);
	int in = 0;
	while (getline(&line, &cap, f) >= 0) {   /* (a line whole: a long Comment= can't make a key of its end) */
		char *s = trimmed(line);
		if (*s == '[') {
			in = !strcmp(s, "[Desktop Entry]");
			continue;
		}
		char *eq = strchr(s, '=');
		if (!in || !eq || *s == '#')
			continue;
		*eq = 0;
		char *k = trimmed(s), *v = trimmed(eq + 1);
		if (!strcmp(k, "Name"))
			snprintf(l->name, sizeof l->name, "%s", v);
		else if (*full && !strcmp(k, want_full))
			snprintf(name_full, sizeof name_full, "%s", v);
		else if (*lang && !strcmp(k, want_lang))
			snprintf(name_lang, sizeof name_lang, "%s", v);
		else if (!strcmp(k, "Type"))
			snprintf(l->type, sizeof l->type, "%s", v);
		else if (!strcmp(k, "Exec"))   /* (one too long to keep isn't cut short: there's none) */
			snprintf(l->exec, sizeof l->exec, "%s", strlen(v) < sizeof l->exec ? v : "");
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
	free(line);
	fclose(f);
	if (*name_full)
		snprintf(l->name, sizeof l->name, "%s", name_full);
	else if (*name_lang)
		snprintf(l->name, sizeof l->name, "%s", name_lang);
	return *l->type ? 0 : -1;
}

/* runs it, trusted (or not needing to be: a folder or an address is only opened); files: dropped on it */
static void launcher_start(const char *path, const Launcher *l, char **files, int nfiles)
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
	int r = *l->exec ? mime_launch(&a, (const char *const *)files, nfiles) : -1;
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
	char **files;   /* (dropped on it: copies) */
	int nfiles;
	int jar;   /* (a program, not a launcher: run with java -jar) */
} Ask;

static void ask_free(Ask *a)
{
	for (int i = 0; i < a->nfiles; i++)
		free(a->files[i]);
	free(a->files);
	free(a);
}

static void trusted(int yes, void *arg)
{
	Ask *a = arg;
	struct stat st;
	if (yes) {
		if (stat(a->path, &st) == 0)   /* (marked as allowed to run: asked no more) */
			chmod(a->path, (st.st_mode | S_IXUSR) & 07777);
		launcher_start(a->path, &a->l, a->files, a->nfiles);
	}
	ask_free(a);
}

/* a launcher that runs something: started, or asked about first when it isn't trusted (files: dropped on it) */
static void launcher_run(const char *path, const Launcher *l, char **files, int nfiles)
{
	if (strcmp(l->type, "Application") || marked_to_run(path)) {
		launcher_start(path, l, files, nfiles);
		return;
	}
	Ask *a = calloc(1, sizeof *a);
	if (!a || (nfiles && !(a->files = calloc((size_t)nfiles, sizeof *a->files)))) {
		free(a);
		return;
	}
	snprintf(a->path, sizeof a->path, "%s", path);
	a->l = *l;
	for (int i = 0; i < nfiles; i++)
		if ((a->files[a->nfiles] = strdup(files[i])))
			a->nfiles++;
	char t[sizeof l->exec + PATH_MAX + 512];   /* (all of it: what's cut off is what shouldn't be) */
	snprintf(t, sizeof t, _("The shortcut \"%s\" isn't marked as trusted. It starts:\n%s\n\nRun it only if "
	                        "you know where it came from."),
	         *l->name ? l->name : path, *l->exec ? l->exec : "-");
	ui_confirm(_("Untrusted Shortcut"), t, "dialog-warning", _("Trust and Run"), _("Cancel"), trusted, a);
}

void launcher_drop(const char *path, char **files, int n)
{
	Launcher l;
	if (launcher_read(path, &l) == 0 && !strcmp(l.type, "Application") && *l.exec)
		launcher_run(path, &l, files, n);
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

/* a file named as a program would be (or not named as anything): an ELF named .jpg is opened as a picture */
static int named_as_program(const char *type)
{
	return !type || !strcmp(type, "application/octet-stream") || strstr(type, "executable") ||
	       strstr(type, "appimage") || strstr(type, "x-sharedlib");
}

static void program_run(const char *path, int jar)
{
	char dir[4096];
	parent_dir(path, dir, sizeof dir);
	char *java[] = {"java", "-jar", (char *)path, NULL}, *elf[] = {(char *)path, NULL};
	explorer_launch(jar ? java : elf, *dir ? dir : NULL);
}

static void program_asked(int yes, void *arg)
{
	Ask *a = arg;
	if (yes)
		program_run(a->path, a->jar);
	free(a);
}

void explorer_open(const char *path)
{
	if (launcher_is(path)) {
		Launcher l;
		if (launcher_read(path, &l) == 0) {
			launcher_run(path, &l, NULL, 0);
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
	/* (marked as allowed to run in Properties: .jar runs with java -jar, ELF binaries/AppImages run directly; one
	   named as a picture or a document is opened as one) */
	struct stat st;
	int may = stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR);   /* (first: a pipe isn't to be read) */
	int jar = jar_is(path, e.type);
	if (may && (jar || (named_as_program(e.type) && elf_exec_is(path)))) {
		if (jar && !config_in_path("java")) {
			ui_message(_("Explorer"),
			           _("Java isn't installed. Install a Java runtime (for example, jre-openjdk) to run .jar programs."));
			return;
		}
		if (exec_bit_counts(path)) {
			program_run(path, jar);
			return;
		}
		Ask *a = calloc(1, sizeof *a);   /* (on a disk where every file may run: asked first) */
		if (!a)
			return;
		snprintf(a->path, sizeof a->path, "%s", path);
		a->jar = jar;
		const char *b = strrchr(path, '/');
		char t[1200];
		snprintf(t, sizeof t, _("\"%s\" is a program on a removable disk, or on a drive where every file may run.\n\n"
		                        "Run it only if you know where it came from."), b ? b + 1 : path);
		ui_confirm(_("Untrusted Program"), t, "dialog-warning", _("Run"), _("Cancel"), program_asked, a);
		return;
	}
	char err[600];   /* (the program set in Folder Options; none yet: Open With asks, as Windows did) */
	const char *files[] = {path};
	if (openwith_launch(e.type, files, 1, err, sizeof err) != 0)
		ui_message(_("Explorer"), err);
}
