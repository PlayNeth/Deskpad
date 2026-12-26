/* Notepad's windows. Each has its tabs (a file each, or Untitled), the text, and the status bar; one Notepad runs
 * them all: starting it again opens the files given as tabs of the window used last (or, given none, a new
 * window). As Windows 11's: when the last window closes, its tabs are kept, with what wasn't saved, and come back
 * next time (View > Reopen Tabs at Start); otherwise, and for a window closed while others stay, Notepad asks
 * whether to save each change. Developer mode (View, Ctrl+Shift+D: dev.c) adds a toolbar, the folder's files and the
 * file's symbols, and the compiler's output, as Geany has them. Settings: ~/.config/deskpad/notepad.conf; the tabs
 * kept: $XDG_STATE_HOME/deskpad/notepad. The documents are docs.c's, the tab strip and the status bar tabs.c's,
 * the menus and keys menus.c's, the tabs kept session.c's. */
#define _GNU_SOURCE
#include "win_internal.h"
#include "browse.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "proof.h"

#include <X11/Xatom.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MENU_H 20
#define TABS_H 27
#define STATUS_H 22

Win *wins, *last_used, *menu_win;
struct NotepadSettings cfg = {"DejaVu Sans Mono", 0, 0, 11, 100, 0, 1, 1, 0};
static BFont *text_font, *text_bold, *text_italic;
static Atom a_open;
static Window ipc;
int quitting;
int session_dirty = 1;   /* (something changed since the tabs were last kept) */

/* ---------- the font ---------- */

void font_reload(void)
{
	char pat[256];
	int px = cfg.size * 96 * cfg.zoom / 72 / 100;
	if (px < 4)
		px = 4;
	snprintf(pat, sizeof pat, "%s,DejaVu Sans Mono,Liberation Mono,Monospace:pixelsize=%d%s%s", cfg.family, px,
	         cfg.bold ? ":bold" : "", cfg.italic ? ":italic" : "");
	BFont *f = font_open(ui_display(), pat);
	if (!f)
		return;
	/* (developer mode's keywords and comments: the same font, bold and italic) */
	snprintf(pat, sizeof pat, "%s,DejaVu Sans Mono,Liberation Mono,Monospace:pixelsize=%d:bold%s", cfg.family, px,
	         cfg.italic ? ":italic" : "");
	BFont *fb = font_open(ui_display(), pat);
	snprintf(pat, sizeof pat, "%s,DejaVu Sans Mono,Liberation Mono,Monospace:pixelsize=%d%s:italic", cfg.family, px,
	         cfg.bold ? ":bold" : "");
	BFont *fi = font_open(ui_display(), pat);
	for (Win *w = wins; w; w = w->next) {
		view_set_font(w->view, f);
		view_set_styles(w->view, fb, fi);
	}
	if (text_font)
		font_close(text_font);
	if (text_bold)
		font_close(text_bold);
	if (text_italic)
		font_close(text_italic);
	text_font = f, text_bold = fb, text_italic = fi;
}

/* ---------- the window ---------- */

Win *win_of(UiWindow *uw)
{
	for (Win *w = wins; w; w = w->next)
		if (w->uw == uw)
			return w;
	return NULL;
}

void win_layout(UiWindow *uw)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	int W = uw->w, H = uw->h, sh = cfg.status ? STATUS_H : 0;
	w->menubar->x = 0, w->menubar->y = 0, w->menubar->w = W, w->menubar->h = MENU_H;
	int ex, ey, ew, eh;   /* (what developer mode's panels leave: all of it, without them) */
	dev_layout(w->dev, 0, MENU_H, W, H - MENU_H - sh, &ex, &ey, &ew, &eh);
	w->tabs->x = ex, w->tabs->y = ey, w->tabs->w = ew, w->tabs->h = TABS_H;
	view_layout(w->view, ex, ey + TABS_H, ew, eh - TABS_H);
	w->status->x = 0, w->status->y = H - sh, w->status->w = W, w->status->h = STATUS_H;
	w->status->hidden = !cfg.status;
}

static void title(Win *w)
{
	if (!w->cur)
		return;
	char name[300], t[400];
	doc_name(w->cur, name, sizeof name);
	snprintf(t, sizeof t, "%s%s - %s", text_modified(w->cur->text) ? "*" : "", name, _("Notepad"));
	ui_set_title(w->uw, t);
}

void win_update(Win *w)
{
	title(w);
	ui_damage(w->tabs);
	if (cfg.status)
		ui_damage(w->status);
}

static void view_changed(View *v)
{
	session_dirty = 1;
	for (Win *w = wins; w; w = w->next)
		if (w->view == v) {
			last_used = w;
			win_update(w);
			dev_text_changed(w->dev);
		}
}

void doc_show(Win *w, Doc *d)
{
	if (!d)
		return;
	w->cur = d;
	view_set_doc(w->view, d);
	view_select(w->view, d->anchor, d->caret);
	dev_doc_shown(w->dev);
	win_update(w);
	ui_redraw(w->uw);
}

/* ---------- Save changes? (Save, Don't Save, Cancel) ---------- */

static UiWindow *ask_win;
static void (*ask_cb)(int answer, void *arg);   /* 1 save, 0 don't, -1 cancel */
static void *ask_arg;

static void ask_answer(int a)
{
	void (*cb)(int, void *) = ask_cb;
	void *arg = ask_arg;
	ask_cb = NULL;
	if (ask_win)
		ui_close(ask_win);
	if (cb)
		cb(a, arg);
}

static void ask_save(Widget *w) { (void)w; ask_answer(1); }
static void ask_dont(Widget *w) { (void)w; ask_answer(0); }
static void ask_cancel(Widget *w) { (void)w; ask_answer(-1); }

static void ask_gone(UiWindow *uw)
{
	(void)uw;
	ask_win = NULL;
	if (ask_cb)   /* (closed with its own button: Cancel) */
		ask_answer(-1);
}

static void ask(Win *w, Doc *d, void (*cb)(int answer, void *arg), void *arg)
{
	if (ask_win) {   /* (one question at a time) */
		XRaiseWindow(ui_display(), ask_win->xwin);
		return;
	}
	char name[300], t[600];
	doc_name(d, name, sizeof name);
	snprintf(t, sizeof t, _("Do you want to save changes to %s?"), name);
	ask_cb = cb, ask_arg = arg;
	BFont *f = ui_font(0);
	int tw = font_width(f, t, -1), W = tw + 40 > 340 ? tw + 40 : 340;
	if (W > 640)
		W = 640;
	ask_win = ui_window(_("Notepad"), W, 110, 1);
	if (!ask_win)
		return;
	ask_win->on_destroy = ask_gone;
	Widget *l = ui_add(ask_win, UI_LABEL, 20, 18, W - 40, 34, t);
	(void)l;
	int bx = W - 3 * 81 - 10;
	Widget *s = ui_add(ask_win, UI_BUTTON, bx, 70, 75, 23, _("Save"));
	s->is_default = 1;
	s->on_change = ask_save;
	Widget *n = ui_add(ask_win, UI_BUTTON, bx + 81, 70, 75, 23, _("Don't Save"));
	n->on_change = ask_dont;
	Widget *c = ui_add(ask_win, UI_BUTTON, bx + 162, 70, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = ask_cancel;
	XSetTransientForHint(ui_display(), ask_win->xwin, w->uw->xwin);
	ui_show(ask_win);
}

/* ---------- closing ---------- */

static Win *closing_win;
static Doc *closing_doc;
int exiting;   /* (File > Exit: every window in turn) */

/* (a document going: nothing waiting on an answer still points at it) */
static void doc_forget(Doc *d)
{
	if (saving_doc == d)
		saving_doc = NULL, after_save = NULL;
	if (lossy.d == d)
		lossy.d = NULL;
	if (closing_doc == d)
		closing_doc = NULL;
	if (count_of == d)
		count_of = NULL;
	session_dirty = 1;
}

static void tab_remove(Win *w, Doc *d)
{
	Doc **p = &w->docs, *before = NULL;
	for (; *p && *p != d; p = &(*p)->next)
		before = *p;
	if (!*p)
		return;
	doc_forget(d);
	*p = d->next;
	if (w->cur == d) {
		Doc *next = d->next ? d->next : before;
		w->cur = NULL;
		view_set_doc(w->view, NULL);
		doc_free(d);
		if (!next)   /* (the last tab: an empty one in its place, as Windows 11) */
			next = doc_untitled(w);
		doc_show(w, next);
	} else {
		doc_free(d);
		win_update(w);
	}
}

static void tab_saved(int ok)
{
	if (ok && closing_win && closing_doc && closing_doc == saved_doc)   /* (not another, asked about since) */
		tab_remove(closing_win, closing_doc);
}

static void tab_answered(int a, void *arg)
{
	(void)arg;
	if (!closing_doc)
		return;
	if (a == 1)
		doc_save(closing_win, closing_doc, tab_saved);
	else if (a == 0)
		tab_remove(closing_win, closing_doc);
}

void tab_close(Win *w, Doc *d)
{
	if (!d)
		return;
	if (text_modified(d->text)) {
		if (ask_win) {   /* (one question at a time: its answer is for the document it named) */
			XRaiseWindow(ui_display(), ask_win->xwin);
			return;
		}
		doc_show(w, d);
		closing_win = w, closing_doc = d;
		ask(w, d, tab_answered, NULL);
		return;
	}
	tab_remove(w, d);
}

void win_destroy(Win *w)
{
	dialogs_forget(w->view);
	colors_forget(w->uw);
	proof_forget(w->uw);
	dev_free(w->dev);   /* (its program stopped, its dialogs closed) */
	w->dev = NULL;
	file_browse_close(w->uw);
	for (Win **p = &wins; *p; p = &(*p)->next)
		if (*p == w) {
			*p = w->next;
			break;
		}
	if (last_used == w)
		last_used = wins;
	view_set_doc(w->view, NULL);
	for (Doc *d = w->docs, *n; d; d = n) {
		n = d->next;
		doc_forget(d);
		doc_free(d);
	}
	if (saving_win == w)
		saving_win = NULL;
	if (closing_win == w)
		closing_win = NULL;
	if (menu_win == w)
		menu_win = NULL;
	UiWindow *uw = w->uw;
	view_free(w->view);   /* (its timers stopped before its widget goes) */
	free(w);
	ui_close(uw);
	if (!wins)
		ui_quit();
	else if (exiting)
		win_close(wins->uw);   /* (Exit: the next window, asked about in its turn) */
}

/* closing a window: each change asked about in turn (the last window, keeping its tabs: none) */
static void win_close_next(Win *w);

static void win_saved(int ok)
{
	if (ok && closing_win)
		win_close_next(closing_win);
	else
		exiting = 0;
}

static void win_answered(int a, void *arg)
{
	(void)arg;
	if (a < 0 || !closing_doc || !closing_win) {
		exiting = 0;   /* (Cancel: the rest stay open) */
		return;
	}
	if (a == 1) {
		doc_save(closing_win, closing_doc, win_saved);
		return;
	}
	closing_doc->dropped = 1;   /* (Don't Save: not asked again; still changed, should a Cancel come after it) */
	win_close_next(closing_win);
}

static void win_close_next(Win *w)
{
	if (ask_win) {
		exiting = 0;
		XRaiseWindow(ui_display(), ask_win->xwin);
		return;
	}
	for (Doc *d = w->docs; d; d = d->next)
		if (text_modified(d->text) && !d->dropped) {
			doc_show(w, d);
			closing_win = w, closing_doc = d;
			ask(w, d, win_answered, NULL);
			return;
		}
	win_destroy(w);
}

void win_close(UiWindow *uw)
{
	Win *w = win_of(uw);
	if (!w || ask_win)
		return;
	if (cfg.restore && !wins->next && !session_save()) {   /* (the last one: its tabs kept as they are) */
		win_destroy(w);
		return;
	}
	for (Doc *d = w->docs; d; d = d->next)
		d->dropped = 0;
	win_close_next(w);
}

void win_close_asked(UiWindow *uw)   /* (this one alone, though Exit was begun and given up before) */
{
	if (!ask_win)
		exiting = 0;
	win_close(uw);
}

static void win_gone(UiWindow *uw)   /* (destroyed by the toolkit: nothing left to do but forget it) */
{
	(void)uw;
}

/* ---------- settings ---------- */

static void load_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	snprintf(cfg.family, sizeof cfg.family, "%s", config_get(c, "notepad", "font", cfg.family));
	cfg.bold = config_bool(c, "notepad", "bold", cfg.bold);
	cfg.italic = config_bool(c, "notepad", "italic", cfg.italic);
	cfg.size = config_int(c, "notepad", "size", cfg.size);
	cfg.zoom = config_int(c, "notepad", "zoom", cfg.zoom);
	cfg.wrap = config_bool(c, "notepad", "word_wrap", cfg.wrap);
	cfg.status = config_bool(c, "notepad", "status_bar", cfg.status);
	cfg.restore = config_bool(c, "notepad", "reopen_tabs", cfg.restore);
	if (cfg.size < 4 || cfg.size > 200)
		cfg.size = 11;
	if (cfg.zoom < 10 || cfg.zoom > 500)
		cfg.zoom = 100;
	theme_load(c);
	cfg.proof = (config_bool(c, "notepad", "check_spelling", 0) ? PROOF_SPELL : 0) |
	            (config_bool(c, "notepad", "check_grammar", 0) ? PROOF_GRAMMAR : 0);
	config_free(c);
}

void win_save_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	config_set(c, "notepad", "font", cfg.family);
	config_set_bool(c, "notepad", "bold", cfg.bold);
	config_set_bool(c, "notepad", "italic", cfg.italic);
	config_set_int(c, "notepad", "size", cfg.size);
	config_set_int(c, "notepad", "zoom", cfg.zoom);
	config_set_bool(c, "notepad", "word_wrap", cfg.wrap);
	config_set_bool(c, "notepad", "status_bar", cfg.status);
	config_set_bool(c, "notepad", "reopen_tabs", cfg.restore);
	theme_save(c);
	config_set_bool(c, "notepad", "check_spelling", (cfg.proof & PROOF_SPELL) != 0);
	config_set_bool(c, "notepad", "check_grammar", (cfg.proof & PROOF_GRAMMAR) != 0);
	config_save(c, path);
	config_free(c);
}

/* ---------- one Notepad: files sent to the one running ---------- */

static int ipc_event(XEvent *e)
{
	if (clip_event(e) || dev_event(e))
		return 1;
	if (e->type != PropertyNotify || e->xproperty.window != ipc || e->xproperty.atom != a_open ||
	    e->xproperty.state != PropertyNewValue)
		return 0;
	Display *dpy = ui_display();
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *p = NULL;
	if (XGetWindowProperty(dpy, ipc, a_open, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n, &after, &p) != Success ||
	    !p)
		return 1;
	/* paths, each ending in a NUL; "\x01" alone: a new window */
	Win *w = last_used ? last_used : wins;
	for (unsigned long i = 0; i < n;) {
		const char *s = (const char *)p + i;
		size_t l = strnlen(s, n - i);
		if (!strcmp(s, "\x01"))
			w = win_new();
		else if (l && w)
			open_path(w, s);
		i += l + 1;
	}
	XFree(p);
	w = last_used ? last_used : w;   /* (a file open already: the window it's in) */
	if (w) {
		XMapRaised(dpy, w->uw->xwin);
		XEvent ev = {0};
		ev.xclient.type = ClientMessage;
		ev.xclient.window = w->uw->xwin;
		ev.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
		ev.xclient.format = 32;
		ev.xclient.data.l[0] = 2;
		XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
	}
	return 1;
}

/* the files (or a new window) to the Notepad running; 0 when there was one */
static int send_to_running(int argc, char **argv)
{
	Display *dpy = ui_display();
	Atom me = XInternAtom(dpy, "_DESKPAD_NOTEPAD", False);
	a_open = XInternAtom(dpy, "_DESKPAD_NOTEPAD_OPEN", False);
	Window owner = XGetSelectionOwner(dpy, me);
	if (owner == None) {
		XSetWindowAttributes a = {.event_mask = PropertyChangeMask};
		ipc = XCreateWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent, CWEventMask, &a);
		XSetSelectionOwner(dpy, me, ipc, CurrentTime);
		return -1;
	}
	char buf[65536];
	size_t n = 0;
	if (argc <= 1)
		buf[n++] = '\x01', buf[n++] = 0;
	for (int i = 1; i < argc; i++) {
		char real[PATH_MAX];
		path_whole(argv[i], real);
		size_t l = strlen(real) + 1;
		if (n + l > sizeof buf)
			break;
		memcpy(buf + n, real, l);
		n += l;
	}
	XChangeProperty(dpy, owner, a_open, XA_STRING, 8, PropModeAppend, (unsigned char *)buf, (int)n);
	XSync(dpy, False);
	return 0;
}

/* ---------- a window ---------- */

/* the menu bar: developer mode's has Compile before Help */
static void menus_set(Win *w)
{
	const char *const menus[] = {_("File"), _("Edit"), _("Format"), _("View"), _("Compile"), _("Help")};
	if (DEV_ON())
		ui_set_items(w->menubar, menus, 6);
	else {
		const char *const plain[] = {menus[0], menus[1], menus[2], menus[3], menus[5]};
		ui_set_items(w->menubar, plain, 5);
	}
}

Win *win_new(void)
{
	Win *w = calloc(1, sizeof *w);
	if (!w)
		return NULL;
	w->uw = ui_window(_("Notepad"), 720, 520, 0);
	if (!w->uw) {
		free(w);
		return NULL;
	}
	w->tab_hover = -1, w->tab_pressed = -3;
	w->next = wins;
	wins = w;
	last_used = w;
	ui_window_icon_named(w->uw, "accessories-text-editor");
	w->uw->on_close = win_close_asked;
	w->uw->on_resize = win_layout;
	w->uw->on_key = on_key;
	w->uw->on_destroy = win_gone;
	w->menubar = ui_add(w->uw, UI_MENUBAR, 0, 0, 0, 0, "");
	menus_set(w);
	w->menubar->on_change = menubar_clicked;
	w->tabs = ui_add(w->uw, UI_CUSTOM, 0, 0, 10, TABS_H, "");
	w->tabs->draw = draw_tabs;
	w->tabs->event = tabs_event;
	w->tabs->data = w;
	w->view = view_new(w->uw);
	view_on_menu(w->view, context_menu);
	view_on_change(w->view, view_changed);
	view_on_zoom(w->view, on_zoom);
	if (text_font) {
		view_set_font(w->view, text_font);
		view_set_styles(w->view, text_bold, text_italic);
	}
	view_set_wrap(w->view, cfg.wrap);
	w->status = ui_add(w->uw, UI_CUSTOM, 0, 0, 10, STATUS_H, "");
	w->status->draw = draw_status;
	w->status->data = w;
	w->dev = dev_new(w->uw);
	if (!w->dev) {
		view_free(w->view);
		wins = w->next;
		last_used = wins;
		ui_close(w->uw);
		free(w);
		return NULL;
	}
	dev_show(w->dev, DEV_ON());
	view_set_dev(w->view, DEV_ON());
	win_layout(w->uw);
	doc_show(w, doc_untitled(w));
	w->uw->focus = view_widget(w->view);
	ui_show(w->uw);
	return w;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-notepad");
	if (ui_init()) {
		fprintf(stderr, "deskpad-notepad: can't open the display\n");
		return 1;
	}
	if (send_to_running(argc, argv) == 0)
		return 0;
	load_settings();
	proof_start(cfg.proof, proof_news, proof_kept);
	dev_load_settings();
	clip_init(ui_display());
	ui_event_hook(ipc_event);
	font_reload();
	if (cfg.restore)
		session_restore();
	if (!wins)
		win_new();
	Win *w = last_used ? last_used : wins;
	for (int i = 1; i < argc; i++)
		open_path(w, argv[i]);
	ui_timer(30000, session_tick, NULL);
	ui_run();
	quitting = 1;
	clip_keep();
	return 0;
}

/* ---------- what developer mode asks of the windows ---------- */

void np_command(UiWindow *uw, int which)
{
	Win *w = win_of(uw);
	if (w)
		command(w, which == NPC_NEW ? M_NEW : which == NPC_OPEN ? M_OPEN : M_SAVE);
}

Doc *np_doc(UiWindow *uw)
{
	Win *w = win_of(uw);
	return w ? w->cur : NULL;
}

View *np_view(UiWindow *uw)
{
	Win *w = win_of(uw);
	return w ? w->view : NULL;
}

BFont *np_text_font(void) { return text_font; }

void np_open(UiWindow *uw, const char *path)
{
	Win *w = win_of(uw);
	if (w)
		open_path(w, path);
}

void np_goto(UiWindow *uw, const char *path, int line, int col)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	char real[PATH_MAX];
	if (!realpath(path, real))
		snprintf(real, sizeof real, "%s", path);
	if (!w->cur || strcmp(w->cur->path, real))
		open_path(w, real);
	for (Win *x = wins; x; x = x->next)   /* (in whichever window has it) */
		if (x->cur && !strcmp(x->cur->path, real)) {
			view_goto_line_col(x->view, line, col);
			x->uw->focus = view_widget(x->view);
			ui_redraw(x->uw);
			return;
		}
}

int np_is_open(const char *path)
{
	for (Win *w = wins; w; w = w->next)
		for (Doc *d = w->docs; d; d = d->next)
			if (!strcmp(d->path, path))
				return 1;
	return 0;
}

/* a file or folder renamed in Files: the tabs of it (or in it) follow */
void np_path_renamed(const char *from, const char *to)
{
	size_t fl = strlen(from);
	for (Win *w = wins; w; w = w->next) {
		int shown = 0;
		for (Doc *d = w->docs; d; d = d->next) {
			if (strncmp(d->path, from, fl) || (d->path[fl] && d->path[fl] != '/'))
				continue;
			char np[sizeof d->path];
			snprintf(np, sizeof np, "%.2000s%.2000s", to, d->path + fl);
			snprintf(d->path, sizeof d->path, "%s", np);
			shown |= w->cur == d;
			if (!d->lang_chosen) {
				d->lang = lang_detect(d->path, d->text);
				if (w->cur == d)
					view_recolor(w->view);
			}
		}
		if (shown)   /* (its language's box, and what it can be built with) */
			dev_doc_shown(w->dev);
		win_update(w);
	}
	session_dirty = 1;
}

static void (*save_then_cb)(int ok, void *arg);
static void *save_then_arg;

static void save_then_done(int ok)
{
	void (*cb)(int, void *) = save_then_cb;
	save_then_cb = NULL;
	if (cb)
		cb(ok, save_then_arg);
}

void np_save_then(UiWindow *uw, void (*cb)(int ok, void *arg), void *arg)
{
	Win *w = win_of(uw);
	if (!w || !w->cur)
		return;
	Doc *d = w->cur;
	if (*d->path) {   /* (the others changed in its folder: saved too, without asking: a Makefile builds them) */
		char dir[PATH_MAX], lost[64];
		snprintf(dir, sizeof dir, "%s", d->path);
		char *sl = strrchr(dir, '/');
		if (sl)
			sl[1] = 0;
		size_t dl = strlen(dir);
		for (Win *x = wins; x; x = x->next)
			for (Doc *o = x->docs; o; o = o->next)
				if (o != d && *o->path && text_modified(o->text) && !strncmp(o->path, dir, dl) &&
				    !strchr(o->path + dl, '/') && (o->lossy_ok == o->enc + 1 || !file_loses(o->text, o->enc, lost, sizeof lost)) &&
				    write_doc(o) == 0)
					win_update(x);
	}
	save_then_cb = cb, save_then_arg = arg;
	if (!*d->path || text_modified(d->text))
		doc_save(w, d, save_then_done);
	else
		save_then_done(1);
}

/* New from Template's: a tab for a file not made yet (made when it's saved) */
void np_new_doc(UiWindow *uw, const char *path, const char *text, int eol, int enc, int lang)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	Doc *d = doc_new();
	if (!d)
		return;
	snprintf(d->path, sizeof d->path, "%s", path);
	text_set(d->text, text, strlen(text));
	text_dirty(d->text);
	d->eol = eol, d->enc = enc, d->lang = lang;
	d->lang_chosen = lang != lang_detect(path, d->text);
	Doc *c = w->cur;
	doc_add(w, d, 1);
	if (c && !*c->path && !text_modified(c->text) && !text_len(c->text))   /* (the blank Untitled: replaced) */
		tab_close(w, c);
	doc_show(w, d);
	w->uw->focus = view_widget(w->view);
}

void np_each_doc(void (*fn)(Doc *d, void *arg), void *arg)
{
	for (Win *w = wins; w; w = w->next)
		for (Doc *d = w->docs; d; d = d->next)
			fn(d, arg);
}

void np_doc_changed(UiWindow *uw)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	win_update(w);
	view_redraw(w->view);
}

void np_relayout(UiWindow *uw)
{
	win_layout(uw);
	ui_redraw(uw);
}

/* View > Developer Mode: every window's */
void np_dev_toggle(void)
{
	int on = !DEV_ON();
	for (Win *w = wins; w; w = w->next) {
		dev_show(w->dev, on);
		view_set_dev(w->view, on);
		menus_set(w);
		win_layout(w->uw);
		if (on)
			dev_doc_shown(w->dev);
		else   /* (not in a panel that's gone) */
			w->uw->focus = view_widget(w->view);
		ui_redraw(w->uw);
	}
}
