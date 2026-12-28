/* 3D graphics settings for games (ported from XControl's Graphics): the global ones, and a profile per game.
 * ~/.config/deskpad/games.conf: [global], then [game1], [game2]... (name, match, command, and the settings).
 * deskpad-run starts a game with its profile's settings put in its environment: Mesa's and DXVK's own
 * variables, Wine's, vkBasalt's, and Deskpad's OpenGL shim (LD_PRELOAD) and Vulkan layer for what nothing
 * else can force (anisotropic filtering, multisampling, transparency AA, a frame limiter). */
#ifndef DESKPAD_GAMES_H
#define DESKPAD_GAMES_H

typedef struct {
	int af;               /* 0: the game decides; 1: off; 2, 4, 8, 16: forced */
	int msaa;             /* 0: the game decides; 1: off; 2, 4, 8: forced */
	char traa[16];        /* off | multisample | supersample */
	char vsync[16];       /* app | off | on | fast | adaptive */
	int fps_limit;        /* 0: none */
	char d3d[16];         /* dxvk | wined3d (Direct3D 8/9 under Wine and Proton) */
	char freesync[8];     /* app | off | on */
	char post_aa[8];      /* off | fxaa | smaa (vkBasalt) */
	int sharpen;          /* 0..100 (vkBasalt's CAS) */
	struct { char *name, *value; } *drv;   /* the OpenGL driver's own options (drvopts.h) that are set, by their names */
	int ndrv;
} GameSettings;

typedef struct {
	char name[128];
	char match[512];      /* "steam:220, hl2.exe": a Steam AppID, a file name, or a whole path */
	char command[1024];   /* to start it from the Control Panel (may be empty) */
	GameSettings s;
} Game;

typedef struct {
	GameSettings global;
	Game *games;
	int n;
} Games;

extern const int games_af_values[5], games_msaa_values[4];
extern const char *const games_traa[3], *const games_vsync[5], *const games_d3d[2], *const games_freesync[3],
    *const games_post_aa[3];

void games_defaults(GameSettings *s);
const char *games_driver_option(const GameSettings *s, const char *name);   /* (NULL: left at its default) */
void games_set_driver_option(GameSettings *s, const char *name, const char *value);   /* (value NULL: taken out) */
void games_clear_driver_options(GameSettings *s);
void games_load(Games *g);
int games_save(const Games *g);   /* 0 on success */
void games_free(Games *g);
Game *games_add(Games *g, const char *name, const char *match, const char *command);   /* (the global settings) */
void games_remove(Games *g, int i);

/* the profile for a program being started (Steam's AppID from its environment or its arguments, else a
   file name among its arguments): NULL for none (the global settings then) */
const Game *games_find(const Games *g, char *const argv[]);

/* the settings into this process's environment (for a program about to be started); 0 on success. With options of the
   driver's among them it's asked first which it has (a moment; a few seconds at most) */
int games_apply_env(const GameSettings *s);

/* Steam's installed games: their AppIDs and names, by name; how many */
typedef struct { char appid[16], name[128]; } SteamGame;
int games_steam(SteamGame *out, int max);

#endif
