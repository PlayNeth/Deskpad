/* Video timings: see modelines.h. */
#include "modelines.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MIN_V_BPORCH 7   /* (as in edid-decode's CVT) */

double modeline_refresh(const Modeline *m)
{
	return m->htotal > 0 && m->vtotal > 0 ? m->clock_khz * 1000.0 / ((double)m->htotal * m->vtotal) : 0;
}

void modeline_name(const Modeline *m, char *out, size_t n)
{
	static const char *const tag[] = {"", "R", "R2", "G", "M"};
	double hz = m->requested_hz > 0 ? m->requested_hz : modeline_refresh(m);
	snprintf(out, n, "%dx%d_%.2f%s", m->width, m->height, hz, tag[m->standard]);
}

void modeline_args(const Modeline *m, char *out, size_t n)
{
	snprintf(out, n, "%.3f %d %d %d %d %d %d %d %d %s %s", m->clock_khz / 1000.0, m->width, m->hsync_start,
	         m->hsync_end, m->htotal, m->height, m->vsync_start, m->vsync_end, m->vtotal,
	         m->hsync_positive ? "+hsync" : "-hsync", m->vsync_positive ? "+vsync" : "-vsync");
}

static void set(Modeline *m, int w, int h, int clock, int hss, int hse, int ht, int vss, int vse, int vt, int hp, int vp,
                int std, double hz)
{
	*m = (Modeline){w, h, clock, hss, hse, ht, vss, vse, vt, hp, vp, std, hz};
}

/* CVT's vertical sync width tells the aspect ratio */
static int vsync_width(int w, int h)
{
	static const int t[5][3] = {{4, 3, 4}, {16, 9, 5}, {16, 10, 6}, {5, 4, 7}, {15, 9, 7}};
	for (int i = 0; i < 5; i++)
		if (h % t[i][1] == 0 && h * t[i][0] / t[i][1] == w)
			return t[i][2];
	return 10;
}

static void cvt(int w, int h, double hz, int reduced, Modeline *m)
{
	if (reduced == 2) {   /* (RB v2: 1-pixel steps, exact rates) */
		int v_sync = 8, v_back = 6;
		double h_period = (1e6 / hz - 460.0) / h;
		int vbi = (int)floor(460.0 / h_period) + 1;
		if (vbi < 1 + v_sync + 6)
			vbi = 1 + v_sync + 6;
		int v_front = vbi - v_sync - v_back, vtotal = h + vbi, htotal = w + 80;
		int clock = (int)floor(hz * vtotal * htotal / 1000.0);
		set(m, w, h, clock, w + 8, w + 8 + 32, htotal, h + v_front, h + v_front + v_sync, vtotal, 1, 0, ML_CVT_RB2, hz);
		return;
	}
	/* (the blanking from the width rounded to 8; the whole width stays active: 1366x768 stays 1366) */
	int hp = w - w % 8, v_sync = vsync_width(hp, h);
	if (reduced == 1) {
		double h_period = (1e6 / hz - 460.0) / h;
		int vbi = (int)floor(460.0 / h_period) + 1;
		if (vbi < 3 + v_sync + MIN_V_BPORCH)
			vbi = 3 + v_sync + MIN_V_BPORCH;
		int vtotal = h + vbi, clock = (int)floor(hz * vtotal * (hp + 160) / 1000.0);
		clock -= clock % 250;
		set(m, w, h, clock, w + 48, w + 48 + 32, w + 160, h + 3, h + 3 + v_sync, vtotal, 1, 0, ML_CVT_RB, hz);
		return;
	}
	double h_period = (1e6 / hz - 550.0) / (h + 3);
	int v_sync_bp = (int)floor(550.0 / h_period) + 1;
	if (v_sync_bp < v_sync + MIN_V_BPORCH)
		v_sync_bp = v_sync + MIN_V_BPORCH;
	int vtotal = h + v_sync_bp + 3;
	double duty = 30.0 - 300.0 * h_period / 1000.0;
	if (duty < 20.0)
		duty = 20.0;
	int h_blank = (int)floor(hp * duty / (100.0 - duty) / 16) * 16, htotal = hp + h_blank;
	int clock = (int)floor(htotal * 1000.0 / h_period);
	clock -= clock % 250;
	int h_sync = (int)floor(8.0 * htotal / 100.0 / 8) * 8, h_back = h_blank / 2, h_front = h_blank - h_back - h_sync;
	set(m, w, h, clock, w + h_front, w + h_front + h_sync, w + h_blank, h + 3, h + 3 + v_sync, vtotal, 0, 1, ML_CVT, hz);
}

/* GTF with the default parameters (M=600, C=40, K=128, J=20) */
static void gtf(int w, int h, double hz, Modeline *m)
{
#define RND(x) ((int)floor((x) + 0.5))
	int hp = RND(w / 8.0) * 8;
	double h_period_est = (1.0 / hz - 550e-6) / (h + 1) * 1e6;
	int v_sync_bp = RND(550.0 / h_period_est), vtotal = h + v_sync_bp + 1;
	double v_field_est = 1e6 / h_period_est / vtotal, h_period = h_period_est / (hz / v_field_est);
	double duty = 30.0 - 300.0 * h_period / 1000.0;
	int h_blank = RND(hp * duty / (100.0 - duty) / 16) * 16, htotal = hp + h_blank;
	int clock = (int)lround(htotal / h_period * 1000);
	int h_sync = RND(0.08 * htotal / 8) * 8, h_front = h_blank / 2 - h_sync;
	set(m, hp, h, clock, hp + h_front, hp + h_front + h_sync, htotal, h + 1, h + 4, vtotal, 0, 1, ML_GTF, hz);
#undef RND
}

static int sane(const Modeline *m)
{
	return m->width <= m->hsync_start && m->hsync_start <= m->hsync_end && m->hsync_end <= m->htotal &&
	       m->height <= m->vsync_start && m->vsync_start <= m->vsync_end && m->vsync_end <= m->vtotal &&
	       m->clock_khz > 0 && m->width > 0 && m->height > 0;
}

int modeline_generate(int standard, int w, int h, double hz, Modeline *m)
{
	if (w < 64 || h < 64 || w > 16384 || h > 16384 || hz < 10 || hz > 1000)
		return -1;
	if (standard == ML_GTF)
		gtf(w, h, hz, m);
	else if (standard >= ML_CVT && standard <= ML_CVT_RB2)
		cvt(w, h, hz, standard, m);
	else
		return -1;
	return sane(m) ? 0 : -1;
}

int modeline_parse(const char *text, Modeline *m)
{
	const char *p = text;
	while (isspace((unsigned char)*p))
		p++;
	if (!strncasecmp(p, "modeline", 8) && isspace((unsigned char)p[8]))
		p += 8;
	while (isspace((unsigned char)*p))
		p++;
	if (*p == '"') {   /* (the name) */
		const char *e = strchr(p + 1, '"');
		if (!e)
			return -1;
		p = e + 1;
	} else {   /* (an unquoted name: a word with a letter in it) */
		size_t n = strcspn(p, " \t");
		int letter = 0;
		for (size_t i = 0; i < n; i++)
			letter |= isalpha((unsigned char)p[i]) || p[i] == '_';
		if (letter)
			p += n;
	}
	double clock;
	int v[8], used = 0;
	if (sscanf(p, "%lf %d %d %d %d %d %d %d %d%n", &clock, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &used) != 9)
		return -1;
	char flags[128];
	snprintf(flags, sizeof flags, "%s", p + used);
	for (char *c = flags; *c; c++)
		*c = (char)tolower((unsigned char)*c);
	if (strstr(flags, "interlace") || strstr(flags, "doublescan") || strstr(flags, "dblscan"))
		return -1;   /* (not supported) */
	/* (no polarity: negative, as X and the kernel take it) */
	set(m, v[0], v[4], (int)lround(clock * 1000), v[1], v[2], v[3], v[5], v[6], v[7], strstr(flags, "+hsync") != NULL,
	    strstr(flags, "+vsync") != NULL, ML_MANUAL, 0);
	return sane(m) && m->width < m->hsync_start && m->height < m->vsync_start ? 0 : -1;
}
