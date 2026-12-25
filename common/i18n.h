#ifndef DESKPAD_I18N_H
#define DESKPAD_I18N_H

/* Translations: gettext, text domain "deskpad". _() translates now; N_() only marks a string in a static
   table, which is translated where it's shown. P_() picks the plural form for n. */
#include <libintl.h>
#include <stddef.h>
#include <time.h>

#define _(s) gettext(s)
#define N_(s) (s)
#define C_(c, s) i18n_in(c "\004" s, s)   /* (a word that means two things: c says which, "disk") */
#define P_(s, p, n) ngettext(s, p, (unsigned long)(n))

/* Sets up the locale and the text domain (once). Numbers stay in the C locale for parsing and for the commands
   we build; i18n_number() formats one for show, with the user's decimal separator. */
void i18n_init(void);
const char *i18n_in(const char *key, const char *s);   /* (C_'s: key's translation, else s) */
/* the session's language from ~/.config/locale.conf (Control Panel > Regional Options), put in the environment
   before anything is started (a login screen has set the system's by then): Deskpad, when it starts */
void i18n_session_locale(void);
char *i18n_number(char *out, int n, double v, int decimals);
void i18n_when(time_t t, char *out, size_t n);   /* (a date and a time, as lists of files have them) */
/* a size as Windows shows one: "512 bytes", "1.25 MB", "193 GB" (three figures, the user's decimal separator) */
char *i18n_size(char *out, int n, unsigned long long bytes);
const char *i18n_radix(void);       /* (the decimal separator, for show) */
const char *i18n_thousands(void);   /* (the digit-group separator, for show) */
/* what goes between the items of a list run together, in the menus' language: ", ", Arabic's "، ", Chinese and
   Japanese's "、" */
const char *i18n_list_sep(void);
/* the menus' language, as gettext picks it: "ar_EG.UTF-8", "pt_BR", "C" */
const char *i18n_language(void);
/* the names its files may have, the closest first: "pt_BR", "pt", and "en", which there always is ("": none) */
void i18n_language_names(char out[3][32]);
int i18n_language_is(const char *code);   /* (that language, "ar", in any of its countries) */
/* the taskbar's clock: "15:07", or Windows' "3:07 PM" (AM/PM in English where the language has no words
   for them, as in Portuguese) */
void i18n_clock(char *out, size_t n, const struct tm *tm, int h24);
void i18n_clock_seconds(char *out, size_t n, const struct tm *tm, int h24);   /* ("15:07:32", "3:07:32 PM") */
/* names in the user's alphabetical order (accented letters with their base letter; case not counting in the
   C locale either), and "file2" before "file10" for i18n_natural(). Never 0 for different strings. */
int i18n_collate(const char *a, const char *b);
int i18n_natural(const char *a, const char *b);
/* lowercase, as far as the locale knows letters (UTF-8 in and out; bytes that aren't characters kept as they are),
   for matching what's typed: thread-safe */
void i18n_fold(const char *s, char *out, size_t n);

#endif
