/* Hot keys: Deskpad's own shortcuts, which can be changed or turned off, and shortcuts of your own that run
 * a command. deskpad.conf [hotkeys]: ACTION = KEYS (or "none"), custom.N = KEYS COMMAND. KEYS are like
 * "Super+R", "Ctrl+Alt+T", "XF86AudioRaiseVolume", or several of those split by commas ("Super+L, XF86ScreenSaver":
 * either one). The keyboards' own keys (media, mail, calculator...) are bound by their standard XF86 names, so
 * they work on any keyboard that has them. Deskpad grabs them (src/main.c); Control Panel >
 * Keyboard > Hot Keys changes them. */
#ifndef DESKPAD_HOTKEYS_H
#define DESKPAD_HOTKEYS_H

#include <X11/Xlib.h>
#include <stddef.h>

enum {
	HK_START_MENU, HK_CLOSE, HK_SWITCH, HK_RUN, HK_DESKTOP, HK_EXPLORER, HK_CONTROL, HK_MAXIMIZE, HK_MINIMIZE,
	HK_LOCK, HK_VOLUME_UP, HK_VOLUME_DOWN, HK_MUTE, HK_TASKMGR, HK_SHOT, HK_SHOT_WINDOW, HK_SHOT_FULL,
	HK_SHOT_SAVE, HK_SHOT_COPY, HK_SHOT_TEXT, HK_PICK_COLOR, HK_CLIPBOARD,
	HK_WINDOW_MENU, HK_ON_TOP, HK_SNAP_LEFT, HK_SNAP_RIGHT, HK_MONITOR_LEFT, HK_MONITOR_RIGHT,
	HK_PLAY_PAUSE, HK_STOP, HK_PREVIOUS, HK_NEXT, HK_MIC_MUTE, HK_MEDIA_PLAYER, HK_COMPUTER, HK_BROWSER, HK_MAIL,
	HK_CALCULATOR, HK_SEARCH, HK_SYSTEM, HK_MINIMIZE_ALL, HK_CYCLE,
	HK_DESK_PREV, HK_DESK_NEXT, HK_DESK_NEW, HK_DESK_CLOSE,
	HK_RECORDER, HK_RECORD, HK_RECORD_PAUSE, HK_TERMINAL, HK_EMOJI,
	HK_NACTIONS,
	HK_CUSTOM = 100   /* (custom.N: HK_CUSTOM + N - 1) */
};

typedef struct {
	int action;
	KeySym sym;
	unsigned mods;           /* ShiftMask, ControlMask, Mod1Mask (Alt), Mod4Mask (Super) */
	char command[512];       /* (custom ones) */
} HotKey;

#define HK_MAX 96
extern const char *const hotkey_ids[HK_NACTIONS];
extern const char *const hotkey_defaults[HK_NACTIONS];

/* "Ctrl+Alt+T" -> sym, mods; 0 when it is one */
int hotkey_parse(const char *s, KeySym *sym, unsigned *mods);
/* 1 when a list of keys ("Super+L, XF86ScreenSaver") has these */
int hotkey_in(const char *list, KeySym sym, unsigned mods);
void hotkey_format(KeySym sym, unsigned mods, char *out, size_t n);
/* every hot key that's on (Deskpad's, then the custom ones); how many */
int hotkeys_load(HotKey *out, int max);
/* the one a key press is (NULL: none) */
const HotKey *hotkey_find(const HotKey *hk, int n, XKeyEvent *e);
int hotkey_is_screenshot(int action);
int hotkey_picks(int action);   /* (it takes the mouse to choose something on the screen: once, however long it's held) */
int hotkey_has_shift(int action);

/* a screenshot just read the screen (a root property, the pid): what had the keys to itself (a menu, the
   notification center) gave them up for it, and closes now it's in the picture */
#define SCREENSHOT_TAKEN "_DESKPAD_SCREENSHOT_TAKEN"

#endif
