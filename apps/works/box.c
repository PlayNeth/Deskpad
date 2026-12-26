/* The small boxes of Deskpad Works' programs (box.h). */
#include "box.h"
#include "../../common/i18n.h"

#include <X11/Xutil.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

double num(const char *t)
{
	char b[64];
	snprintf(b, sizeof b, "%.63s", t);
	for (char *p = b; *p; p++)
		if (*p == ',')
			*p = '.';
	double v = strtod(b, NULL);
	return isfinite(v) ? v : 0;   /* ("nan" and "inf" are numbers to strtod) */
}

void say(char *o, size_t n, double v)
{
	snprintf(o, n, "%.2f", v);
	size_t l = strlen(o);
	while (l && o[l - 1] == '0')
		o[--l] = 0;
	if (l && o[l - 1] == '.')
		o[--l] = 0;
	char *p = strchr(o, '.');
	if (p)
		*p = *i18n_radix();
}

int widest(const char *const *t, int n)
{
	int w = 0;
	for (int i = 0; i < n; i++) {
		int k = ui_text_w(t[i], 0);
		w = k > w ? k : w;
	}
	return w;
}

void shut(Widget *w) { ui_close(w->win); }

void ok_cancel(UiWindow *u, void (*ok)(Widget *))
{
	Widget *b = ui_add(u, UI_BUTTON, u->w - 12 - 156, u->h - 35, 75, 23, _("OK"));
	b->on_change = ok, b->is_default = 1;
	b = ui_add(u, UI_BUTTON, u->w - 12 - 75, u->h - 35, 75, 23, _("Cancel"));
	b->on_change = shut, b->is_cancel = 1;
}

void box_shows(Widget *w, const char *t)
{
	static struct { Widget *w; char *t; } extra[4];   /* (what was put on top of each) */
	int e = 0;
	for (int i = 0; i < w->nitems; i++)
		if (!strcmp(w->items[i], t)) {
			if (w->value != i)
				w->value = i, ui_damage(w);
			return;
		}
	while (e < 3 && extra[e].w && extra[e].w != w)
		e++;
	int n = w->nitems, skip = extra[e].w == w && n && !strcmp(w->items[0], extra[e].t);
	const char **v = malloc((size_t)(n + 1) * sizeof *v);
	char **own = malloc((size_t)(n + 1) * sizeof *own);
	if (!v || !own)
		abort();
	v[0] = t;
	for (int i = skip; i < n; i++)
		v[i - skip + 1] = own[i] = strdup(w->items[i]);
	ui_set_items(w, v, n - skip + 1);
	for (int i = skip; i < n; i++)
		free(own[i]);
	free(own), free(v), free(extra[e].t);
	extra[e].w = w, extra[e].t = strdup(t), w->value = 0;
	ui_damage(w);
}

UiWindow *small;
void small_gone(UiWindow *u) { (void)u, small = NULL; }
int small_open(UiWindow *over, const char *title, int w, int h)
{
	if (small)
		ui_close(small);
	if (!(small = ui_window(title, w, h, 1)))
		return 0;
	small->on_destroy = small_gone;
	XSetTransientForHint(ui_display(), small->xwin, over->xwin);
	return 1;
}
