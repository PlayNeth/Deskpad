/* Mice, touchpads and keyboards (XInput 2): the devices, libinput's own settings on them, and the saved
 * settings put back on them. Settings live in deskpad.conf: [mouse], [touchpad] and [keyboard]; only the
 * ones there are applied, so a setup made elsewhere (xorg.conf.d, a startup script) holds otherwise. But for a mouse's
 * acceleration: adaptive, as libinput has it, it's made flat unless [mouse] acceleration says otherwise.
 *   [mouse]     left_handed, speed (-1..1), acceleration (adaptive|flat), natural_scroll, middle_emulation,
 *               double_click (ms), middle_paste
 *   [touchpad]  speed, acceleration, natural_scroll, tapping, tap_drag, tap_drag_lock, disable_while_typing,
 *               scroll_method (twofinger|edge|button|none), click_method (buttonareas|clickfinger|none)
 *   [keyboard]  repeat_delay (ms), repeat_rate (per second), layouts ("us,br"), variants (",abnt2"),
 *               options ("grp:alt_shift_toggle,caps:escape"), cursor_blink (ms; 0: steady)
 * Deskpad itself applies them: when it starts, on a reload (the Control Panel's Apply), and when a device
 * is plugged in (X gives a new device its driver's defaults). */
#ifndef DESKPAD_INPUT_H
#define DESKPAD_INPUT_H

#include <X11/Xlib.h>

#define INPUT_MAX 32

typedef struct {
	int id;
	char name[128];
	int keyboard;     /* else a pointer */
	int touchpad;     /* (libinput's tapping setting: only touchpads have it) */
	int libinput;     /* the libinput driver's settings are there */
} InputDev;

/* the real devices: mice, touchpads, keyboards (no masters, no XTEST); -1 without XInput 2 */
int input_devices(Display *d, InputDev *out, int max);

/* one of libinput's settings ("libinput Accel Speed"): its values as numbers (booleans and one-hot lists:
   0/1; floats as they are); how many, -1 when the device hasn't got it */
int input_prop_get(Display *d, int dev, const char *prop, double *vals, int max);
int input_prop_set(Display *d, int dev, const char *prop, const double *vals, int n);

/* the saved settings put on every device, and a PlayStation controller's touchpad turned off or on (as Game
   Controllers has it); the keyboard layouts (setxkbmap) when they changed since the last time, or always with
   force_layouts (a keyboard plugged in starts with X's own) */
void input_apply(Display *d, int force_layouts);

/* XInput 2's opcode, and device hotplug selected on the root (0 without it); input_added(): whether an event
   is a device plugged in */
int input_watch(Display *d);
int input_added(Display *d, XEvent *e);
/* every key press told (wherever it goes); input_typed(): an event's key code when it's one, else 0 */
void input_watch_keys(Display *d);
int input_typed(Display *d, XEvent *e);

/* the double-click time ([mouse] double_click) and a whole caret blink ([keyboard] cursor_blink; 0: steady),
   in ms (read again after input_reload) */
int input_double_click(void);
int input_cursor_blink(void);
void input_reload(void);

/* the choices' names, in the order libinput's one-hot lists have them */
extern const char *const input_profiles[3], *const input_scrolls[3], *const input_clicks[2];

/* does a middle-click paste what's selected ([mouse] middle_paste; off unless it says otherwise)? */
int input_middle_paste(void);

/* what's typed: a window's context with an input method (which draws what's being put together by itself), and where its
 * list goes: under the caret, whose foot is at x, y in the window (the screen's pixels) */
XIC im_context(XIM im, Window win);
void im_spot(XIC ic, int x, int y);

#endif
