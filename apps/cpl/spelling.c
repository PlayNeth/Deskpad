/* Regional Options' Spelling page: the languages words are checked in (of the dictionaries installed: a word any of
 * them knows is right), and your dictionary, the words added to it from the programs that check. */
#define _GNU_SOURCE
#include "cpl.h"
#include "spell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DICTS 128

static UiSheet *sheet;
static Widget *langs, *words, *word, *add, *del;
static SpellLang dict[MAX_DICTS];
static char ticks[MAX_DICTS];
static char chosen[SPELL_LANGS][16];   /* (what's kept: one whose dictionary isn't installed too) */
static int ndict, nchosen, langs_changed;
static char **mine, **was;             /* your words as they are here, and as they were in the file */
static int nmine, nwas;

static void show_ticks(void)
{
	memset(ticks, 0, sizeof ticks);
	for (int i = 0; i < ndict; i++)
		for (int k = 0; k < nchosen; k++)
			ticks[i] |= !strcmp(dict[i].code, chosen[k]);
}

static void ticked(Widget *w, int i)
{
	(void)w;
	if (i < 0 || i >= ndict)
		return;
	int k = 0;
	while (k < nchosen && strcmp(chosen[k], dict[i].code))
		k++;
	if (k < nchosen) {
		if (nchosen == 1)   /* (one at least) */
			return;
		memmove(chosen[k], chosen[k + 1], sizeof chosen[0] * (size_t)(--nchosen - k));
	} else if (nchosen < SPELL_LANGS)
		strcpy(chosen[nchosen++], dict[i].code);
	show_ticks();
	langs_changed = 1;
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

static int find(char *const *list, int n, const char *w)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i], w))
			return i;
	return -1;
}

static void show_words(int select)
{
	ui_set_items(words, (const char *const *)mine, nmine);
	words->value = select;
	if (select >= 0)
		ui_list_show(words, select);
	del->disabled = select < 0;
	ui_redraw(sheet->win);
}

static void word_chosen(Widget *w)
{
	del->disabled = w->value < 0;
	ui_redraw(sheet->win);
}

static void word_typed(Widget *w)
{
	add->disabled = !*w->text || strchr(w->text, ' ') || strlen(w->text) >= SPELL_WORD;
	ui_redraw(sheet->win);
}

static void word_added(Widget *w)
{
	(void)w;
	if (add->disabled)
		return;
	int at = find(mine, nmine, word->text);
	if (at < 0) {
		char **m = realloc(mine, sizeof *m * (size_t)(nmine + 1)), *c = strdup(word->text);
		if (m)
			mine = m;
		if (!m || !c) {
			free(c);
			return;
		}
		for (at = 0; at < nmine && i18n_collate(mine[at], c) < 0; at++)
			;
		memmove(mine + at + 1, mine + at, sizeof *mine * (size_t)(nmine++ - at));
		mine[at] = c;
		ui_sheet_changed(sheet);
	}
	ui_set_text(word, "");
	add->disabled = 1;
	show_words(at);
}

static void word_removed(Widget *w)
{
	(void)w;
	int i = words->value;
	if (i < 0 || i >= nmine)
		return;
	free(mine[i]);
	memmove(mine + i, mine + i + 1, sizeof *mine * (size_t)(--nmine - i));
	ui_sheet_changed(sheet);
	show_words(i < nmine ? i : nmine - 1);
}

void spelling_page_apply(void)
{
	int bad = langs_changed && spell_choose(chosen, nchosen);
	langs_changed = 0;
	int same = nmine == nwas;
	for (int i = 0; same && i < nmine; i++)
		same = !strcmp(mine[i], was[i]);
	if (!same) {
		/* (words a program added meanwhile are kept: those in the file now that weren't when it was read) */
		char **file, **all;
		int nfile = spell_words(&file), n = 0;
		if ((all = malloc(sizeof *all * (size_t)(nmine + nfile + 1)))) {
			for (int i = 0; i < nmine; i++)
				all[n++] = mine[i];
			for (int i = 0; i < nfile; i++)
				if (find(was, nwas, file[i]) < 0 && find(mine, nmine, file[i]) < 0)
					all[n++] = file[i];
		}
		bad |= !all || spell_words_save(all, n);
		free(all);
		spell_words_free(file, nfile);
		spell_words_free(was, nwas), spell_words_free(mine, nmine);
		nwas = spell_words(&was), nmine = spell_words(&mine);
		show_words(-1);
	}
	if (bad)
		ui_message(_("Regional Options"), _("The settings couldn't be saved.\nCheck that ~/.config can be written to."));
}

void spelling_page_gone(void)
{
	spell_words_free(mine, nmine), spell_words_free(was, nwas);
	mine = was = NULL, nmine = nwas = 0;
	sheet = NULL;
}

void spelling_page(UiSheet *s, int page)
{
	UiWindow *uw = s->win;
	Widget *before = uw->last;
	int x, y, w, h;
	sheet = s, langs_changed = 0;
	ui_sheet_page_rect(s, &x, &y, &w, &h);
	ndict = spell_installed(dict, MAX_DICTS);
	nchosen = spell_chosen(chosen, SPELL_LANGS);
	show_ticks();
	nmine = spell_words(&mine), nwas = spell_words(&was);
	const char *about = ndict ? _("A word is right when any of these languages has it. WordPad, Notepad and Sticky Notes check "
	                              "spelling when it's turned on in their menus.")
	                          : _("No dictionaries are installed. Checking spelling needs Enchant (the enchant package) and a "
	                              "dictionary for your language, such as hunspell-en_us or aspell-pt.");
	int ah = ui_label_h(about, w - 24), bw = ui_text_w(_("Remove"), 0) + 20, lh;
	if (ui_text_w(_("Add"), 0) + 20 > bw)
		bw = ui_text_w(_("Add"), 0) + 20;
	bw = bw < 75 ? 75 : bw;
	lh = (h - ah - 20 - 14 - 8 - 12 - 24 - 29 - 12) / 2;   /* (the two lists: what's left, half each) */
	ui_add(uw, UI_GROUP, x, y, w, 20 + ah + 6 + lh + 12, _("Check spelling in"));
	ui_add(uw, UI_LABEL, x + 12, y + 20, w - 24, ah, about);
	langs = ui_add(uw, UI_LIST, x + 12, y + 20 + ah + 6, w - 24, lh, "");
	langs->view = UI_VIEW_DETAILS;
	langs->sort_col = -1, langs->full_row = 1;
	const char *const cols[] = {_("Language"), _("Code")};
	const int widths[] = {w - 24 - 75 - UI_SCROLL_W - 4, 75}, right[] = {0, 0};
	ui_list_columns(langs, cols, widths, right, 2);
	char rows[MAX_DICTS][sizeof dict->name + sizeof dict->code + 2];
	const char *names[MAX_DICTS], *icons[MAX_DICTS];
	for (int i = 0; i < ndict; i++) {
		snprintf(rows[i], sizeof rows[i], "%.95s\t%.15s", dict[i].name, dict[i].code);
		names[i] = rows[i], icons[i] = "text-x-generic";
	}
	ui_set_items(langs, names, ndict);
	ui_set_item_icons(langs, icons, ndict);
	langs->checks = ticks, langs->on_check = ticked;
	y += 20 + ah + 6 + lh + 12 + 8;
	ui_add(uw, UI_GROUP, x, y, w, s->tabs->y + s->tabs->h - 9 - y, _("Your dictionary"));
	word = ui_add(uw, UI_EDIT, x + 12, y + 21, w - 30 - bw, 21, "");
	word->on_change = word_typed, word->on_activate = word_added;
	add = ui_add(uw, UI_BUTTON, x + w - 12 - bw, y + 20, bw, 23, _("Add"));
	add->on_change = word_added, add->disabled = 1;
	words = ui_add(uw, UI_LIST, x + 12, y + 49, w - 30 - bw, s->tabs->y + s->tabs->h - 9 - 12 - (y + 49), "");
	words->view = UI_VIEW_PLAIN;
	words->on_change = word_chosen;
	del = ui_add(uw, UI_BUTTON, x + w - 12 - bw, y + 49, bw, 23, _("Remove"));
	del->on_change = word_removed;
	for (Widget *a = before ? before->next : uw->first; a; a = a->next)
		ui_on_page(a, s->tabs, page);
	ui_set_items(words, (const char *const *)mine, nmine);
	words->value = -1, del->disabled = 1;
}
