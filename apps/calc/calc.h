/* Calculator: Windows 2000's, Standard and Scientific. The arithmetic (engine.c) is apart from the window
 * (main.c): keys go in, the text to show comes out. */
#ifndef DESKPAD_CALC_H
#define DESKPAD_CALC_H
#include <X11/X.h>
#include <stddef.h>

enum {
	/* 0..15: the digits (A-F in hexadecimal) */
	K_DOT = 16, K_EXP, K_NEG, K_BACK, K_CE, K_C,
	/* the operators between two numbers */
	K_ADD, K_SUB, K_MUL, K_DIV, K_MOD, K_POW, K_AND, K_OR, K_XOR, K_LSH, K_EQ, K_LPAREN, K_RPAREN,
	/* on the number shown */
	K_SQRT, K_PCT, K_RECIP, K_SQR, K_CUBE, K_FACT, K_LN, K_LOG, K_SIN, K_COS, K_TAN, K_DMS, K_FE, K_PI, K_INT, K_NOT,
	/* the memory, the statistics */
	K_MC, K_MR, K_MS, K_MPLUS, K_DAT, K_AVE, K_SUM, K_S,
};

enum { ANGLE_DEG, ANGLE_RAD, ANGLE_GRAD };

#define CALC_NEST 25    /* parentheses, at most (as Windows had) */
#define CALC_STATS 512

typedef struct {
	/* how it works */
	int sci;              /* Scientific: operators have their precedence (Standard goes left to right) */
	int base;             /* 10, 16, 8 or 2 */
	int bits;             /* outside decimal: the word, 64 (Qword), 32, 16 or 8 */
	int angle;            /* ANGLE_* */
	int inv, hyp;         /* the check boxes: used by the next function, then cleared */
	int fe;               /* numbers shown in scientific notation */
	int grouping;         /* digit grouping */
	/* the number shown */
	long double value;
	int entering;         /* a number being typed: in entry (and exp) */
	char entry[72];
	int exp_on;           /* (its exponent being typed, after Exp) */
	char exp[8];
	int after_op;         /* an operator was the last key: another replaces it */
	const char *error;    /* shown until C or CE ("Cannot divide by zero."...) */
	/* what's waiting: the numbers, the operators (and the parentheses opened) */
	/* (at most one operator of each of the seven precedences waits at each depth of parentheses) */
	long double vals[(CALC_NEST + 1) * 8];
	int ops[(CALC_NEST + 1) * 8], nv, nops, parens;
	int last_op;          /* (= again: the last operation again, with the same number) */
	long double last_b;
	/* the memory, the statistics */
	long double mem;
	long double stats[CALC_STATS];
	int nstats;
} Calc;

void calc_init(Calc *c);
void calc_key(Calc *c, int key);
/* the text shown (in the user's decimal separator; grouped if asked) */
void calc_display(const Calc *c, char *out, size_t n);
long double calc_value(const Calc *c);
void calc_set_value(Calc *c, long double v);   /* (as if it had been typed: a statistic loaded) */
void calc_set_base(Calc *c, int base);
void calc_set_bits(Calc *c, int bits);
void calc_set_sci(Calc *c, int on);

/* convert.c: the Unit Conversion window (or that brought to the front), and what it asks of the calculator: the number it shows,
   and to take another in its place */
typedef struct {
	long double (*shown)(void);
	void (*use)(long double v);
} ConvertHost;
void convert_open(const ConvertHost *h, Window calculator);

int calc_digit_ok(const Calc *c, int digit);   /* (a digit this base has) */
#endif
