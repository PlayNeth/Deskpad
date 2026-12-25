/* Text typed into other programs: see emoji.h. A key's what a program understands, whatever it's made with, and most emoji are on
 * no key: so some of the keycodes no key of this keyboard has are given the characters for a moment, and pressed. */
#include "emoji.h"

#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <stdint.h>
#include <string.h>

#define MOST 16   /* (characters in one emoji: a flag made of tags has 7, a family 7) */

static KeyCode lent[MOST];
static int nlent;

int send_ready(Display *d)
{
	int ev, err, major, minor;
	return XTestQueryExtension(d, &ev, &err, &major, &minor);
}

int send_idle(Display *d)
{
	char down[32];
	XQueryKeymap(d, down);
	for (int i = 0; i < 32; i++)
		if (down[i])
			return 0;
	return 1;
}

static int decode(const char *s, uint32_t *out)   /* (well-formed: it's from our own table) */
{
	int n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p && n < MOST;) {
		int more = *p < 0x80 ? 0 : *p < 0xe0 ? 1 : *p < 0xf0 ? 2 : 3;
		uint32_t c = more ? *p & (0x3f >> more) : *p;
		for (p++; more-- && *p; p++)
			c = c << 6 | (*p & 0x3f);
		out[n++] = c;
	}
	return n;
}

int send_text(Display *d, const char *utf8)
{
	uint32_t c[MOST];
	int n = decode(utf8, c), lo, hi, per;
	KeyCode key[MOST];
	send_done(d);
	XDisplayKeycodes(d, &lo, &hi);
	KeySym *map = XGetKeyboardMapping(d, (KeyCode)lo, hi - lo + 1, &per);
	if (!map)
		return -1;
	int at = hi;   /* (from the end, where keyboards have the fewest) */
	for (int i = 0; i < n; i++) {
		key[i] = 0;
		for (int k = 0; k < i; k++)
			if (c[k] == c[i])
				key[i] = key[k];
		if (key[i])
			continue;
		for (; at >= lo && !key[i]; at--) {
			int used = 0;
			for (int k = 0; k < per; k++)
				used |= map[(at - lo) * per + k] != NoSymbol;
			if (!used)
				key[i] = lent[nlent++] = (KeyCode)at;
		}
		if (!key[i]) {   /* (none left: not a part of it, then) */
			XFree(map);
			send_done(d);
			return -1;
		}
		KeySym ks = c[i] < 0x100 ? c[i] : 0x1000000 | c[i];
		XChangeKeyboardMapping(d, key[i], 2, (KeySym[]){ks, ks}, 1);   /* (Caps Lock on or not) */
	}
	XFree(map);
	XSync(d, False);
	for (int i = 0; i < n; i++) {
		XTestFakeKeyEvent(d, key[i], True, CurrentTime);
		XTestFakeKeyEvent(d, key[i], False, CurrentTime);
	}
	XSync(d, False);
	return 0;
}

void send_done(Display *d)
{
	for (int i = 0; i < nlent; i++)
		XChangeKeyboardMapping(d, lent[i], 1, (KeySym[]){NoSymbol}, 1);
	if (nlent)
		XSync(d, False);
	nlent = 0;
}
