/* Spelling: words looked up in Enchant's dictionaries (Hunspell's, Aspell's, whichever are installed), loaded only by
 * the programs that check, when they do. A word any of the languages chosen (Control Panel > Regional Options) knows is
 * right, so a text in two languages isn't all underlined; so is one in your own dictionary, which every program shares. */
#ifndef DESKPAD_SPELL_H
#define DESKPAD_SPELL_H

#define SPELL_WORD 96     /* (a word longer than this, in bytes, isn't one) */
#define SPELL_LANGS 8     /* (languages checked at once) */

typedef struct { int at, len; } SpellSpan;   /* (bytes of the text it was asked about) */

/* the dictionaries looked for and read, on a thread: ready() is called when they can be asked (and again when the
   settings changed). Asked before then, every word is right */
void spell_start(void (*ready)(void));
int spell_ready(void);
/* Enchant's there, with a dictionary for at least one of the languages chosen (looks, without loading them) */
int spell_available(void);
/* the misspelled words in a line or a paragraph, in order; how many (up to max) */
int spell_text(const char *s, int n, SpellSpan *out, int max);
int spell_ok(const char *w, int n);
/* (lang: the language of the text it's in, whose suggestions come first; NULL: any) */
int spell_suggest(const char *w, int n, const char *lang, char out[][SPELL_WORD], int max);
void spell_ignore(const char *w, int n);   /* (until the program ends) */
int spell_add(const char *w, int n);       /* to your dictionary; 0 when it was saved */
/* the language, of those chosen, most of a text's words are in ("pt_BR"); never "" */
const char *spell_language_of(const char *s, int n);

/* ---------- the settings ---------- */
typedef struct { char code[16], name[96]; } SpellLang;
int spell_installed(SpellLang *out, int max);              /* every dictionary there is, by name */
int spell_chosen(char out[][16], int max);                 /* (the session's language until some are chosen) */
int spell_choose(char codes[][16], int n);                 /* 0 when saved */
/* your dictionary: malloc'd words, in alphabetical order; how many */
int spell_words(char ***out);
void spell_words_free(char **w, int n);
int spell_words_save(char *const *w, int n);

#endif
