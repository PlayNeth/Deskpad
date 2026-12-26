/* How a value's shown (Excel's number formats, which .xlsx keeps as they are), and what's typed made a value: both as
 * the user's country writes them. */
#include "../../common/i18n.h"
#include "book.h"

#include <ctype.h>
#include <langinfo.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---------- the user's ways ---------- */

static const char *other;   /* (another decimal separator, for a file that has it) */
void loc_use(const char *dec) { other = dec; }

char loc_dec(void)
{
	static char c;
	if (other)
		return *other;
	if (!c)
		c = *i18n_radix() == ',' ? ',' : '.';
	return c;
}

static const char *thousands(void)
{
	static const char *t;
	if (other)
		return *other == ',' ? "." : ",";
	if (!t && !*(t = i18n_thousands()))
		t = loc_dec() == ',' ? "." : ",";
	return t;
}

int loc_pt(void)   /* (1: Brazil's, 2: Portugal's: the functions' names) */
{
	static int k = -1;
	if (k < 0)
		k = !strncmp(i18n_language(), "pt", 2) ? strstr(i18n_language(), "PT") ? 2 : 1 : 0;
	return k;
}

char loc_sep(void) { return loc_dec() == ',' ? ';' : ','; }

static const char *order(void)   /* ("dmy", "mdy" or "ymd") */
{
	static char o[4];
	if (!*o) {
		int n = 0;
		for (const char *p = nl_langinfo(D_FMT); *p && n < 3; p++)
			if (*p == '%') {
				p += p[1] == '-' || p[1] == 'E' || p[1] == 'O' ? 2 : 1;
				if (*p == 'D' && !n) {
					strcpy(o, "mdy");
					return o;
				}
				if (*p == 'F' && !n) {
					strcpy(o, "ymd");
					return o;
				}
				char c = *p == 'd' || *p == 'e' ? 'd' : *p == 'm' || *p == 'b' || *p == 'B' ? 'm' : *p == 'y' || *p == 'Y' ? 'y' : 0;
				if (c)
					o[n++] = c;
				if (!*p)
					break;
			}
		if (n != 3)
			strcpy(o, "mdy");
	}
	return o;
}

const char *loc_date(void)
{
	static char f[16];
	if (!*f) {
		char s = 0;
		for (const char *p = nl_langinfo(D_FMT); *p && !s; p++)
			if (*p == '/' || *p == '.' || *p == '-')
				s = *p;
		const char *o = order();
		s = s ? s : '/';
		if (*o == 'y')
			snprintf(f, sizeof f, "yyyy%cmm%cdd", s, s);
		else
			snprintf(f, sizeof f, *o == 'd' ? "dd%cmm%cyyyy" : "mm%cdd%cyyyy", s, s);
	}
	return f;
}

const char *loc_money(void)
{
	static char f[64];
	if (!*f) {
		const struct lconv *l = localeconv();
		const char *s = *l->currency_symbol ? l->currency_symbol : "$";
		if (!*l->currency_symbol || l->p_cs_precedes)
			snprintf(f, sizeof f, "[$%.12s]%s#,##0.00", s, *l->currency_symbol && l->p_sep_by_space ? " " : "");
		else
			snprintf(f, sizeof f, "#,##0.00%s[$%.12s]", l->p_sep_by_space ? " " : "", s);
	}
	return f;
}

/* ---------- days ---------- */

/* (from 30 December 1899, as spreadsheets count; before March 1900 a day off Excel's, whose 1900 had a 29 February) */
double date_make(int y, int m, int d)
{
	y += (m - 1) / 12, m = (m - 1) % 12 + 1;
	if (m < 1)
		m += 12, y--;
	int64_t a = m <= 2 ? y - 1 : y, era = (a >= 0 ? a : a - 399) / 400, yoe = a - era * 400;
	int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return (double)(era * 146097 + doe - 719468 + 25569);
}

void date_parts(double v, int *y, int *m, int *d, int *hh, int *mm, int *ss)
{
	double day = floor(v), sec = floor((v - day) * 86400 + 0.5);
	if (sec >= 86400)
		sec = 0, day++;
	int s = (int)sec;
	*hh = s / 3600, *mm = s / 60 % 60, *ss = s % 60;
	if (day < -693593 || day > 2958465)
		day = 0;
	int64_t z = (int64_t)day - 25569 + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
	*d = (int)(doy - (153 * mp + 2) / 5 + 1), *m = (int)(mp < 10 ? mp + 3 : mp - 9), *y = (int)(yoe + era * 400 + (*m <= 2));
}

/* ---------- numbers, as they come ---------- */

/* the shortest that says it, to so many figures; very large and very small ones with their power of ten */
int fmt_general(double d, char *out, size_t n, char dec, int digits)
{
	char b[48];
	double a = fabs(d);
	if (a && (a >= pow(10, digits > 11 ? 20 : digits) || a < 1e-4)) {
		int k = digits > 11 ? 14 : digits > 6 ? digits - 6 : 1;
		snprintf(b, sizeof b, "%.*E", k, d);
		char *e = strchr(b, 'E'), *z = e;   /* (1.50000E+20: no zeros after it) */
		while (z > b && z[-1] == '0')
			z--;
		if (z > b && z[-1] == '.')
			z--;
		memmove(z, e, strlen(e) + 1);
	} else {
		int whole = a < 1 ? 1 : (int)floor(log10(a) + 1e-12) + 1;
		int k = digits - whole;
		snprintf(b, sizeof b, "%.*f", k < 0 ? 0 : k > (digits > 11 ? 20 : digits - 2) ? digits > 11 ? 20 : digits - 2 : k, d);
		if (digits > 11)   /* (all the figures it has, no more: 0.1, not 0.1000000000000000055) */
			snprintf(b, sizeof b, "%.15g", d);
		if (strchr(b, 'e'))
			snprintf(b, sizeof b, "%.0f", d);
		if (strchr(b, '.')) {
			char *z = b + strlen(b);
			while (z[-1] == '0')
				*--z = 0;
			if (z[-1] == '.')
				*--z = 0;
		}
		if (!strcmp(b, "-0"))
			strcpy(b, "0");
	}
	for (char *p = b; *p; p++)
		if (*p == '.')
			*p = dec;
	return snprintf(out, n, "%s", b);
}

/* ---------- formats ---------- */

typedef struct { char *p; size_t n, at; } Out;
static void add(Out *o, const char *s, size_t n)
{
	for (; n && o->at + 1 < o->n; n--)
		o->p[o->at++] = *s++;
	o->p[o->at] = 0;
}
static void adds(Out *o, const char *s) { add(o, s, strlen(s)); }

static const char *section_end(const char *p)
{
	for (; *p && *p != ';'; p++)
		if (*p == '"') {
			for (p++; *p && *p != '"'; p++)
				;
			if (!*p)
				break;
		} else if (*p == '\\' || *p == '_' || *p == '*') {
			if (!*++p)
				break;
		} else if (*p == '[')
			while (p[1] && *p != ']')
				p++;
	return p;
}

/* a literal piece at p: "text", \x, _x (a space as wide), [$R$-416]; how far it goes (0: it isn't one) */
static int literal(const char *p, const char *end, Out *o)
{
	if (*p == '"') {
		const char *q = p + 1;
		while (q < end && *q != '"')
			q++;
		if (o)
			add(o, p + 1, (size_t)(q - p - 1));
		return (int)(q - p) + (q < end);
	}
	if ((*p == '\\' || *p == '_' || *p == '*') && p + 1 < end) {
		int l = 1;
		while (p + 1 + l < end && ((unsigned char)p[1 + l] & 0xc0) == 0x80)
			l++;
		if (o && *p == '\\')
			add(o, p + 1, (size_t)l);
		else if (o && *p == '_')
			adds(o, " ");
		return 1 + l;
	}
	if (*p == '[') {
		const char *q = p;
		while (q < end && *q != ']')
			q++;
		if (p[1] == '$' && o) {
			const char *z = p + 2;
			while (z < q && *z != '-')
				z++;
			add(o, p + 2, (size_t)(z - p - 2));
		}
		return (int)(q - p) + (q < end);
	}
	return 0;
}

static int is_elapsed(const char *p) { return *p == '[' && strchr("hmsHMS", p[1]) && p[1] && (p[2] == ']' || p[2] == p[1]); }

int fmt_is_date(const char *f)
{
	int kind = 0;
	const char *end = section_end(f);
	for (const char *p = f; p < end;) {
		int l = is_elapsed(p) ? 0 : literal(p, end, NULL);
		if (l) {
			p += l;
			continue;
		}
		if (!strncasecmp(p, "General", 7))
			return 0;
		char c = (char)tolower((unsigned char)*p);
		if (c == 'y' || c == 'd')
			kind |= 1;
		else if (c == 'h' || c == 's')
			kind |= 2;
		else if (c == 'm' && !kind)
			kind |= 4;   /* (months, unless hours or seconds are about) */
		else if (c == 'e' && kind == 0 && p[1] != '+' && p[1] != '-')
			kind |= 1;
		else if (c == '0' || c == '#' || c == '?')
			if (!kind)
				return 0;
		p++;
	}
	return kind & 3 ? kind & 3 : kind & 4 ? 1 : 0;
}

static void date_out(double v, const char *f, const char *end, Out *o)
{
	int y, m, d, hh, mm, ss, ampm = 0, was_h = 0, gone = 0;
	for (const char *p = f; p < end; p++) {
		int l = is_elapsed(p) ? 0 : literal(p, end, NULL);
		if (l) {
			p += l - 1;
			continue;
		}
		gone |= is_elapsed(p);
		if (!strncasecmp(p, "AM/PM", 5) || !strncasecmp(p, "A/P", 3))
			ampm = 1;
	}
	int frac = 0;
	for (const char *p = f; p + 1 < end; p++)
		if ((*p == '.' || *p == ',') && p[1] == '0')
			for (p++; p < end && *p == '0'; p++)
				frac++;
	double part = 0;
	if (frac) {   /* (tenths of seconds: the rest not rounded up into them) */
		double s = v * 86400, k = pow(10, frac > 3 ? 3 : frac);
		s = floor(s * k + 0.5) / k;
		part = s - floor(s + 1e-9), v = floor(s + 1e-9) / 86400;
	} else if (gone)   /* (the hours gone by: from the same second as the minutes are) */
		v = floor(v * 86400 + 0.5) / 86400;
	date_parts(v, &y, &m, &d, &hh, &mm, &ss);
	static const nl_item day[] = {DAY_1, DAY_2, DAY_3, DAY_4, DAY_5, DAY_6, DAY_7}, abd[] = {ABDAY_1, ABDAY_2, ABDAY_3, ABDAY_4, ABDAY_5, ABDAY_6, ABDAY_7},
	                     mon[] = {MON_1, MON_2, MON_3, MON_4, MON_5, MON_6, MON_7, MON_8, MON_9, MON_10, MON_11, MON_12},
	                     abm[] = {ABMON_1, ABMON_2, ABMON_3, ABMON_4, ABMON_5, ABMON_6, ABMON_7, ABMON_8, ABMON_9, ABMON_10, ABMON_11, ABMON_12};
	int wd = (int)(((int64_t)floor(v) + 6) % 7);
	wd = wd < 0 ? wd + 7 : wd;
	for (const char *p = f; p < end;) {
		char b[32];
		if (is_elapsed(p)) {
			char c = (char)tolower((unsigned char)p[1]);
			int n = 0;
			while (p < end && *p != ']')
				p++, n++;
			p += p < end;
			double t = floor(v * (c == 'h' ? 24 : c == 'm' ? 1440 : 86400) + 1e-6);
			snprintf(b, sizeof b, "%0*.0f", n - 1, t);
			adds(o, b), was_h = c == 'h';
			continue;
		}
		int l = literal(p, end, o);
		if (l) {
			p += l;
			continue;
		}
		if (!strncasecmp(p, "AM/PM", 5)) {
			adds(o, hh < 12 ? "AM" : "PM"), p += 5;
			continue;
		}
		if (!strncasecmp(p, "A/P", 3)) {
			adds(o, hh < 12 ? "A" : "P"), p += 3;
			continue;
		}
		char c = (char)tolower((unsigned char)*p);
		int n = 1;
		while (p + n < end && tolower((unsigned char)p[n]) == c)
			n++;
		if (c == 'm') {   /* (minutes after hours or before seconds, else months) */
			const char *q = p + n;
			while (q < end && !isalpha((unsigned char)*q))
				q++;
			int minute = n < 3 && (was_h || (q < end && tolower((unsigned char)*q) == 's'));
			if (minute)
				snprintf(b, sizeof b, n > 1 ? "%02d" : "%d", mm);
			else if (n < 3)
				snprintf(b, sizeof b, n > 1 ? "%02d" : "%d", m);
			else if (n == 5) {
				const char *s = nl_langinfo(mon[m - 1]);
				int k = 1;
				while (((unsigned char)s[k] & 0xc0) == 0x80)
					k++;
				snprintf(b, sizeof b, "%.*s", k, s);
			} else
				snprintf(b, sizeof b, "%s", nl_langinfo(n == 3 ? abm[m - 1] : mon[m - 1]));
			was_h = 0;
		} else if (c == 'y' || c == 'e')
			snprintf(b, sizeof b, n < 3 && c == 'y' ? "%02d" : "%04d", n < 3 && c == 'y' ? y % 100 : y), was_h = 0;
		else if (c == 'd') {
			if (n < 3)
				snprintf(b, sizeof b, n > 1 ? "%02d" : "%d", d);
			else
				snprintf(b, sizeof b, "%s", nl_langinfo(n == 3 ? abd[wd] : day[wd]));
			was_h = 0;
		} else if (c == 'h') {
			int h = ampm ? (hh % 12 ? hh % 12 : 12) : hh;
			snprintf(b, sizeof b, n > 1 ? "%02d" : "%d", h), was_h = 1;
		} else if (c == 's')
			snprintf(b, sizeof b, n > 1 ? "%02d" : "%d", ss), was_h = 0;
		else if ((c == '.' || c == ',') && p + 1 < end && p[1] == '0') {
			char t[16];
			n = 1;
			while (p + n < end && p[n] == '0')
				n++;
			snprintf(t, sizeof t, "%.*f", n - 1 > 3 ? 3 : n - 1, part);
			snprintf(b, sizeof b, "%c%s", loc_dec(), t + 2);
		} else
			snprintf(b, sizeof b, "%.*s", n > 30 ? 30 : n, p);
		adds(o, b);
		p += n;
	}
}

static void number_out(double v, const char *f, const char *end, Out *o)
{
	/* what its placeholders ask for */
	int whole = 0, min_whole = 0, dec = 0, min_dec = 0, group = 0, pct = 0, scale = 0, ex = 0, exd = 0, point = 0, slash = 0, seen = 0;
	const char *q = NULL;
	for (const char *p = f; p < end;) {
		int l = literal(p, end, NULL);
		if (l) {
			p += l;
			continue;
		}
		if (*p == '0' || *p == '#' || *p == '?') {
			seen = 1, q = p;
			if (ex)
				exd++;
			else if (point)
				dec++, min_dec = *p == '0' ? dec : min_dec;
			else
				whole++, min_whole += *p == '0' || min_whole;
		} else if (*p == '.')
			point = 1;
		else if (*p == ',' && seen && !point) {
			const char *n = p + 1;
			while (n < end && *n == ',')
				n++;
			if (n < end && (*n == '0' || *n == '#' || *n == '?'))
				group = 1;
		} else if (*p == '%')
			pct++;
		else if ((*p == 'E' || *p == 'e') && p + 1 < end && (p[1] == '+' || p[1] == '-'))
			ex = 1;
		else if (*p == '/' && seen)
			slash = 1;
		p++;
	}
	for (const char *p = q ? q + 1 : end; p < end && *p == ','; p++)   /* (thousands left off: "0,") */
		scale++;
	v *= pow(100, pct), v /= pow(1000, scale);
	if (slash) {   /* a fraction, to as many figures as asked for */
		int d = 0;
		for (const char *p = strchr(f, '/') + 1; p < end && (*p == '?' || *p == '#' || *p == '0' || isdigit((unsigned char)*p)); p++)
			d++;
		int fixed = atoi(strchr(f, '/') + 1), top = d > 2 ? 999 : d > 1 ? 99 : 9, bn = 0, bd = 1;
		double w = floor(v), r = v - w, best = r;
		for (int k = fixed ? fixed : 1; k <= (fixed ? fixed : top); k++) {
			double n = round(r * k), e = fabs(r - n / k);
			if (e < best - 1e-12 || fixed)
				best = e, bn = (int)n, bd = k;
		}
		if (bn == bd)
			w++, bn = 0;
		char b[64];
		if (whole <= d && !strchr(f, ' '))
			snprintf(b, sizeof b, "%.0f/%d", w * bd + bn, bd);
		else if (!bn)
			snprintf(b, sizeof b, "%.0f", w);
		else if (w)
			snprintf(b, sizeof b, "%.0f %d/%d", w, bn, bd);
		else
			snprintf(b, sizeof b, "%d/%d", bn, bd);
		adds(o, b);
		return;
	}
	char num[400];
	int e10 = 0;
	if (ex) {
		if (v) {
			e10 = (int)floor(log10(v) + 1e-12);
			if (whole > 1)
				e10 -= ((e10 % whole) + whole) % whole;
			v /= pow(10, e10);
			if (round(v * pow(10, dec)) / pow(10, dec) >= pow(10, whole > 0 ? whole : 1))
				v /= 10, e10++;
		}
	}
	/* (2.675 is a hair under in binary: it's rounded as it's read) */
	double p10 = pow(10, dec), t = v * p10;
	if (t < 1e15 && fabs(t - floor(t) - 0.5) < 1e-9 + t * 4e-16)
		v = (floor(t) + 1) / p10;
	snprintf(num, sizeof num, "%.*f", dec > 30 ? 30 : dec, v);
	char *dot = strchr(num, '.');
	int nw = dot ? (int)(dot - num) : (int)strlen(num), nd = dot ? (int)strlen(dot + 1) : 0;
	if (dot)
		while (nd > min_dec && dot[nd] == '0')
			nd--;
	if (nw == 1 && *num == '0' && !min_whole)
		nw = 0;
	/* and the picture filled in: figures more than its places go before the first */
	int place = 0, total = nw > min_whole ? nw : min_whole, dp = 0, e_done = 0;
	const char *th = thousands();
	point = 0;
	for (const char *p = f; p < end;) {
		int l = literal(p, end, o);
		if (l) {
			p += l;
			continue;
		}
		if ((*p == '0' || *p == '#' || *p == '?') && !e_done) {
			if (!point) {
				int left = whole - place++, upto = left;   /* (this place's figure, and at the first all those before it) */
				for (int k = place == 1 && total > whole ? total : upto; k >= upto; k--) {
					if (k <= nw)
						add(o, num + nw - k, 1);
					else if (k <= min_whole)
						adds(o, "0");
					else {
						if (*p == '?')
							adds(o, " ");
						continue;
					}
					if (group && k > 1 && (k - 1) % 3 == 0)
						adds(o, th);
				}
			} else if (dp < nd)
				add(o, dot + 1 + dp++, 1);
			else if (*p == '?')
				adds(o, " ");
		} else if (*p == '.') {
			char c = loc_dec();
			if (!whole && min_whole == 0 && nw)
				add(o, num, (size_t)nw);
			if (nd || dec == 0 || min_dec)
				add(o, &c, 1);
			point = 1;
		} else if (*p == ',')
			;
		else if ((*p == 'E' || *p == 'e') && ex && !e_done) {
			char b[24];
			snprintf(b, sizeof b, "E%s%0*d", e10 < 0 ? "-" : p[1] == '+' ? "+" : "", exd > 9 ? 9 : exd, abs(e10));
			adds(o, b);
			e_done = 1, p += 2;
			while (p < end && (*p == '0' || *p == '#'))
				p++;
			continue;
		} else
			add(o, p, 1);
		p++;
	}
}

static uint32_t color_of(const char *p)
{
	static const struct { const char *n; uint32_t c; } k[] = {{"[Red]", 0xff0000}, {"[Blue]", 0x0000ff}, {"[Green]", 0x00ff00}, {"[Black]", 0}, {"[White]", 0xffffff},
		{"[Yellow]", 0xffff00}, {"[Magenta]", 0xff00ff}, {"[Cyan]", 0x00ffff}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (!strncasecmp(p, k[i].n, strlen(k[i].n)))
			return 0xff000000u | k[i].c;
	return 0;
}

/* ---------- values, in words ---------- */

Val val_num(double d) { return __builtin_isfinite(d) ? (Val){T_NUM, 0, d == 0 ? 0 : d} : val_err(E_NUM); }
Val val_err(uint32_t e) { return (Val){T_ERR, e, 0}; }
Val val_bool(int v) { return (Val){T_BOOL, v != 0, 0}; }

const char *error_text(uint32_t e, int local)
{
	static const char *const en[E_COUNT] = {"", "#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A", "#CIRC!"},
	                  *const pt[E_COUNT] = {"", "#NULO!", "#DIV/0!", "#VALOR!", "#REF!", "#NOME?", "#NÚM!", "#N/D", "#CIRC!"};
	return e >= E_COUNT ? "#VALUE!" : local && loc_pt() ? pt[e] : en[e];
}

const char *bool_text(int v, int local)
{
	return local && loc_pt() ? (v ? "VERDADEIRO" : "FALSO") : v ? "TRUE" : "FALSE";
}

int fmt_value(const Book *b, Val v, const char *fmt, char *out, size_t n, uint32_t *color)
{
	if (color)
		*color = 0;
	*out = 0;
	if (v.t == T_EMPTY)
		return 0;
	if (v.t == T_ERR)
		return snprintf(out, n, "%s", error_text(v.s, 1));
	if (v.t == T_BOOL)
		return snprintf(out, n, "%s", bool_text((int)v.s, 1));
	const char *s[4], *e[4];
	int k = 0;
	for (const char *p = fmt; k < 4; p++) {
		s[k] = p, p = e[k] = section_end(p), k++;
		if (!*p)
			break;
	}
	Out o = {out, n, 0};
	int i = 0;
	double d = v.d;
	if (v.t == T_STR) {
		const char *t = b->str[v.s];
		for (i = k == 4 ? 3 : 0; i < k; i++)   /* (the fourth; or the one with an @ in it) */
			if (k == 4 || memchr(s[i], '@', (size_t)(e[i] - s[i])))
				break;
		if (i == k) {
			size_t l = b->slen[v.s];
			if (l >= n) {
				l = n - 1;
				while (l && ((unsigned char)t[l] & 0xc0) == 0x80)
					l--;
			}
			add(&o, t, l);
			return (int)o.at;
		}
		if (color)
			*color = color_of(s[i]);
		for (const char *p = s[i]; p < e[i];) {
			int l = literal(p, e[i], &o);
			if (!l && *p == '@')
				add(&o, t, b->slen[v.s]), l = 1;
			else if (!l)
				add(&o, p, 1), l = 1;
			p += l;
		}
		return (int)o.at;
	}
	if (!*fmt)
		return fmt_general(d, out, n, loc_dec(), 11);
	int cond = 0;
	for (i = 0; i < k; i++) {   /* ([>100]: the first that's so) */
		const char *p = s[i];
		while (p < e[i] && *p == '[' && !is_elapsed(p)) {
			if (strchr("<>=", p[1]) && p[1]) {
				int op = p[1], eq = p[2] == '=', ne = p[1] == '<' && p[2] == '>';
				double w = strtod(p + 2 + (eq || ne), NULL);
				cond = 1;
				if (ne ? d != w : op == '<' ? (eq ? d <= w : d < w) : op == '>' ? (eq ? d >= w : d > w) : d == w)
					cond = 2;
			}
			while (p < e[i] && *p != ']')
				p++;
			p += p < e[i];
		}
		if (cond == 2 || (cond && i == k - 1))
			break;
	}
	int neg = d < 0, date = fmt_is_date(fmt);
	if (!cond) {
		i = d > 0 || k == 1 ? 0 : d < 0 ? 1 : k > 2 ? 2 : 0;
		if (i == 1)
			neg = 0;   /* (its section says how it's shown) */
	} else
		i = i >= k ? k - 1 : i;
	if (color)
		*color = color_of(s[i]);
	const char *g = s[i];
	int general = 0, places = 0;
	for (const char *p = s[i]; p < e[i];) {
		int l = is_elapsed(p) ? 1 : literal(p, e[i], NULL);
		if (!l && !strncasecmp(p, "General", 7)) {
			general = 1, g = p;
			break;
		}
		places += !l && strchr("0#?@yYmMdDhHsS", *p) != NULL;
		p += l ? l : 1;
	}
	if (general || (places && !memcmp(s[i], "@", 1))) {
		for (const char *p = s[i]; general && p < g;) {
			int l = literal(p, g, &o);
			if (!l)
				add(&o, p, 1), l = 1;
			p += l;
		}
		char t[64];
		fmt_general(i == 1 && !cond ? -d : d, t, sizeof t, loc_dec(), 11);
		adds(&o, t);
		for (const char *p = g + 7; general && p < e[i];) {
			int l = literal(p, e[i], &o);
			if (!l)
				add(&o, p, 1), l = 1;
			p += l;
		}
		return (int)o.at;
	}
	if (date && places) {
		if (d < 0 || d >= 2958466) {
			adds(&o, "#######");
			return (int)o.at;
		}
		date_out(fmt_is_date(s[i]) & 1 ? d + b->date1904 : d, s[i], e[i], &o);   /* (hours gone by aren't counted from any day) */
		return (int)o.at;
	}
	d = fabs(d);
	size_t from = o.at;
	if (neg)
		adds(&o, "-");
	number_out(d, s[i], e[i], &o);
	if (neg) {   /* (-0.001 as 0.00 has no sign) */
		int any = 0;
		for (size_t j = from; j < o.at; j++)
			any |= out[j] >= '1' && out[j] <= '9';
		if (!any)
			memmove(out + from, out + from + 1, o.at - from), o.at--;
	}
	return (int)o.at;
}

int fmt_number(double v, const char *fmt, double days, char *out, size_t n)
{
	static Book b;   /* (all that's asked of it is where its dates begin) */
	b.date1904 = days;
	return fmt ? fmt_value(&b, val_num(v), fmt, out, n, NULL) : fmt_general(v, out, n, loc_dec(), 10);
}

/* ---------- what's typed ---------- */

static int number(const char *s, double *v, int *decs, int *grouped, const char **end)
{
	char b[64];
	int n = 0, digits = 0, dot = 0, since = -1;
	const char *p = s, *th = thousands();
	size_t tl = strlen(th);
	char dec = loc_dec();
	*decs = 0, *grouped = 0;
	if (*p == '-' || *p == '+')
		b[n++] = *p++;
	for (; n < 60; ) {
		if (isdigit((unsigned char)*p)) {
			b[n++] = *p++, digits++;
			if (dot)
				++*decs;
			else if (since >= 0)
				since++;
		} else if (*p == dec && !dot) {
			if (since >= 0 && since != 3)
				return 0;
			b[n++] = '.', dot = 1, p++;
		} else if (!dot && digits && tl && !strncmp(p, th, tl) && isdigit((unsigned char)p[tl]) && (since < 0 ? digits <= 3 : since == 3))
			since = 0, *grouped = 1, p += tl;   /* (1,234: groups of three only) */
		else
			break;
	}
	if (!digits || (since >= 0 && since != 3))
		return 0;
	if ((*p == 'e' || *p == 'E') && (isdigit((unsigned char)p[1]) || ((p[1] == '+' || p[1] == '-') && isdigit((unsigned char)p[2])))) {
		b[n++] = 'e', p++, *decs = -1;
		do
			b[n++] = *p++;
		while (n < 62 && isdigit((unsigned char)*p));
	}
	b[n] = 0;
	*v = strtod(b, NULL), *end = p;
	return isfinite(*v);
}

static int clock_time(const char *p, double *t, int *secs, const char **end)
{
	int h = 0, m = 0, n = 0;
	double s = 0;
	*secs = 0;
	if (sscanf(p, "%3d:%2d%n", &h, &m, &n) < 2 || h < 0 || m < 0 || m > 59)
		return 0;
	p += n;
	if (*p == ':' && isdigit((unsigned char)p[1])) {
		s = strtod(p + 1, (char **)&p), *secs = 1;
		if (s >= 60)
			return 0;
	}
	while (*p == ' ')
		p++;
	if ((!strncasecmp(p, "am", 2) || !strncasecmp(p, "pm", 2)) && h >= 1 && h <= 12)
		h = h % 12 + (tolower((unsigned char)*p) == 'p' ? 12 : 0), p += 2;
	*t = (h * 3600.0 + m * 60 + s) / 86400, *end = p;
	return 1;
}

static int month_days(int y, int m) { return m == 2 ? 28 + ((y % 4 == 0 && y % 100) || y % 400 == 0) : m == 4 || m == 6 || m == 9 || m == 11 ? 30 : 31; }

static int day_typed(const char *s, double *v, int *parts, const char **end)
{
	int a[3], n = 0, l = 0, len[3];
	char sep = 0;
	const char *p = s, *o = order();
	while (n < 3 && isdigit((unsigned char)*p)) {
		l = 0, a[n] = 0;
		for (; isdigit((unsigned char)*p) && l < 5; p++, l++)
			a[n] = a[n] * 10 + *p - '0';
		len[n++] = l;
		if (n < 3 && (*p == '/' || *p == '-' || *p == '.') && (!sep || *p == sep) && isdigit((unsigned char)p[1]))
			sep = *p++;
		else
			break;
	}
	if (n < 2 || (sep == '.' && (n < 3 || *o == 'm')) || (sep == '-' && n < 3))   /* (1.5 is a number; 2-3 a text) */
		return 0;
	int y, m, d;
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	if (n == 3 && len[0] == 4)
		y = a[0], m = a[1], d = a[2];
	else if (n == 3)
		y = *o == 'y' ? a[0] : a[2], m = *o == 'm' ? a[0] : a[1], d = *o == 'd' ? a[0] : *o == 'm' ? a[1] : a[2];
	else if (len[1] == 4)   /* (12/2026) */
		y = a[1], m = a[0], d = 1;
	else
		y = tmv.tm_year + 1900, m = *o == 'd' ? a[1] : a[0], d = *o == 'd' ? a[0] : a[1];
	if (y < 100 && n == 3)
		y += y < 50 ? 2000 : 1900;
	if (m < 1 || m > 12 || y < 1900 || y > 9999 || d < 1 || d > month_days(y, m))
		return 0;
	*v = date_make(y, m, d), *parts = n == 2 && len[1] == 4 ? 1 : n, *end = p;
	return 1;
}

int parse_typed(Book *b, const char *s, Val *v, char *fmt, size_t n)
{
	*fmt = 0;
	while (*s == ' ')
		s++;
	size_t l = strlen(s);
	while (l && s[l - 1] == ' ')
		l--;
	if (!l || l > 60)
		return 0;
	char t[64];
	memcpy(t, s, l), t[l] = 0;
	if (!isdigit((unsigned char)*t)) {   /* (a word: most of them end here) */
		for (int k = 0; k < 2; k++)
			if (!strcasecmp(t, bool_text(k, 1)) || !strcasecmp(t, bool_text(k, 0))) {
				*v = val_bool(k);
				return 1;
			}
		if (*t == '#')
			for (uint32_t e = 1; e < E_COUNT; e++)
				if (!strcasecmp(t, error_text(e, 1)) || !strcasecmp(t, error_text(e, 0))) {
					*v = val_err(e);
					return 1;
				}
	}
	const char *p = t, *end;
	double d, h;
	int decs, grouped, parts, secs, neg = 0, money = 0;
	if (day_typed(p, &d, &parts, &end)) {
		while (*end == ' ' || (*end == 'T' && isdigit((unsigned char)end[1])))
			end++;
		if (!*end || (clock_time(end, &h, &secs, &end) && !*end)) {
			int timed = strchr(t, ':') != NULL;
			*v = val_num(d + (timed ? h : 0) - b->date1904);
			snprintf(fmt, n, "%s%s", parts == 1 ? "mm/yyyy" : loc_date(), timed ? secs ? " hh:mm:ss" : " hh:mm" : "");
			return 1;
		}
	}
	if (clock_time(p, &h, &secs, &end) && !*end) {
		*v = val_num(h);
		snprintf(fmt, n, h >= 1 ? "[h]:mm:ss" : secs ? "hh:mm:ss" : "hh:mm");
		return 1;
	}
	const struct lconv *lc = localeconv();
	const char *cur = *lc->currency_symbol ? lc->currency_symbol : "$";
	if (*p == '(' && t[l - 1] == ')')   /* ((5): minus five, as accounts have it) */
		neg = 1, p++, t[--l] = 0;
	if (*p == '-' && !strncmp(p + 1, cur, strlen(cur)))
		neg = 1, p++;
	if (!strncmp(p, cur, strlen(cur))) {
		money = 1, p += strlen(cur);
		while (*p == ' ')
			p++;
	}
	if (!number(p, &d, &decs, &grouped, &end))
		return 0;
	int whole = !decs && !grouped && !neg && !money;
	while (*end == ' ')
		end++;
	if (*end == '%' && !end[1]) {
		*v = val_num((neg ? -d : d) / 100);
		snprintf(fmt, n, decs > 0 ? "0.00%%" : "0%%");
		return 1;
	}
	if (!money && !strcmp(end, cur))
		money = 1, end += strlen(cur);
	if (whole && isdigit((unsigned char)*end) && strchr(end, '/')) {   /* (1 1/2) */
		int a, c, k = 0;
		if (sscanf(end, "%3d/%3d%n", &a, &c, &k) == 2 && !end[k] && c) {
			*v = val_num(d < 0 ? d - (double)a / c : d + (double)a / c);
			snprintf(fmt, n, "# ?/?");
			return 1;
		}
	}
	if (*end)
		return 0;
	*v = val_num(neg ? -d : d);
	if (money)
		snprintf(fmt, n, "%s", loc_money());
	else if (decs < 0)
		snprintf(fmt, n, "0.00E+00");
	else if (grouped)
		snprintf(fmt, n, decs ? "#,##0.00" : "#,##0");
	return 1;
}
