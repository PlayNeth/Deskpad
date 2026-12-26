/* Movie Maker's project: saved and loaded back the same (strings with quotes, backslashes, newlines and UTF-8;
   numbers in a locale whose decimal point is a comma), undo and redo, snapshots, damaged files refused.
   Prints problems only. */
#include "mm.h"
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); bad = 1; } } while (0)

/* (what the UI's other files give; not under test) */
void mm_changed(const char *what) { (void)what; }
void mm_status(const char *s) { (void)s; }

static char *slurp(const char *p)
{
	FILE *f = fopen(p, "r");
	if (!f)
		return NULL;
	char *b = calloc(1, 1 << 20);
	size_t n = fread(b, 1, (1 << 20) - 1, f);
	b[n] = 0;
	fclose(f);
	return b;
}

static void build(void)
{
	project_new();
	P.w = 1280, P.h = 720, P.fps_num = 25, P.fps_den = 1, P.loop_a = 1.5, P.loop_b = 7.25;
	media_add("/tmp/a b/\"quoted\" \\back.mp4");
	media_add("/tmp/ção.mkv");
	Event e = {.kind = EV_MEDIA, .path = "/tmp/a b/\"quoted\" \\back.mp4", .start = 0.04, .length = 3.333333, .offset = 1.25,
	           .fade_in = 0.5, .fade_out = 0.25, .level = 0.8, .group = 3, .trans = TX_IRIS};
	event_add(0, &e);
	Event t = {.kind = EV_TITLE, .start = 2, .length = 5, .level = 1, .text = "Linha 1 \"x\"\nLinha 2 \\ ção", .color = 0xffd800,
	           .back = 0x801a2a5e, .size = 110};
	event_add(1, &t);
	Event c = {.kind = EV_COLOR, .start = 10, .length = 2, .level = 0.5, .color = 0x123456};
	event_add(0, &c);
	e.start = 0, e.offset = 0, e.group = 3;
	event_add(2, &e);
	P.tr[2].level = 0.5, P.tr[2].pan = -0.3, P.tr[2].mute = 1, P.tr[3].solo = 1, P.tr[1].height = 90;
	snprintf(P.tr[0].name, sizeof P.tr[0].name, "Câmera \"A\"");
	Marker *m = malloc(sizeof *m * 2);
	m[0] = (Marker){4.5, "Abertura"}, m[1] = (Marker){9, "Fim \"x\""};
	P.mk = m, P.nmk = 2;
}

static int same_event(const Event *a, const Event *b)
{
	return a->kind == b->kind && fabs(a->start - b->start) < 1e-6 && fabs(a->length - b->length) < 1e-6 &&
	       fabs(a->offset - b->offset) < 1e-6 && fabs(a->fade_in - b->fade_in) < 1e-6 && fabs(a->fade_out - b->fade_out) < 1e-6 &&
	       fabs(a->level - b->level) < 1e-6 && a->group == b->group && a->trans == b->trans &&
	       ((!a->path && !b->path) || (a->path && b->path && !strcmp(a->path, b->path))) &&
	       ((!a->text && !b->text) || (a->text && b->text && !strcmp(a->text, b->text))) &&
	       (a->kind == EV_MEDIA || (a->color == b->color)) && (a->kind != EV_TITLE || (a->size == b->size && a->back == b->back));
}

static void compare(const Project *a, const Project *b, const char *what)
{
	CHECK(a->w == b->w && a->h == b->h && a->fps_num == b->fps_num && a->fps_den == b->fps_den, "%s: size", what);
	CHECK(fabs(a->loop_a - b->loop_a) < 1e-6 && fabs(a->loop_b - b->loop_b) < 1e-6, "%s: loop", what);
	CHECK(a->ntr == b->ntr, "%s: tracks %d %d", what, a->ntr, b->ntr);
	for (int i = 0; i < a->ntr && i < b->ntr; i++) {
		const Track *x = &a->tr[i], *y = &b->tr[i];
		CHECK(x->kind == y->kind && !strcmp(x->name, y->name) && fabs(x->level - y->level) < 1e-6 && fabs(x->pan - y->pan) < 1e-6 &&
		          x->mute == y->mute && x->solo == y->solo && x->height == y->height, "%s: track %d", what, i);
		CHECK(x->nev == y->nev, "%s: track %d events %d %d", what, i, x->nev, y->nev);
		for (int k = 0; k < x->nev && k < y->nev; k++)
			CHECK(same_event(&x->ev[k], &y->ev[k]), "%s: track %d event %d", what, i, k);
	}
}

int main(void)
{
	setlocale(LC_ALL, "pt_BR.UTF-8");   /* (a comma for the decimal point: the file must not care) */
	setlocale(LC_NUMERIC, "pt_BR.UTF-8");
	char err[256], path[] = "/tmp/projtest.dpv";
	build();
	Project *before = project_snapshot();
	CHECK(before != NULL, "snapshot");
	CHECK(project_save(path, err, sizeof err) == 0, "save: %s", err);
	char *text = slurp(path);
	CHECK(text && !strstr(text, "0,04"), "a number written with a comma");
	CHECK(P.modified == 0, "modified after save");
	project_new();
	CHECK(project_load(path, err, sizeof err) == 0, "load: %s", err);
	compare(before, &P, "load");
	CHECK(P.nmk == 2 && !strcmp(P.mk[1].name, "Fim \"x\"") && fabs(P.mk[0].t - 4.5) < 1e-9, "markers");
	CHECK(P.nmedia == 2 && !strcmp(P.media[0], "/tmp/a b/\"quoted\" \\back.mp4"), "media list");
	CHECK(!strcmp(P.path, path), "path");
	/* (saved again: the very same file) */
	CHECK(project_save("/tmp/projtest2.dpv", err, sizeof err) == 0, "save 2");
	char *t2 = slurp("/tmp/projtest2.dpv");
	CHECK(text && t2 && !strcmp(text, t2), "a second save differs");
	free(t2);
	/* undo and redo */
	undo_push("one");
	P.tr[0].ev[0].start = 99;
	undo_push("two");
	event_remove(0, 0);
	CHECK(!strcmp(undo_name(), "two"), "undo name");
	CHECK(undo() && P.tr[0].nev == 2, "undo two: %d events", P.tr[0].nev);
	CHECK(undo(), "undo one");
	compare(before, &P, "after undo");
	CHECK(!strcmp(P.path, "/tmp/projtest2.dpv"), "path kept through undo");   /* (the second save was a Save As) */
	CHECK(redo() && redo(), "redo");
	CHECK(P.tr[0].nev == 1, "redo: %d", P.tr[0].nev);
	CHECK(!redo(), "redo past the end");
	/* the snapshot is a copy: changing the project doesn't change it */
	Project *s = project_snapshot();
	P.tr[1].ev[0].text[0] = 'X';
	CHECK(s->tr[1].ev[0].text[0] == 'L', "snapshot shares a string");
	project_snapshot_free(s);
	/* damaged and foreign files refused, the project there is left as it was */
	FILE *f = fopen("/tmp/projtest3.dpv", "w");
	fputs("not a project\n", f);
	fclose(f);
	CHECK(project_load("/tmp/projtest3.dpv", err, sizeof err) != 0, "junk accepted");
	CHECK(P.ntr == 4 && P.tr[0].nev == 1 && !strcmp(P.path, "/tmp/projtest2.dpv") && undo_name(), "junk: the project there was is gone");
	f = fopen("/tmp/projtest3.dpv", "w");
	fputs("deskpad-video 1\nvideo w=99999 h=-5 fps=0/0\ntrack kind=video name=\"x\nevent kind=media start=-1 length=2 path=\"a\"\n"
	      "event kind=media length=0 path=\"b\"\nevent kind=title start=1 length=1e999 text=\"t\"\nevent kind=media start=1 length=2\n"
	      "track kind=audio height=99999 level=nan pan=7\nevent kind=color start=0 length=1 color=zz fade_in=-3 fade_out=50\n", f);
	fclose(f);
	CHECK(project_load("/tmp/projtest3.dpv", err, sizeof err) == 0, "odd file refused");
	CHECK(P.w == 1920 && P.h == 1080 && P.fps_num == 30000, "bad sizes kept");
	CHECK(P.ntr == 2 && P.tr[0].nev == 0, "bad events kept: %d", P.ntr ? P.tr[0].nev : -1);
	CHECK(P.ntr == 2 && P.tr[1].nev == 1 && P.tr[1].ev[0].fade_in == 0 && P.tr[1].ev[0].fade_out == 1, "fades clamped");
	CHECK(P.ntr == 2 && P.tr[1].pan == 1 && P.tr[1].height == 56, "track values clamped");
	/* Pan/Crop, Video FX and an envelope: kept through a save, a load and an undo step */
	project_new();
	Event fx = {.kind = EV_MEDIA, .path = "/tmp/x.mp4", .start = 1, .length = 4, .level = 1, .zoom = {0.5, 1.25},
	            .pan_x = {-0.1, 0.2}, .pan_y = {0.05, -0.3}, .pan_end = 1, .fx_bright = 0.2, .fx_contrast = -0.4,
	            .fx_sat = -1, .fx_blur = 6, .fx_sepia = 1, .n_env = 3, .env = {{0, 1}, {1.5, 0.25}, {4, 0.8}}};
	event_add(0, &fx);
	CHECK(project_save("/tmp/projtest4.dpv", err, sizeof err) == 0, "fx save");
	CHECK(project_load("/tmp/projtest4.dpv", err, sizeof err) == 0, "fx load");
	const Event *g = P.tr[0].nev ? &P.tr[0].ev[0] : NULL;
	CHECK(g && fabs(g->zoom[0] - 0.5) < 1e-6 && fabs(g->zoom[1] - 1.25) < 1e-6 && fabs(g->pan_x[1] - 0.2) < 1e-6 &&
	          fabs(g->pan_y[1] + 0.3) < 1e-6 && g->pan_end, "pan/crop kept");
	CHECK(g && fabs(g->fx_bright - 0.2) < 1e-6 && fabs(g->fx_contrast + 0.4) < 1e-6 && g->fx_sat == -1 && g->fx_blur == 6 &&
	          g->fx_sepia, "fx kept");
	CHECK(g && g->n_env == 3 && fabs(g->env[1].t - 1.5) < 1e-4 && fabs(g->env[1].v - 0.25) < 1e-4, "envelope kept");
	Event cut = *g;   /* (its first second trimmed: the envelope stays where it was, what's before the event kept) */
	cut.path = strdup(g->path), cut.start = 2, cut.length = 3, env_shift(&cut, -1);
	CHECK(fabs(env_value(&cut, 0.5) - env_value(g, 1.5)) < 1e-6 && fabs(env_value(&cut, 0) - 0.5) < 1e-6, "an envelope moved by a trim");
	project_new(), event_add(0, &cut), free(cut.path);
	CHECK(project_save("/tmp/projtest4.dpv", err, sizeof err) == 0 && project_load("/tmp/projtest4.dpv", err, sizeof err) == 0, "trimmed");
	CHECK(fabs(env_value(&P.tr[0].ev[0], 0) - 0.5) < 1e-4, "a trimmed event's envelope squashed by a save");
	project_new(), event_add(0, &fx), g = &P.tr[0].ev[0];
	CHECK(g && fabs(env_value(g, 0.75) - 0.625) < 1e-4 && fabs(env_value(g, 10) - 0.8) < 1e-4, "envelope values");
	double z, px, py;
	if (g) {
		pan_at(g, 0, &z, &px, &py);
		CHECK(fabs(z - 1.5) < 1e-6 && fabs(px + 0.1) < 1e-6, "pan at the start");
		pan_at(g, 4, &z, &px, &py);
		CHECK(fabs(z - 2.25) < 1e-6 && fabs(py + 0.3) < 1e-6, "pan at the end");
	}
	if (g) {   /* (split, saved and opened: each half shows what the whole did then) */
		Event half[2] = {*g, *g};
		pan_split(&half[0], &half[1], 1.5);
		half[0].length = 1.5, half[1].length = 2.5;
		half[1].path = half[0].path = NULL, half[0].kind = half[1].kind = EV_COLOR;
		Event whole = *g;
		whole.path = NULL;
		project_new();
		event_add(0, &half[0]), event_add(1, &half[1]);
		CHECK(project_save("/tmp/projtest4.dpv", err, sizeof err) == 0 && project_load("/tmp/projtest4.dpv", err, sizeof err) == 0, "split pan");
		for (double t = 0; t < 4; t += 0.25) {
			double z2, px2, py2;
			const Event *h = &P.tr[t >= 1.5].ev[0];
			pan_at(&whole, t, &z, &px, &py), pan_at(h, t >= 1.5 ? t - 1.5 : t, &z2, &px2, &py2);
			CHECK(fabs(z - z2) < 1e-4 && fabs(px - px2) < 1e-4 && fabs(py - py2) < 1e-4, "split pan at %g: %g, not %g", t, z2, z);
		}
		Event own = half[1];
		pan_whole(&own), pan_at(&half[1], 2.5, &z, &px, &py);
		CHECK(own.pan_cut[0] == 0 && fabs(own.zoom[1] + 1 - z) < 1e-9 && fabs(own.pan_x[1] - px) < 1e-9, "a split pan's own ends");
		project_new();
		event_add(0, &fx);
	}
	undo_push("x");
	P.tr[0].ev[0].fx_blur = 0;
	CHECK(undo() && P.tr[0].ev[0].fx_blur == 6, "fx through undo");
	unlink("/tmp/projtest4.dpv");
	/* a project moved with its files: found from where it is now (inside its folder, and a folder beside it) */
	if (system("rm -rf /tmp/projrel /tmp/projrel2 && mkdir -p /tmp/projrel/A/clips /tmp/projrel/music && "
	       "touch /tmp/projrel/A/clips/x.mp4 /tmp/projrel/music/y.ogg") != 0)
		printf("FAIL setup\n"), bad = 1;
	project_new();
	media_add("/tmp/projrel/A/clips/x.mp4");
	media_add("/tmp/projrel/music/y.ogg");
	Event mv = {.kind = EV_MEDIA, .path = "/tmp/projrel/music/y.ogg", .start = 0, .length = 2, .level = 1};
	event_add(2, &mv);
	CHECK(project_save("/tmp/projrel/A/p.dpv", err, sizeof err) == 0, "save for moving: %s", err);
	char *saved = slurp("/tmp/projrel/A/p.dpv");
	CHECK(saved && strstr(saved, "rel=\"clips/x.mp4\"") && strstr(saved, "rel=\"../music/y.ogg\""), "relative paths: %s",
	      saved ? saved : "-");
	free(saved);
	rename("/tmp/projrel", "/tmp/projrel2");
	CHECK(project_load("/tmp/projrel2/A/p.dpv", err, sizeof err) == 0, "moved load: %s", err);
	CHECK(P.nmedia == 2 && !strcmp(P.media[0], "/tmp/projrel2/A/clips/x.mp4") && !strcmp(P.media[1], "/tmp/projrel2/music/y.ogg"),
	      "moved media: %s %s", P.nmedia > 0 ? P.media[0] : "-", P.nmedia > 1 ? P.media[1] : "-");
	CHECK(P.tr[2].nev == 1 && !strcmp(P.tr[2].ev[0].path, "/tmp/projrel2/music/y.ogg"), "moved event: %s",
	      P.tr[2].nev ? P.tr[2].ev[0].path : "-");
	CHECK(project_relinked > 0, "relinked not counted");
	/* an older project, no relative paths: a file beside it found by its name; one that's gone left as it was */
	f = fopen("/tmp/projrel2/A/old.dpv", "w");
	fputs("deskpad-video 1\nmedia path=\"/elsewhere/x.mp4\"\nmedia path=\"/elsewhere/gone.mp4\"\n", f);
	fclose(f);
	if (system("cp /tmp/projrel2/A/clips/x.mp4 /tmp/projrel2/A/x.mp4") != 0)
		printf("FAIL setup\n"), bad = 1;
	CHECK(project_load("/tmp/projrel2/A/old.dpv", err, sizeof err) == 0, "old load");
	CHECK(P.nmedia == 2 && !strcmp(P.media[0], "/tmp/projrel2/A/x.mp4") && !strcmp(P.media[1], "/elsewhere/gone.mp4"),
	      "old media: %s %s", P.nmedia > 0 ? P.media[0] : "-", P.nmedia > 1 ? P.media[1] : "-");
	/* Locate File: every use follows */
	media_relink("/elsewhere/gone.mp4", "/tmp/projrel2/music/y.ogg");
	CHECK(!strcmp(P.media[1], "/tmp/projrel2/music/y.ogg"), "relink");
	if (system("rm -rf /tmp/projrel2") != 0)
		printf("FAIL cleanup\n"), bad = 1;
	project_snapshot_free(before);
	free(text);
	project_free();
	unlink(path), unlink("/tmp/projtest2.dpv"), unlink("/tmp/projtest3.dpv");
	return bad;
}
