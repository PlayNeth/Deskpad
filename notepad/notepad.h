/* Notepad: Windows' Notepad, with what Windows 11 added to it (tabs, a session kept between runs, zoom, the
 * status bar's line, column, characters, line endings and encoding), and Find and Replace. text.c is the text,
 * view.c shows it and edits it, file.c reads and writes files, dialogs.c is Find, Replace, Go To and Font, main.c
 * the windows, their tabs and menus. */
#ifndef DESKPAD_NOTEPAD_H
#define DESKPAD_NOTEPAD_H
#include "text.h"
#include "../common/ui.h"

enum { EOL_CRLF, EOL_LF, EOL_CR };
enum { ENC_UTF8, ENC_UTF8_BOM, ENC_UTF16LE, ENC_UTF16BE, ENC_ANSI };

typedef struct Doc {
	Text *text;
	size_t caret, anchor;      /* (the selection: anchor..caret, either way round) */
	int top, hscroll;          /* (the first row shown; how far it's scrolled sideways, in pixels) */
	int goal_x;                /* (Up and Down keep to this column, in pixels; -1: where the caret is) */
	char path[4096];           /* ("": not saved yet) */
	int number;                /* (Untitled's number, for its name) */
	int eol, enc;
	struct Doc *next;
} Doc;

/* ---------- view.c: the text shown and edited (a custom widget) ---------- */
typedef struct View View;
View *view_new(UiWindow *uw);
void view_free(View *v);   /* (before its window is closed) */
Widget *view_widget(View *v);
void view_set_doc(View *v, Doc *d);
Doc *view_doc(View *v);
void view_set_font(View *v, BFont *f);
void view_set_wrap(View *v, int on);
void view_set_paper(View *v, RGB paper);   /* (a colour of its own, and no sunken edge: Sticky Notes') */
void view_layout(View *v, int x, int y, int w, int h);
/* told when the text, the caret or the selection changed (the status bar, the title) */
void view_on_change(View *v, void (*cb)(View *v));
void view_on_zoom(View *v, void (*cb)(View *v, int steps));   /* (Ctrl+wheel) */
void view_select(View *v, size_t anchor, size_t caret);   /* (and shown) */
void view_replace(View *v, const char *s, size_t n);      /* the selection, as one step */
void view_cut(View *v);
void view_copy(View *v);
void view_paste(View *v);
void view_delete(View *v);
void view_select_all(View *v);
void view_undo(View *v);
void view_redo(View *v);
void view_goto_line(View *v, int line);
int view_column(View *v);   /* (the caret's, counted in characters from 1) */
void view_redraw(View *v);

/* ---------- file.c ---------- */
/* a file's bytes made UTF-8 with '\n' lines; its encoding and line endings found. 0 on success; err says why */
int file_read(const char *path, Text *t, int *enc, int *eol, char *err, size_t errn);
int file_write(const char *path, const Text *t, int enc, int eol, char *err, size_t errn);
const char *eol_name(int eol);
const char *enc_name(int enc);

/* ---------- dialogs.c ---------- */
/* Find and Replace act on the window's view; the last text looked for is kept between them */
void find_dialog(UiWindow *owner, View *v, int replace);
void find_next(UiWindow *owner, View *v, int forward);   /* (F3, Shift+F3: the last search again) */
void goto_dialog(UiWindow *owner, View *v);
void dialogs_forget(View *v);   /* (its window closing) */
/* the font chosen: its family, bold, italic and size in points */
void font_dialog(UiWindow *owner, const char *family, int bold, int italic, int size,
                 void (*chosen)(const char *family, int bold, int italic, int size));
#endif
