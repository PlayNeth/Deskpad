/* deskpad-notes: Sticky Notes, as Windows 7's are: notes on the desktop, each in a colour, written in, moved by
 * its top strip, sized by its corner; + makes another, x deletes it. Kept between sessions (one file a note, in
 * $XDG_DATA_HOME/deskpad/notes), and brought back when the session starts while there are any. One program for
 * all of them: started again, it makes a new note in the one that's running. The text is Notepad's editor. */
#define _GNU_SOURCE
#include "clip.h"
#include "config.h"
#include "proof.h"
#include "i18n.h"
#include "ui.h"
#include "../notepad/notepad.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STRIP_H 20
#define FOOT_H 10
#define MAX_NOTES 64

static const struct { const char *name; RGB paper, strip; } colors[] = {
	{N_("Yellow"), {255, 247, 165}, {248, 230, 110}},
	{N_("Blue"), {205, 233, 255}, {165, 210, 248}},
	{N_("Green"), {205, 255, 196}, {160, 236, 150}},
	{N_("Pink"), {255, 205, 230}, {245, 165, 205}},
	{N_("Purple"), {225, 210, 255}, {200, 180, 248}},
	{N_("White"), {250, 250, 250}, {225, 225, 225}},
};
#define NCOLORS (int)(sizeof colors / sizeof *colors)

typedef struct {
	UiWindow *uw;
	View *view;
	Doc doc;
	Widget *strip, *foot;
	int id, color, dirty;
	int (*view_event)(Widget *w, XEvent *e);   /* (the editor's own: the note's right-click comes first) */
} Note;

static Note *notes[MAX_NOTES];
static char dir[PATH_MAX];
static BFont *font;
static Display *dpy;
static Atom a_me, a_new;
static Window owner_win;

/* ---------- where they're kept ---------- */

static void note_path(const Note *n, char *out, size_t sz)
{
	snprintf(out, sz, "%s/%d.note", dir, n->id);
}

/* "x y w h colour" then the text */
static void save(Note *n)
{
	if (!n->uw)
		return;
	int x = 0, y = 0;
	Window child;
	XTranslateCoordinates(dpy, n->uw->xwin, DefaultRootWindow(dpy), 0, 0, &x, &y, &child);
	char path[PATH_MAX + 16], tmp[PATH_MAX + 32];
	note_path(n, path, sizeof path);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	char *t = text_get(n->doc.text, 0, text_len(n->doc.text));
	FILE *f = t ? fopen(tmp, "w") : NULL;
	int ok = f && fprintf(f, "%d %d %d %d %d\n%s", x, y, n->uw->w, n->uw->h, n->color, t) > 0;
	free(t);
	ok = f && fclose(f) == 0 && ok && rename(tmp, path) == 0;   /* (all of it, or the old one kept) */
	static int told;
	if (!ok && !told) {   /* (said once, till it can be saved again: it's tried at each change) */
		char why[PATH_MAX + 300];
		snprintf(why, sizeof why, "%s\n\n%s", path, strerror(errno));
		ui_message(_("Sticky Notes"), why);
	}
	if (!ok && f)
		unlink(tmp);
	told = !ok, n->dirty = !ok;
}

static void save_later(void *arg)
{
	save(arg);
}

static void later(Note *n)
{
	ui_timer_cancel(save_later, n);
	ui_timer(800, save_later, n);
}

static void changed(View *v)
{
	for (int i = 0; i < MAX_NOTES; i++)
		if (notes[i] && notes[i]->view == v) {
			notes[i]->dirty = 1;
			later(notes[i]);
		}
}

/* the session's autostart: there while there are notes to bring back */
static void autostart(int on)
{
	char path[PATH_MAX];
	config_user_file(path, sizeof path, "autostart/deskpad-notes.desktop");
	if (!on) {
		unlink(path);
		return;
	}
	struct stat st;
	if (stat(path, &st) == 0)
		return;
	config_make_dirs_for(path, 0755);
	FILE *f = fopen(path, "w");
	if (f) {
		fprintf(f, "[Desktop Entry]\nType=Application\nName=Sticky Notes\nExec=deskpad-notes --restore\n"
		           "NoDisplay=true\n");
		fclose(f);
	}
}

static int count(void)
{
	int k = 0;
	for (int i = 0; i < MAX_NOTES; i++)
		k += notes[i] != NULL;
	return k;
}

static int is_note(const char *name)   /* (a kept one's file: its number; 0: it isn't) */
{
	size_t l = strlen(name);
	return l > 5 && !strcmp(name + l - 5, ".note") ? atoi(name) : 0;
}

static int kept(void)   /* (whether there's any note to bring back) */
{
	DIR *d = opendir(dir);
	struct dirent *e;
	int any = 0;
	while (d && !any && (e = readdir(d)))
		any = is_note(e->d_name) > 0;
	if (d)
		closedir(d);
	return any;
}

/* ---------- a note ---------- */

static Note *note_of(UiWindow *uw)
{
	for (int i = 0; i < MAX_NOTES; i++)
		if (notes[i] && notes[i]->uw == uw)
			return notes[i];
	return NULL;
}

static void draw_strip(Widget *w, Surface *s)
{
	Note *n = note_of(w->win);
	RGB c = colors[n ? n->color : 0].strip;
	fill(s->pm, w->x, w->y, w->w, w->h, c);
	RGB ink = {90, 80, 40};
	int cy = w->y + w->h / 2;
	line(s->pm, w->x + 6, cy, w->x + 14, cy, ink);   /* (+: a new note) */
	line(s->pm, w->x + 10, cy - 4, w->x + 10, cy + 4, ink);
	int xx = w->x + w->w - 14;   /* (x: delete it) */
	line(s->pm, xx - 4, cy - 4, xx + 4, cy + 4, ink);
	line(s->pm, xx - 4, cy + 4, xx + 4, cy - 4, ink);
}

static void draw_foot(Widget *w, Surface *s)
{
	Note *n = note_of(w->win);
	fill(s->pm, w->x, w->y, w->w, w->h, colors[n ? n->color : 0].paper);
	RGB ink = colors[n ? n->color : 0].strip;
	for (int k = 0; k < 3; k++)   /* (the corner's grip) */
		line(s->pm, w->x + w->w - 3 - k * 3, w->y + w->h - 1, w->x + w->w - 1, w->y + w->h - 3 - k * 3, ink);
}

/* the window manager moves or sizes it from here, as if its own frame had been pressed */
static void wm_drag(Note *n, int x_root, int y_root, int how)   /* (how: 8 move, 4 size from the bottom right) */
{
	XUngrabPointer(dpy, CurrentTime);
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = n->uw->xwin;
	e.xclient.message_type = XInternAtom(dpy, "_NET_WM_MOVERESIZE", False);
	e.xclient.format = 32;
	e.xclient.data.l[0] = x_root, e.xclient.data.l[1] = y_root, e.xclient.data.l[2] = how;
	e.xclient.data.l[3] = Button1, e.xclient.data.l[4] = 1;
	XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(dpy);
}

static Note *new_note(int x, int y, int w, int h, int color, const char *text, int id);

static void delete_answer(int yes, void *arg)
{
	Note *n = arg;
	int alive = 0;
	for (int i = 0; i < MAX_NOTES; i++)
		alive |= notes[i] == n;
	if (!yes || !alive)
		return;
	char path[PATH_MAX + 16];
	note_path(n, path, sizeof path);
	unlink(path);
	n->dirty = 0;
	ui_close(n->uw);
	if (!kept())   /* (not when they're only closed, as they are when the session ends) */
		autostart(0);
}

static int strip_event(Widget *w, XEvent *e)
{
	Note *n = note_of(w->win);
	if (!n || e->type != ButtonPress || e->xbutton.button != Button1)
		return 1;
	int x = e->xbutton.x - w->x;
	if (x < 22) {   /* (+) */
		int nx = -1, ny = -1;
		Window child;
		if (XTranslateCoordinates(dpy, n->uw->xwin, DefaultRootWindow(dpy), 0, 0, &nx, &ny, &child))
			new_note(nx + 24, ny + 24, n->uw->w, n->uw->h, n->color, "", 0);
		else
			new_note(-1, -1, n->uw->w, n->uw->h, n->color, "", 0);
	} else if (x > w->w - 26) {   /* (x: asked first, unless it's empty) */
		if (!text_len(n->doc.text))
			delete_answer(1, n);
		else
			ui_confirm(_("Sticky Notes"), _("Are you sure you want to delete this note?"), "dialog-warning", _("Yes"),
			           _("No"), delete_answer, n);
	} else
		wm_drag(n, e->xbutton.x_root, e->xbutton.y_root, 8);
	return 1;
}

static int foot_event(Widget *w, XEvent *e)
{
	Note *n = note_of(w->win);
	if (n && e->type == ButtonPress && e->xbutton.button == Button1 && e->xbutton.x > w->x + w->w - 16)
		wm_drag(n, e->xbutton.x_root, e->xbutton.y_root, 4);
	return 1;
}

enum { M_CUT = 1, M_COPY, M_PASTE, M_DELETE, M_ALL, M_COLOR = 100 };

static void menu_chosen(UiWindow *uw, int id)
{
	Note *n = note_of(uw);
	if (!n)
		return;
	switch (id) {
	case M_CUT: view_cut(n->view); break;
	case M_COPY: view_copy(n->view); break;
	case M_PASTE: view_paste(n->view); break;
	case M_DELETE: view_delete(n->view); break;
	case M_ALL: view_select_all(n->view); break;
	default: {
		ProofHost h;
		view_proof(n->view, &h), h.menu_only = 1;
		if (proof_chosen(&h, id))
			break;
		if (id >= M_COLOR && id < M_COLOR + NCOLORS) {
			n->color = id - M_COLOR;
			view_set_paper(n->view, colors[n->color].paper);
			ui_redraw(n->uw);
			save(n);
		}
	}
	}
}

static int text_event(Widget *w, XEvent *e)
{
	Note *n = note_of(w->win);
	if (n && e->type == ButtonPress && e->xbutton.button == Button3) {   /* (the edit commands, then the colours) */
		static UiMenuItem tools[PROOF_TOOLS];
		UiMenuItem m[PROOF_ITEMS + 9 + NCOLORS];
		ProofHost h;
		view_proof(n->view, &h), h.menu_only = 1;
		view_point(n->view, e->xbutton.x, e->xbutton.y);
		int k = proof_menu(&h, (long)n->doc.caret, m), nt = proof_tools(&h, tools);
		m[k++] = (UiMenuItem){.label = _("Cut"), .id = M_CUT};
		m[k++] = (UiMenuItem){.label = _("Copy"), .id = M_COPY};
		m[k++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE};
		m[k++] = (UiMenuItem){.label = _("Delete"), .id = M_DELETE};
		m[k++] = (UiMenuItem){.separator = 1};
		m[k++] = (UiMenuItem){.label = _("Select All"), .id = M_ALL};
		m[k++] = (UiMenuItem){.label = _("Spelling"), .sub = tools, .nsub = nt};
		m[k++] = (UiMenuItem){.separator = 1};
		for (int i = 0; i < NCOLORS; i++)
			m[k++] = (UiMenuItem){.label = _(colors[i].name), .id = M_COLOR + i, .radio = 1, .checked = i == n->color};
		ui_menu(n->uw, m, k, e->xbutton.x_root, e->xbutton.y_root, menu_chosen);
		return 1;
	}
	return n && n->view_event ? n->view_event(w, e) : 0;
}

static void note_layout(UiWindow *uw)
{
	Note *n = note_of(uw);
	if (!n)
		return;
	n->strip->x = 0, n->strip->y = 0, n->strip->w = uw->w, n->strip->h = STRIP_H;
	view_layout(n->view, 0, STRIP_H, uw->w, uw->h - STRIP_H - FOOT_H);
	n->foot->x = 0, n->foot->y = uw->h - FOOT_H, n->foot->w = uw->w, n->foot->h = FOOT_H;
	if (n->id)   /* (its new size kept, once it's settled) */
		later(n);
}

static void note_gone(UiWindow *uw)
{
	for (int i = 0; i < MAX_NOTES; i++)
		if (notes[i] && notes[i]->uw == uw) {
			Note *n = notes[i];
			ui_timer_cancel(save_later, n);
			if (n->dirty)
				save(n);
			proof_forget(uw);
			view_free(n->view);
			text_free(n->doc.text);
			free(n);
			notes[i] = NULL;
		}
}

static int note_key(UiWindow *uw, KeySym sym, unsigned state)
{
	Note *n = note_of(uw);
	if (!n)
		return 0;
	int ctrl = state & ControlMask;
	if (ctrl && (sym == XK_n || sym == XK_N)) {   /* (Ctrl+N: a new note) */
		new_note(-1, -1, uw->w, uw->h, n->color, "", 0);
		return 1;
	}
	if (ctrl && (sym == XK_z || sym == XK_Z)) {
		view_undo(n->view);
		return 1;
	}
	if (ctrl && (sym == XK_y || sym == XK_Y)) {
		view_redo(n->view);
		return 1;
	}
	if (ctrl || (state & ShiftMask && (sym == XK_Insert || sym == XK_Delete))) {
		int shift = state & ShiftMask, id = 0;
		switch (sym) {
		case XK_x: case XK_X: id = M_CUT; break;
		case XK_c: case XK_C: id = M_COPY; break;
		case XK_v: case XK_V: id = M_PASTE; break;
		case XK_a: case XK_A: id = M_ALL; break;
		case XK_Insert: id = shift ? M_PASTE : M_COPY; break;
		case XK_Delete: id = shift && n->doc.anchor != n->doc.caret ? M_CUT : 0; break;
		}
		if (id)
			menu_chosen(uw, id);
		return id != 0;
	}
	return sym == XK_Escape;   /* (a note isn't closed by Escape) */
}

static int next_id(void)
{
	int id = 1;
	for (int again = 1; again;) {
		again = 0;
		for (int i = 0; i < MAX_NOTES; i++)
			if (notes[i] && notes[i]->id == id) {
				id++;
				again = 1;
			}
		char p[PATH_MAX + 16];
		snprintf(p, sizeof p, "%s/%d.note", dir, id);
		if (!again && access(p, F_OK) == 0) {
			id++;
			again = 1;
		}
	}
	return id;
}

static Note *new_note(int x, int y, int w, int h, int color, const char *text, int id)
{
	int slot = -1;
	for (int i = 0; i < MAX_NOTES && slot < 0; i++)
		if (!notes[i])
			slot = i;
	if (slot < 0)
		return NULL;
	Note *n = calloc(1, sizeof *n);
	if (!n)
		return NULL;
	n->doc.text = text_new();
	n->doc.goal_x = -1;
	n->color = color >= 0 && color < NCOLORS ? color : 0;
	n->uw = ui_window(_("Sticky Notes"), w > 120 ? w : 200, h > 80 ? h : 180, 0);
	if (!n->doc.text || !n->uw) {
		if (n->uw)
			ui_close(n->uw);
		text_free(n->doc.text);
		free(n);
		return NULL;
	}
	notes[slot] = n;
	n->id = id > 0 ? id : next_id();
	UiWindow *uw = n->uw;
	ui_window_icon_named(uw, "deskpad-notes");
	long motif[5] = {2, 0, 0, 0, 0};   /* (no frame: the strip is its title bar) */
	XChangeProperty(dpy, uw->xwin, XInternAtom(dpy, "_MOTIF_WM_HINTS", False), XInternAtom(dpy, "_MOTIF_WM_HINTS", False),
	                32, PropModeReplace, (unsigned char *)motif, 5);
	long stays = 1;   /* (a note is stuck to the desktop: Deskpad's Show the Desktop and Minimize All leave it there) */
	XChangeProperty(dpy, uw->xwin, XInternAtom(dpy, "_DESKPAD_ON_DESKTOP", False), XA_CARDINAL, 32, PropModeReplace,
	                (unsigned char *)&stays, 1);
	if (x >= 0 && y >= 0) {
		XSizeHints *hints = XAllocSizeHints();   /* (where it was: the window manager's to honour) */
		if (hints) {
			hints->flags = USPosition | PPosition;
			hints->x = x, hints->y = y;
			ui_set_size_hints(uw, hints);
			XFree(hints);
		}
		XMoveWindow(dpy, uw->xwin, x, y);
	}
	uw->on_resize = note_layout;
	uw->on_destroy = note_gone;
	uw->on_key = note_key;
	n->strip = ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, "");
	n->strip->draw = draw_strip;
	n->strip->event = strip_event;
	n->view = view_new(uw);
	n->foot = ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, "");
	n->foot->draw = draw_foot;
	n->foot->event = foot_event;
	view_set_font(n->view, font);
	view_set_wrap(n->view, 1);
	view_set_paper(n->view, colors[n->color].paper);
	if (*text)
		text_set(n->doc.text, text, strlen(text));
	view_set_doc(n->view, &n->doc);
	view_on_change(n->view, changed);
	Widget *vw = view_widget(n->view);
	n->view_event = vw->event;
	vw->event = text_event;
	note_layout(uw);
	uw->focus = vw;
	ui_show(uw);
	if (!*text)
		save(n);
	autostart(1);
	return n;
}

static void restore(void)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		int id = is_note(e->d_name);
		if (id <= 0)
			continue;
		char p[PATH_MAX + 300];
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		FILE *f = fopen(p, "r");
		if (!f)
			continue;
		int x = -1, y = -1, w = 200, h = 180, color = 0;
		char head[128];
		if (fgets(head, sizeof head, f))
			sscanf(head, "%d %d %d %d %d", &x, &y, &w, &h, &color);
		char *text = NULL;
		size_t cap = 0, len = 0;
		int oom = 0;
		char buf[4096];
		size_t r;
		while ((r = fread(buf, 1, sizeof buf, f)) > 0) {
			if (len + r + 1 > cap) {
				size_t nc = (len + r + 1) * 2;
				char *nt = realloc(text, nc);
				if (!nt) {
					oom = 1;
					break;
				}
				text = nt, cap = nc;
			}
			memcpy(text + len, buf, r);
			len += r;
		}
		fclose(f);
		if (!oom) {
			if (text)
				text[len] = 0;
			new_note(x, y, w, h, color, text ? text : "", id);
		}
		free(text);
	}
	if (d)
		closedir(d);
}

/* spelling, checked in every note or in none */
static void proof_news(void)
{
	for (int i = 0; i < MAX_NOTES; i++)
		if (notes[i])
			view_redraw(notes[i]->view);
}

static void proof_kept(int kinds)
{
	char path[PATH_MAX];
	config_path(path, sizeof path, "notes.conf");
	Config *c = config_load(path);
	config_set_bool(c, "notes", "check_spelling", (kinds & PROOF_SPELL) != 0);
	config_save(c, path);
	config_free(c);
}

static void proof_load(void)
{
	char path[PATH_MAX];
	config_path(path, sizeof path, "notes.conf");
	Config *c = config_load(path);
	proof_start(config_bool(c, "notes", "check_spelling", 0) ? PROOF_SPELL : 0, proof_news, proof_kept);
	config_free(c);
}

/* another deskpad-notes started: a new note here */
static int hook(XEvent *e)
{
	if (e->type == ClientMessage && e->xclient.message_type == a_new) {
		if (e->xclient.data.l[0] || !count())
			new_note(-1, -1, 200, 180, 0, "", 0);
		else   /* (--restore while running: the notes shown again, raised) */
			for (int i = 0; i < MAX_NOTES; i++)
				if (notes[i])
					XRaiseWindow(dpy, notes[i]->uw->xwin);
		return 1;
	}
	if (e->type == ConfigureNotify)   /* (moved, or placed: where it is, kept once it's settled) */
		for (int i = 0; i < MAX_NOTES; i++)
			if (notes[i] && notes[i]->uw->xwin == e->xconfigure.window)
				later(notes[i]);
	return clip_event(e);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	int restoring = argc > 1 && !strcmp(argv[1], "--restore");
	ui_set_class("deskpad-notes");
	if (ui_init()) {
		fprintf(stderr, "deskpad-notes: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	a_me = XInternAtom(dpy, "_DESKPAD_NOTES", False);
	a_new = XInternAtom(dpy, "_DESKPAD_NOTES_NEW", False);
	Window running = XGetSelectionOwner(dpy, a_me);
	if (running != None) {   /* (one's running: it makes the note) */
		XEvent e = {0};
		e.xclient.type = ClientMessage;
		e.xclient.window = running;
		e.xclient.message_type = a_new;
		e.xclient.format = 32;
		e.xclient.data.l[0] = !restoring;
		XSendEvent(dpy, running, False, NoEventMask, &e);
		XSync(dpy, False);
		return 0;
	}
	owner_win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), -1, -1, 1, 1, 0, 0, 0);
	XSetSelectionOwner(dpy, a_me, owner_win, CurrentTime);
	clip_init(dpy);
	ui_event_hook(hook);
	const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (data && *data)
		snprintf(dir, sizeof dir, "%s/deskpad/notes", data);
	else
		snprintf(dir, sizeof dir, "%s/.local/share/deskpad/notes", home ? home : "");
	config_make_dirs(dir, 0755, 0700);
	font = font_open(dpy, "Comic Neue,Comic Sans MS,Segoe Print,sans:pixelsize=15");
	if (!font)
		font = font_open(dpy, "sans:pixelsize=15");
	proof_load();
	restore();
	if (!count() && !restoring)
		new_note(-1, -1, 200, 180, 0, "", 0);
	if (!count())
		return 0;
	ui_run();
	clip_keep();
	return 0;
}
