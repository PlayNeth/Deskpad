/* What the files that make up the advanced mode's window share (adv.c, advtools.c, advpanels.c, advdlg.c, advmenu.c), and nobody
 * else: what the rest of Paint may use is in adv.h. */
#ifndef DESKPAD_PAINT_ADVWIN_H
#define DESKPAD_PAINT_ADVWIN_H
#include "adv.h"
#include "compfx.h"

#define MENU_H 20          /* (the window's parts: the menus' height, the options bar's, the tools' and the panels' width) */
#define OPT_H 32
#define TOOLS_W 34
#define PANEL_W 252

/* ---------- adv.c: the window, the documents ---------- */
extern UiWindow *adv_win;       /* (Paint's own window: set on entering) */
extern Doc *adv_doc;            /* (the document shown, or NULL. dialog_settle puts another in its place for a moment) */
extern Widget *adv_view, *adv_status;   /* (the canvas, to be given the keys; the status bar, to be drawn again) */
Widget *adv_add(Widget *w);     /* (one of the advanced mode's own widgets: shown and hidden with it) */
void adv_add_doc(Doc *d);       /* (a new document, shown) */
int adv_has_doc(const Doc *d);  /* (it's still open) */
void adv_ask_close(Doc *d);     /* (closed, after asking if it has changes not saved) */
void adv_opened(const char *path);   /* (a file chosen: opened as a document) */
void adv_damage_all(void);      /* (all of the document shown changed) */

/* ---------- advtools.c: the tools and the options bar ---------- */
extern Widget *adv_tools;       /* (to be drawn again when the colours change) */
void tools_make(void);
void tools_place(int W, int top, int bottom);
const char *tool_hovered(void); /* (the name of the tool under the pointer, or NULL) */
void choose_tool(int t);
void opt_layout(void);          /* (the options bar's settings, for the tool as it is now) */
void opt_size_sync(void);
/* Free Transform's numbers on it (the transform itself is advxform.c's) */
void xform_sync(void);
void xform_typed(Widget *w);
int xform_number_focused(void);
void xform_done(int commit);
void xform_settle(int commit);

/* ---------- advpanels.c: the panels, the layers' commands ---------- */
extern Widget *adv_panels, *adv_layerlist;   /* (to be drawn again when the document changes) */
void panels_make(void);
void panels_place(int px, int top, int bottom);
void colors_sync(void);
void layers_sync(void);
void hist_sync(void);
enum { LC_NEW = 1, LC_DUP, LC_DELETE, LC_MASK, LC_CLIP, LC_UP, LC_DOWN, LC_MERGE, LC_FLATTEN, LC_MERGE_VIS, LC_PROPS,
       LC_MASK_DELETE };
int can_merge_down(void);   /* (the layer and the one under it are both to be seen) */
void layer_cmd(int id);         /* (an LC_...) */

/* ---------- advdlg.c: the dialogs, the filters ---------- */
enum { ADJ_BRIGHTNESS, ADJ_LEVELS, ADJ_CURVES, ADJ_EXPOSURE, ADJ_INVERT, ADJ_POSTERIZE, ADJ_THRESHOLD, NADJ };
enum { PA_HUE_SAT, PA_BLACK_WHITE, PA_VIBRANCE, PA_DESATURATE, NPIXADJ };
extern const char *const adj_names[NADJ], *const pixadj_names[NPIXADJ], *const filter_names[FX_COUNT];
void layer_props_dialog(void);
void adjust_dialog(int kind);   /* (an ADJ_...: a layer) */
void pixadj_dialog(int which);  /* (a PA_...: the layer's own pixels) */
void filter_dialog(FxFilter kind);
const char *filter_last(void);
void filter_again(void);
Doc *dialog_doc(void);
void dialog_close(void);
void dialog_settle(int commit);
void step_interrupted(Doc *d);  /* (hist_interrupt's: the transform or the dialog whose step was open, finished) */

/* ---------- advmenu.c: the menus ---------- */
void menubar_clicked(Widget *w);
#endif
