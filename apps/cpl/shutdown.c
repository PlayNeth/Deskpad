/* The Shut Down dialog (Start > Shut Down...) and Log Off's question (Start > Log Off...), as Windows
 * 2000 had them: the banner across the top, a picture, "What do you want the computer to do?" and a
 * list of what it can do (only what this computer can), with a word on each. The last choice is
 * remembered. */
#include "cpl.h"

#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BANNER_H 62

typedef struct { const char *id, *label, *desc; } Choice;

static Choice choices[5];
static int nchoices;
static Widget *combo, *desc;
static char logoff_label[128];
static BFont *banner_big;

static const char *user_name(void)
{
	const char *u = getenv("USER");
	if (!u || !*u) {
		struct passwd *pw = getpwuid(getuid());
		u = pw ? pw->pw_name : "you";
	}
	return u;
}

/* the banner: Windows 2000 had its logo; this is Deskpad's name on the caption gradient */
static void draw_banner(Widget *wd, Surface *s)
{
	gradient(s, wd->x, wd->y, wd->w, wd->h - 4, (RGB){0, 0, 0}, C_ACTIVE1, 0);
	fill(s->pm, wd->x, wd->y + wd->h - 4, wd->w, 4, C_ACTIVE2);
	BFont *b = banner_big ? banner_big : ui_font(1);
	int base = wd->y + (wd->h - 4) / 2 + font_ascent(b) / 2;
	font_draw(b, s, wd->x + 74, base, C_CAPTEXT, "Deskpad", -1);
	/* Deskpad's mark: a little writing pad, ruled, with its rings along the top */
	int px = wd->x + 32, py = wd->y + 13;
	fill(s->pm, px + 2, py + 2, 26, 32, (RGB){0, 0, 40});   /* (its shadow) */
	fill(s->pm, px, py, 26, 32, (RGB){255, 250, 225});
	for (int k = 0; k < 5; k++)
		fill(s->pm, px + 3, py + 10 + k * 4, 20, 1, (RGB){120, 160, 220});
	fill(s->pm, px + 6, py + 4, 1, 27, (RGB){220, 80, 80});
	for (int k = 0; k < 4; k++)
		fill(s->pm, px + 3 + k * 6, py - 2, 3, 5, C_SHADOW);
}

static void draw_glyph(Widget *wd, Surface *s)
{
	glyph_draw(wd->value, s->pm, wd->x, wd->y);
}

static void chosen(Widget *wd)
{
	if (wd->value >= 0 && wd->value < nchoices) {
		ui_set_text(desc, choices[wd->value].desc);
		ui_damage(desc);
	}
}

static void ok(Widget *wd)
{
	int i = combo->value;
	if (i < 0 || i >= nchoices)
		return;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set(c, "shutdown", "last", choices[i].id);
	config_save(c, path);
	config_free(c);
	const char *what = choices[i].id;
	ui_close(wd->win);
	session_do(what);
}

static void cancel(Widget *wd)
{
	ui_close(wd->win);
}

static void fonts(void)
{
	if (!banner_big)
		banner_big = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=24:bold");
}

void shutdown_dialog_open(void)
{
	fonts();
	nchoices = 0;
	int in_deskpad = deskpad_running();
	snprintf(logoff_label, sizeof logoff_label, _("Log off %s"), user_name());
	if (in_deskpad)
		choices[nchoices++] = (Choice){"logoff", logoff_label,
		                               _("Ends your session, leaving the computer running on full power.")};
	if (power_can("PowerOff"))
		choices[nchoices++] = (Choice){"poweroff", _("Shut down"),
		                               _("Ends your session and shuts down the computer, so that you can safely turn off power.")};
	if (power_can("Reboot"))
		choices[nchoices++] = (Choice){"reboot", _("Restart"), _("Ends your session, shuts down, and starts the computer again.")};
	if (power_can("Suspend"))
		choices[nchoices++] = (Choice){"suspend", _("Stand by"),
		                               _("Maintains your session, keeping the computer running on low power with data still in memory.")};
	if (power_can("Hibernate"))
		choices[nchoices++] = (Choice){"hibernate", _("Hibernate"),
		                               _("Saves your session and turns off the computer. The next time you turn it on, your "
		                               "session is restored.")};
	UiWindow *uw = ui_window(_("Shut Down Deskpad"), 400, 214, 1);
	if (!uw)
		return;
	glyph_set_window_icon(uw, G_SHUTDOWN);
	ui_add(uw, UI_CUSTOM, 0, 0, 400, BANNER_H, "")->draw = draw_banner;
	Widget *g = ui_add(uw, UI_CUSTOM, 14, BANNER_H + 14, 32, 32, "");
	g->draw = draw_glyph;
	g->value = G_SHUTDOWN;
	ui_add(uw, UI_LABEL, 62, BANNER_H + 12, 320, 16, _("What do you want the computer to do?"));
	combo = ui_add(uw, UI_COMBO, 62, BANNER_H + 32, 230, 21, "");
	const char *labels[5];
	for (int i = 0; i < nchoices; i++)
		labels[i] = choices[i].label;
	ui_set_items(combo, labels, nchoices);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	const char *last = config_get(c, "shutdown", "last", "poweroff");
	combo->value = 0;
	for (int i = 0; i < nchoices; i++)
		if (!strcmp(choices[i].id, last))
			combo->value = i;
	config_free(c);
	combo->on_change = chosen;
	desc = ui_add(uw, UI_LABEL, 62, BANNER_H + 60, 320, 46, nchoices ? choices[combo->value].desc : "");
	Widget *okb = ui_add(uw, UI_BUTTON, 400 - 14 - 75 - 6 - 75, 214 - 35, 75, 23, _("OK"));
	Widget *cb = ui_add(uw, UI_BUTTON, 400 - 14 - 75, 214 - 35, 75, 23, _("Cancel"));
	okb->is_default = 1;
	okb->disabled = !nchoices;
	cb->is_cancel = 1;
	okb->on_change = ok;
	cb->on_change = cancel;
	uw->focus = combo;
	ui_show(uw);
}

static void logoff_yes(Widget *wd)
{
	ui_close(wd->win);
	session_do("logoff");
}

void logoff_dialog_open(void)
{
	UiWindow *uw = ui_window(_("Log Off Deskpad"), 312, 112, 1);
	if (!uw)
		return;
	glyph_set_window_icon(uw, G_LOGOFF);
	Widget *g = ui_add(uw, UI_CUSTOM, 16, 16, 32, 32, "");
	g->draw = draw_glyph;
	g->value = G_LOGOFF;
	ui_add(uw, UI_LABEL, 62, 24, 236, 16, _("Are you sure you want to log off?"));
	Widget *yes = ui_add(uw, UI_BUTTON, 312 / 2 - 80, 112 - 35, 75, 23, _("Log Off"));
	Widget *no = ui_add(uw, UI_BUTTON, 312 / 2 + 5, 112 - 35, 75, 23, _("Cancel"));
	yes->is_default = 1;
	no->is_cancel = 1;
	yes->on_change = logoff_yes;
	no->on_change = cancel;
	yes->disabled = !deskpad_running();   /* (only Deskpad's own session ends from here) */
	uw->focus = yes;
	ui_show(uw);
}
