/* The Performance tab: a column of what's measured (the processors, memory, each disk, network adapter and
 * graphics card), each with a little graph, and the one picked in full: its history on green-on-black graphs, as
 * Windows 2000 drew them, and its numbers in group boxes underneath. */
#define _GNU_SOURCE
#include "taskmgr.h"
#include "input.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIDE_W 176
#define ENTRY_H 50
#define ROW_H 15

int cpu_per_core;
unsigned graph_tick;
static Widget *side, *detail;
static int picked, side_scroll;
static BFont *title_font;

static const RGB G_BACK = {0, 0, 0}, G_GRID = {0, 128, 64}, G_LINE = {0, 255, 0}, G_LINE2 = {255, 255, 0};

/* ---------- the sections ---------- */

enum { K_CPU, K_MEM, K_DISK, K_NET, K_GPU };
typedef struct {
	int kind, i;
} Section;

static int sections(Section *out, int max)
{
	int n = 0;
	out[n++] = (Section){K_CPU, 0};
	out[n++] = (Section){K_MEM, 0};
	for (int i = 0; i < st.ndisk && n < max; i++)
		out[n++] = (Section){K_DISK, i};
	for (int i = 0; i < st.nnet && n < max; i++)
		out[n++] = (Section){K_NET, i};
	for (int i = 0; i < st.ngpu && n < max; i++)
		out[n++] = (Section){K_GPU, i};
	return n;
}

static int picked_kind;           /* (and what it is: disks and adapters come and go, and the ones after them move) */
static int picked_i;              /* (a graphics card: they stay) */
static char picked_name[32];

static int is_picked(const Section *s)
{
	return s->kind == picked_kind && (s->kind == K_DISK ? !strcmp(st.disk[s->i].name, picked_name) :
	                                  s->kind == K_NET  ? !strcmp(st.net[s->i].name, picked_name) : s->i == picked_i);
}

static void remember_picked(void)
{
	Section sec[64];
	if (picked < sections(sec, 64)) {
		const Section *s = &sec[picked];
		picked_kind = s->kind, picked_i = s->i;
		snprintf(picked_name, sizeof picked_name, "%s", s->kind == K_DISK ? st.disk[s->i].name : s->kind == K_NET ? st.net[s->i].name : "");
	}
}

/* the one picked found again where it is now (gone: what's come to its place is) */
static void follow_picked(void)
{
	Section sec[64];
	int n = sections(sec, 64), at = -1;
	for (int i = 0; i < n && at < 0; i++)
		if (is_picked(&sec[i]))
			at = i;
	picked = at >= 0 ? at : picked < n ? picked : n - 1;
	remember_picked();
}

static const char *net_kind(const NetIf *n)
{
	return n->wireless ? _("Wi-Fi") : n->vpn ? _("VPN") : _("Ethernet");
}

static void section_title(const Section *s, char *out, size_t n)
{
	switch (s->kind) {
	case K_CPU: snprintf(out, n, "%s", _("CPU")); break;
	case K_MEM: snprintf(out, n, "%s", _("Memory")); break;
	case K_DISK: snprintf(out, n, _("Disk %d (%s)"), s->i, st.disk[s->i].name); break;
	case K_NET: snprintf(out, n, "%s (%s)", net_kind(&st.net[s->i]), st.net[s->i].name); break;
	default: snprintf(out, n, _("GPU %d"), s->i); break;
	}
}

/* "3.5 / 16.0 GB": the unit once when both have it */
static void size_pair(char *out, size_t n, double used, double total)
{
	char u[48], t[48];
	size_text(u, sizeof u, used);
	size_text(t, sizeof t, total);
	const char *su = strrchr(u, ' '), *stt = strrchr(t, ' ');
	if (su && stt && !strcmp(su, stt))
		snprintf(out, n, "%.*s / %s", (int)(su - u), u, t);
	else
		snprintf(out, n, "%s / %s", u, t);
}

static void ghz_text(char *out, size_t n, double mhz)
{
	char t[32];
	snprintf(out, n, "%s GHz", i18n_number(t, sizeof t, mhz / 1000, 2));
}

/* the two lines under a section's name in the column */
static void section_lines(const Section *s, char *l1, char *l2, size_t n)
{
	char a[48], b[48];
	*l2 = 0;
	switch (s->kind) {
	case K_CPU:
		if (st.cpu.mhz > 0)
			ghz_text(a, sizeof a, st.cpu.mhz), snprintf(l1, n, "%.0f%%  %s", st.cpu.total, a);
		else
			snprintf(l1, n, "%.0f%%", st.cpu.total);
		break;
	case K_MEM: {
		const Mem *m = &st.mem;
		size_pair(l1, n, (double)(m->total - m->avail), (double)m->total);
		snprintf(l2, n, "(%.0f%%)", m->total ? 100.0 * (double)(m->total - m->avail) / (double)m->total : 0);
		break;
	}
	case K_DISK: {
		const Disk *d = &st.disk[s->i];
		snprintf(l1, n, "%s", d->removable ? _("Removable") : d->rotational ? _("HDD") : d->nvme ? _("SSD (NVMe)") : _("SSD"));
		snprintf(l2, n, "%.0f%%", d->active);
		break;
	}
	case K_NET: {
		const NetIf *t = &st.net[s->i];
		if (!t->up) {
			snprintf(l1, n, "%s", _("Not connected"));
			break;
		}
		if (*t->ssid)
			snprintf(l1, n, "%s", t->ssid);
		rate_text(a, sizeof a, t->txbps);
		rate_text(b, sizeof b, t->rxbps);
		snprintf(*t->ssid ? l2 : l1, n, _("S: %s  R: %s"), a, b);
		break;
	}
	default: {
		const Gpu *g = &st.gpu[s->i];
		snprintf(l1, n, "%s", g->name);
		if (g->util >= 0)
			snprintf(l2, n, "%.0f%%", g->util);
		if (g->temp_mc != INT32_MIN) {
			size_t u = strlen(l2);
			snprintf(l2 + u, n - u, "%s%d °C", u ? "  " : "", g->temp_mc / 1000);
		}
		break;
	}
	}
}

static const Hist *section_hist(const Section *s, const Hist **second)
{
	*second = NULL;
	switch (s->kind) {
	case K_CPU: return &st.cpu.total_h;
	case K_MEM: return &st.mem.used_h;
	case K_DISK: return &st.disk[s->i].act_h;
	case K_NET: *second = &st.net[s->i].tx_h; return &st.net[s->i].rx_h;
	default: return &st.gpu[s->i].util_h;
	}
}

/* a rate graph's top: 1, 2 or 5 times a power of ten above what it shows (at least `floor`) */
static float nice_top(float v, float floor)
{
	if (v < floor)
		v = floor;
	float p = powf(10, floorf(log10f(v)));
	return v <= p ? p : v <= 2 * p ? 2 * p : v <= 5 * p ? 5 * p : 10 * p;
}

/* ---------- drawing ---------- */

void graph_draw(Surface *s, int x, int y, int w, int h, const Hist *a, const Hist *b, float top, int grid)
{
	Pixmap pm = s->pm;
	Display *d = draw_display();
	bevel(pm, x, y, w, h, BEVEL_SUNKEN);
	int ix = x + 2, iy = y + 2, iw = w - 4, ih = h - 4;
	if (iw < 4 || ih < 4)
		return;
	draw_upright_begin(s, ix, iy, iw, ih);
	fill(pm, ix, iy, iw, ih, G_BACK);
	float dx = (float)(iw - 1) / (HIST - 1);
	if (grid) {   /* (the squares scroll left with the samples, as Windows' did) */
		int cell = 12, off = (int)fmodf(graph_tick * dx, (float)cell);
		for (int gy = iy + ih - 1 - cell; gy > iy; gy -= cell)
			line(pm, ix, gy, ix + iw - 1, gy, G_GRID);
		for (int gx = ix + iw - 1 - (cell - off) % cell; gx >= ix; gx -= cell)
			line(pm, gx, iy, gx, iy + ih - 1, G_GRID);
	}
	if (top <= 0)
		top = 1;
	const Hist *series[2] = {b, a};   /* (the first on top) */
	RGB col[2] = {G_LINE2, G_LINE};
	for (int k = 0; k < 2; k++) {
		const Hist *hs = series[k];
		if (!hs || hs->n < 1)
			continue;
		XPoint pts[HIST];
		for (int i = 0; i < hs->n; i++) {
			float v = hist_at(hs, i) / top;
			v = v < 0 ? 0 : v > 1 ? 1 : v;
			pts[i].x = (short)(ix + iw - 1 - (int)lroundf((float)(hs->n - 1 - i) * dx));
			pts[i].y = (short)(iy + ih - 1 - (int)lroundf(v * (float)(ih - 1)));
		}
		XSetForeground(d, draw_gc(), pixel(col[k]));
		if (hs->n == 1)
			dpoint(pm, draw_gc(), pts[0].x, pts[0].y);
		else
			dpoly(pm, draw_gc(), pts, hs->n, 0);
	}
	draw_upright(s, ix, iy, iw, ih);   /* (time runs left to right, the newest at the right, in a window laid out
	                                      right to left too) */
}

static int text_w(const char *t)
{
	return font_width(ui_font(0), t, -1);
}

static void text(Surface *s, int x, int y, RGB c, const char *t)
{
	font_draw(ui_font(0), s, x, y + font_ascent(ui_font(0)), c, t, -1);
}

static void draw_side(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	Section sec[64];
	int n = sections(sec, 64);
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	BFont *bold = ui_font(1);
	for (int i = 0; i < n; i++) {
		int ey = w->y + 2 + i * ENTRY_H - side_scroll;
		if (ey + ENTRY_H < w->y || ey > w->y + w->h)
			continue;
		int sel = i == picked;
		if (sel)
			fill(pm, w->x + 2, ey, w->w - 4, ENTRY_H, C_SELECT);
		const Hist *b, *a = section_hist(&sec[i], &b);
		float top = 100;
		if (sec[i].kind == K_NET) {
			float m = hist_max(a), m2 = hist_max(b);
			top = nice_top(m > m2 ? m : m2, 10e3f);
		}
		graph_draw(s, w->x + 6, ey + 5, 58, ENTRY_H - 10, a, b, top, 0);
		char t[160], l1[160], l2[160];
		section_title(&sec[i], t, sizeof t);
		section_lines(&sec[i], l1, l2, sizeof l1);
		RGB tc = sel ? C_SELTEXT : C_TEXT, gc = sel ? C_SELTEXT : C_GRAYTEXT;
		int tx = w->x + 70, room = w->w - 76, lh = font_height(ui_font(0));
		font_draw_fit(bold, s, tx, ey + 6 + font_ascent(bold), room, tc, t);
		font_draw_fit(ui_font(0), s, tx, ey + 6 + lh + font_ascent(ui_font(0)), room, gc, l1);
		font_draw_fit(ui_font(0), s, tx, ey + 6 + 2 * lh + font_ascent(ui_font(0)), room, gc, l2);
	}
	draw_unclip(s);
}

/* a Windows group box with label/value rows, the values set to the right */
typedef struct {
	const char *label;
	char value[160];
} Row;

static int box_h(int rows)
{
	return rows * ROW_H + 20;
}

static void group_box(Surface *s, int x, int y, int w, int h, const char *title, const Row *rows, int n)
{
	Pixmap pm = s->pm;
	int ty = y + 6;
	line(pm, x, ty, x + w - 2, ty, C_SHADOW);
	line(pm, x, ty, x, y + h - 2, C_SHADOW);
	line(pm, x + w - 2, ty, x + w - 2, y + h - 2, C_SHADOW);
	line(pm, x, y + h - 2, x + w - 2, y + h - 2, C_SHADOW);
	line(pm, x + 1, ty + 1, x + w - 3, ty + 1, C_HILIGHT);
	line(pm, x + 1, ty + 1, x + 1, y + h - 3, C_HILIGHT);
	line(pm, x + w - 1, ty, x + w - 1, y + h - 1, C_HILIGHT);
	line(pm, x, y + h - 1, x + w - 1, y + h - 1, C_HILIGHT);
	int tw = text_w(title);
	fill(pm, x + 6, y, tw + 4, font_height(ui_font(0)), C_FACE);
	text(s, x + 8, y, C_TEXT, title);
	for (int i = 0; i < n; i++) {
		int ry = y + 16 + i * ROW_H, lw = text_w(rows[i].label);
		text(s, x + 8, ry, C_TEXT, rows[i].label);
		int room = w - 24 - lw, vw = text_w(rows[i].value);
		if (room < 10)
			continue;
		font_draw_fit(ui_font(0), s, vw <= room ? x + w - 8 - vw : x + w - 8 - room, ry + font_ascent(ui_font(0)), room,
		              C_TEXT, rows[i].value);
	}
}

/* a graph with its name above it, and its scale's top at the right */
static void labelled_graph(Surface *s, int x, int y, int w, int h, const char *name, const char *topt, const Hist *a,
                           const Hist *b, float top)
{
	text(s, x, y, C_TEXT, name);
	if (topt)
		text(s, x + w - text_w(topt), y, C_TEXT, topt);
	graph_draw(s, x, y + 16, w, h - 16, a, b, top, 1);
}

static void uptime_text(char *out, size_t n, double sec)
{
	long t = (long)sec;
	snprintf(out, n, "%ld:%02ld:%02ld:%02ld", t / 86400, t / 3600 % 24, t / 60 % 60, t % 60);
}

static void temp_text(char *out, size_t n, int mc)
{
	if (mc == INT32_MIN)
		snprintf(out, n, "-");
	else {
		char t[32];
		snprintf(out, n, "%s °C", i18n_number(t, sizeof t, mc / 1000.0, 1));
	}
}

static void draw_cpu(Surface *s, int x, int y, int w, int gh, int by, int bw)
{
	const Cpu *c = &st.cpu;
	int ncpu = c->n ? c->n : 1;
	if (gh > 0 && cpu_per_core && c->n > 1) {   /* one small graph a processor, in a grid (no room: the boxes only) */
		int cols = (int)ceil(sqrt(ncpu * (double)(w > 0 ? w : 1) / (gh > 0 ? gh : 1)));
		if (cols < 1)
			cols = 1;
		if (cols > ncpu)
			cols = ncpu;
		int rows = (ncpu + cols - 1) / cols, cw = (w + 4) / cols, ch = (gh - 16 + 4) / rows;
		text(s, x, y, C_TEXT, _("% Utilization of each logical processor"));
		text(s, x + w - text_w("100%"), y, C_TEXT, "100%");
		for (int i = 0; i < ncpu; i++)
			graph_draw(s, x + (i % cols) * cw, y + 16 + (i / cols) * ch, cw - 4, ch - 4, &c->core_h[i], NULL, 100, 1);
	} else if (gh > 0)
		labelled_graph(s, x, y, w, gh, _("% Utilization"), "100%", &c->total_h, NULL, 100);
	if (by < 0)
		return;
	Row a[5] = {{.label = _("Utilization")}, {.label = _("Speed")}, {.label = _("Processes")}, {.label = _("Threads")}, {.label = _("Up time")}};
	snprintf(a[0].value, sizeof a[0].value, "%.0f%%", c->total);
	if (c->mhz > 0)
		ghz_text(a[1].value, sizeof a[1].value, c->mhz);
	else
		snprintf(a[1].value, sizeof a[1].value, "-");
	snprintf(a[2].value, sizeof a[2].value, "%d", nprocs);
	snprintf(a[3].value, sizeof a[3].value, "%d", c->threads);
	uptime_text(a[4].value, sizeof a[4].value, c->uptime);
	Row b[5] = {{.label = _("Maximum speed")}, {.label = _("Sockets")}, {.label = _("Cores")}, {.label = _("Logical processors")}, {.label = _("Temperature")}};
	if (c->max_mhz > 0)
		ghz_text(b[0].value, sizeof b[0].value, c->max_mhz);
	else
		snprintf(b[0].value, sizeof b[0].value, "-");
	snprintf(b[1].value, sizeof b[1].value, "%d", c->sockets ? c->sockets : 1);
	snprintf(b[2].value, sizeof b[2].value, "%d", c->cores ? c->cores : ncpu);
	snprintf(b[3].value, sizeof b[3].value, "%d", ncpu);
	temp_text(b[4].value, sizeof b[4].value, c->temp_mc);
	group_box(s, x, by, bw, box_h(5), _("Activity"), a, 5);
	group_box(s, x + bw + 8, by, w - bw - 8, box_h(5), _("Processor"), b, 5);
}

/* the memory's make-up, as Windows 10's bar: in use, modified, cached, free */
static void mem_bar(Surface *s, int x, int y, int w, int h)
{
	const Mem *m = &st.mem;
	Pixmap pm = s->pm;
	bevel(pm, x, y, w, h, BEVEL_SUNKEN);
	int ix = x + 2, iw = w - 4, ih = h - 4;
	fill(pm, ix, y + 2, iw, ih, G_BACK);
	if (!m->total)
		return;
	double used = (double)(m->total - m->avail), dirty = (double)m->dirty,
	       cache = (double)(m->avail > m->free ? m->avail - m->free : 0);
	double part[3] = {used, dirty < cache ? dirty : cache, cache - (dirty < cache ? dirty : cache)};
	RGB col[3] = {G_LINE, G_LINE2, G_GRID};
	int cx = ix;
	for (int k = 0; k < 3; k++) {
		int pw = (int)(part[k] / (double)m->total * iw);
		if (cx + pw > ix + iw)
			pw = ix + iw - cx;
		if (pw > 0)
			fill(pm, cx, y + 2, pw, ih, col[k]);
		cx += pw;
	}
}

static void draw_mem(Surface *s, int x, int y, int w, int gh, int by, int bw)
{
	const Mem *m = &st.mem;
	char top[48];
	size_text(top, sizeof top, (double)m->total);
	if (gh > 0) {
		labelled_graph(s, x, y, w, gh - 34, _("Memory usage"), top, &m->used_h, NULL, 100);
		text(s, x, y + gh - 32, C_TEXT, _("Memory composition"));
		const char *legend = _("In use, modified, cached, free");
		text(s, x + w - text_w(legend), y + gh - 32, C_GRAYTEXT, legend);
		mem_bar(s, x, y + gh - 16, w, 14);
	}
	if (by < 0)
		return;
	Row a[7] = {{.label = _("Total")}, {.label = _("In use")}, {.label = _("Available")}, {.label = _("Cached")}, {.label = _("Buffers")}, {.label = _("Shared")}, {.label = _("Speed")}};
	int na = m->speed_mts ? 7 : 6;   /* (the modules' speed, when the firmware told it: "3200 MT/s (DDR4)") */
	if (*m->type)
		snprintf(a[6].value, sizeof a[6].value, _("%d MT/s (%s)"), m->speed_mts, m->type);
	else
		snprintf(a[6].value, sizeof a[6].value, _("%d MT/s"), m->speed_mts);
	size_text(a[0].value, sizeof a[0].value, (double)m->total);
	size_text(a[1].value, sizeof a[1].value, (double)(m->total - m->avail));
	size_text(a[2].value, sizeof a[2].value, (double)m->avail);
	size_text(a[3].value, sizeof a[3].value, (double)(m->cached + m->slab));
	size_text(a[4].value, sizeof a[4].value, (double)m->buffers);
	size_text(a[5].value, sizeof a[5].value, (double)m->shmem);
	Row b[6] = {{.label = _("Committed")}, {.label = _("Limit")}, {.label = _("To be written")}, {.label = _("Swap in use")}, {.label = _("Swap total")}, {.label = _("Free")}};
	size_text(b[0].value, sizeof b[0].value, (double)m->commit);
	size_text(b[1].value, sizeof b[1].value, (double)m->commit_limit);
	size_text(b[2].value, sizeof b[2].value, (double)m->dirty);
	size_text(b[3].value, sizeof b[3].value, (double)(m->swap_total - m->swap_free));
	size_text(b[4].value, sizeof b[4].value, (double)m->swap_total);
	size_text(b[5].value, sizeof b[5].value, (double)m->free);
	group_box(s, x, by, bw, box_h(na), _("Physical Memory"), a, na);
	group_box(s, x + bw + 8, by, w - bw - 8, box_h(na), _("Commit Charge"), b, 6);
}

static void speed_text(char *out, size_t n, double bps)
{
	char t[48];
	size_text(t, sizeof t, bps);
	snprintf(out, n, _("%s/s"), t);
}

static void draw_disk(Surface *s, int x, int y, int w, int gh, int by, int bw, const Disk *d)
{
	if (gh > 0) {
		int h1 = gh / 2;
		labelled_graph(s, x, y, w, h1 - 4, _("Active time"), "100%", &d->act_h, NULL, 100);
		float m = hist_max(&d->rd_h), m2 = hist_max(&d->wr_h);
		float top = nice_top((m > m2 ? m : m2) / 1048576, 1) * 1048576;   /* (in MB/s, as it's shown: 1, 2, 5, 10...) */
		char tt[48], legend[96];
		speed_text(tt, sizeof tt, top);
		snprintf(legend, sizeof legend, "%s  (%s)", _("Disk transfer rate"), _("green: read, yellow: write"));
		labelled_graph(s, x, y + h1 + 4, w, gh - h1 - 4, legend, tt, &d->rd_h, &d->wr_h, top);
	}
	if (by < 0)
		return;
	Row a[4] = {{.label = _("Active time")}, {.label = _("Average response time")}, {.label = _("Read speed")}, {.label = _("Write speed")}};
	snprintf(a[0].value, sizeof a[0].value, "%.0f%%", d->active);
	char num[32];
	snprintf(a[1].value, sizeof a[1].value, "%s ms", i18n_number(num, sizeof num, d->resp_ms, 1));
	speed_text(a[2].value, sizeof a[2].value, d->rbps);
	speed_text(a[3].value, sizeof a[3].value, d->wbps);
	Row b[4] = {{.label = _("Capacity")}, {.label = _("Type")}, {.label = _("Model")}, {.label = _("Mounted on")}};
	size_text(b[0].value, sizeof b[0].value, (double)d->size);
	snprintf(b[1].value, sizeof b[1].value, "%s",
	         d->removable ? _("Removable") : d->rotational ? _("HDD") : d->nvme ? _("SSD (NVMe)") : _("SSD"));
	snprintf(b[2].value, sizeof b[2].value, "%s", *d->model ? d->model : "-");
	snprintf(b[3].value, sizeof b[3].value, "%s", *d->mounts ? d->mounts : "-");
	group_box(s, x, by, bw, box_h(4), _("Activity"), a, 4);
	group_box(s, x + bw + 8, by, w - bw - 8, box_h(4), _("Disk"), b, 4);
}

static void draw_net(Surface *s, int x, int y, int w, int gh, int by, int bw, const NetIf *t)
{
	if (gh > 0) {
		float m = hist_max(&t->rx_h), m2 = hist_max(&t->tx_h), top = nice_top(m > m2 ? m : m2, 10e3f);
		char tt[48], legend[96];
		rate_text(tt, sizeof tt, top);
		snprintf(legend, sizeof legend, "%s  (%s)", _("Throughput"), _("green: receive, yellow: send"));
		labelled_graph(s, x, y, w, gh, legend, tt, &t->rx_h, &t->tx_h, top);
	}
	if (by < 0)
		return;
	Row a[5] = {{.label = _("Send")}, {.label = _("Receive")}, {.label = _("Sent")}, {.label = _("Received")}, {.label = _("Signal strength")}};
	rate_text(a[0].value, sizeof a[0].value, t->txbps);
	rate_text(a[1].value, sizeof a[1].value, t->rxbps);
	size_text(a[2].value, sizeof a[2].value, (double)t->tx);
	size_text(a[3].value, sizeof a[3].value, (double)t->rx);
	int na = 4;
	if (t->wireless) {
		na = 5;
		if (t->signal >= 0)
			snprintf(a[4].value, sizeof a[4].value, "%d%%", t->signal);
		else
			snprintf(a[4].value, sizeof a[4].value, "-");
	}
	Row b[7] = {{.label = _("Connection type")}, {.label = _("Adapter")}, {.label = _("Network name")}, {.label = _("Link speed")}, {.label = _("IPv4 address")},
	            {.label = _("IPv6 address")}, {.label = _("Physical address")}};
	snprintf(b[0].value, sizeof b[0].value, "%s", net_kind(t));
	snprintf(b[1].value, sizeof b[1].value, "%s%s%s%s", t->name, *t->driver ? " (" : "", t->driver, *t->driver ? ")" : "");
	if (t->wireless && *t->ssid && t->freq_mhz > 0) {
		char ghz[32];
		snprintf(b[2].value, sizeof b[2].value, "%s (%s GHz)", t->ssid, i18n_number(ghz, sizeof ghz, t->freq_mhz / 1000.0, 1));
	} else
		snprintf(b[2].value, sizeof b[2].value, "%s", *t->ssid ? t->ssid : t->up ? "-" : _("Not connected"));
	if (t->bitrate_kbps > 0)
		rate_text(b[3].value, sizeof b[3].value, t->bitrate_kbps * 1000.0);
	else if (t->speed_mbps > 0)
		rate_text(b[3].value, sizeof b[3].value, t->speed_mbps * 1e6);
	else
		snprintf(b[3].value, sizeof b[3].value, "-");
	snprintf(b[4].value, sizeof b[4].value, "%s", *t->ipv4 ? t->ipv4 : "-");
	snprintf(b[5].value, sizeof b[5].value, "%s", *t->ipv6 ? t->ipv6 : "-");
	snprintf(b[6].value, sizeof b[6].value, "%s", *t->mac && !t->vpn ? t->mac : "-");
	group_box(s, x, by, bw, box_h(7), _("Activity"), a, na);
	group_box(s, x + bw + 8, by, w - bw - 8, box_h(7), _("Adapter"), b, 7);
}

/* the video engines' names: decoding and encoding, or Intel's codec engine (both) and its processing engine */
static void video_names(const Gpu *g, const char **a, const char **b)
{
	*a = g->video == 2 ? _("Video Codec") : _("Video Decode");
	*b = g->video == 2 ? _("Video Processing") : _("Video Encode");
}

static void draw_gpu(Surface *s, int x, int y, int w, int gh, int by, int bw, const Gpu *g)
{
	const char *uname = g->util_is_freq ? _("Clock speed, of its fastest") : _("Utilization");
	/* the utilization on top; the two video engines side by side under it; the memory at the bottom */
	int parts = gh > 0 ? 1 + (g->video ? 1 : 0) + (g->vram_total ? 1 : 0) : 0, ph = parts ? gh / parts : 0, gy = y;
	if (parts && ph < 44)   /* (each graph too short to read: the utilization's alone) */
		parts = 1, ph = gh;
	if (parts)
		labelled_graph(s, x, gy, w, ph - 4, uname, "100%", &g->util_h, NULL, 100);
	gy += ph;
	if (parts > 1 && g->video) {
		const char *na, *nb;
		video_names(g, &na, &nb);
		int hw = (w - 8) / 2;
		labelled_graph(s, x, gy + 4, hw, ph - 8, na, "100%", &g->vdec_h, NULL, 100);
		labelled_graph(s, x + hw + 8, gy + 4, w - hw - 8, ph - 8, nb, "100%", &g->venc_h, NULL, 100);
		gy += ph;
	}
	if (parts > 1 && g->vram_total) {
		char tt[48];
		size_text(tt, sizeof tt, (double)g->vram_total);
		labelled_graph(s, x, gy + 4, w, y + gh - gy - 4, _("Dedicated memory usage"), tt, &g->mem_h, NULL, 100);
	}
	if (by < 0)
		return;
	Row a[6] = {{.label = _("Utilization")}, {.label = _("Dedicated memory")}, {.label = _("Shared memory")}, {.label = _("Clock")}};
	if (g->util >= 0 && !g->util_is_freq)
		snprintf(a[0].value, sizeof a[0].value, "%.0f%%", g->util);
	else
		snprintf(a[0].value, sizeof a[0].value, "-");
	if (g->vram_total)
		size_pair(a[1].value, sizeof a[1].value, (double)g->vram_used, (double)g->vram_total);
	else
		snprintf(a[1].value, sizeof a[1].value, "-");
	if (g->gtt_total)
		size_pair(a[2].value, sizeof a[2].value, (double)g->gtt_used, (double)g->gtt_total);
	else
		snprintf(a[2].value, sizeof a[2].value, "-");
	if (g->freq_mhz > 0 && g->freq_max_mhz > 0)
		snprintf(a[3].value, sizeof a[3].value, "%d / %d MHz", g->freq_mhz, g->freq_max_mhz);
	else if (g->freq_mhz > 0)
		snprintf(a[3].value, sizeof a[3].value, "%d MHz", g->freq_mhz);
	else
		snprintf(a[3].value, sizeof a[3].value, "-");
	Row b[4] = {{.label = _("Driver")}, {.label = _("Location")}, {.label = _("Temperature")}, {.label = _("Power")}};
	snprintf(b[0].value, sizeof b[0].value, "%s", *g->driver ? g->driver : "-");
	snprintf(b[1].value, sizeof b[1].value, "%s", *g->pci ? g->pci : "-");
	temp_text(b[2].value, sizeof b[2].value, g->temp_mc);
	if (g->power_w >= 0) {
		char num[32];
		snprintf(b[3].value, sizeof b[3].value, "%s W", i18n_number(num, sizeof num, g->power_w, 1));
	} else
		snprintf(b[3].value, sizeof b[3].value, "-");
	if (g->fan_pct >= 0) {   /* (the fan in the power row's place would hide power: added to it) */
		size_t l = strlen(b[3].value);
		snprintf(b[3].value + l, sizeof b[3].value - l, _(", fan %d%%"), g->fan_pct);
	}
	int na = 4;
	if (g->video) {
		video_names(g, &a[4].label, &a[5].label);
		for (int k = 0; k < 2; k++) {
			double v = k ? g->venc : g->vdec;
			if (v >= 0)
				snprintf(a[4 + k].value, sizeof a[4 + k].value, "%.0f%%", v);
			else
				snprintf(a[4 + k].value, sizeof a[4 + k].value, "-");
		}
		na = 6;
	}
	group_box(s, x, by, bw, box_h(na), _("Activity"), a, na);
	group_box(s, x + bw + 8, by, w - bw - 8, box_h(na), _("Graphics card"), b, 4);
}

static void draw_detail(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	Section sec[64];
	int n = sections(sec, 64);
	if (picked < 0 || picked >= n)
		return;
	const Section *sc = &sec[picked];
	draw_clip(s, w->x, w->y, w->w, w->h);
	char title[160], sub[200] = "";
	section_title(sc, title, sizeof title);
	if (!title_font)
		title_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=17:bold");
	BFont *tf = title_font ? title_font : ui_font(1);
	font_draw(tf, s, w->x, w->y + font_ascent(tf), C_TEXT, title, -1);
	switch (sc->kind) {
	case K_CPU: snprintf(sub, sizeof sub, "%s", st.cpu.model); break;
	case K_DISK: snprintf(sub, sizeof sub, "%s", st.disk[sc->i].model); break;
	case K_GPU: snprintf(sub, sizeof sub, "%s", st.gpu[sc->i].name); break;
	case K_NET: snprintf(sub, sizeof sub, "%s", st.net[sc->i].ssid); break;
	}
	int tw = font_width(tf, title, -1), room = w->w - tw - 16;
	if (*sub && room > 20) {
		int sw = text_w(sub);
		font_draw_fit(ui_font(0), s, sw <= room ? w->x + w->w - sw : w->x + w->w - room,
		              w->y + font_ascent(tf) - font_ascent(ui_font(0)) + font_ascent(ui_font(0)), room, C_TEXT, sub);
	}
	int rows = sc->kind == K_NET ? 7 : sc->kind == K_MEM ? (st.mem.speed_mts ? 7 : 6) : sc->kind == K_CPU ? 5
	         : sc->kind == K_GPU && st.gpu[sc->i].video ? 6 : 4;
	int bh = box_h(rows), gy = w->y + 28, by = tiny_footprint ? -1 : w->y + w->h - bh;
	int gh = tiny_footprint ? w->y + w->h - gy : by - 10 - gy, bw = (w->w - 8) / 2;
	int least = sc->kind == K_MEM ? 34 + 40 : sc->kind == K_DISK ? 2 * 44 : 44;   /* (graphs shorter: unreadable) */
	if (gh < least) {   /* (too short for both: the graphs give way, the boxes under the title; still too short, cut) */
		gh = tiny_footprint ? least : 0;
		if (!tiny_footprint)
			by = gy;
	}
	switch (sc->kind) {
	case K_CPU: draw_cpu(s, w->x, gy, w->w, gh, by, bw); break;
	case K_MEM: draw_mem(s, w->x, gy, w->w, gh, by, bw); break;
	case K_DISK: draw_disk(s, w->x, gy, w->w, gh, by, bw, &st.disk[sc->i]); break;
	case K_NET: draw_net(s, w->x, gy, w->w, gh, by, bw, &st.net[sc->i]); break;
	default: draw_gpu(s, w->x, gy, w->w, gh, by, bw, &st.gpu[sc->i]); break;
	}
	draw_unclip(s);
}

/* ---------- events ---------- */

static void clamp_scroll(void)
{
	Section sec[64];
	int n = sections(sec, 64), max = n * ENTRY_H + 4 - side->h;
	if (side_scroll > max)
		side_scroll = max;
	if (side_scroll < 0)
		side_scroll = 0;
}

static void pick(int i)
{
	Section sec[64];
	int n = sections(sec, 64);
	if (i < 0 || i >= n)
		return;
	picked = i;
	remember_picked();
	int top = i * ENTRY_H, bottom = top + ENTRY_H + 4;   /* (scrolled into view) */
	if (top < side_scroll)
		side_scroll = top;
	else if (bottom > side_scroll + side->h)
		side_scroll = bottom - side->h;
	clamp_scroll();
	ui_damage(side);
	ui_damage(detail);
}

static int side_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress)
		return 0;
	if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {
		side_scroll += e->xbutton.button == Button5 ? ENTRY_H : -ENTRY_H;
		clamp_scroll();
		ui_damage(w);
		return 1;
	}
	if (e->xbutton.button == Button1)
		pick((e->xbutton.y - w->y - 2 + side_scroll) / ENTRY_H);
	return 1;
}

enum { M_OVERALL = 1, M_CORES };

static void graph_menu(UiWindow *uw, int id)
{
	(void)uw;
	cpu_per_core = id == M_CORES;
	ui_damage(detail);
}

static int detail_event(Widget *w, XEvent *e)
{
	(void)w;
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		static Time last;
		if (last && e->xbutton.time - last < (Time)input_double_click()) {
			last = 0;
			taskmgr_toggle_tiny();
			return 1;
		}
		last = e->xbutton.time;
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button3 && picked == 0) {
		static UiMenuItem sub[2];
		sub[0] = (UiMenuItem){.label = _("Overall utilization"), .id = M_OVERALL, .radio = 1, .checked = !cpu_per_core};
		sub[1] = (UiMenuItem){.label = _("Logical processors"), .id = M_CORES, .radio = 1, .checked = cpu_per_core};
		UiMenuItem m[] = {{.label = _("Change graph to"), .sub = sub, .nsub = 2}};
		ui_menu(win, m, 1, e->xbutton.x_root, e->xbutton.y_root, graph_menu);
		return 1;
	}
	return 0;
}

/* Up and Down move through the column (when the tab shows) */
int perf_key(KeySym sym)
{
	if (sym == XK_Up || sym == XK_Down) {
		pick(picked + (sym == XK_Down ? 1 : -1));
		return 1;
	}
	return 0;
}

void perf_page(Widget *t, int page)
{
	side = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	side->draw = draw_side;
	side->event = side_event;
	ui_on_page(side, t, page);
	detail = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	detail->draw = draw_detail;
	detail->event = detail_event;
	ui_on_page(detail, t, page);
}

void perf_layout(int x, int y, int w, int h)
{
	if (tiny_footprint) {
		side->hidden = 1;
		detail->x = x, detail->y = y, detail->w = w, detail->h = h;
		return;
	}
	side->hidden = 0;
	int sw = w >= 520 ? SIDE_W : w * 2 / 5;
	side->x = x, side->y = y, side->w = sw, side->h = h;
	detail->x = x + sw + 10, detail->y = y, detail->w = w - sw - 10, detail->h = h;
	clamp_scroll();
}

void perf_refresh(void)
{
	if (!side)
		return;
	follow_picked();
	clamp_scroll();
	ui_damage(side);
	ui_damage(detail);
}
