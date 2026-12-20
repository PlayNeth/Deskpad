/* Developer mode's languages: which one a file is in (its name, else its #! line), its words coloured a line at a
 * time (C, C++, Python, shell scripts, Makefiles and Markdown: what's carried from one line to the next, a comment
 * or a string still open, is the line's state), and the functions, types and headings listed in the side panel's
 * Symbols, found by reading the file the same way. */
#define _GNU_SOURCE
#include "notepad.h"
#include "i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *const lang_names[NLANG] = {N_("Plain text"), "C", "C++", "Python", N_("Shell script"), "Makefile",
                                              "Markdown", "HTML", "Rust", "Go"};
static const char *const lang_ids[NLANG] = {"text", "c", "cpp", "python", "shell", "make", "markdown", "html", "rust",
                                            "go"};

/* (only the two with words of their own translated: "Go" isn't the verb) */
const char *lang_name(int lang)
{
	if (lang < 0 || lang >= NLANG)
		lang = LANG_TEXT;
	return lang == LANG_TEXT || lang == LANG_SHELL ? _(lang_names[lang]) : lang_names[lang];
}
const char *lang_id(int lang) { return lang >= 0 && lang < NLANG ? lang_ids[lang] : lang_ids[0]; }

int lang_by_id(const char *id)
{
	for (int i = 0; i < NLANG; i++)
		if (id && !strcmp(id, lang_ids[i]))
			return i;
	return -1;
}

int syn_has(int lang)
{
	return lang == LANG_C || lang == LANG_CPP || lang == LANG_PYTHON || lang == LANG_SHELL || lang == LANG_MAKE ||
	       lang == LANG_MARKDOWN;
}

int lang_detect(const char *path, const Text *t)
{
	const char *base = path ? strrchr(path, '/') : NULL;
	base = base ? base + 1 : path ? path : "";
	if (!strcmp(base, "Makefile") || !strcmp(base, "makefile") || !strcmp(base, "GNUmakefile"))
		return LANG_MAKE;
	const char *dot = strrchr(base, '.');
	if (dot && dot != base) {
		static const struct { const char *ext; int lang; } ext[] = {
		    {"c", LANG_C}, {"h", LANG_C}, {"cc", LANG_CPP}, {"cpp", LANG_CPP}, {"cxx", LANG_CPP}, {"hpp", LANG_CPP},
		    {"hh", LANG_CPP}, {"hxx", LANG_CPP}, {"C", LANG_CPP}, {"py", LANG_PYTHON}, {"pyw", LANG_PYTHON},
		    {"sh", LANG_SHELL}, {"bash", LANG_SHELL}, {"zsh", LANG_SHELL}, {"mk", LANG_MAKE}, {"mak", LANG_MAKE},
		    {"md", LANG_MARKDOWN}, {"markdown", LANG_MARKDOWN}, {"mdown", LANG_MARKDOWN}, {"html", LANG_HTML},
		    {"htm", LANG_HTML}, {"rs", LANG_RUST}, {"go", LANG_GO}, {"txt", LANG_TEXT}};
		for (size_t i = 0; i < sizeof ext / sizeof *ext; i++)
			if (!strcmp(dot + 1, ext[i].ext) || (ext[i].ext[0] != 'C' && !strcasecmp(dot + 1, ext[i].ext)))
				return ext[i].lang;
	}
	/* no telling name: its #! line */
	if (t && text_len(t) > 2 && text_at(t, 0) == '#' && text_at(t, 1) == '!') {
		char l[128];
		size_t n = 0, e = text_line_end(t, 0);
		for (size_t p = 2; p < e && n + 1 < sizeof l; p++)
			l[n++] = text_at(t, p);
		l[n] = 0;
		if (strstr(l, "python"))
			return LANG_PYTHON;
		if (strstr(l, "sh"))   /* (sh, bash, zsh, dash, ksh) */
			return LANG_SHELL;
		if (strstr(l, "make"))
			return LANG_MAKE;
	}
	return LANG_TEXT;
}

/* ---------- colouring a line ---------- */

typedef struct {
	SynRun *runs;
	int n, max;
} Out;

static void emit(Out *o, int at, int style)
{
	if (o->n && o->runs[o->n - 1].style == style)
		return;
	if (o->n && o->runs[o->n - 1].at == at) {   /* (an empty run before: replaced) */
		o->runs[o->n - 1].style = (unsigned char)style;
		if (o->n > 1 && o->runs[o->n - 2].style == style)
			o->n--;
		return;
	}
	if (o->n < o->max)
		o->runs[o->n++] = (SynRun){at, (unsigned char)style};
}

static int word_start(int c) { return c == '_' || isalpha(c) || c >= 0x80; }
static int word_in(int c) { return c == '_' || isalnum(c) || c >= 0x80; }

static int in_list(const char *w, int n, const char *const *list)
{
	for (; *list; list++)
		if ((int)strlen(*list) == n && !memcmp(*list, w, (size_t)n))
			return 1;
	return 0;
}

static const char *const c_kw[] = {
    "auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern", "for", "goto", "if",
    "inline", "register", "restrict", "return", "sizeof", "static", "struct", "switch", "typedef", "union", "volatile",
    "while", "_Alignas", "_Alignof", "_Atomic", "_Generic", "_Noreturn", "_Static_assert", "_Thread_local", "alignas",
    "alignof", "constexpr", "static_assert", "thread_local", "typeof", "typeof_unqual", NULL};
static const char *const cpp_kw[] = {
    "class", "namespace", "template", "typename", "public", "private", "protected", "virtual", "override", "final",
    "new", "delete", "this", "throw", "try", "catch", "using", "operator", "friend", "explicit", "mutable", "consteval",
    "constinit", "noexcept", "decltype", "static_cast", "dynamic_cast", "reinterpret_cast", "const_cast", "co_await",
    "co_return", "co_yield", "concept", "requires", "export", "import", "module", NULL};
static const char *const c_types[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "bool", "_Bool", "_Complex",
    "FILE", "va_list", "wchar_t", "char8_t", "char16_t", "char32_t", NULL};
static const char *const c_consts[] = {"NULL", "true", "false", "nullptr", "EOF", "stdin", "stdout", "stderr", NULL};

/* C and C++. states: 1 in a comment, 2 a preprocessor line going on (it ended in \), 3 both */
static int lex_c(const char *s, int n, int state, Out *o, int cpp)
{
	int i = 0, pp = state & 2;
	int base = pp ? SY_PREPROC : SY_TEXT;
	if (!pp) {   /* (a # first on the line: all of it the preprocessor's, but for its comments and strings) */
		int k = 0;
		while (k < n && (s[k] == ' ' || s[k] == '\t'))
			k++;
		if (k < n && s[k] == '#')
			pp = 2, base = SY_PREPROC;
	}
	emit(o, 0, base);
	if (state & 1) {
		emit(o, 0, SY_COMMENT);
		for (; i < n; i++)
			if (s[i] == '*' && i + 1 < n && s[i + 1] == '/') {
				i += 2;
				goto open;
			}
		return 1 | (pp && n && s[n - 1] == '\\' ? 2 : 0);
	}
open:
	emit(o, i, base);
	while (i < n) {
		char c = s[i];
		if (c == '/' && i + 1 < n && s[i + 1] == '/') {
			emit(o, i, SY_COMMENT);
			return pp && s[n - 1] == '\\' ? 2 : 0;
		}
		if (c == '/' && i + 1 < n && s[i + 1] == '*') {
			emit(o, i, SY_COMMENT);
			i += 2;
			for (; i < n; i++)
				if (s[i] == '*' && i + 1 < n && s[i + 1] == '/')
					break;
			if (i >= n)
				return 1 | (pp && n && s[n - 1] == '\\' ? 2 : 0);
			i += 2;
			emit(o, i, base);
			continue;
		}
		if (c == '"' || c == '\'') {
			emit(o, i, SY_STRING);
			for (i++; i < n && s[i] != c; i++)
				if (s[i] == '\\')
					i++;
			i = i < n ? i + 1 : n;
			emit(o, i, base);
			continue;
		}
		if (isdigit((unsigned char)c) || (c == '.' && i + 1 < n && isdigit((unsigned char)s[i + 1]))) {
			emit(o, i, base == SY_PREPROC ? SY_PREPROC : SY_NUMBER);
			while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '.' || s[i] == '\'' ||
			                 ((s[i] == '+' || s[i] == '-') && strchr("eEpP", s[i - 1]))))
				i++;
			emit(o, i, base);
			continue;
		}
		if (word_start((unsigned char)c)) {
			int a = i;
			while (i < n && word_in((unsigned char)s[i]))
				i++;
			if (base == SY_TEXT) {
				int l = i - a, st = SY_TEXT;
				if (in_list(s + a, l, c_kw) || (cpp && in_list(s + a, l, cpp_kw)))
					st = SY_KEYWORD;
				else if (in_list(s + a, l, c_types) || (l > 2 && s[i - 2] == '_' && s[i - 1] == 't'))
					st = SY_TYPE;
				else if (in_list(s + a, l, c_consts))
					st = SY_NUMBER;
				if (st != SY_TEXT) {
					emit(o, a, st);
					emit(o, i, base);
				}
			}
			continue;
		}
		i++;
	}
	return pp && n && s[n - 1] == '\\' ? 2 : 0;
}

static const char *const py_kw[] = {
    "False", "None", "True", "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del",
    "elif", "else", "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal",
    "not", "or", "pass", "raise", "return", "try", "while", "with", "yield", "match", "case", NULL};
static const char *const py_builtin[] = {
    "print", "len", "range", "int", "str", "float", "list", "dict", "set", "tuple", "bool", "bytes", "open", "self",
    "super", "isinstance", "enumerate", "zip", "map", "filter", "sorted", "min", "max", "sum", "abs", "input",
    "object", "type", "Exception", "cls", NULL};

/* Python. states: 1 in ''' , 2 in """ */
static int lex_py(const char *s, int n, int state, Out *o)
{
	int i = 0;
	emit(o, 0, SY_TEXT);
	if (state) {
		char q = state == 1 ? '\'' : '"';
		emit(o, 0, SY_STRING);
		for (; i < n; i++) {
			if (s[i] == '\\') {
				i++;
				continue;
			}
			if (s[i] == q && i + 2 < n && s[i + 1] == q && s[i + 2] == q) {
				i += 3;
				break;
			}
		}
		if (i >= n && !(i == n && n >= 3 && s[n - 1] == q && s[n - 2] == q && s[n - 3] == q))
			return state;
		emit(o, i, SY_TEXT);
	}
	while (i < n) {
		char c = s[i];
		if (c == '#') {
			emit(o, i, SY_COMMENT);
			return 0;
		}
		/* strings, with their prefixes (r, b, f, u and two of them) */
		int pre = 0;
		while (pre < 2 && i + pre < n && strchr("rRbBfFuU", s[i + pre]) &&
		       (i == 0 || !word_in((unsigned char)s[i - 1])))
			pre++;
		if (i + pre < n && (s[i + pre] == '"' || s[i + pre] == '\'') && (pre == 0 || !word_in((unsigned char)s[i - 1]))) {
			char q = s[i + pre];
			emit(o, i, SY_STRING);
			i += pre;
			if (i + 2 < n && s[i + 1] == q && s[i + 2] == q) {   /* (three: it may go on for lines) */
				for (i += 3; i < n; i++) {
					if (s[i] == '\\') {
						i++;
						continue;
					}
					if (s[i] == q && i + 2 < n && s[i + 1] == q && s[i + 2] == q)
						break;
				}
				if (i >= n)
					return q == '\'' ? 1 : 2;
				i += 3;
			} else {
				for (i++; i < n && s[i] != q; i++)
					if (s[i] == '\\')
						i++;
				i = i < n ? i + 1 : n;
			}
			emit(o, i, SY_TEXT);
			continue;
		}
		if (c == '@' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {   /* (a decorator) */
			emit(o, i, SY_PREPROC);
			for (i++; i < n && (word_in((unsigned char)s[i]) || s[i] == '.'); i++)
				;
			emit(o, i, SY_TEXT);
			continue;
		}
		if (isdigit((unsigned char)c)) {
			emit(o, i, SY_NUMBER);
			while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '.' || s[i] == '_'))
				i++;
			emit(o, i, SY_TEXT);
			continue;
		}
		if (word_start((unsigned char)c)) {
			int a = i;
			while (i < n && word_in((unsigned char)s[i]))
				i++;
			int st = in_list(s + a, i - a, py_kw) ? SY_KEYWORD : in_list(s + a, i - a, py_builtin) ? SY_TYPE : SY_TEXT;
			if (st != SY_TEXT) {
				emit(o, a, st);
				emit(o, i, SY_TEXT);
			}
			continue;
		}
		i++;
	}
	return 0;
}

static const char *const sh_kw[] = {
    "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done", "case", "esac", "in", "function",
    "select", "time", "return", "local", "export", "readonly", "declare", "break", "continue", "exit", "shift", "trap",
    "source", "unset", NULL};
static const char *const sh_builtin[] = {
    "echo", "printf", "cd", "read", "test", "eval", "exec", "set", "true", "false", "pwd", "wait", "kill", NULL};

/* a $name, ${...} or $(: how long (0: not one) */
static int sh_var(const char *s, int n, int i)
{
	if (s[i] != '$' || i + 1 >= n)
		return 0;
	char c = s[i + 1];
	if (c == '{') {
		int k = i + 2;
		while (k < n && s[k] != '}')
			k++;
		return (k < n ? k + 1 : n) - i;
	}
	if (c == '(')
		return 2;
	if (strchr("@*#?$!-0123456789", c))
		return 2;
	if (word_start((unsigned char)c)) {
		int k = i + 1;
		while (k < n && word_in((unsigned char)s[k]))
			k++;
		return k - i;
	}
	return 0;
}

/* shell scripts. states: 1 in '...', 2 in "..." (both may go on for lines) */
static int lex_sh(const char *s, int n, int state, Out *o)
{
	int i = 0;
	emit(o, 0, SY_TEXT);
	char q = state == 1 ? '\'' : state == 2 ? '"' : 0;
	for (;;) {
		if (q) {   /* (in a string: to its end, the $ in "..." coloured) */
			emit(o, i, SY_STRING);
			for (; i < n && s[i] != q; i++) {
				if (q == '"' && s[i] == '\\') {
					i++;
					continue;
				}
				int v = q == '"' ? sh_var(s, n, i) : 0;
				if (v) {
					emit(o, i, SY_VAR);
					i += v - 1;
					emit(o, i + 1, SY_STRING);
				}
			}
			if (i >= n)
				return q == '\'' ? 1 : 2;
			i++;
			q = 0;
			emit(o, i, SY_TEXT);
		}
		if (i >= n)
			return 0;
		char c = s[i];
		if (c == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == ';')) {
			emit(o, i, SY_COMMENT);
			return 0;
		}
		if (c == '\\') {
			i += 2;
			continue;
		}
		if (c == '\'' || c == '"') {
			q = c;
			emit(o, i, SY_STRING);
			i++;
			continue;
		}
		int v = sh_var(s, n, i);
		if (v) {
			emit(o, i, SY_VAR);
			i += v;
			emit(o, i, SY_TEXT);
			continue;
		}
		if (word_start((unsigned char)c) && (i == 0 || !word_in((unsigned char)s[i - 1]))) {
			int a = i;
			while (i < n && (word_in((unsigned char)s[i]) || s[i] == '-'))
				i++;
			int st = in_list(s + a, i - a, sh_kw) ? SY_KEYWORD : in_list(s + a, i - a, sh_builtin) ? SY_TYPE : SY_TEXT;
			if (st != SY_TEXT) {
				emit(o, a, st);
				emit(o, i, SY_TEXT);
			}
			continue;
		}
		if (isdigit((unsigned char)c) && (i == 0 || !word_in((unsigned char)s[i - 1]))) {
			int a = i;
			while (i < n && isdigit((unsigned char)s[i]))
				i++;
			if (i >= n || !word_in((unsigned char)s[i])) {
				emit(o, a, SY_NUMBER);
				emit(o, i, SY_TEXT);
			}
			continue;
		}
		i++;
	}
}

static const char *const mk_kw[] = {
    "include", "-include", "sinclude", "ifeq", "ifneq", "ifdef", "ifndef", "else", "endif", "define", "endef",
    "export", "unexport", "override", "vpath", "private", NULL};

/* a Makefile's $(VAR), ${VAR}, $@ and its kind: how long (0: not one) */
static int mk_var(const char *s, int n, int i)
{
	if (s[i] != '$' || i + 1 >= n)
		return 0;
	char c = s[i + 1];
	if (c == '(' || c == '{') {
		char close = c == '(' ? ')' : '}';
		int depth = 0, k = i + 1;
		for (; k < n; k++) {
			if (s[k] == c)
				depth++;
			else if (s[k] == close && --depth == 0)
				break;
		}
		return (k < n ? k + 1 : n) - i;
	}
	return 2;   /* ($@, $<, $^, $*, $$: two characters) */
}

static int lex_make(const char *s, int n, Out *o)
{
	int i = 0;
	emit(o, 0, SY_TEXT);
	int recipe = n && s[0] == '\t';
	if (!recipe) {
		int k = 0;
		while (k < n && (s[k] == ' '))
			k++;
		int a = k;
		while (k < n && !strchr(" \t:=#", s[k]))
			k++;
		if (k > a && in_list(s + a, k - a, mk_kw)) {   /* (a directive) */
			emit(o, a, SY_KEYWORD);
			emit(o, k, SY_TEXT);
			i = k;
		} else {
			/* NAME = ..., NAME := ...: the name; a target: up to its colon */
			int e = a;
			while (e < n && s[e] != '#' && s[e] != '=' && s[e] != ':')
				e++;
			if (e < n && (s[e] == '=' || (s[e] != '#' && e + 1 < n && (s[e + 1] == '=' || (s[e + 1] == ':' && e + 2 < n && s[e + 2] == '='))) ||
			              (e > a && strchr("+?!", s[e - 1]) && s[e] == '='))) {
				int ne = e;
				while (ne > a && strchr(" +?!:", s[ne - 1]))
					ne--;
				emit(o, a, SY_VAR);
				emit(o, ne, SY_TEXT);
				i = e;
			} else if (e < n && s[e] == ':' && e > a) {
				emit(o, a, SY_TARGET);
				emit(o, e, SY_TEXT);
				i = e;
			}
		}
	}
	while (i < n) {
		if (s[i] == '#' && (i == 0 || s[i - 1] != '\\')) {
			emit(o, i, SY_COMMENT);
			return 0;
		}
		int v = mk_var(s, n, i);
		if (v) {
			emit(o, i, SY_VAR);
			i += v;
			emit(o, i, SY_TEXT);
			continue;
		}
		i++;
	}
	return 0;
}

/* Markdown, inline: `code`, **strong**, *emphasis*, [links](where), <http://...> */
static void md_inline(const char *s, int n, int i, int base, Out *o)
{
	emit(o, i, base);
	while (i < n) {
		char c = s[i];
		if (c == '\\' && i + 1 < n) {
			i += 2;
			continue;
		}
		if (c == '`') {
			int ticks = 0;
			while (i + ticks < n && s[i + ticks] == '`')
				ticks++;
			int k = i + ticks;
			for (; k < n; k++) {
				int t = 0;
				while (k + t < n && s[k + t] == '`')
					t++;
				if (t == ticks)
					break;
				if (t)
					k += t - 1;
			}
			if (k < n) {
				emit(o, i, SY_CODE);
				i = k + ticks;
				emit(o, i, base);
				continue;
			}
			i += ticks;
			continue;
		}
		if ((c == '*' || c == '_') && i + 1 < n) {
			int two = s[i + 1] == c;
			int k = i + 1 + two;
			if (k < n && s[k] != ' ' && (c == '*' || i == 0 || !word_in((unsigned char)s[i - 1]))) {
				for (; k < n; k++) {
					if (s[k] == '\\') {
						k++;
						continue;
					}
					if (s[k] == c && (!two || (k + 1 < n && s[k + 1] == c)) && s[k - 1] != ' ' &&
					    (c == '*' || k + 1 + two >= n || !word_in((unsigned char)s[k + 1 + two])))
						break;
				}
				if (k < n) {
					emit(o, i, two ? SY_STRONG : SY_EMPH);
					i = k + 1 + two;
					emit(o, i, base);
					continue;
				}
			}
		}
		if (c == '[') {
			int k = i + 1, depth = 1;
			for (; k < n && depth; k++)
				depth += s[k] == '[' ? 1 : s[k] == ']' ? -1 : 0;
			if (!depth && k < n && (s[k] == '(' || s[k] == '[')) {
				char close = s[k] == '(' ? ')' : ']';
				int e = k + 1;
				while (e < n && s[e] != close)
					e++;
				if (e < n) {
					emit(o, i, SY_LINK);
					emit(o, k, SY_URL);
					i = e + 1;
					emit(o, i, base);
					continue;
				}
			}
		}
		if (c == '<' && i + 1 < n && (!strncmp(s + i + 1, "http", 4) || !strncmp(s + i + 1, "mailto:", 7))) {
			int e = i + 1;
			while (e < n && s[e] != '>' && s[e] != ' ')
				e++;
			if (e < n && s[e] == '>') {
				emit(o, i, SY_URL);
				i = e + 1;
				emit(o, i, base);
				continue;
			}
		}
		if (c == '<' && i + 3 < n && !strncmp(s + i, "<!--", 4)) {
			emit(o, i, SY_COMMENT);
			const char *e = memmem(s + i + 4, (size_t)(n - i - 4), "-->", 3);
			if (!e)
				return;   /* (the caller sees the comment open) */
			i = (int)(e - s) + 3;
			emit(o, i, base);
			continue;
		}
		i++;
	}
}

/* Markdown. states: 1 in a fenced code block (```), 2 in an HTML comment */
static int lex_md(const char *s, int n, int state, Out *o)
{
	int k = 0;
	while (k < n && k < 4 && s[k] == ' ')
		k++;
	int fence = k < 4 && k + 2 < n && ((s[k] == '`' && s[k + 1] == '`' && s[k + 2] == '`') ||
	                                   (s[k] == '~' && s[k + 1] == '~' && s[k + 2] == '~'));
	if (state == 1) {
		emit(o, 0, SY_CODE);
		return fence ? 0 : 1;
	}
	if (state == 2) {
		emit(o, 0, SY_COMMENT);
		const char *e = memmem(s, (size_t)n, "-->", 3);
		if (!e)
			return 2;
		md_inline(s, n, (int)(e - s) + 3, SY_TEXT, o);
		goto comment_open;
	}
	if (fence) {
		emit(o, 0, SY_CODE);
		return 1;
	}
	if (k < n && s[k] == '#') {   /* (a heading: # to ######, then a space) */
		int h = k;
		while (h < n && s[h] == '#')
			h++;
		if (h - k <= 6 && (h == n || s[h] == ' ' || s[h] == '\t')) {
			emit(o, 0, SY_HEADING);
			return 0;
		}
	}
	if (k < n && s[k] == '>') {
		md_inline(s, n, 0, SY_QUOTE, o);
		goto comment_open;
	}
	{   /* (a rule: three or more of - * _, nothing else but spaces) */
		int cnt = 0, other = 0;
		char r = k < n ? s[k] : 0;
		for (int j = k; j < n; j++)
			if (s[j] == r && strchr("-*_", r))
				cnt++;
			else if (s[j] != ' ')
				other = 1;
		if (cnt >= 3 && !other) {
			emit(o, 0, SY_NUMBER);
			return 0;
		}
	}
	/* a list's marker: - * + or 1. 1) */
	int j = 0;
	while (j < n && (s[j] == ' ' || s[j] == '\t'))
		j++;
	int m = j;
	if (m < n && strchr("-*+", s[m]) && m + 1 < n && s[m + 1] == ' ')
		m++;
	else {
		while (m < n && isdigit((unsigned char)s[m]))
			m++;
		if (m > j && m < n && (s[m] == '.' || s[m] == ')') && m + 1 < n && s[m + 1] == ' ')
			m++;
		else
			m = j;
	}
	emit(o, 0, SY_TEXT);
	if (m > j) {
		emit(o, j, SY_NUMBER);
		emit(o, m, SY_TEXT);
	}
	md_inline(s, n, m, SY_TEXT, o);
comment_open:
	/* (a comment opened and not closed on this line: the next goes on in it) */
	if (o->n && o->runs[o->n - 1].style == SY_COMMENT && !memmem(s + o->runs[o->n - 1].at, (size_t)(n - o->runs[o->n - 1].at), "-->", 3))
		return 2;
	return 0;
}

int syn_line(int lang, const char *s, int n, int state, SynRun *runs, int max, int *nruns)
{
	Out o = {runs, 0, max};
	int end = 0;
	switch (lang) {
	case LANG_C: end = lex_c(s, n, state, &o, 0); break;
	case LANG_CPP: end = lex_c(s, n, state, &o, 1); break;
	case LANG_PYTHON: end = lex_py(s, n, state, &o); break;
	case LANG_SHELL: end = lex_sh(s, n, state, &o); break;
	case LANG_MAKE: end = lex_make(s, n, &o); break;
	case LANG_MARKDOWN: end = lex_md(s, n, state, &o); break;
	default: emit(&o, 0, SY_TEXT);
	}
	if (!o.n && max > 0)
		runs[o.n++] = (SynRun){0, SY_TEXT};
	*nruns = o.n;
	return end;
}

/* the colours: Geany's and Scintilla's own, in Windows 2000's darker shades */
void syn_style(int style, RGB *c, int *bold, int *italic)
{
	*bold = *italic = 0;
	switch (style) {
	case SY_KEYWORD: *c = (RGB){0, 0, 127}; *bold = 1; break;
	case SY_TYPE: *c = (RGB){0, 0, 127}; break;
	case SY_STRING: *c = (RGB){127, 0, 0}; break;
	case SY_COMMENT: *c = (RGB){0, 127, 0}; *italic = 1; break;
	case SY_PREPROC: *c = (RGB){127, 0, 127}; break;
	case SY_NUMBER: *c = (RGB){127, 79, 0}; break;
	case SY_VAR: *c = (RGB){0, 112, 112}; break;
	case SY_TARGET: *c = (RGB){0, 0, 0}; *bold = 1; break;
	case SY_HEADING: *c = (RGB){0, 0, 127}; *bold = 1; break;
	case SY_STRONG: *c = (RGB){0, 0, 0}; *bold = 1; break;
	case SY_EMPH: *c = (RGB){0, 0, 0}; *italic = 1; break;
	case SY_CODE: *c = (RGB){127, 0, 127}; break;
	case SY_LINK: *c = (RGB){0, 0, 192}; break;
	case SY_URL: *c = (RGB){0, 112, 112}; break;
	case SY_QUOTE: *c = (RGB){0, 127, 0}; *italic = 1; break;
	default: *c = (RGB){0, 0, 0};
	}
}

/* ---------- symbols ---------- */

static void sym_add(Sym **out, int *n, int *cap, int line, int kind, int level, const char *name, int len)
{
	if (*n >= 4096)
		return;
	if (*n == *cap) {
		int c = *cap ? *cap * 2 : 64;
		Sym *s = realloc(*out, sizeof *s * (size_t)c);
		if (!s)
			return;
		*out = s, *cap = c;
	}
	Sym *s = &(*out)[(*n)++];
	s->line = line, s->kind = kind, s->level = level;
	if (len > (int)sizeof s->name - 1)
		len = (int)sizeof s->name - 1;
	memcpy(s->name, name, (size_t)len);
	s->name[len] = 0;
}

/* C and C++: at the outermost level, a name, its ( ... ), then a { : a function; struct, union, enum, class
   NAME { : a type; #define NAME: a macro. Comments, strings and other preprocessor lines skipped */
static void syms_c(const char *s, size_t n, int cpp, Sym **out, int *cnt, int *cap)
{
	int depth = 0, line = 0, paren = 0, cand_line = -1, after_paren = 0, type_next = 0, type_line = 0;
	char cand[96] = "", last[96] = "", type_name[96] = "";
	int bol = 1;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == '\n') {
			line++, bol = 1;
			continue;
		}
		if (bol && (c == ' ' || c == '\t'))
			continue;
		if (bol && c == '#') {   /* (a preprocessor line: #define NAME noted; the rest, and its \ lines, skipped) */
			size_t k = i + 1;
			while (k < n && (s[k] == ' ' || s[k] == '\t'))
				k++;
			if (depth == 0 && n - k > 6 && !strncmp(s + k, "define", 6) && (s[k + 6] == ' ' || s[k + 6] == '\t')) {
				k += 7;
				while (k < n && (s[k] == ' ' || s[k] == '\t'))
					k++;
				size_t a = k;
				while (k < n && word_in((unsigned char)s[k]))
					k++;
				if (k > a)
					sym_add(out, cnt, cap, line, SYM_MACRO, 0, s + a, (int)(k - a));
			}
			for (; i < n && s[i] != '\n'; i++)
				if (s[i] == '\\' && i + 1 < n && s[i + 1] == '\n')
					i++, line++;
			i--;
			continue;
		}
		bol = 0;
		if (c == '/' && i + 1 < n && s[i + 1] == '/') {
			while (i + 1 < n && s[i + 1] != '\n')
				i++;
			continue;
		}
		if (c == '/' && i + 1 < n && s[i + 1] == '*') {
			for (i += 2; i + 1 < n && !(s[i] == '*' && s[i + 1] == '/'); i++)
				line += s[i] == '\n';
			i++;
			continue;
		}
		if (c == '"' || c == '\'') {
			for (i++; i < n && s[i] != c && s[i] != '\n'; i++)
				if (s[i] == '\\')
					i++;
			continue;
		}
		if (word_start((unsigned char)c)) {
			size_t a = i;
			while (i + 1 < n && (word_in((unsigned char)s[i + 1]) || (cpp && s[i + 1] == ':' && i + 2 < n && s[i + 2] == ':') ||
			                     (cpp && s[i] == ':' && s[i + 1] == ':')))
				i++;
			int l = (int)(i - a + 1);
			if (l > 95)
				l = 95;
			if (depth == 0 && paren == 0) {
				memcpy(last, s + a, (size_t)l);
				last[l] = 0;
				if (type_next == 1) {
					snprintf(type_name, sizeof type_name, "%s", last);
					type_line = line, type_next = 2;
				}
				if (!strcmp(last, "struct") || !strcmp(last, "union") || !strcmp(last, "enum") ||
				    (cpp && !strcmp(last, "class")) || (cpp && !strcmp(last, "namespace")))
					type_next = 1;
				after_paren = 0;
			}
			continue;
		}
		if (depth == 0) {
			if (c == '(') {
				if (paren++ == 0 && *last && !after_paren) {
					snprintf(cand, sizeof cand, "%s", last);
					cand_line = line;
				}
			} else if (c == ')' && paren > 0) {
				if (--paren == 0 && cand_line >= 0)
					after_paren = 1;
			} else if (c == ';') {
				cand_line = -1, after_paren = 0, type_next = 0, *last = 0;
			} else if (c == '{') {
				if (after_paren && cand_line >= 0 && paren == 0)
					sym_add(out, cnt, cap, cand_line, SYM_FUNCTION, 0, cand, (int)strlen(cand));
				else if (type_next == 2)
					sym_add(out, cnt, cap, type_line, SYM_TYPE, 0, type_name, (int)strlen(type_name));
				cand_line = -1, after_paren = 0, type_next = 0, *last = 0;
				depth++;
			} else if (c == '=' || c == ',')
				type_next = type_next == 2 ? 0 : type_next;
			continue;
		}
		if (c == '{')
			depth++;
		else if (c == '}' && depth > 0)
			depth--;
		/* (inside a namespace or a class, C++'s functions are one level in: those at depth 1 are found too) */
	}
}

/* a line at a time: Python's def and class (indented ones under their class), shell functions, Makefile targets,
   Markdown's headings */
static void syms_lines(int lang, const char *s, size_t n, Sym **out, int *cnt, int *cap)
{
	int line = 0, in_block = 0, py_state = 0;
	int cls_indent[16], ncls = 0;
	for (size_t a = 0; a <= n; line++) {
		size_t e = a;
		while (e < n && s[e] != '\n')
			e++;
		const char *l = s + a;
		int len = (int)(e - a), k = 0;
		while (k < len && (l[k] == ' ' || l[k] == '\t'))
			k++;
		if (lang == LANG_PYTHON) {
			if (!py_state && (len - k > 4 && (!strncmp(l + k, "def ", 4) || !strncmp(l + k, "class ", 6) ||
			                                  !strncmp(l + k, "async def ", 10)))) {
				int indent = k;
				while (ncls && cls_indent[ncls - 1] >= indent)
					ncls--;
				int is_class = !strncmp(l + k, "class ", 6);
				int p = k + (is_class ? 6 : !strncmp(l + k, "async ", 6) ? 10 : 4);
				while (p < len && l[p] == ' ')
					p++;
				int q = p;
				while (q < len && word_in((unsigned char)l[q]))
					q++;
				if (q > p)
					sym_add(out, cnt, cap, line, is_class ? SYM_TYPE : SYM_FUNCTION, ncls, l + p, q - p);
				if (is_class && ncls < 16)
					cls_indent[ncls++] = indent;
			}
			/* (triple-quoted strings: their lines skipped) */
			SynRun r[64];
			int nr;
			py_state = syn_line(LANG_PYTHON, l, len, py_state, r, 64, &nr);
		} else if (lang == LANG_SHELL) {
			int p = k;
			if (len - p > 9 && !strncmp(l + p, "function ", 9))
				p += 9;
			while (p < len && l[p] == ' ')
				p++;
			int q = p;
			while (q < len && (word_in((unsigned char)l[q]) || l[q] == '-' || l[q] == '.' || l[q] == ':'))
				q++;
			int r = q;
			while (r < len && l[r] == ' ')
				r++;
			if (q > p && ((r + 1 < len && l[r] == '(' && l[r + 1] == ')') || (p > k && (r >= len || l[r] == '{'))))
				sym_add(out, cnt, cap, line, SYM_FUNCTION, 0, l + p, q - p);
		} else if (lang == LANG_MAKE) {
			if (len && l[0] != '\t' && l[0] != '#' && l[0] != '.' && l[0] != ' ') {
				int q = 0;
				while (q < len && l[q] != ':' && l[q] != '=' && l[q] != '#')
					q++;
				if (q < len && l[q] == ':' && (q + 1 >= len || l[q + 1] != '=') && q > 0 && memchr(l, '$', (size_t)q) == NULL) {
					int r = q;
					while (r > 0 && l[r - 1] == ' ')
						r--;
					sym_add(out, cnt, cap, line, SYM_TARGET, 0, l, r);
				}
			}
		} else if (lang == LANG_MARKDOWN) {
			if (k < 4 && len - k >= 3 && (!strncmp(l + k, "```", 3) || !strncmp(l + k, "~~~", 3)))
				in_block = !in_block;
			else if (!in_block && k < 4 && k < len && l[k] == '#') {
				int h = k;
				while (h < len && l[h] == '#')
					h++;
				if (h - k <= 6 && (h == len || l[h] == ' ')) {
					int p = h;
					while (p < len && l[p] == ' ')
						p++;
					int q = len;
					while (q > p && (l[q - 1] == '#' || l[q - 1] == ' '))
						q--;
					if (q > p)
						sym_add(out, cnt, cap, line, SYM_HEADING, h - k - 1, l + p, q - p);
				}
			}
		}
		a = e + 1;
	}
}

int syn_symbols(int lang, const Text *t, Sym **out)
{
	*out = NULL;
	int n = 0, cap = 0;
	size_t len = text_len(t);
	if (len > (size_t)16 << 20)   /* (a file this big: not read through for them) */
		return 0;
	char *s = text_get(t, 0, len);
	if (!s)
		return 0;
	if (lang == LANG_C || lang == LANG_CPP)
		syms_c(s, len, lang == LANG_CPP, out, &n, &cap);
	else if (lang == LANG_PYTHON || lang == LANG_SHELL || lang == LANG_MAKE || lang == LANG_MARKDOWN)
		syms_lines(lang, s, len, out, &n, &cap);
	free(s);
	return n;
}
