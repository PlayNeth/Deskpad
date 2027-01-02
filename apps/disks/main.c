/* deskpad-disks: Disk Management's window. The volumes as a list on top; under it each disk as a row, its
 * partitions and unallocated space drawn to scale, as Windows 2000 drew them. What's done to them is in their
 * menus (a right-click, or the Action menu for what's selected).
 *
 * `deskpad-disks --health`: Disk Health; `--format VOLUME`, `--check VOLUME` (its UDisks object or its device):
 * that volume chosen, and its Format dialog or its check begun (Explorer's Format... and Check Now). */
#define _GNU_SOURCE
#include "disks.h"
#include "i18n.h"
#include "version.h"
#include "sys.h"
#include "util.h"

#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define MENU_H 20
#define STATUS_H 22
#define ROW_H 84          /* a disk's row in the map */
#define LABEL_W 118       /* its name's box */
#define MIN_CELL 96       /* a partition is never drawn narrower */
#define MiB (1024ull * 1024)
#define MAX_DISKS 64
#define MAX_REGIONS 72

enum { R_PRIMARY, R_LOGICAL, R_FREE, R_FREE_LOGICAL, R_WHOLE, R_RAW };

typedef struct {
	int block;             /* its place in UDisks' blocks; -1: unallocated space */
	uint64_t offset, size;
	int kind;
	int x, w;              /* (where it was last drawn, in the map) */
} Span;

typedef struct {
	int block;             /* the whole disk's block */
	Span r[MAX_REGIONS];
	int n;
} Disk;

enum { M_REFRESH = 1, M_HEALTH, M_EXIT, M_ABOUT, M_OPEN, M_MOUNT, M_UNMOUNT, M_FORMAT, M_LABEL, M_RESIZE, M_DELETE,
       M_CHECK, M_PROPS, M_NEW, M_INIT };

static UiWindow *win;
static Widget *menubar, *list, *map, *status;
static Disk disks[MAX_DISKS];
static int ndisks;
static int sel_disk = -1, sel_reg = -1;   /* (sel_reg -1 with a disk chosen: the disk itself) */
static int *row_disk, *row_reg, nrows;    /* the list's rows: which region each is */
static UiBar bar;
static char busy[200];                    /* what's being done now ("": nothing: the menus work) */
static const Block *B;                    /* (UDisks' blocks, as last read) */
static int NB;

UiWindow *main_window(void)
{
	return win;
}

/* ---------- words ---------- */

void size_text(uint64_t bytes, char *out, size_t n)
{
	char num[32];
	if (bytes < MiB)
		snprintf(out, n, "%llu KB", (unsigned long long)((bytes + 1023) / 1024));
	else if (bytes < 1024 * MiB)
		snprintf(out, n, "%llu MB", (unsigned long long)(bytes / MiB));
	else if (bytes < 1024 * 1024 * MiB)
		snprintf(out, n, "%s GB", i18n_number(num, sizeof num, (double)bytes / (1024.0 * MiB), 2));
	else
		snprintf(out, n, "%s TB", i18n_number(num, sizeof num, (double)bytes / (1024.0 * 1024.0 * MiB), 2));
}

static const char *fs_name(const Block *b)
{
	static const struct { const char *id, *name; } names[] = {
	    {"vfat", "FAT32"}, {"exfat", "exFAT"}, {"ntfs", "NTFS"}, {"btrfs", "Btrfs"}, {"xfs", "XFS"}, {"f2fs", "F2FS"},
	    {"swap", "Swap"}, {"crypto_LUKS", "LUKS"}, {"iso9660", "CDFS"}, {"udf", "UDF"}, {"LVM2_member", "LVM"},
	};
	if (!strcmp(b->fstype, "vfat") && (!strcmp(b->fsver, "FAT16") || !strcmp(b->fsver, "FAT12")))
		return b->fsver;
	for (size_t i = 0; i < sizeof names / sizeof *names; i++)
		if (!strcmp(b->fstype, names[i].id))
			return names[i].name;
	return *b->fstype ? b->fstype : "RAW";
}

static const char *dev_name(const Block *b)
{
	return path_name(b->device);
}

static int is_system_mount(const char *m)
{
	static const char *const sys[] = {"/", "/boot", "/boot/efi", "/efi", "/usr", "/var"};
	for (size_t i = 0; i < sizeof sys / sizeof *sys; i++)
		if (!strcmp(m, sys[i]))
			return 1;
	return 0;
}

/* "Healthy", and what the volume is for, as Disk Management added in brackets */
static void status_text(const Block *b, char *out, size_t n)
{
	const char *what = NULL;
	char part[80], sz[40];
	struct statvfs v;
	uint64_t has = *b->mount && statvfs(b->mount, &v) == 0 ? (uint64_t)v.f_blocks * v.f_frsize : 0;
	if (!strcmp(b->mount, "/"))
		what = _("System");
	else if (!strcmp(b->mount, "/boot"))
		what = _("Boot");
	else if (!strcasecmp(b->ptype, "c12a7328-f81f-11d2-ba4b-00a0c93ec93b") || !strcasecmp(b->ptype, "0xef"))
		what = _("EFI System Partition");
	else if (b->has_swap || !strcmp(b->fstype, "swap"))
		what = _("Page File");
	else if (!strcmp(b->fstype, "crypto_LUKS"))
		what = _("Encrypted");
	if (b->has_part && has && has < b->psize / 4 * 3 && b->psize - has > 64 * MiB) {   /* (the rest of it is no use as it is) */
		size_text(has, sz, sizeof sz);
		snprintf(part, sizeof part, _("file system: %s"), sz);
		what = part;
	}
	if (what)
		snprintf(out, n, "%s (%s)", _("Healthy"), what);
	else
		snprintf(out, n, "%s", !*b->fstype ? _("Unformatted") : _("Healthy"));
}

static void volume_name(const Block *b, char *out, size_t n)
{
	if (*b->label)
		snprintf(out, n, "%s (%s)", b->label, dev_name(b));
	else
		snprintf(out, n, "(%s)", dev_name(b));
}

int disk_number(const char *block_path)
{
	for (int i = 0; i < ndisks; i++)
		if (!strcmp(B[disks[i].block].path, block_path))
			return i;
	return -1;
}

/* ---------- the disks, from what UDisks says ---------- */

static int by_offset(const void *a, const void *b)
{
	const Span *x = a, *y = b;
	return x->offset < y->offset ? -1 : x->offset > y->offset;
}

static void add_region(Disk *d, int block, uint64_t offset, uint64_t size, int kind)
{
	if (d->n < MAX_REGIONS)
		d->r[d->n++] = (Span){.block = block, .offset = offset, .size = size, .kind = kind};
}

/* the space between partitions, where it's a megabyte or more; what falls inside the extended partition (from
   cs to ce) is space for logical drives */
static void add_gap(Disk *d, uint64_t from, uint64_t to, uint64_t cs, uint64_t ce)
{
	if (to < from + MiB)
		return;
	if (ce > cs && from < ce && to > cs) {
		if (from + MiB <= cs)
			add_region(d, -1, from, cs - from, R_FREE);
		uint64_t a = from > cs ? from : cs, b = to < ce ? to : ce;
		if (b >= a + (b < ce ? 3 : 2) * MiB)   /* (a megabyte before each logical drive is its own: this one's, and the next's) */
			add_region(d, -1, a, b - a, R_FREE_LOGICAL);
		if (to >= ce + MiB)
			add_region(d, -1, ce, to - ce, R_FREE);
	} else
		add_region(d, -1, from, to - from, R_FREE);
}

static void build(void)
{
	const char *only = getenv("DESKPAD_DISKS_ONLY");   /* (for trying it out: the disks whose device has this in it) */
	NB = ud_blocks(&B);
	ndisks = 0;
	for (int i = 0; i < NB && ndisks < MAX_DISKS; i++) {
		const Block *b = &B[i];
		if (b->has_part || b->hint_ignore || (*b->crypto && strcmp(b->crypto, "/")))
			continue;
		if (!strncmp(b->device, "/dev/zram", 9) || !strncmp(b->device, "/dev/ram", 8) || !strncmp(b->device, "/dev/dm-", 8))
			continue;
		const Drive *dr = ud_drive(b->drive);
		if (!b->size && !(dr && dr->removable))
			continue;   /* (an unused loop device, and the like) */
		if (only && *only && !strstr(b->device, only))
			continue;
		Disk *d = &disks[ndisks++];
		d->block = i, d->n = 0;
		if (!b->size)
			continue;   /* (no disc, no card: an empty row) */
		if (!b->has_table) {
			add_region(d, *b->fstype || *b->usage ? i : -1, 0, b->size, *b->fstype || *b->usage ? R_WHOLE : R_RAW);
			continue;
		}
		uint64_t cs = 0, ce = 0;
		for (int k = 0; k < NB; k++)
			if (B[k].has_part && !strcmp(B[k].table, b->path)) {
				if (B[k].container)
					cs = B[k].offset, ce = B[k].offset + B[k].psize;
				else   /* (UDisks now and then doesn't say so of a logical drive just made: on an MBR disk its number does) */
					add_region(d, k, B[k].offset, B[k].psize,
					           B[k].contained || (!strcmp(b->table_type, "dos") && B[k].number > 4) ? R_LOGICAL : R_PRIMARY);
			}
		qsort(d->r, (size_t)d->n, sizeof *d->r, by_offset);
		int parts = d->n;
		uint64_t at = MiB, end = b->size > MiB ? b->size - (strcmp(b->table_type, "gpt") ? 0 : MiB) : 0;
		for (int k = 0; k < parts; k++) {
			add_gap(d, at, d->r[k].offset, cs, ce);
			if (d->r[k].offset + d->r[k].size > at)
				at = d->r[k].offset + d->r[k].size;
		}
		add_gap(d, at, end, cs, ce);
		qsort(d->r, (size_t)d->n, sizeof *d->r, by_offset);
	}
}

static const Block *sel_block(void)
{
	if (sel_disk < 0 || sel_disk >= ndisks)
		return NULL;
	if (sel_reg < 0 || sel_reg >= disks[sel_disk].n)
		return NULL;
	int k = disks[sel_disk].r[sel_reg].block;
	return k >= 0 ? &B[k] : NULL;
}

static const Span *sel_region(void)
{
	return sel_disk >= 0 && sel_disk < ndisks && sel_reg >= 0 && sel_reg < disks[sel_disk].n ? &disks[sel_disk].r[sel_reg]
	                                                                                          : NULL;
}

static void fill_list(void)
{
	free(row_disk);
	free(row_reg);
	int cap = 1;
	for (int i = 0; i < ndisks; i++)
		cap += disks[i].n;
	row_disk = calloc((size_t)cap, sizeof *row_disk);
	row_reg = calloc((size_t)cap, sizeof *row_reg);
	char **items = calloc((size_t)cap, sizeof *items);
	const char **icons = calloc((size_t)cap, sizeof *icons);
	nrows = 0;
	int pick = -1;
	for (int i = 0; row_disk && row_reg && items && icons && i < ndisks; i++)
		for (int k = 0; k < disks[i].n; k++) {
			const Span *r = &disks[i].r[k];
			if (r->block < 0)
				continue;
			const Block *b = &B[r->block];
			char name[220], st[120], cap_t[32], free_t[32] = "", pct[16] = "";
			volume_name(b, name, sizeof name);
			status_text(b, st, sizeof st);
			size_text(r->size, cap_t, sizeof cap_t);
			struct statvfs v;
			if (*b->mount && statvfs(b->mount, &v) == 0 && v.f_blocks) {
				size_text((uint64_t)v.f_bavail * v.f_frsize, free_t, sizeof free_t);
				snprintf(pct, sizeof pct, "%d %%", (int)(100.0 * (double)v.f_bavail / (double)v.f_blocks));
			}
			const Drive *dr = ud_drive(B[disks[i].block].drive);
			if (asprintf(&items[nrows], "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s", name, _("Partition"), _("Basic"), fs_name(b), st,
			             cap_t, free_t, pct) < 0)
				items[nrows] = NULL;
			icons[nrows] = dr && dr->optical ? "drive-optical" : dr && dr->removable ? "drive-removable-media"
			                                                                         : "drive-harddisk";
			if (i == sel_disk && k == sel_reg)
				pick = nrows;
			row_disk[nrows] = i, row_reg[nrows++] = k;
		}
	if (items && icons) {
		ui_list_refill(list, (const char *const *)items, nrows);
		ui_set_item_icons(list, icons, nrows);
		list->value = pick;
	}
	for (int i = 0; items && i < nrows; i++)
		free(items[i]);
	free(items);
	free(icons);
}

/* what's selected, by its path (and where it starts, for unallocated space): found again when UDisks' list is
   read anew, which moves everything */
static char dpath[200], bpath[200];
static uint64_t sel_off;
static int had_reg;

static void remember_sel(void)
{
	dpath[0] = bpath[0] = 0;
	sel_off = 0;
	had_reg = sel_reg >= 0;
	if (sel_disk >= 0 && sel_disk < ndisks) {
		snprintf(dpath, sizeof dpath, "%s", B[disks[sel_disk].block].path);
		const Span *r = sel_region();
		if (r && r->block >= 0)
			snprintf(bpath, sizeof bpath, "%s", B[r->block].path);
		else if (r)
			sel_off = r->offset;
	}
}

static void changed(void)
{
	uint64_t off = sel_off;
	build();
	sel_disk = sel_reg = -1;
	for (int i = 0; *dpath && i < ndisks; i++)
		if (!strcmp(B[disks[i].block].path, dpath)) {
			sel_disk = i;
			for (int k = 0; had_reg && k < disks[i].n; k++) {
				const Span *r = &disks[i].r[k];
				if (*bpath ? r->block >= 0 && !strcmp(B[r->block].path, bpath) : r->block < 0 && r->offset == off)
					sel_reg = k;
			}
		}
	fill_list();
	health_changed();
	ui_redraw(win);
}

/* ---------- the map ---------- */

static const RGB strip[] = {
    [R_PRIMARY] = {0, 0, 128}, [R_LOGICAL] = {0, 128, 255}, [R_FREE] = {0, 0, 0}, [R_FREE_LOGICAL] = {0, 160, 0},
    [R_WHOLE] = {0, 0, 128},   [R_RAW] = {0, 0, 0},
};

static void draw_map(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int ix = wd->x + 2, iy = wd->y + 2, iw = wd->w - 4, ih = wd->h - 4;
	bar.vis = ih, bar.total = ndisks * ROW_H + 4, bar.line = ROW_H / 3, bar.owner = wd;
	ui_bar_clamp(&bar);
	int has_bar = bar.total > bar.vis;
	if (has_bar)
		iw -= UI_SCROLL_W;
	else
		bar.first = 0;
	draw_clip(s, ix, iy, iw, ih);
	BFont *f = ui_font(0), *fb = ui_font(1);
	int lh = font_height(f) + 1;
	for (int i = 0; i < ndisks; i++) {
		Disk *d = &disks[i];
		const Block *b = &B[d->block];
		const Drive *dr = ud_drive(b->drive);
		int y = iy + 3 + i * ROW_H - bar.first, h = ROW_H - 6;
		if (y + h < iy || y > iy + ih)
			continue;
		/* its name's box */
		int lx = ix + 3;
		fill(s->pm, lx, y, LABEL_W, h, C_FACE);
		bevel(s->pm, lx, y, LABEL_W, h, BEVEL_RAISED);
		if (i == sel_disk && sel_reg < 0)
			dither(s->pm, lx + 2, y + 2, LABEL_W - 4, h - 4);
		char t[160], sz[32];
		Picture ic = icons_lookup(dr && dr->optical ? "drive-optical" : dr && dr->removable ? "drive-removable-media"
		                                                                               : "drive-harddisk", 16);
		if (ic)
			icons_draw(s, ic, lx + 6, y + 6, 16);
		snprintf(t, sizeof t, _("Disk %d"), i);
		font_draw(fb, s, lx + 26, y + 6 + font_ascent(fb), C_TEXT, t, -1);
		font_draw_fit(f, s, lx + 6, y + 8 + lh + font_ascent(f), LABEL_W - 10, C_TEXT,
		              dr && dr->optical ? _("CD-ROM") : dr && dr->removable ? _("Removable") : _("Basic"));
		if (b->size) {
			size_text(b->size, sz, sizeof sz);
			font_draw_fit(f, s, lx + 6, y + 8 + 2 * lh + font_ascent(f), LABEL_W - 10, C_TEXT, sz);
		}
		font_draw_fit(f, s, lx + 6, y + 8 + 3 * lh + font_ascent(f), LABEL_W - 10, C_TEXT,
		              b->size ? _("Online") : _("No Media"));
		/* its partitions: each its share of the width, none too narrow to read */
		int px = lx + LABEL_W + 3, pw = ix + iw - 3 - px;
		if (d->n < 1 || pw < 20)
			continue;
		uint64_t total = 0;
		for (int k = 0; k < d->n; k++)
			total += d->r[k].size;
		int min = pw / d->n < MIN_CELL ? pw / d->n : MIN_CELL, spare = pw - min * d->n, used = 0;
		for (int k = 0; k < d->n; k++) {
			Span *r = &d->r[k];
			r->w = min + (total ? (int)((double)spare * (double)r->size / (double)total) : 0);
			if (k == d->n - 1)
				r->w = pw - used;
			r->x = px + used;
			used += r->w;
			int cx = r->x, cw = r->w - 1;
			fill(s->pm, cx, y, cw, h, C_WINDOW);
			fill(s->pm, cx, y, cw, 9, strip[r->kind]);
			line(s->pm, cx, y, cx, y + h - 1, C_SHADOW);
			line(s->pm, cx + cw - 1, y, cx + cw - 1, y + h - 1, C_SHADOW);
			line(s->pm, cx, y + h - 1, cx + cw - 1, y + h - 1, C_SHADOW);
			if (i == sel_disk && k == sel_reg)   /* (chosen: hatched, as Disk Management hatched it) */
				for (int hx = -h; hx < cw; hx += 6) {
					int x0 = cx + hx, y0 = y + h - 2, x1 = cx + hx + h - 11, y1 = y + 10;
					if (x0 < cx + 1)
						y0 -= cx + 1 - x0, x0 = cx + 1;
					if (x1 > cx + cw - 2)
						y1 += x1 - (cx + cw - 2), x1 = cx + cw - 2;
					if (x1 > x0)
						line(s->pm, x0, y0, x1, y1, (RGB){170, 170, 200});
				}
			draw_clip(s, cx + 1, y, cw - 2, h);   /* (inside the map's own: the overlap) */
			size_text(r->size, sz, sizeof sz);
			int ty = y + 12 + font_ascent(f);
			if (r->block >= 0) {
				const Block *p = &B[r->block];
				char st[120];
				volume_name(p, t, sizeof t);
				font_draw(fb, s, cx + 5, ty, C_TEXT, t, -1);
				snprintf(t, sizeof t, "%s %s", sz, fs_name(p));
				font_draw(f, s, cx + 5, ty + lh, C_TEXT, t, -1);
				status_text(p, st, sizeof st);
				font_draw(f, s, cx + 5, ty + 2 * lh, C_TEXT, st, -1);
				if (*p->mount)
					font_draw(f, s, cx + 5, ty + 3 * lh, C_GRAYTEXT, p->mount, -1);
			} else {
				font_draw(f, s, cx + 5, ty, C_TEXT, sz, -1);
				font_draw(f, s, cx + 5, ty + lh, C_TEXT,
				          r->kind == R_RAW ? _("Not Initialized") : r->kind == R_FREE_LOGICAL ? _("Free Space")
				                                                                              : _("Unallocated"), -1);
			}
			draw_unclip(s);
		}
	}
	draw_unclip(s);
	if (has_bar)
		ui_scrollbar(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, iy, ih, bar.first, bar.vis, bar.total);
}

static void context_menu(int x_root, int y_root);
static void select_region(int disk, int reg);

/* a volume chosen by its UDisks object or its device ("/dev/sdb1"): 0 when it isn't one of the volumes shown */
static int select_block(const char *which)
{
	for (int i = 0; i < ndisks; i++)
		for (int k = 0; k < disks[i].n; k++) {
			int b = disks[i].r[k].block;
			if (b >= 0 && (!strcmp(B[b].path, which) || !strcmp(B[b].device, which))) {
				select_region(i, k);
				return 1;
			}
		}
	return 0;
}

static void select_region(int disk, int reg)
{
	sel_disk = disk, sel_reg = reg;
	remember_sel();
	list->value = -1;
	for (int i = 0; i < nrows; i++)
		if (row_disk[i] == disk && row_reg[i] == reg) {
			list->value = i;
			ui_list_show(list, i);
		}
	ui_redraw(win);
}

static void do_open(void);

static int map_event(Widget *wd, XEvent *e)
{
	static Time last;
	static int last_disk = -1, last_reg = -1, on_bar;
	int ix = wd->x + 2, iy = wd->y + 2, iw = wd->w - 4, ih = wd->h - 4;
	int has_bar = bar.total > bar.vis;
	if (e->type == MotionNotify) {
		if (on_bar)
			ui_bar_motion(&bar, e->xmotion.y - iy);
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (on_bar)
			ui_bar_release(&bar);
		on_bar = 0;
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	int x = e->xbutton.x, y = e->xbutton.y, b = (int)e->xbutton.button;
	if (b == Button4 || b == Button5) {
		bar.first += b == Button4 ? -ROW_H / 2 : ROW_H / 2;
		ui_bar_clamp(&bar);
		ui_damage(wd);
		return 1;
	}
	if (has_bar && x >= ix + iw - UI_SCROLL_W) {
		if (b == Button1) {
			on_bar = 1;
			ui_bar_press(&bar, y - iy, ih);
		}
		return 1;
	}
	int i = (y - iy - 3 + bar.first) / ROW_H, reg = -1;
	if (y - iy - 3 + bar.first < 0 || i >= ndisks)
		i = -1;
	for (int k = 0; i >= 0 && k < disks[i].n; k++)
		if (x >= disks[i].r[k].x && x < disks[i].r[k].x + disks[i].r[k].w)
			reg = k;
	if (i >= 0 && reg < 0 && x > ix + 3 + LABEL_W)
		i = -1;   /* (past its last partition: nothing) */
	select_region(i, reg);
	if (b == Button3 && i >= 0)
		context_menu(e->xbutton.x_root, e->xbutton.y_root);
	else if (b == Button1) {
		if (i >= 0 && i == last_disk && reg == last_reg && e->xbutton.time - last < 400)
			do_open();
		last = e->xbutton.time, last_disk = i, last_reg = reg;
	}
	return 1;
}

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	BFont *f = ui_font(0);
	int y = wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f);
	if (*busy) {
		font_draw_fit(f, s, wd->x + 8, y, wd->w - 16, C_TEXT, busy);
		return;
	}
	/* the legend */
	static const int kinds[] = {R_FREE, R_PRIMARY, R_LOGICAL, R_FREE_LOGICAL};
	const char *const names[] = {_("Unallocated"), _("Primary Partition"), _("Logical Drive"), _("Free Space")};
	int x = wd->x + 8;
	for (int i = 0; i < 4; i++) {
		fill(s->pm, x, wd->y + (wd->h - 11) / 2, 11, 11, strip[kinds[i]]);
		bevel(s->pm, x, wd->y + (wd->h - 11) / 2, 11, 11, BEVEL_THIN_IN);
		font_draw(f, s, x + 16, y, C_TEXT, names[i], -1);
		x += 16 + font_width(f, names[i], -1) + 14;
	}
}

/* ---------- doing things: one after another, each waiting for UDisks' answer ---------- */

typedef int (*Step)(void);   /* asks UDisks for something (the answer goes to op_done); 1: nothing to ask, go on;
                                -1: couldn't be asked */
static struct {
	char title[64];
	Step step[9];
	int n, at, waited, tries;
	char error[560];           /* (what UDisks said as the volume went: told if it doesn't come back) */
	void (*after)(void);
	Step undo, mend, back;     /* (when it fails: what was done of it undone, the file system looked through; what was mounted or
	                              unmounted for it put back) */
	char told[1000];           /* (and what's told of it then) */
} op;
/* something to do: to which volume (or on which disk's table), and what the dialog says of it. A device's name can come to be
   another disk's (one unplugged, another plugged in), so what the volume was when it was chosen is kept too */
typedef struct {
	char block[200], table[200], fstype[32], label[130], kind[16];
	uint64_t offset, size;
	int quick;
	char drive[200], uuid[64], held[32];   /* (what it was: its disk, its UUID, its file system...) */
	uint64_t whole, start;                 /* (...its size, and where on the disk it starts) */
} Plan;
static Plan D;   /* the open dialog's */
static Plan P;   /* what the steps work on: only what's being done now */

static void op_run(void);
static int st_part_resize(void), st_fs_fill(void), st_mount(void);

/* what's worked on is there. When a partition table is written the kernel lets go of the disk's partitions and takes them
   anew, and for a moment there's none: what comes next waits for it (10 seconds at most) */
static int op_there(void)
{
	const Block *b = ud_block(P.block);
	return b && b->offset == P.start;
}

static void op_wait(void *arg)
{
	(void)arg;
	if (!op.n)
		return;
	ud_refresh();
	op_run();
}

static void op_end(void)
{
	void (*after)(void) = op.after;
	busy[0] = 0;
	op.n = op.at = 0;
	op.after = NULL, op.undo = op.mend = op.back = NULL;
	ud_refresh();
	if (after)
		after();
	if (*op.told) {
		char t[sizeof op.told];
		snprintf(t, sizeof t, "%s", op.told);
		op.told[0] = 0;
		ui_message(op.title, t);
	}
}

/* it can't go on: why is told, once all's as it was */
static void op_fail(const char *why)
{
	Step undo = op.undo, mend = op.mend, back = op.back;
	op.after = NULL, op.undo = NULL;
	if (!undo)
		op.mend = NULL;
	if (!undo && !mend)
		op.back = NULL;
	if (!*op.told)   /* (when putting it back fails too, the first failure is what matters) */
		snprintf(op.told, sizeof op.told, "%s", why);
	if (!undo && !mend && !back) {
		op_end();
		return;
	}
	op.n = 0;
	if (undo)
		op.step[op.n++] = undo;
	if (mend)
		op.step[op.n++] = mend;
	if (back)
		op.step[op.n++] = back;
	op.at = op.waited = op.tries = 0, op.error[0] = 0;
	op_run();
}

/* what there is to read in an error. The file systems' programs may say all they did first, and why it failed last (ntfsresize:
   the volume's sizes, line after line): what's known is said in our words, and of the rest the end is what's shown */
static const char *gist(const char *error, char *t, size_t max)
{
	const char *p = strstr(error, "Space in use ");   /* (ntfsresize's, in millions of bytes) */
	unsigned long long used = 0;
	if (strstr(error, "already occupied by data") || strstr(error, "Volume is full") || strstr(error, "New size smaller than minimum")) {
		if (p && (p = strchr(p, ':')) && sscanf(p + 1, "%llu MB", &used) == 1)
			snprintf(t, max, _("The files on this volume take up %llu MB. Choose a size larger than that."), (used * 1000000 + MiB - 1) / MiB);
		else
			snprintf(t, max, "%s", _("The files on this volume take up more than the size you chose. Choose a larger one."));
	} else if (strstr(error, "disk has at least") || strstr(error, "many bad sectors"))
		snprintf(t, max, "%s", _("The disk has bad sectors: parts of it are damaged. Copy what you can't lose to another disk before anything "
		                         "else, and then check this one for errors in Windows."));
	else if (strstr(error, "NTFS is inconsistent"))
		snprintf(t, max, "%s", _("The volume has errors that only Windows can repair. Its files weren't touched. Copy what you can't lose to "
		                         "another disk, run chkdsk /f on the volume in Windows, restart twice, and try again."));
	else if (strstr(error, "partition is hibernated") || strstr(error, "journal file is unclean") ||
	         strstr(error, "scheduled for check") || (!strcmp(P.held, "ntfs") && strstr(error, "wrong fs type")))   /* (the kernel's) */
		snprintf(t, max, "%s", _("Windows may have left it hibernated (its fast startup does that too), or it has errors. Start Windows, "
		                         "check the disk for errors, shut down completely, and try again."));
	else if ((p = strstr(error, "ERROR: ")))
		snprintf(t, max, "%.450s", p + 7);
	else {
		size_t n = strlen(error), at = n > 450 ? n - 450 : 0;
		while (at && (error[at] & 0xC0) == 0x80)   /* (not from the middle of a letter) */
			at++;
		snprintf(t, max, "%s%s", at ? "..." : "", error + at);
	}
	return t;
}

static void op_done(const char *error, void *arg)
{
	int again = arg != NULL;   /* (the same step again: there's more of the same to do) */
	if (error) {
		char t[960], why[560];
		error = gist(error, why, sizeof why);
		ud_refresh();
		if (!op_there() && op.waited < 100) {   /* (gone just as it was asked for: asked again when it's back) */
			snprintf(op.error, sizeof op.error, "%s", error);
			op_run();
			return;
		}
		if (op.at < op.n && op.step[op.at] == st_part_resize && op.tries++ < 3) {   /* (something looking at the disk just then) */
			ui_timer(1000, op_wait, NULL);
			return;
		}
		/* (a small FAT16 volume can't be made a large one, say: its partition is larger by then, which does no harm) */
		int short_of_it = op.at < op.n && op.step[op.at] == st_fs_fill && !*op.told;
		int mounting = op.at && op.at == op.n - 1 && op.step[op.at] == st_mount && !*op.told;   /* (all's done but that) */
		if (mounting)
			op.mend = op.back = NULL;   /* (nothing's to be put back) */
		snprintf(t, sizeof t, "%s\n\n%s", mounting ? _("The volume was resized, but it couldn't be mounted afterwards.") :
		         short_of_it ? _("The file system couldn't be made as large as its partition. What's on it is as it was. To use all of the "
		                         "partition, copy the files elsewhere and format it.")
		         : _("The operation couldn't be completed."), error);
		op_fail(t);
		return;
	}
	ud_refresh();
	if (!again)
		op.at++;
	op.waited = op.tries = 0, op.error[0] = 0;
	op_run();
}

static void op_run(void)
{
	while (op.at < op.n) {
		if (!op_there()) {
			if (op.waited++ < 100) {
				ui_timer(100, op_wait, NULL);
				return;
			}
			char t[960];
			snprintf(t, sizeof t, "%s%s%s", *op.error ? _("The operation couldn't be completed.") : _("The volume isn't there any more."),
			         *op.error ? "\n\n" : "", op.error);
			op_fail(t);
			return;
		}
		int r = op.step[op.at]();
		if (r == 0)
			return;   /* (asked: op_done goes on from here) */
		if (r < 0) {
			op.undo = op.mend = op.back = NULL;
			op_fail(_("The disk service (UDisks) isn't answering."));
			return;
		}
		op.at++;
	}
	op_end();
}

static void op_start_steps(const char *title, const char *what, int n, const Step *steps)
{
	snprintf(op.title, sizeof op.title, "%s", title);
	snprintf(busy, sizeof busy, "%s", what);
	op.n = n, op.at = op.waited = op.tries = 0, op.error[0] = op.told[0] = 0, op.undo = op.mend = op.back = NULL;
	memcpy(op.step, steps, (size_t)n * sizeof *steps);
	ui_redraw(win);
	op_run();
}

static void op_start(const char *title, const char *what, Step first, Step then)
{
	op_start_steps(title, what, then ? 2 : 1, (const Step[]){first, then});
}

/* whatever's mounted of the block and of the partitions on it: unmounted, one at a time */
static int st_unmount(void)
{
	const Block *t = ud_block(P.block);
	for (int i = 0; t && i < NB; i++)
		if (*B[i].mount && (&B[i] == t || (B[i].has_part && !strcmp(B[i].table, t->path))))
			return ud_unmount(B[i].path, op_done, (void *)1);
	return 1;
}

static int st_format(void) { return ud_format(P.block, P.fstype, P.label, P.quick, op_done, NULL); }
static int st_create(void) { return ud_create(P.table, P.offset, P.size, P.kind, P.fstype, P.label, op_done, NULL); }
static int st_delete(void) { return ud_delete(P.block, op_done, NULL); }
static int st_label(void) { return ud_set_label(P.block, P.label, op_done, NULL); }
static int st_part_resize(void) { return ud_part_resize(P.block, P.size, op_done, NULL); }
static int st_fs_shrink(void) { return ud_fs_resize(P.block, P.size, op_done, NULL); }
static int st_fs_fill(void) { return ud_fs_resize(P.block, 0, op_done, NULL); }
static int st_mount(void) { return ud_mount(P.block, op_done, NULL); }

/* (the file system's smaller by now: if its partition can't be made so too, it's given all of it again) */
static int st_shrunk(void)
{
	op.undo = st_fs_fill;
	return 1;
}

static int st_resized(void)
{
	op.undo = NULL;
	return 1;
}

static void rescanned(const char *error, void *arg)   /* (if it can't be, the size shown is the kernel's all the same) */
{
	(void)error;
	op_done(NULL, arg);
}

static int st_rescan(void) { return ud_rescan(P.block, rescanned, NULL); }

/* a file system is checked through (and mended) before it's resized unmounted: its own tools insist on it */
static void repaired(const char *error, void *arg)
{
	op_done(error && !*error ? _("The file system has errors that couldn't be repaired.") : error, arg);
}

static int st_repair(void) { return ud_repair(P.block, repaired, NULL); }

/* a volume the system is running from, or a disk with one: not to be touched */
static int in_use_by_system(const Block *t)
{
	for (int i = 0; t && i < NB; i++) {
		if (!is_system_mount(B[i].mount))
			continue;
		const Block *b = &B[i];
		for (int up = 0; b && up < 8; up++) {   /* (an unlocked volume: the encrypted one it's in, and that one's disk) */
			if (b == t || (b->has_part && !strcmp(b->table, t->path)))
				return 1;
			b = ud_block(b->crypto);
		}
	}
	return 0;
}

/* the plan is for this volume, or for a disk whose table it is */
static void plan_for(Plan *p, const Block *b)
{
	memset(p, 0, sizeof *p);
	snprintf(p->block, sizeof p->block, "%s", b->path);
	snprintf(p->drive, sizeof p->drive, "%s", b->drive);
	snprintf(p->uuid, sizeof p->uuid, "%s", b->uuid);
	snprintf(p->held, sizeof p->held, "%s", b->fstype);
	p->whole = b->size, p->start = b->offset;
}

/* a plan of its own for a question's answer: what's chosen or typed elsewhere meanwhile doesn't change what Yes is for */
static Plan *plan_copy(const Plan *p)
{
	Plan *c = malloc(sizeof *c);
	if (c)
		*c = *p;
	return c;
}

static int refuse_system(const Block *t, const char *title)
{
	if (!in_use_by_system(t))
		return 0;
	ui_message(title, _("The system is running from this volume: it can't be changed while it is."));
	return 1;
}

/* the plan's now what's being done; 0: something else is, or the volume isn't the one that was chosen any more */
static int plan_begin(const Plan *p, const char *title)
{
	if (*busy)
		return 0;
	ud_refresh();   /* (as it is this moment) */
	const Block *b = ud_block(p->block);
	if (!b || strcmp(b->drive, p->drive) || strcmp(b->uuid, p->uuid) || strcmp(b->fstype, p->held) || b->size != p->whole || b->offset != p->start) {
		ui_message(title, _("The operation couldn't be completed."));
		return 0;
	}
	P = *p;
	return 1;
}

/* ---------- a small dialog's frame: OK and Cancel, closed with the main window ---------- */

static UiWindow *dlg;
static void (*dlg_ok)(void);

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

static void dlg_ok_clicked(Widget *w)
{
	(void)w;
	if (dlg_ok)
		dlg_ok();
}

static UiWindow *dialog(const char *title, int w, int h, const char *ok, void (*on_ok)(void))
{
	if (dlg)
		ui_close(dlg);
	dlg = ui_window(title, w, h, 1);
	if (!dlg)
		return NULL;
	dlg->on_destroy = dlg_gone;
	dlg_ok = on_ok;
	Widget *o = ui_add(dlg, UI_BUTTON, w - 12 - 75 - 6 - 75, h - 35, 75, 23, ok);
	o->is_default = 1, o->on_change = dlg_ok_clicked;
	Widget *c = ui_add(dlg, UI_BUTTON, w - 12 - 75, h - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = ui_close_clicked;
	XSetTransientForHint(ui_display(), dlg->xwin, win->xwin);
	return dlg;
}

static const char *fs_ids[8], *fs_names[8];
static int nfs;
static Widget *d_fs, *d_label, *d_quick, *d_size, *d_slide, *d_gpt;

/* a size in MB: typed, slid to, or all there is with a click */
static uint64_t sz_min, sz_max;
enum { SLIDE = 1000 };   /* (the slider's in thousandths: a large disk has more megabytes than it has places) */

static void size_typed(Widget *w)
{
	uint64_t mb = strtoull(w->text, NULL, 10);
	mb = mb < sz_min ? sz_min : mb > sz_max ? sz_max : mb;
	d_slide->value = sz_max > sz_min ? (int)((double)(mb - sz_min) / (double)(sz_max - sz_min) * SLIDE + 0.5) : SLIDE;
	if (mb < sz_max && d_slide->value >= SLIDE)   /* (its end is the maximum alone: from just below it, it can be dragged there) */
		d_slide->value = SLIDE - 1;
	ui_redraw(w->win);
}

static void size_set(uint64_t mb)
{
	char t[32];
	snprintf(t, sizeof t, "%llu", (unsigned long long)mb);
	ui_set_text(d_size, t);
	ui_redraw(d_size->win);
}

static void size_slid(Widget *w)
{
	size_set(w->value >= SLIDE ? sz_max : sz_min + (uint64_t)((double)(sz_max - sz_min) * w->value / SLIDE));
}

static void size_most(Widget *w)
{
	size_set(sz_max);
	size_typed(d_size);
	w->win->focus = d_size;
}

static void size_row(UiWindow *uw, int y, const char *label, uint64_t min, uint64_t max, uint64_t now)
{
	char t[32], range[160];
	sz_min = min, sz_max = max;
	snprintf(t, sizeof t, "%llu", (unsigned long long)now);
	ui_add(uw, UI_LABEL, 12, y + 4, 150, 16, label);
	d_size = ui_add(uw, UI_EDIT, 166, y, 80, 21, t);
	d_size->on_change = size_typed;
	d_size->on_activate = dlg_ok_clicked;
	Widget *most = ui_add(uw, UI_BUTTON, 252, y - 1, 76, 23, _("Maximum"));
	most->on_change = size_most;
	most->disabled = min >= max;
	d_slide = ui_add(uw, UI_TRACKBAR, 12, y + 30, 316, 28, "");
	d_slide->max = SLIDE, d_slide->step = 1;
	d_slide->on_change = size_slid;
	d_slide->disabled = min >= max;
	size_typed(d_size);
	snprintf(range, sizeof range, _("From %llu to %llu MB"), (unsigned long long)min, (unsigned long long)max);
	ui_add(uw, UI_LABEL, 12, y + 62, 316, 16, range);
	uw->focus = d_size;
	d_size->all_selected = 1;
}

/* no file system to choose: the dialog's closed, and why is said */
static int no_fs(UiWindow *uw, const char *title)
{
	if (nfs > 0)
		return 0;
	ui_close(uw);
	ui_message(title, nfs < 0 ? _("The disk service (UDisks) isn't answering.")
	                          : _("No program that makes file systems is installed (e2fsprogs, dosfstools, exfatprogs, "
	                              "ntfs-3g...)."));
	return 1;
}

static Widget *fs_combo(UiWindow *uw, int x, int y, int w, const char *current)
{
	nfs = ud_fs_types(fs_ids, fs_names, 8);
	Widget *c = ui_add(uw, UI_COMBO, x, y, w, 21, "");
	ui_set_items(c, fs_names, nfs > 0 ? nfs : 0);
	c->value = nfs > 0 ? 0 : -1;
	for (int i = 0; i < nfs; i++)
		if (current && !strcmp(fs_ids[i], current))
			c->value = i;
	return c;
}

/* a label as the file system allows it, and a volume it can be on: said before anything's done, as the program that makes it
   would say so only once the partition's there. (UDisks runs FAT's in plain English: no accents) */
static int label_ok(const char *fstype, const char *label, const char *title)
{
	static const char fat_not[] = "\"*/:<>?\\|";
	int fat = !strcmp(fstype, "vfat");
	size_t max = fat || !strcmp(fstype, "exfat") ? 11 : !strcmp(fstype, "ext4") ? 16 : !strcmp(fstype, "ntfs") ? 32
	             : !strcmp(fstype, "xfs") ? 12 : 255, n = 0;
	int wide = !strcmp(fstype, "exfat") || !strcmp(fstype, "ntfs"), other = 0;   /* (counted in UTF-16, not in bytes) */
	for (const unsigned char *p = (const unsigned char *)label; *p; p++) {
		n += !wide || (*p & 0xc0) != 0x80;
		n += wide && *p >= 0xf0;
		other |= *p >= 0x80 || *p < 0x20;
	}
	char t[300];
	if (n > max)
		snprintf(t, sizeof t, _("The volume label is too long: this file system allows %d characters."), (int)max);
	else if (fat && (other || strpbrk(label, fat_not)))
		snprintf(t, sizeof t, _("A FAT32 volume label can't have accents or any of these characters: %s"), fat_not);
	else if (!strcmp(fstype, "xfs") && strchr(label, ' '))
		snprintf(t, sizeof t, "%s", _("An XFS volume label can't have spaces."));
	else
		return 1;
	ui_message(title, t);
	return 0;
}

static int room_ok(const char *fstype, uint64_t size, const char *title)
{
	int mb = !strcmp(fstype, "xfs") ? 300 : !strcmp(fstype, "btrfs") ? 110 : 0;
	if (size >= mb * MiB)
		return 1;
	char t[200];
	snprintf(t, sizeof t, _("The volume is too small: this file system needs %d MB or more."), mb);
	ui_message(title, t);
	return 0;
}

/* ----- Format ----- */

static void format_go(int yes, void *arg)
{
	Plan *p = arg;
	if (yes && p && plan_begin(p, _("Format"))) {
		char what[200];
		const Block *b = ud_block(P.block);
		snprintf(what, sizeof what, _("Formatting %s..."), b ? dev_name(b) : "");
		op_start(_("Format"), what, st_unmount, st_format);
	}
	free(p);
}

static void format_ok(void)
{
	if (d_fs->value < 0 || d_fs->value >= nfs)
		return;
	snprintf(D.fstype, sizeof D.fstype, "%s", fs_ids[d_fs->value]);
	snprintf(D.label, sizeof D.label, "%.128s", d_label->text);
	if (!label_ok(D.fstype, D.label, _("Format")) || !room_ok(D.fstype, D.whole, _("Format")))
		return;
	D.quick = d_quick->value;
	ui_close(dlg);
	ui_confirm(_("Format"), _("Formatting this volume erases ALL the data on it.\nAre you sure you want to format it?"),
	           "dialog-warning", _("Yes"), _("No"), format_go, plan_copy(&D));
}

static void cmd_format(void)
{
	const Block *b = sel_block();
	if (!b || *busy || refuse_system(b, _("Format")))
		return;
	plan_for(&D, b);
	char t[300], name[220];
	volume_name(b, name, sizeof name);
	snprintf(t, sizeof t, _("Format %s"), name);
	UiWindow *uw = dialog(t, 340, 170, _("OK"), format_ok);
	if (!uw)
		return;
	ui_add(uw, UI_LABEL, 12, 18, 110, 16, _("Volume label:"));
	d_label = ui_add(uw, UI_EDIT, 126, 14, 200, 21, b->label);
	ui_add(uw, UI_LABEL, 12, 48, 110, 16, _("File system:"));
	d_fs = fs_combo(uw, 126, 44, 200, b->fstype);
	d_quick = ui_add(uw, UI_CHECK, 126, 76, 200, 18, _("Perform a quick format"));
	d_quick->value = 1;
	if (no_fs(uw, _("Format")))
		return;
	uw->focus = d_label;
	ui_show(uw);
}

/* ----- New Partition ----- */

static uint64_t new_max;

/* the space at the end of a free region that isn't to be taken: the megabyte before a logical drive, with its record in it */
static uint64_t own_mb(int disk, int reg)
{
	const Disk *d = &disks[disk];
	return d->r[reg].kind == R_FREE_LOGICAL && reg + 1 < d->n && d->r[reg + 1].kind == R_LOGICAL ? MiB : 0;
}

static void create_ok(void)
{
	uint64_t mb = strtoull(d_size->text, NULL, 10);
	if (mb < 1 || mb > new_max / MiB) {
		char t[200];
		snprintf(t, sizeof t, _("Type a size between 1 and %llu MB."), (unsigned long long)(new_max / MiB));
		ui_message(_("New Partition"), t);
		return;
	}
	if (d_fs->value < 0 || d_fs->value >= nfs)
		return;
	snprintf(D.fstype, sizeof D.fstype, "%s", fs_ids[d_fs->value]);
	snprintf(D.label, sizeof D.label, "%.128s", d_label->text);
	if (!label_ok(D.fstype, D.label, _("New Partition")) || !room_ok(D.fstype, mb * MiB, _("New Partition")))
		return;
	D.size = mb * MiB == new_max / MiB * MiB ? new_max : mb * MiB;   /* (all of it: to the last byte) */
	if (*busy)
		return;
	ui_close(dlg);
	if (plan_begin(&D, _("New Partition")))
		op_start(_("New Partition"), _("Creating the partition..."), st_create, NULL);
}

static void cmd_new(void)
{
	const Span *r = sel_region();
	if (!r || r->block >= 0 || r->kind == R_RAW || *busy)
		return;
	const Block *disk = &B[disks[sel_disk].block];
	plan_for(&D, disk);
	snprintf(D.table, sizeof D.table, "%s", disk->path);
	D.offset = r->offset;
	new_max = r->size;
	if (r->kind == R_FREE_LOGICAL)   /* (without the megabytes before it and before the next, which are theirs) */
		D.offset += MiB, new_max -= MiB + own_mb(sel_disk, sel_reg);
	snprintf(D.kind, sizeof D.kind, "%s", strcmp(disk->table_type, "dos") ? "" : r->kind == R_FREE_LOGICAL ? "logical"
	                                                                                                       : "primary");
	UiWindow *uw = dialog(_("New Partition"), 340, 216, _("OK"), create_ok);
	if (!uw)
		return;
	size_row(uw, 14, _("Partition size in MB:"), 1, new_max / MiB, new_max / MiB);
	ui_add(uw, UI_LABEL, 12, 106, 150, 16, _("File system:"));
	d_fs = fs_combo(uw, 166, 102, 162, "ext4");
	ui_add(uw, UI_LABEL, 12, 136, 150, 16, _("Volume label:"));
	d_label = ui_add(uw, UI_EDIT, 166, 132, 162, 21, "");
	if (no_fs(uw, _("New Partition")))
		return;
	ui_show(uw);
}

/* ----- Delete ----- */

/* whether a partition is in use: mounted, or by swap, or something else is made of it (an unlocked volume, LVM) */
static int in_use(const Block *b)
{
	if (*b->mount)
		return 1;
	char p[200], l[600];
	snprintf(p, sizeof p, "/sys/class/block/%.100s/holders", path_name(b->device));
	DIR *d = opendir(p);
	int used = 0;
	for (struct dirent *e; d && !used && (e = readdir(d));)
		used = *e->d_name != '.';
	if (d)
		closedir(d);
	FILE *f = used ? NULL : fopen("/proc/swaps", "r");
	size_t n = strlen(b->device);
	while (f && !used && fgets(l, sizeof l, f))
		used = !strncmp(l, b->device, n) && l[n] == ' ';
	if (f)
		fclose(f);
	return used;
}

/* an MBR disk's logical drives are numbered in their order: with one gone, the ones after it are renumbered. The kernel can't do
   that with one that's in use: it would go on by the old numbers, and the next thing asked of one would be done to another */
static int refuse_renumber(const Block *b)
{
	for (int i = 0; b->number > 4 && i < NB; i++) {
		if (!B[i].has_part || strcmp(B[i].table, b->table) || B[i].number <= b->number || !in_use(&B[i]))
			continue;
		const Block *t = ud_block(b->table);
		if (!t || strcmp(t->table_type, "dos"))
			break;
		char s[600], name[220];
		volume_name(&B[i], name, sizeof name);
		snprintf(s, sizeof s, _("Unmount %s first: deleting this logical drive gives the ones after it other numbers, and that can't "
		                        "be done while one of them is in use."), name);
		ui_message(_("Delete Partition"), s);
		return 1;
	}
	return 0;
}

static void delete_go(int yes, void *arg)
{
	Plan *p = arg;
	if (yes && p && plan_begin(p, _("Delete Partition")) && !refuse_renumber(ud_block(P.block)))
		op_start(_("Delete Partition"), _("Deleting the partition..."), st_unmount, st_delete);
	free(p);
}

static void cmd_delete(void)
{
	const Block *b = sel_block();
	if (!b || !b->has_part || *busy || refuse_system(b, _("Delete Partition")) || refuse_renumber(b))
		return;
	Plan p;
	plan_for(&p, b);
	char t[400], name[220];
	volume_name(b, name, sizeof name);
	snprintf(t, sizeof t, _("All the data on %s will be lost.\nAre you sure you want to delete this partition?"), name);
	ui_confirm(_("Delete Partition"), t, "dialog-warning", _("Yes"), _("No"), delete_go, plan_copy(&p));
}

/* ----- Change Label ----- */

static void label_ok_clicked(void)
{
	snprintf(D.label, sizeof D.label, "%.128s", d_label->text);
	if (!label_ok(D.held, D.label, _("Change Label")) || *busy)
		return;
	ui_close(dlg);
	if (plan_begin(&D, _("Change Label")))
		op_start(_("Change Label"), _("Changing the label..."), st_label, NULL);
}

static void cmd_label(void)
{
	const Block *b = sel_block();
	if (!b || !b->has_fs || *busy)
		return;
	plan_for(&D, b);
	UiWindow *uw = dialog(_("Change Label"), 320, 110, _("OK"), label_ok_clicked);
	if (!uw)
		return;
	ui_add(uw, UI_LABEL, 12, 22, 100, 16, _("Volume label:"));
	d_label = ui_add(uw, UI_EDIT, 116, 18, 190, 21, b->label);
	d_label->on_activate = dlg_ok_clicked;
	d_label->all_selected = 1;
	uw->focus = d_label;
	ui_show(uw);
}

/* ----- Resize ----- */

static uint64_t rs_old, rs_max, rs_min;
static int rs_modes, rs_mounted;

static void resize_ok(void)
{
	uint64_t mb = strtoull(d_size->text, NULL, 10);
	uint64_t want = mb <= rs_max / MiB ? mb * MiB : 0;
	if (mb == rs_max / MiB)
		want = rs_max;
	if (!mb || mb > rs_max / MiB || want < rs_min || want > rs_max) {
		char t[200];
		snprintf(t, sizeof t, _("Type a size between %llu and %llu MB."), (unsigned long long)((rs_min + MiB - 1) / MiB),
		         (unsigned long long)(rs_max / MiB));
		ui_message(_("Resize"), t);
		return;
	}
	if (*busy)
		return;
	D.size = want;
	const Block *b = ud_block(D.block);
	/* smaller: the file system first, then its partition; bigger: the partition, then the file system to fill
	   it. A file system can shrink unmounted alone and grow mounted too (ext4), or do either only mounted (Btrfs):
	   it's unmounted or mounted for it where it must be, and put back as it was after. */
	int has_fs = b && b->has_fs, smaller = want < rs_old;
	int online = rs_modes & (smaller ? 4 : 8) && (rs_mounted || !(rs_modes & (smaller ? 1 : 2)));
	const char *what = _("Resizing the volume...");
	Step re = online == rs_mounted ? NULL : online ? st_unmount : st_mount;
	Step s[9];
	int n = 0;
	if (has_fs && !online)
		s[n++] = st_unmount, s[n++] = st_repair;
	else if (has_fs && !rs_mounted)
		s[n++] = st_mount;
	if (smaller) {
		if (has_fs)
			s[n++] = st_fs_shrink, s[n++] = st_shrunk;
		s[n++] = st_part_resize, s[n++] = st_resized, s[n++] = st_rescan;
	} else {   /* (the same size: only the file system, to fill a partition it was left smaller than) */
		if (want > rs_old)
			s[n++] = st_part_resize, s[n++] = st_rescan;
		if (has_fs)
			s[n++] = st_fs_fill;
	}
	if (!n) {
		ui_close(dlg);
		return;
	}
	/* (FAT made smaller is left marked as not checked; NTFS of another size, to be checked by Windows, and until it's been the
	   kernel doesn't mount it. ntfsresize looked through all of it first) */
	Step mend = has_fs && !online && (!strcmp(D.held, "vfat") || !strcmp(D.held, "ntfs")) ? st_repair : NULL;
	if (mend)
		s[n++] = mend;
	if (re && has_fs)
		s[n++] = re;
	ui_close(dlg);
	if (plan_begin(&D, _("Resize"))) {
		op_start_steps(_("Resize"), what, n, s);
		op.back = has_fs && op.n ? re : NULL;   /* (nothing's been answered yet) */
		op.mend = op.n ? mend : NULL;
	}
}

static void cmd_resize(void)
{
	const Block *b = sel_block();
	const Span *r = sel_region();
	if (!b || !r || !b->has_part || *busy)
		return;
	if (dlg)   /* (what follows is the new one's) */
		ui_close(dlg);
	/* (nothing here shrinks what isn't a file system of ours: an encrypted volume, LVM's. Its partition can only grow) */
	rs_modes = b->has_fs ? ud_can_resize(b->fstype) : *b->fstype || *b->usage ? 2 : 3;
	if (!rs_modes) {
		char t[300];
		snprintf(t, sizeof t, _("%s volumes can't be resized here (the program for it may not be installed)."), fs_name(b));
		ui_message(_("Resize"), t);
		return;
	}
	if (in_use_by_system(b))   /* (never unmounted: what it can do as it is) */
		rs_modes &= *b->mount ? 4 | 8 : 0;
	if (!rs_modes && refuse_system(b, _("Resize")))
		return;
	plan_for(&D, b);
	rs_old = r->size, rs_mounted = *b->mount != 0;
	/* (it can grow into the unallocated space right after it) */
	rs_max = r->size;
	const Disk *d = &disks[sel_disk];
	if (sel_reg + 1 < d->n && d->r[sel_reg + 1].block < 0 &&
	    (d->r[sel_reg + 1].kind == R_FREE_LOGICAL) == (r->kind == R_LOGICAL) && (rs_modes & (2 | 8)))
		rs_max = d->r[sel_reg + 1].offset + d->r[sel_reg + 1].size - r->offset - own_mb(sel_disk, sel_reg + 1);
	rs_min = MiB;
	struct statvfs v;
	if (*b->mount && statvfs(b->mount, &v) == 0)   /* (not smaller than what's on it, and some room to work) */
		rs_min = (uint64_t)(v.f_blocks - v.f_bfree) * v.f_frsize + 64 * MiB;
	if (!(rs_modes & (1 | 4)) || rs_min > rs_old)
		rs_min = rs_old;
	if (!strcmp(b->fstype, "btrfs") && rs_min < 256 * MiB)   /* (the kernel's own limit) */
		rs_min = 256 * MiB;
	if (rs_min > rs_max) {
		char t[200];
		snprintf(t, sizeof t, _("Btrfs volumes smaller than %d MB can't be resized."), 256);
		ui_message(_("Resize"), t);
		return;
	}
	if (rs_min == rs_max && !b->has_fs) {
		ui_message(_("Resize"), _("There's no unallocated space after this volume to grow into, and its file system "
		                          "can't be made smaller."));
		return;
	}
	char name[220], t[300];
	volume_name(b, name, sizeof name);
	snprintf(t, sizeof t, _("Resize %s"), name);
	UiWindow *uw = dialog(t, 340, 146, _("OK"), resize_ok);
	if (!uw)
		return;
	size_row(uw, 18, _("New size in MB:"), (rs_min + MiB - 1) / MiB, rs_max / MiB, rs_old / MiB);
	ui_show(uw);
}

/* ----- Initialize Disk: a new, empty partition table ----- */

static void init_go(int yes, void *arg)
{
	Plan *p = arg;
	if (yes && p && plan_begin(p, _("Initialize Disk")))
		op_start(_("Initialize Disk"), _("Writing the partition table..."), st_unmount, st_format);
	free(p);
}

static void init_ok(void)
{
	snprintf(D.fstype, sizeof D.fstype, "%s", d_gpt->value ? "gpt" : "dos");
	D.quick = 1;
	ui_close(dlg);
	const Block *b = ud_block(D.block);
	if (b && (b->has_table || *b->fstype))
		ui_confirm(_("Initialize Disk"),
		           _("A new partition table erases EVERYTHING on the disk: all its partitions and their data.\n"
		             "Are you sure you want to initialize it?"),
		           "dialog-warning", _("Yes"), _("No"), init_go, plan_copy(&D));
	else
		init_go(1, plan_copy(&D));
}

static void cmd_init(void)
{
	if (sel_disk < 0 || sel_disk >= ndisks || *busy)
		return;
	const Block *b = &B[disks[sel_disk].block];
	if (!b->size || refuse_system(b, _("Initialize Disk")))
		return;
	plan_for(&D, b);
	char t[100];
	snprintf(t, sizeof t, _("Initialize Disk %d"), sel_disk);
	UiWindow *uw = dialog(t, 380, 150, _("OK"), init_ok);
	if (!uw)
		return;
	ui_add(uw, UI_LABEL, 12, 14, 356, 16, _("Use this partition style for the disk:"));
	d_gpt = ui_add(uw, UI_RADIO, 24, 38, 340, 18, _("GPT (GUID Partition Table): for today's computers"));
	Widget *mbr = ui_add(uw, UI_RADIO, 24, 60, 340, 18, _("MBR (Master Boot Record): for older ones, up to 2 TB"));
	d_gpt->group = mbr->group = 1;
	d_gpt->value = 1;
	ui_show(uw);
}

/* ----- Check ----- */

static void check_repaired(const char *error, void *arg)
{
	(void)arg;
	busy[0] = 0;
	ud_refresh();
	if (!error)
		ui_message(_("Check Disk"), _("The errors were repaired."));
	else {
		char t[960], why[560];
		snprintf(t, sizeof t, "%s%s%s", _("The errors couldn't be repaired."), *error ? "\n\n" : "", gist(error, why, sizeof why));
		ui_message(_("Check Disk"), t);
	}
}

static void repair_go(int yes, void *arg)
{
	Plan *p = arg;
	int go = yes && p && plan_begin(p, _("Check Disk"));
	free(p);
	if (!go)
		return;
	snprintf(busy, sizeof busy, "%s", _("Repairing the file system..."));
	if (ud_repair(P.block, check_repaired, NULL) != 0)
		busy[0] = 0;
	ui_redraw(win);
}

static void check_done(const char *error, void *arg)
{
	(void)arg;
	busy[0] = 0;
	ui_redraw(win);
	if (!error)
		ui_message(_("Check Disk"), strcmp(P.held, "ntfs") ? _("No errors were found on the volume.")   /* (ntfsfix looks at little) */
		           : _("No errors were found, but only the basics of an NTFS volume can be checked here. To check all of it, run chkdsk in Windows."));
	else if (!*error)
		ui_confirm(_("Check Disk"), _("Errors were found on the volume.\nDo you want to repair them?"), "dialog-warning",
		           _("Yes"), _("No"), repair_go, plan_copy(&P));
	else {
		char t[960], why[560];
		snprintf(t, sizeof t, "%s\n\n%s", _("The volume couldn't be checked."), gist(error, why, sizeof why));
		ui_message(_("Check Disk"), t);
	}
}

static void cmd_check(void)
{
	const Block *b = sel_block();
	if (!b || !b->has_fs || *busy)
		return;
	if (*b->mount) {
		ui_message(_("Check Disk"), _("Unmount the volume first: a volume in use can't be checked."));
		return;
	}
	plan_for(&P, b);
	snprintf(busy, sizeof busy, _("Checking %s..."), dev_name(b));
	if (ud_check(P.block, check_done, NULL) != 0)
		busy[0] = 0;
	ui_redraw(win);
}

/* ----- the rest ----- */

static void simple_done(const char *error, void *arg)
{
	(void)arg;
	busy[0] = 0;
	ud_refresh();
	if (error) {
		char t[960], why[560];
		snprintf(t, sizeof t, "%s\n\n%s", _("The operation couldn't be completed."), gist(error, why, sizeof why));
		ui_message(_("Disk Management"), t);
	}
}

static void cmd_mount(int on)
{
	const Block *b = sel_block();
	if (!b || !b->has_fs || *busy)
		return;
	if (!on && refuse_system(b, _("Disk Management")))
		return;
	snprintf(busy, sizeof busy, on ? _("Mounting %s...") : _("Unmounting %s..."), dev_name(b));
	plan_for(&P, b);   /* (what it is, for the answer) */
	if ((on ? ud_mount : ud_unmount)(b->path, simple_done, NULL) != 0)
		busy[0] = 0;
	ui_redraw(win);
}

static void do_open(void)
{
	const Block *b = sel_block();
	if (!b || !*b->mount)
		return;
	sys_spawn((char *const[]){"deskpad-explorer", (char *)b->mount, NULL});
}

static void cmd_props(void)
{
	if (sel_disk < 0 || sel_disk >= ndisks)
		return;
	const Block *disk = &B[disks[sel_disk].block], *b = sel_block();
	const Drive *dr = ud_drive(disk->drive);
	char t[1200], sz[32], title[120];
	if (b) {
		char st[120];
		size_text(b->has_part ? b->psize : b->size, sz, sizeof sz);
		status_text(b, st, sizeof st);
		snprintf(title, sizeof title, _("%s Properties"), dev_name(b));
		snprintf(t, sizeof t, "%s\t%s\n%s\t%s\n%s\t%s\n%s\t%s (%llu %s)\n%s\t%s\n%s\t%.300s\n%s\t%s\n%s\t%s", _("Device:"),
		         b->device, _("Label:"), b->label, _("File system:"), fs_name(b), _("Capacity:"), sz,
		         (unsigned long long)(b->has_part ? b->psize : b->size), _("bytes"), _("Status:"), st, _("Mounted on:"),
		         *b->mount ? b->mount : _("(not mounted)"), _("UUID:"), b->uuid, _("Partition type:"), b->ptype);
	} else {
		size_text(disk->size, sz, sizeof sz);
		snprintf(title, sizeof title, _("Disk %d Properties"), sel_disk);
		snprintf(t, sizeof t, "%s\t%s\n%s\t%s %s\n%s\t%s\n%s\t%s\n%s\t%s (%llu %s)\n%s\t%s", _("Device:"), disk->device,
		         _("Model:"), dr ? dr->vendor : "", dr ? dr->model : "", _("Serial number:"), dr ? dr->serial : "",
		         _("Connection:"), dr ? dr->bus : "", _("Capacity:"), sz, (unsigned long long)disk->size, _("bytes"),
		         _("Partition style:"), !disk->has_table ? _("None") : !strcmp(disk->table_type, "gpt")
		                                                                 ? _("GPT (GUID Partition Table)")
		                                                                 : _("MBR (Master Boot Record)"));
	}
	for (char *p = t; *p; p++)   /* (the message box has no columns: a space after each name) */
		if (*p == '\t')
			*p = ' ';
	ui_message(title, t);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_REFRESH: ud_refresh(); break;
	case M_HEALTH: {
		const char *drive = sel_disk >= 0 && sel_disk < ndisks ? B[disks[sel_disk].block].drive : NULL;
		health_open(drive && ud_drive(drive) ? drive : NULL);
		break;
	}
	case M_EXIT: ui_quit(); break;
	case M_ABOUT: {
		char t[300];
		snprintf(t, sizeof t, _("Disk Management\nDeskpad %s\n\nPartitions, file systems and disk health, through UDisks."),
		         DESKPAD_VERSION);
		ui_message(_("About Disk Management"), t);
		break;
	}
	case M_OPEN: do_open(); break;
	case M_MOUNT: cmd_mount(1); break;
	case M_UNMOUNT: cmd_mount(0); break;
	case M_FORMAT: cmd_format(); break;
	case M_LABEL: cmd_label(); break;
	case M_RESIZE: cmd_resize(); break;
	case M_DELETE: cmd_delete(); break;
	case M_CHECK: cmd_check(); break;
	case M_PROPS: cmd_props(); break;
	case M_NEW: cmd_new(); break;
	case M_INIT: cmd_init(); break;
	}
}

/* what can be done with what's selected: for the Action menu and the right-click one alike */
static int selection_menu(UiMenuItem *m)
{
	int n = 0, b_ = *busy != 0;
	const Block *b = sel_block();
	const Span *r = sel_region();
	if (b) {
		int fs = b->has_fs, mounted = *b->mount != 0;
		m[n++] = (UiMenuItem){.label = _("Open"), .id = M_OPEN, .disabled = !mounted, .bold = 1};
		m[n++] = mounted ? (UiMenuItem){.label = _("Unmount"), .id = M_UNMOUNT, .disabled = b_}
		                 : (UiMenuItem){.label = _("Mount"), .id = M_MOUNT, .disabled = b_ || !fs};
		m[n++] = (UiMenuItem){.separator = 1};
		m[n++] = (UiMenuItem){.label = _("Format..."), .id = M_FORMAT, .disabled = b_};
		m[n++] = (UiMenuItem){.label = _("Change Label..."), .id = M_LABEL, .disabled = b_ || !fs};
		m[n++] = (UiMenuItem){.label = _("Resize..."), .id = M_RESIZE, .disabled = b_ || !b->has_part};
		m[n++] = (UiMenuItem){.label = _("Check for Errors"), .id = M_CHECK, .disabled = b_ || !fs};
		m[n++] = (UiMenuItem){.label = _("Delete Partition..."), .id = M_DELETE, .disabled = b_ || !b->has_part};
		m[n++] = (UiMenuItem){.separator = 1};
	} else if (r && r->kind != R_RAW) {
		m[n++] = (UiMenuItem){.label = _("New Partition..."), .id = M_NEW, .disabled = b_, .bold = 1};
		m[n++] = (UiMenuItem){.separator = 1};
	} else if (sel_disk >= 0) {
		const Block *disk = &B[disks[sel_disk].block];
		const Drive *dr = ud_drive(disk->drive);
		m[n++] = (UiMenuItem){.label = _("Initialize Disk..."), .id = M_INIT, .disabled = b_ || !disk->size || disk->ro};
		m[n++] = (UiMenuItem){.label = _("Health (S.M.A.R.T.)..."), .id = M_HEALTH, .disabled = !dr || !(dr->ata || dr->nvme)};
		m[n++] = (UiMenuItem){.separator = 1};
	}
	if (sel_disk >= 0)
		m[n++] = (UiMenuItem){.label = _("Properties"), .id = M_PROPS};
	return n;
}

static void context_menu(int x_root, int y_root)
{
	UiMenuItem m[14];
	int n = selection_menu(m);
	if (n)
		ui_menu(win, m, n, x_root, y_root, menu_chosen);
}

static void menubar_clicked(Widget *w)
{
	if (w->value == 0) {
		UiMenuItem m[20];
		int n = selection_menu(m);
		for (int i = 0; i < n; i++)
			m[i].bold = 0;
		if (n)
			m[n++] = (UiMenuItem){.separator = 1};
		m[n++] = (UiMenuItem){.label = _("Disk Health (S.M.A.R.T.)..."), .id = M_HEALTH};
		m[n++] = (UiMenuItem){.label = _("Refresh\tF5"), .id = M_REFRESH};
		m[n++] = (UiMenuItem){.separator = 1};
		m[n++] = (UiMenuItem){.label = _("Exit"), .id = M_EXIT};
		ui_menubar_open(w, m, n, menu_chosen);
	} else {
		UiMenuItem m[] = {{.label = _("About Disk Management"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
}

static void list_changed(Widget *w)
{
	int i = w->value;
	if (i >= 0 && i < nrows) {
		sel_disk = row_disk[i], sel_reg = row_reg[i];
		remember_sel();
		ui_damage(map);
	}
}

static void list_activated(Widget *w)
{
	list_changed(w);
	do_open();
}

static void list_context(Widget *w, int item, int x_root, int y_root)
{
	if (item < 0)
		return;
	w->value = item;
	list_changed(w);
	ui_redraw(win);
	context_menu(x_root, y_root);
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym == XK_F5) {
		ud_refresh();
		return 1;
	}
	return 0;
}

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h, top = (H - MENU_H - STATUS_H) * 2 / 5;
	ui_place(menubar, 0, 0, W, MENU_H);
	ui_place(list, 0, MENU_H, W, top);
	ui_place(map, 0, MENU_H + top + 3, W, H - MENU_H - top - 3 - STATUS_H);
	ui_place(status, 0, H - STATUS_H, W, STATUS_H);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-disks");
	if (ui_init()) {
		fprintf(stderr, "deskpad-disks: can't open the display\n");
		return 1;
	}
	win = ui_window(_("Disk Management"), 780, 520, 0);
	if (!win)
		return 1;
	ui_main_window(win);
	ui_window_icon_named(win, "drive-harddisk");
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("Action"), _("Help")};
	ui_set_items(menubar, menus, 2);
	menubar->on_change = menubar_clicked;
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	const char *const cols[] = {C_("disk", "Volume"), _("Layout"), _("Type"), _("File System"), _("Status"), _("Capacity"),
	                            _("Free Space"), _("% Free")};
	const int widths[] = {170, 70, 54, 84, 150, 78, 84, 60}, right[] = {0, 0, 0, 0, 0, 1, 1, 1};
	ui_list_columns(list, cols, widths, right, 8);
	list->on_change = list_changed;
	list->on_activate = list_activated;
	list->on_context = list_context;
	map = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	map->draw = draw_map;
	map->event = map_event;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	layout(win);
	int have = ud_init(changed) == 0;
	ui_show(win);
	if (have)
		changed();
	if (!have)
		ui_message(_("Disk Management"), _("The disk service (UDisks) isn't answering.\n\n"
		                                   "Disk Management needs the udisks2 package and its service running."));
	else if (argc > 1 && !strcmp(argv[1], "--health"))
		health_open(NULL);
	else if (argc > 2 && (!strcmp(argv[1], "--format") || !strcmp(argv[1], "--check")) && select_block(argv[2])) {
		if (argv[1][2] == 'f')   /* (as Explorer's Format... and Check Now: the volume chosen, its dialog open) */
			cmd_format();
		else
			cmd_check();
	}
	ui_run();
	return 0;
}
