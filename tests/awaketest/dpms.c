/* A monitor's power for an X server that has none (Xvfb): the DPMS calls kept in the file $AWAKE_DPMS, "on level". Preloaded. */
#include <X11/Xlib.h>
#include <X11/Xmd.h>
#include <stdio.h>
#include <stdlib.h>

static void get(int *on, int *level)
{
	FILE *f = fopen(getenv("AWAKE_DPMS"), "r");
	if (!f || fscanf(f, "%d %d", on, level) != 2)
		*on = *level = 0;
	if (f)
		fclose(f);
}

static void put(int on, int level)
{
	FILE *f = fopen(getenv("AWAKE_DPMS"), "w");
	if (f)
		fprintf(f, "%d %d\n", on, level), fclose(f);
}

Bool DPMSQueryExtension(Display *d, int *ev, int *err) { (void)d; *ev = *err = 0; return True; }
Bool DPMSCapable(Display *d) { (void)d; return True; }
Status DPMSSetTimeouts(Display *d, CARD16 a, CARD16 b, CARD16 c) { (void)d, (void)a, (void)b, (void)c; return 1; }
Status DPMSEnable(Display *d) { int on, l; (void)d; get(&on, &l); put(1, l); return 1; }
Status DPMSDisable(Display *d) { (void)d; put(0, 0); return 1; }
Status DPMSForceLevel(Display *d, CARD16 level) { int on, l; (void)d; get(&on, &l); put(on, level); return 1; }

Status DPMSInfo(Display *d, CARD16 *level, BOOL *state)
{
	int on, l;
	(void)d;
	get(&on, &l);
	*state = (BOOL)on, *level = (CARD16)l;
	return 1;
}
