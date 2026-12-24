/* Charts, whatever they're in: what one shows, drawn on a page, and read from and written to the files' own kinds of it
 * (OOXML's chart parts, OpenDocument's chart documents). Sheet's read cells; Show's have the values with them. */
#ifndef WORKS_PLOT_H
#define WORKS_PLOT_H
#include <stddef.h>
#include <stdint.h>

typedef struct Paper Paper;

enum { CH_COLUMN, CH_BAR, CH_LINE, CH_AREA, CH_PIE, CH_RING, CH_SCATTER, CH_RADAR, CH_KINDS };
enum { CH_NO_LEGEND, CH_RIGHT, CH_BELOW, CH_ABOVE };
enum { CH_SIDE, CH_STACKED, CH_FULL };                       /* (each beside the other; on it; as parts of 100%) */
enum { SAY_VALUE = 1, SAY_PART = 2, SAY_NAME = 4 };          /* (what's written at each point: the last two, a pie's) */
enum { X_LOW, X_HIGH, X_STEP, Y_LOW, Y_HIGH, Y_STEP, Z_LOW, Z_HIGH, Z_STEP, LIMITS };   /* (an axis' ends and its steps, when they're set; Z: how much, at the other side) */
enum { REF_NAME, REF_CATS, REF_VALS, REFS };

typedef struct {
	char *name;                  /* (NULL: "Series 1") */
	char *ref[REFS];             /* (the cells they're in, as the file says it; NULL: none) */
	uint32_t color;              /* (0xff000000 | it; 0: the usual) */
	double *v, *x;               /* (NAN: none; x: a scatter's, or NULL) */
	int cells;                   /* (how many its values are in, when it's only said which) */
	int dates;                   /* (its categories are numbers) */
	int as, pile;                /* (as: its own kind + 1, among columns, lines and areas, and pile how those are stacked; 0: the chart's) */
	int second;                  /* (measured by the axis at the other side) */
} PlotSeries;

typedef struct {
	int kind, stack, legend, points, joined, labels, grid;   /* (points: a line's marked; joined: a scatter's have a line through them; labels: SAY_...; grid: lines across) */
	int hide;                    /* (axes left out: 1 what they're of, 2 how much, 4 how much at the other side) */
	int filled;                  /* (a radar's lines are areas) */
	int fixed;                   /* (1 << X_LOW...: those of lim that are set) */
	double lim[LIMITS];
	char *title, *xname, *yname, *zname;
	char *fmt, *xfmt, *zfmt;     /* (how its numbers are written; NULL: as they come) */
	double days;                 /* (to add to its dates: 1462 where they count from 1904) */
	PlotSeries *s; int m, n;     /* (m series of n points) */
	char **cat;                  /* (n; NULL: numbered) */
	uint32_t *slice;             /* (n, a pie's: as a series' color; NULL: the usual) */
	/* its looks */
	uint32_t ink, back, edge;    /* (0xff000000 | the colour; back and edge 0: none) */
	double size, head;           /* (its letters, its title's: points) */
	double pen;                  /* (its lines: 1 as they are, on a page seen from so much further away more) */
	char font[64];
	uint32_t wheel[12]; int nwheel;   /* (the usual colours: 0, ours) */
	const char *empty;           /* (what it says when there's nothing to show) */
} Plot;

void plot_free(Plot *p);
Plot plot_copy(const Plot *p);
PlotSeries *plot_series(Plot *p);                       /* (one more) */
uint32_t plot_color(const Plot *p, int i);              /* (the usual, for the i-th) */
int plot_kind(const Plot *p, int i);                    /* (what a series is drawn as, how its kind's stacked, and whether by the second axis) */
int plot_pile(const Plot *p, int i);
int plot_second(const Plot *p, int i);
void plot_name(const Plot *p, int i, char *out, size_t n);
uint32_t color_lum(uint32_t c, double sm, double lm, double lo);   /* (its saturation and lightness times so much, and more) */
/* k: how much a point is, of the page's */
void plot_draw(Paper *p, const Plot *c, double x, double y, double w, double h, double k);

/* a number as a cell's format has it (Sheet's numfmt.c, which both have) */
int fmt_number(double v, const char *fmt, double days, char *out, size_t n);
#endif
