/* Mice with settings of their own (DPI, polling rate, what the buttons do, lights), through libratbag's service, ratbagd:
 * whatever a mouse says it can do, for every mouse libratbag knows (as Piper does; ported from XControl).
 * Everything's asked for and sent without waiting: ratbagd answers nothing while it writes to a mouse, seconds
 * sometimes. Needs common/bus.c. */
#ifndef DESKPAD_RATBAG_H
#define DESKPAD_RATBAG_H

#define RB_DEVICES 8
#define RB_PROFILES 8
#define RB_STAGES 8
#define RB_BUTTONS 32
#define RB_LEDS 8
#define RB_KEYS 32
#define RB_PATH 128

enum { RB_NONE, RB_BUTTON, RB_SPECIAL, RB_KEY, RB_MACRO, RB_UNKNOWN = 1000 };   /* (what a button does) */
#define RB_SPECIAL_BASE 0x40000000u
enum { RB_PRESS = 1, RB_RELEASE };                  /* (a macro's steps; others: waits) */
enum { RB_LED_OFF, RB_LED_ON, RB_LED_CYCLE, RB_LED_BREATHING };

typedef struct {
	unsigned kind, value;                       /* (value: the button, the special function from 0, the key) */
	unsigned step[RB_KEYS][2];                  /* (a macro's: what, and the key (the kernel's codes) or how long) */
	int nsteps;
} RbMap;

typedef struct {
	char path[RB_PATH];
	int can_off, off, active, first;            /* (first: the one in use when the mouse is turned on) */
	int split;                                  /* (across and down apart: both are set) */
	unsigned dpi, *choices;                     /* (going up; the list the RbMice's) */
	int nchoices;
} RbStage;

typedef struct {
	char path[RB_PATH];
	unsigned kinds;                             /* (a bit for each RB_NONE to RB_MACRO it can be given) */
	RbMap map;
} RbButton;

typedef struct {
	char path[RB_PATH];
	unsigned modes, mode;                       /* (modes: a bit each) */
	int depth;                                  /* (bits a channel: 8 or 1; 0: no colour) */
	unsigned char rgb[3];
	unsigned bright, ms;                        /* (0..255; how long its effect takes) */
} RbLed;

typedef struct {
	char path[RB_PATH], name[64];
	int active, off;
	RbStage stage[RB_STAGES];
	RbButton button[RB_BUTTONS];
	RbLed led[RB_LEDS];
	int nstages, nbuttons, nleds;
	unsigned rate, rates[16], debounces[24];
	int nrates, ndebounces, debounce, snapping; /* (-1: it can't) */
} RbProfile;

typedef struct {
	char path[RB_PATH], name[128], model[64], firmware[64];
	RbProfile profile[RB_PROFILES];
	int nprofiles;
} RbDevice;

typedef struct { RbDevice *dev; int n; } RbMice;

/* the mice there are: done(mice, NULL, arg) (freed by ratbag_free: maybe none), or done(NULL, why, arg), why "" when
   libratbag isn't installed */
void ratbag_find(void (*done)(RbMice *mice, const char *error, void *arg), void *arg);
void ratbag_free(RbMice *mice);
/* what's different in `now` from `was` sent, and written to the mouse: done(NULL or the first thing it refused) */
void ratbag_save(const RbDevice *was, const RbDevice *now, void (*done)(const char *error, void *arg), void *arg);
/* the value a stage can have nearest to that */
unsigned ratbag_nearest(const RbStage *s, unsigned dpi);

/* (the Control Panel's window for them, apps/cpl/mousedev.c: these are its to free) */
void mousedev_open(RbMice *found);

#endif
