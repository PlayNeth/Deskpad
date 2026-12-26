/* What developer mode's own files (dev.c, dev_*.c) share with each other; notepad.h is the rest of Notepad's. */
#ifndef DESKPAD_NOTEPAD_DEV_INTERNAL_H
#define DESKPAD_NOTEPAD_DEV_INTERNAL_H

#include "notepad.h"
#include <limits.h>
#include <sys/types.h>
#include <time.h>

/* ---------- a window's developer mode ---------- */

typedef struct TRow {
	char *name, *path;          /* (Symbols: path NULL) */
	short level;
	char dir, open, kind;
	int line;
} TRow;

typedef struct Tree {
	Widget *w;
	TRow *rows;
	int n, cap, sel, hover, files;
	UiBar bar;
	Time last_click;
	int last_row;
} Tree;

enum { OL_PLAIN, OL_CMD, OL_ERROR, OL_WARNING, OL_GOOD, OL_BAD, OL_INPUT };
typedef struct OLine {
	char *s;
	unsigned char kind;
	int diag;                   /* (the problem it is: -1 none) */
} OLine;

typedef struct Out {
	Widget *w;
	OLine *l;
	int n, cap, sel, open;      /* (open: the last line goes on: no newline yet) */
	int cr;                     /* (a lone \r came: the line is written again from its start) */
	char esc;                   /* (inside a colour code or a title, how it began: it may come in two parts) */
	UiBar bar;
	Time last_click;
} Out;

typedef struct Diag {
	char *path, *msg;
	int line, col, kind, out;   /* (out: its line in the Compiler or Run pane) */
	int pane;
} Diag;

enum { B_NEW, B_OPEN, B_SAVE, B_COMPILE, B_BUILD, B_RUN, NB };

struct Dev {
	UiWindow *uw;
	Widget *band, *lang_c, *enc_c, *eol_c;
	Widget *side, *head, *sym_w, *bottom, *problems, *input, *tool_w;
	Window split_v, split_h;
	int on, drag, drag_from, drag_size;
	int bx[NB], bw[NB], label_x[3], hover, pressed;
	int head_hover, head_down;  /* (Files' strip: 1 Up, 2 Refresh) */
	Tree tree, syms;
	Out out[2];
	Diag *diags;
	int ndiags, diag_at, nerr, nwarn;
	char py_last;               /* (a Python traceback's place was the last line read: its error comes next) */
	int py_diag;
	char rust_kind, rust_msg[256];
	/* the program running */
	pid_t pid;
	int fd, what, pane, killed, ok_status;
	struct timespec t0;
	char dir[PATH_MAX], built[PATH_MAX];
	char status[300], tool[300];
	int tool_missing;
	char root[PATH_MAX];
	int root_pinned;
	Doc *sym_doc;
	unsigned sym_ver;
	int sym_lang;
	struct Dev *next;
};

/* the settings (every window's) */
struct DevSettings {
	int on, side, pane, side_w, pane_h, save_first, use_make;
};

extern struct DevSettings dc;
extern Dev *devs;      /* (every window's, one after another) */
extern Dev *op_dev;    /* (the one Files' menu, or Open Folder, was last asked for in) */
extern Dev *marks_dev;
extern Out *menu_out;  /* (the pane whose right-click menu was opened) */

/* dev.c */
void dev_save_settings(void);
Dev *dev_of(UiWindow *uw);
void dir_of(const char *path, char *out, size_t n);

/* dev_run.c */
int on_path(const char *prog, char *out, size_t n);
void cmd_prog(const char *cmd, char *out, size_t n);
const char *doc_cmd(Doc *d, int what);
void run_go(Dev *dv, int what);
void run_stop(Dev *dv);
void run_forget(Dev *dv);
void input_sent(Widget *w);

/* dev_out.c */
void out_init(Dev *dv, Out *o, Widget *tabs, int page);
void out_clear(Out *o);
int out_vis(Out *o);
void out_put(Out *o, const char *s, int kind);
void out_feed(Dev *dv, int pane, const char *s, size_t n);

/* dev_diag.c */
void parse_line(Dev *dv, int pane, int idx);
void problems_fill(Dev *dv);
void problem_activated(Widget *w);
void marks_update(Dev *dv);
void diags_clear(Dev *dv);
void goto_diag(Dev *dv, int i);

/* dev_band.c */
void band_layout(Dev *dv);
void band_update(Dev *dv);
void draw_band(Widget *w, Surface *s);
int band_event(Widget *w, XEvent *e);
void draw_tool(Widget *w, Surface *s);
void lang_chosen(Widget *w);
void enc_chosen(Widget *w);
void eol_chosen(Widget *w);

/* dev_files.c */
void tree_init(Dev *dv, Tree *t, int files);
void tree_clear(Tree *t);
void files_fill(Dev *dv);
void files_reveal(Dev *dv, const char *path);
void draw_head(Widget *w, Surface *s);
int head_event(Widget *w, XEvent *e);
void symbols_fill(Dev *dv);
void symbols_tick(void *arg);

#endif
