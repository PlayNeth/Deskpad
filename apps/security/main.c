/* deskpad-security: the Security Center. ClamAV does the scanning (clamscan, or clamdscan when its daemon is
 * running) and brings its own definitions up to date (freshclam); this is the window over them, laid out as
 * Windows Defender's was: Overview (the state of things, and Scan Now), Update (the virus definitions) and History
 * (what was put in quarantine). Nothing is watched as it's opened: a scan runs when it's asked for.
 *
 * The definitions are the system's (/var/lib/clamav, kept by the clamav-freshclam service) or the user's own
 * (~/.local/share/deskpad/clamav, which Update fills without needing root), whichever is newer. */
#define _GNU_SOURCE
#include "browse.h"
#include "config.h"
#include "i18n.h"
#include "job.h"
#include "ui.h"
#include "version.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define W 540
#define H 420
enum { P_HOME, P_UPDATE, P_HISTORY };
enum { SCAN_QUICK, SCAN_FULL, SCAN_CUSTOM };
#define MAX_THREATS 4096
#define STALE_DAYS 7      /* definitions older than this: Update is asked for */
#define UNSCANNED_DAYS 30

typedef struct { char *path, *name; } Threat;
typedef struct { char id[40], *threat, *path; time_t when; unsigned mode; } Held;

static UiWindow *win;
static Widget *tabs, *banner, *r_kind[3], *scan_btn, *l_defs, *l_last, *l_note;
static Widget *u_info, *u_btn, *u_log;
static Widget *h_list, *h_restore, *h_remove, *h_clear;
/* ClamAV, as found */
static char clamscan[32], freshclam[32];
static int clamd_ok;
static char db_dir[PATH_MAX], user_db[PATH_MAX], q_dir[PATH_MAX];
static time_t db_time;          /* when the definitions were made (0: there are none) */
static long db_version, db_sigs;
/* the last scan */
static time_t last_time;
static int last_kind = -1, last_threats, last_open;   /* (open: threats found and not yet dealt with) */
static long last_files;
/* the scan going on */
static Job *job;
static int scan_kind, scan_dirty, scan_cancelled;
static long scan_files;
static time_t scan_start;
static char scan_cur[1024];
static Threat threats[MAX_THREATS];
static int nthreats;
static UiWindow *sw;
static Widget *s_file, *s_count, *s_found, *s_time, *s_bar;
static int s_phase;
static char **scan_paths;
static int scan_npaths;
/* the quarantine */
static Held *held;
static int nheld;

static void refresh(void);

/* ---------- small things ---------- */

static int in_path(const char *prog)
{
	const char *path = getenv("PATH");
	char dirs[4096], p[4400];
	snprintf(dirs, sizeof dirs, "%s", path && *path ? path : "/usr/local/bin:/usr/bin:/bin");
	for (char *save = NULL, *d = strtok_r(dirs, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		snprintf(p, sizeof p, "%s/%s", d, prog);
		if (access(p, X_OK) == 0)
			return 1;
	}
	return 0;
}

static int mkdirs(const char *path, mode_t mode)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			if (mkdir(p, 0755) != 0 && errno != EEXIST)
				return -1;
			*s = '/';
		}
	return mkdir(p, mode) != 0 && errno != EEXIST ? -1 : 0;
}

static void when_text(time_t t, char *out, size_t n)
{
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(out, n, "%x %H:%M", &tm);
}

/* a path as two columns: the file's name, the folder it's in */
static void split_path(const char *path, char *name, size_t nn, char *dir, size_t dn)
{
	const char *s = strrchr(path, '/');
	snprintf(name, nn, "%s", s ? s + 1 : path);
	snprintf(dir, dn, "%.*s", s ? (s == path ? 1 : (int)(s - path)) : 0, path);
}

static const char *kind_name(int kind)
{
	return kind == SCAN_QUICK ? _("Quick scan") : kind == SCAN_FULL ? _("Full scan") : _("Custom scan");
}

static char **argv_new(int *n, int *cap)
{
	*n = 0, *cap = 16;
	return calloc((size_t)*cap, sizeof(char *));
}

static void argv_add(char ***v, int *n, int *cap, const char *fmt, ...)
{
	if (!*v)
		return;
	if (*n + 2 > *cap) {
		char **nv = realloc(*v, sizeof **v * (size_t)(*cap * 2));
		if (!nv)
			return;
		*v = nv, *cap *= 2;
	}
	va_list ap;
	va_start(ap, fmt);
	char *s = NULL;
	if (vasprintf(&s, fmt, ap) < 0)
		s = NULL;
	va_end(ap);
	if (s) {
		(*v)[(*n)++] = s;
		(*v)[*n] = NULL;
	}
}

/* ---------- the definitions ---------- */

/* a folder's definitions: when they were made (0: it has none), their version and how many signatures. The
   daily file's header says ("ClamAV-VDB:05 Dec 2026 09-25 +0000:27840:2076928:..."); other files count by their
   date alone */
static time_t db_look(const char *dir, long *version, long *sigs)
{
	static const char *const names[] = {"daily.cld", "daily.cvd", "main.cld", "main.cvd"};
	time_t best = 0;
	int got_daily = 0, got_main = 0;
	*version = *sigs = 0;
	for (int i = 0; i < 4; i++) {
		if ((i == 1 && got_daily) || (i == 3 && got_main))
			continue;
		char p[PATH_MAX + 16], head[513] = "";
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		FILE *f = fopen(p, "rb");
		if (!f)
			continue;
		size_t got = fread(head, 1, 512, f);
		fclose(f);
		head[got] = 0;
		char when[64] = "";
		long v = 0, s = 0;
		struct tm tm = {0};
		if (sscanf(head, "ClamAV-VDB:%63[^:]:%ld:%ld", when, &v, &s) >= 2 && strptime(when, "%d %b %Y %H-%M", &tm)) {
			time_t t = timegm(&tm);
			if (i < 2) {   /* (the daily one: its version is the definitions') */
				got_daily = 1;
				*version = v;
				if (t > best)
					best = t;
			} else {
				got_main = 1;
				if (!best)
					best = t;
			}
			*sigs += s;
		}
	}
	if (best)
		return best;
	/* (signatures of one's own, or a database this doesn't read the header of: there are definitions) */
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		const char *e = strrchr(de->d_name, '.');
		static const char *const ends[] = {".cvd", ".cld", ".hdb", ".hsb", ".ndb", ".ldb", ".mdb", ".msb", ".yar", ".cud"};
		for (size_t i = 0; e && i < sizeof ends / sizeof *ends; i++)
			if (!strcmp(e, ends[i])) {
				char p[PATH_MAX + NAME_MAX + 2];
				struct stat st;
				snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
				if (stat(p, &st) == 0 && st.st_mtime > best)
					best = st.st_mtime;
			}
	}
	if (d)
		closedir(d);
	return best;
}

static void db_find(void)
{
	const char *env = getenv("DESKPAD_CLAMAV_DB");   /* (for trying it out: definitions kept somewhere else) */
	const char *dirs[3] = {env && *env ? env : NULL, user_db, "/var/lib/clamav"};
	db_dir[0] = 0;
	db_time = 0, db_version = db_sigs = 0;
	for (int i = 0; i < 3; i++) {
		long v, s;
		time_t t = dirs[i] ? db_look(dirs[i], &v, &s) : 0;
		if (t > db_time || (t && i == 0)) {
			db_time = t, db_version = v, db_sigs = s;
			snprintf(db_dir, sizeof db_dir, "%s", dirs[i]);
			if (i == 0)
				break;
		}
	}
}

/* ---------- the quarantine: files moved away, unreadable, with a list of where each was ---------- */

static void held_free(void)
{
	for (int i = 0; i < nheld; i++) {
		free(held[i].threat);
		free(held[i].path);
	}
	free(held);
	held = NULL, nheld = 0;
}

static void held_load(void)
{
	held_free();
	char p[PATH_MAX + 16], line[PATH_MAX + 400];
	snprintf(p, sizeof p, "%s/index", q_dir);
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		char *id = line, *when = strchr(id, '\t'), *mode = when ? strchr(when + 1, '\t') : NULL,
		     *threat = mode ? strchr(mode + 1, '\t') : NULL, *path = threat ? strchr(threat + 1, '\t') : NULL;
		if (!path)
			continue;
		*when++ = *mode++ = *threat++ = *path++ = 0;
		Held *nh = realloc(held, sizeof *nh * (size_t)(nheld + 1));
		if (!nh)
			break;
		held = nh;
		Held *h = &held[nheld];
		snprintf(h->id, sizeof h->id, "%.39s", id);
		h->when = (time_t)atoll(when);
		h->mode = (unsigned)strtoul(mode, NULL, 8);
		h->threat = strdup(threat), h->path = strdup(path);
		if (h->threat && h->path)
			nheld++;
	}
	if (f)
		fclose(f);
}

static int held_save(void)
{
	char p[PATH_MAX + 16];
	snprintf(p, sizeof p, "%s/index", q_dir);
	char **lines = calloc((size_t)nheld + 1, sizeof *lines);
	int n = 0;
	for (int i = 0; lines && i < nheld; i++)
		if (asprintf(&lines[n], "%s\t%lld\t%o\t%s\t%s", held[i].id, (long long)held[i].when, held[i].mode, held[i].threat,
		             held[i].path) >= 0)
			n++;
	int r = lines ? config_save_lines(p, lines, n) : -1;
	for (int i = 0; i < n; i++)
		free(lines[i]);
	free(lines);
	return r;
}

/* a file moved (copied and removed, when it's on another disk) */
static int move_file(const char *from, const char *to, mode_t mode)
{
	if (rename(from, to) == 0)
		return chmod(to, mode);
	if (errno != EXDEV)
		return -1;
	int in = open(from, O_RDONLY | O_NOFOLLOW | O_CLOEXEC), out = in < 0 ? -1 : open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	int ok = out >= 0;
	char buf[65536];
	ssize_t r;
	while (ok && (r = read(in, buf, sizeof buf)) != 0) {
		if (r < 0 && errno == EINTR)
			continue;
		ok = r > 0;
		for (ssize_t off = 0; ok && off < r;) {
			ssize_t w = write(out, buf + off, (size_t)(r - off));
			if (w < 0 && errno != EINTR)
				ok = 0;
			else if (w > 0)
				off += w;
		}
	}
	if (in >= 0)
		close(in);
	if (out >= 0 && close(out) != 0)
		ok = 0;
	if (!ok) {
		if (out >= 0)
			unlink(to);
		return -1;
	}
	chmod(to, mode);
	return unlink(from);
}

static int quarantine(const Threat *t)
{
	struct stat st;
	if (lstat(t->path, &st) != 0 || !S_ISREG(st.st_mode) || mkdirs(q_dir, 0700) != 0)
		return -1;
	static unsigned serial;
	Held h = {.when = time(NULL), .mode = (unsigned)(st.st_mode & 07777)};
	snprintf(h.id, sizeof h.id, "%llx-%x-%x", (unsigned long long)h.when, (unsigned)getpid(), serial++);
	char to[PATH_MAX + 64];
	snprintf(to, sizeof to, "%s/%s", q_dir, h.id);
	if (move_file(t->path, to, 0) != 0)   /* (no permissions at all: nothing opens it by accident) */
		return -1;
	Held *nh = realloc(held, sizeof *nh * (size_t)(nheld + 1));
	h.threat = strdup(t->name), h.path = strdup(t->path);
	if (!nh || !h.threat || !h.path) {
		free(h.threat);
		free(h.path);
		if (nh)
			held = nh;
		return 0;   /* (moved, though the list couldn't grow) */
	}
	held = nh;
	held[nheld++] = h;
	return 0;
}

/* ---------- settings kept between runs ---------- */

static void state_load(void)
{
	char p[1024];
	config_path(p, sizeof p, "security.conf");
	Config *c = config_load(p);
	last_time = (time_t)atoll(config_get(c, "scan", "time", "0"));
	last_kind = config_int(c, "scan", "kind", -1);
	last_files = atol(config_get(c, "scan", "files", "0"));
	last_threats = config_int(c, "scan", "threats", 0);
	last_open = config_int(c, "scan", "unresolved", 0);
	config_free(c);
}

static void state_save(void)
{
	char p[1024], n[32];
	config_path(p, sizeof p, "security.conf");
	Config *c = config_load(p);
	snprintf(n, sizeof n, "%lld", (long long)last_time);
	config_set(c, "scan", "time", n);
	config_set_int(c, "scan", "kind", last_kind);
	snprintf(n, sizeof n, "%ld", last_files);
	config_set(c, "scan", "files", n);
	config_set_int(c, "scan", "threats", last_threats);
	config_set_int(c, "scan", "unresolved", last_open);
	config_save(c, p);
	config_free(c);
}

/* ---------- Home ---------- */

/* 0 green, 1 yellow, 2 red; what to say */
static int state_now(char *out, size_t n)
{
	time_t now = time(NULL);
	if (!*clamscan) {
		snprintf(out, n, "%s", _("ClamAV isn't installed: nothing can be scanned.\nInstall the clamav package."));
		return 2;
	}
	if (last_open > 0) {
		snprintf(out, n, P_("%d threat was found and hasn't been dealt with.\nScan again to see it.",
		                    "%d threats were found and haven't been dealt with.\nScan again to see them.", last_open),
		         last_open);
		return 2;
	}
	if (!db_time) {
		snprintf(out, n, "%s", _("There are no virus definitions yet.\nGet them on the Update tab."));
		return 2;
	}
	int age = (int)((now - db_time) / 86400);
	if (age > STALE_DAYS) {
		snprintf(out, n, P_("The virus definitions are %d day old.\nUpdate them on the Update tab.",
		                    "The virus definitions are %d days old.\nUpdate them on the Update tab.", age), age);
		return 1;
	}
	if (!last_time) {
		snprintf(out, n, "%s", _("This computer hasn't been scanned yet.\nChoose a scan and press Scan Now."));
		return 1;
	}
	if (now - last_time > UNSCANNED_DAYS * 86400) {
		snprintf(out, n, "%s", _("It's been a while since the last scan.\nChoose a scan and press Scan Now."));
		return 1;
	}
	snprintf(out, n, "%s", last_threats ? _("What the last scan found was dealt with,\nand the virus definitions are up to date.")
	                                    : _("No threats were found by the last scan,\nand the virus definitions are up to date."));
	return 0;
}

static void draw_shield(Drawable d, int x, int y, RGB c)   /* 32 pixels: a shield in the state's colour */
{
	static const int half[32] = {12, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
	                             13, 13, 12, 12, 12, 11, 11, 10, 9,  8,  7,  6,  5,  3,  2,  1};
	for (int i = 0; i < 32; i++) {
		line(d, x + 16 - half[i], y + i, x + 16 + half[i], y + i, c);
		line(d, x + 16 - half[i], y + i, x + 16 - half[i], y + i, C_DKSHADOW);
		line(d, x + 16 + half[i], y + i, x + 16 + half[i], y + i, C_DKSHADOW);
	}
	line(d, x + 4, y, x + 28, y, C_DKSHADOW);
	RGB hi = {255, 255, 255};
	for (int i = 3; i < 26; i++)   /* (its left half lighter, as shields are drawn) */
		line(d, x + 16 - half[i] + 2, y + i, x + 15, y + i, (RGB){(unsigned char)((c.r + hi.r) / 2), (unsigned char)((c.g + hi.g) / 2),
		                                                       (unsigned char)((c.b + hi.b) / 2)});
}

static const RGB state_rgb[3] = {{0, 140, 60}, {230, 180, 0}, {200, 30, 30}};

static void draw_banner(Widget *wd, Surface *s)
{
	char t[400];
	int st = state_now(t, sizeof t);
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	fill(s->pm, wd->x + 2, wd->y + 2, 6, wd->h - 4, state_rgb[st]);
	draw_shield(s->pm, wd->x + 18, wd->y + (wd->h - 32) / 2, state_rgb[st]);
	BFont *f = ui_font(0), *fb = ui_font(1);
	const char *title = st == 0 ? _("Status: OK") : st == 1 ? _("Status: Attention needed") : _("Status: At risk");
	int y = wd->y + 9 + font_ascent(fb);
	font_draw(fb, s, wd->x + 62, y, C_TEXT, title, -1);
	for (const char *p = t; *p;) {   /* (its lines) */
		size_t l = strcspn(p, "\n");
		y += font_height(f) + 1;
		font_draw(f, s, wd->x + 62, y, C_TEXT, p, (int)l);
		p += l + (p[l] == '\n');
	}
}

static void draw_icon(Drawable d, int x, int y, int arg)
{
	(void)arg;
	draw_shield(d, x, y, (RGB){0, 110, 200});
}

/* ---------- scanning ---------- */

static void threats_free(void)
{
	for (int i = 0; i < nthreats; i++) {
		free(threats[i].path);
		free(threats[i].name);
	}
	nthreats = 0;
}

/* a line of clamscan's: "path: OK", "path: Name FOUND", or its summary's "Scanned files: 12" */
static void scan_line(const char *line, void *arg)
{
	(void)arg;
	size_t n = strlen(line);
	const char *sep = NULL;
	for (const char *p = line; (p = strstr(p, ": ")); p += 2)
		sep = p;   /* (the last ": ": a path may have its own) */
	if (!sep || line[0] != '/') {
		if (!strncmp(line, "Scanned files: ", 15))
			scan_files = atol(line + 15);
		return;
	}
	if (n > 6 && !strcmp(line + n - 6, " FOUND")) {
		int dup = 0;
		size_t pl = (size_t)(sep - line);
		for (int i = 0; i < nthreats && !dup; i++)
			dup = strlen(threats[i].path) == pl && !strncmp(threats[i].path, line, pl);
		if (!dup && nthreats < MAX_THREATS) {
			Threat *t = &threats[nthreats];
			t->path = strndup(line, pl);
			t->name = strndup(sep + 2, n - 6 - (size_t)(sep + 2 - line));
			if (t->path && t->name)
				nthreats++;
			else {
				free(t->path);
				free(t->name);
			}
		}
	}
	scan_files++;
	snprintf(scan_cur, sizeof scan_cur, "%.*s", (int)(sep - line), line);
	scan_dirty = 1;
}

static void draw_bar(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	int step = 10, n = (wd->w - 4) / step;   /* (how much there is to scan isn't known: blocks going round) */
	for (int i = 0; i < 6; i++)
		fill(s->pm, wd->x + 2 + (s_phase + i) % (n ? n : 1) * step, wd->y + 2, 8, wd->h - 4, C_SELECT);
}

/* the file being scanned, on one line: its end is what's cut when it's too long */
static void draw_file(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, wd->x, wd->y + font_ascent(f), wd->w, C_TEXT, scan_cur);
}

static void scan_tick(void *arg)
{
	(void)arg;
	if (!sw)
		return;
	s_phase++;
	char t[1100];
	long secs = (long)(time(NULL) - scan_start);
	if (scan_dirty) {
		scan_dirty = 0;
		snprintf(t, sizeof t, _("Files scanned: %ld"), scan_files);
		ui_set_text(s_count, t);
		snprintf(t, sizeof t, _("Threats found: %d"), nthreats);
		ui_set_text(s_found, t);
	}
	snprintf(t, sizeof t, _("Time: %02ld:%02ld:%02ld"), secs / 3600, secs / 60 % 60, secs % 60);
	ui_set_text(s_time, t);
	ui_redraw(sw);
	ui_timer(150, scan_tick, NULL);
}

static void scan_cancel(Widget *w)
{
	(void)w;
	scan_cancelled = 1;
	if (job)
		job_cancel(job);
}

static void sw_closed(UiWindow *uw)
{
	(void)uw;
	scan_cancel(NULL);
}

static void sw_gone(UiWindow *uw)
{
	(void)uw;
	sw = NULL;
	ui_timer_cancel(scan_tick, NULL);
}

/* ----- what was found: put away, removed, or left ----- */

static UiWindow *rw;
static Widget *r_list;

static void results_fill(void)
{
	char **items = calloc((size_t)nthreats + 1, sizeof *items);
	const char **icons = calloc((size_t)nthreats + 1, sizeof *icons);
	for (int i = 0; items && icons && i < nthreats; i++) {
		char name[NAME_MAX + 1], dir[PATH_MAX];
		split_path(threats[i].path, name, sizeof name, dir, sizeof dir);
		if (asprintf(&items[i], "%s\t%s\t%s", threats[i].name, name, dir) < 0)
			items[i] = NULL;
		icons[i] = "dialog-warning";
	}
	if (items && icons) {
		ui_set_items(r_list, (const char *const *)items, nthreats);
		ui_set_item_icons(r_list, icons, nthreats);
		ui_list_select_all(r_list, 1);
	}
	for (int i = 0; items && i < nthreats; i++)
		free(items[i]);
	free(items);
	free(icons);
	ui_redraw(rw);
}

static void results_act(int remove_them)
{
	int *sel = malloc(sizeof *sel * (size_t)(nthreats + 1));
	int n = sel ? ui_list_selected(r_list, sel, nthreats) : 0, failed = 0;
	for (int k = n - 1; k >= 0; k--) {   /* (from the end: taking one out moves the ones after it) */
		Threat *t = &threats[sel[k]];
		int r = remove_them ? unlink(t->path) : quarantine(t);
		if (r != 0 && !(remove_them && errno == ENOENT)) {
			failed++;
			continue;
		}
		free(t->path);
		free(t->name);
		memmove(t, t + 1, sizeof *t * (size_t)(nthreats - sel[k] - 1));
		nthreats--;
	}
	free(sel);
	if (!remove_them)
		held_save();
	last_open = nthreats;
	state_save();
	if (failed) {
		char t[300];
		snprintf(t, sizeof t, P_("%d file couldn't be moved or removed (it may belong to the system or another user).",
		                         "%d files couldn't be moved or removed (they may belong to the system or another user).",
		                         failed), failed);
		ui_message(_("Security Center"), t);
	}
	if (!nthreats)
		ui_close(rw);
	else
		results_fill();
	refresh();
}

static void r_quarantine(Widget *w) { (void)w; results_act(0); }
static void r_remove(Widget *w) { (void)w; results_act(1); }
static void r_close(Widget *w) { (void)w; ui_close(rw); }

static void rw_gone(UiWindow *uw)
{
	(void)uw;
	rw = NULL;
}

static void results_open(void)
{
	if (rw)
		ui_close(rw);
	int w = 560, h = 330;
	rw = ui_window(_("Threats Found"), w, h, 1);
	if (!rw)
		return;
	rw->on_destroy = rw_gone;
	Widget *ic = ui_add(rw, UI_ICON, 12, 10, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-warning");
	char t[300];
	snprintf(t, sizeof t, P_("The scan found %d threat. Choose what to do with it:",
	                         "The scan found %d threats. Choose what to do with the ones selected:", nthreats), nthreats);
	ui_add(rw, UI_LABEL, 54, 14, w - 66, 32, t);
	r_list = ui_add(rw, UI_LIST, 12, 50, w - 24, h - 50 - 80, "");
	r_list->view = UI_VIEW_DETAILS;
	r_list->multi = 1;
	r_list->full_row = 1;
	const char *const cols[] = {_("Threat"), _("File"), _("Folder")};
	const int widths[] = {190, 130, 380}, right[] = {0, 0, 0};
	ui_list_columns(r_list, cols, widths, right, 3);
	ui_add(rw, UI_LABEL, 12, h - 74, w - 24, 30,
	       _("Quarantine moves a file where it can do no harm; it can be put back from the History tab."));
	int bw = 96;   /* (all three as wide as the widest's words) */
	const char *bl[3] = {_("Quarantine"), _("Remove"), _("Leave Them")};
	for (int i = 0; i < 3; i++)
		if (ui_text_w(bl[i], 0) + 16 > bw)
			bw = ui_text_w(bl[i], 0) + 16;
	Widget *q = ui_add(rw, UI_BUTTON, 12, h - 35, bw, 23, bl[0]);
	q->on_change = r_quarantine, q->is_default = 1;
	Widget *rm = ui_add(rw, UI_BUTTON, 12 + bw + 6, h - 35, bw, 23, bl[1]);
	rm->on_change = r_remove;
	Widget *c = ui_add(rw, UI_BUTTON, w - 12 - bw, h - 35, bw, 23, bl[2]);
	c->on_change = r_close, c->is_cancel = 1;
	XSetTransientForHint(ui_display(), rw->xwin, win->xwin);
	results_fill();
	ui_show(rw);
}

static void scan_done(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	int status = job_status(job), cancelled = scan_cancelled || job_cancelled(job);
	job = NULL;
	if (sw)
		ui_close(sw);
	for (int i = 0; i < scan_npaths; i++)
		free(scan_paths[i]);
	free(scan_paths);
	scan_paths = NULL, scan_npaths = 0;
	/* (0: nothing found; 1: something found; anything else: it couldn't scan) */
	if (!cancelled && status != 0 && status != 1 && !nthreats) {
		char t[900];
		size_t n = strlen(out);
		while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
			n--;
		size_t from = n > 400 ? n - 400 : 0;
		snprintf(t, sizeof t, "%s\n\n%.*s", _("The scan couldn't be done."), (int)(n - from), out + from);
		ui_message(_("Security Center"), t);
		refresh();
		return;
	}
	if (!cancelled) {
		last_time = time(NULL), last_kind = scan_kind, last_files = scan_files, last_threats = nthreats;
	}
	last_open = nthreats;
	state_save();
	refresh();
	if (nthreats)
		results_open();
	else if (!cancelled) {
		char t[300];
		snprintf(t, sizeof t, P_("No threats were found.\n%ld file was scanned.", "No threats were found.\n%ld files were scanned.",
		                         (unsigned long)scan_files), scan_files);
		ui_message(_("Security Center"), t);
	}
}

/* the scan's command: clamdscan when the daemon answers and the definitions are the system's (it has them loaded
   already: no half a minute of reading them), else clamscan */
static char **scan_argv(void)
{
	int n, cap;
	char **v = argv_new(&n, &cap);
	if (clamd_ok && !strcmp(db_dir, "/var/lib/clamav")) {
		argv_add(&v, &n, &cap, "clamdscan");
		argv_add(&v, &n, &cap, "--multiscan");
		argv_add(&v, &n, &cap, "--fdpass");
		argv_add(&v, &n, &cap, "--stdout");
		argv_add(&v, &n, &cap, "--verbose");
	} else {
		argv_add(&v, &n, &cap, "%s", clamscan);
		argv_add(&v, &n, &cap, "--recursive");
		argv_add(&v, &n, &cap, "--stdout");
		argv_add(&v, &n, &cap, "--database=%s", db_dir);
		argv_add(&v, &n, &cap, "--follow-dir-symlinks=0");
		argv_add(&v, &n, &cap, "--follow-file-symlinks=0");
		argv_add(&v, &n, &cap, "--exclude-dir=^%s", q_dir);
		if (scan_kind == SCAN_FULL) {   /* (what isn't files, and other computers' disks) */
			static const char *const skip[] = {"/proc", "/sys", "/dev", "/run"};
			for (size_t i = 0; i < sizeof skip / sizeof *skip; i++)
				argv_add(&v, &n, &cap, "--exclude-dir=^%s", skip[i]);
		}
	}
	for (int i = 0; i < scan_npaths; i++)
		argv_add(&v, &n, &cap, "%s", scan_paths[i]);
	return v;
}

static void scan_start_now(void)
{
	threats_free();
	scan_files = 0, scan_dirty = 1, scan_cancelled = 0, s_phase = 0;
	scan_cur[0] = 0;
	scan_start = time(NULL);
	job = job_run(scan_argv(), "/", NULL, 0, scan_line, scan_done, NULL);
	if (!job) {
		for (int i = 0; i < scan_npaths; i++)
			free(scan_paths[i]);
		free(scan_paths);
		scan_paths = NULL, scan_npaths = 0;
		ui_message(_("Security Center"), _("The scanner (clamscan) couldn't be started."));
		return;
	}
	int w = 440, h = 190;
	sw = ui_window(kind_name(scan_kind), w, h, 1);
	if (!sw)
		return;
	sw->on_close = sw_closed;
	sw->on_destroy = sw_gone;
	ui_add(sw, UI_LABEL, 14, 12, w - 28, 16, _("Scanning. The first minute goes to reading the virus definitions."));
	s_file = ui_add(sw, UI_CUSTOM, 14, 34, w - 28, 16, "");
	s_file->draw = draw_file;
	s_bar = ui_add(sw, UI_CUSTOM, 14, 58, w - 28, 18, "");
	s_bar->draw = draw_bar;
	s_count = ui_add(sw, UI_LABEL, 14, 88, 200, 16, "");
	s_found = ui_add(sw, UI_LABEL, 14, 108, 200, 16, "");
	s_time = ui_add(sw, UI_LABEL, 220, 88, 200, 16, "");
	Widget *c = ui_add(sw, UI_BUTTON, w - 14 - 75, h - 35, 75, 23, _("Cancel"));
	c->on_change = scan_cancel, c->is_cancel = 1;
	XSetTransientForHint(ui_display(), sw->xwin, win->xwin);
	ui_show(sw);
	scan_tick(NULL);
	refresh();
}

static void want_update(int yes, void *arg)
{
	(void)arg;
	if (yes) {
		tabs->value = P_UPDATE;
		ui_redraw(win);
	}
}

/* paths: what to scan (copied) */
static void scan_begin(int kind, char *const *paths, int n)
{
	if (job)
		return;
	if (!*clamscan) {
		ui_message(_("Security Center"), _("ClamAV isn't installed: nothing can be scanned.\nInstall the clamav package."));
		return;
	}
	if (!db_time) {
		ui_confirm(_("Security Center"), _("There are no virus definitions yet: a scan would find nothing.\n"
		                                   "Do you want to go to the Update tab and get them?"),
		           "dialog-warning", _("Yes"), _("No"), want_update, NULL);
		return;
	}
	scan_kind = kind;
	scan_paths = calloc((size_t)n + 1, sizeof *scan_paths);
	scan_npaths = 0;
	for (int i = 0; scan_paths && i < n; i++) {
		char real[PATH_MAX];
		if (realpath(paths[i], real) && (scan_paths[scan_npaths] = strdup(real)))
			scan_npaths++;
	}
	if (!scan_npaths) {
		free(scan_paths);
		scan_paths = NULL;
		ui_message(_("Security Center"), _("What was to be scanned isn't there."));
		return;
	}
	scan_start_now();
}

static void custom_picked(const char *path)
{
	char p[PATH_MAX], *v[1] = {p};
	snprintf(p, sizeof p, "%s", path);
	scan_begin(SCAN_CUSTOM, v, 1);
}

static void scan_clicked(Widget *w)
{
	(void)w;
	const char *home = getenv("HOME");
	if (r_kind[SCAN_CUSTOM]->value) {
		folder_browse(win, home, custom_picked);
		return;
	}
	if (r_kind[SCAN_FULL]->value) {
		char root[] = "/", *v[1] = {root};
		scan_begin(SCAN_FULL, v, 1);
		return;
	}
	/* quick: where what comes from outside lands, and what starts by itself */
	char dirs[6][PATH_MAX], *v[6];
	int n = 0;
	if (config_user_dir("DOWNLOAD", "Downloads", dirs[n], sizeof dirs[n]))
		n++;
	if (config_user_dir("DESKTOP", "Desktop", dirs[n], sizeof dirs[n]))
		n++;
	snprintf(dirs[n++], PATH_MAX, "%s/.config/autostart", home ? home : "");
	snprintf(dirs[n++], PATH_MAX, "%s/.local/share/applications", home ? home : "");
	snprintf(dirs[n++], PATH_MAX, "%s/.local/bin", home ? home : "");
	int k = 0;
	for (int i = 0; i < n; i++)
		if (access(dirs[i], R_OK) == 0)
			v[k++] = dirs[i];
	scan_begin(SCAN_QUICK, v, k);
}

/* ---------- Update ---------- */

static Job *update_job;
static char update_conf[PATH_MAX + 32];

static void update_line(const char *line, void *arg)
{
	(void)arg;
	if (!*line || !strncmp(line, "WARNING: Your ClamAV installation is OUTDATED", 30))
		return;
	ui_set_text(u_log, line);
	ui_damage(u_log);
}

static void update_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job_cancelled(update_job);
	update_job = NULL;
	unlink(update_conf);
	db_find();
	if (ok)
		ui_set_text(u_log, _("The virus definitions are up to date."));
	else if (!cancelled) {
		char t[900];
		size_t n = strlen(out);
		while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
			n--;
		size_t from = n > 400 ? n - 400 : 0;
		snprintf(t, sizeof t, "%s\n\n%.*s", _("The virus definitions couldn't be updated."), (int)(n - from), out + from);
		ui_set_text(u_log, _("The update didn't finish."));
		ui_message(_("Security Center"), t);
	}
	refresh();
}

/* freshclam, told to keep the definitions in the user's own folder: no root needed, whatever the system has */
static void update_clicked(Widget *w)
{
	(void)w;
	if (update_job) {
		job_cancel(update_job);
		return;
	}
	if (!*freshclam) {
		ui_message(_("Security Center"), _("The program that gets the virus definitions (freshclam) isn't installed.\n"
		                                   "It comes with the clamav package."));
		return;
	}
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	char dir[PATH_MAX];
	if (cache && *cache)
		snprintf(dir, sizeof dir, "%s/deskpad", cache);
	else
		snprintf(dir, sizeof dir, "%s/.cache/deskpad", home ? home : "/tmp");
	mkdirs(dir, 0755);
	snprintf(update_conf, sizeof update_conf, "%s/freshclam-%d.conf", dir, (int)getpid());
	struct passwd *pw = getpwuid(getuid());
	FILE *f = mkdirs(user_db, 0755) == 0 ? fopen(update_conf, "w") : NULL;
	if (!f) {
		ui_message(_("Security Center"), _("The folder for the virus definitions couldn't be made."));
		return;
	}
	fprintf(f, "DatabaseDirectory %s\nDatabaseMirror database.clamav.net\nDatabaseOwner %s\n", user_db,
	        pw ? pw->pw_name : "root");
	fclose(f);
	int n, cap;
	char **v = argv_new(&n, &cap);
	argv_add(&v, &n, &cap, "%s", freshclam);
	argv_add(&v, &n, &cap, "--config-file=%s", update_conf);
	argv_add(&v, &n, &cap, "--datadir=%s", user_db);
	argv_add(&v, &n, &cap, "--stdout");
	argv_add(&v, &n, &cap, "--no-warnings");
	update_job = job_run(v, NULL, NULL, 0, update_line, update_done, NULL);
	if (!update_job) {
		unlink(update_conf);
		ui_message(_("Security Center"), _("The program that gets the virus definitions (freshclam) couldn't be started."));
		return;
	}
	ui_set_text(u_log, _("Connecting..."));
	refresh();
}

/* ---------- History ---------- */

static void history_fill(void)
{
	char **items = calloc((size_t)nheld + 1, sizeof *items);
	const char **icons = calloc((size_t)nheld + 1, sizeof *icons);
	for (int i = 0; items && icons && i < nheld; i++) {
		char when[64], name[NAME_MAX + 1], dir[PATH_MAX];
		when_text(held[i].when, when, sizeof when);
		split_path(held[i].path, name, sizeof name, dir, sizeof dir);
		if (asprintf(&items[i], "%s\t%s\t%s\t%s", held[i].threat, name, when, dir) < 0)
			items[i] = NULL;
		icons[i] = "dialog-warning";
	}
	if (items && icons) {
		ui_set_items(h_list, (const char *const *)items, nheld);
		ui_set_item_icons(h_list, icons, nheld);
	}
	for (int i = 0; items && i < nheld; i++)
		free(items[i]);
	free(items);
	free(icons);
	h_list->value = -1;
}

static void held_drop(int i)
{
	free(held[i].threat);
	free(held[i].path);
	memmove(held + i, held + i + 1, sizeof *held * (size_t)(nheld - i - 1));
	nheld--;
}

static void h_restore_clicked(Widget *w)
{
	(void)w;
	int i = h_list->value;
	if (i < 0 || i >= nheld)
		return;
	char from[PATH_MAX + 64];
	snprintf(from, sizeof from, "%s/%s", q_dir, held[i].id);
	struct stat st;
	if (lstat(held[i].path, &st) == 0) {
		ui_message(_("Security Center"), _("There's a file of that name where it was: it can't be put back over it."));
		return;
	}
	chmod(from, 0600);
	if (move_file(from, held[i].path, (mode_t)held[i].mode) != 0) {
		chmod(from, 0);
		ui_message(_("Security Center"), _("The file couldn't be put back where it was."));
		return;
	}
	held_drop(i);
	held_save();
	refresh();
}

static void remove_answered(int yes, void *arg)
{
	char *target = arg;
	int all = target == NULL;
	if (!yes) {
		free(target);
		return;
	}
	for (int k = nheld - 1; k >= 0; k--)
		if (all || !strcmp(held[k].id, target)) {
			char p[PATH_MAX + 64];
			snprintf(p, sizeof p, "%s/%s", q_dir, held[k].id);
			if (unlink(p) == 0 || errno == ENOENT)
				held_drop(k);
		}
	free(target);
	held_save();
	refresh();
}

static void h_remove_clicked(Widget *w)
{
	(void)w;
	if (h_list->value >= 0 && h_list->value < nheld) {
		char *id = strdup(held[h_list->value].id);
		if (id)
			ui_confirm(_("Security Center"), _("Remove this file for good?"), "dialog-warning", _("Yes"), _("No"),
			           remove_answered, id);
	}
}

static void h_clear_clicked(Widget *w)
{
	(void)w;
	if (nheld)
		ui_confirm(_("Security Center"), _("Remove every file in quarantine for good?"), "dialog-warning", _("Yes"), _("No"),
		           remove_answered, NULL);
}

/* ---------- the window ---------- */

static void refresh(void)
{
	char t[700], when[64];
	/* Home */
	if (!db_time)
		snprintf(t, sizeof t, "%s %s", _("Virus definitions:"), _("none"));
	else {
		when_text(db_time, when, sizeof when);
		if (db_version)
			snprintf(t, sizeof t, _("Virus definitions: version %ld, created on %s"), db_version, when);
		else
			snprintf(t, sizeof t, _("Virus definitions: created on %s"), when);
	}
	ui_set_text(l_defs, t);
	if (!last_time)
		snprintf(t, sizeof t, "%s %s", _("Last scan:"), _("never"));
	else {
		when_text(last_time, when, sizeof when);
		char files[80], found[80];
		snprintf(files, sizeof files, P_("%ld file", "%ld files", (unsigned long)last_files), last_files);
		if (last_threats)
			snprintf(found, sizeof found, P_("%d threat found", "%d threats found", last_threats), last_threats);
		else
			snprintf(found, sizeof found, "%s", _("no threats found"));
		snprintf(t, sizeof t, _("Last scan: %s (%s), %s, %s"), when, kind_name(last_kind), files, found);
	}
	ui_set_text(l_last, t);
	scan_btn->disabled = job != NULL || !*clamscan;
	/* Update */
	if (!db_time)
		snprintf(t, sizeof t, "%s", _("There are no virus definitions on this computer yet."));
	else {
		char sigs[64] = "", ver[64] = "";
		when_text(db_time, when, sizeof when);
		if (db_version)
			snprintf(ver, sizeof ver, "%ld", db_version);
		if (db_sigs)
			snprintf(sigs, sizeof sigs, "%ld", db_sigs);
		snprintf(t, sizeof t, "%s\t%s\n%s\t%s\n%s\t%s\n%s\t%.400s", _("Definitions created on:"), when, _("Definitions version:"),
		         *ver ? ver : "-", _("Signatures:"), *sigs ? sigs : "-", _("Kept in:"), db_dir);
		for (char *p = t; *p; p++)
			if (*p == '\t')
				*p = ' ';
	}
	ui_set_text(u_info, t);
	ui_set_text(u_btn, update_job ? _("Cancel") : _("Update Definitions"));
	/* History */
	history_fill();
	h_restore->disabled = h_remove->disabled = 1;
	h_clear->disabled = !nheld;
	ui_redraw(win);
}

static void history_selected(Widget *w)
{
	int on = w->value >= 0 && w->value < nheld;
	h_restore->disabled = h_remove->disabled = !on;
	ui_redraw(win);
}

static void closed(UiWindow *uw)
{
	(void)uw;
	if (job)
		job_cancel(job);
	if (update_job)
		job_cancel(update_job);
	ui_quit();
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, tabs, page);
	return w;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-security");
	if (ui_init()) {
		fprintf(stderr, "deskpad-security: can't open the display\n");
		return 1;
	}
	const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	char base[PATH_MAX - 64];
	if (data && *data)
		snprintf(base, sizeof base, "%s/deskpad", data);
	else
		snprintf(base, sizeof base, "%s/.local/share/deskpad", home ? home : "");
	snprintf(user_db, sizeof user_db, "%s/clamav", base);
	snprintf(q_dir, sizeof q_dir, "%s/quarantine", base);
	if (in_path("clamscan"))
		snprintf(clamscan, sizeof clamscan, "clamscan");
	if (in_path("freshclam"))
		snprintf(freshclam, sizeof freshclam, "freshclam");
	/* (the daemon: there when its socket is, in one of the usual places) */
	clamd_ok = in_path("clamdscan") && (access("/run/clamav/clamd.ctl", W_OK) == 0 || access("/run/clamav/clamd.sock", W_OK) == 0 ||
	                                    access("/var/run/clamav/clamd.ctl", W_OK) == 0);
	db_find();
	state_load();
	held_load();

	win = ui_window(_("Security Center"), W, H, 1);
	if (!win)
		return 1;
	ui_window_icon(win, draw_icon, 0);
	win->on_close = closed;
	tabs = ui_add(win, UI_TABS, 8, 8, W - 16, H - 16, "");
	const char *const names[] = {_("Overview"), _("Update"), _("History")};
	ui_set_items(tabs, names, 3);
	int px = 22, py = 40, pw = W - 44;
	/* Home */
	banner = on(ui_add(win, UI_CUSTOM, px, py, pw, 66, ""), P_HOME);
	banner->draw = draw_banner;
	on(ui_add(win, UI_GROUP, px, py + 78, pw, 112, _("Scan options")), P_HOME);
	const char *const kinds[3] = {_("Quick: the Downloads folder, the desktop, and what starts by itself"),
	                              _("Full: every file on this computer (it takes a long time)"),
	                              _("Custom: a folder you choose")};
	int sw = ui_text_w(_("Scan Now"), 0) + 20;
	sw = sw < 90 ? 90 : sw;
	for (int i = 0; i < 3; i++) {   /* (the first two the box's width: the button is beside the last only) */
		r_kind[i] = on(ui_add(win, UI_RADIO, px + 14, py + 98 + i * 22, i < 2 ? pw - 28 : pw - 40 - sw, 18, kinds[i]), P_HOME);
		r_kind[i]->group = 1;
	}
	r_kind[0]->value = 1;
	scan_btn = on(ui_add(win, UI_BUTTON, px + pw - 14 - sw, py + 152, sw, 26, _("Scan Now")), P_HOME);
	scan_btn->on_change = scan_clicked;
	on(ui_add(win, UI_GROUP, px, py + 200, pw, 150, _("Status")), P_HOME);
	l_defs = on(ui_add(win, UI_LABEL, px + 14, py + 222, pw - 28, 32, ""), P_HOME);
	l_last = on(ui_add(win, UI_LABEL, px + 14, py + 258, pw - 28, 32, ""), P_HOME);
	l_note = on(ui_add(win, UI_LABEL, px + 14, py + 298, pw - 28, 44,
	                   _("Files are scanned when you ask for it, here or with Scan for Viruses in a file's menu: "
	                     "they aren't watched as they're opened.")), P_HOME);
	/* Update */
	on(ui_add(win, UI_GROUP, px, py, pw, 150, _("Virus definitions")), P_UPDATE);
	u_info = on(ui_add(win, UI_LABEL, px + 14, py + 24, pw - 28, 110, ""), P_UPDATE);
	on(ui_add(win, UI_LABEL, px, py + 166, pw, 48,
	          _("Definitions are what the scanner knows threats by: new ones come out every day. They're downloaded "
	            "from ClamAV into your own folder: no password is needed.")), P_UPDATE);
	u_btn = on(ui_add(win, UI_BUTTON, px, py + 224, 150, 26, ""), P_UPDATE);
	u_btn->on_change = update_clicked;
	u_log = on(ui_add(win, UI_LABEL, px, py + 262, pw, 48, ""), P_UPDATE);
	/* History */
	on(ui_add(win, UI_LABEL, px, py + 2, pw, 16, _("Quarantined items:")), P_HISTORY);
	h_list = on(ui_add(win, UI_LIST, px, py + 22, pw, H - 16 - py - 22 - 52, ""), P_HISTORY);
	h_list->view = UI_VIEW_DETAILS;
	h_list->full_row = 1;
	const char *const cols[] = {_("Threat"), _("File"), _("Date"), _("Folder")};
	const int widths[] = {170, 110, 104, 380}, right[] = {0, 0, 0, 0};
	ui_list_columns(h_list, cols, widths, right, 4);
	h_list->on_change = history_selected;
	int by = H - 16 - 40;
	h_restore = on(ui_add(win, UI_BUTTON, px, by, 90, 23, _("Restore")), P_HISTORY);
	h_restore->on_change = h_restore_clicked;
	h_remove = on(ui_add(win, UI_BUTTON, px + 96, by, 90, 23, _("Remove")), P_HISTORY);
	h_remove->on_change = h_remove_clicked;
	h_clear = on(ui_add(win, UI_BUTTON, px + pw - 100, by, 100, 23, _("Remove All")), P_HISTORY);
	h_clear->on_change = h_clear_clicked;
	(void)l_note;
	ui_show(win);
	refresh();
	if (argc > 2 && !strcmp(argv[1], "--scan"))
		scan_begin(SCAN_CUSTOM, argv + 2, argc - 2);
	ui_run();
	return 0;
}
