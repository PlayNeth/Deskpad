/* Deskpad Write's document: paragraphs one after another, a table's too (each says which cell it's in), with how their
 * letters look and how they're set kept in pools. Three texts: the body, the header and the footer. No window here. */
#ifndef WRITE_TEXT_H
#define WRITE_TEXT_H
#include "util.h"
#include <stddef.h>
#include <stdint.h>

/* ---- how letters look ---- */
enum { L_BOLD = 1, L_ITALIC = 2, L_UNDER = 4, L_STRIKE = 8, L_SUP = 16, L_SUB = 32, L_CAPS = 64, L_SMALL = 128 };
enum { FIELD_NONE, FIELD_PAGE, FIELD_PAGES, FIELD_DATE, FIELD_TIME, FIELD_FILE, FIELD_TITLE, FIELD_SUM, FIELD_KINDS, FIELD_NOTE = FIELD_KINDS, FIELD_MARK, FIELD_POINT };   /* (SUM: an equation, whose text is in what's kept of it; NOTE: a footnote's or an endnote's number, in the text; MARK: its own, where it is; POINT: only while an .odt is written) */
#define AUTO_COLOR 0xff000000u           /* (the text's own colour; a background: none) */
typedef struct {
	char font[48];
	uint16_t size;                   /* (half points) */
	uint16_t flags;
	uint32_t color, back;            /* (0xRRGGBB, or AUTO_COLOR) */
	uint32_t link;                   /* (an address: doc->word, 0: none) */
	uint16_t pic, field, drawn, note;   /* (this character is a picture: doc->pic + 1; or something worked out: FIELD_; or what's drawn: doc->drawn + 1; note: whose number it is, doc->note + 1) */
	int32_t pw, ph;                  /* (the picture's size: twips) */
	uint16_t rev;                    /* (put in or taken out, on the record: doc->rev + 1; 0: it's just there) */
	uint16_t kept;                   /* (an equation, or what the picture it is stands for: doc->kept + 1) */
} Look;
#define OBJECT "\xef\xbf\xbc"            /* (U+FFFC: what stands for a picture, a field, a shape) */

/* ---- how paragraphs are set (twips: 1440 an inch) ---- */
enum { A_START, A_CENTER, A_END, A_JUSTIFY };
enum { TAB_LEFT, TAB_CENTER, TAB_RIGHT, TAB_DECIMAL };
enum { SP_TIMES, SP_EXACT, SP_LEAST };
#define MAX_TABS 12
typedef struct { int32_t at; uint8_t kind, dots; } TabStop;   /* (dots: filled with them up to it) */
typedef struct {
	int32_t left, right, first, before, after;
	int32_t line;                    /* (between lines: 240 a line for SP_TIMES, else twips) */
	uint8_t spacing, align, rtl, keep, whole, breaks, tight;   /* (tight: no room between it and another of its style; rtl: right to left; keep: with the next; whole: its lines together; breaks: a page before) */
	uint8_t level, ntab;
	uint16_t list, style;            /* (doc->list + 1; doc->style) */
	uint32_t fill, rule;             /* (behind it; a line under it: colours, or AUTO_COLOR) */
	TabStop tab[MAX_TABS];
} Set;

typedef struct { char name[64], id[64]; Look look; Set set; int outline, used; } Style;   /* (outline: 1 for a heading of the first level...; 0) */
enum { ST_NORMAL, ST_TITLE, ST_SUBTITLE, ST_H1, ST_H2, ST_H3, ST_H4, ST_QUOTE, ST_OWN };

enum { N_BULLET, N_DECIMAL, N_LOWER, N_UPPER, N_ROMAN, N_BIG_ROMAN, N_NOTHING };
typedef struct { uint8_t kind; char text[64]; int32_t left, hang; int from; } ListLevel;   /* (text: "%1.", "%1.%2", or the bullet) */
typedef struct { ListLevel lv[9]; } List;

/* ---- paragraphs ---- */
typedef struct { int end; uint16_t look; } Run;
typedef struct Para {
	char *t;                         /* (UTF-8; '\t' a tab, '\n' a line begun within it) */
	int n, cap;
	Run *run;
	int nrun;
	uint16_t set, look;              /* (look: what's typed into it when it's empty has) */
	int table;                       /* (doc->table + 1; 0: it's in none) */
	int row, col;
	uint16_t rev;                    /* (its end was put in, or taken out: as Look.rev) */
	uint8_t other;                   /* (its end isn't as the text file's others are: LF among CR LF, or CR LF among LF) */
	void *laid;                      /* (the layout's; freed with it) */
} Para;

typedef struct { uint8_t across, down, gone, valign; uint32_t fill; } CellLook;   /* (joined over so many; gone: covered by one that is) */
typedef struct {
	int rows, cols;
	int32_t *width;                  /* (each column's) */
	int32_t *height;                 /* (each row's least; 0: as it needs) */
	CellLook *cell;                  /* (rows * cols) */
	uint8_t align, head;             /* (A_; the first row on every page) */
	int16_t line;                    /* (its lines: eighths of a point; 0: none) */
	uint32_t color;
	int32_t pad;                     /* (beside the text in a cell) */
} Table;

typedef struct { uint8_t *data; size_t n; char kind[8]; int w, h; uint32_t *px; } Pic;   /* (as its file has it: "png"; px: unpacked when it's drawn) */

typedef struct { Para *p; int n, cap; } Text;
/* (the first page's header and footer, and the even ones', are when the page has them: its other_first, other_even) */
enum { BODY, HEADER, FOOTER, FIRST_HEADER, FIRST_FOOTER, EVEN_HEADER, EVEN_FOOTER, TEXTS };    /* (and, after them, what's written in each shape) */

/* what a Word file has that goes back into one as it was: a chart, an equation (kept.h) */
typedef struct Kept Kept;

/* ---- what's drawn: a text box, a shape, a line. It's a character of a paragraph, as a picture is, wherever it is on the page ---- */
struct Shape;                            /* (its outline, size, fill and line: Show's, apps/show/deck.h) */
enum { IN_LINE, AROUND, ABOVE_BELOW, IN_FRONT, BEHIND };   /* (the text: it's in it, as a letter; goes round it; is only above and below; is under it; over it) */
enum { BOTH_SIDES, LEFT_ONLY, RIGHT_ONLY, WIDER_ONLY };    /* (where the text that goes round it goes) */
enum { OF_PAGE, OF_MARGIN, OF_TEXT, OF_LINE, OF_BEFORE, OF_AFTER };   /* (what its place is from: OF_MARGIN: what's within them; OF_TEXT: the column, the paragraph; OF_LINE: the letter it's by, its line; OF_BEFORE, OF_AFTER: a margin itself) */
enum { PLACED, AT_START, AT_MIDDLE, AT_END };              /* (as far from it as its shape's x, y; or at one end of it) */
typedef struct {
	struct Shape *s;
	uint8_t go, side, hof, vof, hat, vat;
	float room[4];                   /* (between it and the text: left, top, right, bottom) */
	int text;                        /* (what's written in it: doc->text; 0: nothing) */
	int z;                           /* (which is over which) */
	int kept;                        /* (it's a chart, a diagram: doc->kept + 1, and its shape only its size and its place) */
	int cells;                       /* (it's a table in another's cell: its text is that table's cells and nothing more, its shape only its size as it was read) */
} Drawn;

/* a footnote, or an endnote: its number's a character of the body, its text one of the document's. (One whose number isn't in the body any more isn't anywhere) */
typedef struct { int text, end, no, there; char own[16]; } Footnote;   /* (no: its number, worked out as it's laid out; there: it's in the body; own: what it has instead of a number) */

/* who changed something, and when ("2026-01-31T12:00:00", or nothing). gone: taken out, not put in; hue: which colour it's shown in, one for each of them */
typedef struct { uint8_t gone; int hue; char who[64], when[24]; } Revision;

typedef struct { double w, h, left, right, top, bottom, head, foot; int across, other_first, other_even; } Sheet;   /* (points; other_first, other_even: a header and a footer of their own on the first page, on the even ones) */

typedef struct Step Step;
enum { PLAIN_UTF8, PLAIN_BOM, PLAIN_LITTLE, PLAIN_BIG, PLAIN_LATIN };   /* (BOM: UTF-8 with its mark; LITTLE, BIG: UTF-16) */
enum { LOST_NOTES = 1, LOST_COMMENTS = 2, LOST_SECTIONS = 4, LOST_SHAPES = 8, LOST_FIELDS = 16, LOST_CHANGES = 32, LOST_MACROS = 64, LOST_LOOKS = 128, LOST_TABLES = 256, LOST_DRAWN = 512, LOST_FORMAT = 1024, LOST_UNSEEN = 2048, LOST_OBJECTS = 4096 };   /* (CHANGES: that they were made; FORMAT: those of how things look) */
typedef struct {
	Text *text; int ntext;
	Look *look; int nlook, clook;
	Set *set; int nset, cset;
	Style *style; int nstyle;
	List *list; int nlist;
	Table **table; int ntable;       /* (never changed once it's there: another is made and put in its place, so undoing has the old one) */
	Table **every; int nevery;       /* (all there have been) */
	Drawn **drawn; int ndrawn;       /* (as with the tables: never changed, another in its place) */
	Drawn **drew; int ndrew;
	Footnote *note; int nnote;
	Kept **kept; int nkept;
	int notes[2];                    /* (how footnotes, and endnotes, are numbered: N_) */
	Revision *rev; int nrev;
	int tracking;                    /* (what's typed and deleted is put on the record) */
	Pic *pic; int npic;
	char **word; int nword;          /* (addresses; [0] "") */
	Sheet page;
	char title[256];
	Step *undo, *redo;
	int depth, edits;                /* (edits: goes up at every change) */
	long saved;                      /* (the step its file has: 0 none, -1 no file has it) */
	unsigned lost;
	int broken;                      /* (its file was damaged: this is only what could be read) */
	char author[128], made[24];      /* (who began it and when, as its file said) */
	struct { uint8_t code, crlf, open; } plain;   /* (a text file's: PLAIN_, its line ends (CR LF, or LF), none after the last) */
	int adds;                        /* (the room after a paragraph and that before the next are added, not the larger taken) */
} Doc;

typedef struct { int p, at; } Pos;       /* (a paragraph, a byte in it) */
static inline int pos_cmp(Pos a, Pos b) { return a.p != b.p ? (a.p < b.p ? -1 : 1) : a.at < b.at ? -1 : a.at > b.at; }

Doc *doc_new(void);                      /* (one empty paragraph in each text; the usual styles) */
void doc_free(Doc *d);
void doc_styles(Doc *d, const char *font);
Style *doc_style(Doc *d, const char *name, const char *id);          /* (another one, plain) */
static inline int is_margin(int text) { return text > BODY && text < TEXTS; }
static inline int margin_text(const Doc *d, int side, int page) { return side + (!page && d->page.other_first ? 2 : page & 1 && d->page.other_even ? 4 : 0); }   /* (which text that page has for its HEADER or FOOTER) */
static inline int margin_there(const Doc *d, int text) { return text < FIRST_HEADER || (text < EVEN_HEADER ? d->page.other_first : d->page.other_even); }   /* (there are pages to have it) */
int text_filled(const Doc *d, int text);                             /* (there's something in it) */
uint16_t doc_look(Doc *d, const Look *l);
uint16_t doc_set(Doc *d, const Set *s);
uint32_t doc_word(Doc *d, const char *s);
int doc_pic(Doc *d, const void *data, size_t n, const char *kind, int w, int h);   /* (its number + 1) */
int doc_list(Doc *d, const List *l);     /* (its number + 1) */
void list_usual(List *l, int kind);      /* (all levels: bullets, or numbers) */
int doc_table(Doc *d, const Table *t);   /* (a copy of it kept; its number + 1) */
Table *table_new(int rows, int cols, int width);
Table *table_copy(const Table *t);
void table_free(Table *t);
static inline CellLook *cell_of(const Table *t, int r, int c) { return &t->cell[r * t->cols + c]; }

/* (shape.c) */
Drawn *drawn_new(int kind, double w, double h);                      /* (SH_: a rectangle, in its line; or a line) */
Drawn *drawn_copy(const Drawn *w);
void drawn_free(Drawn *w);
int doc_drawn(Doc *d, Drawn *w);         /* (it's the document's now; its number + 1) */
int doc_text(Doc *d);                    /* (another text, for a shape: empty. d->text may move) */
void drawn_placed(const Doc *d, Drawn *w, double x, double y, double gw, double gh);   /* (in something gw x gh, whose place it has: at x, y in it, as far as that comes to) */
int doc_cells(Doc *d, int text);         /* (that text, all of it a table's cells, as a table in a cell: its number + 1) */
void cells_put(Doc *d, int text, int inner, int row, int col);        /* (what's been read in a cell of text's table: one more paragraph with that table in it; or its text, when it can't be one) */
int cells_out(Doc *d, int all);          /* (the body's tables in cells that aren't in any now: tables like any other. all: those that are too, their text in the cell; 0: there was none) */
int cells_from(const Doc *d, const Para *p, int at);                 /* (where the next table in it is, from there on; -1: there's none) */
const Table *cells_of(const Doc *d, int drawn);                      /* (the table it is; NULL: it's none) */
int para_cells(const Doc *d, const Para *p);                         /* (there's a table in it and nothing else: its number + 1) */
int drawn_with(const Doc *d, int text);  /* (the shape that has that text: its number + 1) */
void words_begin(Doc *d, int text, uint16_t look, uint16_t set);     /* (its first paragraph) */
int doc_note(Doc *d, int end, const char *own);                      /* (one more, with no paragraph yet; its number + 1) */
void note_marked(Doc *d, int note);      /* (its own mark written before its text, as letters: made what it is) */
int note_with(const Doc *d, int text);   /* (the note that has that text: its number + 1) */
int note_at(const Doc *d, const Para *p, int at, int what);          /* (the note whose number, or own mark (FIELD_), is that character of the paragraph; 0) */
/* what's in another document, brought into this: a look with its picture, address or shape; how a paragraph's set, its style by its name;
   both, for a paragraph (its table's the other's still) */
uint16_t look_brought(Doc *to, const Doc *from, uint16_t look);
uint16_t set_brought(Doc *to, const Doc *from, uint16_t set);
Para para_brought(Doc *to, const Doc *from, const Para *p);
void para_unnoted(const Doc *d, Para *p, int all);                   /* (without a note's own mark in it, which goes nowhere else; all: nor the numbers, where it goes there are none) */

/* (track.c) what's put in and taken out, on the record */
uint16_t doc_rev(Doc *d, int gone, const char *who, const char *when);   /* (its number + 1) */
uint16_t look_rev(Doc *d, uint16_t look, uint16_t rev);              /* (that look, with that record) */
uint16_t rev_now(Doc *d, int gone);      /* (ours, now; 0: nothing's recorded) */
const char *rev_me(void);
int rev_gone(const Doc *d, uint16_t rev);
uint16_t rev_brought(Doc *to, const Doc *from, uint16_t rev);
Pos rev_delete(Doc *d, int text, Pos a, Pos b);                      /* (from a to b marked as taken out; what we'd put in goes. Where it ends) */
int rev_find(const Doc *d, int text, Pos at, int by, Pos *a, Pos *b);   /* (all of a change: the one there; by: the next one, or, -1, the one before. 0: there's none) */
uint16_t rev_at(const Doc *d, int text, Pos at);                     /* (what the letter, or the paragraph's end, that's there is) */
int rev_take(Doc *d, int text, Pos a, Pos b, int yes);               /* (what was changed from a to b: accepted, or rejected. Within an edit) */
void rev_all(Doc *d, int yes);           /* (all there is) */
int rev_any(const Doc *d);
const char *rev_letters(const Doc *d, const Para *p);                /* (what's written in it, with spaces for what was taken out: good till the next is asked for) */

/* paragraphs by hand (a file being read, something to be put in) */
void para_free(Para *p);
Para para_copy(const Para *p);
void para_add(Para *p, const char *s, int n, uint16_t look);         /* (at its end) */
void para_put(Para *p, int at, const char *s, int n, uint16_t look);
void para_cut(Para *p, int from, int to);
void para_look(Para *p, int from, int to, uint16_t look);
uint16_t para_look_at(const Para *p, int at);                        /* (of the character there; at the end: the last's) */
Para *text_push(Text *t);                                            /* (an empty one more) */
Para *text_add(Text *t, Para p);                                     /* (that one more: it's the text's now) */
void para_join(Para *to, const Para *p);                             /* (what's written in p after its own) */
void text_clear(Text *t);

/* ---- changes, kept so they can be undone: everything between begin and end is one ---- */
void edit_begin(Doc *d, const char *what);
void edit_end(Doc *d);
void edit_keep(Doc *d, int text, int from, int n);                   /* (these paragraphs are about to change) */
void edit_swap(Doc *d, int text, int from, int gone, Para *in, int nin);   /* (that many out, these in: they're the text's now) */
void edit_table(Doc *d, int table, Table *t);                        /* (t in the place of table - 1; t is the document's now) */
void edit_drawn(Doc *d, int drawn, Drawn *w);                        /* (the same, for one of the shapes) */
void edit_page(Doc *d);                                              /* (the page's settings are about to change) */
void edit_style(Doc *d, int style);                                  /* (one of the styles is) */
int doc_undo(Doc *d, int redo, int *text, Pos *at);                  /* (0: nothing to; where it was) */
const char *doc_undo_name(const Doc *d, int redo, int i);
void doc_forget(Doc *d);                                             /* (nothing to undo) */
int doc_changed(const Doc *d);                                       /* (since it was saved) */
void doc_saved(Doc *d, int yes);                                     /* (it is as its file has it; 0: no file has it) */
void edit_join(Doc *d);                                              /* (the next change goes with the last: typing) */

/* what most changes are */
Pos text_insert(Doc *d, int text, Pos at, const char *s, int n, uint16_t look);   /* ('\n' begins a paragraph. Both on the record, when changes are) */
Pos text_delete(Doc *d, int text, Pos a, Pos b);                     /* (where what comes instead goes: a, or, when it's still there, its end) */
int on_char(const char *t, int n, int at, int back);                 /* (the next character's place, or the one before's: marks go with their letter) */
int word_back(const Para *q, int at);                                /* (where the word before there begins: at isn't 0) */
int word_on(const Para *q, int at);                                  /* (where the next one does: at isn't the paragraph's end) */
void word_at(const Para *q, int at, int *from, int *to);             /* (the one that's there: or the spaces, or the signs) */
uint32_t utf8_get(const char *s, int n, int *len);
#endif
