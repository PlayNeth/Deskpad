/* Notepad's session: the tabs kept between runs, with what wasn't saved in them ($XDG_STATE_HOME/deskpad/notepad). */
#define _GNU_SOURCE
#include "win_internal.h"
#include "config.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* ---------- the session: the tabs kept between runs ---------- */

static void state_dir(char *out, size_t n) { config_state_path(out, n, "notepad"); }

/* all of it written beside what was kept before, and only then put in its place: a full disk, or a crash as it's
   written, leaves the tabs kept last. 0 when they're kept */
int session_save(void)
{
	char dir[PATH_MAX], path[PATH_MAX + 32], next[PATH_MAX + 32], unsaved[1000] = {0};
	state_dir(dir, sizeof dir);
	if (config_make_dirs(dir, 0700, 0700))
		return -1;
	snprintf(next, sizeof next, "%.4000s/session.next", dir);
	Config *c = config_load("");
	int n = 0, wi = 0, bad = 0;
	for (Win *w = wins; w; w = w->next, wi++)
		for (Doc *d = w->docs; d; d = d->next, n++) {
			char sec[32];
			snprintf(sec, sizeof sec, "tab.%d", n);
			config_set_int(c, sec, "window", wi);
			config_set(c, sec, "path", d->path);
			config_set_int(c, sec, "number", d->number);
			config_set_int(c, sec, "caret", (int)d->caret);
			config_set_int(c, sec, "eol", d->eol);
			config_set_int(c, sec, "encoding", d->enc);
			config_set_bool(c, sec, "current", d == w->cur);
			config_set(c, sec, "language", d->lang_chosen ? lang_id(d->lang) : "");
			int un = text_modified(d->text) || !*d->path;
			config_set_bool(c, sec, "unsaved", un);
			if (un && (text_len(d->text) || *d->path)) {   /* (its text as it is: UTF-8, '\n' lines) */
				if (n >= 1000) {   /* (more than come back) */
					bad = 1;
					continue;
				}
				unsaved[n] = 1;
				snprintf(path, sizeof path, "%.4000s/%d.next", dir, n);
				FILE *f = fopen(path, "wb");
				char *s = text_get(d->text, 0, text_len(d->text));
				bad |= !f || !s || fwrite(s, 1, text_len(d->text), f) != text_len(d->text);
				if (f)
					bad |= fclose(f) != 0;
				free(s);
			}
		}
	config_set_int(c, "session", "tabs", n);
	bad |= config_save(c, next) != 0;
	config_free(c);
	for (int i = 0; i < 1000; i++) {
		char to[PATH_MAX + 32];
		snprintf(path, sizeof path, "%.4000s/%d.next", dir, i);
		snprintf(to, sizeof to, "%.4000s/%d.txt", dir, i);
		if (unsaved[i] && !bad)
			bad |= rename(path, to) != 0;
		else if (unsaved[i])
			unlink(path);
		else if (!bad && unlink(to) && i > n + 64)
			break;
	}
	snprintf(path, sizeof path, "%.4000s/session.conf", dir);
	if (bad || rename(next, path)) {
		unlink(next);
		return -1;
	}
	session_dirty = 0;
	return 0;
}

void session_restore(void)
{
	char dir[PATH_MAX], path[PATH_MAX + 32];
	state_dir(dir, sizeof dir);
	snprintf(path, sizeof path, "%.4000s/session.conf", dir);
	Config *c = config_load(path);
	int n = config_int(c, "session", "tabs", 0);
	Win *w = NULL;
	int at = -1;
	for (int i = 0; i < n && i < 1000; i++) {
		char sec[32];
		snprintf(sec, sizeof sec, "tab.%d", i);
		int wi = config_int(c, sec, "window", 0);
		if (!w || wi != at) {
			w = win_new();
			if (!w)
				break;
			at = wi;
			/* (the window's blank tab goes once one comes back) */
			Doc *blank = w->docs;
			w->docs = NULL, w->cur = NULL;
			view_set_doc(w->view, NULL);
			doc_free(blank);
		}
		Doc *d = doc_new();
		if (!d)
			continue;
		snprintf(d->path, sizeof d->path, "%s", config_get(c, sec, "path", ""));
		d->number = config_int(c, sec, "number", 1);
		d->eol = config_int(c, sec, "eol", EOL_LF);
		d->enc = config_int(c, sec, "encoding", ENC_UTF8);
		if (d->eol < 0 || d->eol > EOL_CR)
			d->eol = EOL_LF;
		if (d->enc < 0 || d->enc >= NENC)
			d->enc = ENC_UTF8;
		int unsaved = config_bool(c, sec, "unsaved", 0), ok = 0;
		if (unsaved) {
			char tp[PATH_MAX + 32];
			snprintf(tp, sizeof tp, "%.4000s/%d.txt", dir, i);
			FILE *f = fopen(tp, "rb");
			if (f) {
				fseek(f, 0, SEEK_END);
				long len = ftell(f);
				fseek(f, 0, SEEK_SET);
				char *s = len >= 0 ? malloc((size_t)len + 1) : NULL;
				if (s && fread(s, 1, (size_t)len, f) == (size_t)len) {
					text_set(d->text, s, (size_t)len);
					ok = 1;
				}
				free(s);
				fclose(f);
			}
			if (ok && (*d->path || text_len(d->text)))
				text_dirty(d->text);
			ok = ok || !*d->path;
		} else {
			char err[256];
			ok = file_read(d->path, d->text, &d->enc, &d->eol, err, sizeof err) == 0;
		}
		if (!ok) {
			doc_free(d);
			continue;
		}
		int chosen = lang_by_id(config_get(c, sec, "language", ""));
		d->lang = chosen >= 0 ? chosen : lang_detect(d->path, d->text);
		d->lang_chosen = chosen >= 0;
		int at_c = config_int(c, sec, "caret", 0);
		size_t caret = at_c > 0 ? (size_t)at_c : 0;
		if (caret > text_len(d->text))
			caret = text_len(d->text);
		while (caret > 0 && caret < text_len(d->text) && ((unsigned char)text_at(d->text, caret) & 0xc0) == 0x80)
			caret--;   /* (never inside a character) */
		d->caret = d->anchor = caret;
		doc_add(w, d, 0);
		if (config_bool(c, sec, "current", 0) || !w->cur)
			doc_show(w, d);
	}
	config_free(c);
	for (Win *x = wins; x; x = x->next)   /* (a window whose tabs couldn't come back: a blank one) */
		if (!x->docs)
			doc_show(x, doc_untitled(x));
}

void session_tick(void *arg)
{
	(void)arg;
	if (cfg.restore && wins && !quitting && session_dirty)
		session_save();   /* (kept every so often too, when something changed: a crash loses little) */
	ui_timer(30000, session_tick, NULL);
}
