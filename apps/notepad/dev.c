/* Notepad's developer mode, as Geany is laid out: a toolbar (New, Open, Save; Compile, Build, Run; the file's
 * Language, Encoding and Line endings), down the left the folder's files (Files) and the file's functions and types
 * (Symbols), along the bottom what the compiler said (Compiler), the program run (Run: what it prints, and a box to
 * type what it asks for) and the problems found (Problems). The commands are the language's (Build Settings,
 * devdlg.c), run through the shell in the file's folder; what they print that names a file, a line and a column is
 * a place to go to (double-click, F4), and marks that line in its margin. The panels' dividers can be dragged. Here: the
 * settings, the panels made and laid out, and the commands; dev_run.c has the programs run, dev_out.c what they print,
 * dev_diag.c the problems found, dev_band.c the toolbar, dev_files.c Files and Symbols. */
#define _GNU_SOURCE
#include "dev_internal.h"
#include "browse.h"
#include "config.h"
#include "i18n.h"
#include "toolband.h"

#include <X11/cursorfont.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPLIT 5                 /* (a divider's room) */
#define PTAB_H 18               /* (the toolkit's tab strip: TAB_H) */
#define HEAD_H 22               /* (Files' strip: the folder, Up, Refresh) */
#define INPUT_H 23              /* (Run's box to type in) */

/* ---------- the settings (every window's) ---------- */

struct DevSettings dc = {0, 1, 1, 210, 170, 1, 1};

int dev_panel_on(int what) { return what == DEV_SIDE ? dc.side : what == DEV_PANE ? dc.pane : dc.on; }

void dev_load_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	dc.on = config_bool(c, "developer", "on", dc.on);
	dc.side = config_bool(c, "developer", "side_panel", dc.side);
	dc.pane = config_bool(c, "developer", "message_pane", dc.pane);
	dc.side_w = config_int(c, "developer", "side_width", dc.side_w);
	dc.pane_h = config_int(c, "developer", "pane_height", dc.pane_h);
	dc.save_first = config_bool(c, "developer", "save_first", dc.save_first);
	dc.use_make = config_bool(c, "developer", "use_makefile", dc.use_make);
	if (dc.side_w < 120 || dc.side_w > 1200)
		dc.side_w = 210;
	if (dc.pane_h < 80 || dc.pane_h > 1200)
		dc.pane_h = 170;
	config_free(c);
	dev_cmds_load();
}

void dev_save_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "developer", "on", dc.on);
	config_set_bool(c, "developer", "side_panel", dc.side);
	config_set_bool(c, "developer", "message_pane", dc.pane);
	config_set_int(c, "developer", "side_width", dc.side_w);
	config_set_int(c, "developer", "pane_height", dc.pane_h);
	config_set_bool(c, "developer", "save_first", dc.save_first);
	config_set_bool(c, "developer", "use_makefile", dc.use_make);
	config_save(c, path);
	config_free(c);
}

int dev_option(int which) { return which ? dc.use_make : dc.save_first; }

void dev_set_option(int which, int on)
{
	if (which)
		dc.use_make = on;
	else
		dc.save_first = on;
	dev_save_settings();
}

/* ---------- every window's developer mode ---------- */

Dev *devs;

Dev *dev_of(UiWindow *uw)
{
	for (Dev *d = devs; d; d = d->next)
		if (d->uw == uw)
			return d;
	return NULL;
}

void dir_of(const char *path, char *out, size_t n)
{
	snprintf(out, n, "%s", path);
	char *s = strrchr(out, '/');
	if (s && s != out)
		*s = 0;
	else if (s)
		s[1] = 0;
}

/* ---------- the dividers: windows of their own, for their pointers ---------- */

static Window split_win(UiWindow *uw, unsigned shape)
{
	Display *dpy = ui_display();
	XSetWindowAttributes a = {.cursor = XCreateFontCursor(dpy, shape),
	                          .event_mask = ButtonPressMask | ButtonReleaseMask | Button1MotionMask};
	return XCreateWindow(dpy, uw->xwin, 0, 0, 1, 1, 0, 0, InputOnly, CopyFromParent, CWCursor | CWEventMask, &a);
}

static void split_place(UiWindow *uw, Window win, int on, int x, int y, int w, int h)
{
	Display *dpy = ui_display();
	if (!on || w <= 0 || h <= 0) {
		XUnmapWindow(dpy, win);
		return;
	}
	if (uw->buf.mirror)   /* (a window laid out right to left: where the divider's drawn, from the other side) */
		x = uw->w - x - w;
	XMoveResizeWindow(dpy, win, dpx(x), dpx(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h));
	XMapRaised(dpy, win);
}

int dev_event(XEvent *e)
{
	if (e->type != ButtonPress && e->type != ButtonRelease && e->type != MotionNotify)
		return 0;
	Window win = e->xany.window;
	for (Dev *dv = devs; dv; dv = dv->next) {
		if (win != dv->split_v && win != dv->split_h)
			continue;
		int vert = win == dv->split_v;
		int pos = vert ? (e->type == MotionNotify ? e->xmotion.x_root : e->xbutton.x_root) :   /* (logical already) */
		                 (e->type == MotionNotify ? e->xmotion.y_root : e->xbutton.y_root);
		if (e->type == ButtonPress && e->xbutton.button == Button1) {
			dv->drag = vert ? 1 : 2, dv->drag_from = pos, dv->drag_size = vert ? dc.side_w : dc.pane_h;
		} else if (e->type == MotionNotify && dv->drag) {
			int moved = vert ? pos - dv->drag_from : dv->drag_from - pos;
			if (vert && dv->uw->buf.mirror)   /* (the side on the right: dragged left, it widens) */
				moved = -moved;
			int sz = dv->drag_size + moved;
			int lim = vert ? dv->uw->w - 200 : dv->uw->h - 160;
			sz = sz < (vert ? 120 : 80) ? (vert ? 120 : 80) : sz > lim ? lim : sz;
			if (vert)
				dc.side_w = sz;
			else
				dc.pane_h = sz;
			for (Dev *o = devs; o; o = o->next)   /* (every window's: one setting) */
				if (o->on)
					np_relayout(o->uw);
		} else if (e->type == ButtonRelease && dv->drag) {
			dv->drag = 0;
			dev_save_settings();
		}
		return 1;
	}
	return 0;
}

/* ---------- laying it out ---------- */

void dev_layout(Dev *dv, int x, int y, int w, int h, int *ex, int *ey, int *ew, int *eh)
{
	int on = dv->on;
	dv->band->hidden = dv->tool_w->hidden = !on;
	dv->side->hidden = !on || !dc.side;
	dv->bottom->hidden = !on || !dc.pane;
	if (!on) {
		dv->lang_c->hidden = dv->enc_c->hidden = dv->eol_c->hidden = 1;
		split_place(dv->uw, dv->split_v, 0, 0, 0, 0, 0);
		split_place(dv->uw, dv->split_h, 0, 0, 0, 0, 0);
		*ex = x, *ey = y, *ew = w, *eh = h;
		return;
	}
	dv->band->x = x, dv->band->y = y, dv->band->w = w, dv->band->h = BAND_H;
	band_layout(dv);
	int top = y + BAND_H + 2, bottom = y + h;
	int pane_h = dc.pane ? dc.pane_h : 0;
	if (pane_h > (h - BAND_H) / 2)   /* (the text keeps at least half, on a small screen or a big text size) */
		pane_h = (h - BAND_H) / 2 > 60 ? (h - BAND_H) / 2 : 60;
	int pane_y = bottom - pane_h;
	int ed_bottom = dc.pane ? pane_y - SPLIT : bottom;
	int side_w = dc.side ? dc.side_w : 0;
	if (side_w > w / 3)
		side_w = w / 3 > 100 ? w / 3 : 100;
	if (dc.side) {
		Widget *s = dv->side;
		s->x = x + 2, s->y = top, s->w = side_w - 2, s->h = ed_bottom - top;
		int px = s->x + 4, py = s->y + PTAB_H + 4, pw = s->w - 8, ph = s->h - PTAB_H - 8;
		dv->head->x = px, dv->head->y = py, dv->head->w = pw, dv->head->h = HEAD_H;
		dv->tree.w->x = px, dv->tree.w->y = py + HEAD_H + 2, dv->tree.w->w = pw, dv->tree.w->h = ph - HEAD_H - 2;
		dv->syms.w->x = px, dv->syms.w->y = py, dv->syms.w->w = pw, dv->syms.w->h = ph;
	}
	split_place(dv->uw, dv->split_v, dc.side, x + side_w, top, SPLIT, ed_bottom - top);
	if (dc.pane) {
		Widget *b = dv->bottom;
		b->x = x + 2, b->y = pane_y, b->w = w - 4, b->h = pane_h - 2;
		int px = b->x + 4, py = b->y + PTAB_H + 4, pw = b->w - 8, ph = b->h - PTAB_H - 8;
		dv->out[0].w->x = px, dv->out[0].w->y = py, dv->out[0].w->w = pw, dv->out[0].w->h = ph;
		dv->out[1].w->x = px, dv->out[1].w->y = py, dv->out[1].w->w = pw, dv->out[1].w->h = ph - INPUT_H - 3;
		dv->input->x = px, dv->input->y = py + ph - INPUT_H, dv->input->w = pw, dv->input->h = INPUT_H - 2;
		dv->problems->x = px, dv->problems->y = py, dv->problems->w = pw, dv->problems->h = ph;
		/* (the tool, at the strip's right: past the tabs) */
		int tabs_end = b->x + 8;
		for (int i = 0; i < dv->bottom->nitems; i++)
			tabs_end += font_width(ui_font(0), dv->bottom->items[i], -1) + 20;
		dv->tool_w->x = tabs_end + 10, dv->tool_w->y = b->y, dv->tool_w->w = b->x + b->w - tabs_end - 14, dv->tool_w->h = PTAB_H - 1;
		dv->tool_w->hidden = dv->tool_w->w < 40;
	} else
		dv->tool_w->hidden = 1;
	split_place(dv->uw, dv->split_h, dc.pane, x, pane_y - SPLIT, w, SPLIT);
	*ex = x + side_w + (dc.side ? SPLIT : 2), *ey = top;
	*ew = x + w - 2 - *ex, *eh = ed_bottom - top;
}

/* ---------- the document shown ---------- */

void dev_doc_shown(Dev *dv)
{
	if (!dv->on)
		return;
	Doc *d = np_doc(dv->uw);
	if (!d)
		return;
	if (*d->path) {   /* Files: the file's folder, unless one was opened (and the file's in it) */
		char dir[PATH_MAX];
		dir_of(d->path, dir, sizeof dir);
		size_t rl = strlen(dv->root);
		int inside = *dv->root && !strncmp(d->path, dv->root, rl) && (d->path[rl] == '/' || !strcmp(dv->root, "/"));
		if (!inside || (!dv->root_pinned && strcmp(dir, dv->root))) {
			if (!inside)
				dv->root_pinned = 0;
			snprintf(dv->root, sizeof dv->root, "%s", dir);
			files_fill(dv);
		}
		files_reveal(dv, d->path);
	} else if (!*dv->root) {
		if (!config_user_dir("DOCUMENTS", "Documents", dv->root, sizeof dv->root))
			snprintf(dv->root, sizeof dv->root, "%s", getenv("HOME") ? getenv("HOME") : "/");
		files_fill(dv);
	}
	if (d != dv->sym_doc || d->lang != dv->sym_lang || text_version(d->text) != dv->sym_ver)
		symbols_fill(dv);
	band_update(dv);
	ui_damage(dv->tree.w);
}

void dev_text_changed(Dev *dv)
{
	if (!dv->on)
		return;
	ui_timer_cancel(symbols_tick, dv);
	ui_timer(800, symbols_tick, dv);
	ui_damage(dv->tree.w);   /* (bold: open files, a new one perhaps) */
}

const char *dev_status(Dev *dv) { return dv->status; }

int dev_can(Dev *dv, int what)
{
	Doc *d = np_doc(dv->uw);
	switch (what) {
	case DEV_COMPILE: case DEV_BUILD: case DEV_RUN: {
		if (!d || dv->pid > 0)
			return 0;
		const char *c = doc_cmd(d, what);
		if (!*c)
			return 0;
		char prog[256], path[PATH_MAX];
		cmd_prog(c, prog, sizeof prog);
		return !*prog || on_path(prog, path, sizeof path);
	}
	case DEV_STOP: return dv->pid > 0;
	case DEV_NEXT: case DEV_PREV: {
		for (int i = 0; i < dv->ndiags; i++)
			if (dv->diags[i].kind != MARK_NOTE)
				return 1;
		return 0;
	}
	default: return 1;
	}
}

static void folder_picked(const char *path)
{
	Dev *dv = op_dev;
	if (!dv || !path || !*path)
		return;
	if (!realpath(path, dv->root))   /* (as the tabs' files are named: links followed) */
		snprintf(dv->root, sizeof dv->root, "%s", path);
	dv->root_pinned = 1;
	if (!dc.side) {
		dc.side = 1;
		dev_save_settings();
		np_relayout(dv->uw);
	}
	dv->side->value = 0;
	files_fill(dv);
	ui_redraw(dv->uw);
}

void dev_command(Dev *dv, int what)
{
	switch (what) {
	case DEV_COMPILE: case DEV_BUILD: case DEV_RUN: run_go(dv, what); break;
	case DEV_STOP: run_stop(dv); break;
	case DEV_NEXT: case DEV_PREV: {
		if (!dev_can(dv, what))
			break;
		int i = dv->diag_at;
		for (int k = 0; k < dv->ndiags; k++) {
			i = what == DEV_NEXT ? (i + 1) % dv->ndiags : (i <= 0 ? dv->ndiags - 1 : i - 1);
			if (dv->diags[i].kind != MARK_NOTE)
				break;
		}
		goto_diag(dv, i);
		break;
	}
	case DEV_SETTINGS: build_settings_dialog(dv->uw, np_doc(dv->uw) ? np_doc(dv->uw)->lang : LANG_C); break;
	case DEV_TEMPLATES: templates_dialog(dv->uw, *dv->root ? dv->root : NULL); break;
	case DEV_OPEN_FOLDER:
		op_dev = dv;
		folder_browse(dv->uw, *dv->root ? dv->root : getenv("HOME"), folder_picked);
		break;
	case DEV_SIDE: case DEV_PANE:
		if (what == DEV_SIDE)
			dc.side = !dc.side;
		else
			dc.pane = !dc.pane;
		dev_save_settings();
		for (Dev *o = devs; o; o = o->next)
			if (o->on) {
				np_relayout(o->uw);
				if (what == DEV_SIDE && dc.side)
					dev_doc_shown(o);
			}
		break;
	}
	band_update(dv);
}

/* ---------- making it ---------- */

static void side_page(Widget *w)
{
	Dev *dv = dev_of(w->win);
	if (dv && w->value == 1)
		symbols_fill(dv);
}

Dev *dev_new(UiWindow *uw)
{
	Dev *dv = calloc(1, sizeof *dv);
	if (!dv)
		return NULL;
	dv->uw = uw;
	dv->pid = 0, dv->fd = -1, dv->hover = dv->pressed = -1, dv->diag_at = -1, dv->py_diag = -1;
	dv->band = ui_add(uw, UI_CUSTOM, 0, 0, 10, BAND_H, "");
	dv->band->data = dv;
	dv->band->draw = draw_band;
	dv->band->event = band_event;
	const char *langs[NLANG], *encs[NENC], *eols[3];
	for (int i = 0; i < NLANG; i++)
		langs[i] = lang_name(i);
	for (int i = 0; i < NENC; i++)
		encs[i] = enc_name(i);
	for (int i = 0; i < 3; i++)
		eols[i] = eol_name(i);
	dv->lang_c = ui_add(uw, UI_COMBO, 0, 0, 100, 21, "");
	ui_set_items(dv->lang_c, langs, NLANG);
	dv->lang_c->on_change = lang_chosen;
	dv->enc_c = ui_add(uw, UI_COMBO, 0, 0, 100, 21, "");
	ui_set_items(dv->enc_c, encs, NENC);
	dv->enc_c->on_change = enc_chosen;
	dv->eol_c = ui_add(uw, UI_COMBO, 0, 0, 100, 21, "");
	ui_set_items(dv->eol_c, eols, 3);
	dv->eol_c->on_change = eol_chosen;
	/* the left: Files and Symbols */
	dv->side = ui_add(uw, UI_TABS, 0, 0, 10, 10, "");
	const char *st[2] = {_("Files"), _("Symbols")};
	ui_set_items(dv->side, st, 2);
	dv->side->on_change = side_page;
	dv->head = ui_add(uw, UI_CUSTOM, 0, 0, 10, HEAD_H, "");
	dv->head->data = dv;
	dv->head->draw = draw_head;
	dv->head->event = head_event;
	ui_on_page(dv->head, dv->side, 0);
	tree_init(dv, &dv->tree, 1);
	ui_on_page(dv->tree.w, dv->side, 0);
	tree_init(dv, &dv->syms, 0);
	ui_on_page(dv->syms.w, dv->side, 1);
	/* the bottom: Compiler, Run, Problems */
	dv->bottom = ui_add(uw, UI_TABS, 0, 0, 10, 10, "");
	const char *bt[3] = {_("Compiler"), _("Run"), _("Problems")};
	ui_set_items(dv->bottom, bt, 3);
	out_init(dv, &dv->out[0], dv->bottom, 0);
	out_init(dv, &dv->out[1], dv->bottom, 1);
	dv->input = ui_add(uw, UI_EDIT, 0, 0, 10, INPUT_H, "");
	dv->input->hint = _("Type here and press Enter to send it to the program");
	dv->input->on_activate = input_sent;
	dv->input->disabled = 1;
	ui_on_page(dv->input, dv->bottom, 1);
	dv->problems = ui_add(uw, UI_LIST, 0, 0, 10, 10, "");
	dv->problems->view = UI_VIEW_DETAILS;
	dv->problems->full_row = 1;
	const char *cols[3] = {_("File"), _("Line"), _("Message")};
	static const int cw[3] = {140, 50, 600}, right[3] = {0, 1, 0};
	ui_list_columns(dv->problems, cols, cw, right, 3);
	dv->problems->on_activate = problem_activated;
	ui_on_page(dv->problems, dv->bottom, 2);
	dv->tool_w = ui_add(uw, UI_CUSTOM, 0, 0, 10, PTAB_H, "");
	dv->tool_w->data = dv;
	dv->tool_w->draw = draw_tool;
	dv->split_v = split_win(uw, XC_sb_h_double_arrow);
	dv->split_h = split_win(uw, XC_sb_v_double_arrow);
	dv->next = devs;
	devs = dv;
	return dv;
}

void dev_show(Dev *dv, int on)
{
	dv->on = on;
	if (dc.on != on) {
		dc.on = on;
		dev_save_settings();
	}
	if (on)
		dev_doc_shown(dv);
}

void dev_free(Dev *dv)
{
	if (!dv)
		return;
	ui_timer_cancel(symbols_tick, dv);
	run_forget(dv);
	if (op_dev == dv)
		op_dev = NULL;
	if (marks_dev == dv)
		marks_dev = NULL;
	if (menu_out == &dv->out[0] || menu_out == &dv->out[1])
		menu_out = NULL;
	dev_dialogs_forget(dv->uw);
	diags_clear(dv);
	tree_clear(&dv->tree);
	tree_clear(&dv->syms);
	free(dv->tree.rows);
	free(dv->syms.rows);
	for (int i = 0; i < 2; i++) {
		out_clear(&dv->out[i]);
		free(dv->out[i].l);
	}
	XDestroyWindow(ui_display(), dv->split_v);
	XDestroyWindow(ui_display(), dv->split_h);
	for (Dev **p = &devs; *p; p = &(*p)->next)
		if (*p == dv) {
			*p = dv->next;
			break;
		}
	free(dv);
}
