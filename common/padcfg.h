/* The controller service's settings (ported from XControl): ~/.config/deskpad/controllers.conf, shared by
 * deskpad-pads (which does what they say) and Control Panel > Game Controllers (which edits them).
 *
 *   [service]            enabled, emulate (xbox360/off), hide_real, touchpad_mouse, bt_poll_ms
 *   [layout]             every game's: the buttons, the gyro, the triggers, the touchpad
 *   [layout NAME]        a game's own, used while one of `match` (window classes or program names, * and ?
 *                        work) is in front; it starts as a copy of every game's
 *
 * Also what both need about the program in front: the names a layout can match. */
#ifndef DESKPAD_PADCFG_H
#define DESKPAD_PADCFG_H

#include <X11/Xlib.h>
#include <stddef.h>

/* the controller's buttons, and the touchpad's gesture "buttons" (in this order everywhere) */
enum {
	PS_CROSS, PS_CIRCLE, PS_SQUARE, PS_TRIANGLE, PS_L1, PS_R1, PS_L2, PS_R2, PS_L3, PS_R3, PS_SHARE, PS_OPTIONS,
	PS_PS, PS_TOUCHPAD, PS_DPAD_UP, PS_DPAD_DOWN, PS_DPAD_LEFT, PS_DPAD_RIGHT,
	PS_PADDLE_LEFT, PS_PADDLE_RIGHT, PS_FN_LEFT, PS_FN_RIGHT,   /* (the DualSense Edge's) */
	PS_TOUCH_LEFT, PS_TOUCH_RIGHT, PS_TOUCH_TL, PS_TOUCH_TR, PS_TOUCH_BL, PS_TOUCH_BR,
	PS_SWIPE_UP, PS_SWIPE_DOWN, PS_SWIPE_LEFT, PS_SWIPE_RIGHT,
	PS_NSOURCES,
	PS_NBUTTONS = PS_TOUCH_LEFT,   /* (the real ones: what can switch the gyro on) */
	PS_TOUCH = PS_NSOURCES,        /* (the gyro's switch: touching the touchpad) */
};
/* what an Xbox 360 controller has */
enum {
	XB_A, XB_B, XB_X, XB_Y, XB_LB, XB_RB, XB_LT, XB_RT, XB_LS, XB_RS, XB_BACK, XB_START, XB_GUIDE,
	XB_DPAD_UP, XB_DPAD_DOWN, XB_DPAD_LEFT, XB_DPAD_RIGHT, XB_NONE, XB_NTARGETS
};
extern const char *const padcfg_sources[PS_NSOURCES];
extern const char *const padcfg_targets[XB_NTARGETS];

enum { GYRO_OFF, GYRO_MOUSE, GYRO_STICK };
enum { GYRO_ALWAYS, GYRO_HOLD, GYRO_TOGGLE, GYRO_HOLD_OFF };
enum { SPACE_PLAYER, SPACE_YAW, SPACE_ROLL };
enum { TRIG_OFF, TRIG_RESISTANCE, TRIG_WEAPON, TRIG_VIBRATION };
enum { CLICK_WHOLE, CLICK_HALVES, CLICK_CORNERS };
enum { TSTICK_OFF, TSTICK_LEFT, TSTICK_RIGHT };

typedef struct {
	int output, mode, button, space;   /* button: a source (< PS_NBUTTONS), or PS_TOUCH */
	double sens;                       /* mouse: counts per degree, 0.5..60 */
	int stick_speed, stick_dz;         /* stick: full at this many deg/s (30..720), past the game's dead zone (%) */
	int invert_x, invert_y, auto_cal;
} PadGyro;

typedef struct { int mode, start, end, strength, frequency; } PadTrigger;   /* (0..9, 1..9, 1..8, 1..255) */
typedef struct { int click, swipes, stick; } PadTouch;

#define PADCFG_LAYOUTS 32
typedef struct {
	char name[64];
	char match[256];                   /* comma-separated */
	unsigned char map[PS_NSOURCES];    /* a target for each */
	PadGyro gyro;
	PadTrigger trig[2];                /* L2, R2 (the DualSense's adaptive triggers) */
	PadTouch touch;
} PadLayout;

typedef struct {
	int enabled, emulate, hide_real, touchpad_mouse;
	int bt_poll_ms;                    /* a DualShock 4 over Bluetooth: 1..16, 0 the driver's own */
	PadLayout def;
	PadLayout layouts[PADCFG_LAYOUTS];
	int nlayouts;
} PadConfig;

void padcfg_layout_defaults(PadLayout *l);
void padcfg_load(PadConfig *c);
int padcfg_save(const PadConfig *c);   /* 0 when it worked */
/* the layout for the program in front (its names): an index, or -1 for every game's */
int padcfg_choose(const PadConfig *c, char names[][128], int n);
const PadLayout *padcfg_layout(const PadConfig *c, int i);
/* whether one of the names fits one of the comma-separated patterns (case ignored; * and ? work) */
int padcfg_matches(const char *patterns, char names[][128], int n);

/* a window's names: its WM_CLASS (instance, class), and its program's (_NET_WM_PID: the process name, the
   executable's, the first argument's, Windows paths too: "eldenring.exe") */
int padcfg_window_names(Display *dpy, Window w, char out[][128], int max);
/* up to three of them as "Applies to" would take them ("a, b, c"), leaving out the programs that run others
   (wine-preloader, python...): how many */
int padcfg_names_text(char names[][128], int n, char *out, size_t size);

/* where deskpad-pads says what it's doing ($XDG_RUNTIME_DIR/deskpad-pads.state: pid, layout, recent, and a
   [pad N] section for each controller) */
void padcfg_state_path(char *out, size_t n);

/* XControl's controller service, which does what deskpad-pads does: only one of them can have the controllers.
   Its state file ($XDG_RUNTIME_DIR/xcontrol-pads.json, there while it runs: {"pid": N, ...}); its pid while it
   runs, else 0 (a file left by a crash names a pid that's gone, or someone else's) */
void padcfg_xcontrol_path(char *out, size_t n);
int padcfg_xcontrol_pid(void);
/* whether XControl is set to look after the controllers: its controller service turned on (profiles.json's
   "controllers": {"enabled": true}) and its background service started at login (its autostart entry) */
int padcfg_xcontrol_wanted(void);

#endif
