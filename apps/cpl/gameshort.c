/* 3D Graphics' shortcuts on the desktop: see gameshort.h. A program's is started by deskpad-run with its profile, by name; a
 * Steam game's by Steam, which starts it with its launch options (the settings are given there, by deskpad-run too: given to
 * Steam itself they'd be Steam's own, and nobody's when it's running already). */
#define _GNU_SOURCE
#include "gameshort.h"
#include "config.h"
#include "util.h"

#include <limits.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* a command's next word, its quotes and backslashes undone as the shell would: where the one after begins, NULL when that was all */
static const char *next_word(const char *s, char *out, size_t n)
{
	size_t o = 0;
	int in = 0, any = 0;
	while (*s == ' ' || *s == '\t')
		s++;
	for (; *s && (in || (*s != ' ' && *s != '\t')); s++) {
		any = 1;
		if (!in && (*s == '\'' || *s == '"'))
			in = *s;
		else if (in == *s)
			in = 0;
		else {
			if (*s == '\\' && in != '\'' && s[1] && (!in || strchr("\"\\$`", s[1])))
				s++;
			if (o + 1 < n)
				out[o++] = *s;
		}
	}
	out[o] = 0;
	return any ? s : NULL;
}

static int ends(const char *s, const char *with)
{
	size_t n = strlen(s), k = strlen(with);
	return n > k && !strcasecmp(s + n - k, with);
}

void command_program(const char *command, char *out, size_t n)
{
	char w[PATH_MAX], first[PATH_MAX] = "";
	for (const char *s = command; (s = next_word(s, w, sizeof w));) {
		if (ends(w, ".exe")) {
			setf(out, n, "%s", w);
			return;
		}
		/* (WINEPREFIX=... wine, env X=1 game: the settings aren't the program) */
		size_t name = strspn(w, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_");
		if (!*first && !(name && w[name] == '=') && strcmp(w, "env") && strcmp(w, "exec"))
			setf(first, sizeof first, "%s", w);
	}
	setf(out, n, "%s", first);
}

void command_folder(const char *command, char *out, size_t n)
{
	char p[PATH_MAX];
	struct stat st;
	command_program(command, p, sizeof p);
	char *slash = strrchr(p, '/');
	*out = 0;
	if (*p != '/' || stat(p, &st) != 0 || !S_ISREG(st.st_mode))
		return;
	slash[slash == p] = 0;
	if (strcmp(strrchr(p, '/') + 1, "bin"))   /* (a program of the system's: it has no files beside it) */
		setf(out, n, "%s", p);
}

/* between '...', as the shell reads it */
static void quoted(const char *s, char *out, size_t n)
{
	size_t o = 0;
	if (n < 8)
		return;
	out[o++] = '\'';
	for (; *s && o + 6 < n; s++)
		if (*s == '\'')
			memcpy(out + o, "'\\''", 4), o += 4;
		else
			out[o++] = *s;
	out[o++] = '\'', out[o] = 0;
}

void command_for_file(const char *path, char *out, size_t n)
{
	char q[PATH_MAX], conf[PATH_MAX];
	quoted(path, q, sizeof q);
	if (!ends(path, ".exe")) {
		setf(out, n, "%s", q);
		return;
	}
	config_path(conf, sizeof conf, "explorer.conf");
	Config *c = config_load(conf);
	const char *with = config_get(c, "windows", "command", "wine"), *prefix = config_get(c, "windows", "prefix", "");
	char p[PATH_MAX + 32] = "", pq[PATH_MAX];
	if (*prefix) {
		char whole[PATH_MAX];
		int home = prefix[0] == '~' && (prefix[1] == '/' || !prefix[1]);
		setf(whole, sizeof whole, "%s%s", home ? env_or("HOME", "") : "", prefix + home);
		quoted(whole, pq, sizeof pq);
		setf(p, sizeof p, "WINEPREFIX=%s ", pq);
	}
	setf(out, n, "%s%s %s", p, *with ? with : "wine", q);
	config_free(c);
}

int game_appid(const Game *g, char *out, size_t n)
{
	const char *s = strcasestr(g->match, "steam:");
	if (!s)
		return 0;
	s += 6, s += strspn(s, " ");
	size_t k = strspn(s, "0123456789");
	if (!k || k >= n)
		return 0;
	setf(out, n, "%.*s", (int)k, s);
	return 1;
}

int game_can_shortcut(const Game *g)
{
	char id[24];
	return g->command[strspn(g->command, " \t")] || game_appid(g, id, sizeof id);
}

/* a word of an Exec line: in quotes, a % doubled, and the escapes of the quotes and then of the file's own */
static void exec_word(FILE *f, const char *s)
{
	fputs(" \"", f);
	for (; *s; s++) {
		if (strchr("\"`$\\", *s))
			fputs("\\\\", f);
		if (*s == '\\')
			fputc('\\', f);
		if (*s == '%')
			fputc('%', f);
		fputc((unsigned char)*s < ' ' ? ' ' : *s, f);
	}
	fputc('"', f);
}

static void value(FILE *f, const char *key, const char *s)
{
	fprintf(f, "%s=", key);
	for (; *s; s++) {
		if (*s == '\\')
			fputc('\\', f);
		fputc((unsigned char)*s < ' ' ? ' ' : *s, f);
	}
	fputc('\n', f);
}

static char *text_of(const Game *g, int (*icon_there)(const char *))
{
	char *out = NULL, id[24], icon[PATH_MAX] = "", dir[PATH_MAX] = "", p[PATH_MAX];
	size_t len = 0;
	const char *cmd = g->command + strspn(g->command, " \t");
	FILE *f = open_memstream(&out, &len);
	if (!f)
		return NULL;
	fputs("[Desktop Entry]\nType=Application\n", f);
	value(f, "Name", g->name);
	if (*cmd) {
		fputs("Exec=deskpad-run --profile", f);
		exec_word(f, g->name);
		fputs(" -- /bin/sh -c", f);
		exec_word(f, cmd);
		long most = ftell(f);
		if (most < 0 || most > 2000) {   /* (longer than Explorer reads, with all its escapes) */
			fclose(f), free(out);
			return NULL;
		}
		command_folder(cmd, dir, sizeof dir);
		command_program(cmd, p, sizeof p);
		const char *b = strrchr(p, '/');
		if (ends(p, ".exe") && *p == '/')   /* (the one inside it: Explorer reads those) */
			setf(icon, sizeof icon, "%s", p);
		else if (icon_there(b ? b + 1 : p))
			setf(icon, sizeof icon, "%s", b ? b + 1 : p);
	} else {
		game_appid(g, id, sizeof id);
		fprintf(f, "Exec=%s steam://rungameid/%s", config_in_path("steam") ? "steam" : "xdg-open", id);   /* (Flatpak's has no such command) */
		setf(icon, sizeof icon, "steam_icon_%s", id);
		if (!icon_there(icon))
			setf(icon, sizeof icon, "%s", icon_there("steam") ? "steam" : "");
	}
	fputc('\n', f);
	if (*dir)
		value(f, "Path", dir);
	value(f, "Icon", *icon ? icon : "input-gaming");
	fputs("Categories=Game;\n", f);
	return fclose(f) == 0 ? out : (free(out), NULL);
}

int game_shortcut(const Game *g, const char *dir, int (*icon_there)(const char *name), char *path, size_t n)
{
	char name[NAME_MAX + 1];
	char *text = text_of(g, icon_there);
	int ok = 0;
	text_whole(name, 200, g->name, strlen(g->name));
	for (char *c = name; *c; c++)
		if (*c == '/' || (unsigned char)*c < ' ')
			*c = '-';
	if (*name == '.')
		*name = '-';
	for (int i = 1; text && !ok && i < 1000; i++) {
		char more[16] = "";
		if (i > 1)
			setf(more, sizeof more, " (%d)", i);
		setf(path, n, "%s/%s%s.desktop", dir, name, more);
		char *had = config_read_text(path, 1 << 16);   /* (the same one, made before: that's it) */
		ok = had && !strcmp(had, text);
		free(had);
		FILE *f = ok ? NULL : fopen(path, "wx");
		if (!f && !ok && access(path, F_OK) != 0)   /* (it can't be written there, whatever its name) */
			break;
		if (f) {
			ok = fputs(text, f) >= 0;
			ok &= fclose(f) == 0;
			if (!ok) {
				unlink(path);
				break;
			}
			chmod(path, 0755);   /* (trusted: it's the user's own) */
		}
	}
	free(text);
	return ok ? 0 : -1;
}
