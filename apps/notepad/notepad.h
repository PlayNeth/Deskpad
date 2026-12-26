/* Notepad: Windows' Notepad, with what Windows 11 added to it (tabs, a session kept between runs, zoom, the
 * status bar's line, column, characters, line endings and encoding), and Find and Replace. text.c is the text,
 * view.c shows it and edits it, file.c reads and writes files, dialogs.c is Find, Replace, Go To and Font, main.c
 * the windows, their tabs and menus. */
#ifndef DESKPAD_NOTEPAD_H
#define DESKPAD_NOTEPAD_H
#include "text.h"
#include "ui.h"

int lang_detect(const char *path, const Text *t);   /* (by its name, else its #! line) */

enum { EOL_CRLF, EOL_LF, EOL_CR };
enum { ENC_UTF8, ENC_UTF8_BOM, ENC_UTF16LE, ENC_UTF16BE, ENC_ANSI, ENC_LATIN1, ENC_ASCII, NENC };

/* ---------- syntax.c: developer mode's languages ---------- */
enum { LANG_TEXT, LANG_C, LANG_CPP, LANG_PYTHON, LANG_SHELL, LANG_MAKE, LANG_MARKDOWN, LANG_HTML, LANG_RUST, LANG_GO,
       LANG_INI, NLANG };
enum { SY_TEXT, SY_KEYWORD, SY_TYPE, SY_STRING, SY_COMMENT, SY_PREPROC, SY_NUMBER, SY_VAR, SY_TARGET, SY_HEADING,
       SY_STRONG, SY_EMPH, SY_CODE, SY_LINK, SY_URL, SY_QUOTE, SY_OFF /* commented out: greyed */, NSY };
typedef struct { int at; unsigned char style; } SynRun;   /* (a style from byte `at` of the line on) */
enum { SYM_FUNCTION, SYM_TYPE, SYM_MACRO, SYM_TARGET, SYM_HEADING };
typedef struct { int line, kind, level; char name[96]; } Sym;
const char *lang_name(int lang);   /* (as the Language box shows it) */
const char *lang_id(int lang);     /* (as the settings keep it: "c", "python") */
int lang_by_id(const char *id);    /* (-1: none such) */
int syn_has(int lang);             /* (its words are coloured) */
/* a line's runs of styles (up to max), given the state the line before left; returns the state it leaves */
int syn_line(int lang, const char *s, int n, int state, SynRun *runs, int max, int *nruns);
/* the functions, types, targets or headings in it (malloc'd; how many) */
struct Text;
int syn_symbols(int lang, const struct Text *t, Sym **out);

/* ---------- colors.c: the text's colours, a scheme of them ---------- */
enum { TC_TEXT, TC_BACK, TC_CURLINE, TC_SELTEXT, TC_SELECT, TC_MARGIN, TC_LINENO, TC_KEYWORD, TC_TYPE, TC_STRING,
       TC_COMMENT, TC_PREPROC, TC_NUMBER, TC_VAR, TC_LINK, TC_OFF, NTC };
enum { THEME_DEFAULT, THEME_DARK, THEME_BLUE, THEME_SEPIA, THEME_CUSTOM, NTHEME };
struct Config;
void theme_load(const struct Config *c);
void theme_save(struct Config *c);
int theme_current(void);
int theme_has(int theme);   /* (Custom: only once one's been made) */
void theme_set(int theme);
void theme_set_custom(const RGB t[NTC]);
void theme_get(int theme, RGB out[NTC]);
const char *theme_name(int theme);
const char *theme_part(int what);   /* (as the dialog lists them) */
int theme_dark(const RGB t[NTC]);
RGB theme_select_away(const RGB t[NTC]);   /* (the selection's back without the keyboard) */
RGB theme_edge(const RGB t[NTC]);          /* (the line beside the margin) */
void syn_style(const RGB t[NTC], int style, RGB *c, int *bold, int *italic);

/* a compiler's message about a line, shown in its margin (line from 0; col from 1, 0: none) */
enum { MARK_ERROR, MARK_WARNING, MARK_NOTE };
typedef struct { int line, col, kind; } Mark;

typedef struct Doc {
	Text *text;
	size_t caret, anchor;      /* (the selection: anchor..caret, either way round) */
	int top, hscroll;          /* (the first row shown; how far it's scrolled sideways, in pixels) */
	int goal_x;                /* (Up and Down keep to this column, in pixels; -1: where the caret is) */
	char path[4096];           /* ("": not saved yet) */
	int number;                /* (Untitled's number, for its name) */
	int eol, enc;
	int lossy_ok;              /* (saved without the characters its encoding hasn't, as was agreed to: that encoding + 1) */
	int dropped;               /* (Don't Save, as its window closes) */
	int lang, lang_chosen;     /* (its language; chosen in the box, not found from its name) */
	Mark *marks;               /* (the last build's messages about it) */
	int nmarks;
	struct Doc *next;
} Doc;

static inline void doc_selected(const Doc *d, size_t *a, size_t *b)   /* (where the selection starts and ends) */
{
	*a = d->anchor < d->caret ? d->anchor : d->caret, *b = d->anchor < d->caret ? d->caret : d->anchor;
}

/* ---------- view.c: the text shown and edited (a custom widget) ---------- */
typedef struct View View;
struct ProofHost;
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
/* developer mode: the numbers' margin, the words coloured by d->lang, the caret's line lit, new lines indented */
void view_set_dev(View *v, int on);
void view_set_styles(View *v, BFont *bold, BFont *italic);   /* (keywords', comments' fonts; NULL: plain) */
void view_recolor(View *v);   /* (its document's language changed) */
void view_goto_line_col(View *v, int line, int col);   /* (a compiler's: line from 0, col from 1 as GCC counts) */
void view_redraw(View *v);
/* spelling and grammar (common/proof.c): how it reads and changes this view's text */
void view_proof(View *v, struct ProofHost *h);
void view_on_menu(View *v, void (*cb)(View *v, int x_root, int y_root));   /* (the right button) */
void view_point(View *v, int x, int y);   /* the caret put there, unless that's in the selection (a menu's to act on) */

/* ---------- file.c ---------- */
/* a file's bytes made UTF-8 with '\n' lines; its encoding and line endings found. 0 on success; err says why */
int file_read(const char *path, Text *t, int *enc, int *eol, char *err, size_t errn);
int file_read_as(const char *path, Text *t, int force, int *enc, int *eol, char *err, size_t errn);   /* (-1: found) */
/* the characters of it an encoding hasn't: how many kinds (up to 8), and they, in out */
int file_loses(const Text *t, int enc, char *out, size_t n);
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

/* ---------- colordlg.c ---------- */
void colors_dialog(UiWindow *owner, void (*applied)(void));
void colors_forget(UiWindow *owner);   /* (its window closing) */

/* ---------- dev.c: developer mode (a toolbar; the folder's files and the file's symbols at the left; the compiler's
   output, the program run and the problems found at the bottom) ---------- */
typedef struct Dev Dev;
enum { DEV_COMPILE, DEV_BUILD, DEV_RUN, DEV_STOP, DEV_NEXT, DEV_PREV, DEV_SETTINGS, DEV_TEMPLATES, DEV_OPEN_FOLDER,
       DEV_SIDE, DEV_PANE };
Dev *dev_new(UiWindow *uw);
void dev_free(Dev *dv);
void dev_show(Dev *dv, int on);
/* its panels laid out in x, y, w, h (logical); what's left for the tabs and the text */
void dev_layout(Dev *dv, int x, int y, int w, int h, int *ex, int *ey, int *ew, int *eh);
void dev_doc_shown(Dev *dv);     /* (another tab shown, or the file named anew) */
void dev_text_changed(Dev *dv);  /* (its symbols looked for again, a moment later) */
void dev_command(Dev *dv, int what);
int dev_can(Dev *dv, int what);  /* (the menu's items greyed by it) */
const char *dev_status(Dev *dv); /* (the status bar's first part) */
int dev_event(XEvent *e);        /* (the panels' dividers: their own windows) */
int dev_panel_on(int what);      /* (DEV_SIDE, DEV_PANE: shown) */
void dev_load_settings(void);
void dev_files_op(Dev *dv, int what);   /* (Files' menu: 1 new file ... 7 refresh) */
int dev_option(int which);       /* 0: save before compiling; 1: Build runs make where there's a Makefile */
void dev_set_option(int which, int on);
const char *dev_tool_version(const char *prog);
int dev_tool_path(const char *prog, char *out, size_t n);
void dev_explore(const char *dir);   /* (a folder, opened in Explorer) */

/* ---------- devdlg.c: the commands, Build Settings, New from Template ---------- */
void dev_cmds_load(void);
const char *dev_cmd(int lang, int which);   /* which: 0 compile, 1 build, 2 run */
void build_settings_dialog(UiWindow *owner, int lang);
void templates_dialog(UiWindow *owner, const char *folder);
void ask_name(UiWindow *owner, const char *title, const char *label, const char *initial,
              void (*given)(const char *name, void *arg), void *arg);
void dev_dialogs_forget(UiWindow *owner);   /* (its window closing) */

/* ---------- main.c: what developer mode asks of the windows ---------- */
enum { NPC_NEW, NPC_OPEN, NPC_SAVE };
void np_command(UiWindow *uw, int which);
Doc *np_doc(UiWindow *uw);
View *np_view(UiWindow *uw);
BFont *np_font(void);   /* (the text's) */
void np_open(UiWindow *uw, const char *path);
void np_goto(UiWindow *uw, const char *path, int line, int col);
int np_is_open(const char *path);
void np_path_renamed(const char *from, const char *to);
/* the document shown saved (and, without asking, the others changed in its folder); then cb (ok: it was) */
void np_save_then(UiWindow *uw, void (*cb)(int ok, void *arg), void *arg);
void np_new_doc(UiWindow *uw, const char *path, const char *text, int eol, int enc, int lang);
void np_each_doc(void (*fn)(Doc *d, void *arg), void *arg);
void np_doc_changed(UiWindow *uw);   /* (its language, encoding or line endings chosen: shown so) */
void np_relayout(UiWindow *uw);
void np_dev_toggle(void);
void np_documents(char *out, size_t n);   /* (docs.c: the Documents folder, else the home folder) */
#endif
