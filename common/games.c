/* 3D graphics settings for games: see games.h (the environment, as XControl's launcher made it). */
#define _GNU_SOURCE
#include "games.h"
#include "config.h"
#include "drvopts.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <glob.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DESKPAD_LIBDIR
#define DESKPAD_LIBDIR "/usr/lib/deskpad"
#endif

const int games_af_values[5] = {1, 2, 4, 8, 16}, games_msaa_values[4] = {1, 2, 4, 8};
const char *const games_traa[3] = {"off", "multisample", "supersample"};
const char *const games_vsync[5] = {"app", "off", "on", "fast", "adaptive"};
const char *const games_d3d[2] = {"dxvk", "wined3d"};
const char *const games_freesync[3] = {"app", "off", "on"};
const char *const games_post_aa[3] = {"off", "fxaa", "smaa"};

void games_defaults(GameSettings *s)
{
	memset(s, 0, sizeof *s);
	strcpy(s->traa, "off");
	strcpy(s->vsync, "app");
	strcpy(s->d3d, "dxvk");
	strcpy(s->freesync, "app");
	strcpy(s->post_aa, "off");
}

static void pick(char *out, size_t n, const char *v, const char *const *allowed, int na)
{
	for (int i = 0; v && i < na; i++)
		if (!strcmp(v, allowed[i])) {
			snprintf(out, n, "%s", v);
			return;
		}
}

static int one_of(int v, const int *allowed, int na)
{
	for (int i = 0; i < na; i++)
		if (v == allowed[i])
			return v;
	return 0;
}

/* ---------- the driver's own options ---------- */

#define MOST_DRIVER_OPTIONS 256
#define ASK_MS 5000

const char *games_driver_option(const GameSettings *s, const char *name)
{
	for (int i = 0; i < s->ndrv; i++)
		if (!strcmp(s->drv[i].name, name))
			return s->drv[i].value;
	return NULL;
}

void games_set_driver_option(GameSettings *s, const char *name, const char *value)
{
	int i = 0;
	while (i < s->ndrv && strcmp(s->drv[i].name, name))
		i++;
	if (!value) {
		if (i == s->ndrv)
			return;
		free(s->drv[i].name), free(s->drv[i].value);
		memmove(&s->drv[i], &s->drv[i + 1], (size_t)(s->ndrv - i - 1) * sizeof *s->drv);
		s->ndrv--;
		return;
	}
	char *v = xstrdup(value);   /* (it may be the one there's now) */
	if (i < s->ndrv)
		free(s->drv[i].value);
	else {
		s->drv = grown(s->drv, (size_t)(s->ndrv + 1) * sizeof *s->drv);
		s->drv[s->ndrv++].name = xstrdup(name);
	}
	s->drv[i].value = v;
}

void games_clear_driver_options(GameSettings *s)
{
	for (int i = 0; i < s->ndrv; i++)
		free(s->drv[i].name), free(s->drv[i].value);
	free(s->drv);
	s->drv = NULL, s->ndrv = 0;
}

/* into the environment, where Mesa looks for each by its name. Only what the driver says it has, with a value it would
   take: a games.conf from somewhere else doesn't get to set any variable it likes (LD_PRELOAD) */
static void apply_driver_options(const GameSettings *s)
{
	if (!s->ndrv)
		return;
	DrvOptions o;
	if (drv_ask(&o, ASK_MS) != DRV_OK)
		fprintf(stderr, "deskpad-run: the OpenGL driver didn't say what options it has: those set in Advanced aren't used\n");
	for (int i = 0; i < s->ndrv && o.status == DRV_OK; i++) {
		const DrvOption *p = drv_find(&o, s->drv[i].name);
		if (p && drv_value_ok(p, s->drv[i].value))
			setenv(p->name, s->drv[i].value, 1);
		else
			fprintf(stderr, p ? "deskpad-run: %s: not a value it can have: not used\n" :
			        "deskpad-run: %s: the driver has no such option: not used\n", s->drv[i].name);
	}
	drv_free(&o);
}

static void read_settings(const Config *c, const char *sec, GameSettings *s, const GameSettings *base)
{
	*s = *base;
	s->drv = NULL, s->ndrv = 0;
	s->af = one_of(config_int(c, sec, "af", s->af), games_af_values, 5);
	s->msaa = one_of(config_int(c, sec, "msaa", s->msaa), games_msaa_values, 4);
	pick(s->traa, sizeof s->traa, config_get(c, sec, "traa", NULL), games_traa, 3);
	pick(s->vsync, sizeof s->vsync, config_get(c, sec, "vsync", NULL), games_vsync, 5);
	pick(s->d3d, sizeof s->d3d, config_get(c, sec, "d3d_renderer", NULL), games_d3d, 2);
	pick(s->freesync, sizeof s->freesync, config_get(c, sec, "freesync", NULL), games_freesync, 3);
	pick(s->post_aa, sizeof s->post_aa, config_get(c, sec, "post_aa", NULL), games_post_aa, 3);
	int f = config_int(c, sec, "fps_limit", s->fps_limit), sh = config_int(c, sec, "sharpen", s->sharpen);
	s->fps_limit = f < 0 ? 0 : f > 1000 ? 1000 : f;
	s->sharpen = sh < 0 ? 0 : sh > 100 ? 100 : sh;
	char (*names)[64] = malloc(MOST_DRIVER_OPTIONS * sizeof *names);
	int n = names ? config_keys(c, sec, "driver.", names, MOST_DRIVER_OPTIONS) : 0;
	for (int i = 0; i < n; i++) {
		char key[80];
		snprintf(key, sizeof key, "driver.%s", names[i]);
		if (drv_name_ok(names[i]) && !drv_left_out(names[i]))
			games_set_driver_option(s, names[i], config_get(c, sec, key, ""));
	}
	free(names);
}

void games_load(Games *g)
{
	memset(g, 0, sizeof *g);
	games_defaults(&g->global);
	char path[1024];
	config_path(path, sizeof path, "games.conf");
	Config *c = config_load(path);
	GameSettings def;
	games_defaults(&def);
	read_settings(c, "global", &g->global, &def);
	const char *secs[256];
	int ns = config_sections(c, secs, 256);
	for (int i = 0; i < ns; i++) {
		if (strncasecmp(secs[i], "game", 4) || !isdigit((unsigned char)secs[i][4]))
			continue;
		const char *name = config_get(c, secs[i], "name", "");
		if (!*name)
			continue;
		Game *x = games_add(g, name, config_get(c, secs[i], "match", ""), config_get(c, secs[i], "command", ""));
		if (x)
			games_clear_driver_options(&x->s), read_settings(c, secs[i], &x->s, &def);   /* (what isn't written: the defaults, not the global) */
	}
	config_free(c);
}

/* (as config_load reads it back: the \ of a Windows path isn't the start of a \t or a \n) */
static void write_text(FILE *f, const char *key, const char *value)
{
	char *v = config_escaped(value);
	fprintf(f, "%s = %s\n", key, v);
	free(v);
}

static void write_settings(FILE *f, const GameSettings *s)
{
	fprintf(f, "af = %d\nmsaa = %d\ntraa = %s\nvsync = %s\nfps_limit = %d\nd3d_renderer = %s\nfreesync = %s\n"
	        "post_aa = %s\nsharpen = %d\n", s->af, s->msaa, s->traa, s->vsync, s->fps_limit, s->d3d, s->freesync,
	        s->post_aa, s->sharpen);
	for (int i = 0; i < s->ndrv; i++) {
		char key[80];
		snprintf(key, sizeof key, "driver.%s", s->drv[i].name);
		write_text(f, key, s->drv[i].value);
	}
}

int games_save(const Games *g)
{
	char path[1024];
	config_path(path, sizeof path, "games.conf");
	Saving s;
	if (save_open(&s, path) != 0)
		return -1;
	FILE *f = s.f;
	fprintf(f, "# 3D graphics settings for games (Control Panel > 3D Graphics); deskpad-run uses them.\n\n[global]\n");
	write_settings(f, &g->global);
	for (int i = 0; i < g->n; i++) {
		const Game *x = &g->games[i];
		fprintf(f, "\n[game%d]\n", i + 1);
		write_text(f, "name", x->name), write_text(f, "match", x->match), write_text(f, "command", x->command);
		write_settings(f, &x->s);
	}
	return save_close(&s);
}

void games_free(Games *g)
{
	for (int i = 0; i < g->n; i++)
		games_clear_driver_options(&g->games[i].s);
	games_clear_driver_options(&g->global);
	free(g->games);
	g->games = NULL;
	g->n = 0;
}

Game *games_add(Games *g, const char *name, const char *match, const char *command)
{
	Game *v = realloc(g->games, (size_t)(g->n + 1) * sizeof *v);
	if (!v)
		return NULL;
	g->games = v;
	Game *x = &v[g->n++];
	memset(x, 0, sizeof *x);
	snprintf(x->name, sizeof x->name, "%s", name);
	snprintf(x->match, sizeof x->match, "%s", match);
	snprintf(x->command, sizeof x->command, "%s", command);
	x->s = g->global;
	x->s.drv = NULL, x->s.ndrv = 0;   /* (a copy of its own) */
	for (int i = 0; i < g->global.ndrv; i++)
		games_set_driver_option(&x->s, g->global.drv[i].name, g->global.drv[i].value);
	return x;
}

void games_remove(Games *g, int i)
{
	if (i < 0 || i >= g->n)
		return;
	games_clear_driver_options(&g->games[i].s);
	memmove(&g->games[i], &g->games[i + 1], (size_t)(g->n - i - 1) * sizeof *g->games);
	g->n--;
}

static const char *steam_appid(char *const argv[])
{
	static const char *const keys[] = {"SteamAppId", "SteamGameId", "STEAM_COMPAT_APP_ID"};
	for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
		const char *v = getenv(keys[i]);
		if (v && *v && strspn(v, "0123456789") == strlen(v) && strcmp(v, "0"))
			return v;
	}
	for (int i = 0; argv[i]; i++)   /* (Steam's reaper: ... AppId=12345 -- ...) */
		if (!strncmp(argv[i], "AppId=", 6) && argv[i][6] && strspn(argv[i] + 6, "0123456789") == strlen(argv[i] + 6))
			return argv[i] + 6;
	return NULL;
}

const Game *games_find(const Games *g, char *const argv[])
{
	const char *appid = steam_appid(argv);
	for (int k = 0; k < g->n; k++) {
		char rules[512];
		snprintf(rules, sizeof rules, "%s", g->games[k].match);
		for (char *save, *r = strtok_r(rules, ",", &save); r; r = strtok_r(NULL, ",", &save)) {
			while (isspace((unsigned char)*r))
				r++;
			size_t l = strlen(r);
			while (l && isspace((unsigned char)r[l - 1]))
				r[--l] = 0;
			if (!*r)
				continue;
			if (!strncasecmp(r, "steam:", 6)) {
				const char *id = r + 6;
				while (*id == ' ')
					id++;
				if (appid && !strcmp(id, appid))
					return &g->games[k];
				continue;
			}
			for (int i = 0; argv[i]; i++) {
				const char *b = strrchr(argv[i], '/');
				if (strchr(r, '/') ? !strcmp(argv[i], r) : !strcasecmp(b ? b + 1 : argv[i], r))
					return &g->games[k];
			}
		}
	}
	return NULL;
}

/* ---------- the environment ---------- */

static void add_list(const char *var, const char *sep, const char *value)   /* (to what's there already) */
{
	const char *old = getenv(var);
	char buf[2048];
	if (old && *old)
		snprintf(buf, sizeof buf, "%s%s%s", old, sep, value);
	else
		snprintf(buf, sizeof buf, "%s", value);
	setenv(var, buf, 1);
}

static uint32_t fnv(const char *s)
{
	uint32_t h = 2166136261u;
	for (; *s; s++)
		h = (h ^ (unsigned char)*s) * 16777619u;
	return h;
}

/* vkBasalt's configuration for these settings: written once per distinct one (games running at the same
   time with different settings don't overwrite each other's); its path, or NULL when it isn't needed */
static const char *vkbasalt(const GameSettings *s)
{
	static char path[1100];
	char text[512] = "", effects[32] = "";
	int len = 0;
	if (!strcmp(s->post_aa, "smaa")) {
		strcat(effects, "smaa");
		len += snprintf(text + len, sizeof text - (size_t)len,
		                "smaaEdgeDetection = luma\nsmaaThreshold = 0.05\nsmaaMaxSearchSteps = 32\n");
	} else if (!strcmp(s->post_aa, "fxaa")) {
		strcat(effects, "fxaa");
		len += snprintf(text + len, sizeof text - (size_t)len, "fxaaQualitySubpix = 0.75\nfxaaQualityEdgeThreshold = 0.125\n");
	}
	if (s->sharpen) {   /* (after the smoothing, so its edges aren't sharpened back) */
		strcat(effects, *effects ? ":cas" : "cas");
		len += snprintf(text + len, sizeof text - (size_t)len, "casSharpness = %d.%02d\n", s->sharpen / 100, s->sharpen % 100);
	}
	if (!*effects)
		return NULL;
	char full[700];
	snprintf(full, sizeof full, "# written by Deskpad\neffects = %s\n%stoggleKey = Home\nenableOnLaunch = True\n", effects, text);
	char dir[1024];
	config_cache_path(dir, sizeof dir, "deskpad");
	config_make_dirs(dir, 0755, 0755);
	snprintf(path, sizeof path, "%s/vkbasalt-%08x.conf", dir, fnv(full));
	FILE *f = fopen(path, "r");
	char old[700] = "";
	size_t got = f ? fread(old, 1, sizeof old - 1, f) : 0;
	if (f)
		fclose(f);
	old[got] = 0;
	if (strcmp(old, full)) {
		char tmp[1200];
		snprintf(tmp, sizeof tmp, "%s.%d", path, (int)getpid());
		if ((f = fopen(tmp, "w"))) {
			fputs(full, f);
			if (fclose(f) != 0 || rename(tmp, path) != 0)
				unlink(tmp);
		}
	}
	return path;
}

int games_apply_env(const GameSettings *s)
{
	char dxvk[1024] = "", wined3d[64] = "", n[32];
	int gl = 0, vk = 0;
	size_t dl = 0;
	apply_driver_options(s);   /* (first: the driver's asked in a program with nothing else of this in its environment) */
#define DXVK(...) (dl += (size_t)snprintf(dxvk + dl, sizeof dxvk - dl, "%s", dl ? "; " : ""), \
                   dl += (size_t)snprintf(dxvk + dl, sizeof dxvk - dl, __VA_ARGS__))
	if (s->af) {   /* (anisotropic filtering: the shim and the layer, and the drivers' and DXVK's own knobs) */
		const char *driver = s->af == 1 ? "0" : (snprintf(n, sizeof n, "%d", s->af), n);
		char af[8];
		snprintf(af, sizeof af, "%d", s->af);
		setenv("DESKPAD_AF", af, 1);
		setenv("RADV_TEX_ANISO", driver, 1);
		setenv("AMD_TEX_ANISO", driver, 1);
		DXVK("d3d9.samplerAnisotropy = %s", driver);
		DXVK("d3d11.samplerAnisotropy = %s", driver);
		gl = vk = 1;
	}
	if (s->msaa == 1) {
		setenv("DESKPAD_MSAA", "1", 1);
		DXVK("d3d11.disableMsaa = True");
		gl = 1;
	} else if (s->msaa) {
		snprintf(n, sizeof n, "%d", s->msaa);
		setenv("DESKPAD_MSAA", n, 1);
		snprintf(wined3d, sizeof wined3d, "SampleCount=%d", s->msaa);
		gl = 1;
	}
	if (!strcmp(s->d3d, "wined3d")) {   /* (DXVK can't force multisampling; Wine's own WineD3D can) */
		const char *old = getenv("WINEDLLOVERRIDES");
		char buf[1024];
		size_t ol = old ? strlen(old) : 0;
		while (ol && (old[ol - 1] == ';' || old[ol - 1] == ' '))
			ol--;
		if (ol)
			snprintf(buf, sizeof buf, "%.*s;d3d8,d3d9=b", (int)ol, old);
		else
			snprintf(buf, sizeof buf, "d3d8,d3d9=b");
		setenv("WINEDLLOVERRIDES", buf, 1);
		setenv("PROTON_USE_WINED3D", "1", 1);
	}
	if (strcmp(s->traa, "off")) {
		setenv("DESKPAD_TRAA", !strcmp(s->traa, "multisample") ? "1" : "2", 1);
		gl = 1;
		if (!strcmp(s->traa, "supersample")) {
			DXVK("d3d9.forceSampleRateShading = True");
			DXVK("d3d11.forceSampleRateShading = True");
		}
	}
	if (strcmp(s->vsync, "app")) {
		static const char *const modes[][2] = {{"off", "immediate"}, {"on", "fifo"}, {"fast", "mailbox"}, {"adaptive", "relaxed"}};
		for (size_t i = 0; i < 4; i++)
			if (!strcmp(s->vsync, modes[i][0]))
				setenv("MESA_VK_WSI_PRESENT_MODE", modes[i][1], 1);
		if (!strcmp(s->vsync, "off")) {
			setenv("vblank_mode", "0", 1);
			DXVK("dxgi.syncInterval = 0");
			DXVK("d3d9.presentInterval = 0");
		} else if (!strcmp(s->vsync, "on")) {
			setenv("vblank_mode", "3", 1);
			DXVK("dxgi.syncInterval = 1");
			DXVK("d3d9.presentInterval = 1");
		} else if (!strcmp(s->vsync, "fast")) {
			DXVK("dxgi.syncInterval = 0");
			DXVK("d3d9.presentInterval = 0");
			DXVK("dxvk.tearFree = True");
		} else {
			DXVK("dxgi.syncInterval = 1");
			DXVK("d3d9.presentInterval = 1");
			DXVK("dxvk.tearFree = False");
		}
	}
	if (strcmp(s->freesync, "app"))   /* (Mesa's driconf option, which takes no 1 or 0; X still has to allow it: Option "VariableRefresh") */
		setenv("adaptive_sync", !strcmp(s->freesync, "on") ? "true" : "false", 1);
	const char *vb = vkbasalt(s);
	if (vb) {
		setenv("ENABLE_VKBASALT", "1", 1);
		setenv("VKBASALT_CONFIG_FILE", vb, 1);
	}
	if (s->fps_limit) {
		snprintf(n, sizeof n, "%d", s->fps_limit);
		setenv("DESKPAD_FPS", n, 1);
		gl = vk = 1;
	}
	if (vk)
		setenv("DESKPAD_VK", "1", 1);
	if (gl) {   /* (the shim first, the rest of LD_PRELOAD after it, without a copy of it) */
		const char *shim = getenv("DESKPAD_GL_SHIM");
		if (!shim || !*shim)
			shim = DESKPAD_LIBDIR "/libdeskpad_gl.so";
		if (access(shim, R_OK) == 0) {
			const char *old = getenv("LD_PRELOAD");
			char rest[2048] = "", buf[3000];
			size_t rl = 0;
			if (old) {
				char tmp[2048];
				snprintf(tmp, sizeof tmp, "%s", old);
				for (char *save, *p = strtok_r(tmp, " :", &save); p && rl + 1 < sizeof rest;
				     p = strtok_r(NULL, " :", &save))
					if (strcmp(p, shim)) {
						int w = snprintf(rest + rl, sizeof rest - rl, ":%s", p);
						if (w < 0 || (size_t)w >= sizeof rest - rl) {
							rest[rl] = 0;   /* (not half a library's name) */
							break;
						}
						rl += (size_t)w;
					}
			}
			snprintf(buf, sizeof buf, "%s%s", shim, rest);
			setenv("LD_PRELOAD", buf, 1);
		}
	}
	if (*dxvk)
		add_list("DXVK_CONFIG", "; ", dxvk);
	if (*wined3d)
		add_list("WINE_D3D_CONFIG", ";", wined3d);
#undef DXVK
	return 0;
}

/* ---------- Steam ---------- */

static int steam_libraries(char libs[][1024], int max)
{
	static const char *const roots[] = {".local/share/Steam", ".steam/steam", ".steam/root",
	                                    ".var/app/com.valvesoftware.Steam/.local/share/Steam"};
	const char *home = getenv("HOME");
	int n = 0;
	for (size_t r = 0; r < sizeof roots / sizeof *roots && n < max; r++) {
		char root[1024], real[PATH_MAX], vdf[PATH_MAX + 64];
		snprintf(root, sizeof root, "%s/%s", home ? home : "", roots[r]);
		if (!realpath(root, real))
			continue;
		char cands[16][1024];
		int nc = 0;
		snprintf(cands[nc++], 1024, "%.1000s", real);
		snprintf(vdf, sizeof vdf, "%s/steamapps/libraryfolders.vdf", real);
		FILE *f = fopen(vdf, "r");
		char line[1200];
		while (f && nc < 16 && fgets(line, sizeof line, f)) {
			char *p = strstr(line, "\"path\"");
			if (!p)
				continue;
			char *q1 = strchr(p + 6, '"'), *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
			if (q1 && q2)
				snprintf(cands[nc++], 1024, "%.*s", (int)(q2 - q1 - 1), q1 + 1);
		}
		if (f)
			fclose(f);
		for (int c = 0; c < nc && n < max; c++) {
			char rc[PATH_MAX], sa[PATH_MAX + 16];
			struct stat st;
			if (!realpath(cands[c], rc))
				continue;
			snprintf(sa, sizeof sa, "%s/steamapps", rc);
			int seen = 0;
			for (int k = 0; k < n && !seen; k++)
				seen = !strcmp(libs[k], rc);
			if (!seen && strlen(rc) < 1000 && stat(sa, &st) == 0 && S_ISDIR(st.st_mode))
				snprintf(libs[n++], 1024, "%s", rc);
		}
	}
	return n;
}

static int by_name(const void *a, const void *b)
{
	return strcasecmp(((const SteamGame *)a)->name, ((const SteamGame *)b)->name);
}

static void vdf_value(const char *text, const char *key, char *out, size_t n)
{
	char want[64];
	snprintf(want, sizeof want, "\"%s\"", key);
	out[0] = 0;
	const char *p = strstr(text, want);
	if (!p)
		return;
	const char *q1 = strchr(p + strlen(want), '"'), *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
	if (q1 && q2)
		snprintf(out, n, "%.*s", (int)(q2 - q1 - 1), q1 + 1);
}

int games_steam(SteamGame *out, int max)
{
	char libs[8][1024];
	int nl = steam_libraries(libs, 8), n = 0;
	for (int l = 0; l < nl; l++) {
		char pat[1200];
		snprintf(pat, sizeof pat, "%.1000s/steamapps/appmanifest_*.acf", libs[l]);
		glob_t gl;
		if (glob(pat, 0, NULL, &gl) != 0)
			continue;
		for (size_t i = 0; i < gl.gl_pathc && n < max; i++) {
			FILE *f = fopen(gl.gl_pathv[i], "r");
			char text[4096];
			size_t got = f ? fread(text, 1, sizeof text - 1, f) : 0;
			if (f)
				fclose(f);
			text[got] = 0;
			SteamGame g;
			vdf_value(text, "appid", g.appid, sizeof g.appid);
			vdf_value(text, "name", g.name, sizeof g.name);
			if (!*g.appid || !*g.name || !strncasecmp(g.name, "Proton", 6) || !strncasecmp(g.name, "Steam Linux Runtime", 19) ||
			    !strncasecmp(g.name, "Steamworks Common", 17) || !strncasecmp(g.name, "Steam Runtime", 13) ||
			    !strncasecmp(g.name, "SteamVR", 7))
				continue;
			int dup = 0;
			for (int k = 0; k < n && !dup; k++)
				dup = !strcmp(out[k].appid, g.appid);
			if (!dup)
				out[n++] = g;
		}
		globfree(&gl);
	}
	qsort(out, (size_t)n, sizeof *out, by_name);
	return n;
}
