/* What Sheet, Write and Show do alike with a document's file: saved under its name or another, once it's said what the
 * file can't keep; what's unsaved asked about before it's let go of; and the copy kept of it, offered the next time.
 * (Folio has the questions about what's unsaved from here, and saves by itself.) */
#ifndef WORKS_FILING_H
#define WORKS_FILING_H
#include "ui.h"

typedef struct { unsigned bit; const char *name; } Lost;   /* (name: N_("...")) */

/* a program's own part. Those marked * can be NULL */
typedef struct {
	const char *title, *program;             /* ("Deskpad Sheet", "deskpad-sheet") */
	char *path;                              /* (PATH_MAX; "" when it has none yet) */
	int *kind;                               /* (which of the program's kinds of file it's saved as) */
	long (*state)(void);                     /* (0 nothing's unsaved, else another number whenever something's changed) */
	int (*typed)(void);                      /* * what's being typed is put in the document: 0 when it can't be (it says why) */
	void (*open)(const char *path);
	int (*save)(const char *path, int kind);  /* (0 when it did; done apart too, for the copy: it mustn't touch the display) */
	unsigned (*loses)(int kind);             /* (what the document has that such a file can't keep) */
	unsigned (*lacks)(void);                 /* (what the document in the file had that isn't in this one: noted with the copy) */
	void (*saved)(void);                     /* (path and kind are the new ones by then) */
	const Lost *lost;
	int nlost;
	const char *cut_off;                     /* (what's asked when there's a copy, with a %s) */
	const char *copy_ext;                    /* (the copy's kind of file) */
	int copy_kind;
	int (*copy_as)(void);                    /* (another kind of file in it, for what copy_kind can't keep; what it is is told by what's in it. NULL: always copy_kind) */
	int (*left)(const char *copy, const char *of, unsigned lost);   /* (a copy opened, as the document of's; lost: what it lacked: 0 when it did) */
} Filing;

void filing_start(const Filing *f);          /* (before any document's opened) */
void filing_copies(int look);                /* (the copies go on from here; look: one that was left is offered) */
void filing_opened(void);                    /* (another document's there: called once it is) */

int filing_lost(unsigned lost, char *t, size_t size);   /* (those names, a line each after what t has: 0 when there's none) */
void filing_noted(void);                                /* (path goes to the documents opened lately) */
void filing_failed(const char *t, const char *path);    /* (told: t has a %s for the path) */
void filing_save(const char *path, int kind);           /* (asks first when something would be lost) */
void filing_saved_as(const char *path, int kind);       /* (file_save_as's answer) */
void filing_unless_unsaved(void (*then)(void));         /* (then() at once, or when it's said that the changes needn't be saved) */
const char *filing_name(const char *path);              /* (as it's called in the title: "Untitled" when it has no file yet) */
void filing_quit(UiWindow *win);                        /* (no copy's wanted any more, what was copied is kept, and it's closed) */
void filing_browse(UiWindow *win, const char *const *exts, const char *icon);   /* (a file to open looked for) */

/* a settings file of whole numbers, "key=5" a line. One that isn't lo to hi is taken as other; hex: a colour's */
typedef struct { const char *key; int *v, lo, hi, other, hex; } Setting;
void settings_write(const char *file, const Setting *s, int n);
void settings_read(const char *file, const Setting *s, int n);
#endif
