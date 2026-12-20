/* Filters and adjustments: the Filter and Image > Adjustments menus of Paint's advanced mode, on comp.h's layers.
 * An adjustment that does the same to every value of a channel is a lookup table (a CL_ADJUST layer's lut[3][256]):
 * the builders here make them (Levels, Curves, Brightness/Contrast, Exposure, Invert, Posterize, Threshold), each
 * put after what the tables already do, so a channel's own Levels and then the master's are two calls. The rest
 * look at the whole colour (Hue/Saturation, Black & White, Vibrance, Color Balance, Photo Filter, Gradient Map) and
 * are worked out a pixel at a time. Filters look at the neighbours: they work on a picture in memory, premultiplied
 * 0xAARRGGBB as the layers' tiles are, so a layer is read into one (as much as the filter can reach), filtered and
 * written back to its tiles; a preview reads only the part shown, with the margin the filter needs (fx_margin).
 * Past the picture's edges its edge pixels go on. A selection, a byte a pixel (255: all of the filter, 0: none),
 * limits any of them; NULL: everything. Functions returning int give 0, or -1 when there's no memory. */
#ifndef DESKPAD_COMPFX_H
#define DESKPAD_COMPFX_H
#include <stdint.h>
#include "comp.h"

/* ---------- lookup tables (lut[0]: red, [1]: green, [2]: blue) ---------- */

enum { FX_RED = 1, FX_GREEN = 2, FX_BLUE = 4, FX_RGB = 7 };   /* (which tables a builder changes) */

void fx_lut_identity(uint8_t lut[3][256]);
/* Levels: input black and white (0..255), gamma (0.1..9.99; 1: none), output black and white */
void fx_lut_levels(uint8_t lut[3][256], int ch, int in_black, float gamma, int in_white, int out_black, int out_white);
/* Curves: n points (2..32) as x, y pairs in 0..255, x increasing, joined by a monotone cubic (PCHIP: no overshoot);
   flat past the first and last. -1: bad points */
int fx_lut_curves(uint8_t lut[3][256], int ch, const int *xy, int n);
/* Brightness/Contrast without "Use Legacy": brightness -150..150, contrast -50..100, curves that keep black and
   white where they are (an approximation of Photoshop's) */
void fx_lut_brightness_contrast(uint8_t lut[3][256], int ch, int brightness, int contrast);
/* Exposure, worked out in linear light: exposure in stops (-20..20), offset (-0.5..0.5), gamma (0.01..9.99) */
void fx_lut_exposure(uint8_t lut[3][256], int ch, float exposure, float offset, float gamma);
void fx_lut_invert(uint8_t lut[3][256], int ch);
void fx_lut_posterize(uint8_t lut[3][256], int ch, int levels);   /* (2..255) */
/* each channel by itself (FA_THRESHOLD goes by the pixel's lightness, as Photoshop's) */
void fx_lut_threshold(uint8_t lut[3][256], int ch, int level);
/* the tables on a picture (premultiplied), w x h, stride pixels a row; sel_stride bytes a row of sel */
void fx_lut_apply(uint8_t lut[3][256], uint32_t *px, int w, int h, int stride, const uint8_t *sel, int sel_stride);
/* ...and on a layer's pixels (sel: a byte for each pixel of the picture, comp_width() a row) */
int fx_lut_layer(CompImage *ci, CompLayer *l, uint8_t lut[3][256], const uint8_t *sel);

/* ---------- adjustments a pixel at a time ---------- */

typedef enum {
	FA_HUE_SAT, FA_BLACK_WHITE, FA_VIBRANCE, FA_COLOR_BALANCE, FA_PHOTO_FILTER, FA_GRADIENT_MAP, FA_THRESHOLD,
	FA_COUNT
} FxAdjustKind;

typedef struct {
	float pos;      /* (0..1, increasing) */
	uint32_t rgb;   /* (0xRRGGBB) */
} FxStop;

typedef struct {
	FxAdjustKind kind;
	union {
		struct {
			int hue, sat, light;   /* (-180..180, -100..100, -100..100; colorize: hue 0..360, sat 0..100) */
			int colorize;
		} hs;
		struct {
			int w[6];   /* (reds, yellows, greens, cyans, blues, magentas: -200..300 %; Photoshop's 40 60 40 60 20 80) */
		} bw;
		struct {
			int vibrance, sat;   /* (-100..100 each) */
		} vib;
		struct {
			int cr[3], mg[3], yb[3];   /* (cyan-red, magenta-green, yellow-blue -100..100: [0] shadows, [1] midtones,
			                              [2] highlights) */
			int preserve;              /* (keep each pixel's lightness) */
		} cb;
		struct {
			uint32_t rgb;   /* (the filter's colour, 0xRRGGBB) */
			int density;    /* (0..100) */
			int preserve;
		} pf;
		struct {
			const FxStop *stops;   /* (n >= 1; the darkest to the lightest) */
			int n, reverse;
		} gm;
		struct {
			int level;   /* (1..255: lighter than this white, else black) */
		} th;
	};
} FxAdjust;

/* on a picture (premultiplied), or on a layer's pixels */
int fx_adjust_buf(const FxAdjust *a, uint32_t *px, int w, int h, int stride, const uint8_t *sel, int sel_stride);
int fx_adjust(CompImage *ci, CompLayer *l, const FxAdjust *a, const uint8_t *sel);

/* ---------- filters ---------- */

typedef enum {
	FX_GAUSSIAN, FX_BOX, FX_MOTION, FX_RADIAL, FX_UNSHARP, FX_SHARPEN, FX_SHARPEN_MORE, FX_NOISE, FX_MEDIAN,
	FX_PIXELATE, FX_EMBOSS, FX_FIND_EDGES, FX_CLOUDS,
	FX_COUNT
} FxFilter;

typedef struct {
	FxFilter kind;
	float radius;     /* (Gaussian Blur, Unsharp Mask: the blur's standard deviation, 0.1..250; Box Blur: whole
	                     pixels; Median: 1..5) */
	float amount;     /* (Unsharp Mask 1..500 %; Add Noise 0.1..400 %; Radial Blur 1..100; Emboss 1..500 %) */
	float angle;      /* (degrees, counter-clockwise from the right: Motion Blur, Emboss) */
	float distance;   /* (Motion Blur 1..2000 pixels; Emboss: its height, 1..100) */
	int threshold;    /* (Unsharp Mask: 0..255 levels) */
	int cell;         /* (Mosaic: 2..1000 pixels, squares from the picture's corner) */
	int gaussian;     /* (Add Noise: a normal distribution, else uniform) */
	int mono;         /* (Add Noise: the same for the three channels) */
	int zoom;         /* (Radial Blur: 0 spins, 1 zooms) */
	float cx, cy;     /* (Radial Blur's centre, in the picture's pixels) */
	uint32_t fg, bg;  /* (Clouds' colours, 0xRRGGBB) */
	uint32_t seed;    /* (Add Noise, Clouds) */
} FxParams;

/* the filter on a layer's pixels: tiles made where the result shows, given back where it's all transparent; a layer
   with lock_alpha keeps its transparency. sel: a byte for each pixel of the picture, comp_width() a row */
int fx_filter(CompImage *ci, CompLayer *l, const FxParams *p, const uint8_t *sel);
/* ...on a picture in memory, w x h, stride pixels a row, whose top left is the layer's (ox, oy) (where the noise,
   the clouds, the mosaic's squares and the radial blur's centre are) */
int fx_filter_buf(const FxParams *p, uint32_t *px, int w, int h, int stride, int ox, int oy, const uint8_t *sel,
                  int sel_stride);
/* how far a filter reaches (pixels): what a part must be read with to be filtered right */
int fx_margin(const FxParams *p);
/* a layer's pixels (premultiplied) at x, y, w, h; the edge pixels carried on past the picture */
void fx_read(CompImage *ci, CompLayer *l, int x, int y, int w, int h, uint32_t *out, int stride);
/* a preview: x, y, w, h of the layer as fx_filter() would make it, without changing the layer (what's outside the
   picture left as it was in out) */
int fx_preview(CompImage *ci, CompLayer *l, const FxParams *p, int x, int y, int w, int h, uint32_t *out, int stride,
               const uint8_t *sel);

/* each filter by name */
int fx_gaussian(CompImage *ci, CompLayer *l, float radius, const uint8_t *sel);
int fx_gaussian_buf(uint32_t *px, int w, int h, int stride, float radius, const uint8_t *sel, int sel_stride);
int fx_box_blur(CompImage *ci, CompLayer *l, int radius, const uint8_t *sel);
int fx_motion_blur(CompImage *ci, CompLayer *l, float angle, float distance, const uint8_t *sel);
int fx_radial_blur(CompImage *ci, CompLayer *l, int zoom, float amount, float cx, float cy, const uint8_t *sel);
int fx_unsharp(CompImage *ci, CompLayer *l, float amount, float radius, int threshold, const uint8_t *sel);
int fx_sharpen(CompImage *ci, CompLayer *l, int more, const uint8_t *sel);
int fx_add_noise(CompImage *ci, CompLayer *l, float amount, int gaussian, int mono, uint32_t seed, const uint8_t *sel);
int fx_median(CompImage *ci, CompLayer *l, int radius, const uint8_t *sel);
int fx_pixelate(CompImage *ci, CompLayer *l, int cell, const uint8_t *sel);
int fx_emboss(CompImage *ci, CompLayer *l, float angle, int height, float amount, const uint8_t *sel);
int fx_find_edges(CompImage *ci, CompLayer *l, const uint8_t *sel);
int fx_clouds(CompImage *ci, CompLayer *l, uint32_t fg, uint32_t bg, uint32_t seed, const uint8_t *sel);

/* threads the big filters are shared between (0: as many as the processor has, at most 16; 1: none) */
void fx_threads(int n);

/* names for the menus (English, for _()) */
const char *fx_filter_name(FxFilter f);
const char *fx_adjust_name(FxAdjustKind k);

#endif
