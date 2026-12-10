/* Disk Health: a disk's S.M.A.R.T. as CrystalDiskInfo lays it out: the health and the temperature in two big
 * boxes, what the disk is beside them, its attributes under. UDisks says what the attributes mean (hours, sectors,
 * degrees); the raw values the disk itself gives, as CrystalDiskInfo shows them in hexadecimal, come from smartctl
 * (Raw Values: through pkexec deskpad-smart-helper, the disk being root's to ask). */
#define _GNU_SOURCE
#include "disks.h"
#include "../common/i18n.h"
#include "../common/job.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_ATTRS 96

static UiWindow *hw;
static Widget *h_disk, *h_health, *h_temp, *h_info, *h_list, *h_note;
static char h_paths[64][200];
static int h_n;
static char h_cur[200];
static AtaAttr attrs[MAX_ATTRS];
static int nattrs;
static NvmeSmart nv;
static int row_state[MAX_ATTRS];   /* (each attribute's: 1 good, 2 caution, 3 bad) */
static int updating;
/* smartctl's raw values: the drive they're of, and each attribute's (have: read for this drive) */
static char raw_drive[200];
static struct { int id; unsigned long long v; } raw_vals[MAX_ATTRS];
static int nraw, raw_have;
static Job *raw_job;
static Widget *h_raw;

static const RGB state_color[4] = {{128, 128, 128}, {0, 110, 220}, {230, 190, 0}, {210, 30, 30}};

/* an attribute that says the disk is wearing out when it's above zero: what CrystalDiskInfo calls Caution */
static int wear_attr(int id)
{
	return id == 5 || id == 196 || id == 197 || id == 198;
}

static int attr_state(const AtaAttr *a)
{
	if (a->threshold > 0 && a->value >= 0 && a->value <= a->threshold)
		return 3;
	if (wear_attr(a->id) && a->unit && a->pretty > 0)
		return 2;
	return 1;
}

/* the disk shown: 0 not known, 1 good, 2 caution, 3 bad; pct: its life left, where the disk says (else -1).
   CrystalDiskInfo's rules: bad when the disk says it's failing or an attribute is under its threshold, caution
   when sectors were reallocated or wait to be (an SSD: when little of its life or its spare is left) */
static int health_of(const Drive *d, int *pct)
{
	*pct = -1;
	if (!d)
		return 0;
	if (d->nvme) {
		if (!d->nv_updated)
			return 0;
		if (nv.ok)
			*pct = nv.percent_used >= 100 ? 0 : 100 - nv.percent_used;
		if (*d->nv_warning)
			return 3;
		if (nv.ok && (nv.percent_used >= 90 || nv.media_errors > 0 || (nv.spare_thresh && nv.avail_spare <= nv.spare_thresh)))
			return 2;
		return 1;
	}
	if (!d->ata || !d->smart_supported || !d->smart_enabled || !d->smart_updated)
		return 0;
	if (d->failing || d->nfailing > 0)
		return 3;
	if (d->bad_sectors > 0 || d->nfailed_past > 0)
		return 2;
	for (int i = 0; i < nattrs; i++)
		if (attr_state(&attrs[i]) == 2)
			return 2;
	return 1;
}

static const Drive *cur(void)
{
	return ud_drive(h_cur);
}

static int celsius(const Drive *d)   /* (-1000: not known) */
{
	double k = d->nvme ? d->nv_temp_k : d->temp_k;
	return k > 1 ? (int)(k - 273.15 + 0.5) : -1000;
}

static void draw_box(Widget *wd, Surface *s, const char *title, const char *big, const char *small, RGB c)
{
	BFont *f = ui_font(0), *fb = ui_font(1);
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	font_draw(f, s, wd->x + (wd->w - font_width(f, title, -1)) / 2, wd->y + font_ascent(f), C_TEXT, title, -1);
	int by = wd->y + font_height(f) + 4, bh = wd->h - font_height(f) - 4;
	fill(s->pm, wd->x, by, wd->w, bh, c);
	bevel(s->pm, wd->x, by, wd->w, bh, BEVEL_SUNKEN);
	RGB ink = c.r > 200 && c.g > 150 ? (RGB){0, 0, 0} : (RGB){255, 255, 255};
	int lines = small && *small ? 2 : 1, th = lines * (font_height(fb) + 2);
	int y = by + (bh - th) / 2 + font_ascent(fb);
	font_draw(fb, s, wd->x + (wd->w - font_width(fb, big, -1)) / 2, y, ink, big, -1);
	if (lines == 2)
		font_draw(fb, s, wd->x + (wd->w - font_width(fb, small, -1)) / 2, y + font_height(fb) + 2, ink, small, -1);
}

static void draw_health(Widget *wd, Surface *s)
{
	const Drive *d = cur();
	int pct = -1, st = health_of(d, &pct);
	const char *const words[4] = {_("Unknown"), _("Good"), _("Caution"), _("Bad")};
	char p[16] = "";
	if (pct >= 0)
		snprintf(p, sizeof p, "%d %%", pct);
	draw_box(wd, s, _("Health Status"), words[st], p, state_color[st]);
}

static void draw_temp(Widget *wd, Surface *s)
{
	const Drive *d = cur();
	int c = d ? celsius(d) : -1000;
	char t[32];
	if (c > -1000)
		snprintf(t, sizeof t, "%d \302\260C", c);
	else
		snprintf(t, sizeof t, "-- \302\260C");
	draw_box(wd, s, _("Temperature"), t, NULL, state_color[c <= -1000 ? 0 : c >= 60 ? 3 : c >= 50 ? 2 : 1]);
}

static void hours_text(uint64_t hours, char *out, size_t n)
{
	snprintf(out, n, P_("%llu hour", "%llu hours", (unsigned long)hours), (unsigned long long)hours);
}

/* NVMe counts data in units of 1000 512-byte blocks */
static void data_units(uint64_t units, char *out, size_t n)
{
	char num[32];
	double gb = (double)units * 512000.0 / 1e9;
	if (gb >= 1000)
		snprintf(out, n, "%s TB", i18n_number(num, sizeof num, gb / 1000.0, 2));
	else
		snprintf(out, n, "%s GB", i18n_number(num, sizeof num, gb, 0));
}

static void draw_info(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	const Drive *d = cur();
	if (!d)
		return;
	BFont *f = ui_font(0);
	char v[8][160] = {{0}};
	const char *k[8] = {_("Firmware"), _("Serial Number"), _("Interface"), _("Rotation Rate"), _("Power On Count"),
	                    _("Power On Hours"), _("Total Host Reads"), _("Total Host Writes")};
	snprintf(v[0], sizeof v[0], "%s", d->revision);
	snprintf(v[1], sizeof v[1], "%s", d->serial);
	if (d->nvme)
		snprintf(v[2], sizeof v[2], "NVM Express%s%s", *d->nv_rev ? " " : "", d->nv_rev);
	else
		snprintf(v[2], sizeof v[2], "%s%s", !strcmp(d->bus, "usb") ? "USB (" : "", "Serial ATA");
	if (!d->nvme && !strcmp(d->bus, "usb"))
		strncat(v[2], ")", sizeof v[2] - strlen(v[2]) - 1);
	if (d->rotation > 0)
		snprintf(v[3], sizeof v[3], "%d RPM", d->rotation);
	else
		snprintf(v[3], sizeof v[3], "%s", d->rotation == 0 || d->nvme ? "---- (SSD)" : "----");
	uint64_t count = 0, hours = d->nvme ? d->nv_hours : d->power_on_s / 3600;
	int have_count = 0;
	if (d->nvme && nv.ok) {
		count = nv.power_cycles, have_count = 1;
		data_units(nv.data_read, v[6], sizeof v[6]);
		data_units(nv.data_written, v[7], sizeof v[7]);
	}
	for (int i = 0; i < nattrs; i++) {
		if (attrs[i].id == 12 && attrs[i].unit)
			count = (uint64_t)attrs[i].pretty, have_count = 1;
		/* (241, 242: Total LBAs Written and Read, where the disk has them: 512-byte sectors) */
		if ((attrs[i].id == 241 || attrs[i].id == 242) && attrs[i].unit == 1 && attrs[i].pretty > 0) {
			char num[32];
			double gb = (double)attrs[i].pretty * 512.0 / 1e9;
			snprintf(v[attrs[i].id == 242 ? 6 : 7], sizeof v[0], "%s GB", i18n_number(num, sizeof num, gb, 0));
		}
	}
	if (have_count)
		snprintf(v[4], sizeof v[4], P_("%llu time", "%llu times", (unsigned long)count), (unsigned long long)count);
	if (d->nvme ? d->nv_updated != 0 : d->smart_updated != 0)
		hours_text(hours, v[5], sizeof v[5]);
	/* two columns of four, each a name and its value in a sunken field */
	int colw = wd->w / 2, lh = wd->h / 4;
	for (int i = 0; i < 8; i++) {
		int x = wd->x + (i / 4) * colw, y = wd->y + (i % 4) * lh, kw = 112;
		font_draw_fit(f, s, x + 4, y + (lh - font_height(f)) / 2 + font_ascent(f), kw - 6, C_TEXT, k[i]);
		fill(s->pm, x + kw, y + 2, colw - kw - 6, lh - 4, C_WINDOW);
		bevel(s->pm, x + kw, y + 2, colw - kw - 6, lh - 4, BEVEL_SUNKEN);
		font_draw_fit(f, s, x + kw + 5, y + (lh - font_height(f)) / 2 + font_ascent(f), colw - kw - 16, C_TEXT,
		              *v[i] ? v[i] : "----");
	}
}

/* "reallocated-sector-count" as "Reallocated Sector Count" */
static void pretty_name(const char *id, char *out, size_t n)
{
	size_t k = 0;
	int up = 1;
	for (const char *p = id; *p && k + 1 < n; p++) {
		if (*p == '-' || *p == '_') {
			out[k++] = ' ';
			up = 1;
		} else {
			out[k++] = up ? (char)toupper((unsigned char)*p) : *p;
			up = 0;
		}
	}
	out[k] = 0;
	/* (the abbreviations among its words, as they're written) */
	static const char *const abbr[][2] = {{"Udma", "UDMA"}, {"Crc", "CRC"}, {"Lbas", "LBAs"}, {"Ecc", "ECC"},
	                                      {"Por", "POR"}, {"Ssd", "SSD"}, {"Ata", "ATA"}, {"Sata", "SATA"}};
	for (size_t i = 0; i < sizeof abbr / sizeof *abbr; i++) {
		size_t l = strlen(abbr[i][0]);
		for (char *p = out; (p = strstr(p, abbr[i][0])); p += l)
			if ((p == out || p[-1] == ' ') && (!p[l] || p[l] == ' '))
				memcpy(p, abbr[i][1], l);
	}
}

static void raw_text(const AtaAttr *a, char *out, size_t n)
{
	switch (a->unit) {
	case 1: snprintf(out, n, "%lld", a->pretty); break;
	case 2:   /* milliseconds */
		if (a->pretty >= 3600000)
			snprintf(out, n, "%lld h", a->pretty / 3600000);
		else if (a->pretty >= 1000)
			snprintf(out, n, "%lld s", a->pretty / 1000);
		else
			snprintf(out, n, "%lld ms", a->pretty);
		break;
	case 3: snprintf(out, n, P_("%lld sector", "%lld sectors", (unsigned long)a->pretty), a->pretty); break;
	case 4: snprintf(out, n, "%lld \302\260C", (a->pretty - 273150 + 500) / 1000); break;
	default: snprintf(out, n, "-");
	}
}

/* the name's column: the state's dot, then the name */
static int draw_cell(Widget *wd, Surface *s, int item, int col, int x, int y, int w, int h)
{
	if (col != 1 || item < 0 || item >= MAX_ATTRS)
		return 0;
	RGB c = state_color[row_state[item] & 3];
	int cy = y + h / 2;
	for (int dy = -4; dy <= 4; dy++) {   /* (a filled circle, a row at a time) */
		int half = dy == -4 || dy == 4 ? 2 : dy == -3 || dy == 3 ? 3 : 4;
		line(s->pm, x + 10 - half, cy + dy, x + 10 + half, cy + dy, c);
	}
	const char *t = wd->items[item];
	t += strcspn(t, "\t");
	if (*t)
		t++;
	char name[96];
	snprintf(name, sizeof name, "%.*s", (int)strcspn(t, "\t"), t);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, x + 20, y + (h - font_height(f)) / 2 + font_ascent(f), w - 24, C_TEXT, name);
	return 1;
}

static void show(void)
{
	const Drive *d = cur();
	char *items[MAX_ATTRS] = {0};
	int n = 0;
	nattrs = 0;
	memset(&nv, 0, sizeof nv);
	char note[300] = "";
	if (d && d->nvme) {
		const char *const cols[] = {_("ID"), _("Attribute Name"), _("Raw Values")};
		const int widths[] = {56, 330, 180}, right[] = {0, 0, 1};
		ui_list_columns(h_list, cols, widths, right, 3);
		if (d->nv_updated && ud_nvme_attrs(d, &nv) == 0) {
			const struct { const char *name; uint64_t v; int state; } rows[] = {
			    {_("Critical Warning"), *d->nv_warning != 0, *d->nv_warning ? 3 : 1},
			    {_("Composite Temperature"), (uint64_t)(d->nv_temp_k > 0 ? d->nv_temp_k - 273 : 0), 1},
			    {_("Available Spare"), (uint64_t)nv.avail_spare, nv.spare_thresh && nv.avail_spare <= nv.spare_thresh ? 3 : 1},
			    {_("Available Spare Threshold"), (uint64_t)nv.spare_thresh, 1},
			    {_("Percentage Used"), (uint64_t)nv.percent_used, nv.percent_used >= 90 ? 2 : 1},
			    {_("Data Units Read"), nv.data_read, 1},
			    {_("Data Units Written"), nv.data_written, 1},
			    {_("Controller Busy Time"), nv.busy_time, 1},
			    {_("Power Cycles"), nv.power_cycles, 1},
			    {_("Power On Hours"), d->nv_hours, 1},
			    {_("Unsafe Shutdowns"), nv.unsafe_shutdowns, 1},
			    {_("Media and Data Integrity Errors"), nv.media_errors, nv.media_errors ? 2 : 1},
			    {_("Number of Error Information Log Entries"), nv.err_log_entries, 1},
			    {_("Warning Composite Temperature Time"), nv.warning_temp_time, 1},
			    {_("Critical Composite Temperature Time"), nv.critical_temp_time, 1},
			};
			for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
				row_state[n] = rows[i].state;
				if (asprintf(&items[n], "%02X\t%s\t%llu", (unsigned)(i + 1), rows[i].name, (unsigned long long)rows[i].v) >= 0)
					n++;
			}
			if (*d->nv_warning)
				snprintf(note, sizeof note, _("The disk warns of: %s"), d->nv_warning);
		}
	} else if (d) {
		const char *const cols[] = {_("ID"), _("Attribute Name"), _("Current"), _("Worst"), _("Threshold"),
		                            _("Raw Values")};
		const int widths[] = {56, 226, 62, 62, 80, 100}, right[] = {0, 0, 1, 1, 1, 1};
		ui_list_columns(h_list, cols, widths, right, 6);
		int got = d->smart_supported && d->smart_enabled ? ud_ata_attrs(d, attrs, MAX_ATTRS) : 0;
		nattrs = got > 0 ? got : 0;
		int have = raw_have && !strcmp(raw_drive, d->path);
		for (int i = 0; i < nattrs; i++) {
			char name[80], raw[48];
			pretty_name(attrs[i].name, name, sizeof name);
			raw_text(&attrs[i], raw, sizeof raw);
			for (int k = 0; have && k < nraw; k++)   /* (the disk's own number, as CrystalDiskInfo shows it) */
				if (raw_vals[k].id == attrs[i].id)
					snprintf(raw, sizeof raw, "%012llX", raw_vals[k].v);
			row_state[n] = attr_state(&attrs[i]);
			if (asprintf(&items[n], "%02X\t%s\t%d\t%d\t%d\t%s", attrs[i].id, name, attrs[i].value, attrs[i].worst,
			             attrs[i].threshold, raw) >= 0)
				n++;
		}
		if (!d->smart_supported)
			snprintf(note, sizeof note, "%s", _("This disk doesn't report its health (no S.M.A.R.T.)."));
		else if (!d->smart_enabled)
			snprintf(note, sizeof note, "%s", _("S.M.A.R.T. is turned off on this disk."));
	}
	if (d && !*note) {
		uint64_t when = d->nvme ? d->nv_updated : d->smart_updated;
		if (updating)
			snprintf(note, sizeof note, "%s", _("Reading the disk's health..."));
		else if (when) {
			char ts[64];
			time_t t = (time_t)when;
			struct tm tm;
			localtime_r(&t, &tm);
			strftime(ts, sizeof ts, "%x %X", &tm);
			snprintf(note, sizeof note, _("Last read: %s"), ts);
		} else
			snprintf(note, sizeof note, "%s", _("The disk's health hasn't been read yet."));
	}
	if (h_raw)   /* (an ATA disk's raw values: smartctl's, when it's there) */
		h_raw->disabled = !d || d->nvme || !nattrs || raw_job != NULL;
	ui_set_items(h_list, (const char *const *)items, n);
	for (int i = 0; i < n; i++)
		free(items[i]);
	h_list->value = -1;
	ui_set_text(h_note, note);
	ui_redraw(hw);
}

static void updated(const char *error, void *arg)
{
	(void)arg;
	updating = 0;
	if (!hw)
		return;
	ud_refresh();   /* (shown again from there: health_changed) */
	if (error) {
		char t[600];
		snprintf(t, sizeof t, "%s\n\n%.400s", _("The disk's health couldn't be read."), error);
		ui_set_text(h_note, t);
		ui_redraw(hw);
	}
}

static void update(void)
{
	const Drive *d = cur();
	if (!d || updating || (d->ata && !d->nvme && !(d->smart_supported && d->smart_enabled)))
		return;
	updating = ud_smart_update(d, updated, NULL) == 0;
}

static void fill_disks(void)
{
	const Drive *all;
	int n = ud_drives(&all), pick = -1;
	char *names[64] = {0};
	h_n = 0;
	for (int i = 0; i < n && h_n < 64; i++) {
		if (!all[i].ata && !all[i].nvme)
			continue;
		char sz[32], num[24] = "";
		const Block *b;
		int nb = ud_blocks(&b);
		for (int k = 0; k < nb; k++)   /* (its "Disk N", as the main window numbers them) */
			if (!b[k].has_part && !strcmp(b[k].drive, all[i].path) && disk_number(b[k].path) >= 0)
				snprintf(num, sizeof num, _("Disk %d"), disk_number(b[k].path));
		size_text(all[i].size, sz, sizeof sz);
		if (asprintf(&names[h_n], "%s%s%s%s%s  %s", num, *num ? ": " : "", all[i].vendor, *all[i].vendor ? " " : "",
		             all[i].model, sz) < 0)
			continue;
		snprintf(h_paths[h_n], sizeof h_paths[h_n], "%s", all[i].path);
		if (!strcmp(all[i].path, h_cur))
			pick = h_n;
		h_n++;
	}
	if (pick < 0 && h_n) {
		pick = 0;
		snprintf(h_cur, sizeof h_cur, "%s", h_paths[0]);
	}
	ui_set_items(h_disk, (const char *const *)names, h_n);
	h_disk->value = pick;
	for (int i = 0; i < h_n; i++)
		free(names[i]);
}

void health_changed(void)
{
	if (!hw)
		return;
	fill_disks();
	show();
}

static void disk_chosen(Widget *w)
{
	if (w->value < 0 || w->value >= h_n)
		return;
	snprintf(h_cur, sizeof h_cur, "%s", h_paths[w->value]);
	show();
	update();
}

/* smartctl's JSON: each attribute of the table's id, and its raw value ("raw": {"value": N}) */
static void raw_parse(const char *out)
{
	nraw = 0;
	const char *p = strstr(out, "\"ata_smart_attributes\"");
	while (p && nraw < MAX_ATTRS && (p = strstr(p, "\"id\":"))) {
		int id = atoi(p + 5);
		const char *next = strstr(p + 5, "\"id\":"), *r = strstr(p, "\"raw\":");
		if (r && (!next || r < next)) {
			const char *v = strstr(r, "\"value\":");
			if (v && (!next || v < next)) {
				raw_vals[nraw].id = id;
				raw_vals[nraw++].v = strtoull(v + 8, NULL, 10);
			}
		}
		p = next;
	}
}

static void raw_read(int ok, const char *out, void *arg)
{
	(void)arg;
	int status = job_status(raw_job), cancelled = job_cancelled(raw_job);
	raw_job = NULL;
	if (!hw || cancelled)
		return;
	if (ok)
		raw_parse(out);
	if (!ok || !nraw) {
		char t[700];
		if (status == 126 || status == 127)
			snprintf(t, sizeof t, "%s", _("The raw values weren't read: that needs an administrator's password."));
		else if (strstr(out, "isn't installed"))
			snprintf(t, sizeof t, "%s", _("The raw values are read by smartctl. Install the smartmontools package."));
		else
			snprintf(t, sizeof t, "%s\n\n%.400s", _("The raw values couldn't be read."), out);
		ui_message(_("Disk Health"), t);
	} else
		raw_have = 1;
	show();
}

static void raw_clicked(Widget *w)
{
	(void)w;
	const Drive *d = cur();
	if (!d || raw_job)
		return;
	const Block *b;
	int nb = ud_blocks(&b);
	const char *dev = NULL;
	for (int i = 0; i < nb && !dev; i++)   /* (the whole disk's device) */
		if (!strcmp(b[i].drive, d->path) && !b[i].has_part)
			dev = b[i].device;
	if (!dev)
		return;
	const char *dir = getenv("DESKPAD_HELPER_DIR");
	char h[PATH_MAX];
	snprintf(h, sizeof h, "%s/deskpad-smart-helper", dir && *dir ? dir : DESKPAD_LIBDIR);
	char **argv = calloc(5, sizeof *argv);
	int k = 0;
	if (argv && geteuid() != 0)
		argv[k++] = strdup("pkexec");
	if (argv) {
		argv[k++] = strdup(h), argv[k++] = strdup("attrs"), argv[k++] = strdup(dev);
		for (int i = 0; i < k; i++)
			if (!argv[i]) {
				argv_free(argv);
				argv = NULL;
				break;
			}
	}
	snprintf(raw_drive, sizeof raw_drive, "%s", d->path);
	raw_have = 0;
	raw_job = job_run(argv, "/", NULL, 1, NULL, raw_read, NULL);
	show();
}

static void refresh_clicked(Widget *w)
{
	(void)w;
	update();
	const Drive *d = cur();
	if (raw_have && d && !strcmp(raw_drive, d->path))   /* (shown: read anew too, not left as they were) */
		raw_clicked(NULL);
	else
		show();
}

static void close_clicked(Widget *w)
{
	(void)w;
	ui_close(hw);
}

static void gone(UiWindow *uw)
{
	(void)uw;
	hw = NULL;
	h_raw = NULL;
	if (raw_job)
		job_cancel(raw_job);
}

void health_open(const char *drive_path)
{
	if (drive_path)
		snprintf(h_cur, sizeof h_cur, "%s", drive_path);
	if (hw) {
		XRaiseWindow(ui_display(), hw->xwin);
		health_changed();
		update();
		return;
	}
	int W = 640, H = 500;
	hw = ui_window(_("Disk Health"), W, H, 1);
	if (!hw)
		return;
	hw->on_destroy = gone;
	ui_add(hw, UI_LABEL, 12, 16, 40, 16, _("Disk:"));
	h_disk = ui_add(hw, UI_COMBO, 56, 12, W - 68, 21, "");
	h_disk->on_change = disk_chosen;
	h_health = ui_add(hw, UI_CUSTOM, 12, 44, 120, 62, "");
	h_health->draw = draw_health;
	h_temp = ui_add(hw, UI_CUSTOM, 12, 112, 120, 62, "");
	h_temp->draw = draw_temp;
	h_info = ui_add(hw, UI_CUSTOM, 144, 50, W - 156, 124, "");
	h_info->draw = draw_info;
	h_list = ui_add(hw, UI_LIST, 12, 184, W - 24, H - 184 - 70, "");
	h_list->view = UI_VIEW_DETAILS;
	h_list->full_row = 1;
	h_list->draw_cell = draw_cell;
	h_note = ui_add(hw, UI_LABEL, 12, H - 62, W - 24 - 300, 50, "");
	h_raw = ui_add(hw, UI_BUTTON, W - 12 - 75 - 6 - 75 - 6 - 120, H - 35, 120, 23, _("Raw Values"));
	h_raw->on_change = raw_clicked;
	Widget *r = ui_add(hw, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("Refresh"));
	r->on_change = refresh_clicked;
	Widget *c = ui_add(hw, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->on_change = close_clicked;
	c->is_cancel = c->is_default = 1;
	fill_disks();
	if (!h_n) {
		ui_close(hw);
		ui_message(_("Disk Health"), _("None of the disks here reports its health (S.M.A.R.T.)."));
		return;
	}
	if (main_window())
		XSetTransientForHint(ui_display(), hw->xwin, main_window()->xwin);
	show();
	ui_show(hw);
	update();
}
