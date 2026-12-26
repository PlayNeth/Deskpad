/* Paint's advanced mode (View > Advanced Mode, Ctrl+Shift+A): Photoshop CS6's way of working, in Windows 2000's
 * look. Pictures are documents of layers (common/comp.c), several open as tabs; the tools, the options bar, the
 * panels (Color and Swatches, Adjustments, Layers, History) and the menus act on the document shown. adv.c is the
 * window and what holds it together, advtools.c the tools' buttons and the options bar, advpanels.c the panels and the
 * layers' commands, advdlg.c the dialogs, the adjustments and the filters, advmenu.c the menus and the keys (advwin.h
 * is what these five share); advview.c is the canvas and what the tools do on it, advxform.c Free Transform, advdoc.c
 * the documents, their files and their history. */
#ifndef DESKPAD_PAINT_ADV_H
#define DESKPAD_PAINT_ADV_H
#include "comp.h"
#include "ui.h"

#define ADV_MAX_HIST 50

/* one step of the history: what it changed, kept to be undone. Undoing swaps what's kept with what's there, so the
   same step redoes it: tiles (a layer's, or its mask's), the layers themselves (the stack, each one's settings), the
   selection, or the whole picture (cropped, resized: the picture as it was kept whole) */
typedef struct HTile {
	CompLayer *l;
	int t, is_mask;
	void *px;                  /* (the tile as it was; NULL: it wasn't there) */
} HTile;

typedef struct HStep {
	char name[64];
	HTile *tiles;
	int ntiles, cap;
	CompLayer **stack;         /* (the layers, bottom first, and each one's settings, as they were) */
	CompLayer *settings;
	int nstack, has_stack;
	int active;
	uint8_t *sel;              /* (the selection as it was) */
	int has_sel;
	CompImage *whole;          /* (the picture as it was: a crop, a new size) */
} HStep;

typedef struct Doc {
	CompImage *ci;
	int active;                /* (the layer worked on) */
	char path[4096], name[256];
	int modified, untitled;
	double zoom;               /* (1 = 100%) */
	double sx, sy;             /* (the picture's point at the canvas's top left) */
	uint8_t *sel;              /* (the selection: a byte a pixel, 0 out to 255 in; NULL: none) */
	int sel_x, sel_y, sel_w, sel_h;   /* (what's in it, at most) */
	HStep hist[ADV_MAX_HIST];
	unsigned steps;            /* (how many there have been: which one the last is) */
	int nhist, at;             /* (steps kept; the ones before `at` are done, the rest undone) */
	HStep *open;               /* (the step in progress) */
	CompLayer **gone;          /* (layers taken out, kept while a step could bring them back) */
	int ngone;
	/* the canvas's copy on the X server: the picture at 100% and halved for zooming out */
	Pixmap pm[8];
	Picture pic[8];
	int levels, dirty_x0, dirty_y0, dirty_x1, dirty_y1, dirty;
	struct Doc *next;
} Doc;

/* ---------- advdoc.c ---------- */
Doc *doc_new_blank(int w, int h, uint32_t fill, const char *name);   /* (fill 0: transparent) */
int doc_layered_file(const char *path);
Doc *doc_open(const char *path, char *err, size_t errn);              /* (layers from .ora and .psd; else one) */
Doc *doc_wrap(CompImage *ci, const char *name, const char *path);     /* (a picture made elsewhere: its document) */
int doc_save(Doc *d, const char *path, int *flattened, char *err, size_t errn);
void doc_free(Doc *d);
const char *doc_title(const Doc *d, char *buf, size_t n);   /* (lago.jpg @ 66,7% (Camada 1, RGB/8) *) */

/* the history: a step begun, what it will change noted as it goes, then ended (or dropped) */
extern void (*hist_interrupt)(Doc *d);   /* (called when a step begins, or Undo or Redo, while one is open) */
void hist_begin(Doc *d, const char *name);
void hist_tile(Doc *d, CompLayer *l, int tx, int ty);      /* (before a tile of a layer's pixels changes) */
void hist_mask_tile(Doc *d, CompLayer *l, int tx, int ty); /* (...or of its mask) */
void hist_whole(Doc *d, CompImage *next);                   /* (the picture cropped or resized: next in its place) */
void hist_layers(Doc *d);                                /* (before the layers themselves change) */
void hist_selection(Doc *d);                             /* (before the selection changes) */
void hist_end(Doc *d);
void hist_drop(Doc *d);   /* (the step in progress forgotten: what it changed already put back by the caller) */
int hist_undo(Doc *d);
int hist_redo(Doc *d);
void hist_goto(Doc *d, int at);                          /* (the History panel: back or forward to a step) */

/* the selection */
void sel_none(Doc *d);
void sel_all(Doc *d);
void sel_invert(Doc *d);
void sel_rect(Doc *d, int x, int y, int w, int h, int ellipse, int mode);   /* mode: 0 new, 1 add, 2 subtract, 3 intersect */
void sel_poly(Doc *d, const int *pts, int n, int mode);
void sel_wand(Doc *d, int x, int y, int tolerance, int contiguous, int all_layers, int mode);
void sel_bounds(Doc *d);
static inline int sel_at(const Doc *d, int x, int y) { return d->sel ? d->sel[(size_t)y * (size_t)comp_width(d->ci) + (size_t)x] : 255; }

static inline uint32_t less(uint32_t p, uint32_t keep)   /* (a pixel, premultiplied: keep of 255 of it) */
{
	uint32_t o = 0;
	for (int sh = 0; sh < 32; sh += 8)
		o |= (((p >> sh & 255) * keep + 127) / 255) << sh;
	return o;
}

/* ---------- advview.c ---------- */
enum { AT_MOVE, AT_MARQUEE, AT_ELLIPSE, AT_LASSO, AT_WAND, AT_CROP, AT_PICK, AT_BRUSH, AT_PENCIL, AT_ERASER,
       AT_GRADIENT, AT_BUCKET, AT_TEXT, AT_HAND, AT_ZOOM, AT_COUNT };

typedef struct {
	int tool;
	uint32_t fg, bg;           /* (plain 0xRRGGBB, opaque) */
	int size, hardness, opacity, flow;   /* (the brush: size in pixels; the rest 0..100) */
	int sel_mode, feather, tolerance, contiguous, sample_all, anti_alias;
	int grad_kind;             /* (0 linear, 1 radial) */
	int auto_select;
} AdvTools;

extern AdvTools AT;

Widget *view_new(UiWindow *uw);
void view_layout(int x, int y, int w, int h);
void view_show(Doc *d);                 /* (the document shown changed) */
void view_damage(Doc *d, int x, int y, int w, int h);   /* (its pixels changed there: drawn again) */
void view_zoom(double z, int cx, int cy);   /* (cx, cy: the canvas's point kept in place; -1: the middle) */
void view_middle(double *x, double *y);     /* (the picture's point in the middle of what's in sight) */
void view_fit(void);
void view_tool_changed(void);
void view_status(char *out, size_t n);  /* (the pointer's place and the colour under it) */
void view_on_change(void (*cb)(void));  /* (the layers, the history, the title: redrawn) */
void view_free_doc(Doc *d);             /* (its server copy gone) */

void view_nudge(int dx, int dy);        /* (the arrows: the layer, or what's selected of it, moved) */

/* ---------- advxform.c ---------- */
int xform_begin(Doc *d, const char *name);   /* (1: begun; 0: there's nothing there; -1: not a layer that can be) */
void xform_end(int commit);
int xform_active(const Doc *d);         /* (d NULL: any document's) */
int xform_dragging(void);
void xform_show(void);
void xform_point(int i, double *x, double *y);   /* (its box's corners, 0-3 round it; the sides, 4-7; the centre, 8) */
void xform_numbers(double *w, double *h, double *angle);       /* (1: the size it was; degrees) */
void xform_set_numbers(double w, double h, double angle);
void xform_nudge(int dx, int dy);
void xform_turn(int quarters);
void xform_mirror(int across);
int xform_undo(void);
enum { XFORM_FREE, XFORM_DISTORT, XFORM_PERSPECTIVE };          /* (what dragging a handle does, with no key held) */
void xform_set_mode(int m);
int xform_mode(void);
void xform_press(double x, double y, double zoom, unsigned state);
void xform_motion(double x, double y, unsigned state);
void xform_release(void);

/* ---------- adv.c ---------- */
int adv_on(void);
int adv_unsaved(void);   /* (a picture with changes not saved) */
void adv_enter(UiWindow *uw);
int adv_open(UiWindow *uw, const char *path, int keep_classic);   /* (0 when it opened) */
void adv_leave(void);
int view_dragging(void);                 /* (a stroke, a move or a selection under way) */
void adv_changed(void);                 /* (the document's layers or history changed: the panels, the title) */

/* ---------- advpanels.c ---------- */
void adv_colors_changed(void);          /* (the colours picked from the picture: the sliders follow) */

/* ---------- advmenu.c ---------- */
int adv_key(UiWindow *uw, KeySym sym, unsigned state);
#endif
