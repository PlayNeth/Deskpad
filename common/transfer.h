/* What the boxes that show files on their way have in common (Explorer's copying one, the Archives' one). */
#ifndef DESKPAD_TRANSFER_H
#define DESKPAD_TRANSFER_H

#include "ui.h"

/* a page flying from one thing to the other, as Windows' did: step goes up by one each time it's drawn */
void transfer_fly(Widget *wd, Surface *s, int step, const char *from, const char *to, const char *page);
/* "3 Minutes Remaining", going by how it's gone so far (ms); "": it can't be told yet */
void transfer_left(char *out, size_t n, long long done, long long total, long long ms);

#endif
