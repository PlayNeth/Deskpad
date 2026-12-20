/* EDID overrides: see edid.h. The builder is XControl's (edid_override.py), less its standard timings: a mode
 * that isn't one of the established ones becomes a detailed timing (exact), two in the base block and the rest
 * in CTA-861 extension blocks. */
#define _GNU_SOURCE
#include "edid.h"
#include "config.h"
#include "i18n.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <dirent.h>
#include <glob.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *env_or(const char *name, const char *fallback)
{
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

double emode_refresh(const EMode *m)
{
	return m->ht && m->vt ? m->clock_khz * 1000.0 / ((double)m->ht * m->vt) : 0;
}

static double hfreq_khz(const EMode *m)
{
	return m->ht ? m->clock_khz / m->ht : 0;
}

/* ---------- the display: X's output, the kernel's connector ---------- */

static RROutput find_output(Display *dpy, XRRScreenResources *res, const char *name)
{
	for (int i = 0; res && i < res->noutput; i++) {
		XRROutputInfo *o = XRRGetOutputInfo(dpy, res, res->outputs[i]);
		int same = o && !strcmp(o->name, name);
		if (o)
			XRRFreeOutputInfo(o);
		if (same)
			return res->outputs[i];
	}
	return None;
}

int edid_of_output(Display *dpy, const char *output, unsigned char *edid, int max)
{
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, DefaultRootWindow(dpy));
	RROutput out = find_output(dpy, res, output);
	int len = 0;
	if (out) {
		Atom type;
		int fmt;
		unsigned long n = 0, after;
		unsigned char *data = NULL;
		if (XRRGetOutputProperty(dpy, out, XInternAtom(dpy, "EDID", False), 0, EDID_MAX / 4, False, False,
		                         AnyPropertyType, &type, &fmt, &n, &after, &data) == Success && fmt == 8 && n >= 128) {
			len = (int)n < max ? (int)n : max;
			memcpy(edid, data, (size_t)len);
		}
		if (data)
			XFree(data);
	}
	if (res)
		XRRFreeScreenResources(res);
	return len;
}

static int read_file(const char *path, unsigned char *out, int max)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	int n = (int)fread(out, 1, (size_t)max, f);
	fclose(f);
	return n;
}

int edid_current(int card, const char *conn, unsigned char *out, int max)
{
	char path[512];
	snprintf(path, sizeof path, "%s/class/drm/card%d-%s/edid", env_or("DESKPAD_SYSROOT", "/sys"), card, conn);
	return read_file(path, out, max);
}

int edid_connector(const unsigned char *edid, int len, int *card, char *conn, size_t n)
{
	char dir[400];
	snprintf(dir, sizeof dir, "%s/class/drm", env_or("DESKPAD_SYSROOT", "/sys"));
	DIR *d = opendir(dir);
	struct dirent *de;
	int found = 0;
	static unsigned char buf[EDID_MAX];
	while (d && !found && (de = readdir(d))) {
		int c, at = 0;
		if (sscanf(de->d_name, "card%d-%n", &c, &at) != 1 || !at)
			continue;
		char path[700];
		snprintf(path, sizeof path, "%s/%s/edid", dir, de->d_name);
		if (read_file(path, buf, sizeof buf) == len && !memcmp(buf, edid, (size_t)len)) {
			*card = c;
			snprintf(conn, n, "%s", de->d_name + at);
			found = 1;
		}
	}
	if (d)
		closedir(d);
	return found;
}

static int same_timing(const EMode *a, const EMode *b)
{
	return a->w == b->w && a->hss == b->hss && a->hse == b->hse && a->ht == b->ht && a->h == b->h && a->vss == b->vss &&
	       a->vse == b->vse && a->vt == b->vt && a->hpos == b->hpos && a->vpos == b->vpos;
}

static int by_size(const void *x, const void *y)
{
	const EMode *a = x, *b = y;
	long d = (long)b->w * b->h - (long)a->w * a->h;
	if (d)
		return d > 0 ? 1 : -1;
	double r = emode_refresh(b) - emode_refresh(a);
	return r > 0 ? 1 : r < 0 ? -1 : 0;
}

int edid_output_modes(Display *dpy, const char *output, EMode *out, int max)
{
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, DefaultRootWindow(dpy));
	RROutput o = find_output(dpy, res, output);
	XRROutputInfo *info = o ? XRRGetOutputInfo(dpy, res, o) : NULL;
	RRMode cur = None;
	if (info && info->crtc) {
		XRRCrtcInfo *c = XRRGetCrtcInfo(dpy, res, info->crtc);
		if (c) {
			cur = c->mode;
			XRRFreeCrtcInfo(c);
		}
	}
	int n = 0;
	for (int i = 0; info && i < info->nmode && n < max; i++)
		for (int k = 0; k < res->nmode; k++) {
			const XRRModeInfo *mi = &res->modes[k];
			if (mi->id != info->modes[i] || (mi->modeFlags & RR_Interlace) || !mi->hTotal || !mi->vTotal || !mi->dotClock)
				continue;   /* (interlaced, or no real timing: a virtual display's) */
			EMode m = {.clock_khz = mi->dotClock / 1000.0, .w = (int)mi->width, .hss = (int)mi->hSyncStart,
			           .hse = (int)mi->hSyncEnd, .ht = (int)mi->hTotal, .h = (int)mi->height,
			           .vss = (int)mi->vSyncStart, .vse = (int)mi->vSyncEnd, .vt = (int)mi->vTotal,
			           .hpos = !!(mi->modeFlags & RR_HSyncPositive), .vpos = !!(mi->modeFlags & RR_VSyncPositive),
			           .current = mi->id == cur, .preferred = i < info->npreferred};
			snprintf(m.name, sizeof m.name, "%s", mi->name ? mi->name : "");
			int dup = -1;
			for (int j = 0; j < n; j++)
				if (same_timing(&out[j], &m))
					dup = j;
			if (dup >= 0) {
				out[dup].current |= m.current, out[dup].preferred |= m.preferred;
				continue;
			}
			out[n++] = m;
		}
	if (info)
		XRRFreeOutputInfo(info);
	if (res)
		XRRFreeScreenResources(res);
	qsort(out, (size_t)n, sizeof *out, by_size);
	return n;
}

/* ---------- building it ---------- */

/* the established timings: (byte, bit, kHz, h: disp, sync start, sync end, total; v: the same; +h, +v) */
static const int established[][13] = {
    {35, 7, 28320, 720, 738, 846, 900, 400, 421, 423, 449, 0, 1}, {35, 6, 35500, 720, 738, 846, 900, 400, 412, 414, 449, 0, 1},
    {35, 5, 25175, 640, 656, 752, 800, 480, 490, 492, 525, 0, 0}, {35, 4, 30240, 640, 704, 768, 864, 480, 483, 486, 525, 0, 0},
    {35, 3, 31500, 640, 664, 704, 832, 480, 489, 492, 520, 0, 0}, {35, 2, 31500, 640, 656, 720, 840, 480, 481, 484, 500, 0, 0},
    {35, 1, 36000, 800, 824, 896, 1024, 600, 601, 603, 625, 1, 1}, {35, 0, 40000, 800, 840, 968, 1056, 600, 601, 605, 628, 1, 1},
    {36, 7, 50000, 800, 856, 976, 1040, 600, 637, 643, 666, 1, 1}, {36, 6, 49500, 800, 816, 896, 1056, 600, 601, 604, 625, 1, 1},
    {36, 5, 57284, 832, 864, 928, 1152, 624, 625, 628, 667, 0, 0}, {36, 3, 65000, 1024, 1048, 1184, 1344, 768, 771, 777, 806, 0, 0},
    {36, 2, 75000, 1024, 1048, 1184, 1328, 768, 771, 777, 806, 0, 0}, {36, 1, 78750, 1024, 1040, 1136, 1312, 768, 769, 772, 800, 1, 1},
    {36, 0, 135000, 1280, 1296, 1440, 1688, 1024, 1025, 1028, 1066, 1, 1},
    {37, 7, 100000, 1152, 1200, 1328, 1456, 870, 873, 876, 915, 1, 1},
};

static int established_bit(const EMode *m, int *byte, int *bit)
{
	for (size_t i = 0; i < sizeof established / sizeof *established; i++) {
		const int *e = established[i];
		EMode t = {.w = e[3], .hss = e[4], .hse = e[5], .ht = e[6], .h = e[7], .vss = e[8], .vse = e[9], .vt = e[10],
		           .hpos = e[11], .vpos = e[12]};
		if (same_timing(&t, m) && fabs(e[2] - m->clock_khz) <= 10) {
			*byte = e[0], *bit = e[1];
			return 1;
		}
	}
	return 0;
}

/* ---------- where a mode comes from ---------- */

/* a detailed timing (18 bytes) as a mode; 0 when it's a text or other descriptor */
static int decode_dtd(const unsigned char *d, EMode *m)
{
	int clock = d[0] | d[1] << 8;
	if (!clock)
		return 0;
	int w = d[2] | (d[4] >> 4) << 8, hbl = d[3] | (d[4] & 0x0f) << 8, h = d[5] | (d[7] >> 4) << 8,
	    vbl = d[6] | (d[7] & 0x0f) << 8;
	int hfp = d[8] | (d[11] >> 6) << 8, hsw = d[9] | ((d[11] >> 4) & 3) << 8, vfp = (d[10] >> 4) | ((d[11] >> 2) & 3) << 4,
	    vsw = (d[10] & 0x0f) | (d[11] & 3) << 4;
	*m = (EMode){.clock_khz = clock * 10.0, .w = w, .hss = w + hfp, .hse = w + hfp + hsw, .ht = w + hbl, .h = h,
	             .vss = h + vfp, .vse = h + vfp + vsw, .vt = h + vbl};
	return w > 0 && h > 0;
}

/* (the progressive CTA-861 formats a TV's EDID names by number: VIC, width, height, refresh) */
static const struct { unsigned char vic; short w, h; float hz; } vics[] = {
    {1, 640, 480, 60}, {2, 720, 480, 60}, {3, 720, 480, 60}, {4, 1280, 720, 60}, {16, 1920, 1080, 60},
    {17, 720, 576, 50}, {18, 720, 576, 50}, {19, 1280, 720, 50}, {31, 1920, 1080, 50}, {32, 1920, 1080, 24},
    {33, 1920, 1080, 25}, {34, 1920, 1080, 30}, {41, 1280, 720, 100}, {47, 1280, 720, 120}, {60, 1280, 720, 24},
    {61, 1280, 720, 25}, {62, 1280, 720, 30}, {63, 1920, 1080, 120}, {64, 1920, 1080, 100}, {93, 3840, 2160, 24},
    {94, 3840, 2160, 25}, {95, 3840, 2160, 30}, {96, 3840, 2160, 50}, {97, 3840, 2160, 60}, {98, 4096, 2160, 24},
    {99, 4096, 2160, 25}, {100, 4096, 2160, 30}, {101, 4096, 2160, 50}, {102, 4096, 2160, 60},
    {117, 3840, 2160, 100}, {118, 3840, 2160, 120}};

static int near_rate(const EMode *m, int w, int h, double hz)
{
	return m->w == w && m->h == h && fabs(emode_refresh(m) - hz) < 0.6;   /* (60 is 59.94 too) */
}

/* is the mode one the EDID lists: a detailed timing, an established or standard one, a TV format */
static int edid_lists(const unsigned char *e, int len, const EMode *m)
{
	if (len < 128)
		return 0;
	for (int i = 54; i <= 108; i += 18) {
		EMode t;
		if (decode_dtd(e + i, &t) && t.w == m->w && t.h == m->h && t.ht == m->ht && t.vt == m->vt &&
		    fabs(t.clock_khz - m->clock_khz) <= 10)
			return 1;
	}
	int byte, bit;
	if (established_bit(m, &byte, &bit) && (e[byte] >> bit & 1))
		return 1;
	int v13 = e[18] == 1 && e[19] >= 3;
	for (int i = 38; i < 54; i += 2) {
		if (e[i] == 1 && e[i + 1] == 1)
			continue;   /* (unused) */
		int w = (e[i] + 31) * 8, a = e[i + 1] >> 6, h = a == 0 ? (v13 ? w * 10 / 16 : w) : a == 1 ? w * 3 / 4 :
		                                                  a == 2 ? w * 4 / 5 : w * 9 / 16;
		if (near_rate(m, w, h, (e[i + 1] & 0x3f) + 60))
			return 1;
	}
	for (int b = 128; b + 128 <= len; b += 128) {
		const unsigned char *x = e + b;
		if (x[0] != 0x02)
			continue;
		int end = x[2] >= 4 && x[2] <= 127 ? x[2] : 4;
		for (int i = 4; i < end;) {   /* (its video data block: the TV formats, by number) */
			int tag = x[i] >> 5, n = x[i] & 0x1f;
			if (i + 1 + n > end)
				break;
			for (int k = 1; tag == 2 && k <= n; k++) {
				int vic = x[i + k] & (x[i + k] >= 129 && x[i + k] <= 192 ? 0x7f : 0xff);
				for (size_t v = 0; v < sizeof vics / sizeof *vics; v++)
					if (vics[v].vic == vic && near_rate(m, vics[v].w, vics[v].h, vics[v].hz))
						return 1;
			}
			i += 1 + n;
		}
		for (int i = end; i + 18 <= 127; i += 18) {
			EMode t;
			if (decode_dtd(x + i, &t) && t.w == m->w && t.h == m->h && t.ht == m->ht && t.vt == m->vt &&
			    fabs(t.clock_khz - m->clock_khz) <= 10)
				return 1;
		}
	}
	return 0;
}

/* a mode named as the kernel and drivers name theirs ("1280x960"); one of yours has a name of your own
   ("1280x960_85.00", as cvt and gtf make them, or whatever xrandr --newmode or a Modeline was given) */
static int kernel_name(const char *name)
{
	int w, h, used = 0;
	return sscanf(name, "%dx%d%n", &w, &h, &used) == 2 && (!name[used] || (name[used] == 'i' && !name[used + 1]));
}

void edid_mode_origins(const unsigned char *edid, int len, const EMode *m, int n, int *origin)
{
	for (int i = 0; i < n; i++)
		origin[i] = edid_lists(edid, len, &m[i]) || (m[i].preferred && kernel_name(m[i].name)) ? EM_DISPLAY : -1;
	for (int i = 0; i < n; i++) {
		if (origin[i] >= 0)
			continue;
		if (!kernel_name(m[i].name)) {
			origin[i] = EM_YOURS;
			continue;
		}
		origin[i] = EM_KERNEL;
		for (int j = 0; j < n; j++)   /* (the driver's: another mode's timing with the picture scaled to it) */
			if (origin[j] == EM_DISPLAY && fabs(m[j].clock_khz - m[i].clock_khz) < 1 && m[j].ht == m[i].ht)
				origin[i] = EM_DRIVER;
	}
}

/* (the clock in 10 kHz, rounded half to even, as XControl rounds it: the same EDID from both) */
static int encode_dtd(const EMode *m, int wmm, int hmm, unsigned char *d, char *err, size_t errn)
{
	int clock = (int)rint(m->clock_khz / 10), hblank = m->ht - m->w, vblank = m->vt - m->h;
	int hfp = m->hss - m->w, hsw = m->hse - m->hss, vfp = m->vss - m->h, vsw = m->vse - m->vss;
	if (clock < 1 || clock > 65535 || m->w < 1 || m->w > 4095 || hblank < 1 || hblank > 4095 || m->h < 1 ||
	    m->h > 4095 || vblank < 1 || vblank > 4095 || hfp < 0 || hfp > 1023 || hsw < 1 || hsw > 1023 || vfp < 0 ||
	    vfp > 63 || vsw < 1 || vsw > 63) {
		snprintf(err, errn, _("%d x %d can't be stored in an EDID's detailed timing."), m->w, m->h);
		return -1;
	}
	wmm = wmm > 4095 ? 4095 : wmm, hmm = hmm > 4095 ? 4095 : hmm;
	memset(d, 0, 18);
	d[0] = (unsigned char)(clock & 0xff), d[1] = (unsigned char)(clock >> 8);
	d[2] = (unsigned char)(m->w & 0xff), d[3] = (unsigned char)(hblank & 0xff);
	d[4] = (unsigned char)((m->w >> 8) << 4 | hblank >> 8);
	d[5] = (unsigned char)(m->h & 0xff), d[6] = (unsigned char)(vblank & 0xff);
	d[7] = (unsigned char)((m->h >> 8) << 4 | vblank >> 8);
	d[8] = (unsigned char)(hfp & 0xff), d[9] = (unsigned char)(hsw & 0xff);
	d[10] = (unsigned char)((vfp & 0x0f) << 4 | (vsw & 0x0f));
	d[11] = (unsigned char)((hfp >> 8) << 6 | (hsw >> 8) << 4 | (vfp >> 4) << 2 | vsw >> 4);
	d[12] = (unsigned char)(wmm & 0xff), d[13] = (unsigned char)(hmm & 0xff);
	d[14] = (unsigned char)((wmm >> 8) << 4 | hmm >> 8);
	d[17] = (unsigned char)(0x18 | (m->vpos ? 0x04 : 0) | (m->hpos ? 0x02 : 0));
	return 0;
}

static void text_descriptor(unsigned char *d, int tag, const char *text)
{
	memset(d, 0, 18);
	d[3] = (unsigned char)tag;
	size_t n = strlen(text) > 13 ? 13 : strlen(text);
	for (size_t i = 0; i < 13; i++)
		d[5 + i] = i < n ? (unsigned char)((unsigned char)text[i] < 0x80 ? text[i] : '?') : i == n ? '\n' : ' ';
}

/* a descriptor's text (model name 0xFC, serial 0xFF, label 0xFE) in the display's own EDID */
static int descriptor_text(const unsigned char *b, int tag, char *out)
{
	int found = 0;
	for (int o = 54; o <= 108; o += 18)
		if (!b[o] && !b[o + 1] && b[o + 3] == tag) {   /* (the last one of a kind, as XControl took) */
			int k = 0;
			for (; k < 13 && b[o + 5 + k] != '\n' && b[o + 5 + k]; k++)
				out[k] = (char)b[o + 5 + k];
			while (k > 0 && out[k - 1] == ' ')
				k--;
			out[k] = 0;
			found = k > 0;
		}
	return found;
}

static int range_descriptor(const EMode *m, int n, int v14, unsigned char *d, char *err, size_t errn)
{
	double rmin = 1e9, rmax = 0, hmin = 1e9, hmax = 0, cmax = 0;
	for (int i = 0; i < n; i++) {
		rmin = fmin(rmin, emode_refresh(&m[i])), rmax = fmax(rmax, emode_refresh(&m[i]));
		hmin = fmin(hmin, hfreq_khz(&m[i])), hmax = fmax(hmax, hfreq_khz(&m[i]));
		cmax = fmax(cmax, m[i].clock_khz);
	}
	int vmin = (int)floor(rmin) - 1, vmax = (int)ceil(rmax) + 1, hmn = (int)floor(hmin) - 1, hmx = (int)ceil(hmax) + 1;
	int clock = (int)ceil(cmax / 10000.0) * 10, flags = 0;
	vmin = vmin < 1 ? 1 : vmin, hmn = hmn < 1 ? 1 : hmn;
	if (!v14) {   /* (EDID 1.3 has no +255 offsets: what a byte holds) */
		vmin = vmin > 255 ? 255 : vmin, vmax = vmax > 255 ? 255 : vmax;
		hmn = hmn > 255 ? 255 : hmn, hmx = hmx > 255 ? 255 : hmx;
	}
	if (vmax > 255) {
		flags |= 0x02, vmax -= 255;
		if (vmin > 255)
			flags |= 0x01, vmin -= 255;
	}
	if (hmx > 255) {
		flags |= 0x08, hmx -= 255;
		if (hmn > 255)
			flags |= 0x04, hmn -= 255;
	}
	if (clock > 2550) {
		snprintf(err, errn, _("A pixel clock above 2550 MHz can't be stored in an EDID."));
		return -1;
	}
	const unsigned char r[18] = {0, 0, 0, 0xfd, (unsigned char)flags, (unsigned char)vmin, (unsigned char)vmax,
	                             (unsigned char)hmn, (unsigned char)hmx, (unsigned char)(clock / 10),
	                             (unsigned char)(v14 ? 0x01 : 0x00), 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20};
	memcpy(d, r, 18);
	return 0;
}

static int has_vcdb(const unsigned char *data, int n)
{
	for (int i = 0; i < n; i += 1 + (data[i] & 0x1f))
		if (data[i] >> 5 == 7 && (data[i] & 0x1f) >= 1 && i + 1 < n && data[i + 1] == 0x00)
			return 1;
	return 0;
}

/* the CTA-861 blocks for the detailed timings that don't fit in the base block; an existing extension's data
   blocks (HDMI, audio, colorimetry, HDR) kept in the first, its video ones dropped */
static int cta_blocks(const unsigned char *orig, int olen, const unsigned char (*dtds)[18], int n, unsigned char *out,
                      int max)
{
	unsigned char kept[128];
	int nk = 0, flags = 0, rev = 3, had = 0;
	for (int b = 128; b + 128 <= olen && !had; b += 128) {
		const unsigned char *e = orig + b;
		if (e[0] != 0x02)
			continue;
		had = 1;
		rev = e[1] > 3 ? e[1] : 3, flags = e[3] & 0xf0;
		int end = e[2] >= 4 && e[2] <= 127 ? e[2] : 4;
		for (int i = 4; i < end;) {
			int tag = e[i] >> 5, len = e[i] & 0x1f, ext = len >= 1 ? e[i + 1] : -1;
			if (i + 1 + len > end)
				break;
			if (!(tag == 2 || (tag == 7 && (ext == 0x0e || ext == 0x0f))) && nk + 1 + len <= 123) {
				memcpy(kept + nk, e + i, (size_t)(1 + len));
				nk += 1 + len;
			}
			i += 1 + len;
		}
	}
	if (!has_vcdb(kept, nk) && nk <= 120) {   /* (a Video Capability block: RGB range selectable) */
		kept[nk++] = 0xe2, kept[nk++] = 0x00, kept[nk++] = 0x40;
	}
	if (!n && !had)
		return 0;
	int blocks = 0, done = 0;
	for (int first = 1; first || done < n; first = 0) {
		if ((blocks + 1) * 128 > max)
			return -1;
		unsigned char *e = out + blocks * 128;
		memset(e, 0, 128);
		e[0] = 0x02, e[1] = (unsigned char)rev, e[3] = (unsigned char)flags;
		int dl = first ? nk : 0;
		memcpy(e + 4, kept, (size_t)dl);
		int off = 4 + dl, room = (127 - off) / 18;
		e[2] = (unsigned char)off;
		for (int k = 0; k < room && done < n; k++, done++)
			memcpy(e + off + 18 * k, dtds[done], 18);
		int sum = 0;
		for (int i = 0; i < 127; i++)
			sum += e[i];
		e[127] = (unsigned char)((256 - sum % 256) % 256);
		blocks++;
	}
	return blocks;
}

int edid_build(const unsigned char *orig, int olen, const EMode *modes, int n, int pref, unsigned char *out, int max,
               char *err, size_t errn)
{
	static const unsigned char header[8] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
	if (n < 1 || pref < 0 || pref >= n) {
		snprintf(err, errn, _("Choose at least one mode."));
		return -1;
	}
	if (max < 128)
		return -1;
	int real = orig && olen >= 128 && !memcmp(orig, header, 8);
	unsigned char *b = out;
	if (real)
		memcpy(b, orig, 128);
	else {   /* (none to start from: a made-up one) */
		memset(b, 0, 128);
		memcpy(b, header, 8);
		b[8] = 0x10, b[9] = 0xb0;   /* ("DPD") */
		b[16] = 1, b[17] = 36, b[18] = 1, b[19] = 3, b[20] = 0x80, b[23] = 120, b[24] = 0x0a;
	}
	int v14 = b[18] > 1 || (b[18] == 1 && b[19] >= 4);
	int wmm = 0, hmm = 0;
	if (real && (b[54] || b[55])) {   /* (the size: its first detailed timing's, else the base block's cm) */
		wmm = b[66] | (b[68] >> 4) << 8, hmm = b[67] | (b[68] & 0x0f) << 8;
	}
	if (real && (!wmm || !hmm))
		wmm = b[21] * 10, hmm = b[22] * 10;
	char model[16] = "", label[16] = "", serial[16] = "";
	int has_model = real && descriptor_text(b, 0xfc, model), has_label = real && descriptor_text(b, 0xfe, label);
	int has_serial = real && descriptor_text(b, 0xff, serial) && strspn(serial, "0123456789") != strlen(serial);
	b[24] &= (unsigned char)~0x01;   /* (no continuous frequency, no GTF: no modes guessed from the range) */
	b[24] |= 0x02;                   /* (the first detailed timing is the native one) */
	b[35] = b[36] = b[37] = 0;
	memset(b + 38, 0x01, 16);        /* (no standard timings) */

	static unsigned char dtds[256][18];
	int nd = 0;
	const EMode *order[256];
	int no = 0;
	order[no++] = &modes[pref];
	for (int i = 0; i < n && no < 256; i++) {
		int byte, bit;
		if (i == pref)
			continue;
		if (established_bit(&modes[i], &byte, &bit))
			b[byte] |= (unsigned char)(1 << bit);
		else {
			int dup = 0;
			for (int k = 0; k < no && !dup; k++)
				dup = same_timing(order[k], &modes[i]);
			if (!dup)
				order[no++] = &modes[i];
		}
	}
	for (int i = 0; i < no; i++)
		if (encode_dtd(order[i], wmm, hmm, dtds[nd++], err, errn) != 0)
			return -1;
	unsigned char desc[4][18];
	memcpy(desc[0], dtds[0], 18);
	int next = 1;
	if (nd > 1)
		memcpy(desc[1], dtds[next++], 18);
	else if (has_serial)
		text_descriptor(desc[1], 0xff, serial);
	else {
		memset(desc[1], 0, 18);
		desc[1][3] = 0x10;   /* (a dummy) */
	}
	if (range_descriptor(modes, n, v14, desc[2], err, errn) != 0)
		return -1;
	if (has_model)   /* (the display's own name; with none, its label, not one made up) */
		text_descriptor(desc[3], 0xfc, model);
	else if (has_label)
		text_descriptor(desc[3], 0xfe, label);
	else if (real) {
		memset(desc[3], 0, 18);
		desc[3][3] = 0x10;
	} else
		text_descriptor(desc[3], 0xfc, "Deskpad");
	for (int i = 0; i < 4; i++)
		memcpy(b + 54 + 18 * i, desc[i], 18);
	int ext = cta_blocks(real ? orig : NULL, real ? olen : 0, (const unsigned char (*)[18])dtds + next, nd - next,
	                     out + 128, max - 128);
	if (ext < 0) {
		snprintf(err, errn, _("Too many modes for an EDID."));
		return -1;
	}
	if (ext > 1 && !v14) {   /* (EDID 1.3 would need a block map for more than one extension) */
		int room = (127 - out[128 + 2]) / 18;
		snprintf(err, errn, _("Too many modes for this display's EDID: leave out %d of them."), nd - next - room);
		return -1;
	}
	b[126] = (unsigned char)ext;
	int sum = 0;
	for (int i = 0; i < 127; i++)
		sum += b[i];
	b[127] = (unsigned char)((256 - sum % 256) % 256);
	return 128 * (1 + ext);
}

/* ---------- is it in use ---------- */

/* the drm.edid_firmware entry that applies to the connector ("DP-1:edid/x.bin", or a bare "edid/x.bin" for all);
   the last one wins, as in the kernel */
static void parameter_entry(const char *cmdline, const char *conn, char *out, size_t n)
{
	*out = 0;
	for (const char *p = cmdline; (p = strstr(p, "edid_firmware=")); p++) {
		const char *pre = p >= cmdline + 4 && !strncmp(p - 4, "drm.", 4) ? p - 4
		                : p >= cmdline + 15 && !strncmp(p - 15, "drm_kms_helper.", 15) ? p - 15 : NULL;
		if (!pre || (pre > cmdline && !strchr(" \t", pre[-1])))
			continue;   /* (drm.edid_firmware= or drm_kms_helper.edid_firmware=, a word of its own) */
		char val[512];
		snprintf(val, sizeof val, "%.*s", (int)strcspn(p + 14, " \t\n"), p + 14);
		char bare[256] = "", specific[256] = "";
		for (char *save = NULL, *it = strtok_r(val, ",", &save); it; it = strtok_r(NULL, ",", &save)) {
			char *colon = strchr(it, ':');
			if (colon && (size_t)(colon - it) == strlen(conn) && !strncmp(it, conn, strlen(conn)))
				snprintf(specific, sizeof specific, "%s", it);
			else if (!colon)
				snprintf(bare, sizeof bare, "%s", it);
		}
		if (*specific || *bare)
			snprintf(out, n, "%s", *specific ? specific : bare);
	}
}

/* 1, 0, or -1 when there's no mkinitcpio configuration to tell (dracut, booster: can't say) */
static int initramfs_has(const char *file)
{
	glob_t g;
	int have_conf = 0, found = 0;
	const char *alt = !strncmp(file, "/usr/lib/", 9) ? file + 4 : file;   /* (/lib/firmware/... works too) */
	char *paths[64];
	int np = 0;
	paths[np++] = "/etc/mkinitcpio.conf";
	if (glob("/etc/mkinitcpio.conf.d/*.conf", 0, NULL, &g) == 0)
		for (size_t i = 0; i < g.gl_pathc && np < 64; i++)
			paths[np++] = g.gl_pathv[i];
	for (int i = 0; i < np && !found; i++) {
		char *t = config_read_text(paths[i], 1u << 20);
		if (!t)
			continue;
		have_conf = 1;
		for (char *l = t; l && *l && !found;) {   /* (comments out; then any FILES line, or a FILES=( spanning lines) */
			char *nl = strchr(l, '\n');
			char *hash = strchr(l, '#');
			if (hash && (!nl || hash < nl))
				memset(hash, ' ', (size_t)((nl ? nl : hash + strlen(hash)) - hash));
			l = nl ? nl + 1 : NULL;
		}
		for (char *f = t; !found && (f = strstr(f, "FILES")); f += 5) {
			char *end = strchr(f, ')');
			if (!end)
				end = f + strcspn(f, "\n");
			char save = *end;
			*end = 0;
			found = strstr(f, file) || strstr(f, alt);
			*end = save;
		}
		free(t);
	}
	if (np > 1)
		globfree(&g);
	return have_conf ? found : -1;
}

int edid_status(const char *conn, const unsigned char *current, int clen, char *file, size_t fn, char *param, size_t pn,
                char *expected, size_t en)
{
	char name[96];
	snprintf(name, sizeof name, "deskpad-%s.bin", conn);
	snprintf(file, fn, "%s/edid/%s", env_or("DESKPAD_FIRMWARE", "/usr/lib/firmware"), name);
	snprintf(expected, en, "%s:edid/%s", conn, name);
	*param = 0;
	static unsigned char inst[EDID_MAX];
	int il = read_file(file, inst, sizeof inst);
	struct stat st;
	if (il <= 0 || stat(file, &st) != 0)
		return EDID_NOT_INSTALLED;
	char path[300];
	snprintf(path, sizeof path, "%s/cmdline", env_or("DESKPAD_PROC", "/proc"));
	char *cmdline = config_read_text(path, 1u << 20);
	parameter_entry(cmdline ? cmdline : "", conn, param, pn);
	char want[128];
	snprintf(want, sizeof want, "edid/%s", name);
	const char *colon = strchr(param, ':');
	int ok = *param && !strcmp(colon ? colon + 1 : param, want);
	int in_use = clen == il && !memcmp(current, inst, (size_t)il);
	int r;
	if (in_use)
		r = ok ? EDID_ACTIVE : EDID_TEST_ONLY;
	else if (!*param) {
		const char *mis = cmdline ? strstr(cmdline, want) : NULL;   /* (ours, under another connector's name) */
		if (mis) {
			const char *s = mis;
			while (s > cmdline && !strchr(" ,=", s[-1]))
				s--;
			snprintf(param, pn, "%.*s", (int)(mis + strlen(want) - s), s);
		}
		r = mis ? EDID_WRONG_PARAMETER : EDID_NO_PARAMETER;
	} else if (!ok)
		r = EDID_WRONG_PARAMETER;
	else if (initramfs_has(file) == 0)
		r = EDID_NOT_IN_INITRAMFS;
	else {
		glob_t g;
		time_t oldest = 0;
		if (glob("/boot/initramfs-*.img", 0, NULL, &g) == 0) {
			for (size_t i = 0; i < g.gl_pathc; i++) {
				struct stat is;
				if (!strstr(g.gl_pathv[i], "fallback") && stat(g.gl_pathv[i], &is) == 0 && (!oldest || is.st_mtime < oldest))
					oldest = is.st_mtime;
			}
			globfree(&g);
		}
		r = oldest && oldest < st.st_mtime ? EDID_STALE_INITRAMFS : EDID_NOT_LOADED;
	}
	free(cmdline);
	return r;
}
