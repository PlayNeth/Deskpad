/* deskpad-run: starts a game with its 3D Graphics profile (Control Panel > 3D Graphics) in its environment.
 *
 *   Steam: the game's launch options:   deskpad-run %command%
 *   Else:  deskpad-run [--profile NAME] [--print-env] [--] program [arguments...]
 *          --print-env: what would be set, without starting anything
 *          --driver-options: what the OpenGL driver says its options are (alone: for Deskpad itself, see driverask.c) */
#define _GNU_SOURCE
#include "driverask.h"
#include "games.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

static const char *usage = "usage: deskpad-run [--profile NAME] [--print-env] [--] command [args...]\n";

int main(int argc, char **argv)
{
	const char *profile = NULL;
	int print = 0, i = 1;
	if (argc == 2 && !strcmp(argv[1], "--driver-options"))
		driver_ask();
	for (; i < argc; i++) {
		if (!strcmp(argv[i], "--profile")) {
			if (i + 1 >= argc) {   /* (no name: not a program to start) */
				fputs(usage, stderr);
				return 2;
			}
			profile = argv[++i];
		} else if (!strcmp(argv[i], "--print-env"))
			print = 1;
		else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			fputs(usage, stdout);
			return 0;
		} else if (!strcmp(argv[i], "--")) {
			i++;
			break;
		} else
			break;
	}
	if (i >= argc && !print) {
		fputs(usage, stderr);
		return 2;
	}
	Games g;
	games_load(&g);
	const Game *game = NULL;
	if (profile) {
		for (int k = 0; k < g.n && !game; k++)
			if (!strcmp(g.games[k].name, profile))
				game = &g.games[k];
		/* (a shortcut's, given another name since: the one that has this command, started as its shortcut does: sh -c "...") */
		for (int k = 0; k < g.n && !game && argc - i == 3 && !strcmp(argv[i + 1], "-c"); k++)
			if (!strcmp(g.games[k].command + strspn(g.games[k].command, " \t"), argv[i + 2]))
				game = &g.games[k];
		if (!game)
			fprintf(stderr, "deskpad-run: no profile named %s: the global settings are used\n", profile);
	} else
		game = games_find(&g, argv + i);
	if (print) {
		int nbefore = 0;
		while (environ[nbefore])
			nbefore++;
		char **before = calloc((size_t)nbefore + 1, sizeof *before);
		for (int k = 0; before && k < nbefore; k++)
			before[k] = strdup(environ[k]);
		games_apply_env(game ? &game->s : &g.global);
		printf("# %s\n", game ? game->name : "global settings");
		for (char **e = environ; *e; e++) {
			int same = 0;
			for (int k = 0; before && k < nbefore && !same; k++)
				same = before[k] && !strcmp(before[k], *e);
			if (!same)
				printf("%s\n", *e);
		}
		for (int k = 0; before && k < nbefore; k++)
			free(before[k]);
		free(before);
		games_free(&g);
		return 0;
	}
	games_apply_env(game ? &game->s : &g.global);
	games_free(&g);
	execvp(argv[i], argv + i);
	fprintf(stderr, "deskpad-run: %s: ", argv[i]);
	perror(NULL);
	return 127;
}
