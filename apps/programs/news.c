/* Arch Linux news feed (https://archlinux.org/feeds/news/): fetched asynchronously when opening the Updates
 * page so manual-intervention notices are visible before upgrading. Set DESKPAD_ARCH_NEWS_FILE for offline
 * testing. */
#define _GNU_SOURCE
#include "programs.h"
#include "sys.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define NEWS_URL "https://archlinux.org/feeds/news/"
#define RECENT_DAYS 30

static Job *news_job;
static void (*news_cb)(const NewsItem *items, int n, int ok);
static NewsItem parsed[MAX_NEWS];
static int nparsed;

/* ---------- lightweight RSS parsing ---------- */

static void decode_entities(char *s)
{
	char *r = s, *w = s;
	while (*r) {
		if (*r == '&') {
			if (!strncmp(r, "&amp;", 5)) {
				*w++ = '&', r += 5;
				continue;
			}
			if (!strncmp(r, "&lt;", 4)) {
				*w++ = '<', r += 4;
				continue;
			}
			if (!strncmp(r, "&gt;", 4)) {
				*w++ = '>', r += 4;
				continue;
			}
			if (!strncmp(r, "&quot;", 6)) {
				*w++ = '"', r += 6;
				continue;
			}
			if (!strncmp(r, "&apos;", 6) || !strncmp(r, "&#39;", 5) || !strncmp(r, "&#x27;", 6)) {
				*w++ = '\'';
				r += r[1] == '#' && r[2] == '3' ? 5 : 6;
				continue;
			}
			if (!strncmp(r, "&nbsp;", 6)) {
				*w++ = ' ', r += 6;
				continue;
			}
			if (r[1] == '#') {
				char *end = NULL;
				unsigned long cp = r[2] == 'x' || r[2] == 'X' ? strtoul(r + 3, &end, 16) : strtoul(r + 2, &end, 10);
				if (end && *end == ';' && cp >= 32 && cp < 0x110000 && (cp < 0xd800 || cp > 0xdfff)) {
					w += utf8_put((uint32_t)cp, w);   /* (never longer than the entity) */
					r = end + 1;
					continue;
				}
			}
		}
		*w++ = *r++;
	}
	*w = 0;
}

static void strip_html(char *s)
{
	/* (decode entities first, since RSS descriptions often contain escaped HTML like &lt;p&gt;) */
	decode_entities(s);
	char *r = s, *w = s;
	int in_tag = 0, sp = 1;
	while (*r) {
		if (*r == '<') {
			if (!strncasecmp(r, "<br", 3) || !strncasecmp(r, "</p", 3) || !strncasecmp(r, "</li", 4)) {
				if (w > s && w[-1] != '\n')
					*w++ = '\n';
				sp = 1;
			}
			in_tag = 1;
			r++;
			continue;
		}
		if (in_tag) {
			if (*r == '>')
				in_tag = 0;
			r++;
			continue;
		}
		if (*r == '\r' || *r == '\t' || *r == ' ') {
			if (!sp)
				*w++ = ' ', sp = 1;
		} else if (*r == '\n') {
			if (w > s && w[-1] != '\n')
				*w++ = '\n';
			sp = 1;
		} else {
			*w++ = *r;
			sp = 0;
		}
		r++;
	}
	while (w > s && (w[-1] == ' ' || w[-1] == '\n'))
		w--;
	*w = 0;
	decode_entities(s);   /* (the text's own, escaped once more inside the feed: "linux &amp;gt;= 6.12") */
}

static int extract_tag(const char *start, const char *end, const char *tag, char *out, size_t n)
{
	if (!n)
		return 0;
	*out = 0;
	char open[64], close[64];
	snprintf(open, sizeof open, "<%s>", tag);
	snprintf(close, sizeof close, "</%s>", tag);
	const char *a = strstr(start, open);
	if (!a || a >= end)
		return 0;
	a += strlen(open);
	const char *b = strstr(a, close);
	if (!b || b > end)
		return 0;
	/* (unwrap <![CDATA[...]]> if present) */
	while (a < b && isspace((unsigned char)*a))
		a++;
	if ((size_t)(b - a) >= 12 && !strncmp(a, "<![CDATA[", 9)) {
		a += 9;
		const char *ce = strstr(a, "]]>");
		if (ce && ce <= b)
			b = ce;
	}
	while (b > a && isspace((unsigned char)b[-1]))
		b--;
	size_t len = (size_t)(b - a);
	if (len >= n)
		len = n - 1;
	memcpy(out, a, len);
	out[len] = 0;
	return *out != 0;
}

static int parse_pubdate(const char *raw, char *out, size_t n)
{
	/* RFC 2822: "Mon, 01 Dec 2026 12:00:00 +0000" */
	struct tm tm = {0};
	const char *p = strchr(raw, ',');
	p = p ? p + 1 : raw;
	while (*p == ' ')
		p++;
	int day = 0, year = 0;
	char mon[16] = "";
	static const char *const mons[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
	                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	if (sscanf(p, "%d %15s %d", &day, mon, &year) == 3 && day >= 1 && day <= 31 && year >= 2000) {
		int m = -1;
		for (int i = 0; i < 12; i++)
			if (!strncasecmp(mon, mons[i], 3))
				m = i;
		if (m >= 0) {
			tm.tm_mday = day;
			tm.tm_mon = m;
			tm.tm_year = year - 1900;
			tm.tm_hour = 12;
			time_t t = mktime(&tm);
			if (t != (time_t)-1) {
				strftime(out, n, "%x", &tm);
				double days = difftime(time(NULL), t) / 86400.0;
				return days >= -1.0 && days <= RECENT_DAYS;
			}
		}
	}
	snprintf(out, n, "%.16s", raw);
	return 0;
}

static int parse_rss(const char *xml)
{
	nparsed = 0;
	if (!xml)
		return 0;
	const char *p = xml;
	while (nparsed < MAX_NEWS) {
		const char *a = strstr(p, "<item>");
		if (!a)
			break;
		const char *b = strstr(a + 6, "</item>");
		if (!b)
			break;
		NewsItem *it = &parsed[nparsed];
		memset(it, 0, sizeof *it);
		if (extract_tag(a, b, "title", it->title, sizeof it->title)) {
			decode_entities(it->title);
			extract_tag(a, b, "link", it->link, sizeof it->link);
			decode_entities(it->link);
			char raw_date[128] = "";
			int recent = 0;
			if (extract_tag(a, b, "pubDate", raw_date, sizeof raw_date))
				recent = parse_pubdate(raw_date, it->date, sizeof it->date);
			if (extract_tag(a, b, "description", it->summary, sizeof it->summary))
				strip_html(it->summary);
			int manual = strcasestr(it->title, "manual intervention") != NULL ||
			             strcasestr(it->summary, "manual intervention") != NULL;
			it->alert = recent || manual;
			nparsed++;
		}
		p = b + 7;
	}
	return nparsed;
}

static void fetch_done(int ok, const char *out, void *arg)
{
	(void)arg;
	news_job = NULL;
	int n = ok && out ? parse_rss(out) : 0;
	if (news_cb)
		news_cb(parsed, n, ok && n > 0);
}

void news_fetch(void (*on_done)(const NewsItem *items, int n, int ok))
{
	news_cb = on_done;
	const char *file = getenv("DESKPAD_ARCH_NEWS_FILE");
	if (file && *file) {
		FILE *f = fopen(file, "r");
		if (!f) {
			if (news_cb)
				news_cb(parsed, 0, 0);
			return;
		}
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		if (sz <= 0 || sz > 2 * 1024 * 1024) {
			fclose(f);
			if (news_cb)
				news_cb(parsed, 0, 0);
			return;
		}
		char *buf = malloc((size_t)sz + 1);
		if (!buf) {
			fclose(f);
			if (news_cb)
				news_cb(parsed, 0, 0);
			return;
		}
		size_t rd = fread(buf, 1, (size_t)sz, f);
		fclose(f);
		buf[rd] = 0;
		int n = parse_rss(buf);
		free(buf);
		if (news_cb)
			news_cb(parsed, n, n > 0);
		return;
	}
	if (news_job)
		return;
	if (!pkgdb_has("curl")) {
		if (news_cb)
			news_cb(parsed, 0, 0);
		return;
	}
	char **argv = calloc(6, sizeof *argv);
	if (argv) {
		argv[0] = strdup("curl");
		argv[1] = strdup("-fsSL");
		argv[2] = strdup("--max-time");
		argv[3] = strdup("10");
		argv[4] = strdup(NEWS_URL);
		if (!argv[0] || !argv[1] || !argv[2] || !argv[3] || !argv[4]) {
			argv_free(argv);
			argv = NULL;
		}
	}
	news_job = argv ? job_run(argv, "/", NULL, 1, NULL, fetch_done, NULL) : NULL;
	if (!news_job && news_cb)
		news_cb(parsed, 0, 0);
}

/* ---------- Arch Linux News reader dialog ---------- */

static UiWindow *nwin;
static Widget *nlist, *nbody, *nopen;
static NewsItem dlg_items[MAX_NEWS];
static int ndlg;

static void news_gone(UiWindow *uw)
{
	(void)uw;
	nwin = NULL;
	nlist = nbody = nopen = NULL;
}

static void news_close(Widget *w)
{
	ui_close(w->win);
}

static void news_open_link(Widget *w)
{
	(void)w;
	int i = nlist ? nlist->value : -1;
	if (i < 0 || i >= ndlg || !*dlg_items[i].link)
		return;
	sys_spawn((char *const[]){"xdg-open", (char *)dlg_items[i].link, NULL});
}

static void news_sel(Widget *w)
{
	int i = w->value;
	if (nopen)
		nopen->disabled = i < 0 || i >= ndlg || !*dlg_items[i].link;
	if (nbody)
		ui_damage(nbody);
	if (nopen)
		ui_damage(nopen);
}

static void draw_summary(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int i = nlist ? nlist->value : -1;
	if (i < 0 || i >= ndlg)
		return;
	BFont *f = ui_font(0), *b = ui_font(1);
	int x = wd->x + 8, y = wd->y + 8, mw = wd->w - 16, ymax = wd->y + wd->h - 8;
	int lh = font_height(f) + 2;
	font_draw_fit(b, s, x, y + font_ascent(b), mw, C_TEXT, dlg_items[i].title);
	y += lh + 4;
	const char *txt = *dlg_items[i].summary ? dlg_items[i].summary : dlg_items[i].link;
	/* word-wrap summary cleanly inside the box */
	char buf[2048];
	snprintf(buf, sizeof buf, "%s", txt);
	char *p = buf;
	while (*p && y + lh <= ymax) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char line[512] = "";
		char *save = NULL;
		for (char *w = strtok_r(p, " ", &save); w && y + lh <= ymax; w = strtok_r(NULL, " ", &save)) {
			char trial[512];
			int k = snprintf(trial, sizeof trial, "%s%s%s", line, *line ? " " : "", w);
			if (k < 0)
				break;
			if (*line && font_width(f, trial, -1) > mw) {
				font_draw_fit(f, s, x, y + font_ascent(f), mw, C_TEXT, line);
				y += lh;
				snprintf(line, sizeof line, "%s", w);
			} else
				snprintf(line, sizeof line, "%s", trial);
		}
		if (*line && y + lh <= ymax) {
			font_draw_fit(f, s, x, y + font_ascent(f), mw, C_TEXT, line);
			y += lh;
		}
		if (!nl)
			break;
		p = nl + 1;
		y += 4;
	}
}

void news_open_dialog(const NewsItem *items, int n)
{
	if (!n || !items)
		return;
	if (nwin)
		ui_close(nwin);
	ndlg = n < MAX_NEWS ? n : MAX_NEWS;
	memcpy(dlg_items, items, (size_t)ndlg * sizeof *items);

	int W = 560, H = 410;
	nwin = ui_window(_("Arch Linux News"), W, H, 1);
	if (!nwin)
		return;
	ui_window_icon_named(nwin, "deskpad-programs-update");
	nwin->on_destroy = news_gone;
	ui_add(nwin, UI_LABEL, 12, 12, W - 24, 16,
	       _("Check for manual intervention notices before installing system updates:"));
	nlist = ui_add(nwin, UI_LIST, 12, 34, W - 24, 140, "");
	nlist->view = UI_VIEW_PLAIN;
	char labels[MAX_NEWS][340];
	const char *ptrs[MAX_NEWS];
	for (int i = 0; i < ndlg; i++) {
		if (*dlg_items[i].date)
			snprintf(labels[i], sizeof labels[0], "[%.32s]  %.280s", dlg_items[i].date, dlg_items[i].title);
		else
			snprintf(labels[i], sizeof labels[0], "%.320s", dlg_items[i].title);
		ptrs[i] = labels[i];
	}
	ui_set_items(nlist, ptrs, ndlg);
	nlist->value = 0;
	ui_list_select(nlist, 0, 1);
	nlist->on_change = news_sel;
	nlist->on_activate = news_open_link;

	nbody = ui_add(nwin, UI_CUSTOM, 12, 182, W - 24, H - 182 - 46, "");
	nbody->draw = draw_summary;

	nopen = ui_add(nwin, UI_BUTTON, 12, H - 35, 130, 23, _("Open in Browser"));
	nopen->disabled = !*dlg_items[0].link;
	nopen->on_change = news_open_link;

	Widget *bc = ui_add(nwin, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	bc->is_default = 1;
	bc->is_cancel = 1;
	bc->on_change = news_close;

	nwin->focus = nlist;
	ui_show(nwin);
}
