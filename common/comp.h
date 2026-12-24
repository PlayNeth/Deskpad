/* Layers, composited: the engine under Paint's advanced mode (and Movie Maker's tracks at a moment). A picture is
 * a stack of layers the same size; each layer keeps its pixels in tiles of COMP_TILE x COMP_TILE, made only where
 * something was drawn (an empty layer costs nothing), premultiplied 0xAARRGGBB as raster.c's pictures are. Layers
 * have a blend mode (the W3C compositing modes, Photoshop's names), an opacity, a mask, can clip to the one below,
 * and an adjustment layer changes the colours of what's under it through lookup tables. What's composited is kept
 * a tile at a time and worked out again only where something changed; the work is shared between threads. */
#ifndef DESKPAD_COMP_H
#define DESKPAD_COMP_H
#include <stdint.h>

#define COMP_TILE 64

typedef enum {
	CB_NORMAL, CB_DISSOLVE,
	CB_DARKEN, CB_MULTIPLY, CB_COLOR_BURN, CB_LINEAR_BURN, CB_DARKER_COLOR,
	CB_LIGHTEN, CB_SCREEN, CB_COLOR_DODGE, CB_LINEAR_DODGE, CB_LIGHTER_COLOR,
	CB_OVERLAY, CB_SOFT_LIGHT, CB_HARD_LIGHT, CB_VIVID_LIGHT, CB_LINEAR_LIGHT, CB_PIN_LIGHT, CB_HARD_MIX,
	CB_DIFFERENCE, CB_EXCLUSION, CB_SUBTRACT, CB_DIVIDE,
	CB_HUE, CB_SATURATION, CB_COLOR, CB_LUMINOSITY,
	CB_COUNT
} CompBlend;

typedef enum { CL_PIXELS, CL_ADJUST } CompKind;

typedef struct CompLayer {
	CompKind kind;
	char name[128];
	int visible, opacity, fill;   /* (0..255: fill is the layer's own pixels' share, opacity its effects' too) */
	CompBlend blend;
	int clip;                     /* (shown only where the layer under it is: a clipping mask) */
	int lock_alpha;               /* (painting keeps its transparent parts transparent) */
	uint32_t **tiles;             /* (tiles_x * tiles_y pointers; NULL: transparent there) */
	uint8_t **mask;               /* (NULL: no mask; else per tile, NULL: the mask's default there) */
	uint8_t mask_default;         /* (255: shows all; 0: hides all) */
	int mask_on;
	uint8_t lut[3][256];          /* (CL_ADJUST: each channel through its table) */
	int set[6];                   /* (CL_ADJUST: the settings its tables were made from, to be opened again with: the program's) */
	void *user;                   /* (the program's: a text layer's text, say) */
	int ntiles;                   /* (how many tiles it was made with: the picture's then) */
} CompLayer;

typedef struct CompImage CompImage;

CompImage *comp_new(int w, int h);
void comp_free(CompImage *ci);
int comp_width(const CompImage *ci);
int comp_height(const CompImage *ci);
int comp_count(const CompImage *ci);
CompLayer *comp_layer(CompImage *ci, int i);   /* (0: the bottom one) */
/* a new layer put at index i (pushed up from there); NULL when there's no memory */
CompLayer *comp_insert(CompImage *ci, int i, CompKind kind, const char *name);
void comp_remove(CompImage *ci, int i);
void comp_move(CompImage *ci, int from, int to);
/* a layer taken out without freeing it (an undo may put it back), put back at i, and freed for good */
CompLayer *comp_detach(CompImage *ci, int i);
void comp_attach(CompImage *ci, int i, CompLayer *l);
void comp_layer_free(CompImage *ci, CompLayer *l);
/* a new layer like l: its settings, a copy of its pixels and mask (NULL: no memory) */
CompLayer *comp_layer_dup(CompImage *ci, const CompLayer *l);
/* a mask for l, made (hidden: all hidden; else all showing) */
int comp_mask_add(CompImage *ci, CompLayer *l, int hidden);
uint8_t *comp_mask_tile(CompImage *ci, CompLayer *l, int tx, int ty, int make);
/* the picture's own copy, its layers' pixels and all, w x h with the old one's (x, y) at the new one's top left (a
   crop, a canvas size: the new one; NULL: no memory) */
CompImage *comp_reframe(CompImage *ci, int x, int y, int w, int h);
int comp_tiles_x(const CompImage *ci);
int comp_tiles_y(const CompImage *ci);

/* a layer's pixel (premultiplied) and a place to write one: the tile made if it isn't there yet (NULL: no memory) */
uint32_t comp_get(const CompImage *ci, const CompLayer *l, int x, int y);
uint32_t *comp_tile(CompImage *ci, CompLayer *l, int tx, int ty, int make);
/* a layer's pixels from a picture of plain (not premultiplied, opaque or not) 0xAARRGGBB, w x h at (x, y) */
int comp_put(CompImage *ci, CompLayer *l, const uint32_t *px, int w, int h, int stride, int x, int y);
/* tiles left fully transparent given back (after erasing) */
void comp_trim(CompImage *ci, CompLayer *l);

/* something changed in x, y, w, h (a layer's pixels, or any layer's settings: then the whole picture) */
void comp_damage(CompImage *ci, int x, int y, int w, int h);
void comp_damage_all(CompImage *ci);

/* x, y, w, h of the composited picture, premultiplied 0xAARRGGBB (as XRender's ARGB32 pictures are), stride in
   pixels. What's kept is used; the rest worked out, by the threads */
void comp_render(CompImage *ci, int x, int y, int w, int h, uint32_t *out, int stride);
/* ...and flattened: over an opaque colour (0xRRGGBB), or with plain alpha (opaque < 0: for PNG and the like) */
void comp_flatten(CompImage *ci, int x, int y, int w, int h, uint32_t *out, int stride, long opaque);

/* the worker threads (0: as many as the processor has, at most 16) */
void comp_threads(int n);

/* one pixel blended, for tests and the brush's preview: premultiplied backdrop b, source s, at opacity a */
uint32_t comp_blend_px(uint32_t b, uint32_t s, CompBlend mode, int opacity);
const char *comp_blend_name(CompBlend mode);   /* (English, for N_(): "Multiply") */

/* a pixel with its alpha multiplied into its colours, and taken out of them again */
static inline uint32_t comp_premul(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255)
		return p;
	if (!a)
		return 0;
	uint32_t r = ((p >> 16 & 255) * a + 127) / 255, g = ((p >> 8 & 255) * a + 127) / 255, b = ((p & 255) * a + 127) / 255;
	return a << 24 | r << 16 | g << 8 | b;
}

static inline uint32_t comp_unpremul(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255 || !a)
		return a ? p : 0;
	uint32_t r = ((p >> 16 & 255) * 255 + a / 2) / a, g = ((p >> 8 & 255) * 255 + a / 2) / a, b = ((p & 255) * 255 + a / 2) / a;
	return a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

#endif
