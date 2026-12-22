/* The fonts Deskpad's own windows use, by item, as Display Properties > Appearance > Advanced sets them
 * (deskpad.conf [appearance]): font_<item> a family, font_<item>_size its size in points (as Windows 2000 had it:
 * Tahoma 8 is 11 pixels), font_title_bold whether the title bars' is bold. Unset: Tahoma 8, the title bars bold. */
#ifndef DESKPAD_FONTPREF_H
#define DESKPAD_FONTPREF_H

#include <stddef.h>

typedef enum {
	FP_WINDOW,   /* the text in windows and dialogs, the taskbar's */
	FP_TITLE,    /* title bars */
	FP_MENU,     /* menus, the Start menu and menu bars */
	FP_ICON,     /* the names under icons: the desktop's, Explorer's icon views */
	FP_COUNT
} FontItem;

#define FP_FAMILY "Tahoma"
#define FP_FALLBACK "Liberation Sans,DejaVu Sans"   /* (when the family isn't there, or lacks a character) */
#define FP_SIZE 8

/* what each item's size can be, in points (the windows' layouts are measured for these; bigger text everywhere is
   Accessibility Options' text size) */
int fontpref_min(FontItem it);
int fontpref_max(FontItem it);
int fontpref_px(int pt);   /* (points to pixels at 96 dots an inch, as the layouts are) */

typedef struct {
	char family[128];
	int size;   /* points */
	int bold;   /* (the title bars': the rest are plain, with a bold of their own where text is bold) */
} FontPref;

void fontpref_get(FontItem it, FontPref *out);   /* (read from deskpad.conf) */
const char *fontpref_key(FontItem it);           /* "window", "title"...: font_<key> in deskpad.conf */
/* a fontconfig pattern for the item: its family, then the fallbacks, at its size; bold or not */
void fontpref_pattern(const FontPref *p, int bold, char *out, size_t n);

/* the font families there are, each once, in the language's order, for a list to choose from (not the hidden ones, whose
   names begin with a dot): how many; the caller's to keep or free */
int fontpref_families(char ***out);

#endif
