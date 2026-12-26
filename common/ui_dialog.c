/* The toolkit's ready-made windows: property sheets, message boxes and questions. */
#include "ui_internal.h"
#include "evsound.h"
#include "i18n.h"
#include "monitors.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- property sheets ---------- */

static void sheet_ok(Widget *wd)
{
	UiSheet *s = wd->win->sheet;
	if (s->on_apply)
		s->on_apply(s->win);
	ui_close(s->win);
}

static void sheet_cancel(Widget *wd)
{
	ui_close(wd->win);
}

static void sheet_apply(Widget *wd)
{
	UiSheet *s = wd->win->sheet;
	if (s->on_apply)
		s->on_apply(s->win);
	s->apply->disabled = 1;
	if (s->win->focus == s->apply)
		s->win->focus = s->ok;
}

static void sheet_close(UiWindow *uw)
{
	ui_close(uw);   /* (the close button is Cancel) */
}

UiSheet *ui_sheet(const char *title, const char *const *tabs, int ntabs, int w, int h, void (*on_apply)(UiWindow *uw))
{
	UiSheet *s = calloc(1, sizeof *s);
	if (!s)
		return NULL;
	s->win = ui_window(title, w, h, 1);
	if (!s->win) {
		free(s);
		return NULL;
	}
	s->win->sheet = s;
	s->win->on_close = sheet_close;
	s->on_apply = on_apply;
	s->tabs = ui_add(s->win, UI_TABS, 6, 6, w - 12, h - 6 - 41, "");
	ui_set_items(s->tabs, tabs, ntabs);
	int by = h - 32;
	s->apply = ui_add(s->win, UI_BUTTON, w - 7 - 75, by, 75, 23, _("Apply"));
	s->cancel = ui_add(s->win, UI_BUTTON, w - 7 - 75 * 2 - 6, by, 75, 23, _("Cancel"));
	s->ok = ui_add(s->win, UI_BUTTON, w - 7 - 75 * 3 - 12, by, 75, 23, _("OK"));
	s->ok->is_default = 1;
	s->cancel->is_cancel = 1;
	s->apply->disabled = 1;
	s->ok->on_change = sheet_ok;
	s->cancel->on_change = sheet_cancel;
	s->apply->on_change = sheet_apply;
	return s;
}

void ui_sheet_page_rect(const UiSheet *s, int *x, int *y, int *w, int *h)
{
	*x = s->tabs->x + 9;
	*y = s->tabs->y + TAB_H + 9;
	*w = s->tabs->w - 18;
	*h = s->tabs->h - TAB_H - 18;
}

void ui_sheet_changed(UiSheet *s)
{
	if (s->apply->disabled) {
		s->apply->disabled = 0;
		ui_redraw(s->win);
	}
}

/* ---------- small things ---------- */

static void message_ok(Widget *wd)
{
	ui_close(wd->win);
}

/* a message box or a question belongs to the window that was being used: the window manager puts it over
   that one (centred), as Windows did, and not where new windows go */
static void over_last_focused(UiWindow *uw)
{
	if (ui_last_focused && ui_last_focused != uw && ui_window_alive(ui_last_focused))
		XSetTransientForHint(ui_dpy, uw->xwin, ui_last_focused->xwin);
}

static void msg_copy_clipboard(const char *title, const char *text, const char *b1, const char *b2)
{
	const char *sep = "---------------------------";
	size_t need = strlen(sep) * 4 + (title ? strlen(title) : 0) + (text ? strlen(text) : 0) +
	              (b1 ? strlen(b1) : 0) + (b2 ? strlen(b2) : 0) + 32;
	char *buf = malloc(need);
	if (!buf)
		return;
	if (b2)
		snprintf(buf, need, "%s\n%s\n%s\n%s\n%s\n%s   %s   \n%s\n", sep, title ? title : "", sep, text ? text : "",
		         sep, b1 ? b1 : "", b2, sep);
	else
		snprintf(buf, need, "%s\n%s\n%s\n%s\n%s\n%s   \n%s\n", sep, title ? title : "", sep, text ? text : "", sep,
		         b1 ? b1 : "", sep);
	ui_clip_copy_text(buf);
	free(buf);
}

struct MsgCopy { char *title, *text, *b1, *b2; };

static void msg_copy_free(struct MsgCopy *m)
{
	if (!m)
		return;
	free(m->title);
	free(m->text);
	free(m->b1);
	free(m->b2);
}

static int msg_key(UiWindow *uw, KeySym sym, unsigned state)
{
	struct MsgCopy *m = uw->data;
	if (m && (state & ControlMask) && (sym == XK_c || sym == XK_C)) {
		msg_copy_clipboard(m->title, m->text, m->b1, m->b2);
		return 1;
	}
	return 0;
}

static void msg_destroy(UiWindow *uw)
{
	struct MsgCopy *m = uw->data;
	msg_copy_free(m);
	free(m);
	uw->data = NULL;
}

/* A message's text, put in the window: in as many labels, one under the other, as it takes. A label holds 511
 * bytes and draws 48 lines: a longer text used to stop short there. Each label takes whole lines (a line longer
 * than a label is cut at a space). Returns the height it takes; with no window, that's all it does. */
static int message_text(UiWindow *uw, int x, int y, int w, const char *text)
{
	int fh = font_height(ui_plain) + 1, h = 0;
	while (*text) {
		char part[400];
		size_t n = strlen(text), blank = 0;
		if (n > sizeof part - 1) {
			size_t cut = sizeof part - 1;
			while (cut > 0 && text[cut - 1] != '\n')
				cut--;
			if (!cut)
				for (cut = sizeof part - 1; cut > 1 && text[cut - 1] != ' ';)
					cut--;
			if (cut <= 1)   /* (no space either: at a character's start) */
				for (cut = sizeof part - 1; cut > 1 && ((unsigned char)text[cut] & 0xc0) == 0x80;)
					cut--;
			n = cut;
		}
		memcpy(part, text, n);
		part[n] = 0;
		text += n;
		while (n && part[n - 1] == '\n')   /* (the first ends its line; the others are blank lines after it) */
			part[--n] = 0, blank++;
		int lines = n ? ui_text_lines(part, w, 0) : 0;
		if (uw && n)
			ui_add(uw, UI_LABEL, x, y + h, w, lines * fh, part);
		h += (lines + (int)blank - (n && blank ? 1 : 0)) * fh;
	}
	return h;
}

void ui_message(const char *title, const char *text)
{
	sound_event("asterisk");   /* (its icon is the information one: Windows' Asterisk) */
	int tw = 0;
	for (const char *l = text; l;) {   /* (as wide as its longest line) */
		const char *nl = strchr(l, '\n');
		int w = font_width(ui_plain, l, nl ? (int)(nl - l) : -1);
		if (w > tw)
			tw = w;
		l = nl ? nl + 1 : NULL;
	}
	int most = dlx(mon_pointer(ui_dpy).w) - 100;   /* (one too long for the screen, a path say, wraps) */
	tw = tw > most ? most : tw;
	int w = tw + 80 < 220 ? 220 : tw + 80, h = 60 + message_text(NULL, 0, 0, w - 70, text) + 20;
	UiWindow *uw = ui_window(title, w, h, 1);
	if (!uw)
		return;
	over_last_focused(uw);
	struct MsgCopy *mc = calloc(1, sizeof *mc);
	if (mc) {
		mc->title = strdup(title ? title : "");
		mc->text = strdup(text ? text : "");
		mc->b1 = strdup(_("OK"));
		uw->data = mc;
		uw->on_key = msg_key;
		uw->on_destroy = msg_destroy;
	}
	Widget *ic = ui_add(uw, UI_ICON, 14, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-information");
	message_text(uw, 58, 18, w - 70, text);
	Widget *ok = ui_add(uw, UI_BUTTON, (w - 75) / 2, h - 35, 75, 23, _("OK"));
	ok->is_default = ok->is_cancel = 1;
	ok->on_change = message_ok;
	uw->focus = ok;
	ui_show(uw);
}

struct Confirm { struct MsgCopy copy; void (*cb)(int yes, void *arg); void *arg; };

static void confirm_answer(UiWindow *uw, int yes)
{
	struct Confirm *c = uw->data;
	void (*cb)(int, void *) = c->cb;
	void *arg = c->arg;
	ui_close(uw);   /* (frees c: copied out first) */
	if (cb)
		cb(yes, arg);
}

static void confirm_yes(Widget *wd) { confirm_answer(wd->win, 1); }
static void confirm_no(Widget *wd) { confirm_answer(wd->win, 0); }
static void confirm_closed(UiWindow *uw) { confirm_answer(uw, 0); }

static void confirm_destroy(UiWindow *uw)
{
	struct Confirm *c = uw->data;
	if (c)
		msg_copy_free(&c->copy);
	free(c);
	uw->data = NULL;
}

void ui_confirm(const char *title, const char *text, const char *icon, const char *yes, const char *no,
                void (*cb)(int yes, void *arg), void *arg)
{
	struct Confirm *c = calloc(1, sizeof *c);
	if (!c)
		return;
	c->cb = cb;
	c->arg = arg;
	if (icon)   /* (its sound, as Windows' message boxes had: Question, Exclamation...) */
		sound_event(!strcmp(icon, "dialog-question") ? "question" : !strcmp(icon, "dialog-warning") ? "exclamation"
		            : !strcmp(icon, "dialog-error") ? "critical" : "asterisk");
	/* sized to the text: up to 360 wide, as many lines as it wraps to */
	int tw = font_width(ui_plain, text, -1), lw = tw < 300 ? tw : 300;
	int w = lw + 90 < 260 ? 260 : lw + 90, h = 70 + message_text(NULL, 0, 0, w - 70, text) + 10;
	UiWindow *uw = ui_window(title, w, h, 1);
	if (!uw) {
		free(c);
		return;
	}
	over_last_focused(uw);
	const char *yl = yes ? yes : _("Yes"), *nl = no ? no : _("No");
	c->copy.title = strdup(title ? title : "");
	c->copy.text = strdup(text ? text : "");
	c->copy.b1 = strdup(yl);
	c->copy.b2 = strdup(nl);
	uw->data = c;
	uw->on_key = msg_key;
	uw->on_close = confirm_closed;
	uw->on_destroy = confirm_destroy;
	Widget *ic = ui_add(uw, UI_ICON, 14, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "%s", icon ? icon : "dialog-question");
	message_text(uw, 58, 18, w - 70, text);
	int bw = 75;   /* (both as wide as the longer caption needs, 75 at least) */
	for (int i = 0; i < 2; i++) {
		int need = font_width(ui_plain, i ? nl : yl, -1) + 18;
		bw = need > bw ? need : bw;
	}
	Widget *y = ui_add(uw, UI_BUTTON, w / 2 - 5 - bw, h - 35, bw, 23, yl);
	Widget *n = ui_add(uw, UI_BUTTON, w / 2 + 5, h - 35, bw, 23, nl);
	y->is_default = 1;
	n->is_cancel = 1;
	y->on_change = confirm_yes;
	n->on_change = confirm_no;
	uw->focus = y;
	ui_show(uw);
}

/* ---------- Save, Don't Save, Cancel ---------- */

static struct { UiWindow *win; void (*cb)(int answer, void *arg); void *arg; } unsaved;

static void unsaved_answer(UiWindow *uw, int answer)
{
	void (*cb)(int, void *) = unsaved.cb;
	void *arg = unsaved.arg;
	ui_close(uw);   /* (gone before the answer's acted on: it may ask again, about another) */
	cb(answer, arg);
}

static void unsaved_save(Widget *wd) { unsaved_answer(wd->win, 1); }
static void unsaved_dont(Widget *wd) { unsaved_answer(wd->win, 0); }
static void unsaved_cancel(Widget *wd) { unsaved_answer(wd->win, -1); }
static void unsaved_closed(UiWindow *uw) { unsaved_answer(uw, -1); }

static void unsaved_gone(UiWindow *uw)
{
	(void)uw;
	unsaved.win = NULL;
}

int ui_asking_save(void)
{
	if (unsaved.win)
		XRaiseWindow(ui_dpy, unsaved.win->xwin);
	return unsaved.win != NULL;
}

int ui_ask_save(UiWindow *owner, const char *title, const char *text, void (*cb)(int answer, void *arg), void *arg)
{
	if (ui_asking_save())
		return 0;
	const char *const label[3] = {_("Save"), _("Don't Save"), _("Cancel")};
	void (*const clicked[3])(Widget *) = {unsaved_save, unsaved_dont, unsaved_cancel};
	int bw = 75, tw = ui_text_w(text, 0);   /* (all as wide as the longest caption needs) */
	for (int i = 0; i < 3; i++) {
		int need = ui_text_w(label[i], 0) + 18;
		bw = need > bw ? need : bw;
	}
	int w = (tw < 400 ? tw : 400) + 80, th = ui_text_lines(text, 400, 0) * 14;
	th = th < 32 ? 32 : th;   /* (its icon's height, at least) */
	w = w < 3 * bw + 32 ? 3 * bw + 32 : w;
	UiWindow *uw = ui_window(title, w, 14 + th + 14 + 23 + 12, 1);
	if (!uw)
		return 0;
	unsaved.win = uw, unsaved.cb = cb, unsaved.arg = arg;
	uw->on_close = unsaved_closed;
	uw->on_destroy = unsaved_gone;
	sound_event("question");
	Widget *ic = ui_add(uw, UI_ICON, 14, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-question");
	ui_add(uw, UI_LABEL, 58, 18, w - 70, th, text);
	int x = (w - 3 * bw - 12) / 2;
	for (int i = 0; i < 3; i++, x += bw + 6) {
		Widget *b = ui_add(uw, UI_BUTTON, x, 14 + th + 14, bw, 23, label[i]);
		b->on_change = clicked[i];
		b->is_default = i == 0, b->is_cancel = i == 2;
	}
	XSetTransientForHint(ui_dpy, uw->xwin, owner->xwin);
	ui_show(uw);
	return 1;
}
