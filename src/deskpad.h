/* Deskpad: a floating window manager with a Windows 2000-style desktop. */
#ifndef DESKPAD_H
#define DESKPAD_H

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include "draw.h"
#include "font.h"
#include "icons.h"
#include "config.h"
#include "evsound.h"
#include "i18n.h"
#include "input.h"
#include "autostart.h"
#include "pads.h"
#include "monitors.h"
#include "hotkeys.h"

#include "version.h"

/* sizes, as in Windows 2000 at 96 dpi: L_ in logical pixels (what Deskpad's own windows are drawn in), and without,
 * the screen's (Accessibility Options' text size scales them: wm_pct; what clients and their frames are measured in) */
extern int wm_pct;
static inline int wm_px(int v)
{
	return v * wm_pct / 100;
}
static inline int wm_lx(int p)   /* (a screen pixel: the logical one it's part of, as wm_px lays them) */
{
	return wm_pct == 100 ? p : p >= 0 ? (p * 100 + 99) / wm_pct : -1 - ((-p - 1) * 100) / wm_pct;
}
static inline int wm_lg(int p)   /* (the screen's pixels to logical ones, rounded up) */
{
	return (p * 100 + wm_pct - 1) / wm_pct;
}
/* right to left (Arabic, Hebrew, Persian...: the toolkit's rule, ui_language_rtl): Deskpad's own windows (the frames'
 * captions, the taskbar, the menus, Alt+Tab, the calendar, Run) mirrored as Arabic Windows mirrors its shell. Each is
 * drawn as usual, left to right, into a Surface marked mirror (its text and icons drawn flipped where they go), and
 * flipped on its way to the screen (wm_present); the pointer's x is flipped coming in (wm_flip) */
extern int wm_rtl;
void wm_present_part(const Surface *s, Window win, int w, int x, int y, int pw, int ph);   /* (pw x ph of it, from x, y of s; win is w wide) */
void wm_present(const Surface *s, Window win, int w, int h);   /* (s's top-left w x h onto win: screen pixels) */
static inline KeySym wm_arrow(KeySym k)   /* (Left and Right as they point on a mirrored screen; the keypad's as the others) */
{
	if (k >= XK_KP_Home && k <= XK_KP_End)
		k = k - XK_KP_Home + XK_Home;
	return !wm_rtl ? k : k == XK_Left ? XK_Right : k == XK_Right ? XK_Left : k;
}
static inline int wm_flip(int px, int pw)   /* (a point px across a window pw wide (screen pixels), as it's drawn) */
{
	return wm_rtl ? pw - 1 - px : px;
}
#define L_BORDER 4      /* sizing border around a window */
#define L_TITLE_H wm_title_h   /* caption: 18, taller for a bigger title bar font (main.c) */
#define L_BTN_Y (L_BORDER + (L_TITLE_H - L_BTN_H) / 2)   /* (the caption buttons, in its middle) */
#define L_TITLE_GAP 1   /* face-colored line between caption and client */
#define L_BTN_W 16      /* caption buttons */
#define L_BTN_H 14
#define L_TASKBAR_H 28
#define L_CORNER 16     /* how far along an edge a corner resize reaches */
#define BORDER wm_px(L_BORDER)
#define TITLE_H (wm_px(L_BORDER + L_TITLE_H) - wm_px(L_BORDER))
#define TITLE_GAP (wm_px(L_BORDER + L_TITLE_H + L_TITLE_GAP) - wm_px(L_BORDER + L_TITLE_H))
#define TASKBAR_H wm_px(L_TASKBAR_H)
#define CORNER wm_px(L_CORNER)

enum Atom_ {
	WM_PROTOCOLS, WM_DELETE_WINDOW, WM_TAKE_FOCUS, WM_STATE, WM_CHANGE_STATE, UTF8_STRING, MOTIF_WM_HINTS,
	NET_SUPPORTED, NET_SUPPORTING_WM_CHECK, NET_CLIENT_LIST, NET_CLIENT_LIST_STACKING, NET_ACTIVE_WINDOW,
	NET_WM_NAME, NET_WORKAREA, NET_NUMBER_OF_DESKTOPS, NET_CURRENT_DESKTOP, NET_WM_DESKTOP,
	NET_CLOSE_WINDOW, NET_WM_STATE, NET_WM_STATE_FULLSCREEN, NET_WM_STATE_HIDDEN,
	NET_WM_STATE_MAXIMIZED_VERT, NET_WM_STATE_MAXIMIZED_HORZ, NET_WM_STATE_DEMANDS_ATTENTION, NET_WM_STATE_ABOVE,
	NET_WM_WINDOW_TYPE, NET_WM_WINDOW_TYPE_DOCK, NET_WM_WINDOW_TYPE_DESKTOP,
	NET_WM_WINDOW_TYPE_DIALOG, NET_WM_WINDOW_TYPE_SPLASH, NET_WM_WINDOW_TYPE_NOTIFICATION,
	NET_WM_WINDOW_TYPE_UTILITY, NET_FRAME_EXTENTS, NET_WM_ALLOWED_ACTIONS, NET_WM_MOVERESIZE,
	NET_WM_PID, NET_WM_ICON, NET_WM_PING, GTK_WORKAREAS,
	DESKPAD_COMMAND, DESKPAD_SHOT_TAKEN, DESKPAD_OWN_ALT, DESKPAD_DRAWN,
	/* (not advertised in _NET_SUPPORTED: everything from DESKPAD_COMMAND on) */
	GTK_APPLICATION_ID, XSETTINGS_SETTINGS, MANAGER, NET_SYSTEM_TRAY_OPCODE, NET_SYSTEM_TRAY_ORIENTATION,
	NET_SYSTEM_TRAY_VISUAL, XEMBED, XEMBED_INFO,
	NATOMS
};

enum { SNAP_NONE, SNAP_LEFT, SNAP_RIGHT, SNAP_TL, SNAP_TR, SNAP_BL, SNAP_BR };
enum { EDGE_BOTTOM, EDGE_TOP, EDGE_LEFT, EDGE_RIGHT };
#define L_TASKBAR_SIDE_W 84
#define TASKBAR_SIDE_W wm_px(L_TASKBAR_SIDE_W)

enum Hit {
	HIT_NONE, HIT_CLIENT, HIT_TITLE, HIT_CLOSE, HIT_MAX, HIT_MIN, HIT_ICON,
	/* resizing: which edges move */
	HIT_N = 0x10, HIT_S = 0x20, HIT_W = 0x40, HIT_E = 0x80,
};

typedef struct Client {
	Window win, frame;
	int x, y, w, h;               /* client area, root coordinates */
	int sx, sy, sw, sh;           /* geometry before maximize/fullscreen */
	int minw, minh, maxw, maxh, incw, inch, basew, baseh;
	char title[256];
	int decorated;                /* title bar and border drawn now (not when fullscreen or no_frame) */
	int no_frame;                 /* the app draws its own title bar (_MOTIF_WM_HINTS: no decorations) */
	int gtk;                      /* a GTK window (framed even when it asks not to be); -1: not checked yet */
	Picture icon;                 /* 16x16 from _NET_WM_ICON (ours to free), or 0 */
	Picture icon32;               /* 32x32 from _NET_WM_ICON (for Alt+Tab switcher, ours to free), or 0 */
	Picture theme_icon;           /* else the theme's, by its class (the theme cache's), or 0 */
	Picture theme_icon32;         /* 32x32 theme icon for Alt+Tab switcher */
	/* Alt+Tab's preview: a small picture of its contents, taken while it was last seen whole (switcher.c; ours to
	   free), or 0. thumb_w x thumb_h is its size (the screen's pixels), cw x ch the window's then, at when (ms) */
	Pixmap thumb_pm;
	Picture thumb;
	int thumb_w, thumb_h, thumb_cw, thumb_ch;
	long thumb_at;
	int thumb_part, thumb_old;    /* (of a part of it only; not how it looks now: taken again as the switcher opens) */
	int desktop;                  /* 0..num_desktops-1, or -1 for all desktops (sticky) */
	char *app_id;                 /* the program it belongs to (desktop file id), or NULL; see client_app */
	char *group_key;              /* what groups it on the taskbar: the app id, else "class:<WM_CLASS>" */
	char *place_key;              /* its program's, for remembering where it was: WM_CLASS's class.name (NULL: none) */
	unsigned app_gen;             /* the app list it was matched against */
	int dialog;                   /* dialogs: close button only, can't maximize */
	int maximized, fullscreen, iconic;
	int snapped;                  /* SNAP_LEFT, SNAP_RIGHT: filling that half of its monitor (sx.. its place before) */
	int can_ping;                 /* answers _NET_WM_PING: a hung one can be told */
	long ping_at;                 /* when it was pinged and hasn't answered yet (ms; 0: not waiting) */
	unsigned folders;             /* one of Explorer's folder windows (folders.c): another number each time its folders change; 0: it isn't */
	int above;                    /* always on top (_NET_WM_STATE_ABOVE): kept over the other windows */
	int attention;                /* it wants to be looked at (it opened, or asked for the keyboard, while another was
	                                 being typed in; or asked for attention itself): its taskbar button flashes, and is lit until it's gone to */
	long attention_at;            /* when it began to (ms) */
	int lit;                      /* its button is, as it's drawn now */
	int on_desktop;               /* it belongs on the desktop (a sticky note: _DESKPAD_ON_DESKTOP): Show the Desktop
	                                 and Minimize All leave it where it is */
	long waiting;                 /* (not on the screen yet: since when its program, one of ours, has been drawing it, ms) */
	int auto_fullscreen;          /* made full screen for covering the screen borderless (it never asked) */
	int can_delete, can_take_focus, accepts_input;
	int ignore_unmaps;            /* unmaps we cause by reparenting or minimizing */
	int pressed;                  /* caption button held down (enum Hit) */
	int hover;                    /* the pointer is still over the held button */
	int cursor;                   /* the sizing edge whose cursor the frame shows (0: arrow) */
	Surface buf;                  /* the caption, drawn off screen */
	Window transient_for;
	struct Client *next;          /* in the order they were opened (the taskbar's order) */
} Client;

/* ~/.config/deskpad/deskpad.conf, read at start and on `deskpadctl reload` (the Control Panel's Apply) */
typedef struct {
	int always_on_top;            /* [taskbar] always_on_top: windows can't cover it; maximized ones stop above it */
	int show_clock, clock_24h;    /* [taskbar] show_clock, clock_24h */
	int clock_seconds, week_numbers;   /* [taskbar]: the clock's seconds; the weeks' numbers in its calendar */
	struct {                      /* [clocks] zone1, name1, zone2, name2: other places' time, in the clock's tooltip and calendar
	                                 (show1, show2 off: none) */
		char zone[64], name[96];
	} clocks[2];
	int volume_icon;              /* [taskbar] volume_icon: the speaker in the tray (deskpad-volume --tray) */
	int show_quick_launch;        /* [taskbar] show_quick_launch (classic) */
	int modern;                   /* [taskbar] buttons = icons (modern: grouped, pinned) | labels (classic) */
	int tb_edge;                  /* [taskbar] edge: EDGE_BOTTOM/TOP/LEFT/RIGHT */
	int auto_hide;                /* [taskbar] auto_hide: collapse to 2px edge strip when pointer leaves */
	int multi_monitor;            /* [taskbar] multi_monitor: show secondary taskbars on other monitors */
	int num_desktops;             /* [desktops] count: 1..9 */
	int show_run, show_log_off;   /* [start] show_run, show_log_off */
	char tray_hidden[1024];       /* [tray] hidden: the tray icons tucked behind the arrow (their WM_CLASS names,
	                                 comma-separated) */
	int frame_gtk;                /* [windows] frame_gtk_apps: be the GTK settings manager and frame GTK apps */
	int snap;                     /* [windows] snap: dragged to a screen's edge, a window fills its half (or all) */
	int middle_close;             /* [taskbar] middle_click_closes: a middle-click on a taskbar button closes the window
	                                 (else, on the icons, it opens another of that program) */
	int middle_paste;             /* [mouse] middle_paste: a middle-click pastes what's selected, as X does; else that's
	                                 let go of before the program gets the click */
	int alt_drag;                 /* [windows] alt_drag: Alt+drag moves a window from anywhere, Alt+right-drag sizes */
	int remember_places;          /* [windows] remember_places: a program's window opens where its last one was */
	int reopen_folders;           /* explorer.conf's [view] reopen: the folder windows open as the session ends opened again in the next */
	int monitor_minutes;          /* [power] monitor_minutes: DPMS off after (0: never) */
	int standby_minutes, hibernate_minutes;   /* [power]: idle this long, suspend or hibernate (0: never) */
	int not_while_sound, not_while_fullscreen;   /* [power]: what keeps the computer up */
	int lock_on_sleep;            /* [screensaver] lock_on_sleep: locked before it sleeps (deskpad-session, without logind) */
	int power_button_ask;         /* [power] power_button_ask: the power button opens the Shut Down dialog */
	char saver[16];               /* [screensaver] name: deskpad-lock --saver it after a while idle ("none": not) */
	int saver_minutes;            /* [screensaver] wait_minutes */
	char gtk_theme[64], icon_theme[64], cursor_theme[64];   /* [appearance]: the look ("" leaves it to GTK's own) */
	int cursor_size;              /* [appearance] cursor_size */
	/* [appearance]'s fonts and effects (Display > Appearance > Fonts and Effects): "" or -1 when they aren't set
	   (then GTK's own settings.ini, and fontconfig's, decide) */
	char gtk_font[128];           /* font: GTK's interface font, "Family Size" */
	int xft_antialias, xft_hinting;   /* antialias, hinting */
	char xft_hintstyle[16], xft_rgba[8];   /* hint_style (hintslight...), subpixel (none, rgb...) */
	int event_sounds, input_sounds, animations;   /* GTK's event and feedback sounds; its animations */
	int double_click;             /* [mouse] double_click: ms (GTK's too, through XSETTINGS) */
	int cursor_blink;             /* [keyboard] cursor_blink: ms a blink takes (0: steady); -1: GTK's own */
	int xft_dpi;                  /* the main display's DPI, for programs (Xft/DPI); 0: none given (dpi.c) */
} Settings;
extern Settings settings;

/* the display and everything the parts share */
extern Display *dpy;
extern int screen, sw, sh;
extern Window root, desktop_win;
extern Atom atoms[NATOMS];
extern Client *clients;           /* newest last */
extern Client *active;
extern Client *stack[];           /* top of the stack first; for Alt+Tab too */
extern int nstack;
extern int cur_desktop, num_desktops;
extern BFont *font, *font_bold;   /* (Appearance > Advanced's fonts: the windows' text, plain and bold) */
extern BFont *font_title, *font_menu, *font_menu_bold;   /* (title bars; menus) */
extern int wm_title_h;
extern int running;
extern int scanning;   /* (the windows already there when Deskpad starts: being taken on) */

/* screen.c: the resolutions set again at login (Display Properties'), and night light */
void display_restore(void);
void dpi_restore(void);              /* each display's DPI set again, and the main one's given to programs */
int dpi_handle(XEvent *e);           /* RandR's events: 1 when taken */
void xresource_set(const char *name, const char *value);   /* a line of the resource database (NULL: taken out) */

/* pointers.c: the mouse pointers' theme and size, for Deskpad itself and every program */
void pointers_apply(void);
void dpi_reload(void);
/* typing.c: what's typed in Deskpad's own boxes: accents, and an input method (fcitx, ibus) */
typedef struct {
	int is, n;                   /* (is: anything at all) */
	KeySym sym, base;            /* what the key means; and without Shift and the like */
	unsigned state;
	char text[1024];             /* what it types, in UTF-8 (n bytes): an input method gives a whole sentence at once */
} Typed;
/* a key pressed or let go in a box of win, its caret at x, y there (the screen's pixels; its foot): what it comes to is given to
   typed, now or in a moment, perhaps several keys later, perhaps never (the input method has kept it) */
void typing_key(XKeyEvent *e, Window win, int x, int y, void (*typed)(const Typed *));
void typing_end(Window win);         /* the box is gone, or typed in no more */
int typing_fd(void);
void typing_read(void);
int typing_tick(void);               /* ms until it wants to be called again */
void input_method_environment(void); /* XMODIFIERS, GTK_IM_MODULE, QT_IM_MODULE: as was chosen, or when they aren't set and there's one */
void session_programs(void (*start)(const char *cmd));   /* those that start with it (XDG autostart), and the input method chosen */
/* background.c: the desktop's color and picture, or its slide show */
void background_draw(void);          /* as the settings have it now (and the screen's size) */
void background_next(void);          /* the slide show's next picture, now */
int background_tick(void);           /* ms until it wants to be called again */
int night_tick(void);                /* ms until it wants to be called again */
void night_changed(void);            /* the settings or the screens changed: set again */
int power_handle(XEvent *e);          /* Keep Awake turned on or off (1: that was it) */
void power_apply(void);              /* DPMS, from the settings */
int power_tick(void);                /* the idle checks; ms until it wants to be called again */
void power_end_session(const char *what);   /* logoff, poweroff, reboot: the windows closed first */
/* folders.c: the folder windows, remembered for the next session */
void folders_client(Client *c);
void folders_property(Client *c, Atom a);
void folders_apply(void);
void folders_restore(void);
void folders_ending(int is);
void folders_shutting_down(void);
int folders_tick(void);
int power_ending(void);              /* (the session is ending: windows going are no news) */
/* bell.c: a program's bell plays the Default Beep sound */
void bell_apply(void);     /* (as the sounds are set now) */
void bell_restore(void);   /* (the X server's own beep back, when Deskpad ends) */
int bell_handle(XEvent *e);
void access_apply(void);         /* Accessibility Options' keyboard and mouse aids (access.c), as they're set now */
int access_handle(XEvent *e);    /* (ToggleKeys: a lock key's light) */
void power_grab_keys(void);
int power_key(KeySym k);             /* the power button, when it's to ask; 1: taken */

/* gamepads.c: game controllers plugged in: their lights, and playing with one as somebody there */
void gamepads_start(void);
int gamepads_fd(void);               /* (-1: none) */
void gamepads_read(void);
int gamepads_tick(void);             /* ms until it wants to be called again (-1: nothing's due) */

/* main.c */
void spawn(const char *cmd);
void shell_quote(char *out, size_t n, const char *s);   /* (single-quoted, for sh -c) */
void hotkey_text(int action, char *out, size_t n);   /* (its keys as set: "Alt+F4"; "" when off) */
const char *terminal_command(void);  /* $TERMINAL, else xterm */
void workarea_tell(void);             /* (what's free for windows, for the programs that ask) */

/* client.c */
Client *manage(Window w, const XWindowAttributes *wa);
/* how a window stops being managed: let go (put back on the root, withdrawn), destroyed (nothing left to touch),
 * or taken out of its frame by its own program (left where the program put it) */
enum { UNMANAGE_RELEASE, UNMANAGE_DESTROYED, UNMANAGE_TAKEN };
void unmanage(Client *c, int how);
Client *find_client(Window w);       /* by client or frame window */
void client_apply(Client *c);        /* move/resize the frame and client to c's geometry */
void client_focus(Client *c);        /* NULL: nothing */
void client_middle_grab(Client *c);  /* the middle button, in the one that has the focus: as [mouse] middle_paste says */
void client_click(Client *c, const XButtonEvent *e);   /* a click in its window, that Deskpad has first */
void client_raise(Client *c);
void client_activate(Client *c);     /* restore, raise and focus */
void client_iconify(Client *c);
void client_set_above(Client *c, int on);   /* always on top, or not */
void client_toggle_max(Client *c);
void client_snap(Client *c, int side, int m);   /* SNAP_LEFT/RIGHT: half of monitor m; SNAP_NONE: back */
void client_to_monitor(Client *c, int dir);     /* to the next monitor (dir 1) or the one before (-1) */
/* someone is typing in the active window (a key within the last second, not one that ends a line): a window
   that isn't part of the same program doesn't get to take the keyboard */
void client_typed(int keycode);
void client_typing_over(void);
int client_would_steal(const Client *c);
void client_wants_attention(Client *c, int on);
int attention_tick(void);            /* their buttons flash: ms to the next change, -1: none does */
int client_pid(const Client *c, long *pid);   /* (its process, when it's on this machine: 1) */
void client_ping(Client *c);         /* closing: is it still answering? */
int client_pong(XClientMessageEvent *e);   /* (a ping's answer: 1 when it was one) */
int clients_ping_tick(void);         /* the ones that didn't answer: offered to be ended; ms to the next check */
void client_appear(Client *c);    /* one that was waited for: on the screen now */
int clients_waiting_tick(void);   /* those waited for too long put there; the ms until the next (-1: none) */
void client_fullscreen(Client *c, int on);
void client_asked_while_full(Client *c, const XConfigureRequestEvent *e);
Window client_over_taskbar(int m);
int client_covers_screen(const Client *c);   /* (borderless and the whole screen: a game, full screen) */
/* the part of it (root coordinates) on the screen and not under another window, a taskbar's edge trimmed; 0: none */
int client_visible_part(const Client *c, int *x, int *y, int *w, int *h, Window skip);   /* (skip: not counted over it) */
void clients_restack(void);   /* the Start menu gone: a full-screen window back over the taskbar */
void client_close(Client *c);
void client_update_title(Client *c);
void client_update_hints(Client *c);
void client_update_motif(Client *c);   /* frame or no frame, as the app asks */
int client_own_title_bar(Client *c);   /* 0: not a window with two title bars; 1: framed; 2: left to its own */
void client_keep_own_title_bar(Client *c, int on);
int client_alive(const Client *c);     /* it hasn't gone since */
int client_own_alt(const Client *c);   /* Alt with the mouse is the program's, not taken to move the window */
void client_update_icon(Client *c);
void client_icons_changed(Window w);   /* (tells one of Deskpad's windows) */
void client_app(Client *c);          /* (re)works out app_id and group_key when the app list changed */
void client_constrain(Client *c, int *w, int *h);
static inline int client_fixed_size(const Client *c)   /* (its smallest is its largest: it can't be sized or maximized) */
{
	return c->maxw && c->maxw == c->minw && c->maxh == c->minh;
}
void clients_update_ewmh(void);
void clients_uncovering(int on);      /* one of our menus is about to go from over them (0: it's gone): see the function */
void focus_next(int dir);            /* Alt+Tab */
void focus_cycle(int dir);           /* Alt+Esc: immediate Z-order cycle */
int client_on_desktop(const Client *c, int d);
void client_set_desktop(Client *c, int d);
void desktop_switch(int d);
void desktop_set_count(int n);
void desktop_add(void);
void desktop_remove_current(void);
void clients_screen_resized(void);   /* maximized and full-screen windows refit; the rest stay reachable */

/* switcher.c: visual Alt+Tab window switcher */
void switcher_step(int dir);
void switcher_close(int activate);
void switcher_forget(Client *c);
int switcher_handle(XEvent *e);
int switcher_tick(void);   /* (previews still to come, while it's open: ms to the next look; -1 none) */
/* its preview taken now, if what's on the screen there is surely its own (cheap: a few XRender scalings) */
void switcher_snap(Client *c);
void switcher_drop_snap(Client *c);   /* (it's going: its preview freed) */
/* (a window shown, raised, sized, or something over the windows gone: what's newly showing may not be drawn yet, so
   for a moment nothing's taken) */
void switcher_uncovered(void);

/* rules.c: per-application window rules (rules.conf) */
void rules_reload(void);
int rules_no_frame(Window w);
void rules_apply(Client *c);

/* frame.c */
void frame_keyboard(Client *c, int size);   /* the window menu's Move (0) or Size (1): by the arrow keys */
int frame_key_event(XEvent *e);      /* (while that's on: the keys and clicks are its; 1 when taken) */
void frame_alt_grab(Client *c);      /* Alt+drag's buttons on its frame, as the settings say */
void frame_draw(Client *c);
int frame_hit(Client *c, int x, int y);   /* frame-relative */
void frame_extents(const Client *c, int *l, int *r, int *t, int *b);
void frame_button_press(Client *c, XButtonEvent *e);
void frame_motion(XMotionEvent *e);
void frame_leave(XCrossingEvent *e);
void frame_button_release(XButtonEvent *e);
int frame_dragging(void);
void frame_forget(Client *c);        /* c is going away: drop any drag or click on it */
void frame_cursors_reset(void);      /* (the pointer theme changed: made again when next shown) */
/* _NET_WM_MOVERESIZE: an app without our frame asks us to move or size it from its own title bar/edges */
void frame_moveresize(Client *c, int x_root, int y_root, long direction);

/* taskbar.c */
void taskbar_init(void);
void taskbar_resize(void);           /* after the screen changed size */
void taskbar_on_top(void);           /* raised above the windows, when it's set to be */
void taskbar_show_desktop(void);     /* minimize everything; again: bring it back */
void taskbar_minimize_all(int restore); /* Win+M / Win+Shift+M */
void taskbar_forget_icon(Picture p); /* (a window's icon freed: menus stop using it) */
void taskbar_draw(void);
void taskbar_press(XButtonEvent *e);
void taskbar_release(XButtonEvent *e);
void taskbar_motion(XMotionEvent *e);
void taskbar_leave(void);
Window taskbar_window(void);
int taskbar_is_window(Window w);     /* main bar or any secondary monitor bar */
void taskbar_enter(Window w);        /* auto-hide unhide trigger */
void taskbar_apply_settings(void);   /* edge, auto-hide, multi-monitor reloaded */
void taskbar_start_menu(void);       /* toggle the Start menu */
int taskbar_number_key(int n, int shift);   /* Super+1..0: the nth program on the taskbar; 0 when there's none */
int taskbar_tick(void);              /* redraw the clock if the minute changed; ms to the next check */

/* menu.c */
enum { MENU_ICON_NONE, MENU_ICON_FOLDER, MENU_ICON_APP };
typedef struct MenuItem {
	const char *label;
	const char *command;             /* run with sh -c */
	void (*action)(const struct MenuItem *it);
	const void *data;                /* for the action */
	const char *icon_name;           /* from the icon theme, drawn instead of `icon` when found */
	Picture icon_pic;                /* or a picture of its own (a window's icon; not owned) */
	const struct MenuItem *sub;      /* a submenu (cascades to the side) */
	int nsub;
	int icon;
	int separator, disabled;
	int checked;                     /* (a check mark where the icon goes) */
	int bold;                        /* (the default: what double-clicking does, as Windows showed it) */
	const char *keys;                /* (its shortcut, right-aligned: "Alt+F4") */
	int field;                       /* (the Start menu's search box: drawn as one, its label what's typed) */
	/* the Start menu's two columns: 0 the left one (programs), 1 the right one (places), 2 along the bottom (the
	   user's picture, Log Off, Shut Down), 3 across the top (the search box). push_down: it and what's after it in
	   its column sit at the column's foot. face: the user's picture drawn before the label */
	int column, push_down, face;
	const char *hint;                /* (a field's gray words while nothing's typed) */
	/* a small X at the row's end (a window in the taskbar's list): clicked (or the row middle-clicked, or Delete
	 * pressed on it), this runs and the menu stays open. It's for the owner to gray the row (disabled) */
	void (*close)(const struct MenuItem *it);
	int pin;                         /* (with close: a pin there instead of the X; 1 shown when lit, 2 always: pinned) */
	/* a right-click's menu for a place, by the Start menu's owner: "computer", "dir:<path>", "file:<path>", "user"
	   (NULL: an app's, by its data, or none) */
	const char *ctx;
} MenuItem;
/* frequent.c: the programs used most (desktop file ids), counted as each starts */
void frequent_count(const char *id);
int frequent_list(char ids[][128], int max);

/* the Start menu: bottom-left corner at (x, y) (right to left: its bottom-right; the bar being along the top or
   down a side, its top corner there); on_close runs once it's gone */
void menu_open(const MenuItem *items, int n, int x, int y, void (*on_close)(void));
/* a context menu at the pointer (top-left at x, y; right to left, top-right; flipped to stay on screen) */
void menu_popup(const MenuItem *items, int n, int x, int y);
void menu_set_context(void (*f)(const MenuItem *it, int x, int y));   /* right-click handler for items */
/* what's typed with the Start menu open: the items to show for it (its own), how many */
void menu_set_search(int (*f)(const char *query, const MenuItem **out));
void menu_draw_icon(const MenuItem *it, Surface *s, int x, int y);   /* 16x16 */
void menu_close(void);
int menu_handle(XEvent *e);          /* 1 when the event was the menu's */
int menu_is_open(void);
int menu_tick(void);                 /* a submenu that waited its delay; ms to the next, or -1 */

/* calendar.c: the clock's calendar, opened over the taskbar (its right edge at x, right to left its left edge; its
   bottom at y) */
void calendar_toggle(int x, int y);
void calendar_close(void);
int calendar_is_open(void);
/* the other places' clocks (Date/Time Properties > Additional Clocks): what each shows now */
typedef struct {
	char name[96], time[32], day[48];   /* (day: its weekday, when that isn't today's here; "": it is) */
	int h, m, s;                  /* (h -1: its zone is gone from the system) */
} OtherClock;
int clocks_elsewhere(time_t now, int fresh, OtherClock out[2]);   /* how many; fresh: their zones' files read again */
int calendar_handle(XEvent *e);
time_t clock_now(void);              /* the time of day, to the second it is */
int clock_until(time_t when);        /* ms until then (1 when it's gone by; a minute at most) */
int calendar_tick(void);             /* ms to the clock's next second while open, or -1 */

/* apps.c */
const MenuItem *apps_programs(int *n);   /* the Programs folders (rescanned when apps change) */
void user_dirs_make(void);   /* userdirs.c: Desktop, Documents, Downloads... made when missing */
/* an app by desktop file id (as pinned): its name, command and icon name, or 0 when it's gone */
const char *apps_renamed(const char *id);
int apps_find(const char *id, const char **name, const char **command, const char **icon);
const char *apps_bin(const char *id);   /* the program its Exec runs (its file name), or NULL */
const char *apps_file(const char *id);   /* its .desktop file (NULL: not known) */
unsigned apps_generation(void);      /* changes whenever the app list is rebuilt */
/* the program a window belongs to: its desktop file id (valid until the next rebuild), or NULL */
const char *apps_match(const char *res_class, const char *res_name, const char *gtk_id, const char *exe);
int apps_watch_fd(void);             /* inotify on the applications folders (-1: none) */
void apps_changed(void);             /* that fd is readable */
int apps_tick(int can_rescan);       /* ms to the pending rescan, -1 none, -2 rescanned just now */

/* quicklaunch (taskbar.c) */
int quicklaunch_has(const char *id);
void quicklaunch_add(const char *id);
void quicklaunch_remove(const char *id);

/* xsettings.c */
int xsettings_init(void);
int xsettings_active(void);
int xsettings_handle(XEvent *e);
void xsettings_shutdown(void);
int xsettings_wanted(void);      /* (something to serve: framing GTK apps, or the look) */
void xsettings_update(void);     /* the settings changed: served again */
void xft_resources_apply(void);   /* [appearance]'s Xft settings in the resource database too, when they're set */
int xsettings_decorating(void);  /* GTK apps told to leave their title bar buttons to Deskpad */

/* tray.c */
void tray_init(void);
int tray_handle(XEvent *e);
int tray_width(void);                /* the icons' share of the notification area */
int tray_tail_width(void);           /* the Action Center's icon, after the clock */
void tray_place(int x, int y, int tx);   /* bar-relative: the icons, the Action Center's */
void tray_hide(void);
void tray_shutdown(void);
void tray_icons_changed(void);       /* (the icon theme: the icons' programs told) */
void tray_reload(void);              /* (the hidden icons' list changed) */
int tray_tick(void);                 /* the hidden icons' panel: closes once the pointer's left it a while */

/* place.c: the monitors; the snap outline; each program's last place */
void monitors_changed(void);         /* (told so: looked at again once it's settled) */
int monitors_update(void);           /* (at start, and when the screens change; 1: they did) */
const MonRect *taskbar_mon(void);    /* the monitor the taskbar is on, and its number */
int taskbar_mon_index(void);
int monitor_count(void);
int monitor_at(int x, int y);        /* (the one it's on, else the nearest) */
int monitor_of(const Client *c);
void monitor_rect(int m, int *x, int *y, int *w, int *h);
void monitor_area(int m, int *x, int *y, int *w, int *h);   /* (less the taskbar on it) */
void area_around(int x, int y, int w, int h, int *ax, int *ay, int *aw, int *ah);   /* (a window's place's) */
void snap_rect(int side, int m, int *x, int *y, int *w, int *h);   /* (SNAP_LEFT..BR's part of monitor m's area; else all of it) */
void snap_outline(int x, int y, int w, int h);   /* (w 0: hidden) */
void place_key_init(Client *c);      /* (when it's managed: read while the window's there) */
void place_save(const Client *c);
int place_restore(Client *c, int user_placed, int *maximize);

/* winmenu.c: the window menu (Restore, Move, Size... Close), as Windows 2000's */
void winmenu_open(Client *c, int x, int y, int from_taskbar);
void winmenu_icon(Client *c, Time t);   /* (the window's icon clicked: its menu under it) */
int winmenu_double_click(XButtonEvent *e);   /* (the icon double-clicked while its menu's open: closed; 1) */
void client_end_process(Client *c);  /* its program ended (TERM, then KILL); a window of another machine: let go */

/* run.c */
void run_open(void);
int run_handle(XEvent *e);           /* 1 when the event was the Run dialog's */
int run_fd(void);                    /* Browse... pipe fd (-1: none) */
void run_read(void);                 /* read result from Browse... pipe */

#endif
