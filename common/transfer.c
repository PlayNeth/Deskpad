/* What the boxes that show files on their way have in common. */
#include "transfer.h"
#include "i18n.h"
#include "icons.h"

#include <stdio.h>

void transfer_fly(Widget *wd, Surface *s, int step, const char *from, const char *to, const char *page)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	icons_show(s, from, wd->x, wd->y + 4, 32);
	icons_show(s, to, wd->x + wd->w - 32, wd->y + 4, 32);
	int span = wd->w - 64, t = step % 12, px = wd->x + 24 + span * t / 11;
	int arc = (t - 6) * (t - 6) - 36, py = wd->y + 12 + arc / 3;   /* (up and over) */
	icons_show(s, page, px, py, 16);
}

void transfer_left(char *out, size_t n, long long done, long long total, long long ms)
{
	*out = 0;
	if (done <= 0 || total <= done || ms <= 1500)
		return;
	long long left = (long long)((double)(total - done) * (double)ms / (double)done / 1000.0) + 1;
	if (left >= 120)
		snprintf(out, n, P_("%lld Minute Remaining", "%lld Minutes Remaining", (left + 59) / 60), (left + 59) / 60);
	else
		snprintf(out, n, P_("%lld Second Remaining", "%lld Seconds Remaining", left), left);
}
