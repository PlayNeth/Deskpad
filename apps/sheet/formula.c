/* Formulas: compiled once to a short program for a stack, its references kept as how far away they are, so all the
 * cells a formula's copied to share one; run; and written out again for any cell, in the user's language or a file's. */
#define _GNU_SOURCE   /* (memmem) */
#include "book.h"
#include "functions.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const Fn functions[] = {
#define X(id, name, pt, lo, hi, sig, group, flags) {name, pt, sig, F_##id, lo, group, flags, hi},
	FUNCTIONS
#undef X
};
const int nfunctions = (int)(sizeof functions / sizeof *functions);

/* Portugal's names, where they aren't Brazil's */
static const char *const portugal[][2] = {
	{"COUNT", "CONTAR"}, {"COUNTA", "CONTAR.VAL"}, {"COUNTIF", "CONTAR.SE"}, {"COUNTIFS", "CONTAR.SE.S"}, {"SUMIF", "SOMA.SE"},
	{"SUMIFS", "SOMA.SE.S"}, {"AVERAGEIF", "MÉDIA.SE"}, {"AVERAGEIFS", "MÉDIA.SE.S"}, {"MAXIFS", "MÁXIMO.SE.S"}, {"MINIFS", "MÍNIMO.SE.S"},
	{"IFERROR", "SE.ERRO"}, {"IFNA", "SEND"}, {"IFS", "SE.S"}, {"SWITCH", "PARÂMETRO"}, {"CHOOSE", "SELECIONAR"}, {"PRODUCT", "PRODUTO"},
	{"SUMSQ", "SOMARQUAD"}, {"MODE", "MODA"}, {"MODE.SNGL", "MODO.SIMPLES"}, {"STDEV.S", "DESVPAD.S"}, {"VAR.S", "VAR.S"}, {"CORREL", "CORREL"},
	{"SLOPE", "DECLIVE"}, {"INTERCEPT", "INTERCETAR"}, {"ROUNDUP", "ARRED.PARA.CIMA"}, {"ROUNDDOWN", "ARRED.PARA.BAIXO"}, {"MOD", "RESTO"},
	{"SQRT", "RAIZQ"}, {"FLOOR", "ARRED.DEFEITO"}, {"CEILING", "ARRED.EXCESSO"}, {"RANDBETWEEN", "ALEATÓRIOENTRE"}, {"MID", "SEG.TEXTO"},
	{"UPPER", "MAIÚSCULAS"}, {"LOWER", "MINÚSCULAS"}, {"PROPER", "INICIAL.MAIÚSCULA"}, {"TRIM", "COMPACTAR"}, {"CLEAN", "LIMPARB"},
	{"FIND", "LOCALIZAR"}, {"SEARCH", "PROCURAR"}, {"SUBSTITUTE", "SUBST"}, {"REPLACE", "SUBSTITUIR"}, {"REPT", "REPETIR"}, {"CHAR", "CARÁT"},
	{"LEN", "NÚM.CARAT"}, {"WEEKDAY", "DIA.SEMANA"}, {"WEEKNUM", "NÚMSEMANA"}, {"EDATE", "DATAM"}, {"DATEDIF", "DATADIF"},
	{"NETWORKDAYS", "DIATRABALHOTOTAL"}, {"OFFSET", "DESLOCAMENTO"}, {"HYPERLINK", "HIPERLIGAÇÃO"}, {"ISERROR", "É.ERROS"}, {"ISERR", "É.ERRO"},
	{"ISNUMBER", "É.NÚM"}, {"ISTEXT", "É.TEXTO"}, {"ISBLANK", "É.CÉL.VAZIA"}, {"ISLOGICAL", "É.LÓGICO"}, {"PMT", "PGTO"}, {"PV", "VA"},
	{"NPV", "VAL"}, {"SLN", "AMORT"}, {"RATE", "TAXA"}, {"POWER", "POTÊNCIA"}, {"COMBIN", "COMBIN"}, {"TEXTJOIN", "UNIRTEXTO"}, {"LOOKUP", "PROC"},
	{"INDIRECT", "INDIRETO"}, {"ROWS", "LINS"}};

const char *fn_name(int i, int dialect)
{
	if (dialect != D_LOCAL || !loc_pt())
		return functions[i].name;
	for (size_t k = 0; loc_pt() == 2 && k < sizeof portugal / sizeof *portugal; k++)
		if (!strcmp(portugal[k][0], functions[i].name))
			return portugal[k][1];
	return functions[i].pt;
}

int fn_folded(const char *s, size_t n, char *out, size_t max)
{
	size_t k = 0;
	for (size_t i = 0; i < n && k + 1 < max; i++) {
		unsigned char c = (unsigned char)s[i], d = i + 1 < n ? (unsigned char)s[i + 1] : 0;
		if (c == 0xc3 && d) {   /* (À to ÿ) */
			static const char base[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYPS";
			out[k++] = base[(d & 0x3f) & 31];
			i++;
		} else
			out[k++] = (char)toupper(c);
	}
	out[k] = 0;
	return (int)k;
}

int fn_find(const char *name, size_t n)
{
	static struct { char k[32]; uint8_t fn; } slot[1024];
	static int made;
	if (!made) {   /* (the user's own language's names first: PROCURAR is FIND in Brazil, SEARCH in Portugal) */
		made = 1;
		for (int pass = 0; pass < 3; pass++)
			for (int i = 0; i < nfunctions; i++) {
				const char *s = pass == 0 ? fn_name(i, D_LOCAL) : pass == 1 ? functions[i].name : functions[i].pt;
				char k[32];
				unsigned h = 0;
				fn_folded(s, strlen(s), k, sizeof k);
				for (const char *p = k; *p; p++)
					h = h * 31 + (unsigned char)*p;
				for (h &= 1023; *slot[h].k && strcmp(slot[h].k, k); h = (h + 1) & 1023)
					;
				if (!*slot[h].k)
					strcpy(slot[h].k, k), slot[h].fn = (uint8_t)i;
			}
	}
	char k[32];
	unsigned h = 0;
	if (n > 31)
		return -1;
	fn_folded(name, n, k, sizeof k);
	for (const char *p = k; *p; p++)
		h = h * 31 + (unsigned char)*p;
	for (h &= 1023; *slot[h].k; h = (h + 1) & 1023)
		if (!strcmp(slot[h].k, k))
			return slot[h].fn;
	return -1;
}

static int fn_file(const char *s, size_t n)   /* (as a file names it: English, with what's before it) */
{
	static const char *const pre[] = {"_xlfn.", "_xlws.", "COM.MICROSOFT.", "ORG.LIBREOFFICE.", "ORG.OPENOFFICE."};
	for (size_t i = 0; i < sizeof pre / sizeof *pre; i++)
		if (n > strlen(pre[i]) && !strncasecmp(s, pre[i], strlen(pre[i])))
			s += strlen(pre[i]), n -= strlen(pre[i]);
	int i = fn_find(s, n);
	if (i >= 0 && strlen(functions[i].name) == n && !strncasecmp(functions[i].name, s, n))
		return i;
	for (i = 0; i < nfunctions; i++)   /* (the same word can be another's in the user's language) */
		if (strlen(functions[i].name) == n && !strncasecmp(functions[i].name, s, n))
			return i;
	return -1;
}

/* ---------- names of cells ---------- */

static int col_name(char *o, int c)
{
	char t[8];
	int n = 0, k = 0;
	for (c++; c > 0; c = (c - 1) / 26)
		t[n++] = (char)('A' + (c - 1) % 26);
	while (n)
		o[k++] = t[--n];
	o[k] = 0;
	return k;
}

int cell_name(char *out, size_t n, int r, int c)
{
	char t[8];
	col_name(t, c);
	return snprintf(out, n, "%s%d", t, r + 1);
}

/* A1, $B$2, or a column or a row alone: which it has (1 a column, 2 a row), its $s in fl */
static int bits(const char **at, int *r, int *c, int *fl)
{
	const char *p = *at, *q;
	int cc = 0, rr = 0, l = 0, has = 0;
	*fl = 0;
	q = p + (*p == '$');
	for (; isalpha((unsigned char)*q) && l < 4; q++, l++)
		cc = cc * 26 + (toupper((unsigned char)*q) - 'A' + 1);
	if (l) {
		if (l > 3 || cc > COLS)
			return 0;
		*fl |= *p == '$' ? ABS_C : 0, *c = cc - 1, has = 1, p = q;
	}
	q = p + (*p == '$');
	for (l = 0; isdigit((unsigned char)*q) && l < 8; q++, l++)
		rr = rr * 10 + (*q - '0');
	if (l) {
		if (!rr || rr > ROWS || *(p + (*p == '$')) == '0')
			return 0;
		*fl |= *p == '$' ? ABS_R : 0, *r = rr - 1, has |= 2, p = q;
	}
	if (!has || isalnum((unsigned char)*p) || *p == '_' || (unsigned char)*p >= 0x80)
		return 0;
	*at = p;
	return has;
}

int cell_parse(const char *s, int *r, int *c)
{
	const char *p = s;
	int fl;
	return bits(&p, r, c, &fl) == 3 ? (int)(p - s) : 0;
}

/* ---------- compiling ---------- */

#define OPS 1024
typedef struct {
	Book *b;
	const char *p, *start;
	int r, gc, dialect, bad, depth, n, opaque, always, quiet, arr, loose;   /* (loose: see formula_opaque) */
	char *t;            /* (what's typed, its parts marked: see formula_text) */
	size_t nt, ct;
	Op code[OPS];
} Comp;

enum { M_REF = 1, M_NUM, M_FN, M_SEP, M_BOOL, M_ERR };   /* (a mark, then a number from 1 to 254, twice: which op, or function) */

static void text(Comp *k, const char *s, size_t n)
{
	if (k->quiet)
		return;
	if (k->nt + n + 1 > k->ct) {
		k->ct = (k->nt + n + 1) * 2;
		if (!(k->t = realloc(k->t, k->ct)))
			abort();
	}
	memcpy(k->t + k->nt, s, n);
	k->nt += n;
}

static void mark(Comp *k, int what, int i)
{
	char m[3] = {(char)what, (char)(i % 254 + 1), (char)(i / 254 + 1)};
	text(k, m, 3);
}

static int emit(Comp *k, Op o)
{
	if (k->n >= OPS - 2) {
		k->bad = 1;
		return 0;
	}
	Op *p = &k->code[k->n];   /* (each part by itself, the gaps between them zero: formulas are compared byte by byte) */
	memset(p, 0, sizeof *p);
	p->op = o.op, p->fl = o.fl, p->n = o.n, p->a = o.a, p->b = o.b, p->d = o.d;
	return k->n++;
}

static void skip(Comp *k)
{
	const char *p = k->p;
	while (*k->p == ' ' || *k->p == '\n' || *k->p == '\t' || *k->p == '\r')
		k->p++;
	text(k, p, (size_t)(k->p - p));
}

static void take(Comp *k, int n) { text(k, k->p, (size_t)n), k->p += n; }

static int wordy(unsigned char c) { return isalnum(c) || c == '_' || c == '.' || c == '\\' || c >= 0x80; }

/* a sheet's name with its end (a ! or, in an .ods, a dot): its slot; -1: there's none here, -2: one that isn't ours */
static int sheet_of(Comp *k, char after)
{
	const char *p = k->p;
	char nm[256];
	size_t n = 0;
	if (*p == '$' && after == '.')
		p++;
	if (*p == '\'') {
		for (p++; *p && n < sizeof nm - 1; p++) {
			if (*p == '\'' && *++p != '\'')
				break;
			nm[n++] = *p;
		}
	} else
		while (*p && (after == '.' ? *p != '.' && *p != ']' && *p != ':' : wordy((unsigned char)*p)) && n < sizeof nm - 1)
			nm[n++] = *p++;
	if (*p != after || !n)
		return -1;
	k->p = p + 1;
	int s = book_find_tab(k->b, nm, n);
	return s < 0 ? -2 : s;
}

static Op ref_op(const Comp *k, int kind, int r, int c, int fl)
{
	if (kind == 1)   /* (all of the column) */
		fl |= ALL_R | ABS_R;
	if (kind == 2)
		fl |= ALL_C | ABS_C;
	return (Op){O_REF, (uint8_t)fl, 0, fl & ABS_R ? r : r - k->r, fl & ABS_C ? c : c - COL(k->gc), 0};
}

static void put_ref(Comp *k, int slot, int ka, int r0, int c0, int fa, int range, int r1, int c1, int fb)
{
	mark(k, M_REF, k->n);
	if (range) {
		if (ka == 3 && r0 == 0 && r1 == ROWS - 1 && (fa & fb & ABS_R || k->dialect == D_ODF))
			ka = 1, fa &= ~ABS_R, fb &= ~ABS_R;
		if (ka == 3 && c0 == 0 && c1 == COLS - 1 && k->dialect == D_ODF)
			ka = 2, fa &= ~ABS_C, fb &= ~ABS_C;
	}
	Op a = ref_op(k, ka, ka == 1 ? 0 : r0, ka == 2 ? 0 : c0, fa);
	a.n = (uint16_t)(slot < 0 ? 0 : slot + 1);
	if (range) {
		Op z = ref_op(k, ka, ka == 1 ? ROWS - 1 : r1, ka == 2 ? COLS - 1 : c1, fb);
		a.op = O_RANGE, z.op = O_RANGE2, z.n = a.n;
		emit(k, a), emit(k, z);
	} else
		emit(k, a);
}

/* a reference as written here and in .xlsx; 1 when there was one */
static int ref(Comp *k)
{
	const char *was = k->p;
	int slot = sheet_of(k, '!'), r0 = 0, c0 = 0, f0, r1 = 0, c1 = 0, f1;
	if (slot == -2) {
		k->bad = 1;
		return 1;
	}
	if (slot >= 0 && !strncasecmp(k->p, "#REF!", 5)) {
		k->p += 5;
		mark(k, M_REF, k->n), emit(k, (Op){O_REF, DEAD, 0, 0, 0, 0});
		return 1;
	}
	int kind = bits(&k->p, &r0, &c0, &f0);
	if (kind && *k->p == ':') {
		const char *q = k->p + 1;
		if (bits(&q, &r1, &c1, &f1) == kind && *q != '(' && *q != '!') {
			k->p = q;
			put_ref(k, slot, kind, r0, c0, f0, 1, r1, c1, f1);
			return 1;
		}
		if (kind == 3 && k->loose) {   /* (A1:INDEX(...): the first of them) */
			put_ref(k, slot, 3, r0, c0, f0, 0, 0, 0, 0);
			return 1;
		}
		if (slot >= 0 || kind == 3)
			k->bad = 1;
	} else if (kind == 3 && *k->p != '(' && *k->p != '.' && *k->p != '!') {
		put_ref(k, slot, 3, r0, c0, f0, 0, 0, 0, 0);
		return 1;
	}
	if (slot >= 0)
		k->bad = 1;
	k->p = was;
	return k->bad;
}

static void ref_odf(Comp *k)   /* ([.A1], [$'A sheet'.A1:.B2]) */
{
	int slot = -1, r0 = 0, c0 = 0, f0 = 0, r1 = 0, c1 = 0, f1 = 0, ka, kb = 0;
	const char *end = strchr(k->p, ']');
	k->p++;
	if (!end)
		k->bad = 1;
	else if (memmem(k->p, (size_t)(end - k->p), "#REF!", 5)) {
		k->p = end + 1;
		mark(k, M_REF, k->n), emit(k, (Op){O_REF, DEAD, 0, 0, 0, 0});
	} else {
		if (*k->p == '.')
			k->p++;
		else if ((slot = sheet_of(k, '.')) < 0)
			k->bad = 1;
		ka = k->bad ? 0 : bits(&k->p, &r0, &c0, &f0);
		if (ka && *k->p == ':') {
			k->p++;
			if (*k->p == '.')
				k->p++;
			else {
				int s2 = sheet_of(k, '.');
				if (s2 < 0 || s2 != (slot < 0 ? SLOT(k->gc) : slot))
					k->bad = 1;
			}
			if (!k->bad)
				kb = bits(&k->p, &r1, &c1, &f1);
			k->bad |= kb != ka;
		} else
			k->bad |= ka != 3;
		if (*k->p != ']')
			k->bad = 1;
		if (!k->bad) {
			k->p++;
			if (slot == SLOT(k->gc))
				slot = -1;
			put_ref(k, slot, ka, r0, c0, f0, kb, r1, c1, f1);
		}
	}
}

/* a part of a table, after its name: its places, and in the first one's number what they are of it. (An O_REF when it's
 * one cell and always will be) */
static void place_part(Op *o, const Table *t, int slot, const Part *p, int range)
{
	Rect q;
	int ok = part_place(t, p, &q), row = (p->rows & ~PART_COLS) == PART_ROW;
	if (row)
		q.r0 = q.r1 = 0;
	uint8_t fl = (uint8_t)((ok ? 0 : DEAD) | ABS_C | (row ? 0 : ABS_R));
	o[0] = (Op){range ? O_RANGE : O_REF, fl, (uint16_t)(slot + 1), q.r0, q.c0, part_code(p)};
	if (range)
		o[1] = (Op){O_RANGE2, fl, (uint16_t)(slot + 1), q.r1, q.c1, 0};
}

static int part(Comp *k, const Table *t, int slot)
{
	Part p;
	const char *at = k->p;
	Op o[2] = {{0}};
	if (!part_parse(k->b, slot, t, &at, &p))
		return 0;
	int rows = p.rows & ~PART_COLS, range = !(p.rows & PART_COLS) || p.c0 != p.c1 || (rows != PART_ROW && rows != PART_HEAD && rows != PART_TOTAL);
	place_part(o, t, slot, &p, range);
	mark(k, M_REF, k->n), emit(k, o[0]);
	if (range)
		emit(k, o[1]);
	k->p = at;
	return 1;
}

static void expr(Comp *k, int min);

static int sep(const Comp *k)
{
	return k->dialect == D_XLSX ? *k->p == ',' : k->dialect == D_ODF ? *k->p == ';' : *k->p == ';' || (*k->p == ',' && loc_dec() != ',');
}

static void call_of(Comp *k, const char *nm, int l)
{
	int f = k->dialect == D_LOCAL ? fn_find(nm, (size_t)l) : fn_file(nm, (size_t)l), args = 0, j1 = -1, j2 = -1, arr = k->arr;
	if (f < 0) {
		text(k, nm, (size_t)l);
		if (k->dialect != D_LOCAL)
			k->opaque = 1;   /* (kept with the value it had) */
	} else {
		mark(k, M_FN, f);
		k->always |= functions[f].flags & FN_V;
	}
	int id = f < 0 ? -1 : functions[f].id, lazy = id == F_IF && !k->arr, from = k->n;
	k->arr |= f >= 0 && functions[f].flags & FN_A;
	skip(k);
	take(k, 1);   /* ( */
	skip(k);
	if (*k->p == ')')
		take(k, 1);
	else {
		for (;;) {
			skip(k);
			if (sep(k) || *k->p == ')')
				emit(k, (Op){O_MISSING, 0, 0, 0, 0, 0});
			else
				expr(k, 0);
			args++;
			if (lazy && args == 1)   /* (only the side it takes is worked out) */
				j1 = emit(k, (Op){O_JFALSE, 0, 0, 0, 0, 0});
			if (lazy && args == 2) {
				j2 = emit(k, (Op){O_JMP, 0, 0, 0, 0, 0});
				k->code[j1].a = k->n;
			}
			skip(k);
			if (!sep(k) || k->bad)
				break;
			mark(k, M_SEP, 0);
			k->p++;
		}
		if (k->bad || *k->p != ')') {
			k->bad = 1;
			return;
		}
		take(k, 1);
	}
	k->arr = arr;
	if (f >= 0 && (args < functions[f].lo || args > functions[f].hi)) {
		k->bad = 1;
		return;
	}
	if (lazy) {
		if (args == 2)
			emit(k, (Op){O_BOOL, 0, 0, 0, 0, 0});
		k->code[j2].a = k->n;
		emit(k, (Op){O_POS, 0, 0, 0, 0, 0});
	} else
		emit(k, (Op){O_CALL, (uint8_t)(f < 0 ? NOFN : f), (uint16_t)args, k->arr, (id == F_SUMIF || id == F_AVERAGEIF) && args == 3 ? k->n - from : 0, 0});
}

/* a name's place among the book's: the sheet's own before one that's all the sheets'; -1: there's neither (another sheet's isn't seen from here) */
static int name_of(const Book *b, const char *nm, size_t l, int slot)
{
	int all = -1;
	for (int i = 0; i < b->nname; i++) {
		if (strlen(b->name[i].name) != l || strncasecmp(b->name[i].name, nm, l))
			continue;
		if (b->name[i].tab == slot)
			return i;
		all = all < 0 && b->name[i].tab < 0 ? i : all;
	}
	return all;
}

static void atom(Comp *k)
{
	skip(k);
	if (++k->depth > 64)
		k->bad = 1;
	unsigned char c = (unsigned char)*k->p;
	char dec = k->dialect == D_LOCAL ? loc_dec() : '.';
	if (k->bad)
		;
	else if (c == '(') {
		take(k, 1);
		expr(k, 0);
		skip(k);
		if (*k->p == ')')
			take(k, 1);
		else
			k->bad = 1;
	} else if (c == '"') {
		const char *from = k->p;
		char *b = malloc(strlen(k->p));
		size_t n = 0;
		int shut = 0;
		for (k->p++; *k->p; k->p++) {
			if (*k->p == '"' && *++k->p != '"') {
				shut = 1;
				break;
			}
			b[n++] = *k->p;
		}
		text(k, from, (size_t)(k->p - from));
		k->bad |= !shut;
		emit(k, (Op){O_STR, 0, 0, (int32_t)book_intern(k->b, b, n), 0, 0});
		free(b);
	} else if (c == '[' && k->dialect == D_ODF)
		ref_odf(k);
	else if (c == '[' && k->dialect == D_LOCAL) {   /* ([@Price]: of the table it's in) */
		const Table *t = table_in(k->b->tab[SLOT(k->gc)], k->r, COL(k->gc));
		if (!t || !part(k, t, SLOT(k->gc)))
			k->bad = 1;
	} else if (c == '#') {
		uint32_t e = 1;
		size_t l = 0;
		for (; e < E_COUNT; e++) {
			const char *a = error_text(e, 0), *z = error_text(e, 1);
			l = !strncasecmp(k->p, a, strlen(a)) ? strlen(a) : k->dialect == D_LOCAL && !strncasecmp(k->p, z, strlen(z)) ? strlen(z) : 0;
			if (l)
				break;
		}
		if (l)
			mark(k, M_ERR, (int)e), emit(k, (Op){O_ERR, 0, 0, (int32_t)e, 0, 0}), k->p += l;
		else
			k->bad = 1;
	} else if (k->dialect != D_ODF && ref(k))
		;
	else if (isdigit(c) || c == dec || c == '.') {
		char b[400], *e;
		int n = 0, dot = 0;
		const char *p = k->p;
		for (; n < 390 && (isdigit((unsigned char)*p) || ((*p == dec || *p == '.') && !dot)); p++)
			dot |= !isdigit((unsigned char)*p), b[n++] = isdigit((unsigned char)*p) ? *p : '.';
		if ((*p == 'e' || *p == 'E') && (isdigit((unsigned char)p[1]) || ((p[1] == '+' || p[1] == '-') && isdigit((unsigned char)p[2])))) {
			b[n++] = *p++;
			while (n < 398 && (isdigit((unsigned char)*p) || ((*p == '+' || *p == '-') && tolower((unsigned char)p[-1]) == 'e')))
				b[n++] = *p++;
		}
		b[n] = 0;
		double d = strtod(b, &e);
		k->bad |= e == b || *e || !isfinite(d) || wordy((unsigned char)*p);
		mark(k, M_NUM, k->n), k->p = p;
		emit(k, (Op){O_NUM, 0, 0, 0, 0, d});
	} else if (isalpha(c) || c == '_' || c == '\\' || c >= 0x80) {
		const char *nm = k->p, *q;
		int l = 0;
		while (wordy((unsigned char)nm[l]))
			l++;
		for (q = nm + l; *q == ' '; q++)
			;
		if (*q == '(') {
			k->p = nm + l;
			call_of(k, nm, l);
			k->depth--;
			return;
		}
		int v = -1, slot;
		const Table *t = nm[l] == '[' && k->dialect != D_ODF ? table_named(k->b, nm, (size_t)l, &slot) : NULL;
		if (t) {
			k->p = nm + l;
			k->bad |= !part(k, t, slot);
			k->depth--;
			return;
		}
		for (int i = 0; i < 2; i++)
			for (int loc = 0; loc < 2; loc++)
				if ((int)strlen(bool_text(i, loc)) == l && !strncasecmp(bool_text(i, loc), nm, (size_t)l))
					v = i;
		k->p = nm + l;
		if (v >= 0)
			mark(k, M_BOOL, v), emit(k, (Op){O_BOOL, 0, 0, v, 0, 0});
		else {
			int i = name_of(k->b, nm, (size_t)l, SLOT(k->gc));
			if (i < 0 && k->dialect != D_ODF && (t = table_named(k->b, nm, (size_t)l, &slot))) {
				k->bad |= !part(k, t, slot);
				k->depth--;
				return;
			}
			text(k, nm, (size_t)l);
			if (i < 0) {
				if (k->dialect != D_LOCAL)
					k->opaque = 1;
				emit(k, (Op){O_ERR, 0, 0, E_NAME, 0, 0});
			} else {   /* (a name: what it stands for, put in here) */
				const char *back = k->p;
				int d = k->dialect;
				k->quiet++, k->dialect = D_XLSX, k->p = k->b->name[i].def;
				if (k->quiet > 8)
					k->bad = 1;
				else
					expr(k, 0);
				k->bad |= *k->p != 0;
				k->quiet--, k->dialect = d, k->p = back;
			}
		}
	} else
		k->bad = 1;
	k->depth--;
}

/* (as Excel has them: -2^2 is 4, and 2^3^2 goes from the left) */
static void unary(Comp *k)
{
	skip(k);
	if (*k->p == '-' || *k->p == '+') {
		int neg = *k->p == '-';
		take(k, 1);
		if (++k->depth > 64)
			k->bad = 1;
		else
			unary(k);
		k->depth--;
		emit(k, (Op){neg ? O_NEG : O_POS, 0, 0, k->arr, 0, 0});
	} else
		atom(k);
	if (k->bad)
		return;
	skip(k);
	while (*k->p == '%') {
		take(k, 1);
		emit(k, (Op){O_PCT, 0, 0, k->arr, 0, 0});
		skip(k);
	}
}

static void expr(Comp *k, int min)
{
	unary(k);
	while (!k->bad) {
		skip(k);
		int op, pr, l = 1;
		char c = *k->p, d = c ? k->p[1] : 0;
		if (c == '<' && d == '>') op = O_NE, pr = 1, l = 2;
		else if (c == '<' && d == '=') op = O_LE, pr = 1, l = 2;
		else if (c == '>' && d == '=') op = O_GE, pr = 1, l = 2;
		else if (c == '=') op = O_EQ, pr = 1;
		else if (c == '<') op = O_LT, pr = 1;
		else if (c == '>') op = O_GT, pr = 1;
		else if (c == '&') op = O_CAT, pr = 2;
		else if (c == '+') op = O_ADD, pr = 3;
		else if (c == '-') op = O_SUB, pr = 3;
		else if (c == '*') op = O_MUL, pr = 4;
		else if (c == '/') op = O_DIV, pr = 4;
		else if (c == '^') op = O_POW, pr = 5;
		else return;
		if (pr <= min)
			return;
		take(k, l);
		expr(k, pr);
		emit(k, (Op){(uint8_t)op, 0, 0, k->arr, 0, 0});
	}
}

static uint64_t mix(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	for (; n >= 8; b += 8, n -= 8) {
		uint64_t w;
		memcpy(&w, b, 8);
		h = (h ^ w) * 1099511628211ull, h ^= h >> 29;
	}
	while (n--)
		h = (h ^ *b++) * 1099511628211ull;
	return h ^ h >> 31;
}

/* kept once however many cells have it (code and text ours to keep or free) */
static int64_t keep(Book *s, const Op *code, int n, const char *t, int opaque, int always_, int array)
{
	uint64_t h = mix(mix(1469598103934665603ull + (unsigned)(opaque * 2 + array), code, (size_t)n * sizeof *code), t, strlen(t));
	uint32_t i = (uint32_t)h & (s->nfslot - 1);
	for (; s->fslot[i]; i = (i + 1) & (s->nfslot - 1)) {
		const Formula *f = &s->f[s->fslot[i] - 1];
		if (f->hash == h && f->n == n && f->opaque == opaque && f->array == array && (!n || !memcmp(f->code, code, (size_t)n * sizeof(Op))) && !strcmp(f->text, t))
			return s->fslot[i] - 1;
	}
	if (s->nf == s->cf) {
		s->cf = s->cf ? s->cf * 2 : 64;
		if (!(s->f = realloc(s->f, s->cf * sizeof *s->f)))
			abort();
	}
	Op *own = malloc((size_t)(n ? n : 1) * sizeof(Op));
	if (!own)
		abort();
	if (n)
		memcpy(own, code, (size_t)n * sizeof(Op));
	s->f[s->nf] = (Formula){own, n, strdup(t), h, (uint8_t)opaque, always_ != 0, (uint8_t)array};
	s->fslot[i] = ++s->nf;
	if (s->nf * 2 > s->nfslot) {
		s->nfslot *= 2;
		free(s->fslot);
		if (!(s->fslot = calloc(s->nfslot, 4)))
			abort();
		for (uint32_t k = 0; k < s->nf; k++) {
			for (i = (uint32_t)s->f[k].hash & (s->nfslot - 1); s->fslot[i]; i = (i + 1) & (s->nfslot - 1))
				;
			s->fslot[i] = k + 1;
		}
	}
	return s->nf - 1;
}

int formula_mark(char c) { return c >= 1 && c <= M_ERR; }
static int has_marks(const char *t)   /* (our own: no formula has them) */
{
	while (*t && !formula_mark(*t))
		t++;
	return *t != 0;
}

static int error_at;
int formula_error_at(void) { return error_at; }

static Comp *compiler(Book *b, const char *t, int r, int gc, int dialect)
{
	static Comp k;
	char *keep_t = k.t;
	size_t ct = k.ct;
	memset(&k, 0, offsetof(Comp, code));
	k.t = keep_t, k.ct = ct;
	k.b = b, k.p = k.start = t, k.r = r, k.gc = gc, k.dialect = dialect & 7, k.arr = (dialect & D_ARRAY) != 0;
	return &k;
}

int64_t formula_compile(Book *b, const char *t, int r, int gc, int dialect)
{
	if (has_marks(t))
		return -1;
	Comp *k = compiler(b, t, r, gc, dialect);
	expr(k, 0);
	if (!k->bad)
		skip(k);
	error_at = (int)(k->p - t);
	if (k->bad || *k->p || !k->n)
		return -1;
	text(k, "", 1);
	return keep(b, k->code, k->n, k->t, k->opaque, k->always, (dialect & D_ARRAY) != 0);
}

/* a sheet's name, or any other word: where it ends */
static const char *past_name(const char *p)
{
	if (*p == '\'') {
		for (p++; *p && (*p != '\'' || *++p == '\'');)
			p++;
		return p;
	}
	while (wordy((unsigned char)*p) || *p == '$')
		p++;
	return p;
}

/* what isn't a place of ours, to where it ends: another file's or several sheets' (Jan:Mar!A1), a function's name, a number */
static void take_word(Comp *k)
{
	const char *p = past_name(k->p), *q = *p == ':' ? past_name(p + 1) : p;
	p = *q == '!' ? q : p;
	if (*p == '!') {
		p = past_name(p + 1);
		p = *p == ':' ? past_name(p + 1) : p;
	}
	take(k, (int)(p > k->p ? p - k->p : 1));
}

/* a formula we can't work out, as it's written, but for the places in it: those are found, to be followed as any other's are */
static void loosely(Comp *k)
{
	while (*k->p && k->n < OPS - 4) {
		const char *p = k->p;
		int l = 1;
		if (*p == '"') {
			p = strchr(p + 1, '"');
			take(k, p ? (int)(p + 1 - k->p) : (int)strlen(k->p));
		} else if (*p == '[' && k->dialect == D_ODF) {
			ref_odf(k);
			if (k->bad)
				k->bad = 0, k->p = p, take(k, (int)strcspn(p, "]"));
		} else if (*p == '[') {   /* (a table's column; another file, and then its sheet and its cells) */
			for (int in = 1; p[l] && in; l++)
				in += (p[l] == '[') - (p[l] == ']');
			take(k, l), wordy((unsigned char)*k->p) ? take_word(k) : (void)0;
		} else if (*p == '#')   /* (#REF!, #N/A) */
			take(k, 1 + (int)strspn(p + 1, "ABCDEFGHIJKLMNOPQRSTUVWXYZ_/0!?"));
		else if (*p == '\'' || *p == '$' || wordy((unsigned char)*p)) {
			const char *q = past_name(p);
			int several = *q == ':' && *past_name(q + 1) == '!';
			if (k->dialect != D_ODF && !several && ref(k) && !k->bad)
				continue;
			k->bad = 0, k->p = p, take_word(k);
		} else
			take(k, 1);
	}
	k->bad = *k->p != 0;   /* (more places than there's room for) */
}

/* (its places followed: opaque says whose way the rest is written in. None in it: its text as it was, a letter before it saying that) */
int64_t formula_opaque(Book *b, const char *t, int r, int gc, int dialect)
{
	Comp *k = compiler(b, t, r, gc, dialect);
	k->loose = 1;
	if (!has_marks(t))
		loosely(k);
	if (k->n && !k->bad) {
		text(k, "", 1);
		return keep(b, k->code, k->n, k->t, k->dialect == D_ODF ? OPAQUE_ODF : OPAQUE_XLSX, 0, k->arr);
	}
	char *s = malloc(strlen(t) + 2);
	*s = k->dialect == D_ODF ? 'o' : 'x', strcpy(s + 1, t);
	int64_t f = keep(b, NULL, 0, s, 1, 0, k->arr);
	free(s);
	return f;
}

int place_parse(Book *b, const char *t, int gc, int dialect, int *slot, Rect *q)
{
	int64_t f = formula_compile(b, t, 0, gc, dialect);
	const Formula *g = f < 0 ? NULL : &b->f[f];
	if (!g || g->n < 1 || g->n > 2 || g->code[0].op != (g->n > 1 ? O_RANGE : O_REF) || g->code[0].fl & DEAD)
		return 0;
	const Op *a = &g->code[0], *z = &g->code[g->n - 1];
	int r0 = a->a, c0 = a->fl & ABS_C ? a->b : a->b + COL(gc), r1 = z->a, c1 = z->fl & ABS_C ? z->b : z->b + COL(gc);
	*slot = a->n ? a->n - 1 : SLOT(gc);
	*q = (Rect){r0 < r1 ? r0 : r1, c0 < c1 ? c0 : c1, r0 < r1 ? r1 : r0, c0 < c1 ? c1 : c0};
	return 1;
}

/* ---------- writing one out ---------- */

typedef struct { char *p; size_t n, cap; } Buf;
static void add(Buf *b, const char *s, size_t n)
{
	if (b->n + n + 1 > b->cap && !(b->p = realloc(b->p, b->cap = (b->n + n + 1) * 2)))
		abort();
	memcpy(b->p + b->n, s, n);
	b->p[b->n += n] = 0;
}
static void adds(Buf *b, const char *s) { add(b, s, strlen(s)); }

static int plain_letter(int c)   /* (one that Excel takes for a letter for sure: with any other a name goes in quotes, which is always right) */
{
	static const int of[][2] = {{0xc0, 0xd6}, {0xd8, 0xf6}, {0xf8, 0x24f}, {0x386, 0x386}, {0x388, 0x3ce}, {0x400, 0x481}, {0x48a, 0x52f}, {0x5d0, 0x5ea},
		{0x621, 0x63a}, {0x641, 0x64a}, {0x3041, 0x3096}, {0x30a1, 0x30fa}, {0x4e00, 0x9fa5}, {0xac00, 0xd7a3}};
	if (c < 0x80)
		return isalnum(c) || c == '_';
	for (size_t i = 0; i < sizeof of / sizeof *of; i++)
		if (c >= of[i][0] && c <= of[i][1])
			return 1;
	return 0;
}

static int row_column(const char *s)   /* (R1C1, RC, R, C2: a cell, a row or a column in Excel's other way) */
{
	static const char digits[] = "0123456789";
	int row = toupper((unsigned char)*s) == 'R';
	s += row ? 1 + strspn(s + 1, digits) : 0;
	if (toupper((unsigned char)*s) == 'C')
		return !s[1 + strspn(s + 1, digits)];
	return row && !*s;
}

char *sheet_written(const char *nm)
{
	Buf o = {0};
	const char *end = nm + strlen(nm);
	int plain = *nm && !isdigit((unsigned char)*nm), r, c;
	for (const char *p = nm; p < end && plain;)
		p += letter_at(p, end, &c), plain = plain_letter(c);
	if (plain && (cell_parse(nm, &r, &c) || row_column(nm)))
		plain = 0;
	if (!plain)
		add(&o, "'", 1);
	for (; *nm; nm++)
		add(&o, *nm == '\'' ? "''" : nm, *nm == '\'' ? 2 : 1);
	if (!plain)
		add(&o, "'", 1);
	return o.p;
}

static int one(Buf *o, const Op *p, int r, int gc, int dialect)
{
	char t[40], c[8];
	int rr = p->fl & ABS_R ? p->a : r + p->a, cc = p->fl & ABS_C ? p->b : COL(gc) + p->b;
	if (rr < 0 || cc < 0 || rr >= ROWS || cc >= COLS)
		return 0;
	col_name(c, cc);
	if (p->fl & ALL_R && dialect != D_ODF)
		snprintf(t, sizeof t, "%s%s", p->fl & ABS_C ? "$" : "", c);
	else if (p->fl & ALL_C && dialect != D_ODF)
		snprintf(t, sizeof t, "%s%d", p->fl & ABS_R ? "$" : "", rr + 1);
	else
		snprintf(t, sizeof t, "%s%s%s%d", p->fl & ABS_C && !(p->fl & ALL_C) ? "$" : "", c, p->fl & ABS_R && !(p->fl & ALL_R) ? "$" : "", rr + 1);
	if (dialect == D_ODF)
		add(o, ".", 1);
	adds(o, t);
	return 1;
}

static void ref_text(Buf *o, const Book *b, const Op *p, int r, int gc, int dialect)
{
	size_t was = o->n;
	const char *nm = p->n && p->n <= b->nslot && b->tab[p->n - 1] ? b->tab[p->n - 1]->name : NULL;
	int ok = !(p->fl & DEAD) && (!p->n || nm), slot;
	if (ok && p->d && dialect != D_ODF) {   /* (of a table: by its name) */
		Part q = part_of(p->d);
		const Table *t = table_by_id(b, q.id, &slot);
		if (t && q.c1 <= t->q.c1 - t->q.c0) {
			char w[4400];
			part_text(b, slot, t, &q, table_in(b->tab[SLOT(gc)], r, COL(gc)) == t, dialect == D_LOCAL, w, sizeof w);
			adds(o, w);
			return;
		}
	}
	if (nm && p->n - 1 == SLOT(gc) && p->d)   /* (it says its sheet, though it's this one) */
		nm = NULL;
	if (dialect == D_ODF)
		add(o, "[", 1);
	if (ok && nm) {
		if (dialect == D_ODF)
			add(o, "$", 1);
		char *w = sheet_written(nm);
		adds(o, w), free(w);
		if (dialect != D_ODF)
			add(o, "!", 1);
	}
	ok = ok && one(o, p, r, gc, dialect);
	if (ok && p->op == O_RANGE)
		add(o, ":", 1), ok = one(o, p + 1, r, gc, dialect);
	if (!ok) {
		o->n = was;
		adds(o, dialect == D_ODF ? "[.#REF!]" : "#REF!");
	} else if (dialect == D_ODF)
		add(o, "]", 1);
}

char *formula_text(const Book *b, uint32_t n, int r, int gc, int dialect)
{
	const Formula *f = &b->f[n];
	Buf o = {0};
	add(&o, "", 0);
	if (!f->n) {   /* (one we don't know: as it was) */
		adds(&o, f->text + 1);
		return o.p;
	}
	for (const char *p = f->text; *p; p++) {
		if (!formula_mark(*p)) {
			add(&o, p, 1);
			continue;
		}
		int what = *p, i = (unsigned char)p[1] - 1 + ((unsigned char)p[2] - 1) * 254;
		char t[48];
		p += 2;
		switch (what) {
		case M_REF: ref_text(&o, b, &f->code[i], r, gc, dialect); break;
		case M_NUM:
			snprintf(t, sizeof t, "%.15g", f->code[i].d);
			if (strtod(t, NULL) != f->code[i].d)
				snprintf(t, sizeof t, "%.17g", f->code[i].d);
			for (char *q = t; *q; q++)
				*q = *q == '.' && dialect == D_LOCAL ? loc_dec() : (char)toupper((unsigned char)*q);
			adds(&o, t);
			break;
		case M_FN:
			if (functions[i].flags & FN_X && dialect == D_XLSX)
				adds(&o, "_xlfn.");
			if (functions[i].flags & FN_M && dialect == D_ODF)
				adds(&o, "COM.MICROSOFT.");
			adds(&o, fn_name(i, dialect));
			break;
		case M_SEP: t[0] = dialect == D_XLSX ? ',' : dialect == D_ODF ? ';' : loc_sep(), add(&o, t, 1); break;
		case M_BOOL: adds(&o, bool_text(i, dialect == D_LOCAL)), dialect == D_ODF ? adds(&o, "()") : (void)0; break;
		default: adds(&o, error_text((uint32_t)i, dialect == D_LOCAL)); break;
		}
	}
	return o.p;
}

/* ---------- its references changed ---------- */

typedef struct { int slot; const Moves *m; Rect from; int dr, dc, to; } Shift;

static int64_t remap(Book *b, uint32_t n, int r, int gc, int nr, int ngc, const Shift *s)
{
	const Formula f = b->f[n];
	static Op code[OPS];
	if (!f.n)
		return n;
	memcpy(code, f.code, (size_t)f.n * sizeof *code);
	for (int i = 0; i < f.n; i++) {
		Op *o = &code[i], *z = o->op == O_RANGE ? &code[i + 1] : o;
		if ((o->op != O_REF && o->op != O_RANGE) || o->fl & DEAD)
			continue;
		int slot = o->n ? o->n - 1 : SLOT(gc), to = slot, at;
		Part p = part_of(o->d);
		const Table *t = o->d ? table_by_id(b, p.id, &at) : NULL;
		if (t) {   /* (of a table: whatever becomes of that) */
			Table now = *t;
			int ok = 1, all = !s->m && at == s->slot && t->q.r0 >= s->from.r0 && t->q.r1 <= s->from.r1 && t->q.c0 >= s->from.c0 && t->q.c1 <= s->from.c1;
			if (s->m && at == s->slot)
				ok = table_moved(s->m, t, &now) && part_moved(s->m, t, &now, &p);
			else if (all)
				now.q.r0 += s->dr, now.q.r1 += s->dr, now.q.c0 += s->dc, now.q.c1 += s->dc, at = s->to;
			if (ok)
				place_part(o, &now, at, &p, z != o);
			else
				o->fl |= DEAD;
			i += z != o;
			continue;
		}
		o->d = 0;
		int r0 = o->fl & ABS_R ? o->a : r + o->a, c0 = o->fl & ABS_C ? o->b : COL(gc) + o->b;
		int r1 = z->fl & ABS_R ? z->a : r + z->a, c1 = z->fl & ABS_C ? z->b : COL(gc) + z->b;
		if (slot == s->slot && s->m) {
			int *a = s->m->rows ? &r0 : &c0, *e = s->m->rows ? &r1 : &c1;
			if (!(o->fl & (s->m->rows ? ALL_R : ALL_C))) {
				int turned = *a > *e, lo = moved(s->m, turned ? *e : *a, AS_FIRST), hi = moved(s->m, turned ? *a : *e, AS_LAST);
				if (hi < lo) {
					o->fl |= DEAD;
					continue;
				}
				*a = turned ? hi : lo, *e = turned ? lo : hi;
			}
		} else if (!s->m && slot == s->slot && r0 >= s->from.r0 && r1 <= s->from.r1 && c0 >= s->from.c0 && c1 <= s->from.c1)
			r0 += s->dr, r1 += s->dr, c0 += s->dc, c1 += s->dc, to = s->to;
		o->a = o->fl & ABS_R ? r0 : r0 - nr, o->b = o->fl & ABS_C ? c0 : c0 - COL(ngc);
		if (z != o)
			z->a = z->fl & ABS_R ? r1 : r1 - nr, z->b = z->fl & ABS_C ? c1 : c1 - COL(ngc);
		if (o->n || to != SLOT(ngc))
			o->n = (uint16_t)(to + 1);
		if (z != o)
			z->n = o->n, i++;
	}
	return keep(b, code, f.n, f.text, f.opaque, f.always, f.array);
}

int64_t formula_shift(Book *b, uint32_t f, int r, int gc, int nr, int ngc, int slot, const Moves *m)
{
	return remap(b, f, r, gc, nr, ngc, &(Shift){.slot = slot, .m = m});
}

int64_t formula_copied(Book *b, uint32_t n, const Tab *from, const Tab *to, int slot)
{
	const Formula f = b->f[n];
	static Op code[OPS];
	int some = 0;
	if (!f.n)
		return n;
	memcpy(code, f.code, (size_t)f.n * sizeof *code);
	for (int i = 0; i < f.n; i++)
		if ((code[i].op == O_REF || code[i].op == O_RANGE) && code[i].d) {
			Part p = part_of(code[i].d);
			for (int k = 0; k < from->ntable; k++)
				if (from->table[k].id == p.id) {
					p.id = to->table[k].id, code[i].d = part_code(&p), code[i].n = (uint16_t)(slot + 1), some = 1;
					if (code[i].op == O_RANGE)
						code[i + 1].n = code[i].n;
					break;
				}
		}
	return some ? keep(b, code, f.n, f.text, f.opaque, f.always, f.array) : n;
}

int64_t formula_move(Book *b, uint32_t f, int r, int gc, int nr, int ngc, int slot, Rect from, int dr, int dc, int to)
{
	return remap(b, f, r, gc, nr, ngc, &(Shift){.slot = slot, .from = from, .dr = dr, .dc = dc, .to = to});
}
