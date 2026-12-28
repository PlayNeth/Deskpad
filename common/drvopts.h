/* The OpenGL driver's own options (Mesa's "driconf", which adriconf shows too): what the driver of the card in use says it
 * has, their types, their defaults and what they may be. Mesa takes any of them from the environment, by its name.
 * EGL is what's asked, and only in a process of its own, which may crash or hang as it likes: deskpad-run --driver-options
 * (daemons/games/driverask.c). Its answer is read here, as text that may be anything. */
#ifndef DESKPAD_DRVOPTS_H
#define DESKPAD_DRVOPTS_H
#include <stddef.h>

enum { DRV_OK, DRV_NO_EGL, DRV_NO_DISPLAY, DRV_NOT_MESA, DRV_NO_ANSWER, DRV_BAD };
enum { DRV_BOOL, DRV_INT, DRV_UINT, DRV_FLOAT, DRV_ENUM, DRV_STRING };

#define DRV_NAME 64          /* (a name's room: none of Mesa's is as long) */
#define DRV_SECTIONS 32

typedef struct {
	char name[DRV_NAME];
	int type, section, seq;
	char *text, *def;        /* (its description, in English; its default) */
	int ranged;              /* (only from lo to hi: as written, and as numbers) */
	char *lo_text, *hi_text;
	long double lo, hi;
	struct { char *value, *text; } *choices;   /* (DRV_ENUM) */
	int nchoices;
} DrvOption;

typedef struct {
	int status;              /* (DRV_OK, or why there are none) */
	char driver[64];         /* ("radeonsi"; DRV_NOT_MESA: whose EGL it is, if it says) */
	char *sections[DRV_SECTIONS];
	int nsections;
	DrvOption *opts;         /* (a section's together, in the driver's order; without those set elsewhere) */
	int n;
} DrvOptions;

#define DRV_ANSWER (1u << 20)   /* (the longest answer that's read: the longest there is has some 20,000 bytes) */
/* the helper's answer; whatever it is, o is as it should be, and drv_free is to be called */
int drv_parse(DrvOptions *o, const char *text);
void drv_free(DrvOptions *o);
const DrvOption *drv_find(const DrvOptions *o, const char *name);
int drv_name_ok(const char *name);                        /* (letters, digits and _) */
/* one that has its place in Frame Rate already, or that nobody should be offered */
int drv_left_out(const char *name);
int drv_value_ok(const DrvOption *o, const char *value);  /* (as Mesa would take it) */

void drv_helper(char *out, size_t n);                     /* deskpad-run: the one beside this program, else $PATH's */
int drv_ask(DrvOptions *o, int ms);                       /* asked here and now, waiting no longer than that */
#endif
