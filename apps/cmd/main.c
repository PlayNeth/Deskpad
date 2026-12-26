/* deskpad-cmd: Command Prompt. A terminal: the shell (or the command after -e) runs on a pseudo-terminal, what it
 * writes is read by term.c into a screen of character cells, and this draws them, types into them and keeps
 * what scrolled off the top to be looked back at. It looks like Windows 2000's: gray on black in a fixed-width
 * font, an underline for a cursor, 80 by 25.
 *
 * The mouse selects text (a double-click: a word); the right button's menu copies and pastes, as Ctrl+Shift+C
 * and Ctrl+Shift+V do (the middle button and Shift+Insert paste too). Shift+Page Up and the wheel look back.
 * A program that asks for the mouse (a file manager, an editor) gets it; Shift held keeps it ours.
 *
 *   deskpad-cmd [-d FOLDER] [-T TITLE] [-e COMMAND ARGUMENTS...]
 */
#define _GNU_SOURCE
#include "clip.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "input.h"
#include "term.h"
#include "ui.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <limits.h>
#include <poll.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

enum { PAD = 2 };

static UiWindow *win;
static Widget *view;
static Term *term;
static BFont *font, *bold;         /* (bold: NULL when the family has none of the same width) */
static int cw, ch, asc;            /* a cell's size, the baseline in it */
static int master = -1;
static pid_t child;
static UiBar bar;                  /* (its `first`: how far down what's kept the window begins) */
static int follow = 1;             /* the window stays at the bottom as lines come */
static int bar_held;               /* (the scroll bar has the mouse: where it's put is where it stays) */
static int redraw_due;
static char base_title[128];

/* what's selected: from where the button went down to where it is, as line numbers (term.h) and columns */
static struct { int on, dragging; long l0, l1; int c0, c1; } sel;

static struct {
	char family[128];
	int size;      /* (in points, as other terminals and Windows count it: a point is 96/72 of a pixel) */
	int cols, rows, history, text, back, cursor, palette;
	int spacing;   /* (the lines' distance, as hundredths of what the font asks) */
} cfg = {"Monospace", 12, 80, 25, 3000, 7, 0, 0, 1, 100};   /* (Monospace: the system's own choice of one) */

/* the sixteen colours of the console, in ANSI's order: Windows' own, as it later made them so the dark ones can
 * be read on black (2000's navy and maroon can't), or the softer set, which is the one to begin with (Windows'
 * are loud on a screenful of colour); then come xterm's 216 and its grays */
static const RGB palettes[2][16] = {
	{{0, 0, 0},       {197, 15, 31},  {19, 161, 14},  {193, 156, 0},   {0, 55, 218},   {136, 23, 152},
	 {58, 150, 221},  {192, 192, 192}, {128, 128, 128}, {231, 72, 86}, {22, 198, 12},  {249, 241, 165},
	 {59, 120, 255},  {180, 0, 158},  {97, 214, 214}, {255, 255, 255}},
	/* (a softer set, for long sittings: off-black and off-white, the colours less saturated) */
	{{24, 24, 24},    {172, 66, 66},  {144, 169, 89}, {244, 191, 117}, {106, 159, 181}, {170, 117, 159},
	 {117, 181, 170}, {216, 216, 216}, {107, 107, 107}, {197, 85, 85}, {170, 196, 116}, {254, 202, 136},
	 {130, 184, 200}, {194, 140, 184}, {147, 211, 195}, {248, 248, 248}}};
#define base16 palettes[cfg.palette]

static RGB colour(uint32_t c, int is_fg)
{
	if (c & COL_RGB)
		return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
	if (c & COL_DEFAULT)
		return base16[(is_fg ? cfg.text : cfg.back) & 15];
	if (c < 16)
		return base16[c];
	if (c < 232) {
		static const unsigned char level[6] = {0, 95, 135, 175, 215, 255};
		c -= 16;
		return (RGB){level[c / 36], level[c / 6 % 6], level[c % 6]};
	}
	unsigned char g = (unsigned char)(8 + (c - 232) * 10);
	return (RGB){g, g, g};
}

/* ----- the settings: [cmd] in deskpad.conf ----- */

static const char *settings_path(void)
{
	static char path[1024];
	if (!*path)
		config_path(path, sizeof path, "deskpad.conf");
	return path;
}

static int within(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static void load_settings(void)
{
	Config *c = config_load(settings_path());
	const char *family = config_get(c, "cmd", "font", "");
	if (*family)
		snprintf(cfg.family, sizeof cfg.family, "%s", family);
	/* (it was kept in pixels, as "size", before it was in points: what's found there is taken over) */
	int px = config_int(c, "cmd", "size", 0);
	cfg.size = within(config_int(c, "cmd", "points", px > 0 ? (px * 72 + 48) / 96 : cfg.size), 6, 36);
	cfg.cols = within(config_int(c, "cmd", "columns", cfg.cols), 20, 400);
	cfg.rows = within(config_int(c, "cmd", "rows", cfg.rows), 5, 200);
	cfg.history = within(config_int(c, "cmd", "history", cfg.history), 0, 100000);
	cfg.text = within(config_int(c, "cmd", "text", cfg.text), 0, 15);
	cfg.back = within(config_int(c, "cmd", "background", cfg.back), 0, 15);
	cfg.palette = within(config_int(c, "cmd", "palette", cfg.palette), 0, 1);
	cfg.spacing = within(config_int(c, "cmd", "line_spacing", cfg.spacing), 100, 150);
	cfg.cursor = within(config_int(c, "cmd", "cursor", cfg.cursor), 0, 2);
	config_free(c);
}

static void save_settings(void)
{
	Config *c = config_load(settings_path());
	config_set(c, "cmd", "font", cfg.family);
	config_set_int(c, "cmd", "points", cfg.size);
	config_unset(c, "cmd", "size");
	config_set_int(c, "cmd", "columns", cfg.cols);
	config_set_int(c, "cmd", "rows", cfg.rows);
	config_set_int(c, "cmd", "history", cfg.history);
	config_set_int(c, "cmd", "text", cfg.text);
	config_set_int(c, "cmd", "background", cfg.back);
	config_set_int(c, "cmd", "palette", cfg.palette);
	config_set_int(c, "cmd", "line_spacing", cfg.spacing);
	config_set_int(c, "cmd", "cursor", cfg.cursor);
	config_save(c, settings_path());
	config_free(c);
}

static void open_font(void)
{
	char pat[512], fam[2 * sizeof cfg.family];
	size_t o = 0;
	for (const char *s = cfg.family; *s; s++) {   /* (- : , \ in a family's name: fontconfig's own signs, each escaped) */
		if (strchr("-:,\\=", *s))
			fam[o++] = '\\';
		fam[o++] = *s;
	}
	fam[o] = 0;
	/* (the size to a hundredth of a pixel, written without the locale's comma: ten points are 13.33) */
	int px100 = cfg.size * 9600 / 72;
	snprintf(pat, sizeof pat, "%s,Monospace:pixelsize=%d.%02d", fam, px100 / 100, px100 % 100);
	BFont *f = font_open(ui_display(), pat);
	if (!f)
		return;
	if (font)
		font_close(font);
	if (bold)
		font_close(bold);
	font = f;
	font_set_light(f, 1);
	cw = font_width(f, "M", 1);
	/* (the lines as far apart as the font asks and a little more, as the setting has it, the room between them
	   shared above and below: a screenful of text set at the letters' own height is cramped) */
	ch = (font_line_height(f) * cfg.spacing + 50) / 100;
	asc = font_ascent(f) + (ch - font_height(f)) / 2;
	if (cw < 1)
		cw = 1;
	if (ch < 1)
		ch = 1;
	/* bold text in the family's bold, when it has one that keeps the columns */
	snprintf(pat, sizeof pat, "%s,Monospace:pixelsize=%d.%02d:bold", fam, px100 / 100, px100 % 100);
	bold = font_open(ui_display(), pat);
	if (bold) {
		font_set_light(bold, 1);
		if (font_width(bold, "M", 1) != cw || font_width(bold, "i", 1) != cw) {
			font_close(bold);
			bold = NULL;
		}
	}
}

/* the window's sizes told to the window manager: whole cells, never fewer than a few */
static void size_hints(void)
{
	XSizeHints *h = XAllocSizeHints();
	if (!h)
		return;
	h->flags = PResizeInc | PBaseSize | PMinSize;
	h->width_inc = cw, h->height_inc = ch;
	h->base_width = 2 * PAD + UI_SCROLL_W, h->base_height = 2 * PAD;
	h->min_width = h->base_width + 20 * cw, h->min_height = h->base_height + 4 * ch;
	ui_set_size_hints(win, h);
	XFree(h);
}

/* ----- the program at the other end ----- */

static int feeding;   /* (what the program wrote is being read into the terminal: not read again from inside that) */

static void feed(const char *s, size_t n)
{
	long oldest = term_first(term);
	feeding = 1;
	term_feed(term, s, n);
	feeding = 0;
	if (!follow)   /* (looking back: the same lines stay in view as the oldest go) */
		bar.first = (int)(term_first(term) - oldest < bar.first ? bar.first - (term_first(term) - oldest) : 0);
}

/* Written to the program. When it isn't taking any (a large paste into an editor that's busy drawing what it has
 * so far), what it has written is read meanwhile: it may be waiting for us to, and each would wait on the other
 * for good. */
static void to_child(const char *s, size_t n)
{
	while (n > 0 && master >= 0) {
		ssize_t k = write(master, s, n);
		if (k > 0) {
			s += k, n -= (size_t)k;
			continue;
		}
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0 && errno != EAGAIN)
			return;
		struct pollfd pf = {master, (short)(POLLOUT | (feeding ? 0 : POLLIN)), 0};
		if (poll(&pf, 1, feeding ? 200 : 2000) <= 0 || (pf.revents & (POLLERR | POLLNVAL)))
			return;   /* (it takes nothing and says nothing: given up on) */
		if (pf.revents & POLLIN) {
			char buf[16384];
			ssize_t got = read(master, buf, sizeof buf);
			if (got > 0)
				feed(buf, (size_t)got);
			else if (got == 0 || (errno != EINTR && errno != EAGAIN))
				return;   /* (it's gone: on_output finds that out and closes the window) */
		} else if (pf.revents & POLLHUP)
			return;
	}
}

static void tell_size(void)
{
	struct winsize ws = {(unsigned short)term_rows(term), (unsigned short)term_cols(term),
	                     (unsigned short)(term_cols(term) * cw), (unsigned short)(term_rows(term) * ch)};
	if (master >= 0)
		ioctl(master, TIOCSWINSZ, &ws);
}

static void show_bottom(void)
{
	follow = 1;
}

static long long shown_at;   /* when the terminal was last drawn for what a program wrote (ms) */

static void redraw_now(void *arg)
{
	(void)arg;
	redraw_due = 0;
	shown_at = now_ms();
	ui_damage(view);
}

/* What a program wrote is shown at once when nothing was for a moment (a letter typed and echoed: no wait before
 * it's seen); in a burst of output, once every 12 ms, not for each piece. */
static void redraw_soon(void)
{
	long long since = now_ms() - shown_at;
	if (redraw_due)
		return;
	if (since >= 12)
		redraw_now(NULL);
	else {
		redraw_due = 1;
		ui_timer((int)(12 - since), redraw_now, NULL);
	}
}

static void set_title(const char *t)
{
	Display *d = ui_display();
	char full[400];
	if (t && *t)
		snprintf(full, sizeof full, "%s - %s", t, base_title);
	else
		snprintf(full, sizeof full, "%s", base_title);
	XStoreName(d, win->xwin, full);
	XChangeProperty(d, win->xwin, XInternAtom(d, "_NET_WM_NAME", False), XInternAtom(d, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)full, (int)strlen(full));
}

static void on_output(void *arg)
{
	(void)arg;
	static char buf[65536];
	ssize_t n = read(master, buf, sizeof buf);
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (n <= 0) {   /* the program ended: so does the window */
		ui_unwatch(master);
		close(master);
		master = -1;
		ui_quit();
		return;
	}
	feed(buf, (size_t)n);
	const char *title = term_title(term);
	if (title)
		set_title(title);
	if (term_bell(term))
		XBell(ui_display(), 0);
	redraw_soon();
}

/* the shell (or the command) itself has ended, though something it left running may still have the terminal open: the
 * window goes, as it does when they've all ended */
static void child_ended(void *arg)
{
	(void)arg;
	ui_quit();
}

static int start_child(char **command, const char *dir)
{
	struct winsize ws = {(unsigned short)cfg.rows, (unsigned short)cfg.cols, 0, 0};
	child = forkpty(&master, NULL, NULL, &ws);
	if (child < 0)
		return 0;
	if (child == 0) {
		const char *shell = getenv("SHELL");
		struct passwd *pw = getpwuid(getuid());
		if (!shell || !*shell)
			shell = pw && pw->pw_shell && *pw->pw_shell ? pw->pw_shell : "/bin/sh";
		if (dir && *dir && chdir(dir) != 0)
			dir = NULL;
		setenv("TERM", "xterm-256color", 1);
		setenv("COLORTERM", "truecolor", 1);
		unsetenv("COLUMNS"), unsetenv("LINES"), unsetenv("TERMCAP");
		signal(SIGPIPE, SIG_DFL);
		if (command && *command) {
			execvp(command[0], command);
			fprintf(stderr, "%s: %s\r\n", command[0], strerror(errno));
			sleep(3);   /* (long enough to be read) */
		} else {
			execlp(shell, shell, (char *)NULL);
			execl("/bin/sh", "sh", (char *)NULL);
		}
		_exit(127);
	}
	fcntl(master, F_SETFD, FD_CLOEXEC);
	fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);   /* (see to_child) */
	ui_watch(master, on_output, NULL);
	ui_watch((int)syscall(SYS_pidfd_open, child, 0), child_ended, NULL);
	return 1;
}

/* ----- drawing ----- */

static long view_first(void)
{
	return term_first(term) + bar.first;
}

static int selected(long line, int col)
{
	if (!sel.on)
		return 0;
	long la = sel.l0, lb = sel.l1;
	int ca = sel.c0, cb = sel.c1;
	if (la > lb || (la == lb && ca > cb))
		la = sel.l1, lb = sel.l0, ca = sel.c1, cb = sel.c0;
	if (line < la || line > lb)
		return 0;
	return (line > la || col >= ca) && (line < lb || col <= cb);
}

static int utf8(uint32_t c, char *out)
{
	if (c < 0x80)
		return out[0] = (char)c, 1;
	if (c < 0x800)
		return out[0] = (char)(0xc0 | c >> 6), out[1] = (char)(0x80 | (c & 0x3f)), 2;
	if (c < 0x10000)
		return out[0] = (char)(0xe0 | c >> 12), out[1] = (char)(0x80 | (c >> 6 & 0x3f)), out[2] = (char)(0x80 | (c & 0x3f)), 3;
	out[0] = (char)(0xf0 | c >> 18), out[1] = (char)(0x80 | (c >> 12 & 0x3f));
	out[2] = (char)(0x80 | (c >> 6 & 0x3f)), out[3] = (char)(0x80 | (c & 0x3f));
	return 4;
}

/* The characters that draw boxes and blocks (U+2500 to U+259F) are drawn here, not taken from the font: they have to
 * meet their neighbours at the cell's edges whatever the font and however far apart the lines are set, or a frame
 * comes out as dashes. For each of U+2500..257F its four arms, two bits each (left, right, up, down: 0 none,
 * 1 light, 2 heavy; a double line is drawn light, the diagonals are left to the font). */
static const unsigned char box_arms[128] = {
	0x05, 0x0a, 0x50, 0xa0, 0x05, 0x0a, 0x50, 0xa0, 0x05, 0x0a, 0x50, 0xa0, 0x44, 0x48, 0x84, 0x88,
	0x41, 0x42, 0x81, 0x82, 0x14, 0x18, 0x24, 0x28, 0x11, 0x12, 0x21, 0x22, 0x54, 0x58, 0x64, 0x94,
	0xa4, 0x68, 0x98, 0xa8, 0x51, 0x52, 0x61, 0x91, 0xa1, 0x62, 0x92, 0xa2, 0x45, 0x46, 0x49, 0x4a,
	0x85, 0x86, 0x89, 0x8a, 0x15, 0x16, 0x19, 0x1a, 0x25, 0x26, 0x29, 0x2a, 0x55, 0x56, 0x59, 0x5a,
	0x65, 0x95, 0xa5, 0x66, 0x69, 0x96, 0x99, 0x6a, 0x9a, 0xa6, 0xa9, 0xaa, 0x05, 0x0a, 0x50, 0xa0,
	0x05, 0x50, 0x44, 0x44, 0x44, 0x41, 0x41, 0x41, 0x14, 0x14, 0x14, 0x11, 0x11, 0x11, 0x54, 0x54,
	0x54, 0x51, 0x51, 0x51, 0x45, 0x45, 0x45, 0x15, 0x15, 0x15, 0x55, 0x55, 0x55, 0x44, 0x41, 0x11,
	0x14, 0x00, 0x00, 0x00, 0x01, 0x10, 0x04, 0x40, 0x02, 0x20, 0x08, 0x80, 0x09, 0x90, 0x06, 0x60,
};

/* 1 when the character was drawn */
static int draw_box(Pixmap pm, uint32_t c, int x, int y, RGB ink)
{
	if (c >= 0x2500 && c < 0x2580) {
		int a = box_arms[c - 0x2500], light = (cw + 4) / 8 > 0 ? (cw + 4) / 8 : 1;
		if (!a)
			return 0;
		int cx = x + cw / 2, cy = y + ch / 2;
		for (int arm = 0; arm < 4; arm++) {
			int wt = a >> (arm * 2) & 3, t = wt == 2 ? light * 2 + 1 : light;
			if (!wt)
				continue;
			int lo = -(t / 2);   /* (each arm from the edge to just past the middle, so corners close) */
			if (arm == 0)
				fill(pm, x, cy + lo, cx - x + t + lo, t, ink);
			else if (arm == 1)
				fill(pm, cx + lo, cy + lo, x + cw - cx - lo, t, ink);
			else if (arm == 2)
				fill(pm, cx + lo, y, t, cy - y + t + lo, ink);
			else
				fill(pm, cx + lo, cy + lo, t, y + ch - cy - lo, ink);
		}
		return 1;
	}
	if (c == 0x2580)   /* the upper half; then the lower eighths, the whole, the left eighths, the right half */
		fill(pm, x, y, cw, ch / 2, ink);
	else if (c >= 0x2581 && c <= 0x2588)
		fill(pm, x, y + ch - ch * (int)(c - 0x2580) / 8, cw, ch * (int)(c - 0x2580) / 8, ink);
	else if (c >= 0x2589 && c <= 0x258f)
		fill(pm, x, y, cw * (int)(0x2590 - c) / 8, ch, ink);
	else if (c == 0x2590)
		fill(pm, x + cw / 2, y, cw - cw / 2, ch, ink);
	else if (c == 0x2594)
		fill(pm, x, y, cw, ch / 8 > 0 ? ch / 8 : 1, ink);
	else if (c == 0x2595)
		fill(pm, x + cw - (cw / 8 > 0 ? cw / 8 : 1), y, cw / 8 > 0 ? cw / 8 : 1, ch, ink);
	else if (c >= 0x2596 && c <= 0x259f) {
		/* (the quarters: 1 upper left, 2 upper right, 4 lower left, 8 lower right) */
		static const unsigned char quarters[10] = {4, 8, 1, 13, 9, 7, 11, 2, 6, 14};
		int q = quarters[c - 0x2596], hw = cw / 2, hh = ch / 2;
		for (int i = 0; i < 4; i++)
			if (q >> i & 1)
				fill(pm, x + (i & 1 ? hw : 0), y + (i & 2 ? hh : 0), i & 1 ? cw - hw : hw, i & 2 ? ch - hh : hh, ink);
	} else
		return 0;
	return 1;
}

/* how a cell is drawn: its colours, with reverse, the selection and bold (which is brightness here) seen to */
static void cell_colours(const Cell *c, int picked, RGB *fg, RGB *bg)
{
	uint32_t f = c->fg, b = c->bg;
	if ((c->attr & A_BOLD) && f < 8)
		f += 8;
	*fg = (c->attr & A_BOLD) && (c->fg & COL_DEFAULT) && cfg.text < 8 ? base16[cfg.text + 8] : colour(f, 1);
	*bg = colour(b, 0);
	if (c->attr & A_DIM)
		*fg = (RGB){(unsigned char)((fg->r + bg->r) / 2), (unsigned char)((fg->g + bg->g) / 2), (unsigned char)((fg->b + bg->b) / 2)};
	if (!(c->attr & A_REVERSE) != !picked) {
		RGB t = *fg;
		*fg = *bg, *bg = t;
	}
	if (c->attr & A_INVISIBLE)
		*fg = *bg;
}

static int same(RGB a, RGB b)
{
	return a.r == b.r && a.g == b.g && a.b == b.b;
}

static void draw(Widget *w, Surface *s)
{
	int cols = term_cols(term), rows = term_rows(term);
	int total = (int)(term_top(term) - term_first(term)) + rows;
	static const Cell empty = {0, COL_DEFAULT, COL_DEFAULT, 0};
	bar.vis = rows, bar.total = total, bar.line = 1;
	/* (at the bottom it stays at the bottom as lines come. Looked back, it stays where it was put: `follow` is
	   set by what scrolls, never here, or a redraw in the middle of a drag would send the thumb back down) */
	if (follow || bar.first > total - rows)
		bar.first = total - rows;
	if (bar.first < 0)
		bar.first = 0;
	long first = view_first();
	RGB back = base16[cfg.back & 15];
	fill(s->pm, w->x, w->y, w->w, w->h, back);
	draw_clip(s, w->x, w->y, w->w - UI_SCROLL_W, w->h);
	for (int r = 0; r < rows; r++) {
		int n, y = w->y + PAD + r * ch;
		const Cell *l = term_line(term, first + r, &n);
		/* the backgrounds, a stretch of one colour at a time; then the characters, the plain ones a stretch at a
		   time too */
		for (int x = 0; x < cols;) {
			RGB fg, bg, bg2;
			cell_colours(l && x < n ? &l[x] : &empty, selected(first + r, x), &fg, &bg);
			int x1 = x + 1;
			for (; x1 < cols; x1++) {
				cell_colours(l && x1 < n ? &l[x1] : &empty, selected(first + r, x1), &fg, &bg2);
				if (!same(bg, bg2))
					break;
			}
			if (!same(bg, back))
				fill(s->pm, w->x + PAD + x * cw, y, (x1 - x) * cw, ch, bg);
			x = x1;
		}
		for (int x = 0; l && x < n && x < cols;) {
			const Cell *c = &l[x];
			RGB fg, bg, fg2;
			if (!c->c || c->c == ' ' || c->c == CELL_RIGHT) {
				if ((c->attr & (A_UNDER | A_STRIKE)) && c->c != CELL_RIGHT) {
					cell_colours(c, selected(first + r, x), &fg, &bg);
					line(s->pm, w->x + PAD + x * cw, y + (c->attr & A_UNDER ? asc + 1 : asc * 2 / 3),
					     w->x + PAD + (x + 1) * cw - 1, y + (c->attr & A_UNDER ? asc + 1 : asc * 2 / 3), fg);
				}
				x++;
				continue;
			}
			cell_colours(c, selected(first + r, x), &fg, &bg);
			char run[1024];
			int len = 0, x1 = x;
			if (c->c < 0x80) {
				for (; x1 < n && x1 < cols && len < (int)sizeof run - 1; x1++) {
					const Cell *d = &l[x1];
					if (!d->c || d->c >= 0x80 || d->attr != c->attr)
						break;
					cell_colours(d, selected(first + r, x1), &fg2, &bg);
					if (!same(fg, fg2))
						break;
					run[len++] = (char)d->c;
				}
			} else
				len = utf8(c->c, run), x1 = x + 1;
			if (!(c->c >= 0x2500 && c->c < 0x25a0 && draw_box(s->pm, c->c, w->x + PAD + x * cw, y, fg)))
				font_draw((c->attr & A_BOLD) && bold ? bold : font, s, w->x + PAD + x * cw, y + asc, fg, run, len);
			if (c->attr & A_UNDER)
				line(s->pm, w->x + PAD + x * cw, y + asc + 1, w->x + PAD + x1 * cw - 1, y + asc + 1, fg);
			if (c->attr & A_STRIKE)
				line(s->pm, w->x + PAD + x * cw, y + asc * 2 / 3, w->x + PAD + x1 * cw - 1, y + asc * 2 / 3, fg);
			x = x1;
		}
	}
	/* the cursor: an underline (or more of the cell, as set); hollow while the window isn't the one typed in */
	int cx, cy, visible;
	term_cursor(term, &cx, &cy, &visible);
	long cl = term_top(term) + cy;
	if (visible && cl >= first && cl < first + rows) {
		int hgt = cfg.cursor == 2 ? ch : cfg.cursor == 1 ? ch / 2 : ch / 5 < 2 ? 2 : ch / 5;
		int x = w->x + PAD + cx * cw, y = w->y + PAD + (int)(cl - first) * ch + ch - hgt;
		RGB fg = base16[cfg.text & 15];
		ui_caret_is(view, x, y, cw, hgt);
		if (ui_caret_shown(view))
			fill(s->pm, x, y, cw, hgt, fg);
		else if (!win->focused) {
			line(s->pm, x, y, x + cw - 1, y, fg), line(s->pm, x, y + hgt - 1, x + cw - 1, y + hgt - 1, fg);
			line(s->pm, x, y, x, y + hgt - 1, fg), line(s->pm, x + cw - 1, y, x + cw - 1, y + hgt - 1, fg);
		}
	}
	draw_unclip(s);
	ui_scrollbar(s->pm, w->x + w->w - UI_SCROLL_W, w->y, w->h, bar.first, rows, total);
}

/* ----- selecting, copying, pasting ----- */

static void cell_at(int px, int py, long *line, int *col)
{
	int c = (px - view->x - PAD) / cw, r = (py - view->y - PAD) / ch;
	*col = within(c, 0, term_cols(term) - 1);
	*line = view_first() + within(r, 0, term_rows(term) - 1);
}

/* the selected text: each line without the spaces at its end, a new line between them */
static char *selection_text(void)
{
	if (!sel.on)
		return NULL;
	long la = sel.l0, lb = sel.l1;
	int ca = sel.c0, cb = sel.c1;
	if (la > lb || (la == lb && ca > cb))
		la = sel.l1, lb = sel.l0, ca = sel.c1, cb = sel.c0;
	size_t cap = 1, o = 0;
	for (long ln = la; ln <= lb; ln++) {   /* (each line as long as it is: one kept from a wider window is longer) */
		int n;
		term_line(term, ln, &n);
		cap += (size_t)(n > term_cols(term) ? n : term_cols(term)) * 4 + 2;
	}
	char *out = malloc(cap);
	if (!out)
		return NULL;
	for (long ln = la; ln <= lb; ln++) {
		int n, from = ln == la ? ca : 0, to = ln == lb ? cb : INT_MAX;   /* (a whole line: all it has) */
		const Cell *l = term_line(term, ln, &n);
		if (to >= n)
			to = n - 1;
		while (l && to >= from && (!l[to].c || l[to].c == ' '))
			to--;
		for (int x = from; l && x <= to; x++)
			if (l[x].c != CELL_RIGHT)
				o += (size_t)utf8(l[x].c ? l[x].c : ' ', out + o);
		if (ln < lb)
			out[o++] = '\n';
	}
	out[o] = 0;
	return out;
}

static void copy(void)
{
	char *t = selection_text();
	if (t && *t)
		clip_set_text(t);
	free(t);
}

static void pasted(const char *s, size_t len)
{
	if (!s || !len)
		return;
	char *t = malloc(len);
	if (!t)
		return;
	size_t n = 0;
	for (size_t i = 0; i < len; i++)   /* (a new line, Windows' two characters too, is the Enter key; an escape isn't something to paste) */
		if (s[i] != '\n' || !i || s[i - 1] != '\r')
			t[n++] = s[i] == '\n' ? '\r' : s[i] == 0x1b ? ' ' : s[i];
	if (term_bracketed(term))
		to_child("\033[200~", 6);
	to_child(t, n);
	if (term_bracketed(term))
		to_child("\033[201~", 6);
	free(t);
	show_bottom();
	redraw_soon();
}

static void paste(void)
{
	clip_paste_text(pasted);
}

static void select_all(void)
{
	sel.on = 1, sel.dragging = 0;
	sel.l0 = term_first(term), sel.c0 = 0;
	sel.l1 = term_top(term) + term_rows(term) - 1, sel.c1 = term_cols(term) - 1;
	ui_damage(view);
}

static int word_char(uint32_t c)
{
	return c > ' ' && c != CELL_RIGHT && !strchr("\"'`()[]{}<>|;,", (int)(c < 0x80 ? c : 'a'));
}

static void select_word(long line, int col)
{
	int n;
	const Cell *l = term_line(term, line, &n);
	if (!l || col >= n || !word_char(l[col].c))
		return;
	int a = col, b = col;
	while (a > 0 && word_char(l[a - 1].c))
		a--;
	while (b + 1 < n && word_char(l[b + 1].c))
		b++;
	sel.on = 1, sel.l0 = sel.l1 = line, sel.c0 = a, sel.c1 = b;
}

/* ----- the mouse ----- */

/* a press, a release or a move told to the program that asked for the mouse */
static void report_mouse(int button, int press, int px, int py, unsigned state, int motion)
{
	int x = within((px - view->x - PAD) / cw, 0, term_cols(term) - 1) + 1;
	int y = within((py - view->y - PAD) / ch, 0, term_rows(term) - 1) + 1;
	int b = button >= 4 ? 64 + button - 4 : button - 1;
	char r[48];
	b += (state & ShiftMask ? 4 : 0) + (state & Mod1Mask ? 8 : 0) + (state & ControlMask ? 16 : 0) + (motion ? 32 : 0);
	if (term_mouse_sgr(term))
		snprintf(r, sizeof r, "\033[<%d;%d;%d%c", b, x, y, press ? 'M' : 'm');
	else if (x < 224 && y < 224)
		snprintf(r, sizeof r, "\033[M%c%c%c", 32 + (press ? b : 3), 32 + x, 32 + y);
	else
		return;
	to_child(r, strlen(r));
}

static void properties(void);

enum { MI_COPY = 1, MI_PASTE, MI_ALL, MI_CLEAR, MI_PROPS };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id == MI_COPY)
		copy();
	else if (id == MI_PASTE)
		paste();
	else if (id == MI_ALL)
		select_all();
	else if (id == MI_CLEAR) {
		term_clear_history(term);
		sel.on = 0;
		ui_damage(view);
	} else if (id == MI_PROPS)
		properties();
}

static void scrolled(void)
{
	follow = !bar_held && bar.first >= bar.total - bar.vis;
}

static void scroll_by(int lines)
{
	bar.first += lines;
	follow = 0;
	ui_bar_clamp(&bar);
	scrolled();
	ui_damage(view);
}

static int event(Widget *w, XEvent *e)
{
	static Time last_press;
	static int theirs;   /* (the press went to the program) */
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		int mouse = term_mouse(term) && !(b->state & ShiftMask);
		if (b->x >= w->x + w->w - UI_SCROLL_W && b->button == Button1) {
			bar_held = 1;
			follow = 0;
			ui_bar_press(&bar, b->y - w->y, w->h);
			return 1;
		}
		if (b->button == Button4 || b->button == Button5) {
			int up = b->button == Button4;
			if (mouse)
				report_mouse((int)b->button, 1, b->x, b->y, b->state, 0);
			else if (term_alt_screen(term))   /* (a pager, an editor: the wheel is the arrows) */
				for (int i = 0; i < 3; i++)
					to_child(term_app_cursor(term) ? (up ? "\033OA" : "\033OB") : (up ? "\033[A" : "\033[B"), 3);
			else
				scroll_by(up ? -3 : 3);
			return 1;
		}
		if (mouse) {
			theirs = b->button == Button1;
			report_mouse((int)b->button, 1, b->x, b->y, b->state, 0);
			if (b->button != Button1)   /* (only the left button's release is heard: the others' said now) */
				report_mouse((int)b->button, 0, b->x, b->y, b->state, 0);
			return 1;
		}
		if (b->button == Button2) {
			if (input_middle_paste())
				paste();
		}
		else if (b->button == Button3) {
			const UiMenuItem items[] = {
				{.label = _("Copy"), .id = MI_COPY, .disabled = !sel.on},
				{.label = _("Paste"), .id = MI_PASTE},
				{.label = _("Select All"), .id = MI_ALL},
				{.separator = 1},
				{.label = _("Clear Scrollback"), .id = MI_CLEAR},
				{.separator = 1},
				{.label = _("Properties"), .id = MI_PROPS},
			};
			ui_menu(win, items, sizeof items / sizeof *items, b->x_root, b->y_root, menu_chosen);
		} else if (b->button == Button1) {
			long line;
			int col;
			cell_at(b->x, b->y, &line, &col);
			sel.on = 0, sel.dragging = 1;
			sel.l0 = sel.l1 = line, sel.c0 = sel.c1 = col;
			if (b->time - last_press < 400)   /* (twice: the word) */
				select_word(line, col), sel.dragging = 0;
			last_press = b->time;
			ui_damage(w);
		}
		return 1;
	}
	if (e->type == MotionNotify) {
		if (bar_held)
			ui_bar_motion(&bar, e->xmotion.y - w->y);
		else if (theirs) {
			if (term_mouse(term) >= 1002)
				report_mouse(1, 1, e->xmotion.x, e->xmotion.y, e->xmotion.state, 1);
		} else if (sel.dragging) {
			long line;
			int col;
			cell_at(e->xmotion.x, e->xmotion.y, &line, &col);
			if (line != sel.l1 || col != sel.c1 || !sel.on) {
				sel.on = line != sel.l0 || col != sel.c0 || sel.on;
				sel.l1 = line, sel.c1 = col;
				ui_damage(w);
			}
			/* (past the top or the bottom: what's there comes into view) */
			if (e->xmotion.y < w->y)
				scroll_by(-1);
			else if (e->xmotion.y > w->y + w->h)
				scroll_by(1);
		}
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		if (bar_held) {
			ui_bar_release(&bar);
			bar_held = 0;
			scrolled();   /* (let go at the bottom: it follows again) */
		} else if (theirs) {
			if (term_mouse(term))   /* (the press may have ended the program: the shell would take it for typing) */
				report_mouse(1, 0, e->xbutton.x, e->xbutton.y, e->xbutton.state, 0);
			theirs = 0;
		}
		sel.dragging = 0;
		return 1;
	}
	return e->type == ButtonRelease;
}

/* ----- the keyboard ----- */

/* the keys that aren't characters: what each sends (xterm's sequences), "1;N" put in when Shift, Alt or Ctrl
 * is held with it */
static int special_key(KeySym sym, unsigned state)
{
	static const struct { KeySym sym; char final; int tilde; } keys[] = {
		{XK_Up, 'A', 0}, {XK_Down, 'B', 0}, {XK_Right, 'C', 0}, {XK_Left, 'D', 0}, {XK_Home, 'H', 0}, {XK_End, 'F', 0},
		{XK_KP_Up, 'A', 0}, {XK_KP_Down, 'B', 0}, {XK_KP_Right, 'C', 0}, {XK_KP_Left, 'D', 0}, {XK_KP_Home, 'H', 0},
		{XK_KP_End, 'F', 0}, {XK_F1, 'P', 0}, {XK_F2, 'Q', 0}, {XK_F3, 'R', 0}, {XK_F4, 'S', 0},
		{XK_Insert, 0, 2}, {XK_Delete, 0, 3}, {XK_Prior, 0, 5}, {XK_Next, 0, 6}, {XK_KP_Insert, 0, 2}, {XK_KP_Delete, 0, 3},
		{XK_KP_Prior, 0, 5}, {XK_KP_Next, 0, 6}, {XK_F5, 0, 15}, {XK_F6, 0, 17}, {XK_F7, 0, 18}, {XK_F8, 0, 19},
		{XK_F9, 0, 20}, {XK_F10, 0, 21}, {XK_F11, 0, 23}, {XK_F12, 0, 24}};
	int mod = 1 + (state & ShiftMask ? 1 : 0) + (state & Mod1Mask ? 2 : 0) + (state & ControlMask ? 4 : 0);
	char s[32];
	for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
		if (keys[i].sym != sym)
			continue;
		if (keys[i].tilde)
			mod > 1 ? snprintf(s, sizeof s, "\033[%d;%d~", keys[i].tilde, mod) : snprintf(s, sizeof s, "\033[%d~", keys[i].tilde);
		else if (mod > 1)
			snprintf(s, sizeof s, "\033[1;%d%c", mod, keys[i].final);
		else if (keys[i].final >= 'P' || term_app_cursor(term))   /* (F1 to F4 always, the arrows when asked) */
			snprintf(s, sizeof s, "\033O%c", keys[i].final);
		else
			snprintf(s, sizeof s, "\033[%c", keys[i].final);
		to_child(s, strlen(s));
		return 1;
	}
	return 0;
}

static int on_text(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)w;
	int shift = (state & ShiftMask) != 0, ctrl = (state & ControlMask) != 0;
	if (IsModifierKey(sym))
		return 1;
	/* ours: looking back, copying and pasting */
	if (shift && !ctrl && (sym == XK_Prior || sym == XK_Next)) {
		scroll_by(sym == XK_Prior ? -(term_rows(term) - 1) : term_rows(term) - 1);
		return 1;
	}
	if ((ctrl && shift && (sym == XK_C || sym == XK_c)) || (ctrl && !shift && sym == XK_Insert)) {
		copy();
		return 1;
	}
	if ((ctrl && shift && (sym == XK_V || sym == XK_v)) || (shift && !ctrl && sym == XK_Insert)) {
		paste();
		return 1;
	}
	show_bottom();
	ui_caret_restart();
	if (sel.on && !sel.dragging)
		sel.on = 0;
	redraw_soon();
	if (sym == XK_BackSpace)
		to_child(state & Mod1Mask ? "\033\177" : "\177", state & Mod1Mask ? 2 : 1);
	else if (sym == XK_ISO_Left_Tab || (sym == XK_Tab && shift))
		to_child("\033[Z", 3);
	else if (sym == XK_Return || sym == XK_KP_Enter)
		to_child(state & Mod1Mask ? "\033\r" : "\r", state & Mod1Mask ? 2 : 1);
	else if (special_key(sym, state))
		;
	else if (n > 0) {
		if (state & Mod1Mask)   /* (Alt with a key: an escape before it) */
			to_child("\033", 1);
		to_child(chars, (size_t)n);
	} else if (ctrl && sym == XK_space)
		to_child("", 1);
	return 1;
}

/* ----- the window ----- */

static void fit(void)
{
	view->x = 0, view->y = 0, view->w = win->w, view->h = win->h;
	int cols = (win->w - 2 * PAD - UI_SCROLL_W) / cw, rows = (win->h - 2 * PAD) / ch;
	if (cols < 2)
		cols = 2;
	if (rows < 1)
		rows = 1;
	if (cols != term_cols(term) || rows != term_rows(term)) {
		term_resize(term, cols, rows);
		tell_size();
	}
}

static void resized(UiWindow *uw)
{
	(void)uw;
	fit();
	ui_damage(view);
}

static void resize_window(int cols, int rows)
{
	XResizeWindow(ui_display(), win->xwin, (unsigned)dpx(cols * cw + 2 * PAD + UI_SCROLL_W), (unsigned)dpx(rows * ch + 2 * PAD));
}

/* ----- Properties: the font, the size of the window, the colours ----- */

static UiSheet *sheet;
static Widget *p_family, *p_size, *p_spacing, *p_cols, *p_rows, *p_history, *p_text, *p_back, *p_palette, *p_cursor[3];
static char families[96][128];
static int nfamilies;
static const int sizes[] = {8, 9, 10, 11, 12, 13, 14, 16, 18, 20, 22, 24};

static int by_name(const void *a, const void *b)
{
	return strcasecmp(a, b);
}

/* the fonts whose characters are all one width */
static void list_families(void)
{
	FcPattern *pat = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_SPACING, (char *)NULL);
	FcFontSet *fs = pat && os ? FcFontList(NULL, pat, os) : NULL;
	nfamilies = 0;
	for (int i = 0; fs && i < fs->nfont && nfamilies < 95; i++) {
		FcChar8 *fam;
		int spacing = 0, known = 0;
		if (FcPatternGetInteger(fs->fonts[i], FC_SPACING, 0, &spacing) != FcResultMatch || spacing < FC_MONO ||
		    FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &fam) != FcResultMatch)
			continue;
		for (int k = 0; k < nfamilies; k++)
			known |= !strcasecmp(families[k], (const char *)fam);
		if (!known)
			snprintf(families[nfamilies++], sizeof families[0], "%s", (const char *)fam);
	}
	if (fs)
		FcFontSetDestroy(fs);
	if (os)
		FcObjectSetDestroy(os);
	if (pat)
		FcPatternDestroy(pat);
	qsort(families, (size_t)nfamilies, sizeof families[0], by_name);
	/* (and first, the system's own fixed-width font, whichever that is) */
	memmove(families[1], families[0], (size_t)nfamilies * sizeof families[0]);
	snprintf(families[0], sizeof families[0], "Monospace");
	nfamilies++;
}

static int number_of(const Widget *e, int lo, int hi, int fallback)
{
	char *end;
	long v = strtol(e->text, &end, 10);
	return end == e->text ? fallback : within((int)v, lo, hi);
}

static void fit_now(void *arg)
{
	(void)arg;
	fit();
	ui_damage(view);
}

static void apply(UiWindow *uw)
{
	(void)uw;
	int cols = number_of(p_cols, 20, 400, cfg.cols), rows = number_of(p_rows, 5, 200, cfg.rows);
	if (p_family->value >= 0 && p_family->value < nfamilies)
		snprintf(cfg.family, sizeof cfg.family, "%s", families[p_family->value]);
	cfg.size = sizes[within(p_size->value, 0, (int)(sizeof sizes / sizeof *sizes) - 1)];
	cfg.spacing = 100 + 10 * within(p_spacing->value, 0, 5);
	cfg.cols = cols, cfg.rows = rows;
	cfg.history = number_of(p_history, 0, 100000, cfg.history);   /* (the next window's: this one keeps what it has) */
	cfg.text = within(p_text->value, 0, 15);
	cfg.back = within(p_back->value, 0, 15);
	cfg.palette = within(p_palette->value, 0, 1);
	cfg.cursor = p_cursor[2]->value ? 2 : p_cursor[1]->value ? 1 : 0;
	save_settings();
	open_font();
	size_hints();
	resize_window(cols, rows);
	/* (fitted once the window has the size it was asked: with larger letters in the window as it was, the lines would be cut
	   to the columns that go in it. In a moment all the same, for a window that isn't given another size) */
	ui_timer_cancel(fit_now, NULL);
	ui_timer(300, fit_now, NULL);
	ui_damage(view);
}

static void props_changed(Widget *w)
{
	(void)w;
	ui_sheet_changed(sheet);
}

static void props_gone(UiWindow *uw)
{
	(void)uw;
	sheet = NULL;
}

static void properties(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *tabs[] = {_("Font"), _("Layout"), _("Colors")};
	char t[32];
	sheet = ui_sheet(_("Command Prompt Properties"), tabs, 3, 340, 300, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	uw->on_destroy = props_gone;
	int x, y, w, h;
	ui_sheet_page_rect(sheet, &x, &y, &w, &h);
	(void)h;
#define ON(page, wd) ui_on_page(wd, sheet->tabs, page)
	/* the font */
	list_families();
	const char *names[96];
	int pick = 0;
	for (int i = 0; i < nfamilies; i++) {
		names[i] = families[i];
		if (!strcasecmp(families[i], cfg.family))
			pick = i;
	}
	ON(0, ui_add(uw, UI_LABEL, x, y + 3, 90, 16, _("Font:")));
	ON(0, p_family = ui_add(uw, UI_COMBO, x + 96, y, w - 96, 21, ""));
	ui_set_items(p_family, names, nfamilies);
	p_family->value = nfamilies ? pick : -1;
	ON(0, ui_add(uw, UI_LABEL, x, y + 33, 90, 16, _("Size:")));
	ON(0, p_size = ui_add(uw, UI_COMBO, x + 96, y + 30, 70, 21, ""));
	const char *size_names[sizeof sizes / sizeof *sizes];
	static char size_text[sizeof sizes / sizeof *sizes][8];
	p_size->value = 4;
	for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
		snprintf(size_text[i], sizeof size_text[i], "%d", sizes[i]);
		size_names[i] = size_text[i];
		if (sizes[i] <= cfg.size)
			p_size->value = (int)i;
	}
	ui_set_items(p_size, size_names, (int)(sizeof sizes / sizeof *sizes));
	const char *const spacings[6] = {"100%", "110%", "120%", "130%", "140%", "150%"};
	ON(0, ui_add(uw, UI_LABEL, x + 176, y + 33, w - 176 - 66, 16, _("Line spacing:")));
	ON(0, p_spacing = ui_add(uw, UI_COMBO, x + w - 62, y + 30, 62, 21, ""));
	ui_set_items(p_spacing, spacings, 6);
	p_spacing->value = (cfg.spacing - 100 + 5) / 10;
	ON(0, ui_add(uw, UI_GROUP, x, y + 66, w, 96, _("Cursor Size")));
	const char *cursors[3] = {_("Small"), _("Medium"), _("Large")};
	for (int i = 0; i < 3; i++) {
		ON(0, p_cursor[i] = ui_add(uw, UI_RADIO, x + 14, y + 88 + i * 22, 200, 18, cursors[i]));
		p_cursor[i]->group = 1;
		p_cursor[i]->value = cfg.cursor == i;
		p_cursor[i]->on_change = props_changed;
	}
	/* the layout */
	ON(1, ui_add(uw, UI_GROUP, x, y, w, 84, _("Window Size")));
	ON(1, ui_add(uw, UI_LABEL, x + 14, y + 25, 150, 16, _("Width (columns):")));
	snprintf(t, sizeof t, "%d", term_cols(term));
	ON(1, p_cols = ui_add(uw, UI_EDIT, x + 170, y + 22, 60, 21, t));
	ON(1, ui_add(uw, UI_LABEL, x + 14, y + 53, 150, 16, _("Height (rows):")));
	snprintf(t, sizeof t, "%d", term_rows(term));
	ON(1, p_rows = ui_add(uw, UI_EDIT, x + 170, y + 50, 60, 21, t));
	ON(1, ui_add(uw, UI_GROUP, x, y + 94, w, 56, _("Scrollback")));
	ON(1, ui_add(uw, UI_LABEL, x + 14, y + 119, 150, 16, _("Lines kept:")));
	snprintf(t, sizeof t, "%d", cfg.history);
	ON(1, p_history = ui_add(uw, UI_EDIT, x + 170, y + 116, 60, 21, t));
	/* the colours */
	const char *colours[16] = {_("Black"), _("Maroon"), _("Green"), _("Olive"), _("Navy"), _("Purple"), _("Teal"),
	                           _("Silver"), _("Gray"), _("Red"), _("Lime"), _("Yellow"), _("Blue"), _("Fuchsia"),
	                           _("Aqua"), _("White")};
	ON(2, ui_add(uw, UI_LABEL, x, y + 3, 130, 16, _("Screen text:")));
	ON(2, p_text = ui_add(uw, UI_COMBO, x + 136, y, 150, 21, ""));
	ui_set_items(p_text, colours, 16);
	p_text->value = cfg.text;
	ON(2, ui_add(uw, UI_LABEL, x, y + 33, 130, 16, _("Screen background:")));
	ON(2, p_back = ui_add(uw, UI_COMBO, x + 136, y + 30, 150, 21, ""));
	ui_set_items(p_back, colours, 16);
	p_back->value = cfg.back;
	const char *sets[2] = {_("Classic"), _("Soft")};   /* (what those sixteen names are shown as) */
	ON(2, ui_add(uw, UI_LABEL, x, y + 63, 130, 16, _("Palette:")));
	ON(2, p_palette = ui_add(uw, UI_COMBO, x + 136, y + 60, 150, 21, ""));
	ui_set_items(p_palette, sets, 2);
	p_palette->value = cfg.palette;
#undef ON
	p_family->on_change = p_size->on_change = p_spacing->on_change = p_cols->on_change = p_rows->on_change =
	    p_history->on_change =
	    p_text->on_change = p_back->on_change = p_palette->on_change = props_changed;
	ui_show(uw);
}

static int hook(XEvent *e)
{
	return clip_event(e);
}

int main(int argc, char **argv)
{
	const char *dir = NULL, *title = NULL;
	char **command = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-e") || !strcmp(argv[i], "-x") || !strcmp(argv[i], "--")) {
			command = argv + i + 1;
			break;
		} else if ((!strcmp(argv[i], "-d") || !strcmp(argv[i], "--working-directory")) && i + 1 < argc)
			dir = argv[++i];
		else if (!strncmp(argv[i], "--working-directory=", 20))
			dir = argv[i] + 20;
		else if ((!strcmp(argv[i], "-T") || !strcmp(argv[i], "--title")) && i + 1 < argc)
			title = argv[++i];
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_DFL);
	ui_set_class("deskpad-cmd");
	if (ui_init()) {
		fprintf(stderr, "deskpad-cmd: can't open the display\n");
		return 1;
	}
	Display *d = ui_display();
	clip_init(d);
	ui_event_hook(hook);
	load_settings();
	open_font();
	if (!font) {
		fprintf(stderr, "deskpad-cmd: no font to draw with\n");
		return 1;
	}
	snprintf(base_title, sizeof base_title, "%s", title ? title : _("Command Prompt"));
	win = ui_window(base_title, cfg.cols * cw + 2 * PAD + UI_SCROLL_W, cfg.rows * ch + 2 * PAD, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-cmd");
	ui_main_window(win);
	term = term_new(cfg.cols, cfg.rows, cfg.history, to_child);
	if (!term)
		return 1;
	view = ui_add(win, UI_CUSTOM, 0, 0, win->w, win->h, "");
	view->draw = draw;
	view->event = event;
	view->on_text = on_text;
	view->has_caret = 1;
	view->keep_ltr = 1;   /* (a terminal's columns, left to right, in a window laid out right to left) */
	bar.owner = view;
	win->focus = view;
	win->on_resize = resized;
	size_hints();
	if (!start_child(command, dir)) {
		ui_message(_("Command Prompt"), _("The command interpreter couldn't be started."));
		ui_run();
		return 1;
	}
	ui_show(win);
	ui_run();
	clip_keep();
	if (master >= 0)
		close(master);   /* (the program is hung up on, as when a terminal is switched off) */
	if (child > 0) {
		int status;
		for (int i = 0; i < 20 && waitpid(child, &status, WNOHANG) == 0; i++)
			usleep(10000);
	}
	return 0;
}
