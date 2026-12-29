/* deskpad-fonts: the folder (main.c) and one font shown (viewer.c). */
#ifndef DESKPAD_FONTS_H
#define DESKPAD_FONTS_H

#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "ui.h"

#include <stddef.h>

/* main.c */
void fonts_again(void);               /* (a font came or went: looked for again, and the folder with it) */
int fonts_has(const char *file);      /* (that file's one of the fonts installed) */

/* viewer.c */
/* one font shown (as: what to call it, NULL being the name the file says: a variable font's say only the one). NULL: it can't be,
   and that's said */
UiWindow *font_view(const char *file, int index, const char *as);
/* the file copied into the user's fonts; 0 with the reason when it couldn't be */
int font_install(const char *path, char *why, size_t n);

#endif
