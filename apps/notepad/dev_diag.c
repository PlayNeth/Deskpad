/* Developer mode's problems: the compiler's messages (and other programs' that name a file and a line) read from what's
 * printed, listed in Problems, marked in the documents' margins and gone to. */
#define _GNU_SOURCE
#include "dev_internal.h"
#include "i18n.h"
#include "util.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------- the compiler's messages ---------- */

static int kind_of(const char *w, size_t n)
{
	static const struct { const char *w; int kind; } k[] = {
	    {"error", MARK_ERROR}, {"fatal error", MARK_ERROR}, {"erro", MARK_ERROR}, {"erro fatal", MARK_ERROR},
	    {"warning", MARK_WARNING}, {"aviso", MARK_WARNING}, {"note", MARK_NOTE}, {"nota", MARK_NOTE},
	    {"Error", MARK_ERROR}, {"Warning", MARK_WARNING}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (strlen(k[i].w) == n && !strncmp(k[i].w, w, n))
			return k[i].kind;
	return -1;
}

static int add_diag(Dev *dv, int pane, int out, const char *path, size_t pn, int line, int col, int kind, const char *msg)
{
	Diag *nd = realloc(dv->diags, sizeof *nd * (size_t)(dv->ndiags + 1));
	if (!nd)
		return -1;
	dv->diags = nd;
	char p[PATH_MAX], full[PATH_MAX];
	snprintf(p, sizeof p, "%.*s", (int)pn, path);
	if (p[0] != '/')
		snprintf(full, sizeof full, "%.2000s/%.2000s", dv->dir, p);
	else
		snprintf(full, sizeof full, "%s", p);
	char real[PATH_MAX];
	if (realpath(full, real))
		snprintf(full, sizeof full, "%s", real);
	Diag *d = &dv->diags[dv->ndiags];
	d->path = strdup(full);
	d->msg = strdup(msg ? msg : "");
	d->line = line > 0 ? line - 1 : 0, d->col = col, d->kind = kind, d->out = out, d->pane = pane;
	if (!d->path || !d->msg) {
		free(d->path);
		free(d->msg);
		return -1;
	}
	dv->nerr += kind == MARK_ERROR, dv->nwarn += kind == MARK_WARNING;
	return dv->ndiags++;
}

/* a line printed: a place in a file? GCC's and Clang's file:line:col: kind: message, a Makefile's file:line: ***,
   Python's File "x", line N (its error on a later line), the shell's file: line N: message, Rust's --> file:l:c */
void parse_line(Dev *dv, int pane, int idx)
{
	OLine *ol = &dv->out[pane].l[idx];
	const char *s = ol->s;
	size_t n = strlen(s);
	int di = -1;
	/* Python's: File "path", line N */
	const char *py = strstr(s, "File \"");
	if (py && py - s <= 4) {
		const char *q = strchr(py + 6, '"');
		const char *ln = q ? strstr(q, ", line ") : NULL;
		if (ln) {
			di = add_diag(dv, pane, idx, py + 6, (size_t)(q - py - 6), atoi(ln + 7), 0, MARK_NOTE, _("Traceback"));
			dv->py_diag = di, dv->py_last = 1;
			if (di >= 0)
				ol->diag = di;
			return;
		}
	}
	if (dv->py_diag >= 0 && n && s[0] != ' ') {   /* (the traceback's end: its error, on the last place) */
		const char *c = strchr(s, ':');
		size_t wl = c ? (size_t)(c - s) : n;
		int ok = wl > 0;
		for (size_t k = 0; k < wl; k++)
			ok &= s[k] == '_' || s[k] == '.' || (s[k] >= 'A' && s[k] <= 'Z') || (s[k] >= 'a' && s[k] <= 'z') || (s[k] >= '0' && s[k] <= '9');
		if (ok && (strstr(s, "Error") || strstr(s, "Exception") || strstr(s, "Warning") || strstr(s, "Interrupt"))) {
			Diag *d = &dv->diags[dv->py_diag];
			int was = d->kind;
			d->kind = strstr(s, "Warning") && !strstr(s, "Error") ? MARK_WARNING : MARK_ERROR;
			dv->nerr += d->kind == MARK_ERROR && was != MARK_ERROR;
			dv->nwarn += d->kind == MARK_WARNING && was != MARK_WARNING;
			free(d->msg);
			d->msg = strdup(s);
			if (!d->msg)
				d->msg = strdup("");
			ol->kind = d->kind == MARK_ERROR ? OL_ERROR : OL_WARNING;
			ol->diag = dv->py_diag;
			if (d->out < dv->out[pane].n && dv->out[pane].l[d->out].diag == dv->py_diag)
				dv->out[pane].l[d->out].kind = ol->kind;
			dv->py_diag = -1;
			return;
		}
	}
	/* Rust's: error[E0425]: message, then  --> file:line:col */
	if (!strncmp(s, "error", 5) || !strncmp(s, "warning", 7)) {
		const char *c = strstr(s, ": ");
		if (c) {
			dv->rust_kind = s[0] == 'e' ? MARK_ERROR + 1 : MARK_WARNING + 1;
			snprintf(dv->rust_msg, sizeof dv->rust_msg, "%s", c + 2);
		}
	}
	const char *arrow = strstr(s, "--> ");
	if (arrow && dv->rust_kind) {
		const char *f = arrow + 4, *c1 = strchr(f, ':');
		if (c1 && c1[1] >= '0' && c1[1] <= '9') {
			const char *c2 = strchr(c1 + 1, ':');
			di = add_diag(dv, pane, idx, f, (size_t)(c1 - f), atoi(c1 + 1), c2 ? atoi(c2 + 1) : 0, dv->rust_kind - 1, dv->rust_msg);
			if (di >= 0)
				ol->diag = di, ol->kind = dv->rust_kind - 1 == MARK_ERROR ? OL_ERROR : OL_WARNING;
			dv->rust_kind = 0;
			return;
		}
	}
	/* the shell's: path: line N: message (pt_BR: linha) */
	const char *sl = strstr(s, ": line ");
	size_t skip = 7;
	if (!sl)
		sl = strstr(s, ": linha "), skip = 8;
	if (sl && sl > s && sl[skip] >= '0' && sl[skip] <= '9') {
		const char *m = strchr(sl + skip, ':');
		di = add_diag(dv, pane, idx, s, (size_t)(sl - s), atoi(sl + skip), 0, MARK_ERROR, m ? m + 2 - (m[1] != ' ') : "");
		if (di >= 0)
			ol->diag = di, ol->kind = OL_ERROR;
		return;
	}
	/* GCC's and the like: path:line[:col]: kind: message */
	for (size_t i = 1; i + 1 < n; i++) {
		if (s[i] != ':' || s[i + 1] < '0' || s[i + 1] > '9' || s[0] == ' ')
			continue;
		size_t j = i + 1;
		int line = 0, col = 0;
		while (j < n && s[j] >= '0' && s[j] <= '9')
			line = line * 10 + (s[j++] - '0');
		if (j >= n || s[j] != ':')
			continue;
		j++;
		if (j < n && s[j] >= '0' && s[j] <= '9') {
			while (j < n && s[j] >= '0' && s[j] <= '9')
				col = col * 10 + (s[j++] - '0');
			if (j < n && s[j] == ':')
				j++;
		}
		while (j < n && s[j] == ' ')
			j++;
		int kind = -1;
		const char *msg = s + j;
		if (!strncmp(s + j, "***", 3))   /* (make's) */
			kind = MARK_ERROR, msg = s + j + 3 + (s[j + 3] == ' ');
		else {
			const char *c = strchr(s + j, ':');
			if (c) {
				kind = kind_of(s + j, (size_t)(c - s - j));
				msg = c + 1 + (c[1] == ' ');
			}
			if (kind < 0 && col) {   /* (no kind said, a column given: Go's and others' errors) */
				const char *dot = memrchr(s, '.', i);
				if (dot && !memchr(dot, '/', (size_t)(s + i - dot)) && !strncmp(dot, ".go", 3))
					kind = MARK_ERROR, msg = s + j;
			}
		}
		if (kind < 0)
			break;
		di = add_diag(dv, pane, idx, s, i, line, col, kind, msg);
		if (di >= 0)
			ol->diag = di, ol->kind = kind == MARK_ERROR ? OL_ERROR : kind == MARK_WARNING ? OL_WARNING : OL_PLAIN;
		return;
	}
}

void problems_fill(Dev *dv)
{
	char **rows = calloc((size_t)dv->ndiags + 1, sizeof *rows);
	const char **icons = calloc((size_t)dv->ndiags + 1, sizeof *icons);
	if (!rows || !icons) {
		free(rows);
		free(icons);
		return;
	}
	int n = 0;
	for (int i = 0; i < dv->ndiags; i++) {
		Diag *d = &dv->diags[i];
		char buf[1200];
		snprintf(buf, sizeof buf, "%.200s\t%d\t%.900s", path_name(d->path), d->line + 1, d->msg);
		rows[n] = strdup(buf);
		icons[n] = d->kind == MARK_ERROR ? "dialog-error" : d->kind == MARK_WARNING ? "dialog-warning" : "dialog-information";
		if (rows[n])
			n++;
	}
	ui_set_items(dv->problems, (const char *const *)rows, n);
	ui_set_item_icons(dv->problems, icons, n);
	dv->problems->value = -1;
	for (int i = 0; i < n; i++)
		free(rows[i]);
	free(rows);
	free(icons);
	/* the tab's name counts them */
	char label[64];
	int count = dv->nerr + dv->nwarn;
	if (count)
		snprintf(label, sizeof label, "%s (%d)", _("Problems"), count);
	else
		snprintf(label, sizeof label, "%s", _("Problems"));
	const char *labels[3] = {_("Compiler"), _("Run"), label};
	int v = dv->bottom->value;
	ui_set_items(dv->bottom, labels, 3);
	dv->bottom->value = v;
	ui_damage(dv->bottom);
}

/* each open document's marks: the problems in it */
Dev *marks_dev;
static void mark_doc(Doc *d, void *arg)
{
	(void)arg;
	Dev *dv = marks_dev;
	free(d->marks);
	d->marks = NULL, d->nmarks = 0;
	if (!*d->path)
		return;
	for (int i = 0; i < dv->ndiags; i++)
		if (!strcmp(dv->diags[i].path, d->path)) {
			Mark *m = realloc(d->marks, sizeof *m * (size_t)(d->nmarks + 1));
			if (!m)
				break;
			d->marks = m;
			d->marks[d->nmarks++] = (Mark){dv->diags[i].line, dv->diags[i].col, dv->diags[i].kind};
		}
}

void marks_update(Dev *dv)
{
	marks_dev = dv;
	np_each_doc(mark_doc, NULL);
	view_redraw(np_view(dv->uw));
}

void diags_clear(Dev *dv)
{
	for (int i = 0; i < dv->ndiags; i++) {
		free(dv->diags[i].path);
		free(dv->diags[i].msg);
	}
	free(dv->diags);
	dv->diags = NULL, dv->ndiags = 0, dv->diag_at = -1, dv->nerr = dv->nwarn = 0;
	dv->py_diag = -1, dv->py_last = 0, dv->rust_kind = 0;
}

void goto_diag(Dev *dv, int i)
{
	if (i < 0 || i >= dv->ndiags)
		return;
	Diag *d = &dv->diags[i];
	dv->diag_at = i;
	Out *o = &dv->out[d->pane];
	if (d->out >= o->n || o->l[d->out].diag != i) {   /* (its line moved: the oldest lines went) */
		d->out = o->n;
		for (int k = 0; k < o->n; k++)
			if (o->l[k].diag == i) {
				d->out = k;
				break;
			}
	}
	if (d->out < o->n) {
		o->sel = d->out;
		int v = out_vis(o);
		if (o->sel < o->bar.first || o->sel >= o->bar.first + v)
			o->bar.first = o->sel - v / 2 > 0 ? o->sel - v / 2 : 0;
		ui_damage(o->w);
	}
	dv->problems->value = i;
	ui_list_show(dv->problems, i);
	ui_damage(dv->problems);
	if (access(d->path, R_OK) == 0)
		np_goto(dv->uw, d->path, d->line, d->col);
	snprintf(dv->status, sizeof dv->status, "%s", d->msg);
	np_doc_changed(dv->uw);
}

void problem_activated(Widget *w)
{
	Dev *dv = dev_of(w->win);
	if (dv && w->value >= 0)
		goto_diag(dv, w->value);
}
