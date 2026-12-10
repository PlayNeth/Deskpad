/* The window that shows how far a tool is. */
#define _GNU_SOURCE
#include "archive.h"
#include "../common/i18n.h"

#include <stdio.h>
#include <string.h>

static UiWindow *pw;
static Widget *p_text, *p_file, *p_bar;
static int p_total, p_done, p_phase;
static void (*p_cancel)(void);

static void draw_bar(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	int iw = wd->w - 4, bw = 8, step = 10, n = iw / step;   /* (Windows 2000's bar: blocks) */
	if (p_total > 0) {
		int lit = (int)((long long)n * (p_done < p_total ? p_done : p_total) / p_total);
		for (int i = 0; i < lit; i++)
			fill(s->pm, wd->x + 2 + i * step, wd->y + 2, bw, wd->h - 4, C_SELECT);
	} else   /* (how much there is isn't known: a few blocks going round) */
		for (int i = 0; i < 5; i++)
			fill(s->pm, wd->x + 2 + (p_phase + i) % (n ? n : 1) * step, wd->y + 2, bw, wd->h - 4, C_SELECT);
}

static void tick(void *arg)
{
	(void)arg;
	if (!pw)
		return;
	p_phase++;
	ui_damage(p_bar);
	ui_timer(120, tick, NULL);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	if (p_cancel)
		p_cancel();
}

static void p_closed(UiWindow *uw)   /* (its close button: Cancel) */
{
	(void)uw;
	cancel_clicked(NULL);
}

static void p_gone(UiWindow *uw)
{
	(void)uw;
	pw = NULL;
	ui_timer_cancel(tick, NULL);
}

void progress_open(UiWindow *owner, const char *title, const char *text, int total, void (*cancel)(void))
{
	if (pw) {   /* (one step after another: the same window goes on) */
		ui_timer_cancel(tick, NULL);
		p_total = total, p_done = 0, p_cancel = cancel;
		ui_set_text(p_text, text);
		ui_set_text(p_file, "");
		ui_redraw(pw);
		if (!total)
			ui_timer(120, tick, NULL);
		return;
	}
	pw = ui_window(title, 380, 126, 1);
	if (!pw)
		return;
	pw->on_close = p_closed;
	pw->on_destroy = p_gone;
	p_total = total, p_done = 0, p_phase = 0, p_cancel = cancel;
	p_text = ui_add(pw, UI_LABEL, 14, 12, 352, 16, text);
	p_file = ui_add(pw, UI_LABEL, 14, 32, 352, 16, "");
	p_bar = ui_add(pw, UI_CUSTOM, 14, 56, 352, 18, "");
	p_bar->draw = draw_bar;
	Widget *c = ui_add(pw, UI_BUTTON, 380 - 14 - 75, 126 - 12 - 23, 75, 23, _("Cancel"));
	c->on_change = cancel_clicked;
	c->is_cancel = 1;
	if (owner)
		XSetTransientForHint(ui_display(), pw->xwin, owner->xwin);
	ui_show(pw);
	if (!total)
		ui_timer(120, tick, NULL);
}

void progress_step(const char *line)
{
	if (!pw)
		return;
	p_done++;
	/* (the tools' "- name", "x name", "Extracting  name": the name alone) */
	const char *s = line;
	if ((s[0] == '-' || s[0] == 'x' || s[0] == 'a' || s[0] == '+' || s[0] == 'U' || s[0] == 'T') && s[1] == ' ')
		s += 2;
	else if (!strncmp(s, "Extracting  ", 12) || !strncmp(s, "Creating    ", 12))
		s += 12;
	const char *base = strrchr(s, '/');
	char t[512];
	snprintf(t, sizeof t, "%s", base && base[1] ? base + 1 : s);
	char *ok = strstr(t, "  OK");   /* (unrar's) */
	if (ok)
		*ok = 0;
	for (size_t n = strlen(t); n && (t[n - 1] == ' ' || t[n - 1] == '\b'); )
		t[--n] = 0;
	if (strcmp(p_file->text, t)) {
		ui_set_text(p_file, t);
		ui_damage(p_file);
	}
	ui_damage(p_bar);
}

void progress_close(void)
{
	if (pw) {
		UiWindow *w = pw;
		pw = NULL;
		ui_timer_cancel(tick, NULL);
		w->on_destroy = NULL;
		ui_close(w);
	}
}
