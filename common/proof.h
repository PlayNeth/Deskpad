/* Proofing, as Word 2000 had it: words not in the dictionary underlined in red and mistakes of grammar in green as you
 * type, their corrections on the right-click menu, and Spelling and Grammar (F7), which goes through the text one at a
 * time. What an editor has to do: draw proof_spans under its text, put proof_menu's items above its own menu's, and
 * say how to read and change its text. Both kinds are off until they're turned on, in each program by itself. */
#ifndef DESKPAD_PROOF_H
#define DESKPAD_PROOF_H

#include "ui.h"

enum { PROOF_SPELL = 1, PROOF_GRAMMAR = 2 };

#define PROOF_MAX 1024   /* (mistakes looked at in one paragraph) */
typedef struct { int at, len, kind; } ProofSpan;   /* (bytes of the paragraph; kind: PROOF_*) */

/* An editor's text, a paragraph at a time. A place (pos) is the editor's own count (bytes, characters); inside a
   paragraph, it's bytes of its UTF-8 */
typedef struct ProofHost {
	UiWindow *owner;
	void *arg;
	/* the paragraph pos is in: its text (malloc'd, n bytes), where it starts, the byte of it pos is at, and where the
	   next one starts (-1: it's the last) */
	char *(*text)(void *arg, long pos, long *start, int *at, long *next, int *n);
	int (*wanted)(void *arg, long start, const ProofSpan *s);   /* (NULL: everything is; code, say, isn't) */
	void (*show)(void *arg, long start, int at, int len);       /* selected, in view */
	long (*replace)(void *arg, long start, int at, int len, const char *with);   /* (how much longer the text is now) */
	long (*caret)(void *arg);
	int menu_only;   /* (no Spelling and Grammar window for it, and no grammar: Sticky Notes) */
} ProofHost;

/* what's checked as you type; redraw() when something more is known; kept() after the menu turned one on or off, for
   the program to save */
void proof_start(int kinds, void (*redraw)(void), void (*kept)(int kinds));
int proof_kinds(void);

/* a paragraph's mistakes, in order (spelling, then grammar); how many */
int proof_spans(const char *s, int n, int kinds, ProofSpan *out, int max);
/* the wavy underline, along y and the pixel below it */
void proof_wave(Drawable d, int x0, int x1, int y, RGB c);
RGB proof_colour(int kind, int dark);

/* the items for the mistake at a place (none there: 0), a separator after them; and the ones for a menu of the
   program's: Spelling and Grammar..., the two switches, the languages. Their ids are this file's own */
enum { PROOF_ID = 0x6000, PROOF_ITEMS = 12, PROOF_TOOLS = 5 };
int proof_menu(const ProofHost *h, long pos, UiMenuItem *m);
int proof_tools(const ProofHost *h, UiMenuItem *m);
int proof_chosen(const ProofHost *h, int id);   /* 1: it was one of them */
void proof_dialog(const ProofHost *h);
void proof_forget(UiWindow *owner);   /* (its window closing) */

#endif
