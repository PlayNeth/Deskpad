/* deskpad-cmd: the terminal itself, apart from any window: the screen of character cells, what was scrolled off
 * its top, and the reading of what a program writes to it (the escape sequences of a VT100 and the xterm that
 * programs expect of "xterm-256color"). term.c keeps it; main.c draws it and types into it. */
#ifndef DESKPAD_TERM_H
#define DESKPAD_TERM_H

#include <stddef.h>
#include <stdint.h>

enum {
	A_BOLD = 1, A_UNDER = 2, A_REVERSE = 4, A_DIM = 8, A_ITALIC = 16, A_INVISIBLE = 32, A_STRIKE = 64,
	A_WIDE = 128   /* the left half of a character two cells wide (the right half: c == CELL_RIGHT) */
};
#define CELL_RIGHT 0xffffffffu
/* a colour: one of the 256, the screen's own (text or background), or any at all */
#define COL_DEFAULT 0x01000000u
#define COL_RGB 0x02000000u   /* | 0xrrggbb */

typedef struct {
	uint32_t c;        /* the character (0: nothing written there) */
	uint32_t fg, bg;
	uint8_t attr;
} Cell;

typedef struct Term Term;

/* out: what the terminal answers a program that asks it something (written to the program) */
Term *term_new(int cols, int rows, int history, void (*out)(const char *s, size_t n));
void term_free(Term *t);
void term_resize(Term *t, int cols, int rows);
void term_feed(Term *t, const char *s, size_t n);
int term_cols(const Term *t);
int term_rows(const Term *t);
/* the lines there are, counted from the first ever written: the oldest kept, and the screen's top one. A line's
   number stays its own as others scroll off (a selection is held by them). */
long term_first(const Term *t);
long term_top(const Term *t);
/* a line's cells (NULL: it's gone), how many */
const Cell *term_line(const Term *t, long line, int *n);
void term_cursor(const Term *t, int *x, int *y, int *visible);
void term_clear_history(Term *t);
/* what programs have asked of the keyboard and the mouse */
int term_app_cursor(const Term *t);      /* the arrows send SS3 */
int term_app_keypad(const Term *t);
int term_bracketed(const Term *t);       /* a paste is wrapped in ESC [200~ ... ESC [201~ */
int term_mouse(const Term *t);           /* 0 none, 1000 presses, 1002 and drags, 1003 and all motion */
int term_mouse_sgr(const Term *t);
int term_alt_screen(const Term *t);
/* the title a program set (NULL: none since last asked), and whether it rang the bell */
const char *term_title(Term *t);
int term_bell(Term *t);

#endif
