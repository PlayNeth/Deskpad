/* deskpad-control: the Control Panel. */
#ifndef DESKPAD_CPL_H
#define DESKPAD_CPL_H

#include "ui.h"
#include "config.h"
#include "i18n.h"
#include "bus.h"
#include "slides.h"

/* applets: each opens its Properties sheet */
void tray_customize_open(void);   /* (Taskbar and Start Menu's Customize Notifications) */
void taskbar_applet_open(void);
void display_applet_open(void);
void display_modes_changed(void);   /* (a display's modes are others now: the Settings tab lists them again) */
void advdisplay_open(void);   /* advdisplay.c: Display > Settings > Advanced... */
void edid_override_open(UiWindow *owner, const char *output);   /* edidoverride.c: Advanced > Monitor > Mode List */
/* desktop_pages.c: Display > Background and Screen Saver (on those tabs), saved by the sheet's Apply */
void background_page_add(UiSheet *sheet, int tab);
void background_apply(void);
/* the monitor Background, Screen Saver and Settings draw: its case and stand; the screen's rectangle comes back */
void monitor_case(Widget *wd, Surface *s, int *sx, int *sy, int *sw, int *sh);
void background_label(const char *path, char *out, size_t n);   /* (what a picture's called in its lists) */
/* slideshow.c: the desktop's slide show set up, in a window over `owner`; s is changed, and done called, with OK */
void slideshow_open(UiWindow *owner, Slides *s, void (*done)(void));
void slideshow_close(void);
void screensaver_page_add(UiSheet *sheet, int tab);
int screensaver_page_more(int pw);   /* (the height its wrapped lines add) */
void screensaver_apply(void);
void effects_page_add(UiSheet *sheet, int tab);   /* Display > Effects: menus' transitions and shadows */
void effects_apply(void);
void desktop_pages_forget(void);
void power_applet_open(void);
void printers_applet_open(void);
void tasks_applet_open(void);
void sounds_applet_open(void);   /* sounds.c: devices, and PipeWire's and WirePlumber's own settings */
/* eventsounds.c: Sounds and Multimedia > Sounds (on that tab), saved by the sheet's Apply */
void event_sounds_page_add(UiSheet *sheet, int tab);
void event_sounds_apply(void);
void event_sounds_forget(void);
void mouse_applet_open(void);
void access_applet_open(void);
void access_ask(const char *which);   /* "slow" or "sticky": whether it's to be turned on */
void keyboard_applet_open(void);
void keyboard_hotkeys_open(void);   /* (its Hot Keys page) */
/* hotkeys_page.c: Keyboard > Hot Keys (on that tab), saved by the sheet's Apply (1: saved) */
void hotkeys_page_add(UiSheet *sheet, int tab);
int hotkeys_page_apply(void);
void hotkeys_page_forget(void);
void datetime_applet_open(void);
void regional_applet_open(void);
void regional_spelling_open(void);
void spelling_page(UiSheet *s, int page);   /* spelling.c: Regional Options' second page */
void spelling_page_apply(void);
void spelling_page_gone(void);
void users_applet_open(void);
/* userpics.c: account pictures (AccountsService, and ~/.face for your own) */
int userpic_get(const char *user, const char *home, int me, char *out, size_t n);   /* 1: it has one */
const char *userpic_icon(const char *path);   /* a picture as a list icon's name (NULL: unreadable) */
int userpic_stock(char (*out)[512], int max);   /* the pictures that come with the system */
/* done(NULL or the error, arg) once AccountsService has it; -1 when it can't be done at all */
int userpic_set(const char *user, const char *home, int me, const char *path,
                void (*done)(const char *error, void *arg), void *arg);
void system_applet_open(void);
/* system.c: a page of names and what each is, in parts (no name: a part begins, with that heading) */
#define MAX_FACTS 24
typedef struct { struct { char name[80], value[300]; } v[MAX_FACTS]; int n; } Facts;
void facts_add(Facts *f, const char *name, const char *value);   /* (nothing, when it has no value) */
int facts_names_w(const Facts *f);   /* (how wide the names' column is) */
void facts_draw(const Facts *f, Surface *s, int x, int y, int w, int names_w);
size_t facts_text(const Facts *f, char *out, size_t n);   /* a line each, to be copied */
void netid_page_add(UiSheet *sheet, int tab);   /* netid.c: System > Network Identification */
void netid_page_gone(void);
void admin_applet_open(void);   /* admin.c: Administrative Tools */
void graphics_applet_open(void);
void controllers_applet_open(void);
/* padservice.c: Game Controllers' pages for the controller service (tabs first..first + 3), and its Apply */
void padservice_pages(UiSheet *sheet, int first);
void padservice_apply(void);
void padservice_forget(void);
/* main.c: the mouse's side buttons in the main window (back, forward); 0 for any other event */
int cpl_side_buttons(XEvent *e);
void shutdown_dialog_open(void);   /* `deskpad-control shutdown`: the Shut Down dialog */
void logoff_dialog_open(void);     /* `deskpad-control logoff`: are you sure? */

#include "browse.h"   /* (Browse...: common/browse.c) */

/* sys.c: commands and files; logind and power profiles (D-Bus) */
void cpl_draw_status(Widget *wd, Surface *s);
/* the window a program made (WM_STATE: what Deskpad frames), at or under w (a window clicked on the root); depth: 0 */
Window cpl_client_window(Display *d, Window w, int depth);
void sys_shell(const char *cmd);                             /* a shell line, on its own (as sys_spawn) */
void sys_capture(const char *cmd, char *out, size_t n);      /* what a command says (the C locale; 3 s at most) */
void sys_capture_argv(char *const argv[], char *out, size_t n);   /* the same without a shell, and no limit: argv says one */
/* text into a file, atomically, its folders made (NULL: the file removed); 1 when it changed, 0 when it was
   the same, -1 when it couldn't be written */
int sys_write_file(const char *path, const char *text);
/* a command in the background (pkexec and its password dialog: the windows stay alive); done(its exit code,
   what it printed (the end of it), arg) when it ends; -1 when it couldn't be started (done isn't called) */
int sys_run_bg(char *const argv[], void (*done)(int code, const char *out, void *arg), void *arg);
/* the same, done given all it printed on its standard output (up to max bytes; its errors aren't kept) */
int sys_run_bg_all(char *const argv[], size_t max, void (*done)(int code, const char *out, void *arg), void *arg);
/* the same, with input on its standard input (a password: never on the command line) */
int sys_run_bg_input(char *const argv[], const char *input, void (*done)(int code, const char *out, void *arg), void *arg);
int logind_present(void);                   /* a login manager (systemd-logind, elogind) on the bus */
int power_can(const char *what);            /* "PowerOff", "Reboot", "Suspend", "Hibernate": with logind or without */
int logind_get(const char *prop, char *out, size_t n);       /* a string property (HandlePowerKey...) */
void logind_watch(void (*cb)(void));   /* cb when logind's settings may have changed (NULL: stop) */
int ppd_get(char *active, size_t an, char names[][32], int max);   /* the profiles; -1: no service */
int ppd_set(const char *name);
sd_bus_slot *ppd_watch(void (*cb)(void *), void *arg);   /* cb when the profile changed (after ppd_get) */
int deskpad_running(void);
void session_do(const char *what);   /* logoff, poweroff, reboot, suspend, hibernate */

/* deskpad.conf, shared by the applets that change Deskpad's own settings */
Config *cpl_deskpad_config(char *path, size_t n);
void cpl_tell_notify(void);   /* deskpad-notify: its settings changed (the battery's icon, the low disk space warning) */

/* themes.c: the themes installed, by name; a combo of them ("(as set in GTK's settings)" first, the current
   one chosen: added when it isn't installed, so applying something else doesn't lose it) */
#define MAX_THEMES 96
typedef struct { char name[64]; } Theme;
enum { THEME_GTK, THEME_ICONS, THEME_CURSORS };
int themes_scan(int kind, Theme *list, int max);
int themes_drop(Theme *list, int *n, const char *name);   /* out of the list; was it there? */
void themes_fill(Widget *combo, Theme *list, int *n, const char *current);
int themes_find(int kind, const char *name, char *out, size_t n);   /* (its folder: the first that has it) */
enum { THEME_GTK2 = 1, THEME_GTK3 = 2, THEME_GTK4 = 4 };
int themes_gtk_kits(const char *name);   /* (the GTKs it has a version for) */
/* libadwaita programs in deskpad-gtk's colours: an @import of its gtk-4.0/libadwaita.css in the user's
   ~/.config/gtk-4.0/gtk.css (between two marked lines, the rest of the file left as it is). Whether it's there;
   whether deskpad-gtk has the file (else it can't be); putting it in or taking it out (0 when it worked) */
#define ADW_BEGIN "/* deskpad: libadwaita programs in deskpad-gtk's colours (Display Properties > Appearance) */"
#define ADW_END "/* deskpad: end */"
int adwaita_colours_on(void);
int adwaita_colours_available(void);
int adwaita_colours_set(int on);

/* looks.c: Display > Appearance > Fonts and Effects ([appearance] in deskpad.conf; the toolkits' own files) */
/* GTK 3's and 4's settings.ini, ~/.gtkrc-2.0, GNOME's settings and qt5ct's/qt6ct's, from deskpad.conf */
void looks_write_files(void);
void looks_dialog(UiWindow *owner, void (*done)(void));
void winfonts_dialog(UiWindow *owner);   /* (Appearance > Advanced: Deskpad's own windows' fonts) */
/* appcheck.c: a window clicked; why its program doesn't follow the look (changed(): a fix was made) */
void appcheck_run(UiWindow *owner, void (*changed)(void));
/* the user's gtk-N.0/gtk.css with more in it than comments and Deskpad's own block (its path into out); out of
   the way, renamed (how many files) */
int looks_user_css(int gtk4, char *out, size_t n);
int looks_user_css_off(void);

#endif
