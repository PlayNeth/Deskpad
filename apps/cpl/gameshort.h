/* 3D Graphics' shortcuts on the desktop: a game started with its profile's settings (gameshort.c). */
#ifndef DESKPAD_GAMESHORT_H
#define DESKPAD_GAMESHORT_H

#include "games.h"

#include <stddef.h>

/* the program a command starts: its file, as it's written there. A Windows program's own (wine game.exe: game.exe); "" when there's none */
void command_program(const char *command, char *out, size_t n);
/* the folder it's to be started in: the program's own, when it says where that is; "" anywhere */
void command_folder(const char *command, char *out, size_t n);
/* a command that starts this file: a Windows program's with what Folder Options has for them */
void command_for_file(const char *path, char *out, size_t n);
/* its AppID, of a profile that's a Steam game's (steam:220): 0 when it isn't */
int game_appid(const Game *g, char *out, size_t n);
int game_can_shortcut(const Game *g);      /* (there's something to start) */
/* the shortcut in the folder dir (its file in path): 0 when it's there. icon_there: whether the theme has an icon */
int game_shortcut(const Game *g, const char *dir, int (*icon_there)(const char *name), char *path, size_t n);

#endif
