/* The Preview Pane (View > Preview Pane, Alt+P): beside the files, what's in the one that's chosen. A picture, a film's
 * frame, a document's first page or a sound's cover; a text's beginning; and of anything else, or of several files,
 * what they are and how big. All that's read of them is read elsewhere (peek.c): here it's only shown. */
#define _GNU_SOURCE
#include "window.h"
#include "image.h"
#include "peek.h"
#include "util.h"

#include <X11/cursorfont.h>
#include <math.h>
#include <signal.h>
#include <sys/prctl.h>
#include <unistd.h>

#define LEAST_W 120      /* (the pane's) */
#define LEAST_LIST 200   /* (what's left for the files, or there's no pane) */
#define SPLIT 5
#define EDGE 10          /* (round what's in it) */
#define BUTTON_H 23
#define ICON 48
#define MAX_LINES 4

int show_preview, preview_w = 220;

static Widget *split, *pane_w, *text_w, *play_b;

/* what's chosen, as the list has it */
typedef struct {
	int n, load;                      /* (load: it's a file to be looked into) */
	char path[PATH_MAX], name[NAME_MAX + 64], icon[128], type[128], lines[3][300];
	int kind;
	long long mtime, size;
} Chosen;
static Chosen now;
static Peek peek;                     /* (and what's in it, once that's known) */
static int waiting;                   /* (it isn't yet: 1, nothing's shown for a moment; 2, what it is meanwhile) */
static long long moved_at;            /* (when another was chosen last) */
static Image fitted;                  /* (the picture, as big as it's shown) */

/* the text's lines as they're broken at this width */
typedef struct { int at, len, para; } Line;
static Line *line_;
static int nline, cline, line_w;
static UiBar bar;
static BFont *mono;

/* the sound being played: Media Player's engine, in a process of its own */
static int play_fd = -1;
static pid_t play_pid = -1;

/* ---------- playing a sound ---------- */

static void play_shown(void)
{
	ui_set_text(play_b, play_pid > 0 ? _("Stop") : _("Play"));
	ui_damage(play_b);
}

static void play_stop(void)
{
	if (play_pid <= 0)
		return;
	piped_stop(&play_fd, &play_pid);
	play_shown();
}

static void play_over(void *arg)   /* (it says nothing: that it can be read is that it's ended) */
{
	(void)arg;
	char t[64];
	if (read(play_fd, t, sizeof t) <= 0)
		play_stop();
}

static void play_clicked(Widget *w)
{
	(void)w;
	win->focus = list;   /* (the arrows go on choosing files) */
	if (play_pid > 0) {
		play_stop();
		return;
	}
	if (piped_start(&play_fd, &play_pid)) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);   /* (Explorer closed: silence) */
		execlp("deskpad-media", "deskpad-media", "--play", now.path, (char *)NULL);
		_exit(127);
	}
	if (play_fd >= 0)
		ui_watch(play_fd, play_over, NULL);
	play_shown();
	ui_redraw(win);
}

/* ---------- where things are ---------- */

static void more_room(void *arg);

static int on(void) { return pane_w && !split->hidden; }

static void content_place(void)   /* (which of the pane's widgets is there: a text has its own) */
{
	int there = on(), text = there && peek.what == PEEK_TEXT;
	text_w->hidden = !text, pane_w->hidden = !there || text;
	play_b->hidden = !there || peek.what != PEEK_SOUND;
	if (!play_b->hidden) {
		int a = ui_text_w(_("Play"), 0), b = ui_text_w(_("Stop"), 0), w = imax(75, imax(a, b) + 20);
		play_b->w = imin(w, pane_w->w - 2 * EDGE), play_b->h = BUTTON_H;
		play_b->x = pane_w->x + (pane_w->w - play_b->w) / 2, play_b->y = pane_w->y + pane_w->h - EDGE - BUTTON_H;
	}
}

/* the room a picture has over n lines of words */
static void picture_room(int n, int *w, int *h)
{
	*w = pane_w->w - 2 * EDGE;
	*h = pane_w->h - 2 * EDGE - n * (font_height(ui_font(0)) + 2) - 6 - (peek.what == PEEK_SOUND ? BUTTON_H + EDGE : 0);
}

int preview_layout(int x, int y, int w, int h)
{
	int room = imin(preview_w, w - LEAST_LIST - SPLIT), there = show_preview && !props_only && room >= LEAST_W && h >= 60;
	split->hidden = !there;
	if (there) {
		pane_w->x = text_w->x = x + w - room, pane_w->y = text_w->y = y;
		pane_w->w = text_w->w = room, pane_w->h = text_w->h = h;
		split->x = x + w - room - SPLIT, split->y = y, split->w = SPLIT, split->h = h;
	}
	content_place();
	preview_follow();
	ui_timer_cancel(more_room, NULL);
	if (there && peek.pic.px)
		ui_timer(300, more_room, NULL);   /* (once it's stopped being dragged) */
	return there ? w - room - SPLIT : w;
}

/* ---------- what's chosen ---------- */

static void forget(void)
{
	peek_free(&peek);
	free(fitted.px), fitted = (Image){0};
	nline = line_w = 0, bar.first = 0;
}

static void slow(void *arg)   /* (it takes a while: its icon and what it is, till it comes) */
{
	(void)arg;
	if (waiting == 1) {
		waiting = 2;
		ui_damage(pane_w);
	}
}

static void ask(void *arg)
{
	(void)arg;
	if (!on() || !now.load)
		return;
	int w, h;
	picture_room(2, &w, &h);
	peek_ask(now.path, now.type, now.kind, dpx(w), dpx(h));
}

static void more_room(void *arg)   /* (more of the picture would show now than was read: read again) */
{
	(void)arg;
	const Thumb *t = &peek.pic;
	int w, h;
	if (!on() || !t->px)
		return;
	picture_room(2, &w, &h);
	int side = imax(t->w, t->h), page = !t->full_w, W = page ? t->w : t->full_w, H = page ? t->h : t->full_h;
	double k = fmin((double)dpx(w) / W, (double)dpx(h) / H);
	if (side >= 256 && side < 1024 && imax(W, H) * (page ? k : fmin(1, k)) > side + 1)   /* (a page has no size of its own) */
		ask(NULL);
}

static void come(Peek *p)
{
	ui_timer_cancel(slow, NULL);
	int first = bar.first;
	if (peek.what != p->what || p->what != PEEK_TEXT)
		first = 0;
	forget();
	peek = *p, *p = (Peek){0};
	waiting = 0, bar.first = first;   /* (the same text, changed: as far down as it was) */
	if (peek.what != PEEK_SOUND)
		play_stop();
	content_place();
	ui_redraw(win);
}

static void size_line(char *out, size_t n, const int *sel, int k, const char *label)
{
	char t[80];
	int counting = 0;
	fs_size_text(selection_size(sel, k, &counting), t, sizeof t);
	setf(out, n, "%s %s%s", label, t, counting ? "..." : "");
}

static void look(Chosen *c)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	*c = (Chosen){.n = n};
	if (n > 1) {
		setf(c->name, sizeof c->name, P_("%d item selected", "%d items selected", n), n);
		setf(c->icon, sizeof c->icon, "edit-copy");
		if (!in_computer)
			size_line(c->lines[0], sizeof c->lines[0], sel, n, _("Total size:"));
	} else if (n == 1) {
		int i = sel[0];
		const Entry *e = &ents[i];
		path_of(i, c->path, sizeof c->path);
		setf(c->name, sizeof c->name, "%s", e->name);
		setf(c->icon, sizeof c->icon, "%s", e->icon ? e->icon : e->dir ? "folder" : "text-x-generic");
		setf(c->type, sizeof c->type, "%s", e->type ? e->type : "");
		setf(c->lines[0], sizeof c->lines[0], "%s", e->desc ? e->desc : "");
		if (in_computer) {
			if (i < MAX_VOLUMES && vol_mounted[i] && vol_total[i]) {
				char t[64];
				disk_size_text(vol_free[i], t, sizeof t);
				setf(c->lines[1], sizeof c->lines[1], "%s %s", _("Free space:"), t);
				disk_size_text(vol_total[i], t, sizeof t);
				setf(c->lines[2], sizeof c->lines[2], "%s %s", _("Total size:"), t);
			}
			return;
		}
		char when[64];
		size_line(c->lines[1], sizeof c->lines[1], sel, 1, _("Size:"));
		i18n_when(e->mtime, when, sizeof when);
		setf(c->lines[2], sizeof c->lines[2], "%s %s", _("Modified:"), when);
		c->kind = e->kind, c->mtime = (long long)e->mtime, c->size = (long long)e->size;
		c->load = !e->dir && *c->path && !in_trash;   /* (what's thrown away gets no thumbnail, here as in the views) */
	}
}

void preview_follow(void)
{
	if (!pane_w)
		return;
	if (!on()) {
		if (now.n || waiting) {
			peek_drop(), ui_timer_cancel(ask, NULL), ui_timer_cancel(slow, NULL);
			play_stop(), forget();
			now = (Chosen){0}, waiting = 0;
			content_place();
		}
		return;
	}
	static Chosen c;
	look(&c);
	int same = c.n == now.n && !strcmp(c.path, now.path), as_it_was = same && c.load == now.load && c.mtime == now.mtime && c.size == now.size;
	if (as_it_was && !strcmp(c.name, now.name) && !strcmp(c.icon, now.icon) && !memcmp(c.lines, now.lines, sizeof c.lines))
		return;
	now = c;
	if (!as_it_was) {   /* (what was asked about before isn't wanted; the same file, changed, stays till it's read again) */
		long long t = now_ms();
		int fast = t - moved_at < 250;
		moved_at = t;
		peek_drop(), ui_timer_cancel(ask, NULL), ui_timer_cancel(slow, NULL);
		if (!same || !now.load)
			forget(), play_stop(), waiting = !now.load ? 0 : fast ? 2 : 1;
		if (now.load && fast)   /* (going through them with an arrow held: nothing's read till it stops) */
			ui_timer(120, ask, NULL);
		else if (now.load)
			ask(NULL);
		if (now.load)
			ui_timer(400, slow, NULL);
		content_place();
		ui_redraw(win);
		return;
	}
	ui_damage(pane_w);
}

/* ---------- drawn ---------- */

static void time_line(char *out, size_t n, double s)
{
	long t = s > 0 && s < 1e8 ? (long)(s + 0.5) : 0;
	if (t >= 3600)
		setf(out, n, "%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60);
	else
		setf(out, n, "%ld:%02ld", t / 60, t % 60);
}

/* words in the middle, on as many lines as they take (most at most, the last one cut with "..."): how tall they are
   (s NULL: only that) */
static int words(Surface *s, BFont *f, int x, int y, int w, const char *t, int most, RGB c)
{
	int lh = font_height(f) + 2, n = 0;
	while (*t && n < most) {
		char l[NAME_MAX + 64];
		size_t take = ++n < most ? (size_t)font_line(f, t, -1, w) : strlen(t);
		text_whole(l, sizeof l, t, take);
		if (s)
			font_draw_fit(f, s, x + (w - imin(font_width(f, l, -1), w)) / 2, y + (n - 1) * lh + font_ascent(f), w, c, l);
		for (t += take; *t == ' ' || *t == '\n'; t++)
			;
	}
	return n * lh;
}

/* the picture as big as there's room for and never bigger than it is, in the screen's pixels: how big, in the pane's */
static int fit_picture(int w, int h, int *pw, int *ph)
{
	const Thumb *t = &peek.pic;
	int W = dpx(w), H = dpx(h);
	if (!t->px || W < 8 || H < 8)
		return 0;
	double k = fmin(1, fmin((double)W / t->w, (double)H / t->h));
	int dw = imax(1, (int)(t->w * k)), dh = imax(1, (int)(t->h * k));
	if (fitted.w != dw || fitted.h != dh) {
		free(fitted.px);
		fitted = (Image){dw, dh, image_shrink(&(Image){t->w, t->h, t->px}, dw, dh)};
		if (!fitted.px)
			fitted.w = fitted.h = 0;
	}
	*pw = dlw(dw), *ph = dlw(dh);
	return fitted.px != NULL;
}

static void draw_preview(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	BFont *f = ui_font(0), *b = ui_font(1);
	int x = wd->x + EDGE, y = wd->y + EDGE, w = wd->w - 2 * EDGE, h = wd->h - 2 * EDGE, lh = font_height(f) + 2;
	if (waiting == 1)
		return;
	draw_clip(s, wd->x + 2, wd->y + 2, wd->w - 4, wd->h - 4);
	if (!now.n) {
		const char *t = _("Select a file to preview it.");
		words(s, f, x, y + (h - words(NULL, f, x, 0, w, t, 6, C_GRAYTEXT)) / 2, w, t, 6, C_GRAYTEXT);
		draw_unclip(s);
		return;
	}
	const char *title = now.name;
	char line[MAX_LINES][300] = {""};
	int n = 0, pictured = peek.what == PEEK_PICTURE || peek.what == PEEK_SOUND;
	if (pictured) {
		if (peek.what == PEEK_SOUND && *peek.title)
			title = peek.title;
		if (*peek.artist)
			setf(line[n++], sizeof line[0], "%s", peek.artist);
		if (peek.pic.full_w && peek.what == PEEK_PICTURE)
			setf(line[n++], sizeof line[0], _("%d x %d pixels"), peek.pic.full_w, peek.pic.full_h);
		if (peek.seconds > 0) {
			char t[32];
			time_line(t, sizeof t, peek.seconds);
			setf(line[n++], sizeof line[0], "%s %s", _("Length:"), t);
		}
	}
	int said = n;
	for (int i = 0; !said && i < 3; i++)   /* (nothing more to say of it: what the list says) */
		if (*now.lines[i])
			memcpy(line[n++], now.lines[i], sizeof line[0]);
	if (peek.what == PEEK_SOUND)
		h -= BUTTON_H + EDGE;
	int th = words(NULL, b, x, 0, w, title, pictured ? 2 : 3, C_TEXT), under = th + n * lh, pw = ICON, ph = ICON;
	int pic = pictured && fit_picture(w, h - under - 6, &pw, &ph), top = y + imax(0, (h - under - 6 - ph) / 2);
	if (pic) {
		int px = x + (w - pw) / 2;
		draw_upright_begin(s, px, top, pw, ph);
		image_draw(ui_display(), s->pm, &fitted, FIT_CENTER, px, top, pw, ph);
		draw_upright(s, px, top, pw, ph);   /* (the right way round, in a window laid out right to left) */
		if (peek.what == PEEK_PICTURE && !peek.pic.full_w) {   /* (a page, white as the pane is: where it ends) */
			fill(s->pm, px - 1, top - 1, pw + 2, 1, C_SHADOW), fill(s->pm, px - 1, top + ph, pw + 2, 1, C_SHADOW);
			fill(s->pm, px - 1, top, 1, ph, C_SHADOW), fill(s->pm, px + pw, top, 1, ph, C_SHADOW);
		}
	} else if (!icons_show(s, now.icon, x + (w - ICON) / 2, top, ICON))
		icons_show(s, "text-x-generic", x + (w - ICON) / 2, top, ICON);
	y = top + ph + 6;
	y += words(s, b, x, y, w, title, pictured ? 2 : 3, C_TEXT);
	for (int i = 0; i < n; i++, y += lh)
		font_draw_fit(f, s, x + (w - imin(w, font_width(f, line[i], -1))) / 2, y + font_ascent(f), w, C_TEXT, line[i]);
	draw_unclip(s);
}

/* ---------- a text ---------- */

static void break_lines(int w)
{
	if (line_w == w)
		return;
	line_w = w, nline = 0;
	const char *t = peek.text;
	for (int at = 0, end; at < peek.len; at = end + 1) {
		const char *nl = memchr(t + at, '\n', (size_t)(peek.len - at));
		int para = at;
		end = nl ? (int)(nl - t) : peek.len;
		do {
			/* (no more of a very long line is measured than could go on one) */
			int len = imin(end - at, w * 2 + 16), k;
			while (at + len < end && ((unsigned char)t[at + len] & 0xc0) == 0x80)
				len++;
			k = len ? clampi(font_line(mono, t + at, len, w), 1, len) : 0;
			if (nline == cline) {
				Line *more = realloc(line_, (size_t)(cline ? cline * 2 : 256) * sizeof *more);
				if (!more)
					return;
				line_ = more, cline = cline ? cline * 2 : 256;
			}
			line_[nline++] = (Line){at, k, para};
			at += k;
			while (at < end && t[at] == ' ' && k)   /* (the spaces it was broken at) */
				at++;
		} while (at < end);
	}
}

static void draw_text(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	if (!mono && !(mono = font_open(ui_display(), "Courier New,Liberation Mono,DejaVu Sans Mono,Monospace:pixelsize=12")))
		mono = ui_font(0);
	int x = wd->x + 6, w = wd->w - 12 - UI_SCROLL_W, lh = font_height(mono), h = wd->h - 4;
	break_lines(w);
	int total = nline + (peek.cut != 0);
	bar.vis = total * lh + 8 > h ? h : total * lh + 8, bar.total = total * lh + 8, bar.line = 3 * lh, bar.owner = wd;
	ui_bar_clamp(&bar);
	draw_clip(s, wd->x + 2, wd->y + 2, wd->w - 4, h);
	for (int i = imax(0, (bar.first - 4) / lh); i < total; i++) {
		int y = wd->y + 6 + i * lh - bar.first;
		if (y >= wd->y + wd->h - 2)
			break;
		if (i == nline) {   /* (there's more of it) */
			font_draw(mono, s, x, y + font_ascent(mono), C_GRAYTEXT, "...", -1);
			break;
		}
		const Line *l = &line_[i];
		const char *p = peek.text + l->para;
		int n = (int)strcspn(p, "\n"), whole = n < 4096, right = font_text_rtl(p, imin(n, 4096));
		if (whole)   /* (each line as part of its paragraph: which way it runs) */
			font_paragraph(p, n);
		const char *t = peek.text + l->at;
		font_draw(mono, s, right ? x + w - font_width(mono, t, l->len) : x, y + font_ascent(mono), C_TEXT, t, l->len);
		if (whole)
			font_paragraph(NULL, 0);
	}
	draw_unclip(s);
	if (bar.total > h)
		ui_scrollbar(s->pm, wd->x + wd->w - UI_SCROLL_W - 2, wd->y + 2, h, bar.first, bar.vis, bar.total);
}

static int text_event(Widget *wd, XEvent *e)
{
	static int held;
	int y = wd->y + 2, h = wd->h - 4;
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		bar.first += e->xbutton.button == Button4 ? -bar.line : bar.line;
		ui_bar_clamp(&bar);
		ui_damage(wd);
	} else if (e->type == ButtonPress && e->xbutton.button == Button1 && bar.total > h && e->xbutton.x >= wd->x + wd->w - UI_SCROLL_W - 2)
		held = 1, ui_bar_press(&bar, e->xbutton.y - y, h);
	else if (e->type == MotionNotify && held)
		ui_bar_motion(&bar, e->xmotion.y - y);
	else if (e->type == ButtonRelease && e->xbutton.button == Button1 && held)
		held = 0, ui_bar_release(&bar);
	return 1;
}

/* ---------- its edge, dragged ---------- */

static void draw_split(Widget *wd, Surface *s) { fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE); }

static int split_event(Widget *wd, XEvent *e)
{
	static int held, from, was;
	static Cursor c;
	if (!c)
		c = XCreateFontCursor(ui_display(), XC_sb_h_double_arrow);
	if (e->type == LeaveNotify && !held)
		XUndefineCursor(ui_display(), win->xwin);
	else if (e->type == MotionNotify && !held)
		XDefineCursor(ui_display(), win->xwin, c);
	else if (e->type == ButtonPress && e->xbutton.button == Button1)
		held = 1, from = e->xbutton.x, was = pane_w->w;
	else if (e->type == ButtonRelease && held) {
		held = 0;
		XUndefineCursor(ui_display(), win->xwin);
		save_prefs();
	} else if (e->type == MotionNotify && held) {
		int most = win->w - list->x - LEAST_LIST - SPLIT;
		preview_w = clampi(was + from - e->xmotion.x, LEAST_W, imax(LEAST_W, most));
		layout(win), ui_redraw(win);
	}
	return 1;
}

/* ---------- made ---------- */

void preview_toggle(void)
{
	show_preview = !show_preview;
	save_prefs();
	layout(win);
	ui_redraw(win);
}

void preview_create(void)   /* (before the rename box: it goes over them all) */
{
	peek_init(come);
	split = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	split->draw = draw_split, split->event = split_event;
	text_w = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	text_w->draw = draw_text, text_w->event = text_event;
	text_w->keep_ltr = 1;   /* (a document: its lines from the left, in a window laid out right to left too) */
	pane_w = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	pane_w->draw = draw_preview;
	play_b = ui_add(win, UI_BUTTON, 0, 0, 0, 0, _("Play"));
	play_b->on_change = play_clicked;
	split->hidden = text_w->hidden = pane_w->hidden = play_b->hidden = 1;
}
