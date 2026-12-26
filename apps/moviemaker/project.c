/* The project: its tracks, their events, the media list and the markers; kept in a small text file (.dpv) a line
 * a thing, and undone by keeping the whole of it, written that way, before each change (a project is a few
 * kilobytes: simpler and surer than undoing each kind of edit). */
#define _GNU_SOURCE
#include "mm.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

Project P;
int mm_next_group = 1;

/* ---------- making and freeing ---------- */

void event_free_fields(Event *e)
{
	free(e->path);
	free(e->text);
	e->path = e->text = NULL;
}

static void tracks_free(void)
{
	for (int i = 0; i < P.ntr; i++) {
		for (int k = 0; k < P.tr[i].nev; k++)
			event_free_fields(&P.tr[i].ev[k]);
		free(P.tr[i].ev);
	}
	free(P.tr);
	P.tr = NULL, P.ntr = 0;
	for (int i = 0; i < P.nmedia; i++)
		free(P.media[i]);
	free(P.media);
	P.media = NULL, P.nmedia = 0;
	free(P.mk);
	P.mk = NULL, P.nmk = 0;
}

void project_free(void)
{
	tracks_free();
	undo_clear();
}

Track *track_add(TrackKind kind, int at)
{
	Track *nt = realloc(P.tr, sizeof *nt * (size_t)(P.ntr + 1));
	if (!nt)
		return NULL;
	P.tr = nt;
	if (at < 0 || at > P.ntr)
		at = P.ntr;
	memmove(&P.tr[at + 1], &P.tr[at], sizeof *P.tr * (size_t)(P.ntr - at));
	P.ntr++;
	Track *t = &P.tr[at];
	memset(t, 0, sizeof *t);
	t->kind = kind;
	t->level = 1;
	t->height = kind == TR_VIDEO ? 62 : 56;
	int n = 0;   /* (named after how many of its kind there are) */
	for (int i = 0; i < P.ntr; i++)
		n += P.tr[i].kind == kind;
	snprintf(t->name, sizeof t->name, kind == TR_VIDEO ? _("Video %d") : _("Audio %d"), n);
	return t;
}

void track_remove(int i)
{
	if (i < 0 || i >= P.ntr)
		return;
	for (int k = 0; k < P.tr[i].nev; k++)
		event_free_fields(&P.tr[i].ev[k]);
	free(P.tr[i].ev);
	memmove(&P.tr[i], &P.tr[i + 1], sizeof *P.tr * (size_t)(P.ntr - i - 1));
	P.ntr--;
}

static int ev_cmp(const void *a, const void *b)
{
	const Event *x = a, *y = b;
	return x->start < y->start ? -1 : x->start > y->start;
}

void track_sort(Track *t)
{
	if (t->nev > 1)
		qsort(t->ev, (size_t)t->nev, sizeof *t->ev, ev_cmp);
}

/* ---------- an event's envelope, Pan/Crop and effects at a moment ---------- */

double env_value(const Event *e, double t)
{
	int n = e->n_env;
	if (n <= 0)
		return 1;
	if (t <= e->env[0].t)
		return e->env[0].v;
	for (int i = 1; i < n; i++)
		if (t < e->env[i].t) {   /* (straight from one point to the next) */
			double span = e->env[i].t - e->env[i - 1].t;
			double u = span > 0 ? (t - e->env[i - 1].t) / span : 1;
			return e->env[i - 1].v + (e->env[i].v - e->env[i - 1].v) * u;
		}
	return e->env[n - 1].v;
}

void pan_at(const Event *e, double t, double *zoom, double *px, double *py)
{
	double u = 0;
	if (e->pan_end && e->length > 0) {   /* (eased in and out, as Vegas's smooth keyframes) */
		u = t / e->length;
		u = u < 0 ? 0 : u > 1 ? 1 : u;
		u = e->pan_cut[0] + (1 - e->pan_cut[0] - e->pan_cut[1]) * u;
		u = u * u * (3 - 2 * u);
	}
	*zoom = 1 + e->zoom[0] + (e->zoom[1] - e->zoom[0]) * u;
	*px = e->pan_x[0] + (e->pan_x[1] - e->pan_x[0]) * u;
	*py = e->pan_y[0] + (e->pan_y[1] - e->pan_y[0]) * u;
	if (!e->pan_end)
		*zoom = 1 + e->zoom[0], *px = e->pan_x[0], *py = e->pan_y[0];
}

void pan_split(Event *left, Event *right, double at)
{
	double u = left->pan_cut[0] + (1 - left->pan_cut[0] - left->pan_cut[1]) * at / left->length;
	if (left->pan_end)
		left->pan_cut[1] = 1 - u, right->pan_cut[0] = u;
}

void pan_whole(Event *e)
{
	if (e->pan_cut[0] == 0 && e->pan_cut[1] == 0)
		return;
	double z[2], x[2], y[2];
	for (int k = 0; k < 2; k++)
		pan_at(e, k * e->length, &z[k], &x[k], &y[k]);
	for (int k = 0; k < 2; k++)
		e->zoom[k] = z[k] - 1, e->pan_x[k] = x[k], e->pan_y[k] = y[k], e->pan_cut[k] = 0;
}

int fx_any(const Event *e)
{
	return e->fx_bright != 0 || e->fx_contrast != 0 || e->fx_sat != 0 || e->fx_blur > 0 || e->fx_sepia;
}

Event *event_add(int track, const Event *e)
{
	if (track < 0 || track >= P.ntr)
		return NULL;
	Track *t = &P.tr[track];
	if (t->nev == t->cap) {
		int cap = t->cap ? t->cap * 2 : 8;
		Event *ne = realloc(t->ev, sizeof *ne * (size_t)cap);
		if (!ne)
			return NULL;
		t->ev = ne, t->cap = cap;
	}
	Event *n = &t->ev[t->nev];
	*n = *e;
	n->path = e->path ? strdup(e->path) : NULL;
	n->text = e->text ? strdup(e->text) : NULL;
	if ((e->path && !n->path) || (e->text && !n->text)) {
		event_free_fields(n);
		return NULL;
	}
	static int next_id;
	n->id = ++next_id;
	t->nev++;
	track_sort(t);
	for (int i = 0; i < t->nev; i++)   /* (where it went, sorted) */
		if (t->ev[i].id == next_id)
			return &t->ev[i];
	return NULL;
}

Event *event_find(int id, int *track, int *i)
{
	for (int a = 0; a < P.ntr; a++)
		for (int k = 0; k < P.tr[a].nev; k++)
			if (P.tr[a].ev[k].id == id) {
				if (track)
					*track = a;
				if (i)
					*i = k;
				return &P.tr[a].ev[k];
			}
	return NULL;
}

void env_shift(Event *e, double by)
{
	for (int k = 0; k < e->n_env; k++)
		e->env[k].t += by;
}

void event_remove(int track, int i)
{
	if (track < 0 || track >= P.ntr || i < 0 || i >= P.tr[track].nev)
		return;
	Track *t = &P.tr[track];
	event_free_fields(&t->ev[i]);
	memmove(&t->ev[i], &t->ev[i + 1], sizeof *t->ev * (size_t)(t->nev - i - 1));
	t->nev--;
}

/* ---------- where the files are: also kept relative to the project, so a folder moved or copied with it is
   found ---------- */

static char io_dir[PATH_MAX];   /* (the project file's folder, while it's read or written: "" for none) */
int project_relinked;           /* (files found somewhere else than the project said, at the last load) */

static void set_io_dir(const char *project)
{
	char real[PATH_MAX];
	const char *p = realpath(project, real) ? real : project;
	const char *sl = strrchr(p, '/');
	if (sl && p[0] == '/')
		snprintf(io_dir, sizeof io_dir, "%.*s", (int)(sl == p ? 1 : sl - p), p);
	else
		io_dir[0] = 0;
}

/* a file's path from the project's folder ("clips/a.mp4", "../music/b.ogg"): 0 when there's none to give */
static int rel_path(const char *abs, char *out, size_t n)
{
	if (!*io_dir || abs[0] != '/')
		return 0;
	size_t common = 0, i = 0;   /* (the folders both start with, whole ones only) */
	const char *d = io_dir;
	if (!strcmp(d, "/"))
		common = 1;
	else {
		while (d[i] && d[i] == abs[i])
			i++;
		if (!d[i] && abs[i] == '/')
			common = i + 1;
		else {
			while (i > 0 && d[i - 1] != '/')
				i--;
			common = i;
		}
	}
	size_t u = 0;
	for (const char *q = d + common; *q;) {   /* (one ../ for each of the project's folders left) */
		if (u + 4 >= n)
			return 0;
		memcpy(out + u, "../", 3), u += 3;
		const char *sl = strchr(q, '/');
		q = sl ? sl + 1 : q + strlen(q);
	}
	int w = snprintf(out + u, n - u, "%s", abs + common);
	return w > 0 && (size_t)w < n - u;
}

/* where a file is now: where the project said, else where it is from the project's folder, else beside the
   project (a folder moved with its project, or an older project made elsewhere) */
static const char *locate(const char *abs, const char *rel)
{
	static char found[PATH_MAX];
	char t[PATH_MAX + 512];
	if (access(abs, F_OK) == 0 || !*io_dir)
		return abs;
	const char *base = strrchr(abs, '/');
	const char *tries[2] = {rel && *rel && rel[0] != '/' ? rel : NULL, base ? base + 1 : NULL};
	for (int k = 0; k < 2; k++) {
		if (!tries[k])
			continue;
		snprintf(t, sizeof t, "%s/%s", io_dir, tries[k]);
		if (access(t, F_OK) == 0 && realpath(t, found)) {
			project_relinked++;
			return found;
		}
	}
	return abs;
}

/* a file put somewhere else (Locate File): every use of it follows */
void media_relink(const char *from, const char *to)
{
	char *old = strdup(from);
	if (!old)
		return;
	for (int i = 0; i < P.nmedia; i++)
		if (!strcmp(P.media[i], old)) {
			char *n = strdup(to);
			if (n)
				free(P.media[i]), P.media[i] = n;
		}
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			Event *e = &P.tr[i].ev[k];
			if (e->kind == EV_MEDIA && e->path && !strcmp(e->path, old)) {
				char *n = strdup(to);
				if (n)
					free(e->path), e->path = n;
			}
		}
	free(old);
}

int media_find(const char *path)
{
	for (int i = 0; i < P.nmedia; i++)
		if (!strcmp(P.media[i], path))
			return i;
	return -1;
}

void media_add(const char *path)
{
	if (media_find(path) >= 0)
		return;
	char **nm = realloc(P.media, sizeof *nm * (size_t)(P.nmedia + 1));
	if (!nm)
		return;
	P.media = nm;
	if ((P.media[P.nmedia] = strdup(path)))
		P.nmedia++;
}

void project_new(void)
{
	project_free();
	memset(&P, 0, sizeof P);
	P.w = 1920, P.h = 1080, P.fps_num = 30000, P.fps_den = 1001;
	track_add(TR_VIDEO, -1);
	track_add(TR_VIDEO, -1);
	track_add(TR_AUDIO, -1);
	track_add(TR_AUDIO, -1);
	mm_next_group = 1;
}

double project_fps(void)
{
	return P.fps_den > 0 && P.fps_num > 0 ? (double)P.fps_num / P.fps_den : 30;
}

double frame_snap(double t)
{
	double fps = project_fps();
	return floor(t * fps + 0.5) / fps;
}

double project_length(void)
{
	double end = 0;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].start + P.tr[i].ev[k].length > end)
				end = P.tr[i].ev[k].start + P.tr[i].ev[k].length;
	return end;
}

/* ---------- the file: a line a thing, values key=value, strings quoted ---------- */

typedef struct {
	char *s;
	size_t n, cap;
	int bad;
} Buf;

static void put(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(Buf *b, const char *fmt, ...)
{
	if (b->bad)
		return;
	va_list ap;
	va_start(ap, fmt);
	char tmp[512];
	int k = vsnprintf(tmp, sizeof tmp, fmt, ap);
	va_end(ap);
	if (k < 0 || (size_t)k >= sizeof tmp) {
		b->bad = 1;
		return;
	}
	if (b->n + (size_t)k + 1 > b->cap) {
		size_t cap = b->cap ? b->cap * 2 : 4096;
		while (cap < b->n + (size_t)k + 1)
			cap *= 2;
		char *ns = realloc(b->s, cap);
		if (!ns) {
			b->bad = 1;
			return;
		}
		b->s = ns, b->cap = cap;
	}
	memcpy(b->s + b->n, tmp, (size_t)k + 1);
	b->n += (size_t)k;
}

static void put_str(Buf *b, const char *key, const char *s)   /* key="..." with \ " and newlines escaped */
{
	put(b, " %s=\"", key);
	for (const char *p = s ? s : ""; *p; p++) {
		if (*p == '"' || *p == '\\')
			put(b, "\\%c", *p);
		else if (*p == '\n')
			put(b, "\\n");
		else if ((unsigned char)*p < 32)
			put(b, " ");
		else
			put(b, "%c", *p);
	}
	put(b, "\"");
}

/* (numbers in the C way whatever the language: a comma would split them) */
static void put_num(Buf *b, const char *key, double v)
{
	char t[64];
	snprintf(t, sizeof t, "%.6f", v);
	for (char *p = t; *p; p++)
		if (*p == ',')
			*p = '.';
	char *e = t + strlen(t) - 1;   /* (trailing zeros gone) */
	while (e > t && *e == '0')
		*e-- = 0;
	if (*e == '.')
		*e = 0;
	put(b, " %s=%s", key, t);
}

static const char header[] = "deskpad-video ";   /* (a project's first word, then its version) */
static const char *const tx_names[TX_COUNT] = {"crossfade", "dip", "wipe", "slide", "iris"};

static void put_event(Buf *b, const Event *e)
{
	char rel[PATH_MAX];
	put(b, "event kind=%s", e->kind == EV_MEDIA ? "media" : e->kind == EV_TITLE ? "title" : "color");
	if (e->kind == EV_MEDIA) {
		put_str(b, "path", e->path);
		if (rel_path(e->path, rel, sizeof rel))
			put_str(b, "rel", rel);
	}
	put_num(b, "start", e->start);
	put_num(b, "length", e->length);
	put_num(b, "offset", e->offset);
	put_num(b, "fade_in", e->fade_in);
	put_num(b, "fade_out", e->fade_out);
	put_num(b, "level", e->level);
	put(b, " group=%d trans=%s", e->group, tx_names[e->trans < TX_COUNT ? e->trans : 0]);
	if (e->kind == EV_TITLE) {
		put_str(b, "text", e->text);
		put(b, " size=%d back=%08x", e->size, e->back);
	}
	if (e->kind != EV_MEDIA)
		put(b, " color=%06x", e->color & 0xffffff);
	for (int k = 0; k < 2; k++)   /* (Pan/Crop: the end only when it pans) */
		if (k == 0 || e->pan_end) {
			char key[24];
			if (e->zoom[k] != 0 || e->pan_x[k] != 0 || e->pan_y[k] != 0 || k) {
				snprintf(key, sizeof key, "zoom%d", k), put_num(b, key, e->zoom[k]);
				snprintf(key, sizeof key, "pan_x%d", k), put_num(b, key, e->pan_x[k]);
				snprintf(key, sizeof key, "pan_y%d", k), put_num(b, key, e->pan_y[k]);
			}
		}
	if (e->pan_end)
		put(b, " pan_end=1");
	if (e->pan_end && (e->pan_cut[0] != 0 || e->pan_cut[1] != 0))
		put_num(b, "pan_cut0", e->pan_cut[0]), put_num(b, "pan_cut1", e->pan_cut[1]);
	if (fx_any(e)) {
		put_num(b, "bright", e->fx_bright);
		put_num(b, "contrast", e->fx_contrast);
		put_num(b, "sat", e->fx_sat);
		put_num(b, "blur", e->fx_blur);
		put(b, " sepia=%d", e->fx_sepia != 0);
	}
	if (e->n_env > 0) {   /* ("t:v t:v ...", the C way) */
		char env[ENV_MAX * 32] = "";
		size_t u = 0;
		for (int k = 0; k < e->n_env && u + 32 < sizeof env; k++) {
			int w = snprintf(env + u, sizeof env - u, "%s%.4f:%.4f", k ? " " : "", e->env[k].t, e->env[k].v);
			u += w > 0 ? (size_t)w : 0;
		}
		for (char *q = env; *q; q++)
			if (*q == ',')
				*q = '.';
		put_str(b, "env", env);
	}
	put(b, "\n");
}

static char *serialize(void)
{
	Buf b = {0};
	put(&b, "%s1\n", header);
	put(&b, "video w=%d h=%d fps=%d/%d", P.w, P.h, P.fps_num, P.fps_den);
	put_num(&b, "loop_a", P.loop_a);
	put_num(&b, "loop_b", P.loop_b);
	put(&b, "\n");
	char rel[PATH_MAX];
	for (int i = 0; i < P.nmedia; i++) {
		put(&b, "media");
		put_str(&b, "path", P.media[i]);
		if (rel_path(P.media[i], rel, sizeof rel))
			put_str(&b, "rel", rel);
		put(&b, "\n");
	}
	for (int i = 0; i < P.ntr; i++) {
		Track *t = &P.tr[i];
		put(&b, "track kind=%s", t->kind == TR_VIDEO ? "video" : "audio");
		put_str(&b, "name", t->name);
		put_num(&b, "level", t->level);
		put_num(&b, "pan", t->pan);
		put(&b, " mute=%d solo=%d height=%d\n", t->mute, t->solo, t->height);
		for (int k = 0; k < t->nev; k++)
			put_event(&b, &t->ev[k]);
	}
	for (int i = 0; i < P.nmk; i++) {
		put(&b, "marker");
		put_num(&b, "t", P.mk[i].t);
		put_str(&b, "name", P.mk[i].name);
		put(&b, "\n");
	}
	if (b.bad) {
		free(b.s);
		return NULL;
	}
	return b.s ? b.s : strdup("");
}

/* key=value pairs of a line: *val the start of value (unescaped in place for strings) */
static int next_kv(char **pp, char **key, char **val)
{
	char *p = *pp;
	while (*p == ' ' || *p == '\t')
		p++;
	if (!*p)
		return 0;
	*key = p;
	while (*p && *p != '=' && *p != ' ')
		p++;
	if (*p != '=')
		return 0;
	*p++ = 0;
	if (*p == '"') {
		char *w = ++p;
		*val = w;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) {
				p++;
				*w++ = *p == 'n' ? '\n' : *p;
				p++;
			} else
				*w++ = *p++;
		}
		if (*p == '"')
			p++;
		*w = 0;
	} else {
		*val = p;
		while (*p && *p != ' ')
			p++;
		if (*p)
			*p++ = 0;
	}
	*pp = p;
	return 1;
}

static double num(const char *v)   /* (the C way: '.' whatever the language) */
{
	char *end;
	double d = strtod(v, &end);
	if (*end == '.' || *end == ',') {   /* (a locale whose point is a comma: read by hand) */
		double whole = (double)strtoll(v, &end, 10), frac = 0, scale = 0.1;
		int neg = v[0] == '-';
		for (const char *p = end + 1; *p >= '0' && *p <= '9'; p++, scale /= 10)
			frac += (*p - '0') * scale;
		d = neg ? whole - frac : whole + frac;
	}
	return isfinite(d) ? d : 0;
}

/* the lines of a project file: each one's pairs, after its first word */
static void read_video(char *rest)
{
	char *key, *val;
	while (next_kv(&rest, &key, &val)) {
		if (!strcmp(key, "w"))
			P.w = atoi(val);
		else if (!strcmp(key, "h"))
			P.h = atoi(val);
		else if (!strcmp(key, "fps"))
			sscanf(val, "%d/%d", &P.fps_num, &P.fps_den);
		else if (!strcmp(key, "loop_a"))
			P.loop_a = num(val);
		else if (!strcmp(key, "loop_b"))
			P.loop_b = num(val);
	}
	if (P.w < 16 || P.w > 8192 || P.h < 16 || P.h > 8192)
		P.w = 1920, P.h = 1080;
	if (P.fps_num <= 0 || P.fps_den <= 0 || (double)P.fps_num / P.fps_den > 240)
		P.fps_num = 30000, P.fps_den = 1001;
}

static void read_media(char *rest)
{
	char *key, *val;
	char *path = NULL, *rel = NULL;
	while (next_kv(&rest, &key, &val))
		if (!strcmp(key, "path") && *val)
			path = val;
		else if (!strcmp(key, "rel"))
			rel = val;
	if (path)
		media_add(locate(path, rel));
}

static int read_track(char *rest)   /* (0: no memory for it) */
{
	char *key, *val;
	Track *t = track_add(TR_VIDEO, -1);
	if (!t)
		return 0;
	while (next_kv(&rest, &key, &val)) {
		if (!strcmp(key, "kind"))
			t->kind = strcmp(val, "audio") ? TR_VIDEO : TR_AUDIO;
		else if (!strcmp(key, "name"))
			snprintf(t->name, sizeof t->name, "%s", val);
		else if (!strcmp(key, "level"))
			t->level = num(val);
		else if (!strcmp(key, "pan"))
			t->pan = num(val);
		else if (!strcmp(key, "mute"))
			t->mute = atoi(val) != 0;
		else if (!strcmp(key, "solo"))
			t->solo = atoi(val) != 0;
		else if (!strcmp(key, "height"))
			t->height = atoi(val);
	}
	if (t->height < 30 || t->height > 400)
		t->height = t->kind == TR_VIDEO ? 62 : 56;
	t->level = t->level < 0 ? 0 : t->level > 4 ? 4 : t->level;
	t->pan = t->pan < -1 ? -1 : t->pan > 1 ? 1 : t->pan;
	return 1;
}

/* an event's level by time: "t:v t:v ..." */
static void read_env(Event *e, char *val)
{
	for (char *q = val; *q && e->n_env < ENV_MAX;) {
		char *colon = strchr(q, ':');
		if (!colon)
			break;
		*colon = 0;
		char *sp = strchr(colon + 1, ' ');
		if (sp)
			*sp = 0;
		e->env[e->n_env].t = num(q), e->env[e->n_env].v = num(colon + 1);
		e->n_env++;
		if (!sp)
			break;
		q = sp + 1;
	}
}

/* how an event looks: its text's size, its colours, Pan/Crop, its effects */
static void read_look(Event *e, const char *key, char *val)
{
	if (!strcmp(key, "size"))
		e->size = atoi(val);
	else if (!strcmp(key, "color"))
		e->color = (uint32_t)strtoul(val, NULL, 16) & 0xffffff;
	else if (!strcmp(key, "back"))
		e->back = (uint32_t)strtoul(val, NULL, 16);
	else if (!strncmp(key, "zoom", 4) && (key[4] == '0' || key[4] == '1') && !key[5])
		e->zoom[key[4] - '0'] = num(val);
	else if (!strncmp(key, "pan_x", 5) && (key[5] == '0' || key[5] == '1') && !key[6])
		e->pan_x[key[5] - '0'] = num(val);
	else if (!strncmp(key, "pan_y", 5) && (key[5] == '0' || key[5] == '1') && !key[6])
		e->pan_y[key[5] - '0'] = num(val);
	else if (!strcmp(key, "pan_end"))
		e->pan_end = atoi(val) != 0;
	else if (!strncmp(key, "pan_cut", 7) && (key[7] == '0' || key[7] == '1') && !key[8])
		e->pan_cut[key[7] - '0'] = num(val);
	else if (!strcmp(key, "bright"))
		e->fx_bright = num(val);
	else if (!strcmp(key, "contrast"))
		e->fx_contrast = num(val);
	else if (!strcmp(key, "sat"))
		e->fx_sat = num(val);
	else if (!strcmp(key, "blur"))
		e->fx_blur = num(val);
	else if (!strcmp(key, "sepia"))
		e->fx_sepia = atoi(val) != 0;
	else if (!strcmp(key, "env"))
		read_env(e, val);
}

/* what a file can say of an event, kept to what makes sense */
static void keep_sane(Event *e)
{
	e->fade_in = e->fade_in < 0 ? 0 : e->fade_in > e->length ? e->length : e->fade_in;
	e->fade_out = e->fade_out < 0 ? 0 : e->fade_out > e->length ? e->length : e->fade_out;
	e->size = e->size < 8 ? 8 : e->size > 1000 ? 1000 : e->size;
	for (int k = 0; k < 2; k++) {
		e->zoom[k] = e->zoom[k] < 0 ? 0 : e->zoom[k] > 3 ? 3 : e->zoom[k];
		e->pan_x[k] = e->pan_x[k] < -0.5 ? -0.5 : e->pan_x[k] > 0.5 ? 0.5 : e->pan_x[k];
		e->pan_y[k] = e->pan_y[k] < -0.5 ? -0.5 : e->pan_y[k] > 0.5 ? 0.5 : e->pan_y[k];
	}
	if (!e->pan_end || e->pan_cut[0] < 0 || e->pan_cut[1] < 0 || e->pan_cut[0] + e->pan_cut[1] > 1.00001)
		e->pan_cut[0] = e->pan_cut[1] = 0;
	e->fx_bright = e->fx_bright < -1 ? -1 : e->fx_bright > 1 ? 1 : e->fx_bright;
	e->fx_contrast = e->fx_contrast < -1 ? -1 : e->fx_contrast > 1 ? 1 : e->fx_contrast;
	e->fx_sat = e->fx_sat < -1 ? -1 : e->fx_sat > 1 ? 1 : e->fx_sat;
	e->fx_blur = e->fx_blur < 0 ? 0 : e->fx_blur > 20 ? 20 : e->fx_blur;
	for (int k = 0; k < e->n_env; k++) {   /* (in time order, 0..1. Points outside the event are what trimming it left: the
	                                          envelope's shape inside goes by them) */
		EnvPoint *q = &e->env[k];
		q->v = q->v < 0 ? 0 : q->v > 1 ? 1 : q->v;
		if (k && q->t < e->env[k - 1].t)
			q->t = e->env[k - 1].t;
	}
}

static void read_event(char *rest, int *maxgroup)
{
	char *key, *val;
	Event e = {.level = 1, .size = 96, .color = 0xffffff};
	char *path = NULL, *text = NULL, *rel = NULL;
	while (next_kv(&rest, &key, &val)) {
		if (!strcmp(key, "rel"))
			rel = val;
		else if (!strcmp(key, "kind"))
			e.kind = !strcmp(val, "title") ? EV_TITLE : !strcmp(val, "color") ? EV_COLOR : EV_MEDIA;
		else if (!strcmp(key, "path"))
			path = val;
		else if (!strcmp(key, "text"))
			text = val;
		else if (!strcmp(key, "start"))
			e.start = num(val);
		else if (!strcmp(key, "length"))
			e.length = num(val);
		else if (!strcmp(key, "offset"))
			e.offset = num(val);
		else if (!strcmp(key, "fade_in"))
			e.fade_in = num(val);
		else if (!strcmp(key, "fade_out"))
			e.fade_out = num(val);
		else if (!strcmp(key, "level"))
			e.level = num(val);
		else if (!strcmp(key, "group"))
			e.group = atoi(val), e.group = e.group < 0 || e.group > 1000000000 ? 0 : e.group;
		else if (!strcmp(key, "trans"))
			for (int i = 0; i < TX_COUNT; i++)
				if (!strcmp(val, tx_names[i]))
					e.trans = (TransKind)i;
		read_look(&e, key, val);
	}
	if (e.kind == EV_MEDIA && (!path || !*path))
		return;
	if (!(e.length > 0) || e.start < 0 || e.offset < 0)
		return;
	keep_sane(&e);
	e.path = e.kind == EV_MEDIA ? (char *)locate(path, rel) : NULL;
	e.text = e.kind == EV_TITLE ? (text ? text : "") : NULL;
	if (e.group > *maxgroup)
		*maxgroup = e.group;
	event_add(P.ntr - 1, &e);
}

static void read_marker(char *rest)
{
	char *key, *val;
	Marker m = {0};
	while (next_kv(&rest, &key, &val)) {
		if (!strcmp(key, "t"))
			m.t = num(val);
		else if (!strcmp(key, "name"))
			snprintf(m.name, sizeof m.name, "%s", val);
	}
	Marker *nm = realloc(P.mk, sizeof *nm * (size_t)(P.nmk + 1));
	if (nm)
		P.mk = nm, P.mk[P.nmk++] = m;
}

static void deserialize(char *text)
{
	char *save = NULL, *line = strtok_r(text, "\n", &save);
	tracks_free();
	P.w = 1920, P.h = 1080, P.fps_num = 30000, P.fps_den = 1001;
	P.loop_a = P.loop_b = 0;
	int maxgroup = 0;
	while (line && (line = strtok_r(NULL, "\n", &save))) {
		char *sp = strchr(line, ' ');
		if (!sp)
			continue;
		*sp = 0;
		char *rest = sp + 1;
		if (!strcmp(line, "video"))
			read_video(rest);
		else if (!strcmp(line, "media"))
			read_media(rest);
		else if (!strcmp(line, "track")) {
			if (!read_track(rest))
				break;
		} else if (!strcmp(line, "event") && P.ntr > 0)
			read_event(rest, &maxgroup);
		else if (!strcmp(line, "marker"))
			read_marker(rest);
	}
	mm_next_group = maxgroup + 1;
}

int project_load(const char *path, char *err, size_t errn)
{
	FILE *f = fopen(path, "r");
	if (!f) {
		snprintf(err, errn, "%s", strerror(errno));
		return -1;
	}
	char *text = NULL;
	size_t n = 0, cap = 0;
	char chunk[8192];
	size_t k;
	while ((k = fread(chunk, 1, sizeof chunk, f)) > 0) {
		if (n + k + 1 > cap) {
			cap = (n + k + 1) * 2;
			if (cap > (64u << 20)) {   /* (a project is kilobytes: this isn't one) */
				free(text);
				fclose(f);
				snprintf(err, errn, "%s", _("This isn't a Movie Maker project."));
				return -1;
			}
			char *nt = realloc(text, cap);
			if (!nt) {
				free(text);
				fclose(f);
				snprintf(err, errn, "%s", _("There isn't enough memory."));
				return -1;
			}
			text = nt;
		}
		memcpy(text + n, chunk, k);
		n += k;
	}
	if (ferror(f)) {   /* (read halfway: not opened as if that were all of it) */
		snprintf(err, errn, "%s", strerror(errno));
		free(text);
		fclose(f);
		return -1;
	}
	fclose(f);
	if (text)
		text[n] = 0;
	if (!text || strncmp(text, header, strlen(header))) {   /* (the project there is stays) */
		snprintf(err, errn, "%s", _("This isn't a Movie Maker project."));
		free(text);
		return -1;
	}
	undo_clear();
	set_io_dir(path);
	project_relinked = 0;
	deserialize(text);
	free(text);
	snprintf(P.path, sizeof P.path, "%s", path);
	P.modified = 0;
	return 0;
}

int project_save(const char *path, char *err, size_t errn)
{
	set_io_dir(path);
	char *text = serialize();
	if (!text) {
		snprintf(err, errn, "%s", _("There isn't enough memory."));
		return -1;
	}
	char tmp[4200];
	snprintf(tmp, sizeof tmp, "%.4090s.~dpv%d", path, (int)getpid());   /* (written beside it, then put in its place) */
	FILE *f = fopen(tmp, "w");
	int ok = f && fputs(text, f) >= 0;
	if (f)
		ok = (fflush(f) == 0 && fsync(fileno(f)) == 0) & ok, ok = (fclose(f) == 0) & ok;
	free(text);
	if (!ok || rename(tmp, path) != 0) {
		snprintf(err, errn, "%s", strerror(errno));
		unlink(tmp);
		return -1;
	}
	if (path != P.path)
		snprintf(P.path, sizeof P.path, "%s", path);
	P.modified = 0;
	return 0;
}

/* ---------- undo ---------- */

#define UNDO_MAX 100

typedef struct {
	char *state;
	char what[64];
} Step;

static Step undos[UNDO_MAX], redos[UNDO_MAX];
static int nundo, nredo;

static void step_free(Step *s)
{
	free(s->state);
	s->state = NULL;
}

void undo_clear(void)
{
	for (int i = 0; i < nundo; i++)
		step_free(&undos[i]);
	for (int i = 0; i < nredo; i++)
		step_free(&redos[i]);
	nundo = nredo = 0;
}

void undo_push(const char *what)
{
	char *s = serialize();
	if (!s)
		return;
	if (nundo == UNDO_MAX) {
		step_free(&undos[0]);
		memmove(undos, undos + 1, sizeof *undos * (UNDO_MAX - 1));
		nundo--;
	}
	undos[nundo].state = s;
	snprintf(undos[nundo].what, sizeof undos[nundo].what, "%s", what);
	nundo++;
	for (int i = 0; i < nredo; i++)
		step_free(&redos[i]);
	nredo = 0;
	P.modified = 1;
}

/* (the state now kept on the other stack, the one popped put in place) */
static int swap(Step *from, int *nfrom, Step *to, int *nto)
{
	if (!*nfrom)
		return 0;
	char *now = serialize();
	if (!now)
		return 0;
	Step s = from[--*nfrom];
	if (*nto == UNDO_MAX) {
		step_free(&to[0]);
		memmove(to, to + 1, sizeof *to * (UNDO_MAX - 1));
		--*nto;
	}
	to[*nto].state = now;
	snprintf(to[*nto].what, sizeof to[*nto].what, "%s", s.what);
	++*nto;
	deserialize(s.state);
	step_free(&s);
	P.modified = 1;
	return 1;
}

int undo(void) { return swap(undos, &nundo, redos, &nredo); }
int redo(void) { return swap(redos, &nredo, undos, &nundo); }
const char *undo_name(void) { return nundo ? undos[nundo - 1].what : NULL; }
const char *redo_name(void) { return nredo ? redos[nredo - 1].what : NULL; }

/* ---------- a copy for the threads ---------- */

void project_snapshot_free(Project *p)
{
	if (!p)
		return;
	for (int i = 0; i < p->ntr; i++) {
		for (int k = 0; k < p->tr[i].nev; k++)
			event_free_fields(&p->tr[i].ev[k]);
		free(p->tr[i].ev);
	}
	free(p->tr);
	free(p);
}

Project *project_snapshot(void)
{
	Project *p = calloc(1, sizeof *p);
	if (!p)
		return NULL;
	p->w = P.w, p->h = P.h, p->fps_num = P.fps_num, p->fps_den = P.fps_den;
	p->loop_a = P.loop_a, p->loop_b = P.loop_b;
	if (P.ntr && !(p->tr = calloc((size_t)P.ntr, sizeof *p->tr))) {
		free(p);
		return NULL;
	}
	for (int i = 0; i < P.ntr; i++, p->ntr++) {
		Track *d = &p->tr[i];
		*d = P.tr[i];
		d->ev = NULL, d->nev = d->cap = 0;
		if (!P.tr[i].nev)
			continue;
		if (!(d->ev = calloc((size_t)P.tr[i].nev, sizeof *d->ev))) {
			p->ntr++;
			project_snapshot_free(p);
			return NULL;
		}
		for (int k = 0; k < P.tr[i].nev; k++, d->nev++) {
			Event *e = &d->ev[k];
			*e = P.tr[i].ev[k];
			e->path = e->path ? strdup(e->path) : NULL;
			e->text = e->text ? strdup(e->text) : NULL;
			if ((P.tr[i].ev[k].path && !e->path) || (P.tr[i].ev[k].text && !e->text)) {
				d->nev++;
				p->ntr++;
				project_snapshot_free(p);
				return NULL;
			}
		}
		d->cap = d->nev;
	}
	return p;
}
