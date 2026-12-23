#define _GNU_SOURCE
#include "proof.h"
#include "grammar.h"
#include "i18n.h"
#include "spell.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int kinds;
static void (*redraw)(void);
static void (*keep)(int kinds);

static void dialog_news(void);

static void news(void)
{
	if (redraw)
		redraw();
	dialog_news();
}

void proof_start(int k, void (*r)(void), void (*kept)(int))
{
	redraw = r, keep = kept, kinds = k;
	if (kinds & PROOF_SPELL)
		spell_start(news);
	if (kinds & PROOF_GRAMMAR)
		grammar_start(news);
}

int proof_kinds(void) { return kinds; }

int proof_spans(const char *s, int n, int k, ProofSpan *out, int max)
{
	int m = 0;
	if (k & PROOF_SPELL) {
		static SpellSpan sp[PROOF_MAX];
		int c = spell_text(s, n, sp, PROOF_MAX);
		for (int i = 0; i < c && m < max; i++)
			out[m++] = (ProofSpan){sp[i].at, sp[i].len, PROOF_SPELL};
	}
	if (k & PROOF_GRAMMAR) {
		const GrammarSpan *g;
		int c = grammar_text(s, n, &g);
		for (int i = 0; i < c && m < max; i++)
			out[m++] = (ProofSpan){g[i].at, g[i].len, PROOF_GRAMMAR};
	}
	return m;
}

void proof_wave(Drawable d, int x0, int x1, int y, RGB c)
{
	for (int x = x0; x < x1; x += 2)
		fill(d, x, y + (x - x0) / 2 % 2, 2, 1, c);
}

RGB proof_colour(int kind, int dark)
{
	return kind == PROOF_SPELL ? dark ? (RGB){255, 96, 96} : (RGB){208, 0, 0} : dark ? (RGB){96, 208, 96} : (RGB){0, 144, 0};
}

/* ---------- the menus ---------- */

enum { ID_SUGGEST = PROOF_ID, ID_IGNORE = PROOF_ID + 16, ID_ADD, ID_DIALOG, ID_SPELL, ID_GRAMMAR, ID_LANGUAGES };
#define MENU_SUGGEST 5

/* the mistake the menu's about */
static struct { long start; int at, len, kind, nsug; char word[SPELL_WORD * 2], sug[MENU_SUGGEST][SPELL_WORD]; } on;

/* a paragraph not checked yet */
static int grammar_waiting(const char *s, int n)
{
	const GrammarSpan *g;
	return grammar_state() >= GRAMMAR_STARTING && !grammar_done(s, n) && (grammar_text(s, n, &g), 1);
}

static const GrammarSpan *grammar_find(const char *s, int n, int at, int len)
{
	const GrammarSpan *g;
	int c = grammar_text(s, n, &g);
	for (int i = 0; i < c; i++)
		if (g[i].at == at && g[i].len == len)
			return &g[i];
	return NULL;
}

/* text cut to so many characters, "..." after it */
static void shorten(const char *s, char *out, size_t n, int chars)
{
	size_t i = 0;
	while (s[i] && i + 8 < n && chars > 0) {
		out[i] = s[i], i++;
		while (((unsigned char)s[i] & 0xc0) == 0x80 && i + 8 < n)
			out[i] = s[i], i++;
		chars--;
	}
	strcpy(out + i, s[i] ? "..." : "");
}

static void put_right(const ProofHost *h, long start, int at, int len, const char *was, const char *with);

int proof_menu(const ProofHost *h, long pos, UiMenuItem *m)
{
	static char message[200];
	long start, next;
	int n, at, k = 0;
	char *s = kinds ? h->text(h->arg, pos, &start, &at, &next, &n) : NULL;
	if (!s)
		return 0;
	static ProofSpan sp[PROOF_MAX];
	ProofSpan *hit = NULL;
	int c = proof_spans(s, n, kinds, sp, PROOF_MAX);
	for (int i = 0; i < c && !hit; i++)
		if (at >= sp[i].at && at <= sp[i].at + sp[i].len && (!h->wanted || h->wanted(h->arg, start, &sp[i])))
			hit = &sp[i];
	const GrammarSpan *g = hit && hit->kind == PROOF_GRAMMAR ? grammar_find(s, n, hit->at, hit->len) : NULL;
	if (!hit || (hit->kind == PROOF_GRAMMAR && !g)) {
		free(s);
		return 0;
	}
	on.start = start, on.at = hit->at, on.len = hit->len, on.kind = hit->kind, on.nsug = 0;
	snprintf(on.word, sizeof on.word, "%.*s", hit->len, s + hit->at);
	if (g) {
		shorten(g->message, message, sizeof message, 60);
		m[k++] = (UiMenuItem){.label = message, .disabled = 1};
		for (int i = 0; i < g->nrepl && on.nsug < MENU_SUGGEST; i++)
			if (*g->repl[i] && strlen(g->repl[i]) < SPELL_WORD)
				strcpy(on.sug[on.nsug++], g->repl[i]);
	} else
		on.nsug = spell_suggest(s + hit->at, hit->len, spell_language_of(s, n), on.sug, MENU_SUGGEST);
	for (int i = 0; i < on.nsug; i++)
		m[k++] = (UiMenuItem){.label = on.sug[i], .id = ID_SUGGEST + i, .bold = 1};
	if (!g && !on.nsug)
		m[k++] = (UiMenuItem){.label = _("(no suggestions)"), .disabled = 1};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("Ignore All"), .id = ID_IGNORE};
	if (!g)
		m[k++] = (UiMenuItem){.label = _("Add to Dictionary"), .id = ID_ADD};
	if (!h->menu_only)
		m[k++] = (UiMenuItem){.label = _("Spelling and Grammar..."), .id = ID_DIALOG};
	m[k++] = (UiMenuItem){.separator = 1};
	free(s);
	return k;
}

int proof_tools(const ProofHost *h, UiMenuItem *m)
{
	int k = 0;
	if (!h->menu_only) {
		m[k++] = (UiMenuItem){.label = _("Spelling and Grammar...\tF7"), .id = ID_DIALOG};
		m[k++] = (UiMenuItem){.separator = 1};
	}
	m[k++] = (UiMenuItem){.label = _("Check Spelling as You Type"), .id = ID_SPELL, .checked = (kinds & PROOF_SPELL) != 0};
	if (!h->menu_only)
		m[k++] = (UiMenuItem){.label = _("Check Grammar as You Type"), .id = ID_GRAMMAR, .checked = (kinds & PROOF_GRAMMAR) != 0};
	m[k++] = (UiMenuItem){.label = _("Languages and Dictionary..."), .id = ID_LANGUAGES};
	return k;
}

/* what's missing said, when it is */
static int can_spell(void)
{
	if (spell_available())
		return 1;
	ui_message(_("Spelling and Grammar"), _("Checking spelling needs Enchant (the enchant package)\nand a dictionary for your language, "
	                                        "such as hunspell-en_us or aspell-pt."));
	return 0;
}

static int can_check(void)
{
	if (grammar_available())
		return 1;
	ui_message(_("Spelling and Grammar"), _("Checking grammar needs LanguageTool (the languagetool package).\nIt runs on this computer: "
	                                        "nothing you write is sent anywhere."));
	return 0;
}

static void turn(int kind)
{
	if (!(kinds & kind) && !(kind == PROOF_SPELL ? can_spell() : can_check()))
		return;
	proof_start(kinds ^ kind, redraw, keep);
	if (kind == PROOF_GRAMMAR && !(kinds & kind))
		grammar_stop();
	if (keep)
		keep(kinds);
	news();
}

static void languages(void)
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			execlp("deskpad-control", "deskpad-control", "regional", "spelling", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

int proof_chosen(const ProofHost *h, int id)
{
	if (id >= ID_SUGGEST && id < ID_SUGGEST + on.nsug)
		put_right(h, on.start, on.at, on.len, on.word, on.sug[id - ID_SUGGEST]);
	else if (id == ID_IGNORE && on.kind == PROOF_SPELL)
		spell_ignore(on.word, (int)strlen(on.word)), news();
	else if (id == ID_IGNORE) {
		long start, next;
		int at, n;
		char *s = h->text(h->arg, on.start, &start, &at, &next, &n);
		const GrammarSpan *g = s ? grammar_find(s, n, on.at, on.len) : NULL;
		if (g)
			grammar_ignore(g);
		free(s);
	} else if (id == ID_ADD) {
		if (spell_add(on.word, (int)strlen(on.word)))
			ui_message(_("Spelling and Grammar"), _("The word couldn't be saved in your dictionary."));
		news();
	} else if (id == ID_DIALOG)
		proof_dialog(h);
	else if (id == ID_SPELL || id == ID_GRAMMAR)
		turn(id == ID_SPELL ? PROOF_SPELL : PROOF_GRAMMAR);
	else if (id == ID_LANGUAGES)
		languages();
	else
		return id >= PROOF_ID && id <= ID_LANGUAGES;
	return 1;
}

/* words changed, if they're still where they were */
static void put_right(const ProofHost *h, long start, int at, int len, const char *was, const char *with)
{
	long s0, next;
	int a, n;
	char *s = h->text(h->arg, start, &s0, &a, &next, &n);
	if (s && s0 == start && at + len <= n && !strncmp(s + at, was, (size_t)len))
		h->replace(h->arg, start, at, len, with);
	free(s);
}

/* ---------- Spelling and Grammar ---------- */

static struct {
	UiWindow *win;
	ProofHost h;
	Widget *what, *sentence, *to, *list, *check, *b[5];
	long start, from_start;       /* (the paragraph looked at; the one it began in) */
	int from, from_at, wrapped;   /* (the byte of it to go on from; where it began) */
	int waiting, found, nfound;
	ProofSpan sp;                 /* the mistake shown */
	char word[1024], *text;       /* its words; its paragraph */
	int n;
	char (*all)[2][SPELL_WORD];   /* Change All's: each word, and what goes there instead */
	int nall;
} d;

enum { B_IGNORE, B_IGNORE_ALL, B_ADD, B_CHANGE, B_CHANGE_ALL };

static void step(void);

static int dialog_kinds(void) { return PROOF_SPELL | (d.check->value ? PROOF_GRAMMAR : 0); }

static void wait_on(void *arg)
{
	(void)arg;
	if (d.win && d.waiting)
		step();
}

static void dialog_news(void)
{
	if (d.win && d.waiting) {
		ui_timer_cancel(wait_on, NULL);
		ui_timer(1, wait_on, NULL);
	}
}

static void show_found(const char *what, int ok)
{
	int h = ui_label_h(what, d.what->w);
	d.found = ok;
	d.what->h = h > 44 ? 44 : h, d.what->y = 52 - d.what->h;   /* (standing on the box under it) */
	ui_set_text(d.what, what);
	for (int i = 0; i < 5; i++)
		d.b[i]->disabled = !ok || ((i == B_ADD || i == B_CHANGE_ALL) && d.sp.kind != PROOF_SPELL);
	d.to->disabled = d.list->disabled = !ok;
	if (!ok) {
		ui_set_items(d.list, NULL, 0);
		ui_set_text(d.to, "");
	}
	ui_redraw(d.win);
}

static void show_mistake(void)
{
	char sug[8][SPELL_WORD], what[512];
	const char *items[8] = {0};
	int n = 0;
	const GrammarSpan *g = d.sp.kind == PROOF_GRAMMAR ? grammar_find(d.text, d.n, d.sp.at, d.sp.len) : NULL;
	if (g) {
		for (int i = 0; i < g->nrepl && n < 8; i++)
			if (strlen(g->repl[i]) < SPELL_WORD)
				strcpy(sug[n++], g->repl[i]);
		snprintf(what, sizeof what, "%.500s", g->message);
	} else {
		n = spell_suggest(d.text + d.sp.at, d.sp.len, spell_language_of(d.text, d.n), sug, 8);
		snprintf(what, sizeof what, "%s", _("Not in the dictionary:"));
	}
	for (int i = 0; i < n; i++)
		items[i] = sug[i];
	ui_set_items(d.list, items, n);
	d.list->value = n ? 0 : -1;
	d.list->scroll = 0;
	ui_set_text(d.to, n ? sug[0] : d.word);
	d.nfound++;
	d.win->focus = n ? d.list : d.to;
	show_found(what, 1);
	d.h.show(d.h.arg, d.start, d.sp.at, d.sp.len);
}

static void finished(void)
{
	const char *t = d.nfound ? _("The check is complete.") : _("The check is complete: no mistakes were found.");
	ui_close(d.win);
	ui_message(_("Spelling and Grammar"), t);
}

static long change(const char *with)
{
	long more = d.h.replace(d.h.arg, d.start, d.sp.at, d.sp.len, with);
	int bytes = (int)strlen(with) - d.sp.len;
	if (d.start < d.from_start)
		d.from_start += more;
	else if (d.wrapped && d.start == d.from_start)
		d.from_at += bytes;
	d.from = d.sp.at + d.sp.len + bytes;
	return more;
}

/* on to the next mistake, from where the last one was: to the text's end, then from its beginning to where it began */
static void step(void)
{
	int k = dialog_kinds();
	d.waiting = 0;
	if (!spell_ready() && spell_available())   /* (its dictionaries still being read) */
		goto wait;
	for (int done = 0; done < 2000; done++) {
		long next, start;
		int at, n;
		char *s = d.h.text(d.h.arg, d.start, &start, &at, &next, &n);
		if (!s)
			break;
		if (start != d.start)
			d.start = start, d.from = at;
		if (d.wrapped && start > d.from_start) {
			free(s);
			finished();
			return;
		}
		static ProofSpan sp[PROOF_MAX];
		ProofSpan *hit = NULL;
		int c = proof_spans(s, n, k, sp, PROOF_MAX);
		for (int i = 0; i < c; i++)
			if (sp[i].at >= d.from && (!hit || sp[i].at < hit->at) && (!d.h.wanted || d.h.wanted(d.h.arg, start, &sp[i])))
				hit = &sp[i];
		if (k & PROOF_GRAMMAR && grammar_waiting(s, n)) {
			free(s);
			goto wait;
		}
		if (d.wrapped && start == d.from_start && (!hit || hit->at >= d.from_at)) {
			free(s);
			finished();
			return;
		}
		if (hit) {
			free(d.text);
			d.text = s, d.n = n, d.sp = *hit;
			snprintf(d.word, sizeof d.word, "%.*s", hit->len, s + hit->at);
			int again = -1;
			for (int i = 0; i < d.nall && hit->kind == PROOF_SPELL; i++)
				if (!strcmp(d.all[i][0], d.word))
					again = i;
			if (again < 0) {
				show_mistake();
				return;
			}
			change(d.all[again][1]);
			continue;
		}
		free(s);
		d.from = 0;
		if (next < 0) {
			if (d.wrapped) {
				finished();
				return;
			}
			d.wrapped = 1, d.start = 0;
		} else
			d.start = next;
	}
	ui_timer(1, wait_on, NULL);   /* (a long text: the window kept answering meanwhile) */
	d.waiting = 1;
	return;
wait:
	d.waiting = 1;
	show_found(grammar_state() == GRAMMAR_STARTING && k & PROOF_GRAMMAR ? _("Starting LanguageTool...") : _("Checking..."), 0);
	ui_timer_cancel(wait_on, NULL);
	ui_timer(500, wait_on, NULL);
}

/* the paragraph's part round the mistake, its words in colour: the lines wrapped, the one it's in in view */
static void draw_sentence(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (!d.found || !d.text)
		return;
	BFont *f = ui_font(0), *b = ui_font(1);
	int lh = font_height(f) + 2, rows = (w->h - 8) / lh, room = w->w - 12, a = d.sp.at, e = a + d.sp.len;
	int from = a, sp = ui_text_w(" ", 0);
	/* (from the sentence's beginning, if it's near) */
	for (int i = a; i > 0 && a - i < 300; i--)
		if (i == 1 || (i > 1 && d.text[i - 1] == ' ' && strchr(".!?\n", d.text[i - 2]))) {
			from = i == 1 ? 0 : i;
			break;
		}
	if (from == a && a > 60)
		for (from = a - 60; from < a && d.text[from - 1] != ' '; from++)
			;
	else if (from == a)
		from = 0;
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	for (int pass = 0, first = 0; pass < 2; pass++) {   /* (measured, then drawn) */
		int x = 0, row = 0;
		for (int i = from; i < d.n && row < first + rows + (pass ? 0 : 1000);) {
			int j = i;
			while (j < d.n && d.text[j] != ' ' && d.text[j] != '\n' && d.text[j] != '\t' && j != (i < a ? a : i < e ? e : d.n))
				j++;
			int in = i >= a && i < e, tw = font_width(in ? b : f, d.text + i, j - i);
			if (x && x + tw > room)
				x = 0, row++;
			if (!pass && i <= a && a <= j)
				first = row >= rows ? row - rows + 1 : 0;
			if (pass && row >= first)
				font_draw(in ? b : f, s, w->x + 6 + x, w->y + 4 + (row - first) * lh + font_ascent(f),
				          in ? proof_colour(d.sp.kind, C_WINDOW.g < 128) : C_TEXT, d.text + i, j - i);
			x += tw, i = j;
			if (i < d.n && (d.text[i] == ' ' || d.text[i] == '\n' || d.text[i] == '\t'))
				x += sp, i++;
		}
	}
	draw_unclip(s);
}

static void suggestion(Widget *w)
{
	if (w->value >= 0 && w->value < w->nitems)
		ui_set_text(d.to, w->items[w->value]);
	ui_redraw(d.win);
}

/* the mistake's still in the text as it was shown? (it can be typed in meanwhile) */
static int still(void)
{
	long start, next;
	int at, n;
	char *s = d.h.text(d.h.arg, d.start, &start, &at, &next, &n);
	int ok = s && d.found && start == d.start && d.sp.at + d.sp.len <= n && n == d.n && !memcmp(s, d.text, (size_t)n);
	free(s);
	return ok;
}

static void pressed(Widget *w)
{
	int i = 0;
	while (i < 5 && d.b[i] != w)
		i++;
	if (!d.found)
		return;
	if (!still()) {   /* (looked for again, from this paragraph's beginning) */
		d.from = 0;
		step();
		return;
	}
	int len = (int)strlen(d.word);
	d.from = d.sp.at + d.sp.len;
	switch (i) {
	case B_IGNORE: break;
	case B_IGNORE_ALL: {
		const GrammarSpan *g = d.sp.kind == PROOF_GRAMMAR ? grammar_find(d.text, d.n, d.sp.at, d.sp.len) : NULL;
		if (g)
			grammar_ignore(g);
		else if (d.sp.kind == PROOF_SPELL)
			spell_ignore(d.word, len), news();
		break;
	}
	case B_ADD:
		if (spell_add(d.word, len))
			ui_message(_("Spelling and Grammar"), _("The word couldn't be saved in your dictionary."));
		news();
		break;
	case B_CHANGE_ALL:
		if (len < SPELL_WORD && strlen(d.to->text) < SPELL_WORD) {
			void *m = realloc(d.all, sizeof *d.all * (size_t)(d.nall + 1));
			if (m) {
				d.all = m;
				strcpy(d.all[d.nall][0], d.word), strcpy(d.all[d.nall++][1], d.to->text);
			}
		}
		/* fall through */
	default: change(d.to->text);
	}
	step();
}

static void chosen(Widget *w)
{
	(void)w;
	pressed(d.b[B_CHANGE]);
}

static void grammar_ticked(Widget *w)
{
	if (w->value && !can_check())
		w->value = 0;
	else if (w->value)
		grammar_start(news);
	else if (!(kinds & PROOF_GRAMMAR))
		grammar_stop();
	if (d.found && still())
		d.from = d.sp.at;
	step();
}

static void closed(Widget *w)
{
	(void)w;
	ui_close(d.win);
}

static void gone(UiWindow *uw)
{
	(void)uw;
	ui_timer_cancel(wait_on, NULL);
	grammar_hurry(0);
	if (!(kinds & PROOF_GRAMMAR))
		grammar_stop();
	free(d.text), free(d.all);
	memset(&d, 0, sizeof d);
}

void proof_dialog(const ProofHost *h)
{
	if (d.win) {
		XRaiseWindow(ui_display(), d.win->xwin);
		return;
	}
	if (!can_spell())
		return;
	static const char *const names[5] = {N_("Ignore"), N_("Ignore All"), N_("Add to Dictionary"), N_("Change"), N_("Change All")};
	int bw = 100;
	for (int i = 0; i < 5; i++)
		bw = ui_text_w(_(names[i]), 0) + 20 > bw ? ui_text_w(_(names[i]), 0) + 20 : bw;
	const int lw = 330, W = 10 + lw + 10 + bw + 10, H = 308;
	UiWindow *uw = ui_window(_("Spelling and Grammar"), W, H, 1);
	if (!uw)
		return;
	memset(&d, 0, sizeof d);
	d.win = uw, d.h = *h;
	uw->on_destroy = gone;
	d.what = ui_add(uw, UI_LABEL, 10, 8, lw, 44, "");
	d.what->clip = 1;
	d.sentence = ui_add(uw, UI_CUSTOM, 10, 54, lw, 70, "");
	d.sentence->draw = draw_sentence;
	d.sentence->keep_ltr = 1;
	ui_add(uw, UI_LABEL, 10, 132, lw, 16, _("Change to:"));
	d.to = ui_add(uw, UI_EDIT, 10, 149, lw, 21, "");
	d.to->on_activate = chosen;
	ui_add(uw, UI_LABEL, 10, 177, lw, 16, _("Suggestions:"));
	d.list = ui_add(uw, UI_LIST, 10, 194, lw, 72, "");
	d.list->view = UI_VIEW_PLAIN;
	d.list->on_change = suggestion;
	d.list->on_activate = chosen;
	static const int by[5] = {54, 80, 106, 148, 174};
	for (int i = 0; i < 5; i++) {
		d.b[i] = ui_add(uw, UI_BUTTON, 20 + lw, by[i], bw, 23, _(names[i]));
		d.b[i]->on_change = pressed;
	}
	d.b[B_CHANGE]->is_default = 1;
	d.check = ui_add(uw, UI_CHECK, 10, H - 30, lw, 18, _("Check grammar"));
	d.check->value = (kinds & PROOF_GRAMMAR) != 0 && grammar_state() >= GRAMMAR_STARTING;
	d.check->on_change = grammar_ticked;
	Widget *b = ui_add(uw, UI_BUTTON, 20 + lw, H - 33, bw, 23, _("Close"));
	b->is_cancel = 1, b->on_change = closed;
	if (h->owner)
		XSetTransientForHint(ui_display(), uw->xwin, h->owner->xwin);
	grammar_hurry(1);
	spell_start(news);
	long next;
	int n;
	char *s = d.h.text(d.h.arg, d.h.caret(d.h.arg), &d.start, &d.from, &next, &n);
	/* (from the beginning of the word the caret's in) */
	while (s && d.from > 0 && s[d.from - 1] != ' ' && s[d.from - 1] != '\n')
		d.from--;
	free(s);
	d.from_start = d.start, d.from_at = d.from;
	show_found(_("Checking..."), 0);
	ui_show(uw);
	step();
}

void proof_forget(UiWindow *owner)
{
	if (d.win && d.h.owner == owner)
		ui_close(d.win);
}
