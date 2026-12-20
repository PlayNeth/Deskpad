/* EDID overrides (ported from XControl's): a replacement EDID for a display that lists exactly the modes
 * chosen, so the kernel tells X, games and everything else only those. The display's identity, size and color
 * data are kept from its own EDID. Loaded into the kernel until reboot (debugfs), or installed for every boot
 * (/usr/lib/firmware/edid and the drm.edid_firmware kernel parameter), by deskpad-edid-helper. */
#ifndef DESKPAD_EDID_H
#define DESKPAD_EDID_H

#include <X11/Xlib.h>
#include <stddef.h>

#define EDID_MAX 32768

typedef struct {
	char name[48];
	double clock_khz;
	int w, hss, hse, ht, h, vss, vse, vt, hpos, vpos;   /* (hpos, vpos: +HSync, +VSync) */
	int current, preferred;
} EMode;

double emode_refresh(const EMode *m);

/* the display on an X output: its EDID (RandR's), the kernel connector that has the same one (card number,
   "DP-1"), and its modes (biggest first, each timing once); 0 when there's no EDID */
int edid_of_output(Display *dpy, const char *output, unsigned char *edid, int max);
int edid_connector(const unsigned char *edid, int len, int *card, char *conn, size_t n);
int edid_output_modes(Display *dpy, const char *output, EMode *out, int max);
/* where each mode comes from: the EDID lists it (or it's the display's preferred one), you made it (a name of
   your own: cvt's, xrandr --newmode's, a Modeline's), the driver made it from another one by scaling the picture
   (the same timing, another size), or the kernel added it (a standard mode in the display's range) */
enum { EM_DISPLAY, EM_YOURS, EM_KERNEL, EM_DRIVER };
void edid_mode_origins(const unsigned char *edid, int len, const EMode *m, int n, int *origin);
/* the connector's EDID as the kernel has it now; its length (0: none) */
int edid_current(int card, const char *conn, unsigned char *out, int max);

/* the replacement EDID for `modes` (pref: the native one), from the display's own (NULL: a made-up one); its
   length, or -1 with the reason in err */
int edid_build(const unsigned char *orig, int olen, const EMode *modes, int n, int pref, unsigned char *out, int max,
               char *err, size_t errn);

/* is the kernel using the installed override for the connector, and if not, why */
enum {
	EDID_ACTIVE, EDID_TEST_ONLY, EDID_NOT_INSTALLED, EDID_NO_PARAMETER, EDID_WRONG_PARAMETER, EDID_NOT_IN_INITRAMFS,
	EDID_STALE_INITRAMFS, EDID_NOT_LOADED
};
/* file: the installed file's path; param: the drm.edid_firmware entry that applies now; expected: the one wanted */
int edid_status(const char *conn, const unsigned char *current, int clen, char *file, size_t fn, char *param, size_t pn,
                char *expected, size_t en);

#endif
