/* Notepad's text: UTF-8 in a gap buffer, where each line starts, and every change kept to be undone. Lines end
 * in '\n' in here; the file's own line endings and encoding are put back when it's saved (file.c). */
#ifndef DESKPAD_NOTEPAD_TEXT_H
#define DESKPAD_NOTEPAD_TEXT_H
#include <stddef.h>

typedef struct Text Text;

Text *text_new(void);
void text_free(Text *t);
size_t text_len(const Text *t);
int text_lines(const Text *t);
size_t text_line_start(const Text *t, int line);
size_t text_line_end(const Text *t, int line);    /* (before its '\n') */
int text_line_of(const Text *t, size_t pos);
char text_at(const Text *t, size_t pos);
unsigned text_version(const Text *t);             /* (changes with every change to the text) */
size_t text_count(const Text *t, size_t from, size_t to);   /* (the characters in from..to) */
/* bytes from..to (NUL-terminated, free() it) */
char *text_get(const Text *t, size_t from, size_t to);
/* the character at pos (decoded), and where the next one starts */
unsigned text_char(const Text *t, size_t pos, size_t *next);
size_t text_prev(const Text *t, size_t pos);       /* (the character before's start) */

/* the bytes from..to replaced by s (n bytes), kept to be undone. typing: one character typed (a run of them is
   undone at once, a word at a time) */
void text_replace(Text *t, size_t from, size_t to, const char *s, size_t n, int typing);
void text_set(Text *t, const char *s, size_t n);   /* (a file opened: nothing to undo) */
/* the changes undone and redone: 0 when there's none; *from..*to what changed now */
int text_undo(Text *t, size_t *from, size_t *to);
int text_redo(Text *t, size_t *from, size_t *to);
int text_can_undo(const Text *t);
int text_can_redo(const Text *t);
void text_break_typing(Text *t);   /* (the caret moved: the next character typed starts a new step) */
void text_saved(Text *t);
int text_modified(const Text *t);
void text_dirty(Text *t);   /* (changes never saved: brought back from the last session) */

/* told of every change: from line `line`, `removed` lines went and `added` came (each counting the line it
   starts on) */
void text_watch(Text *t, void (*changed)(void *arg, int line, int removed, int added), void *arg);

/* found: where it starts (-1: nowhere) and *end where it ends; case folded unless match_case; whole: not inside a
   word; wrap: past the end, from the other end */
long text_find(const Text *t, const char *what, size_t start, int forward, int match_case, int whole, int wrap,
               size_t *end);
#endif
