/* Paint: Windows 2000's, with FFmpeg reading and writing the pictures (PNG, JPEG, BMP, GIF, TIFF, WebP, and the
 * first frame of whatever else it decodes) and stretching them. canvas.c is the picture and its tools, main.c the
 * window: the tool box, the colour box, the menus and the dialogs. */
#ifndef DESKPAD_PAINT_H
#define DESKPAD_PAINT_H
#include "raster.h"
#include "ui.h"

enum {
	T_FREESEL, T_SELECT, T_ERASER, T_FILL, T_PICK, T_MAGNIFY, T_PENCIL, T_BRUSH, T_AIRBRUSH, T_TEXT, T_LINE,
	T_CURVE, T_RECT, T_POLYGON, T_ELLIPSE, T_ROUNDRECT, NTOOLS
};

typedef struct {
	Image img;
	uint32_t fg, bg;
	int tool, prev_tool;
	/* each tool's option (the box under the tools) */
	int line_w;            /* 1..5: lines, curves and shapes' outlines */
	int brush;             /* 0..11: four shapes (round, square, /, \), three sizes each */
	int eraser;            /* 0..3 */
	int spray;             /* 0..2 */
	int fill_style;        /* 0 outline, 1 outline and fill, 2 fill */
	int transparent;       /* selections and text: the background colour left out */
	int magnify;           /* 0..3: 1, 2, 6, 8 times */
	int zoom, grid;
	char path[4096];
	int modified;
	/* the text tool's font */
	char font_family[128];
	int font_size, font_bold, font_italic;
} Paint;

extern Paint P;

/* ---------- canvas.c ---------- */
Widget *canvas_new(UiWindow *uw);
void canvas_layout(int x, int y, int w, int h);
void canvas_changed(void);            /* the whole picture new (opened, resized): shown again */
void canvas_set_zoom(int z, int cx, int cy);   /* (cx, cy: the picture's point to keep in place; -1: the middle) */
void canvas_tool_changed(void);       /* (what's in progress finished first) */
void canvas_finish(void);             /* a selection or text being worked on, put down */
void canvas_undo(void);
void canvas_redo(void);
int canvas_can_undo(void);
int canvas_can_redo(void);
int canvas_has_selection(void);
void canvas_cut(void);
void canvas_copy(void);
void canvas_paste(void);
int canvas_selection_picture(Image *out);   /* (a copy of what's selected; free it) */
void canvas_text_font_changed(void);        /* (the Fonts bar changed: the text again) */
void canvas_clear_selection(void);
void canvas_select_all(void);
/* Image menu: on the selection when there is one, else the whole picture */
void canvas_flip(int horizontal);
void canvas_rotate(int quarters);
void canvas_stretch(int sx_pct, int sy_pct, int skew_x, int skew_y);
void canvas_invert(void);
void canvas_clear_image(void);
void canvas_resize(int w, int h);     /* (Attributes: the canvas's size, the picture kept at its top left) */
void canvas_load(Image *im);          /* (a new picture: nothing to undo) */
/* the status bar's text: the pointer's place, and a size being drawn */
void canvas_status(char *pos, size_t pn, char *size, size_t sn);
void canvas_on_change(void (*cb)(void));   /* (the status bar, the title) */
void canvas_on_pick(void (*cb)(void));     /* (a colour picked up, or a tool done: the boxes redrawn) */

/* ---------- main.c ---------- */
void paint_classic_shown(void);   /* (advanced mode turned off: classic Paint's widgets back as they were) */
#endif
