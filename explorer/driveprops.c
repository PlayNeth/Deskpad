/* A disk's Properties, as Windows' are: General (what it is, and how full, with the pie) and Tools (checking it
 * for errors in Disk Management, optimizing it in Disk Defragmenter). Opened from My Computer and the Folders
 * bar; one at a time. */
#define _GNU_SOURCE
#include "explorer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

static UiSheet *sheet;
static char d_obj[256], d_dev[64], d_mount[4096], d_icon[64];
static unsigned long long d_total, d_free;
static int d_known;   /* (its space: mounted, and read) */

static const RGB USED = {0, 0, 255}, FREE = {255, 0, 255};

static void gone(UiWindow *uw)
{
	(void)uw;
	sheet = NULL;
}

static void etched(Widget *wd, Surface *s)
{
	line(s->pm, wd->x, wd->y, wd->x + wd->w - 1, wd->y, C_SHADOW);
	line(s->pm, wd->x, wd->y + 1, wd->x + wd->w - 1, wd->y + 1, C_HILIGHT);
}

static void draw_icon(Widget *wd, Surface *s)
{
	Picture p = icons_lookup(d_icon, 32);
	if (!p)
		p = icons_lookup("drive-harddisk", 32);
	if (p)
		icons_draw(s, p, wd->x, wd->y, 32);
}

static RGB darker(RGB c)
{
	return (RGB){(unsigned char)(c.r / 2), (unsigned char)(c.g / 2), (unsigned char)(c.b / 2)};
}

/* the pie: the used part blue, the free magenta, standing on its edge a little (Windows 2000's, in 3D) */
static void draw_pie(Widget *wd, Surface *s)
{
	Display *d = draw_display();
	GC gc = draw_gc();
	int depth = 10, w = wd->w, h = wd->h - depth;
	/* (angles as X has them: 64ths of a degree, counter-clockwise from 3 o'clock; the used part from 12) */
	double used = d_known && d_total ? (double)(d_total - d_free) / (double)d_total : 0;
	int a_used = (int)(used * 360 * 64 + 0.5), start = 90 * 64;
	for (int k = depth; k >= 1; k--) {   /* (its edge: the slices again, darker, one under the other) */
		XSetForeground(d, gc, pixel(darker(d_known ? FREE : C_SHADOW)));
		XFillArc(d, s->pm, gc, wd->x, wd->y + k, (unsigned)w, (unsigned)h, 0, 360 * 64);
		if (a_used) {
			XSetForeground(d, gc, pixel(darker(USED)));
			XFillArc(d, s->pm, gc, wd->x, wd->y + k, (unsigned)w, (unsigned)h, start, -a_used);
		}
	}
	XSetForeground(d, gc, pixel(d_known ? FREE : C_FACE));
	XFillArc(d, s->pm, gc, wd->x, wd->y, (unsigned)w, (unsigned)h, 0, 360 * 64);
	if (a_used) {
		XSetForeground(d, gc, pixel(USED));
		XFillArc(d, s->pm, gc, wd->x, wd->y, (unsigned)w, (unsigned)h, start, -a_used);
	}
	XSetForeground(d, gc, pixel(C_TEXT));
	XDrawArc(d, s->pm, gc, wd->x, wd->y, (unsigned)w - 1, (unsigned)h - 1, 0, 360 * 64);
	XDrawArc(d, s->pm, gc, wd->x, wd->y + depth, (unsigned)w - 1, (unsigned)h - 1, 180 * 64, 180 * 64);
	line(s->pm, wd->x, wd->y + h / 2, wd->x, wd->y + h / 2 + depth, C_TEXT);
	line(s->pm, wd->x + w - 1, wd->y + h / 2, wd->x + w - 1, wd->y + h / 2 + depth, C_TEXT);
}

static void swatch(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, wd->value ? FREE : USED);
	XSetForeground(draw_display(), draw_gc(), pixel(C_TEXT));
	XDrawRectangle(draw_display(), s->pm, draw_gc(), wd->x, wd->y, (unsigned)wd->w - 1, (unsigned)wd->h - 1);
}

static void check_clicked(Widget *w)
{
	(void)w;
	char *argv[] = {"deskpad-disks", "--check", d_obj, NULL};
	explorer_launch(argv, NULL);
}

static void cleanup_clicked(Widget *w)
{
	(void)w;
	char *argv[] = {"deskpad-cleanup", d_mount, NULL};
	explorer_launch(argv, NULL);
}

static void optimize_clicked(Widget *w)
{
	(void)w;
	char *argv[] = {"deskpad-defrag", *d_mount ? d_mount : d_dev, NULL};
	explorer_launch(argv, NULL);
}

/* "208,045,490,176 bytes   193 GB", as Windows' drive Properties put it: the digits grouped, then the size in the
   largest unit it reaches (three figures) */
static void bytes_line(char *out, size_t n, unsigned long long b)
{
	char raw[32], grouped[64], h[32];
	snprintf(raw, sizeof raw, "%llu", b);
	const char *sep = i18n_thousands();
	size_t len = strlen(raw), k = 0;
	for (size_t i = 0; i < len && k + 8 < sizeof grouped; i++) {
		if (i && (len - i) % 3 == 0)
			k += (size_t)snprintf(grouped + k, sizeof grouped - k, "%s", sep);
		grouped[k++] = raw[i];
	}
	grouped[k] = 0;
	i18n_size(h, sizeof h, b);
	snprintf(out, n, _("%s bytes   %s"), grouped, h);
}

static const char *fs_name(const char *fs)
{
	return !strcmp(fs, "vfat") ? "FAT32" : !strcmp(fs, "exfat") ? "exFAT" : !strcmp(fs, "ntfs") || !strcmp(fs, "ntfs3") ? "NTFS"
	       : !strcmp(fs, "btrfs") ? "Btrfs" : !strcmp(fs, "xfs") ? "XFS" : !strcmp(fs, "f2fs") ? "F2FS"
	       : !strcmp(fs, "mtp") ? "MTP" : fs;
}

void drive_properties(const char *where)
{
	const Volume *vs, *v = NULL;
	int nv = disks_list(&vs);
	for (int i = 0; i < nv && !v; i++)
		if ((!strncmp(where, "disk:", 5) && !strcmp(vs[i].obj, where + 5)) || (*vs[i].mount && !strcmp(vs[i].mount, where)))
			v = &vs[i];
	if (!v && where[0] != '/')
		return;   /* (gone) */
	if (sheet)
		ui_close(sheet->win);   /* (its on_destroy forgets it) */
	/* (what it is: UDisks' volume, or the file system as a whole when UDisks doesn't list what "/" is on) */
	char name[256], type[64], fs[32] = "";
	snprintf(d_obj, sizeof d_obj, "%s", v ? v->obj : "");
	snprintf(d_dev, sizeof d_dev, "%s", v ? v->device : "");
	snprintf(d_mount, sizeof d_mount, "%s", v ? v->mount : where);
	snprintf(d_icon, sizeof d_icon, "%s", v && v->icon ? v->icon : "drive-harddisk");
	snprintf(name, sizeof name, "%s", v ? v->name : _("File System"));
	snprintf(type, sizeof type, "%s", v && v->desc ? v->desc : _("Local Disk"));
	if (v)
		snprintf(fs, sizeof fs, "%s", fs_name(v->fstype));
	int is_mtp = v && v->mtp;
	if (v) {
		d_known = disks_space(v, &d_total, &d_free) == 0;
		if (!d_known)
			d_total = v->size, d_free = 0;
	} else {
		struct statvfs st;
		d_known = *d_mount && statvfs(d_mount, &st) == 0;
		d_total = d_known ? (unsigned long long)st.f_blocks * st.f_frsize : 0;
		d_free = d_known ? (unsigned long long)st.f_bavail * st.f_frsize : 0;
	}
	if (!*fs && *d_mount) {   /* (no UDisks: what the mount table says) */
		FILE *f = fopen("/proc/self/mounts", "r");
		char line[8192], mp[4096], t[32];
		while (f && fgets(line, sizeof line, f))
			if (sscanf(line, "%*s %4095s %31s", mp, t) == 2 && !strcmp(mp, d_mount))
				snprintf(fs, sizeof fs, "%s", fs_name(t));
		if (f)
			fclose(f);
	}
	char title[300];
	snprintf(title, sizeof title, _("%s Properties"), name);
	const char *const tabs[] = {_("General"), _("Tools")};
	sheet = ui_sheet(title, tabs, 2, 360, 440, NULL);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	uw->on_destroy = gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	Widget *t = sheet->tabs;
	/* General */
	Widget *w = ui_add(uw, UI_CUSTOM, px, py, 32, 32, "");
	w->draw = draw_icon;
	ui_on_page(w, t, 0);
	ui_on_page(ui_add(uw, UI_LABEL, px + 48, py + 8, pw - 48, 16, name), t, 0);
	int y = py + 44;
	w = ui_add(uw, UI_CUSTOM, px, y, pw, 2, "");
	w->draw = etched;
	ui_on_page(w, t, 0);
	y += 10;
	const char *labels[] = {_("Type:"), _("File system:")};
	const char *values[] = {type, *fs ? fs : _("Unknown")};
	for (int i = 0; i < 2; i++, y += 20) {
		ui_on_page(ui_add(uw, UI_LABEL, px, y, 110, 16, labels[i]), t, 0);
		ui_on_page(ui_add(uw, UI_LABEL, px + 114, y, pw - 114, 16, values[i]), t, 0);
	}
	w = ui_add(uw, UI_CUSTOM, px, y + 2, pw, 2, "");
	w->draw = etched;
	ui_on_page(w, t, 0);
	y += 12;
	char bu[96], bf[96], bc[96];
	bytes_line(bu, sizeof bu, d_known ? d_total - d_free : 0);
	bytes_line(bf, sizeof bf, d_free);
	bytes_line(bc, sizeof bc, d_total);
	const char *rows[] = {_("Used space:"), _("Free space:")};
	const char *nums[] = {bu, bf};
	for (int i = 0; i < 2; i++, y += 22) {
		w = ui_add(uw, UI_CUSTOM, px, y + 2, 12, 12, "");
		w->draw = swatch, w->value = i;
		ui_on_page(w, t, 0);
		ui_on_page(ui_add(uw, UI_LABEL, px + 20, y, 90, 16, rows[i]), t, 0);
		ui_on_page(ui_add(uw, UI_LABEL, px + 114, y, pw - 114, 16,
		                  d_known ? nums[i] : *d_mount ? _("Unknown") : _("Not mounted")), t, 0);
	}
	w = ui_add(uw, UI_CUSTOM, px, y + 2, pw, 2, "");
	w->draw = etched;
	ui_on_page(w, t, 0);
	y += 12;
	ui_on_page(ui_add(uw, UI_LABEL, px + 20, y, 90, 16, _("Capacity:")), t, 0);
	ui_on_page(ui_add(uw, UI_LABEL, px + 114, y, pw - 114, 16, d_known || d_total ? bc : _("Unknown")), t, 0);
	y += 30;
	int pie_w = 120, pie_h = 70, bw = 100, pw2 = pw - bw;   /* (the pie in the room the button leaves) */
	w = ui_add(uw, UI_CUSTOM, px + (pw2 - pie_w) / 2, y, pie_w, pie_h, "");
	w->draw = draw_pie;
	ui_on_page(w, t, 0);
	w = ui_add(uw, UI_BUTTON, px + pw - bw, y + 24, bw, 23, _("Disk Cleanup"));
	w->on_change = cleanup_clicked;
	w->disabled = !d_known || is_mtp;
	ui_on_page(w, t, 0);
	y += pie_h + 8;
	char drv[256];
	if (is_mtp)
		snprintf(drv, sizeof drv, "%s", name);
	else
		snprintf(drv, sizeof drv, _("Drive %s"), *d_dev ? d_dev : d_mount);
	int dw = font_width(ui_font(0), drv, -1);
	ui_on_page(ui_add(uw, UI_LABEL, px + (dw < pw2 ? (pw2 - dw) / 2 : 0), y, pw2, 16, drv), t, 0);
	/* Tools */
	y = py;
	ui_on_page(ui_add(uw, UI_GROUP, px, y, pw, 92, _("Error-checking")), t, 1);
	ui_on_page(ui_add(uw, UI_LABEL, px + 12, y + 22, pw - 24, 32, _("This option will check the volume for errors.")), t, 1);
	w = ui_add(uw, UI_BUTTON, px + pw - 12 - 110, y + 58, 110, 23, _("Check Now..."));
	w->on_change = check_clicked;
	w->disabled = !*d_obj || is_mtp;   /* (Disk Management works through UDisks) */
	ui_on_page(w, t, 1);
	y += 104;
	ui_on_page(ui_add(uw, UI_GROUP, px, y, pw, 92, _("Optimize and defragment drive")), t, 1);
	ui_on_page(ui_add(uw, UI_LABEL, px + 12, y + 22, pw - 24, 32,
	                  _("Optimizing your computer's drives can help it run more efficiently.")), t, 1);
	w = ui_add(uw, UI_BUTTON, px + pw - 12 - 110, y + 58, 110, 23, _("Optimize"));
	w->on_change = optimize_clicked;
	w->disabled = (!*d_mount && !*d_dev) || is_mtp;
	ui_on_page(w, t, 1);
	ui_show(uw);
}
