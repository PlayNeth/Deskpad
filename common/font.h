/* Text: fontconfig picks the font, FreeType draws the glyphs, XRender puts them on screen
 * (what Xft does, without needing it). */
#ifndef DESKPAD_FONT_H
#define DESKPAD_FONT_H

#include <X11/Xlib.h>
#include <stddef.h>
#include "draw.h"

typedef struct BFont BFont;

BFont *font_open(Display *dpy, const char *pattern);
/* a font file itself (index: which face of a collection), that many pixels tall */
BFont *font_open_file(Display *dpy, const char *file, int index, int px);
/* a font only to be measured, and for its letters' outlines (a page being laid out, a PDF): FONT_EM pixels tall, its
   letters as they were designed (no hinting, kerned), nothing of it on the screen */
#define FONT_EM 1000
BFont *font_open_exact(Display *dpy, const char *pattern);
/* how text is set in one: each glyph, of which face, where (in FONT_EM parts of its size, y upwards), and the byte its
   character is at; returns how many (512 at most) */
typedef struct { int face, x, y, adv, cluster; unsigned gid; } FontGlyph;
int font_glyphs(BFont *f, const char *s, int len, FontGlyph *out, int max, int *width);
/* drawn at its true size and places (px: how tall, logical pixels, and parts of one; x, y its baseline's start): each
   letter to a quarter of a pixel, so words are as far apart on the screen as on paper */
void font_draw_exact(BFont *f, const Surface *d, double x, double y, double px, RGB c, const char *s, int len);
const char *font_face_file(const BFont *f, int face, int *index);   /* (index: fontconfig's: a variable font's kind above 16 bits) */
void *font_face_ft(const BFont *f, int face);                       /* (its FT_Face) */
void font_close(BFont *f);
int font_ascent(const BFont *f);
int font_height(const BFont *f);
/* from one line's baseline to the next as the font would have it: its height and the room it asks for between
 * lines (text in a window is set closer, at font_height) */
int font_line_height(const BFont *f);
/* its letters shaped as drawn, fitted to the pixels up and down only, not snapped to them sideways: a little
 * heavier and rounder than the interface's text, easier on a screenful of it. Asked for before anything is drawn. */
void font_set_light(BFont *f, int light);
/* width in pixels of the first `len` bytes of UTF-8 text (len < 0: all of it) */
int font_width(BFont *f, const char *s, int len);
/* draw at baseline y */
void font_draw(BFont *f, const Surface *d, int x, int y, RGB c, const char *s, int len);
/* a line under the character at byte `byte` of the text, as font_draw puts the text at x, y (its baseline): where
   that character is drawn, whatever the text's direction (an access key's underline) */
void font_underline(BFont *f, const Surface *d, int x, int y, RGB c, const char *s, int len, int byte);
/* draw within maxw pixels, ending in "..." when it doesn't fit; returns the width drawn */
int font_draw_fit(BFont *f, const Surface *d, int x, int y, int maxw, RGB c, const char *s);
/* text drawn a line at a time (wrapped): the paragraph the lines come from, so each is laid out as part of it (its
   direction and levels from the whole of it, as Unicode's bidirectional algorithm has lines); the lines, drawn in
   order, are pieces of it (or copies of them). font_paragraph(NULL, 0) after them: each text its own again. */
void font_paragraph(const char *s, int len);
/* a line may break before byte i of s (not at a space: wrapping takes those already), as Chinese and Japanese break
   between their characters, keeping the rules that no line start with a closing mark (。、」) or end with an opening
   one (「); 0 for anything else, and inside a character's bytes */
int font_break_before(const char *s, int i);
/* how much of s (len bytes; -1: to its end) goes on a line maxw wide: to its end or its line break if that fits; else to
   the last space, or place between Chinese/Japanese characters, that does; else as many whole characters as do (one at
   least). The spaces after it are the caller's to skip */
int font_line(BFont *f, const char *s, int len, int maxw);
/* a text's lines, broken at spaces and line breaks alone (a word wider than maxw has a line to itself, past its end): into
   buf, n bytes, each ended by a 0, and lines, where each begins. How many, max at most */
int font_words(BFont *f, const char *t, int maxw, char *buf, size_t n, const char **lines, int max);
int font_break_between(unsigned a, unsigned b);   /* (the same, for two characters' code points: a, then b) */
/* the text's direction, from its first letter that has one (Unicode's rule for a paragraph): 1 right to left */
int font_text_rtl(const char *s, int len);
/* s is an emoji the color emoji font has, as one picture (one made of several characters may not be, in a font older than it) */
int font_emoji_one(BFont *f, const char *s);

#endif
