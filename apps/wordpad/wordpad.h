/* deskpad-wordpad: what the document (doc.c), its files (rtf.c) and the window (main.c) share. */
#ifndef DESKPAD_WORDPAD_H
#define DESKPAD_WORDPAD_H

#include <stdint.h>

/* how a character looks: a font, a size in points, bold, italic, underlined, a colour (0xRRGGBB) */
enum { S_BOLD = 1, S_ITALIC = 2, S_UNDER = 4 };
typedef struct { char family[64]; int size; unsigned flags; uint32_t color; } Style;

/* how a paragraph is set: to the left, the middle or the right; with a bullet before it */
enum { P_LEFT, P_CENTER, P_RIGHT, P_ALIGN = 3, P_BULLET = 4 };

/* a character of the document: what it is, which style it's in; a new line, which ends a paragraph, says how
   that paragraph is set (and its style is what's typed into the paragraph while it's empty) */
typedef struct { uint32_t cp; uint16_t style; uint8_t para; } Ch;

typedef struct Edit Edit;

typedef struct {
	Ch *ch;               /* the last one is always a new line: the last paragraph's end, which stays */
	int n, cap;
	Style *styles;
	int nstyles, styles_cap;
	int *style_slots, nslots;   /* (the styles by a hash of them: each one's number, -1 for none) */
	Edit *undo, *redo;    /* what was done, the last first; what was taken back */
	int nundo, nredo, group;
	int changed;          /* since it was saved */
} Doc;

void doc_init(Doc *d);
void doc_free(Doc *d);
int doc_style(Doc *d, const Style *s);   /* the style's number (made, when it's new) */
/* `del` characters at pos taken out and `nins` put in, kept to be undone. Changes made without doc_group()
   between them are undone as one. */
int doc_replace(Doc *d, int pos, int del, const Ch *ins, int nins);   /* (0: nothing was changed) */
void doc_group(Doc *d);
/* the last change taken back, or done again: where the caret goes, or -1 when there was nothing */
int doc_undo(Doc *d);
int doc_redo(Doc *d);
void doc_forget_undo(Doc *d);

/* files: 0 when it worked */
int rtf_load(Doc *d, const char *path);
int rtf_save(const Doc *d, const char *path);
int txt_load(Doc *d, const char *path);
int txt_save(const Doc *d, const char *path);
int utf8_put(uint32_t c, char *out);
uint32_t utf8_get(const unsigned char **p, const unsigned char *e);

#endif
