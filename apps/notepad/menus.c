/* Notepad's menus: what each holds, the keys that do the same, and doing it. */
#define _GNU_SOURCE
#include "win_internal.h"
#include "browse.h"
#include "config.h"
#include "i18n.h"
#include "proof.h"
#include "version.h"

#include <X11/keysym.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- menus ---------- */

static void opened(const char *path)
{
	if (menu_win)
		open_path(menu_win, path);
}

static void zoom(int steps)
{
	int z = cfg.zoom + steps * 10;
	cfg.zoom = z < 10 ? 10 : z > 500 ? 500 : z;
	font_reload();
	win_save_settings();
	for (Win *w = wins; w; w = w->next)
		win_update(w);
}

void on_zoom(View *v, int steps)
{
	(void)v;
	zoom(steps);
}

static void time_date(Win *w)
{
	char s[160];
	format_time_date(s, sizeof s);
	view_replace(w->view, s, strlen(s));
}

static void save_all_next(int ok)
{
	if (!ok)
		return;
	for (Win *w = wins; w; w = w->next)
		for (Doc *d = w->docs; d; d = d->next)
			if (text_modified(d->text)) {
				doc_show(w, d);
				doc_save(w, d, save_all_next);
				return;
			}
}

/* Format > Reopen with Encoding: the file read again, as that encoding (not while it has changes: they'd be lost) */
static void reopen_as(Win *w, int enc)
{
	Doc *d = w->cur;
	if (!d || !*d->path)
		return;
	if (text_modified(d->text)) {
		ui_message(_("Notepad"), _("Save the file, or undo its changes, before reopening it in another encoding."));
		return;
	}
	char err[256];
	int e, eol;
	if (file_read_as(d->path, d->text, enc, &e, &eol, err, sizeof err)) {
		error_box(d->path, err);
		return;
	}
	d->enc = e, d->eol = eol;
	d->caret = d->anchor = 0;
	view_set_doc(w->view, d);
	doc_show(w, d);
}

void command(Win *w, int id)
{
	View *v = w->view;
	Doc *d = w->cur;
	menu_win = w;
	switch (id) {
	case M_NEW: {
		Doc *n = doc_untitled(w);
		if (n)
			doc_show(w, n);
		break;
	}
	case M_NEW_WIN: win_new(); break;
	case M_OPEN: {
		char dir[PATH_MAX];
		if (*d->path)
			snprintf(dir, sizeof dir, "%s", d->path);
		else if (!config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		file_browse(w->uw, dir, NULL, "text-x-generic", opened);
		break;
	}
	case M_SAVE: doc_save(w, d, NULL); break;
	case M_SAVE_AS: doc_save_as(w, d, NULL); break;
	case M_SAVE_ALL: save_all_next(1); break;
	case M_CLOSE_TAB: tab_close(w, d); break;
	case M_CLOSE_WIN: win_close_asked(w->uw); break;
	case M_EXIT:   /* (every window) */
		if (cfg.restore && !session_save()) {
			while (wins)
				win_destroy(wins);
		} else {
			exiting = 1;
			win_close(w->uw);
		}
		break;
	case M_UNDO: view_undo(v); break;
	case M_REDO: view_redo(v); break;
	case M_CUT: view_cut(v); break;
	case M_COPY: view_copy(v); break;
	case M_PASTE: view_paste(v); break;
	case M_DELETE: view_delete(v); break;
	case M_FIND: find_dialog(w->uw, v, 0); break;
	case M_FIND_NEXT: find_next(w->uw, v, 1); break;
	case M_FIND_PREV: find_next(w->uw, v, 0); break;
	case M_REPLACE: find_dialog(w->uw, v, 1); break;
	case M_GOTO: goto_dialog(w->uw, v); break;
	case M_SELECT_ALL: view_select_all(v); break;
	case M_TIME: time_date(w); break;
	case M_WRAP:
		cfg.wrap = !cfg.wrap;
		for (Win *x = wins; x; x = x->next)
			view_set_wrap(x->view, cfg.wrap);
		win_save_settings();
		break;
	case M_STATUS:
		cfg.status = !cfg.status;
		for (Win *x = wins; x; x = x->next) {
			win_layout(x->uw);
			ui_redraw(x->uw);
		}
		win_save_settings();
		break;
	case M_RESTORE:
		cfg.restore = !cfg.restore;
		win_save_settings();
		break;
	case M_ZOOM_IN: zoom(1); break;
	case M_ZOOM_OUT: zoom(-1); break;
	case M_ZOOM_RESET: zoom((100 - cfg.zoom) / 10); break;
	case M_DEV: np_dev_toggle(); break;
	case M_TEMPLATE: dev_command(w->dev, DEV_TEMPLATES); break;
	case M_OPEN_FOLDER: dev_command(w->dev, DEV_OPEN_FOLDER); break;
	case M_SIDE: dev_command(w->dev, DEV_SIDE); break;
	case M_PANE: dev_command(w->dev, DEV_PANE); break;
	case M_COMPILE: dev_command(w->dev, DEV_COMPILE); break;
	case M_BUILD: dev_command(w->dev, DEV_BUILD); break;
	case M_RUN: dev_command(w->dev, DEV_RUN); break;
	case M_STOP: dev_command(w->dev, DEV_STOP); break;
	case M_NEXT_ERR: dev_command(w->dev, DEV_NEXT); break;
	case M_PREV_ERR: dev_command(w->dev, DEV_PREV); break;
	case M_BUILD_SETTINGS: dev_command(w->dev, DEV_SETTINGS); break;
	case M_ABOUT: {
		char t[256];
		snprintf(t, sizeof t, _("Deskpad Notepad\nVersion %s"), DESKPAD_VERSION);
		ui_message(_("About Notepad"), t);
		break;
	}
	default:
		if (id >= M_EOL && id < M_EOL + 3) {
			d->eol = id - M_EOL;
			text_dirty(d->text);   /* (a change to save) */
			dev_doc_shown(w->dev);
			win_update(w);
		} else if (id >= M_ENC && id < M_ENC + NENC) {
			d->enc = id - M_ENC;
			text_dirty(d->text);
			dev_doc_shown(w->dev);
			win_update(w);
		} else if (id >= M_REOPEN && id < M_REOPEN + NENC)
			reopen_as(w, id - M_REOPEN);
		else if (id >= M_LANG && id < M_LANG + NLANG) {
			d->lang = id - M_LANG;
			d->lang_chosen = 1;
			view_recolor(v);
			dev_doc_shown(w->dev);
			win_update(w);
		}
	}
}

void proof_news(void)
{
	for (Win *w = wins; w; w = w->next)
		view_redraw(w->view);
}

void proof_kept(int kinds)
{
	cfg.proof = kinds;
	win_save_settings();
}

static void colors_changed(void)
{
	for (Win *w = wins; w; w = w->next)
		view_redraw(w->view);
	win_save_settings();
}

static void font_picked(const char *family, int bold, int italic, int size)
{
	snprintf(cfg.family, sizeof cfg.family, "%s", family);
	cfg.bold = bold, cfg.italic = italic, cfg.size = size;
	font_reload();
	win_save_settings();
}

static void menu_chosen(UiWindow *uw, int id)
{
	Win *w = win_of(uw);
	if (!w)
		return;
	if (id == M_FONT) {
		font_dialog(uw, cfg.family, cfg.bold, cfg.italic, cfg.size, font_picked);
		return;
	}
	if (id == M_COLORS) {
		colors_dialog(uw, colors_changed);
		return;
	}
	if (id >= M_THEME && id < M_THEME + NTHEME) {
		theme_set(id - M_THEME);
		colors_changed();
		return;
	}
	ProofHost h;
	view_proof(w->view, &h);
	if (proof_chosen(&h, id))
		return;
	command(w, id);
}

/* the right button's: what's wrong with the word there first, then Windows' own */
void context_menu(View *v, int x_root, int y_root)
{
	Win *w = win_of(view_widget(v)->win);
	Doc *d = view_doc(v);
	if (!w || !d)
		return;
	ProofHost h;
	view_proof(v, &h);
	UiMenuItem m[PROOF_ITEMS + 9];
	int k = proof_menu(&h, (long)d->caret, m), sel = d->anchor != d->caret;
	m[k++] = (UiMenuItem){.label = _("Undo"), .id = M_UNDO, .disabled = !text_can_undo(d->text)};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("Cut"), .id = M_CUT, .disabled = !sel};
	m[k++] = (UiMenuItem){.label = _("Copy"), .id = M_COPY, .disabled = !sel};
	m[k++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE};
	m[k++] = (UiMenuItem){.label = _("Delete"), .id = M_DELETE, .disabled = !sel};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("Select All"), .id = M_SELECT_ALL};
	ui_menu(w->uw, m, k, x_root, y_root, menu_chosen);
}

void menubar_clicked(Widget *wd)
{
	Win *w = win_of(wd->win);
	if (!w || !w->cur)
		return;
	Doc *d = w->cur;
	int sel = d->anchor != d->caret, dev = DEV_ON();
	/* (without developer mode, the fifth menu is Help) */
	switch (!dev && wd->value == 4 ? 5 : wd->value) {
	case 0: {
		UiMenuItem m[] = {
			{.label = _("New tab\tCtrl+N"), .id = M_NEW},
			{.label = _("New window\tCtrl+Shift+N"), .id = M_NEW_WIN},
			{.label = _("New from Template...\tCtrl+Shift+T"), .id = M_TEMPLATE},
			{.label = _("Open...\tCtrl+O"), .id = M_OPEN},
			{.label = _("Open Folder..."), .id = M_OPEN_FOLDER},
			{.label = _("Save\tCtrl+S"), .id = M_SAVE},
			{.label = _("Save As...\tCtrl+Shift+S"), .id = M_SAVE_AS},
			{.label = _("Save all\tCtrl+Alt+S"), .id = M_SAVE_ALL},
			{.separator = 1},
			{.label = _("Close tab\tCtrl+W"), .id = M_CLOSE_TAB},
			{.label = _("Close window\tCtrl+Shift+W"), .id = M_CLOSE_WIN},
			{.label = _("Exit"), .id = M_EXIT},
		};
		if (!dev) {   /* (New from Template and Open Folder: developer mode's) */
			memmove(m + 4, m + 5, sizeof *m * 7);
			memmove(m + 2, m + 3, sizeof *m * 8);
		}
		ui_menubar_open(wd, m, dev ? 12 : 10, menu_chosen);
		break;
	}
	case 1: {
		static UiMenuItem tools[PROOF_TOOLS];
		ProofHost h;
		view_proof(w->view, &h);
		int nt = proof_tools(&h, tools);
		UiMenuItem m[] = {
			{.label = _("Undo\tCtrl+Z"), .id = M_UNDO, .disabled = !text_can_undo(d->text)},
			{.label = _("Redo\tCtrl+Y"), .id = M_REDO, .disabled = !text_can_redo(d->text)},
			{.separator = 1},
			{.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !sel},
			{.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !sel},
			{.label = _("Paste\tCtrl+V"), .id = M_PASTE},
			{.label = _("Delete\tDel"), .id = M_DELETE, .disabled = !sel},
			{.separator = 1},
			{.label = _("Find...\tCtrl+F"), .id = M_FIND},
			{.label = _("Find Next\tF3"), .id = M_FIND_NEXT},
			{.label = _("Find Previous\tShift+F3"), .id = M_FIND_PREV},
			{.label = _("Replace...\tCtrl+H"), .id = M_REPLACE},
			{.label = _("Go To...\tCtrl+G"), .id = M_GOTO},
			{.separator = 1},
			{.label = _("Select All\tCtrl+A"), .id = M_SELECT_ALL},
			{.label = dev ? _("Time/Date") : _("Time/Date\tF5"), .id = M_TIME},   /* (F5 runs, in developer mode) */
			{.separator = 1},
			{.label = _("Spelling and Grammar"), .sub = tools, .nsub = nt},
		};
		ui_menubar_open(wd, m, 18, menu_chosen);
		break;
	}
	case 2: {
		static UiMenuItem eol[3], enc[NENC], reo[NENC], lang[NLANG], col[NTHEME + 2];
		for (int i = 0; i < 3; i++)
			eol[i] = (UiMenuItem){.label = eol_name(i), .id = M_EOL + i, .radio = 1, .checked = d->eol == i};
		for (int i = 0; i < NENC; i++) {
			enc[i] = (UiMenuItem){.label = enc_name(i), .id = M_ENC + i, .radio = 1, .checked = d->enc == i};
			reo[i] = (UiMenuItem){.label = enc_name(i), .id = M_REOPEN + i};
		}
		for (int i = 0; i < NLANG; i++)
			lang[i] = (UiMenuItem){.label = lang_name(i), .id = M_LANG + i, .radio = 1, .checked = d->lang == i};
		int nc = 0;
		for (int i = 0; i < NTHEME; i++)
			if (theme_has(i))
				col[nc++] = (UiMenuItem){.label = theme_name(i), .id = M_THEME + i, .radio = 1, .checked = theme_current() == i};
		col[nc++] = (UiMenuItem){.separator = 1};
		col[nc++] = (UiMenuItem){.label = _("Customize..."), .id = M_COLORS};
		UiMenuItem m[] = {
			{.label = _("Word Wrap"), .id = M_WRAP, .checked = cfg.wrap},
			{.label = _("Font..."), .id = M_FONT},
			{.label = _("Color Scheme"), .sub = col, .nsub = nc},
			{.separator = 1},
			{.label = _("Line Endings"), .sub = eol, .nsub = 3},
			{.label = _("Encoding"), .sub = enc, .nsub = NENC},
			{.label = _("Reopen with Encoding"), .sub = reo, .nsub = NENC, .disabled = !*d->path},
			{.label = _("Programming Language"), .sub = lang, .nsub = NLANG},
		};
		ui_menubar_open(wd, m, dev ? 8 : 7, menu_chosen);
		break;
	}
	case 3: {
		static UiMenuItem z[3];
		z[0] = (UiMenuItem){.label = _("Zoom In\tCtrl+Plus"), .id = M_ZOOM_IN};
		z[1] = (UiMenuItem){.label = _("Zoom Out\tCtrl+Minus"), .id = M_ZOOM_OUT};
		z[2] = (UiMenuItem){.label = _("Restore Default Zoom\tCtrl+0"), .id = M_ZOOM_RESET};
		UiMenuItem m[] = {
			{.label = _("Zoom"), .sub = z, .nsub = 3},
			{.label = _("Status Bar"), .id = M_STATUS, .checked = cfg.status},
			{.separator = 1},
			{.label = _("Reopen Tabs at Start"), .id = M_RESTORE, .checked = cfg.restore},
			{.separator = 1},
			{.label = _("Developer Mode\tCtrl+Shift+D"), .id = M_DEV, .checked = dev},
			{.label = _("Side Panel"), .id = M_SIDE, .checked = dev_panel_on(DEV_SIDE)},
			{.label = _("Message Pane"), .id = M_PANE, .checked = dev_panel_on(DEV_PANE)},
		};
		ui_menubar_open(wd, m, dev ? 8 : 6, menu_chosen);
		break;
	}
	case 4: {   /* Compile (developer mode's) */
		Dev *dv = w->dev;
		UiMenuItem m[] = {
			{.label = _("Compile\tF8"), .id = M_COMPILE, .disabled = !dev_can(dv, DEV_COMPILE)},
			{.label = _("Build\tF9"), .id = M_BUILD, .disabled = !dev_can(dv, DEV_BUILD)},
			{.label = _("Run\tF5"), .id = M_RUN, .disabled = !dev_can(dv, DEV_RUN)},
			{.label = _("Stop\tCtrl+Break"), .id = M_STOP, .disabled = !dev_can(dv, DEV_STOP)},
			{.separator = 1},
			{.label = _("Next Problem\tF4"), .id = M_NEXT_ERR, .disabled = !dev_can(dv, DEV_NEXT)},
			{.label = _("Previous Problem\tShift+F4"), .id = M_PREV_ERR, .disabled = !dev_can(dv, DEV_PREV)},
			{.separator = 1},
			{.label = _("Build Settings..."), .id = M_BUILD_SETTINGS},
		};
		ui_menubar_open(wd, m, 9, menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Notepad"), .id = M_ABOUT}};
		ui_menubar_open(wd, m, 1, menu_chosen);
	}
	}
}

int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	Win *w = win_of(uw);
	if (!w)
		return 0;
	int ctrl = state & ControlMask, shift = state & ShiftMask, alt = state & Mod1Mask;
	int id = 0;
	if (sym == XK_Escape)   /* (Notepad's window isn't a dialog: Escape doesn't close it, wherever the focus is) */
		return 1;
	if (ctrl) {
		switch (sym) {
		case XK_n: case XK_N: id = shift ? M_NEW_WIN : M_NEW; break;
		case XK_t: case XK_T: id = shift && DEV_ON() ? M_TEMPLATE : M_NEW; break;
		case XK_d: case XK_D: id = shift ? M_DEV : 0; break;
		case XK_Break: case XK_Pause: id = DEV_ON() ? M_STOP : 0; break;
		case XK_o: case XK_O: id = M_OPEN; break;
		case XK_s: case XK_S: id = alt ? M_SAVE_ALL : shift ? M_SAVE_AS : M_SAVE; break;
		case XK_w: case XK_W: id = shift ? M_CLOSE_WIN : M_CLOSE_TAB; break;
		case XK_z: case XK_Z: id = shift ? M_REDO : M_UNDO; break;
		case XK_y: case XK_Y: id = M_REDO; break;
		case XK_x: case XK_X: id = M_CUT; break;
		case XK_c: case XK_C: id = M_COPY; break;
		case XK_v: case XK_V: id = M_PASTE; break;
		case XK_f: case XK_F: id = M_FIND; break;
		case XK_h: case XK_H: id = M_REPLACE; break;
		case XK_g: case XK_G: id = M_GOTO; break;
		case XK_a: case XK_A: id = M_SELECT_ALL; break;
		case XK_plus: case XK_equal: case XK_KP_Add: id = M_ZOOM_IN; break;
		case XK_minus: case XK_KP_Subtract: id = M_ZOOM_OUT; break;
		case XK_0: case XK_KP_0: id = M_ZOOM_RESET; break;
		case XK_Insert: id = M_COPY; break;
		case XK_Tab: case XK_ISO_Left_Tab: case XK_Next: case XK_Prior: {   /* (the next tab, or the one before) */
			int back = shift || sym == XK_ISO_Left_Tab || sym == XK_Prior;
			Doc *prev = NULL, *last = NULL;
			for (Doc *d = w->docs; d; d = d->next) {
				if (d->next == w->cur)
					prev = d;
				last = d;
			}
			doc_show(w, back ? (prev ? prev : last) : (w->cur->next ? w->cur->next : w->docs));
			return 1;
		}
		}
		if (sym >= XK_1 && sym <= XK_9 && !shift) {   /* (Ctrl+1..8: that tab; Ctrl+9: the last) */
			Doc *d = w->docs, *last = d;
			for (int i = 0; d; d = d->next, i++) {
				last = d;
				if (i == (int)(sym - XK_1) && sym != XK_9)
					break;
			}
			doc_show(w, sym == XK_9 ? last : d ? d : last);
			return 1;
		}
	} else if (shift && sym == XK_Insert)
		id = M_PASTE;
	else if (shift && sym == XK_Delete && w->cur->anchor != w->cur->caret)
		id = M_CUT;
	else if (sym == XK_F3)
		id = shift ? M_FIND_PREV : M_FIND_NEXT;
	else if (sym == XK_F5)
		id = DEV_ON() ? M_RUN : M_TIME;
	else if (sym == XK_F7) {
		ProofHost h;
		view_proof(w->view, &h);
		proof_dialog(&h);
		return 1;
	} else if (DEV_ON() && sym == XK_F8)
		id = M_COMPILE;
	else if (DEV_ON() && sym == XK_F9)
		id = M_BUILD;
	else if (DEV_ON() && sym == XK_F4 && !alt)
		id = shift ? M_PREV_ERR : M_NEXT_ERR;
	if (!id)
		return 0;
	Widget *f = uw->focus;   /* (typing in a box or a panel of developer mode's: those keys are its own) */
	if ((id == M_UNDO || id == M_REDO || id == M_CUT || id == M_COPY || id == M_PASTE || id == M_SELECT_ALL) && f &&
	    f != view_widget(w->view) && (f->type == UI_EDIT || f->type == UI_CUSTOM))
		return 0;
	command(w, id);
	return 1;
}
