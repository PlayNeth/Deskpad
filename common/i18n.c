#include "i18n.h"
#include "config.h"
#include "util.h"

#include <ctype.h>
#include <langinfo.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>

#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

static char radix[8] = ".", thousands[8] = ",";
static int plain_order = 1;   /* (the C locale's order is by byte, capitals first: compare without case then) */

void i18n_init(void)
{
	static int done;
	if (done)
		return;
	done = 1;
	setlocale(LC_ALL, "");
	/* the user's decimal separator, for show only: LC_NUMERIC itself stays "C" so that atof() of xrandr's
	   output and the numbers in the commands we build keep their dots */
	const char *r = nl_langinfo(RADIXCHAR);
	if (r && *r && strlen(r) < sizeof radix)
		strcpy(radix, r);
	const char *t = nl_langinfo(THOUSEP);   /* (none in "C": Windows' comma then) */
	if (t && *t && strlen(t) < sizeof thousands)
		strcpy(thousands, t);
	setlocale(LC_NUMERIC, "C");
	const char *co = setlocale(LC_COLLATE, NULL);
	plain_order = !co || !strcmp(co, "C") || !strcmp(co, "POSIX") || !strncmp(co, "C.", 2);
	const char *dir = getenv("DESKPAD_LOCALEDIR");
	bindtextdomain("deskpad", dir && *dir ? dir : LOCALEDIR);
	bind_textdomain_codeset("deskpad", "UTF-8");
	textdomain("deskpad");
}

char *i18n_number(char *out, int n, double v, int decimals)
{
	char t[64];
	snprintf(t, sizeof t, "%.*f", decimals, v);
	char *dot = strchr(t, '.');
	if (dot && strcmp(radix, "."))
		snprintf(out, (size_t)n, "%.*s%s%s", (int)(dot - t), t, radix, dot + 1);
	else
		snprintf(out, (size_t)n, "%s", t);
	return out;
}

char *i18n_size(char *out, int n, unsigned long long b)
{
	static const char *const units[] = {"KB", "MB", "GB", "TB", "PB", "EB"};
	if (b < 1024) {
		snprintf(out, (size_t)n, P_("%llu byte", "%llu bytes", b), b);
		return out;
	}
	double v = (double)b / 1024;
	int u = 0;
	while (v >= 1000 && u < 5)   /* (1000, not 1024: "1,000 KB" is never shown, "0.97 MB" is) */
		v /= 1024, u++;
	char num[32];
	i18n_number(num, sizeof num, v, v < 10 ? 2 : v < 100 ? 1 : 0);
	snprintf(out, (size_t)n, "%s %s", num, units[u]);
	return out;
}

const char *i18n_radix(void)
{
	return radix;
}

const char *i18n_thousands(void)
{
	return thousands;
}

static void clock_text(char *out, size_t n, const struct tm *tm, int h24, const char *sec)
{
	if (h24) {
		snprintf(out, n, "%02d:%02d%s", tm->tm_hour, tm->tm_min, sec);
		return;
	}
	char ap[16] = "";
	strftime(ap, sizeof ap, "%p", tm);
	if (!*ap)
		snprintf(ap, sizeof ap, "%s", tm->tm_hour < 12 ? "AM" : "PM");
	snprintf(out, n, "%d:%02d%s %s", (tm->tm_hour + 11) % 12 + 1, tm->tm_min, sec, ap);
}

void i18n_clock(char *out, size_t n, const struct tm *tm, int h24)
{
	clock_text(out, n, tm, h24, "");
}

void i18n_clock_seconds(char *out, size_t n, const struct tm *tm, int h24)
{
	char sec[16];
	snprintf(sec, sizeof sec, ":%02d", tm->tm_sec);
	clock_text(out, n, tm, h24, sec);
}

static int order(const char *a, const char *b)
{
	return plain_order ? strcasecmp(a, b) : strcoll(a, b);
}

int i18n_collate(const char *a, const char *b)
{
	int c = order(a, b);
	return c ? c : strcmp(a, b);
}

/* one run of letters (no digits) against another, in the user's order */
static int runs(const char *a, size_t na, const char *b, size_t nb)
{
	char sa[256], sb[256], *x = na < sizeof sa ? sa : malloc(na + 1), *y = nb < sizeof sb ? sb : malloc(nb + 1);
	int c;
	if (!x || !y)
		c = strncmp(a, b, na < nb ? na : nb);
	else {
		memcpy(x, a, na);
		x[na] = 0;
		memcpy(y, b, nb);
		y[nb] = 0;
		c = order(x, y);
	}
	if (x != sa)
		free(x);
	if (y != sb)
		free(y);
	return c;
}

/* what a character sorts as, as in Windows: punctuation and spaces first, then numbers, then letters */
static int kind(unsigned char ch)
{
	return isdigit(ch) ? 1 : ch < 0x80 && !isalpha(ch) ? 0 : 2;
}

int i18n_natural(const char *a, const char *b)
{
	const char *a0 = a, *b0 = b;
	while (*a && *b) {
		int ka = kind((unsigned char)*a), kb = kind((unsigned char)*b);
		if (ka != kb)
			return ka - kb;
		if (ka == 0) {   /* ("_old" first, like Windows; glibc's order would skip the punctuation) */
			if (*a != *b)
				return (unsigned char)*a - (unsigned char)*b;
			a++, b++;
			continue;
		}
		if (ka == 1) {
			const char *sa = a, *sb = b;
			while (*sa == '0')
				sa++;
			while (*sb == '0')
				sb++;
			const char *ea = sa, *eb = sb;
			while (isdigit((unsigned char)*ea))
				ea++;
			while (isdigit((unsigned char)*eb))
				eb++;
			if (ea - sa != eb - sb)
				return ea - sa < eb - sb ? -1 : 1;
			int c = strncmp(sa, sb, (size_t)(ea - sa));
			if (c)
				return c;
			a = ea, b = eb;
			continue;
		}
		const char *ea = a, *eb = b;
		while (*ea && kind((unsigned char)*ea) == 2)
			ea++;
		while (*eb && kind((unsigned char)*eb) == 2)
			eb++;
		int c = runs(a, (size_t)(ea - a), b, (size_t)(eb - b));
		if (c)
			return c;
		a = ea, b = eb;
	}
	if (*a != *b)
		return *a ? 1 : -1;
	return strcmp(a0, b0);
}

void i18n_session_locale(void)
{
	static const char *const vars[] = {"LANG", "LANGUAGE", "LC_CTYPE", "LC_NUMERIC", "LC_TIME", "LC_COLLATE",
	                                   "LC_MONETARY", "LC_MESSAGES", "LC_PAPER", "LC_NAME", "LC_ADDRESS",
	                                   "LC_TELEPHONE", "LC_MEASUREMENT", "LC_IDENTIFICATION", "LC_ALL"};
	char path[1100], line[256];
	config_user_file(path, sizeof path, "locale.conf");
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	int cleared = 0;
	while (fgets(line, sizeof line, f)) {
		if (line[0] == '#')
			continue;
		line[strcspn(line, "\r\n")] = 0;
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = 0;
		char *v = eq + 1;
		size_t l = strlen(v);
		if (l >= 2 && (v[0] == '"' || v[0] == '\'') && v[l - 1] == v[0]) {
			v[l - 1] = 0;
			v++;
		}
		int known = 0;
		for (size_t i = 0; i < sizeof vars / sizeof *vars && !known; i++)
			known = !strcmp(vars[i], line);
		if (!known || !*v)
			continue;
		if (!cleared) {   /* (the file's settings whole: none of the system's left over beside them) */
			for (size_t i = 0; i < sizeof vars / sizeof *vars; i++)
				unsetenv(vars[i]);
			cleared = 1;
		}
		setenv(line, v, 1);
	}
	fclose(f);
}

void i18n_fold(const char *s, char *out, size_t n)
{
	mbstate_t st;
	memset(&st, 0, sizeof st);
	size_t k = 0, left = strlen(s);
	while (*s && k + MB_CUR_MAX + 1 < n) {
		wchar_t wc;
		size_t r = mbrtowc(&wc, s, left, &st);
		if (r == (size_t)-1 || r == (size_t)-2 || r == 0) {   /* (not a character: the byte as it is) */
			out[k++] = *s++;
			left--;
			memset(&st, 0, sizeof st);
			continue;
		}
		mbstate_t ost;
		memset(&ost, 0, sizeof ost);
		size_t w = wcrtomb(out + k, (wchar_t)towlower((wint_t)wc), &ost);
		if (w == (size_t)-1) {
			memcpy(out + k, s, r);
			w = r;
		}
		k += w;
		s += r;
		left -= r;
	}
	out[k] = 0;
}


const char *i18n_in(const char *key, const char *s)
{
	const char *t = gettext(key);
	return t == key ? s : t;
}

const char *i18n_language(void)
{
	static char first[32];
	const char *l = setlocale(LC_MESSAGES, NULL), *e = getenv("LANGUAGE");
	/* (gettext's first choice, LANGUAGE's first, when it's set: except in the C locale, where gettext ignores it) */
	if (e && *e && l && strcmp(l, "C") && strncmp(l, "C.", 2) && strcmp(l, "POSIX")) {
		snprintf(first, sizeof first, "%.*s", (int)strcspn(e, ":"), e);
		return first;
	}
	return l ? l : "C";
}

void i18n_language_names(char out[3][32])
{
	setf(out[0], 32, "%s", i18n_language());
	out[0][strcspn(out[0], ".@")] = 0;
	setf(out[1], 32, "%s", out[0]);
	out[1][strcspn(out[1], "_")] = 0;
	setf(out[2], 32, "en");
}

int i18n_language_is(const char *code)
{
	const char *l = i18n_language();
	size_t n = strlen(code);
	return !strncmp(l, code, n) && (!l[n] || l[n] == '_' || l[n] == '.' || l[n] == '@');
}

const char *i18n_list_sep(void)
{
	if (i18n_language_is("ar") || i18n_language_is("fa") || i18n_language_is("ur"))
		return "\u060c ";
	if (i18n_language_is("ja") || i18n_language_is("zh"))
		return "\u3001";
	return ", ";
}

void i18n_when(time_t t, char *out, size_t n)
{
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(out, n, "%x %H:%M", &tm);
}
