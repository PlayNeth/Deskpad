/* The calculator's arithmetic, as Windows 2000's Calculator did it: a number typed, or the last result, is shown;
 * an operator waits for the number after it (Scientific: by precedence, with parentheses, as written; Standard: left
 * to right, each operator finishing the one before); = finishes them all, and again repeats the last. Functions act
 * on the number shown at once. In hexadecimal, octal and binary every number is a whole one of the word chosen,
 * negative ones in two's complement. Numbers are long doubles: 18 digits are shown. */
#define _GNU_SOURCE
#include "calc.h"
#include "i18n.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAREN (-1)        /* (a parenthesis opened, among the operators) */
#define DIGITS 18         /* shown, at most */

static const char *E_DIV0 = N_("Cannot divide by zero.");
static const char *E_INVALID = N_("Invalid input for function.");
static const char *E_OVERFLOW = N_("Overflow.");

void calc_init(Calc *c)
{
	memset(c, 0, sizeof *c);
	c->base = 10;
	c->bits = 64;
}

static int int_mode(const Calc *c)
{
	return c->base != 10;
}

static uint64_t mask(const Calc *c)
{
	return c->bits >= 64 ? ~0ULL : (1ULL << c->bits) - 1;
}

/* a number as the word holds it: whole, wrapped round, then signed again */
static long double to_word(const Calc *c, long double v)
{
	if (!isfinite(v))
		return 0;
	v = truncl(v);
	long double m = 18446744073709551616.0L;   /* 2^64 */
	v = fmodl(v, m);
	if (v < 0)
		v += m;
	uint64_t u = (uint64_t)v & mask(c);
	if (c->bits < 64 && (u >> (c->bits - 1)) & 1)
		u |= ~mask(c);
	return (long double)(int64_t)u;
}

static int64_t as_int(long double v)   /* (for And, Or...: whole, and in range) */
{
	if (!isfinite(v))
		return 0;
	v = truncl(v);
	if (v >= 9223372036854775807.0L || v < -9223372036854775807.0L) {
		long double m = 18446744073709551616.0L;
		v = fmodl(v, m);
		if (v < 0)
			v += m;
		return (int64_t)(uint64_t)v;
	}
	return (int64_t)v;
}

static long double entry_value(const Calc *c)
{
	if (int_mode(c)) {
		uint64_t u = strtoull(c->entry, NULL, c->base);
		return to_word(c, (long double)u);
	}
	char t[96];
	snprintf(t, sizeof t, "%s%s%s", c->entry, c->exp_on ? "e" : "", c->exp_on ? c->exp : "");
	return strtold(t, NULL);
}

long double calc_value(const Calc *c)
{
	return c->entering ? entry_value(c) : c->value;
}

/* (a result: an error when it isn't a number) */
static void result(Calc *c, long double v)
{
	c->entering = 0;
	c->after_op = 0;
	if (isnan(v)) {
		c->error = E_INVALID;
		return;
	}
	if (isinf(v)) {
		c->error = E_OVERFLOW;
		return;
	}
	if (int_mode(c))
		v = to_word(c, v);
	c->value = v == 0 ? 0 : v;   /* (no "-0") */
}

void calc_set_value(Calc *c, long double v)
{
	if (c->error)
		return;
	result(c, v);
}

static void clear_all(Calc *c)
{
	c->value = 0;
	c->entering = c->exp_on = c->after_op = 0;
	c->nv = c->nops = c->parens = 0;
	c->last_op = 0;
	c->error = NULL;
}

/* ---------- operators ---------- */

static int prec(const Calc *c, int op)
{
	if (!c->sci)
		return 1;
	switch (op) {
	case K_OR: return 1;
	case K_XOR: return 2;
	case K_AND: return 3;
	case K_LSH: case -K_LSH: return 4;
	case K_ADD: case K_SUB: return 5;
	case K_MUL: case K_DIV: case K_MOD: return 6;
	default: return 7;   /* (x^y, and its root) */
	}
}

/* two whole numbers multiplied, and one to the power n (0 or more), wrapped round as the word does: a long double holds only
   the first 64 bits of them */
static int64_t whole_mul(int64_t a, int64_t b)
{
	return (int64_t)((uint64_t)a * (uint64_t)b);
}

static int64_t whole_pow(int64_t a, int64_t n)
{
	int64_t r = 1;
	for (; n; n >>= 1, a = whole_mul(a, a))
		if (n & 1)
			r = whole_mul(r, a);
	return r;
}

/* (an operator chosen with Inv is kept negated: x^y's root, Lsh's shift right) */
static long double apply(Calc *c, int op, long double a, long double b)
{
	if (int_mode(c) && (op == K_DIV || op == K_MOD)) {
		int64_t x = as_int(a), y = as_int(b);
		if (!y) {
			c->error = E_DIV0;
			return 0;
		}
		if (x == INT64_MIN && y == -1)
			return op == K_DIV ? (long double)x * -1 : 0;
		return op == K_DIV ? (long double)(x / y) : (long double)(x % y);
	}
	switch (op) {
	case K_ADD: return a + b;
	case K_SUB: return a - b;
	case K_MUL: return int_mode(c) ? (long double)whole_mul(as_int(a), as_int(b)) : a * b;
	case K_DIV:
		if (b == 0) {
			c->error = a == 0 ? E_INVALID : E_DIV0;
			return 0;
		}
		return a / b;
	case K_MOD:
		if (b == 0) {
			c->error = E_DIV0;
			return 0;
		}
		return fmodl(a, b);
	case K_POW:
		if (int_mode(c) && b >= 0)
			return (long double)whole_pow(as_int(a), as_int(b));
		if (a < 0 && b != truncl(b))
			return NAN;
		return powl(a, b);
	case -K_POW:   /* (the y-th root of x) */
		if (b == 0)
			return NAN;
		if (a < 0) {   /* (an odd root of a negative number is one) */
			long double r = 1 / b;
			if (b == truncl(b) && fmodl(fabsl(b), 2) == 1)
				return -powl(-a, r);
			return NAN;
		}
		return powl(a, 1 / b);
	case K_AND: return (long double)(as_int(a) & as_int(b));
	case K_OR: return (long double)(as_int(a) | as_int(b));
	case K_XOR: return (long double)(as_int(a) ^ as_int(b));
	case K_LSH: case -K_LSH: {
		int64_t n = as_int(b), x = as_int(a);
		if (n < 0 || n >= 64)
			return 0;
		if (op == K_LSH)
			return (long double)(int64_t)((uint64_t)x << n);
		/* (shifting right keeps the sign, within the word) */
		return (long double)(x >> n);
	}
	}
	return b;
}

/* the operators waiting since the last parenthesis opened, as far as min_prec reaches */
static void reduce(Calc *c, int min_prec)
{
	while (c->nops && c->ops[c->nops - 1] != PAREN && prec(c, c->ops[c->nops - 1]) >= min_prec && c->nv >= 2 &&
	       !c->error) {
		long double b = c->vals[--c->nv], a = c->vals[--c->nv];
		long double r = apply(c, c->ops[--c->nops], a, b);
		if (int_mode(c))
			r = to_word(c, r);
		c->vals[c->nv++] = r;
	}
}

static void binary(Calc *c, int op)
{
	if (c->inv && (op == K_POW || op == K_LSH))
		op = -op;
	c->inv = c->hyp = 0;
	if (c->after_op && c->nops && c->ops[c->nops - 1] != PAREN) {   /* (one operator after another: the last counts) */
		c->nops--;
		reduce(c, prec(c, op));   /* (10 - 3 * then -: the first - is worked out now) */
		if (c->error)
			return;
		c->ops[c->nops++] = op;
		result(c, c->vals[c->nv - 1]);
		c->after_op = 1;
		return;
	}
	if (c->nv >= (int)(sizeof c->vals / sizeof *c->vals) - 1 || c->nops >= (int)(sizeof c->ops / sizeof *c->ops))
		return;
	c->vals[c->nv++] = calc_value(c);
	reduce(c, prec(c, op));
	if (c->error)
		return;
	c->ops[c->nops++] = op;
	result(c, c->vals[c->nv - 1]);
	c->after_op = 1;
}

static void equals(Calc *c)
{
	long double cur = calc_value(c);
	int pending = 0;
	for (int i = 0; i < c->nops; i++)
		pending |= c->ops[i] != PAREN;
	if (pending) {
		int last = 0;
		for (int i = c->nops - 1; i >= 0 && !last; i--)
			if (c->ops[i] != PAREN)
				last = c->ops[i];
		c->vals[c->nv++] = cur;
		while (c->nops && !c->error) {   /* (every parenthesis closed too) */
			if (c->ops[c->nops - 1] == PAREN) {
				c->nops--;
				continue;
			}
			if (c->nv < 2)   /* (never: an operator always has its two numbers) */
				break;
			reduce(c, 0);
		}
		if (c->error)
			return;
		c->last_op = last, c->last_b = cur;
		long double r = c->vals[c->nv - 1];
		c->nv = c->nops = c->parens = 0;
		result(c, r);
		return;
	}
	c->nv = c->nops = c->parens = 0;
	if (c->last_op) {
		long double r = apply(c, c->last_op, cur, c->last_b);
		if (!c->error)
			result(c, r);
		return;
	}
	result(c, cur);
}

static void open_paren(Calc *c)
{
	if (c->parens >= CALC_NEST || c->nops >= (int)(sizeof c->ops / sizeof *c->ops))
		return;
	c->ops[c->nops++] = PAREN;
	c->parens++;
	c->entering = 0;
	c->after_op = 0;
}

static void close_paren(Calc *c)
{
	if (!c->parens)
		return;
	c->vals[c->nv++] = calc_value(c);
	reduce(c, 0);
	if (c->error)
		return;
	if (c->nops && c->ops[c->nops - 1] == PAREN)
		c->nops--;
	c->parens--;
	result(c, c->vals[--c->nv]);
}

/* ---------- functions ---------- */

static long double to_rad(const Calc *c, long double x)
{
	return c->angle == ANGLE_DEG ? x * M_PIl / 180 : c->angle == ANGLE_GRAD ? x * M_PIl / 200 : x;
}

static long double from_rad(const Calc *c, long double x)
{
	return c->angle == ANGLE_DEG ? x * 180 / M_PIl : c->angle == ANGLE_GRAD ? x * 200 / M_PIl : x;
}

/* sine, cosine and tangent: in degrees and grads, at the quarter turns exactly (sin 180 is 0, not 1e-19) */
static long double trig(const Calc *c, int k, long double x)
{
	long double turn = c->angle == ANGLE_DEG ? 360 : c->angle == ANGLE_GRAD ? 400 : 0;
	if (turn) {
		x = fmodl(x, turn);
		if (x < 0)
			x += turn;
		long double q = x / (turn / 4);
		if (q == truncl(q)) {
			int i = (int)q & 3;   /* 0, 90, 180, 270 (a whole turn, from rounding: 0 again) */
			static const int s[4] = {0, 1, 0, -1}, co[4] = {1, 0, -1, 0};
			if (k == K_SIN)
				return s[i];
			if (k == K_COS)
				return co[i];
			return co[i] ? (long double)s[i] / co[i] : NAN;   /* (tan 90: none) */
		}
	}
	long double r = to_rad(c, x);
	return k == K_SIN ? sinl(r) : k == K_COS ? cosl(r) : tanl(r);
}

static long double fact(const Calc *c, long double x)
{
	if (x < 0 && x == truncl(x))
		return NAN;
	if (int_mode(c)) {   /* (from 66 on, all of it's past the word) */
		int64_t r = x < 66;
		for (int i = 2; r && i <= (int)x; i++)
			r = whole_mul(r, i);
		return (long double)r;
	}
	if (x == truncl(x) && x <= 1754) {
		long double r = 1;
		for (int i = 2; i <= (int)x; i++)
			r *= i;
		return r;
	}
	return tgammal(x + 1);   /* (between the whole numbers: the gamma function) */
}

static long double stat_sum(const Calc *c, int squares)
{
	long double s = 0;
	for (int i = 0; i < c->nstats; i++)
		s += squares ? c->stats[i] * c->stats[i] : c->stats[i];
	return s;
}

static void function(Calc *c, int k)
{
	long double x = calc_value(c), r = x;
	int inv = c->inv, hyp = c->hyp;
	switch (k) {
	case K_SQRT:
		r = x < 0 ? NAN : sqrtl(x);
		break;
	case K_RECIP:
		if (x == 0) {
			c->error = E_DIV0;
			return;
		}
		r = 1 / x;
		break;
	case K_PCT:   /* (a + b%: b percent of a) */
		r = c->nv && c->nops && c->ops[c->nops - 1] != PAREN ? c->vals[c->nv - 1] * x / 100 : 0;
		break;
	case K_SQR:
		r = inv ? (x < 0 ? NAN : sqrtl(x)) : int_mode(c) ? (long double)whole_pow(as_int(x), 2) : x * x;
		break;
	case K_CUBE:
		r = inv ? cbrtl(x) : int_mode(c) ? (long double)whole_pow(as_int(x), 3) : x * x * x;
		break;
	case K_FACT:
		r = fact(c, x);
		break;
	case K_LN:
		r = inv ? expl(x) : x <= 0 ? NAN : logl(x);
		break;
	case K_LOG:
		r = inv ? powl(10, x) : x <= 0 ? NAN : log10l(x);
		break;
	case K_SIN: case K_COS: case K_TAN:
		if (hyp) {
			if (!inv)
				r = k == K_SIN ? sinhl(x) : k == K_COS ? coshl(x) : tanhl(x);
			else
				r = k == K_SIN ? asinhl(x) : k == K_COS ? (x < 1 ? NAN : acoshl(x))
				                                         : (fabsl(x) >= 1 ? NAN : atanhl(x));
		} else if (inv) {
			if (k != K_TAN && fabsl(x) > 1)
				r = NAN;
			else
				r = from_rad(c, k == K_SIN ? asinl(x) : k == K_COS ? acosl(x) : atanl(x));
		} else
			r = trig(c, k, x);
		if (fabsl(r) < 1e-18L && fabsl(x) > 1e-9L)   /* (what rounding leaves of 0: not a tiny number's own sine) */
			r = 0;
		break;
	case K_DMS: {   /* degrees as d.mmss, and back (Inv) */
		long double a = fabsl(x), d = truncl(a);
		if (!inv) {
			long double all = (a - d) * 3600, near = roundl(all);   /* (its seconds; whole ones, but for the rounding) */
			if (fabsl(all - near) < 1e-9L)
				all = near;
			if (all >= 3600)
				d++, all = 0;
			long double m = truncl(all / 60), s = all - m * 60;
			r = d + m / 100 + s / 10000;
		} else {
			long double f = (a - d) * 100, m = truncl(f + 1e-12L), s = (f - m) * 100;
			r = d + m / 60 + s / 3600;
		}
		r = x < 0 ? -r : r;
		break;
	}
	case K_INT:
		r = inv ? x - truncl(x) : truncl(x);
		break;
	case K_NOT:
		r = (long double)~as_int(x);
		break;
	case K_PI:
		r = inv ? 2 * M_PIl : M_PIl;
		break;
	case K_AVE: case K_SUM: case K_S: {
		int n = c->nstats;
		if (k == K_SUM)
			r = stat_sum(c, inv);
		else if (!n || (k == K_S && n < 2 && !inv)) {
			c->error = E_DIV0;
			return;
		} else if (k == K_AVE)
			r = stat_sum(c, inv) / n;
		else {   /* (the standard deviation: of a sample, or with Inv of the whole population) */
			long double mean = stat_sum(c, 0) / n, ss = 0;
			for (int i = 0; i < n; i++)
				ss += (c->stats[i] - mean) * (c->stats[i] - mean);
			r = sqrtl(ss / (inv ? n : n - 1));
		}
		break;
	}
	}
	c->inv = c->hyp = 0;
	result(c, r);
}

/* ---------- typing ---------- */

static int max_digits(const Calc *c)
{
	switch (c->base) {
	case 16: return c->bits / 4;
	case 8: return (c->bits + 2) / 3;
	case 2: return c->bits;
	}
	return 32;
}

int calc_digit_ok(const Calc *c, int d)
{
	return d >= 0 && d < c->base;
}

static void start_entry(Calc *c)
{
	if (c->entering)
		return;
	strcpy(c->entry, "0");
	c->exp_on = 0;
	c->exp[0] = 0;
	c->entering = 1;
	c->after_op = 0;
}

static void digit(Calc *c, int d)
{
	if (!calc_digit_ok(c, d))
		return;
	start_entry(c);
	char ch = "0123456789ABCDEF"[d];
	if (c->exp_on) {   /* (the exponent: four digits at most) */
		size_t n = strlen(c->exp);
		if (n < 5) {
			if (n == 1 && c->exp[0] == '+' && d == 0)
				return;
			c->exp[n] = ch, c->exp[n + 1] = 0;
		}
		return;
	}
	const char *e = c->entry;
	int neg = *e == '-', ndig = 0;
	for (const char *p = e; *p; p++)
		ndig += *p != '-' && *p != '.';
	if (!strcmp(e + neg, "0")) {   /* (a leading zero is replaced) */
		c->entry[neg] = ch;
		return;
	}
	if (ndig >= max_digits(c))
		return;
	size_t n = strlen(c->entry);
	if (int_mode(c) && c->base == 8 && ndig + 1 == max_digits(c)) {   /* (octal's first digit holds fewer bits) */
		int spare = c->bits - 3 * (max_digits(c) - 1);
		if (c->entry[neg] - '0' >= (1 << spare))
			return;
	}
	c->entry[n] = ch, c->entry[n + 1] = 0;
}

static void backspace(Calc *c)
{
	if (!c->entering)
		return;
	if (c->exp_on) {
		size_t n = strlen(c->exp);
		if (n > 1)
			c->exp[n - 1] = 0;
		else
			c->exp_on = 0;
		return;
	}
	size_t n = strlen(c->entry);
	c->entry[n - 1] = 0;
	if (!c->entry[0] || !strcmp(c->entry, "-"))
		strcpy(c->entry, "0");
}

static void negate(Calc *c)
{
	if (c->entering && int_mode(c))   /* (two's complement: the number typed is finished) */
		result(c, calc_value(c));
	if (c->entering) {
		if (c->exp_on)
			c->exp[0] = c->exp[0] == '-' ? '+' : '-';
		else if (c->entry[0] == '-')
			memmove(c->entry, c->entry + 1, strlen(c->entry));
		else if (strcmp(c->entry, "0") && strlen(c->entry) + 1 < sizeof c->entry) {
			memmove(c->entry + 1, c->entry, strlen(c->entry) + 1);
			c->entry[0] = '-';
		}
		return;
	}
	int after = c->after_op;
	result(c, -c->value);
	c->after_op = after;
}

void calc_key(Calc *c, int k)
{
	if (k == K_C) {
		clear_all(c);
		c->inv = c->hyp = 0;
		return;
	}
	if (k == K_CE) {
		if (c->error)
			clear_all(c);
		c->entering = 0;
		c->value = 0;
		return;
	}
	if (c->error) {
		if (k >= 0 && k < 16 && calc_digit_ok(c, k))
			clear_all(c);   /* (a digit starts again) */
		else
			return;
	}
	if (k >= 0 && k < 16) {
		digit(c, k);
		return;
	}
	switch (k) {
	case K_DOT:
		if (int_mode(c))
			return;
		start_entry(c);
		if (!c->exp_on && !strchr(c->entry, '.') && strlen(c->entry) + 1 < sizeof c->entry)
			strcat(c->entry, ".");
		return;
	case K_EXP:
		if (int_mode(c))
			return;
		if (!c->entering) {   /* (on a result: its exponent from here) */
			long double v = c->value;
			snprintf(c->entry, sizeof c->entry, "%.*Lg", DIGITS, v);
			if (strchr(c->entry, 'e') || strchr(c->entry, 'n') || strchr(c->entry, 'i'))
				return;
			c->entering = 1;
			c->exp_on = c->after_op = 0;
		}
		if (!c->exp_on) {
			c->exp_on = 1;
			strcpy(c->exp, "+");
		}
		return;
	case K_NEG:
		negate(c);
		return;
	case K_BACK:
		backspace(c);
		return;
	case K_ADD: case K_SUB: case K_MUL: case K_DIV: case K_MOD: case K_POW: case K_AND: case K_OR: case K_XOR:
	case K_LSH:
		binary(c, k);
		return;
	case K_EQ:
		equals(c);
		c->inv = c->hyp = 0;
		return;
	case K_LPAREN:
		open_paren(c);
		return;
	case K_RPAREN:
		close_paren(c);
		return;
	case K_FE:   /* (the number typed is finished: shown the other way) */
		c->fe = !c->fe;
		if (c->entering)
			result(c, calc_value(c));
		return;
	case K_MC:
		c->mem = 0;
		return;
	case K_MR:
		result(c, c->mem);
		return;
	case K_MS:
		c->mem = calc_value(c);
		c->entering = 0, c->value = c->mem;
		return;
	case K_MPLUS:
		c->mem += calc_value(c);
		c->value = calc_value(c), c->entering = 0;
		return;
	case K_DAT:
		if (c->nstats < CALC_STATS)
			c->stats[c->nstats++] = calc_value(c);
		c->value = calc_value(c), c->entering = 0;
		return;
	}
	function(c, k);
}

/* ---------- bases and words ---------- */

void calc_set_base(Calc *c, int base)
{
	if (base == c->base)
		return;
	long double v = calc_value(c);
	c->entering = 0;
	c->base = base;
	if (!c->error)
		c->value = int_mode(c) ? to_word(c, v) : v;
	/* (what's waiting is kept, as whole numbers now) */
	for (int i = 0; int_mode(c) && i < c->nv; i++)
		c->vals[i] = to_word(c, c->vals[i]);
}

void calc_set_bits(Calc *c, int bits)
{
	long double v = calc_value(c);
	c->entering = 0;
	c->bits = bits;
	if (!c->error && int_mode(c))
		c->value = to_word(c, v);
}

void calc_set_sci(Calc *c, int on)
{
	c->sci = on;
	if (!on) {   /* (Standard has decimal only: back to it, and no parentheses waiting) */
		calc_set_base(c, 10);
		c->inv = c->hyp = 0;
		c->fe = 0;
		if (c->parens)
			clear_all(c);
	}
}

/* ---------- showing ---------- */

static void group(const Calc *c, const char *in, char *out, size_t n)
{
	/* the digits before the point, in threes (decimal, octal) or fours (hexadecimal, binary) */
	const char *sep = c->base == 10 ? i18n_thousands() : " ";
	int every = c->base == 16 || c->base == 2 ? 4 : 3;
	const char *p = in;
	size_t o = 0;
	if (*p == '-')
		out[o++] = *p++;
	size_t ndig = strspn(p, "0123456789ABCDEF");
	for (size_t i = 0; i < ndig && o + 8 < n; i++) {
		out[o++] = p[i];
		size_t left = ndig - i - 1;
		if (left && left % (size_t)every == 0)
			o += (size_t)snprintf(out + o, n - o, "%s", sep);
	}
	snprintf(out + o, n - o, "%s", p + ndig);
}

static void plain(const Calc *c, char *t, size_t n)   /* (the number, with "." for its point) */
{
	if (c->entering) {
		snprintf(t, n, "%s%s%s%s", c->entry, int_mode(c) || strchr(c->entry, '.') ? "" : ".", c->exp_on ? "e" : "",
		         c->exp_on ? c->exp : "");
		return;
	}
	long double v = c->value;
	if (int_mode(c)) {
		uint64_t u = (uint64_t)(int64_t)v & mask(c);
		char b[72];
		int i = (int)sizeof b - 1;
		b[i] = 0;
		do
			b[--i] = "0123456789ABCDEF"[u % (unsigned)c->base];
		while (u /= (unsigned)c->base);
		snprintf(t, n, "%s", b + i);
		return;
	}
	if (v == 0) {
		snprintf(t, n, "0.");
		return;
	}
	char b[96];
	if (c->fe)
		snprintf(b, sizeof b, "%.*Le", DIGITS - 1, v);
	else {
		snprintf(b, sizeof b, "%.*Lg", DIGITS, v);
		char *e = strchr(b, 'e');
		if (e && atoi(e + 1) < 0 && atoi(e + 1) >= -15)   /* (small numbers written out, while the digits fit) */
			snprintf(b, sizeof b, "%.*Lf", DIGITS - 1 - atoi(e + 1), v);
	}
	/* trailing zeros off the digits after the point, the point always there */
	char *e = strchr(b, 'e'), exp[16] = "";
	if (e) {
		snprintf(exp, sizeof exp, "e%c%d", e[1] == '-' ? '-' : '+', abs(atoi(e + 1)));
		*e = 0;
	}
	if (strchr(b, '.')) {
		size_t l = strlen(b);
		while (l && b[l - 1] == '0')
			b[--l] = 0;
	} else
		strcat(b, ".");
	snprintf(t, n, "%s%s", b, exp);
}

void calc_display(const Calc *c, char *out, size_t n)
{
	if (c->error) {
		snprintf(out, n, "%s", _(c->error));
		return;
	}
	char t[128], r[136];
	plain(c, t, sizeof t);
	char *dot = strchr(t, '.');   /* (the user's decimal separator) */
	if (dot)
		snprintf(r, sizeof r, "%.*s%s%s", (int)(dot - t), t, i18n_radix(), dot + 1);
	else
		snprintf(r, sizeof r, "%s", t);
	if (c->grouping)
		group(c, r, out, n);
	else
		snprintf(out, n, "%s", r);
}
