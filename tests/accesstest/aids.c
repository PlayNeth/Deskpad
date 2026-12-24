/* aids: which of the keyboard's aids are on in the X server, "sticky", "slow", "none" */
#include <X11/XKBlib.h>
#include <stdio.h>

int main(void)
{
	Display *d = XOpenDisplay(NULL);
	XkbDescPtr k = d ? XkbAllocKeyboard() : NULL;
	if (!k || XkbGetControls(d, XkbAllControlsMask, k) != Success)
		return 1;
	unsigned on = k->ctrls->enabled_ctrls;
	puts(on & XkbSlowKeysMask ? "slow" : on & XkbStickyKeysMask ? "sticky" : "none");
	return 0;
}
