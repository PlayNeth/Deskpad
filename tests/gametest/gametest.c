/* gametest.c: 3D Graphics' shortcuts, made and then started as Explorer does (see gametest.sh). gametest FOLDER: the folder has
 * the programs the commands name, and a deskpad-run in bin that writes what it's given to `ran`. Prints problems only. */
#include "../../apps/cpl/gameshort.h"
#include "deskfile.h"
#include "mime.h"
#include "util.h"

#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

static int bad;
static char base[600];

static int icon_there(const char *name) { return !strcmp(name, "known") || !strcmp(name, "steam_icon_220"); }

static void is(const char *what, const char *want, const char *got)
{
	if (strcmp(want, got))
		printf("%s:\n  wanted %s\n  got    %s\n", what, want, got), bad = 1;
}

static void value_of(const char *path, const char *key, char *out, size_t n)
{
	DeskFile d;
	*out = 0;
	if (!deskfile_open(&d, path))
		return;
	while (deskfile_next(&d))
		if (!strcmp(d.key, key))
			setf(out, n, "%s", d.value);
	if (!strcmp(key, "Name"))
		setf(out, n, "%s", d.name);
}

/* made, read as Explorer reads it, and run: what deskpad-run was given */
static void round_trip(const char *name, const char *command)
{
	Game g = {0};
	char path[PATH_MAX], exec[2048], got[4096] = "", want[4096], ran[700], shown[512];
	struct stat st;
	setf(g.name, sizeof g.name, "%s", name), setf(g.command, sizeof g.command, "%s", command);
	if (game_shortcut(&g, base, icon_there, path, sizeof path) != 0) {
		printf("%s: no shortcut\n", name), bad = 1;
		return;
	}
	if (stat(path, &st) != 0 || !(st.st_mode & S_IXUSR))
		printf("%s: it isn't marked as trusted\n", name), bad = 1;
	value_of(path, "Name", shown, sizeof shown);
	is("its name", name, shown);
	value_of(path, "Exec", exec, sizeof exec);
	setf(ran, sizeof ran, "%s/ran", base);
	unlink(ran);
	MimeApp a = {.id = "", .name = shown, .exec = exec, .icon = "", .categories = ""};
	if (mime_launch(&a, NULL, 0) != 0)
		printf("%s: it doesn't start\n", name), bad = 1;
	for (int i = 0; i < 100 && (stat(ran, &st) != 0 || !st.st_size); i++)
		usleep(20000);
	usleep(20000);
	FILE *f = fopen(ran, "r");
	size_t k = f ? fread(got, 1, sizeof got - 1, f) : 0;
	got[k] = 0;
	if (f)
		fclose(f);
	setf(want, sizeof want, "[--profile][%s][--][/bin/sh][-c][%s]", name, command);
	is(name, want, got);
	unlink(path);
}

int main(int argc, char **argv)
{
	char out[PATH_MAX], again[PATH_MAX], want[PATH_MAX], cmd[PATH_MAX];
	(void)argc;
	setf(base, sizeof base, "%s", argv[1]);

	/* which program a command starts, and where */
	static const struct { const char *command, *program; } of[] = {
		{"wine game.exe", "game.exe"}, {"WINEPREFIX='/a b' wine '/x y/Game One.EXE' -w", "/x y/Game One.EXE"}, {"env A=1 B=2 supertux", "supertux"},
		{"\"/opt/a \\\"b\\\"/run\" --x", "/opt/a \"b\"/run"}, {"exec /usr/bin/known", "/usr/bin/known"}, {"", ""}, {"  ", ""}, {"a\\ b", "a b"}, {"'open", "open"}};
	for (int i = 0; i < LEN(of); i++) {
		command_program(of[i].command, out, sizeof out);
		is(of[i].command, of[i].program, out);
	}
	setf(cmd, sizeof cmd, "wine '%s/it'\\''s/game.exe'", base), setf(want, sizeof want, "%s/it's", base);
	command_folder(cmd, out, sizeof out), is("a game's folder", want, out);
	command_folder("/bin/sh -c x", out, sizeof out), is("a system program's", "", out);
	command_folder("wine /not/there.exe", out, sizeof out), is("one that isn't there", "", out);

	/* a file chosen, as a command, and back */
	setf(cmd, sizeof cmd, "%s/it's/game.exe", base);
	command_for_file(cmd, out, sizeof out);
	setf(want, sizeof want, "WINEPREFIX='%s/pre fix' umu-run '%s/it'\\''s/game.exe'", getenv("HOME"), base);
	is("a Windows game's command", want, out);
	command_program(out, again, sizeof again), is("and its program", cmd, again);
	command_for_file("/opt/g/start me.sh", out, sizeof out), is("another's", "'/opt/g/start me.sh'", out);

	/* the shortcut, by way of Explorer's own reading of it */
	round_trip("Quake", "quake -fullscreen");
	round_trip("50% \"off\" \\ $HOME `x`", "echo \"$HOME\" '100%' \\\\ `id` %f %U; a='b\\nc' \"\\\"\"");
	round_trip("Olá, 世界 & <b>", "wine '/x/C:\\Jogos\\é.exe' | tee /dev/null &");
	round_trip("a/b/../c", "true");
	round_trip(".hidden", "true");
	setf(cmd, sizeof cmd, "%s/it's", base);

	/* its other lines */
	Game g = {.name = "Half-Life 2", .command = "known", .match = "x, Steam: 220"};
	if (game_shortcut(&g, base, icon_there, out, sizeof out) != 0 || game_shortcut(&g, base, icon_there, again, sizeof again) != 0)
		printf("no shortcut\n"), bad = 1;
	is("the same one, made twice", out, again);
	value_of(out, "Icon", want, sizeof want), is("its icon", "known", want);
	setf(g.command, sizeof g.command, "wine \"%s/it's/game.exe\"", base);
	if (game_shortcut(&g, base, icon_there, again, sizeof again) != 0)
		printf("no second shortcut\n"), bad = 1;
	setf(want, sizeof want, "%s/Half-Life 2 (2).desktop", base), is("another by that name", want, again);
	value_of(again, "Path", want, sizeof want), is("where it starts", cmd, want);
	value_of(again, "Icon", want, sizeof want), strcat(cmd, "/game.exe"), is("its icon, from the program", cmd, want);
	*g.command = 0;
	setf(g.name, sizeof g.name, "Steam's");
	if (!game_can_shortcut(&g) || game_shortcut(&g, base, icon_there, out, sizeof out) != 0)
		printf("no Steam shortcut\n"), bad = 1;
	value_of(out, "Exec", want, sizeof want), is("a Steam game's", "steam steam://rungameid/220", want);
	value_of(out, "Icon", want, sizeof want), is("its icon", "steam_icon_220", want);
	setf(g.match, sizeof g.match, "steam:"); 
	if (game_can_shortcut(&g))
		printf("a shortcut to nothing\n"), bad = 1;
	setf(g.command, sizeof g.command, "x");
	if (game_shortcut(&g, "/not/there", icon_there, out, sizeof out) == 0)
		printf("one in a folder that isn't there\n"), bad = 1;
	memset(g.command, '"', sizeof g.command - 1);
	if (game_shortcut(&g, base, icon_there, out, sizeof out) == 0)
		printf("one that Explorer couldn't read\n"), bad = 1;
	return bad;
}
