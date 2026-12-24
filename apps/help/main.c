/* deskpad-help: Help. The topics that describe Deskpad, in a window like Windows 2000's Help: on the left the
 * Contents (books of topics), the Index (the words each topic is filed under) and Search (every topic's text
 * looked through); on the right the topic, with links to others and to the programs and settings it speaks of.
 *
 * The topics are one text file a language (share/deskpad/help/pt_BR.txt, en.txt; help/ in the source), in a few
 * marks at the start of lines:
 *
 *   = Book                    a book in the Contents; the topics after it are its
 *   @ id | Title | words      a topic begins: the name links use, its title, its Index words (split by ;)
 *   # Heading                 a heading in a topic
 *   - text                    an item of a list
 *   1. text                   a numbered step
 *   > id                      a link to another topic (shown as its title)
 *   ! command | text          a link that runs a command
 *   + keys | what they do     a row of a table of two columns (the first one of a topic: the columns' names)
 *   (anything else)           a paragraph; an empty line ends it
 *
 *   deskpad-help [TOPIC]
 */
#define _GNU_SOURCE
#include "config.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "ui.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

enum { LEFT_W = 290, TOP = 36, GAP = 6, MAX_TOPICS = 256, MAX_BOOKS = 32, MAX_WORDS = 1024, MAX_LINKS = 64 };

typedef struct {
	char *id, *title, *words;
	char **lines;   /* its body, a line each, the marks still on them */
	int nlines, book;
} Topic;

static char *text;   /* the file, cut into strings where it's read */
static Topic topics[MAX_TOPICS];
static int ntopics;
static char *books[MAX_BOOKS];
static int nbooks, book_open[MAX_BOOKS];

typedef struct { const char *word; int topic; } Word;
static Word words[MAX_WORDS];
static int nwords;

static UiWindow *win;
static Widget *tabs, *back_b, *fwd_b, *contents, *index_e, *index_l, *search_e, *search_b, *search_l, *view;
static BFont *title_font;
static UiBar bar;
static int cur = -1, history[128], nhist, hist_at;
static int tree_topic[MAX_TOPICS + MAX_BOOKS];   /* the Contents' rows: a topic, or -1 - a book */
static char tree_levels[MAX_TOPICS + MAX_BOOKS], tree_expand[MAX_TOPICS + MAX_BOOKS];
static int index_topic[MAX_WORDS], nindex, found[MAX_TOPICS], nfound;
/* the links drawn in the topic, where a click finds them */
static struct { int x, y, w, h; const char *target; int run; } links[MAX_LINKS];
static int nlinks;

/* ----- the topics ----- */

static char *trim(char *s)
{
	while (*s == ' ' || *s == '\t')
		s++;
	char *e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
		*--e = 0;
	return s;
}

static int by_word(const void *a, const void *b)
{
	const Word *x = a, *y = b;
	int c = strcoll(x->word, y->word);
	return c ? c : x->topic - y->topic;
}

static int find_topic(const char *id)
{
	for (int i = 0; i < ntopics; i++)
		if (!strcmp(topics[i].id, id))
			return i;
	return -1;
}

/* the file read: 1 when it had topics */
static int load(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	rewind(f);
	text = size > 0 ? malloc((size_t)size + 2) : NULL;
	if (!text || fread(text, 1, (size_t)size, f) != (size_t)size) {
		fclose(f);
		free(text);
		text = NULL;
		return 0;
	}
	fclose(f);
	text[size] = '\n', text[size + 1] = 0;
	int nl = 0;
	for (char *p = text; *p; p++)
		nl += *p == '\n';
	char **all = calloc((size_t)nl + 1, sizeof *all);   /* (every topic's lines, one after another) */
	if (!all)
		return 0;
	int n = 0;
	Topic *t = NULL;
	for (char *line = text, *end; (end = strchr(line, '\n')); line = end + 1) {
		*end = 0;
		if (line[0] == '=' && line[1] == ' ' && nbooks < MAX_BOOKS) {
			books[nbooks++] = trim(line + 2);
			t = NULL;
		} else if (line[0] == '@' && line[1] == ' ' && ntopics < MAX_TOPICS) {
			char *bar1 = strchr(line, '|'), *bar2 = bar1 ? strchr(bar1 + 1, '|') : NULL;
			if (!bar1)
				continue;
			*bar1 = 0;
			if (bar2)
				*bar2 = 0;
			t = &topics[ntopics++];
			t->id = trim(line + 2), t->title = trim(bar1 + 1), t->words = bar2 ? trim(bar2 + 1) : "";
			t->book = nbooks - 1;
			t->lines = &all[n];
		} else if (t) {
			all[n++] = line;
			t->nlines++;
		}
	}
	/* the Index: each topic under its own title and under each of its words */
	for (int i = 0; i < ntopics; i++) {
		if (nwords < MAX_WORDS)
			words[nwords].word = topics[i].title, words[nwords++].topic = i;
		for (char *w = topics[i].words, *semi; w && *w && nwords < MAX_WORDS; w = semi ? semi + 1 : NULL) {
			if ((semi = strchr(w, ';')))
				*semi = 0;
			w = trim(w);
			if (*w && strcasecmp(w, topics[i].title))
				words[nwords].word = w, words[nwords++].topic = i;
		}
	}
	qsort(words, (size_t)nwords, sizeof *words, by_word);
	return ntopics > 0;
}

/* the topics in the user's language, else in English */
static int load_any(void)
{
	const char *dir = getenv("DESKPAD_HELPDIR"), *lang = i18n_language();
	char path[1024], l[32];
	snprintf(l, sizeof l, "%s", lang);
	l[strcspn(l, ".@")] = 0;
	const char *tries[3] = {l, NULL, "en"};
	char two[32];
	snprintf(two, sizeof two, "%s", l);
	two[strcspn(two, "_")] = 0;
	tries[1] = two;
	for (int i = 0; i < 3; i++) {
		if (!*tries[i])
			continue;
		if (dir && *dir)
			snprintf(path, sizeof path, "%s/%s.txt", dir, tries[i]);
		else
			snprintf(path, sizeof path, "%s/../deskpad/help/%s.txt", LOCALEDIR, tries[i]);
		if (load(path))
			return 1;
	}
	return 0;
}

/* lower case, accents and all (for searching): a new string */
static char *lowered(const char *s)
{
	size_t n = strlen(s);
	wchar_t *w = malloc((n + 1) * sizeof *w);
	char *out = malloc(n * 4 + 1);
	if (!w || !out || mbstowcs(w, s, n + 1) == (size_t)-1) {
		free(w);
		if (out) {   /* (not text the locale can read: its ASCII lowered) */
			for (size_t i = 0; i <= n; i++)
				out[i] = (char)tolower((unsigned char)s[i]);
		}
		return out;
	}
	for (wchar_t *p = w; *p; p++)
		*p = (wchar_t)towlower((wint_t)*p);
	if (wcstombs(out, w, n * 4 + 1) == (size_t)-1)
		*out = 0;
	free(w);
	return out;
}

/* ----- the topic shown ----- */

static const RGB LINK = {0, 0, 192};
static int sight_top, sight_bottom;   /* (the part of the window the topic shows in: what's outside it isn't drawn) */

/* text drawn from (x, y) wrapped at w pixels; where the next line would begin. With s NULL only measured. */
static int wrapped(Surface *s, BFont *f, RGB c, int x, int y, int w, const char *t)
{
	int lh = font_height(f) + 2;
	const char *line = t;
	while (*line) {
		const char *end = line, *fit = NULL;
		for (;;) {   /* (as many words as fit, Chinese and Japanese broken between their characters; one too long
		                for the line goes on it all the same) */
			const char *stop = end;
			while (*stop && *stop != ' ' && !(stop > end && font_break_before(line, (int)(stop - line))))
				stop++;
			if (font_width(f, line, (int)(stop - line)) > w && fit)
				break;
			fit = stop;
			if (!*stop)
				break;
			end = *stop == ' ' ? stop + 1 : stop;
		}
		if (s && y + lh > sight_top && y < sight_bottom)
			font_draw(f, s, x, y + font_ascent(f), c, line, (int)(fit - line));
		y += lh;
		line = fit;
		while (*line == ' ')
			line++;
	}
	return y;
}

/* a table's row: its first column's words (len bytes of them) and where its second's begin; NULL: it isn't one */
static const char *row_cut(const char *l, int *len, const char **second)
{
	const char *sep = l[0] == '+' && l[1] == ' ' ? strstr(l + 2, " | ") : NULL;
	if (!sep)
		return NULL;
	*len = (int)(sep - l - 2), *second = sep + 3;
	return l + 2;
}

/* how wide the first column of a topic's rows is: the same all down it, whatever's between them */
static int first_column(const Topic *t, int tw)
{
	int w = 0, len;
	for (int i = 0; i < t->nlines; i++) {
		const char *what, *keys = row_cut(t->lines[i], &len, &what);
		int k = keys ? font_width(ui_font(0), keys, len) : 0;
		w = k > w ? k : w;
	}
	return w < tw * 2 / 5 ? w : tw * 2 / 5;
}

static int page(Surface *s, int x0, int y0, int w)
{
	BFont *f = ui_font(0), *bold = ui_font(1);
	const Topic *t = &topics[cur];
	int x = x0 + 14, y = y0 + 12, tw = w - 28, para = 0, rows = 0, col = first_column(t, tw - 24);
	char buf[4096] = "";
	if (s)
		nlinks = 0;
	y = wrapped(s, title_font, C_TEXT, x, y, tw, t->title) + 4;
	if (s)
		line(s->pm, x, y, x + tw, y, C_SHADOW);
	y += 10;
	for (int i = 0; i <= t->nlines; i++) {
		const char *l = i < t->nlines ? t->lines[i] : "";
		int mark = l[0] && l[1] == ' ' && strchr("#->!+", l[0]) ? l[0] : 0;
		int step = isdigit((unsigned char)l[0]) && (l[1] == '.' || (isdigit((unsigned char)l[1]) && l[2] == '.'));
		/* (a paragraph runs until an empty line or a marked one) */
		if (para && (!*l || mark || step)) {
			y = wrapped(s, f, C_TEXT, x, y, tw, buf) + 8;
			para = 0, *buf = 0;
		}
		if (!*l)
			continue;
		if (mark == '#')
			y = wrapped(s, bold, C_TEXT, x, y + 6, tw, l + 2) + 4;
		else if (mark == '-') {
			if (s)
				fill(s->pm, x + 6, y + font_height(f) / 2 - 1, 4, 4, C_TEXT);
			y = wrapped(s, f, C_TEXT, x + 20, y, tw - 20, l + 2) + 3;
		} else if (mark == '+') {
			int len;
			const char *what, *first = row_cut(l, &len, &what);
			if (!first)
				continue;
			char keys[200];
			snprintf(keys, sizeof keys, "%.*s", len, first);
			BFont *rf = rows++ ? f : bold;
			int y1 = wrapped(s, rf, C_TEXT, x + 6, y, col, keys);
			int y2 = wrapped(s, rf, C_TEXT, x + 18 + col, y, tw - col - 24, what);
			y = (y1 > y2 ? y1 : y2) + 1;
			if (s)
				line(s->pm, x, y, x + tw, y, rows > 1 ? C_FACE : C_SHADOW);
			y += 4;
		} else if (step) {
			const char *dot = strchr(l, '.');
			if (s)
				font_draw(f, s, x + 2, y + font_ascent(f), C_TEXT, l, (int)(dot - l + 1));
			y = wrapped(s, f, C_TEXT, x + 20, y, tw - 20, dot + 1 + (dot[1] == ' ')) + 3;
		} else if (mark == '>' || mark == '!') {
			const char *label = l + 2, *target = l + 2;
			if (mark == '>') {
				int k = find_topic(l + 2);
				if (k < 0)
					continue;
				label = topics[k].title;
			} else {
				const char *sep = strchr(l, '|');
				if (!sep)
					continue;
				label = sep + 1 + (sep[1] == ' ');
			}
			int lw = font_width(f, label, -1), y1;
			if (s) {   /* (a little arrow, then the words, underlined) */
				for (int k = 0; k < 4; k++)
					line(s->pm, x + 6 + k, y + font_height(f) / 2 - 3 + k, x + 6 + k, y + font_height(f) / 2 + 3 - k, LINK);
			}
			y1 = wrapped(s, f, LINK, x + 20, y, tw - 20, label);
			if (s && lw <= tw - 20)
				line(s->pm, x + 20, y + font_ascent(f) + 1, x + 20 + lw, y + font_ascent(f) + 1, LINK);
			if (s && nlinks < MAX_LINKS) {
				links[nlinks].x = x, links[nlinks].y = y, links[nlinks].w = (lw < tw - 20 ? lw : tw - 20) + 20;
				links[nlinks].h = y1 - y;
				links[nlinks].target = target;
				links[nlinks++].run = mark == '!';
			}
			y = y1 + 3;
		} else {
			size_t k = strlen(buf);
			if (!para && i && !strncmp(t->lines[i - 1], "+ ", 2))   /* (under a table: not right under its line) */
				y += 6;
			snprintf(buf + k, sizeof buf - k, "%s%s", k ? " " : "", l);
			para = 1;
		}
	}
	return y + 12 - y0;
}

static void view_draw(Widget *w, Surface *s)
{
	int vw = w->w - UI_SCROLL_W - 4;
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (cur < 0)
		return;
	/* (how tall the topic is at this width: measured once, not at each step of a scroll) */
	static int measured = -1, measured_w, total;
	if (measured != cur || measured_w != vw)
		total = page(NULL, 0, 0, vw), measured = cur, measured_w = vw;
	bar.vis = w->h - 4, bar.total = total, bar.line = 24;
	ui_bar_clamp(&bar);
	sight_top = w->y + 2, sight_bottom = w->y + w->h - 2;
	draw_clip(s, w->x + 2, w->y + 2, vw, w->h - 4);
	page(s, w->x + 2, w->y + 2 - bar.first, vw);
	draw_unclip(s);
	ui_scrollbar(s->pm, w->x + w->w - UI_SCROLL_W - 2, w->y + 2, w->h - 4, bar.first, w->h - 4, total);
}

static void fill_contents(void);

static void show(int topic, int remember)
{
	if (topic < 0 || topic >= ntopics)
		return;
	if (remember && topic != cur) {
		if (hist_at + 1 < nhist)
			nhist = hist_at + 1;   /* (a new way on: what was ahead is forgotten) */
		if (nhist == (int)(sizeof history / sizeof *history))
			memmove(history, history + 1, (size_t)--nhist * sizeof *history);
		history[nhist++] = topic;
		hist_at = nhist - 1;
	}
	cur = topic;
	bar.first = 0;
	back_b->disabled = hist_at <= 0;
	fwd_b->disabled = hist_at >= nhist - 1;
	if (topics[topic].book >= 0)
		book_open[topics[topic].book] = 1;
	fill_contents();
	ui_redraw(win);
}

static void run(const char *l)
{
	const char *sep = strchr(l, '|');
	char cmd[600];
	snprintf(cmd, sizeof cmd, "exec %.*s", (int)(sep ? sep - l : (long)strlen(l)), l);
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

static void scroll_by(int by)
{
	bar.first += by;
	ui_bar_clamp(&bar);
	ui_damage(view);
}

static int view_event(Widget *w, XEvent *e)
{
	static int on_bar;
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5))
		scroll_by(e->xbutton.button == Button4 ? -48 : 48);
	else if (e->type == ButtonPress && e->xbutton.button == Button1 && e->xbutton.x >= w->x + w->w - UI_SCROLL_W - 2) {
		on_bar = 1;
		ui_bar_press(&bar, e->xbutton.y - w->y - 2, w->h - 4);
	} else if (e->type == ButtonPress && e->xbutton.button == Button1) {
		for (int i = 0; i < nlinks; i++)
			if (e->xbutton.x >= links[i].x && e->xbutton.x < links[i].x + links[i].w && e->xbutton.y >= links[i].y &&
			    e->xbutton.y < links[i].y + links[i].h) {
				if (links[i].run)
					run(links[i].target);
				else
					show(find_topic(links[i].target), 1);
				break;
			}
	} else if (e->type == MotionNotify && on_bar)
		ui_bar_motion(&bar, e->xmotion.y - w->y - 2);
	else if (e->type == ButtonRelease && e->xbutton.button == Button1 && on_bar)
		ui_bar_release(&bar), on_bar = 0;
	return 1;
}

static int view_key(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n, (void)state;
	int by = sym == XK_Down ? 24 : sym == XK_Up ? -24 : sym == XK_Next || sym == XK_space ? w->h - 28
	         : sym == XK_Prior ? -(w->h - 28) : sym == XK_Home ? -bar.total : sym == XK_End ? bar.total : 0;
	if (!by)
		return 0;
	scroll_by(by);
	return 1;
}

/* ----- the left side ----- */

static void fill_contents(void)
{
	const char *items[MAX_TOPICS + MAX_BOOKS], *icons[MAX_TOPICS + MAX_BOOKS];
	int n = 0, sel = -1;
	for (int b = -1; b < nbooks; b++) {
		if (b >= 0) {
			tree_topic[n] = -1 - b;
			tree_levels[n] = 0;
			tree_expand[n] = book_open[b] ? 2 : 1;
			icons[n] = book_open[b] ? "folder-open" : "folder";
			items[n++] = books[b];
		}
		for (int i = 0; i < ntopics; i++) {
			if (topics[i].book != b || (b >= 0 && !book_open[b]))
				continue;
			if (i == cur)
				sel = n;
			tree_topic[n] = i;
			tree_levels[n] = b >= 0;
			tree_expand[n] = 0;
			icons[n] = "help-browser";
			items[n++] = topics[i].title;
		}
	}
	contents->levels = tree_levels;
	contents->expand = tree_expand;
	ui_set_items(contents, items, n);
	ui_set_item_icons(contents, icons, n);
	contents->value = sel;
}

static void contents_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < w->nitems && tree_topic[w->value] >= 0)
		show(tree_topic[w->value], 1);
}

static void contents_toggled(Widget *w, int i)
{
	(void)w;
	if (tree_topic[i] < 0) {
		book_open[-1 - tree_topic[i]] ^= 1;
		fill_contents();
		ui_redraw(win);
	}
}

static void contents_activated(Widget *w)
{
	if (w->value >= 0 && w->value < w->nitems && tree_topic[w->value] < 0)
		contents_toggled(w, w->value);
}

/* the Index: every word, or the ones with what's typed in them */
static void fill_index(void)
{
	const char *items[MAX_WORDS];
	static char rows[MAX_WORDS][200];
	static char *low[MAX_WORDS];   /* (each word in lower case: made once, looked through at every letter typed) */
	char *want = lowered(index_e->text);
	nindex = 0;
	for (int i = 0; i < nwords; i++) {
		if (!low[i])
			low[i] = lowered(words[i].word);
		if (want && *want && !(low[i] && strstr(low[i], want)))
			continue;
		/* (a word two topics are under: each says which) */
		int twin = (i > 0 && !strcasecmp(words[i - 1].word, words[i].word)) ||
		           (i + 1 < nwords && !strcasecmp(words[i + 1].word, words[i].word));
		if (twin)
			snprintf(rows[nindex], sizeof rows[0], "%.80s (%.100s)", words[i].word, topics[words[i].topic].title);
		else
			snprintf(rows[nindex], sizeof rows[0], "%.190s", words[i].word);
		index_topic[nindex] = words[i].topic;
		items[nindex] = rows[nindex];
		nindex++;
	}
	free(want);
	ui_set_items(index_l, items, nindex);
	index_l->value = nindex ? 0 : -1;
	index_l->scroll = 0;
}

static void index_typed(Widget *w)
{
	(void)w;
	fill_index();
	ui_redraw(win);
}

static void index_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < nindex)
		show(index_topic[w->value], 1);
}

static void index_entered(Widget *w)
{
	(void)w;
	index_chosen(index_l);
}

/* Search: the topics with every word typed somewhere in them */
static void search(Widget *w)
{
	(void)w;
	const char *items[MAX_TOPICS] = {0};
	char *want = lowered(search_e->text);
	nfound = 0;
	for (int i = 0; want && *trim(want) && i < ntopics; i++) {
		size_t len = 1;   /* (its title and its Index words, which are in `words`, and its text) */
		for (int k = 0; k < nwords; k++)
			len += words[k].topic == i ? strlen(words[k].word) + 1 : 0;
		for (int k = 0; k < topics[i].nlines; k++)
			len += strlen(topics[i].lines[k]) + 1;
		char *all = malloc(len), *low;
		if (!all)
			break;
		size_t o = 0;
		*all = 0;
		for (int k = 0; k < nwords; k++)
			if (words[k].topic == i)
				o += (size_t)sprintf(all + o, "%s ", words[k].word);
		for (int k = 0; k < topics[i].nlines; k++)
			o += (size_t)sprintf(all + o, "%s ", topics[i].lines[k]);
		low = lowered(all);
		free(all);
		int hit = low != NULL;
		char *copy = strdup(want);
		for (char *tok = copy ? strtok(copy, " ") : NULL; tok && hit; tok = strtok(NULL, " "))
			hit = strstr(low, tok) != NULL;
		free(copy), free(low);
		if (hit) {
			found[nfound] = i;
			items[nfound++] = topics[i].title;
		}
	}
	free(want);
	ui_set_items(search_l, items, nfound);
	search_l->value = nfound ? 0 : -1;
	search_l->scroll = 0;
	if (nfound)
		show(found[0], 1);
	ui_redraw(win);
}

static void search_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < nfound)
		show(found[w->value], 1);
}

static void go_back(Widget *w)
{
	(void)w;
	if (hist_at > 0)
		show(history[--hist_at], 0);
}

static void go_forward(Widget *w)
{
	(void)w;
	if (hist_at < nhist - 1)
		show(history[++hist_at], 0);
}

static void layout(UiWindow *uw)
{
	int h = uw->h - TOP - GAP, lx = GAP, ly = TOP, pw = LEFT_W - 12, px = lx + 6, py = ly + 28, ph = h - 34;
	tabs->x = lx, tabs->y = ly, tabs->w = LEFT_W, tabs->h = h;
	contents->x = px, contents->y = py, contents->w = pw, contents->h = ph;
	index_e->x = px, index_e->y = py, index_e->w = pw, index_e->h = 21;
	index_l->x = px, index_l->y = py + 27, index_l->w = pw, index_l->h = ph - 27;
	search_e->x = px, search_e->y = py, search_e->w = pw - 96, search_e->h = 21;
	search_b->x = px + pw - 90, search_b->y = py - 1, search_b->w = 90, search_b->h = 23;
	search_l->x = px, search_l->y = py + 27, search_l->w = pw, search_l->h = ph - 27;
	view->x = lx + LEFT_W + GAP, view->y = TOP, view->w = uw->w - view->x - GAP, view->h = h;
}

static int key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if ((state & Mod1Mask) && sym == XK_Left) {
		go_back(NULL);
		return 1;
	}
	if ((state & Mod1Mask) && sym == XK_Right) {
		go_forward(NULL);
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	ui_set_class("deskpad-help");
	if (ui_init()) {
		fprintf(stderr, "deskpad-help: can't open the display\n");
		return 1;
	}
	if (!load_any()) {
		ui_message(_("Help"), _("The Help topics weren't found. They are installed with Deskpad, in share/deskpad/help."));
		ui_run();
		return 1;
	}
	title_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=17:bold");
	if (!title_font)
		title_font = ui_font(1);
	win = ui_window(_("Help"), 840, 560, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "help-browser");
	ui_main_window(win);
	win->on_resize = layout;
	win->on_key = key;
	back_b = ui_add(win, UI_BUTTON, GAP, 7, 80, 23, _("Back"));
	back_b->on_change = go_back;
	fwd_b = ui_add(win, UI_BUTTON, GAP + 86, 7, 80, 23, _("Forward"));
	fwd_b->on_change = go_forward;
	tabs = ui_add(win, UI_TABS, 0, 0, 10, 10, "");
	const char *pages[] = {_("Contents"), _("Index"), _("Search")};
	ui_set_items(tabs, pages, 3);
	contents = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	contents->view = UI_VIEW_DETAILS;
	contents->full_row = 1;
	contents->sort_col = -1;
	const char *const col[] = {_("Topics")};
	const int cw[] = {LEFT_W - 12 - UI_SCROLL_W - 6}, right[] = {0};
	ui_list_columns(contents, col, cw, right, 1);
	contents->on_change = contents_chosen;
	contents->on_expand = contents_toggled;
	contents->on_activate = contents_activated;
	ui_on_page(contents, tabs, 0);
	index_e = ui_add(win, UI_EDIT, 0, 0, 10, 10, "");
	index_e->hint = _("Type the word to find");
	index_e->on_change = index_typed;
	index_e->on_activate = index_entered;
	index_l = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	index_l->view = UI_VIEW_PLAIN;
	index_l->on_change = index_chosen;
	ui_on_page(index_e, tabs, 1), ui_on_page(index_l, tabs, 1);
	search_e = ui_add(win, UI_EDIT, 0, 0, 10, 10, "");
	search_e->on_activate = search;
	search_b = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("List Topics"));
	search_b->on_change = search;
	search_l = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	search_l->view = UI_VIEW_PLAIN;
	search_l->on_change = search_chosen;
	ui_on_page(search_e, tabs, 2), ui_on_page(search_b, tabs, 2), ui_on_page(search_l, tabs, 2);
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = view_draw;
	view->event = view_event;
	view->on_text = view_key;
	bar.owner = view;
	if (nbooks)
		book_open[0] = 1;
	layout(win);
	fill_index();
	int first = argc > 1 ? find_topic(argv[1]) : 0;
	show(first >= 0 ? first : 0, 1);
	win->focus = contents;
	ui_show(win);
	ui_run();
	return 0;
}
