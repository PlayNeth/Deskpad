/* What Deskpad Works' programs have in common: their toolbars and the pictures on them, and the colours to choose. */
#ifndef WORKS_TOOLS_H
#define WORKS_TOOLS_H
#include "colorfield.h"
#include "ui.h"

#define TOOLS_H 30   /* (a toolbar's height) */
enum { W_SEP, W_ROOM,   /* a groove; room for a box of the program's own (its width in w) */
       W_NEW, W_OPEN, W_SAVE, W_PRINT, W_PREVIEW, W_FIND, W_CUT, W_COPY, W_PASTE, W_PAINTER, W_UNDO, W_REDO, W_SUM, W_SORT_UP, W_SORT_DOWN,
       W_FILTER, W_FREEZE, W_CHART, W_BOLD, W_ITALIC, W_UNDER, W_LEFT, W_CENTER, W_RIGHT, W_VALIGN, W_WRAP, W_MERGE, W_MONEY, W_PERCENT, W_THOUSANDS,
       W_MORE_DEC, W_LESS_DEC, W_BORDERS, W_FILL, W_COLOR,
       W_JUSTIFY, W_BULLETS, W_NUMBERS, W_OUTDENT, W_INDENT, W_TABLE, W_PICTURE, W_LINK, W_MARKER, W_SPELL, W_MARKS,
       W_SLIDE, W_DESIGN, W_PLAY, W_POINTER, W_LINE, W_ARROW, W_BOX, W_OVAL, W_TEXTBOX, W_SHAPES, W_PEN, W_WEIGHT, W_SHADOW, W_GROW, W_SHRINK,
       W_SIDE, W_PREV, W_NEXT, W_ZOOM_IN, W_ZOOM_OUT, W_FIT_WIDE, W_FIT_PAGE, W_HAND, W_STRIKE, W_INK, W_NOTE, W_SIGN, W_COUNT };
enum { TOOL_ON = 1, TOOL_OFF = 2 };

typedef struct { int id, w; const char *tip; } Tool;   /* (w: only for W_ROOM; tip: N_("...")) */
typedef struct {
	unsigned (*state)(int id);                       /* (TOOL_...) */
	void (*run)(int id, int arrow, int times, int x_root, int y_root);   /* (arrow: the one beside it, for its menu, to open at x, y; times: 2 for a double click) */
	void (*tip)(const char *text);                   /* what the pointer's on; NULL: nothing */
	RGB fill, color, pen;                            /* (the last chosen, under those buttons) */
	char money[16];                                  /* (the currency on its button) */
} ToolHost;

Widget *tools_add(UiWindow *win, int y, const Tool *t, int n, ToolHost *host);
int tools_x(const Widget *bar, int i);               /* (where the i-th is: for what goes in a W_ROOM) */

int tools_shown(const Widget *bar, int i);           /* (0: there's no room for it: it's in the menu at the bar's end) */

/* a palette dropped down from a button: chosen(c), or -1 for the usual; nothing when it's let go */
void palette_open(UiWindow *win, int x, int y, const char *usual, int now, void (*chosen)(int c));
void color_dialog(UiWindow *owner, int now, void (*chosen)(int c));   /* (any colour at all) */
int palette_event(XEvent *e);                        /* (first look at every event: 1: it was its) */
void palette_draw(UiWindow *win, Surface *s);        /* (over everything else) */
void swatches_show(Surface *s, int x, int y, int now);   /* (its colours alone, 160 x 100; now: marked) */
int swatches_at(int x, int y);                           /* (the colour there, or -1) */
void swatch_button(Surface *s, const Widget *w, int some, uint32_t c);   /* (a button with a colour on it, the palette's to open; some 0: with none) */

void works_aside(UiWindow *box, UiWindow *owner, int x, int y, int w, int h);   /* (a box off what was found, there in its owner) */

void follow_link(const char *to);                     /* (opened, as the desktop opens what's of its kind) */

/* the grid a table's button (the bar's i-th) drops down, as many rows and columns as are swept over: table() with those, or
   another() to have them asked. Its events and its drawing are as the palette's */
void sweep_open(UiWindow *win, const Widget *bar, int i, void (*table)(int rows, int cols), void (*another)(void));
void sweep_close(void);
int sweep_event(XEvent *e);
void sweep_draw(UiWindow *win, Surface *s);

/* the status bar: what the pointer's on (a ToolHost's tip), said there instead of the rest; "" when there's nothing */
void works_tips_in(Widget *status);
void works_tip(const char *t);
const char *works_tip_now(void);
/* the zoom's menu: seven of them, and one that fits (its name; NULL: there's none). zoom: the one that's on, 0 for the one that
   fits; how many items it makes. And that menu over the status bar, at x along it */
int works_zooms(UiMenuItem *m, const int *zooms, int zoom, int id, const char *fits, int fits_id);
void works_menu_over(Widget *status, int x, const UiMenuItem *m, int n, void (*run)(UiWindow *uw, int id));

void works_cursor(UiWindow *win, int shape);         /* (the pointer's: XC_...; -1: the usual) */
void works_place(const char *path, char *dir, size_t n);   /* (where a file's boxes begin: at path, or the documents when there's none) */
int works_inches(void);                              /* (the country measures in them) */

/* a font by its family and size in the screen's pixels, kept open (family "": the interface's own fallback) */
void works_pattern(char *out, size_t n, const char *family, int bold, int italic);   /* (fontconfig's words for it) */
BFont *works_font(const char *family, int px, int bold, int italic);
#endif
