/* Hot keys: see hotkeys.h. */
#include "hotkeys.h"
#include "config.h"

#include <X11/Xutil.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *const hotkey_ids[HK_NACTIONS] = {
    "start_menu", "close_window", "switch_windows", "run", "show_desktop", "explorer", "control_panel", "maximize",
    "minimize", "lock", "volume_up", "volume_down", "mute", "task_manager", "screenshot", "screenshot_window",
    "screenshot_screen", "screenshot_save", "screenshot_copy", "copy_text", "pick_color", "clipboard_history", "window_menu", "always_on_top", "snap_left", "snap_right",
    "monitor_left", "monitor_right", "play_pause", "stop", "previous_track", "next_track", "microphone_mute",
    "media_player", "my_computer", "web_browser", "mail", "calculator", "search", "system_properties",
    "minimize_all", "cycle_windows", "desktop_prev", "desktop_next", "desktop_new", "desktop_close",
    "screen_recorder", "record", "record_pause", "terminal", "emoji"};
/* (the Start menu also opens with the Windows key alone, always) */
const char *const hotkey_defaults[HK_NACTIONS] = {
    "Ctrl+Escape", "Alt+F4", "Alt+Tab", "Super+R", "Super+D", "Super+E", "none", "Super+Up", "Super+Down",
    "Super+L, XF86ScreenSaver",
    "XF86AudioRaiseVolume", "XF86AudioLowerVolume", "XF86AudioMute", "Ctrl+Shift+Escape", "Print", "Alt+Print",
    "Shift+Print", "Super+Print", "Ctrl+Print", "Shift+Super+T", "Shift+Super+C", "Super+V", "Alt+space", "Ctrl+Super+T", "Super+Left", "Super+Right", "Shift+Super+Left",
    "Shift+Super+Right",
    /* (the keyboards' own keys, by the names X gives the standard USB ones; two names where keyboards differ) */
    "XF86AudioPlay, XF86AudioPause", "XF86AudioStop", "XF86AudioPrev", "XF86AudioNext", "XF86AudioMicMute",
    "XF86AudioMedia, XF86Tools", "XF86MyComputer, XF86Explorer", "XF86WWW, XF86HomePage", "XF86Mail",
    "XF86Calculator", "XF86Search", "Super+Pause, Super+Break", "Super+M", "Alt+Escape",
    "Ctrl+Super+Left", "Ctrl+Super+Right", "Ctrl+Super+D", "Ctrl+Super+F4",
    /* (Recorder: its bar, recording begun or ended, paused or gone on with) */
    "Super+G", "Alt+Super+R", "Alt+Super+P", "Ctrl+Alt+T",
    /* (as in Windows) */
    "Super+period"};

static const struct { const char *name; unsigned mask; } mod_names[] = {
    {"Ctrl", ControlMask}, {"Alt", Mod1Mask}, {"Shift", ShiftMask}, {"Super", Mod4Mask},
    {"Control", ControlMask}, {"Win", Mod4Mask}};

int hotkey_parse(const char *s, KeySym *sym, unsigned *mods)
{
	char buf[128];
	snprintf(buf, sizeof buf, "%s", s);
	*mods = 0;
	*sym = NoSymbol;
	char *last = buf;
	for (char *p = buf; *p; p++)
		if (*p == '+' && p[1])
			last = p + 1;
	for (char *p = buf; p < last;) {   /* (the modifiers before the key) */
		char *plus = strchr(p, '+');
		if (!plus || plus >= last)
			break;
		*plus = 0;
		size_t i;
		for (i = 0; i < sizeof mod_names / sizeof *mod_names; i++)
			if (!strcasecmp(p, mod_names[i].name))
				break;
		if (i == sizeof mod_names / sizeof *mod_names)
			return -1;
		*mods |= mod_names[i].mask;
		p = plus + 1;
	}
	while (*last == ' ')
		last++;
	*sym = XStringToKeysym(last);
	if (*sym == NoSymbol)
		return -1;
	KeySym lower, upper;   /* ("Super+R" is the r key: keys are matched by their unshifted symbol) */
	XConvertCase(*sym, &lower, &upper);
	*sym = lower;
	return 0;
}

/* each of a list's keys ("Super+L, XF86ScreenSaver"), parsed; how many (at most max) */
static int parse_list(const char *list, KeySym *syms, unsigned *mods, int max)
{
	int n = 0;
	for (const char *p = list; *p && n < max;) {
		size_t len = strcspn(p, ",");
		char one[128];
		snprintf(one, sizeof one, "%.*s", (int)(len < sizeof one ? len : sizeof one - 1), p);
		char *s = one, *e = one + strlen(one);
		while (*s == ' ')
			s++;
		while (e > s && e[-1] == ' ')
			*--e = 0;
		if (*s && strcasecmp(s, "none") && hotkey_parse(s, &syms[n], &mods[n]) == 0)
			n++;
		p += len + (p[len] == ',');
	}
	return n;
}

int hotkey_in(const char *list, KeySym sym, unsigned mods)
{
	KeySym s[8];
	unsigned m[8];
	int n = parse_list(list, s, m, 8);
	for (int i = 0; i < n; i++)
		if (s[i] == sym && m[i] == mods)
			return 1;
	return 0;
}

void hotkey_format(KeySym sym, unsigned mods, char *out, size_t n)
{
	size_t k = 0;
	out[0] = 0;
	for (size_t i = 0; i < 4; i++)
		if (mods & mod_names[i].mask)
			k += (size_t)snprintf(out + k, k < n ? n - k : 0, "%s+", mod_names[i].name);
	const char *name = XKeysymToString(sym);
	char key[64];
	snprintf(key, sizeof key, "%s", name ? name : "?");
	if (strlen(key) == 1)
		key[0] = (char)toupper((unsigned char)key[0]);   /* ("Super+R", not "Super+r") */
	if (k < n)
		snprintf(out + k, n - k, "%s", key);
}

int hotkeys_load(HotKey *out, int max)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int n = 0;
	for (int a = 0; a < HK_NACTIONS && n < max; a++) {
		KeySym syms[8];
		unsigned mods[8];
		int k = parse_list(config_get(c, "hotkeys", hotkey_ids[a], hotkey_defaults[a]), syms, mods, 8);
		for (int i = 0; i < k && n < max; i++)
			out[n++] = (HotKey){a, syms[i], mods[i], ""};
	}
	for (int i = 1; i <= 32 && n < max; i++) {
		char key[24], v[640];
		snprintf(key, sizeof key, "custom.%d", i);
		snprintf(v, sizeof v, "%s", config_get(c, "hotkeys", key, ""));
		char *sp = strchr(v, ' ');
		if (!sp)
			continue;
		*sp = 0;
		char *cmd = sp + 1;
		while (*cmd == ' ')
			cmd++;
		KeySym sym;
		unsigned mods;
		if (!*cmd || hotkey_parse(v, &sym, &mods) != 0)
			continue;
		out[n] = (HotKey){HK_CUSTOM + i - 1, sym, mods, ""};
		snprintf(out[n].command, sizeof out[n].command, "%s", cmd);
		n++;
	}
	config_free(c);
	return n;
}

const HotKey *hotkey_find(const HotKey *hk, int n, XKeyEvent *e)
{
	KeySym k = XLookupKeysym(e, 0);
	unsigned mods = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
	for (int i = 0; i < n; i++) {
		const HotKey *h = &hk[i];
		/* (Alt+Shift+Tab / Alt+Shift+Esc / Super+Shift+M: the reverse of the base action) */
		unsigned want = h->mods, got = hotkey_has_shift(h->action) ? mods & ~(ShiftMask & ~h->mods) : mods;
		KeySym sym = h->sym == k ? k : XLookupKeysym(e, (mods & ShiftMask) ? 1 : 0);
		if (h->sym == sym && want == got)
			return h;
	}
	return NULL;
}

int hotkey_is_screenshot(int action)
{
	return action == HK_SHOT || action == HK_SHOT_WINDOW || action == HK_SHOT_FULL ||
	       action == HK_SHOT_SAVE || action == HK_SHOT_COPY || action == HK_SHOT_TEXT;
}

int hotkey_picks(int action)
{
	return action == HK_PICK_COLOR || hotkey_is_screenshot(action);
}

int hotkey_has_shift(int action)
{
	return action == HK_SWITCH || action == HK_CYCLE || action == HK_MINIMIZE_ALL;
}
