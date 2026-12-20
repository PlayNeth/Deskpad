/* The X server (ported from XControl's): which one runs (X.Org or XLibre), the modules it loaded and the
 * options it used (from its log), the options a driver takes (from its manual), the GPUs and their kernel
 * drivers, the X drivers installed, and Deskpad's own settings for it: the X driver for each GPU
 * (/etc/X11/xorg.conf.d/00-deskpad-driver.conf: a Device section, which X uses before guessing; one for each card
 * when two have the same kernel driver, told apart by their BusIDs) and options
 * (30-deskpad.conf: an OutputClass section per kernel driver, and ServerFlags), written by
 * deskpad-xorg-helper through pkexec. They take effect the next time X starts.
 *
 * DESKPAD_XLOG, DESKPAD_MANDIRS, DESKPAD_XMODULES, DESKPAD_SYSROOT, DESKPAD_XORG_DIR: other places (testing). */
#ifndef DESKPAD_XSERVER_H
#define DESKPAD_XSERVER_H

#include <stddef.h>

enum { XM_VIDEO, XM_INPUT, XM_EXTENSION, XM_OTHER };

typedef struct {
	char name[48], path[256], version[32], abi[64], abi_version[16];
	int kind, unloaded;
	char screens[8][8];
	int nscreens;
	char cards[4][24];    /* (video drivers: the /dev/dri/cardN they're on) */
	int ncards;
} XModule;

typedef struct { char scope[48], name[64], value[128]; int config; } XUsed;   /* config: from a file, else a default */

#define XLOG_MODULES 128
#define XLOG_USED 256
typedef struct {
	char server[16], version[32], path[512], device[64];
	XModule mods[XLOG_MODULES];
	int nmods;
	XUsed used[XLOG_USED];
	int nused;
	char unused[32][2][64];   /* (scope, option) X said it didn't use */
	int nunused;
} XLog;

typedef struct { char name[64], type[32]; char *desc; } XOption;

/* the running server's log (for $DISPLAY); 0 when found and read, -2 when found but not readable (log->path
   names it), -1 when there's none */
int xlog_read(XLog *log);
void xlog_parse(const char *text, XLog *log);
int xlog_video_in_use(const XLog *log, const XModule **out, int max);
const XUsed *xlog_used(const XLog *log, const char *scope, const char *name);

/* a manual's Options (man 4 DRIVER; man 5 xorg.conf's SERVERFLAGS: section "SERVERFLAGS"); free with
   xoptions_free */
int xoptions_read(const char *man, int section, const char *heading, XOption **out);
void xoptions_free(XOption *o, int n);

/* the GPUs X could drive (no firmware framebuffers): their card, kernel driver and BusID (only when there's more
   than one: with one, a Device section needs none) */
typedef struct { char card[24], kdriver[32], busid[24]; } XGpu;
int xgpus(XGpu *out, int max);

/* the X video drivers installed that the running server can load (built for its video ABI) */
int xdrivers_installed(const XLog *log, char out[][32], int max);
/* which of those suit a kernel driver (modesetting suits all), modesetting first */
int xdriver_choices(const char *kdriver, char installed[][32], int ninst, char out[][32], int max);
/* what X picks by itself for a kernel driver: a vendor driver when one's installed, else modesetting */
const char *xdriver_auto(const char *kdriver, char installed[][32], int ninst);

/* Deskpad's settings: options per kernel driver, server-wide ones, the X driver picked per kernel driver (or, for
   cards that share one, per card: "amdgpu@PCI:3:0:0"); options keyed by a card go in its own Device section, which
   needs a pick for it */
#define XS_OPTS 48
typedef struct { char key[48], name[48], value[128]; } XSetting;   /* key: a kernel driver, or "" (server-wide) */
typedef struct {
	XSetting opts[XS_OPTS];
	int nopts;
	char picks[8][2][32];   /* (kernel driver, X driver) */
	int npicks;
	char xdriver[32];       /* the X driver the options were chosen for */
	int xcontrol;           /* XControl's files are there (Deskpad came from it): read when Deskpad's aren't, and
	                           taken over (removed) at the next save */
} XSettings;
void xsettings_read(XSettings *s);
const char *xsettings_get(const XSettings *s, const char *key, const char *name);
void xsettings_set(XSettings *s, const char *key, const char *name, const char *value);   /* "" removes it */
/* the X driver picked for GPU g (of the ng found), "" for none; setting it ("" removes it) keeps the other cards
   with the same kernel driver as they were */
const char *xsettings_pick_gpu(const XSettings *s, const XGpu *gpus, int ng, int g);
void xsettings_set_pick_gpu(XSettings *s, const XGpu *gpus, int ng, int g, const char *xdriver);
/* Device sections in other files: X takes a second one for another GPU, so Deskpad doesn't add its own then */
int xconfig_device_elsewhere(char *file, size_t fn, char *ident, size_t in, char *driver, size_t dn);
/* the helper's arguments (NULL-terminated, static storage); NULL when something isn't allowed */
char **xsettings_helper_args(const XSettings *s, const XLog *log, const char *helper);
int xname_ok(const char *s);
int xvalue_ok(const char *s);
const char *xconf_dir(void);

/* xoptdesc.c: an option's description in the user's language (man: the driver, or "xorg.conf" for ServerFlags),
   else the manual's own text; its type's name ("boolean"...) the same way */
const char *xoption_desc(const char *man, const char *name, const char *manual);
const char *xoption_type(const char *type);

#endif
