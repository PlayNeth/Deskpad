/* .xlsx, read a piece at a time straight into the cells, and written the same way. */
#define _GNU_SOURCE   /* (memmem) */
#include "files.h"
#include "functions.h"
#include "util.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define PREL "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
static const char decl[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
#define NS "xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\""

/* ---------- reading ---------- */

static const char *const builtin[50] = {[1] = "0", [2] = "0.00", [3] = "#,##0", [4] = "#,##0.00", [5] = "#,##0;-#,##0", [6] = "#,##0;[Red]-#,##0", [7] = "#,##0.00;-#,##0.00",
	[8] = "#,##0.00;[Red]-#,##0.00", [9] = "0%", [10] = "0.00%", [11] = "0.00E+00", [12] = "# ?/?", [13] = "# ?\?/?\?", [15] = "d-mmm-yy", [16] = "d-mmm", [17] = "mmm-yy",
	[18] = "h:mm AM/PM", [19] = "h:mm:ss AM/PM", [20] = "h:mm", [21] = "h:mm:ss", [37] = "#,##0;-#,##0", [38] = "#,##0;[Red]-#,##0", [39] = "#,##0.00;-#,##0.00",
	[40] = "#,##0.00;[Red]-#,##0.00", [45] = "mm:ss", [46] = "[h]:mm:ss", [47] = "mm:ss.0", [48] = "##0.0E+0", [49] = "@"};

static const uint32_t palette[56] = {0x000000, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0xff00ff, 0x00ffff, 0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080,
	0xc0c0c0, 0x808080, 0x9999ff, 0x993366, 0xffffcc, 0xccffff, 0x660066, 0xff8080, 0x0066cc, 0xccccff, 0x000080, 0xff00ff, 0xffff00, 0x00ffff, 0x800080, 0x800000, 0x008080,
	0x0000ff, 0x00ccff, 0xccffff, 0xccffcc, 0xffff99, 0x99ccff, 0xff99cc, 0xcc99ff, 0xffcc99, 0x3366ff, 0x33cccc, 0x99cc00, 0xffcc00, 0xff9900, 0xff6600, 0x666699, 0x969696,
	0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};

typedef struct { char font[48]; uint16_t size, flags, from; uint32_t color; int under, raised, scheme, family; } Font;   /* (from: a Source's) */
typedef struct { uint32_t color; uint16_t from, back; int pattern; } Fill;   /* (color: 0 none, 0xffffffff nothing's said of it, else 0xff000000 | it) */
typedef struct { uint8_t line[5]; uint32_t color[5]; uint16_t from[5]; int ways; } Edges;   /* (the fifth: from corner to corner) */
typedef struct {
	Book *b;
	Zip z;
	uint32_t *str, nstr;
	uint16_t *xf;
	int nxf;
	Later later;
	int again;                 /* (it asks to be worked out anew when it's opened) */
	int bad, loose;            /* (loose: its theme can't be kept, so its colours are written by themselves) */
	char (*drawing)[64];       /* (each sheet's, by its slot: its relation's name) */
	Dxf *dxf;                  /* (the looks conditional formats have) */
	int ndxf;
	CondIn cond;
} In;

int color_in(const Book *b, const Xml *x, uint32_t *c)
{
	const char *a;
	double t = attr_num(x, "tint", 0);
	if ((a = xml_attr(x, "rgb")))
		*c = (uint32_t)strtoul(strlen(a) > 6 ? a + strlen(a) - 6 : a, NULL, 16);
	else if ((a = xml_attr(x, "theme"))) {
		static const int as[4] = {1, 0, 3, 2};   /* (light and dark change places) */
		int i = atoi(a);
		if (i < 0 || i > 11)
			return 0;
		*c = b->theme[i < 4 ? as[i] : i];
	} else if ((a = xml_attr(x, "indexed"))) {
		int i = atoi(a);
		if (i < 0 || i > 63)
			return 0;
		*c = b->palette ? b->palette[i] : palette[i < 8 ? i : i - 8];
	} else
		return 0;
	*c = color_tint(*c, t < -1 ? -1 : t > 1 ? 1 : t);
	return 1;
}

/* the same, and how it was said (0: by itself, as c has it). all: that too, when it's one we'd have for none */
static int color_from(const In *in, const Xml *x, uint32_t *c, uint16_t *from, int all)
{
	Book *b = in->b;
	const char *a;
	int is = color_in(b, x, c);
	Color k = {.rgb = is ? *c : 0, .kind = AS_NOTHING};
	if (xml_attr(x, "rgb"))
		k.kind = !*c || all ? AS_RGB : AS_NOTHING;
	else if ((a = xml_attr(x, "theme")))
		k.kind = in->loose ? AS_NOTHING : AS_THEME, k.n = atoi(a);
	else if ((a = xml_attr(x, "indexed")))
		k.kind = AS_INDEXED, k.n = atoi(a);
	else if (attr_on(x, "auto", 0))
		k.kind = AS_AUTO;
	if (k.kind == AS_THEME || k.kind == AS_INDEXED)
		k.tint = attr_num(x, "tint", 0), k.tint = isfinite(k.tint) ? k.tint : 0;
	*from = k.kind == AS_NOTHING ? 0 : book_color(b, k);
	b->lost |= k.kind != AS_NOTHING && !*from ? LOSE_LOOK : 0;   /* (thousands of them: these by themselves, then) */
	return is;
}

static int there(const Zip *z, const char *name)
{
	ZipIn f;
	if (zip_entry(z, name, &f) != 0)
		return 0;
	zip_end(&f);
	return 1;
}

static int keep_part(In *in, const char *path, const char *as, const char *type)   /* (to be written back as it is, called as; 0: it isn't there) */
{
	Book *b = in->b;
	Text t = part_whole(&in->z, path);
	if (!t.p)
		return 0;
	b->keep = grown(b->keep, (size_t)(b->nkeep + 1) * sizeof *b->keep);
	b->keep[b->nkeep++] = (Keep){.name = xstrdup(as), .type = xstrdup(type), .data = (uint8_t *)t.p, .n = t.n};
	return 1;
}

/* the theme's own pictures, and what says which they are: 0 when it goes by anything else (it can't be kept, then) */
static int theme_rels(In *in, const char *path)
{
	static const struct { const char *end, *type; } types[] = {{".png", "image/png"}, {".jpeg", "image/jpeg"}, {".jpg", "image/jpeg"}, {".gif", "image/gif"}, {".wmf", "image/x-wmf"}, {".emf", "image/x-emf"}};
	Rel *rel;
	Text t = {0};
	int n = rels_of(&in->z, path, &rel), ok = 1, was = in->b->nkeep;
	text_printf(&t, "%s" PREL, decl);
	for (int i = 0; i < n && ok; i++) {
		const char *end = strrchr(rel[i].to, '.');
		int k = 0;
		while (end && k < LEN(types) && strcasecmp(end, types[k].end))
			k++;
		if (!(ok = rel[i].kind == REL_IMAGE && end && k < LEN(types)))
			break;
		char as[64];
		snprintf(as, sizeof as, "xl/theme/media/image%d%s", i + 1, types[k].end);
		ok = keep_part(in, rel[i].to, as, types[k].type);
		text_printf(&t, "<Relationship Id=\""), text_xml(&t, rel[i].id, strlen(rel[i].id));
		text_printf(&t, "\" Type=\"" REL "/image\" Target=\"media/image%d%s\"/>", i + 1, types[k].end);
	}
	free(rel);
	for (; !ok && in->b->nkeep > was; in->b->nkeep--) {
		Keep *k = &in->b->keep[in->b->nkeep - 1];
		free(k->name), free(k->type), free(k->data);
	}
	if (!n || !ok) {
		free(t.p);
		return ok;
	}
	text_printf(&t, "</Relationships>");
	in->b->keep = grown(in->b->keep, (size_t)(in->b->nkeep + 1) * sizeof *in->b->keep);
	in->b->keep[in->b->nkeep++] = (Keep){.name = xstrdup("xl/theme/_rels/theme1.xml.rels"), .type = xstrdup(""), .data = (uint8_t *)t.p, .n = t.n};
	return 1;
}

static void theme(In *in, const char *path)
{
	static const char *const names[12] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
	ZipIn f;
	Xml x;
	int k, i = -1;
	if (zip_entry(&in->z, path, &f) != 0)
		return;
	in->loose = !theme_rels(in, path) || !keep_part(in, path, "xl/theme/theme1.xml", "application/vnd.openxmlformats-officedocument.theme+xml");
	in->b->lost |= in->loose ? LOSE_LOOK : 0;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT)
			continue;
		const char *n = xml_local(x.name), *a;
		if (k == XML_END) {
			if (!strcmp(n, "clrScheme"))
				break;
			continue;
		}
		for (int j = 0; j < 12; j++)
			if (!strcmp(n, names[j]))
				i = j;
		if (i >= 0 && ((!strcmp(n, "srgbClr") && (a = xml_attr(&x, "val"))) || (!strcmp(n, "sysClr") && (a = xml_attr(&x, "lastClr")))))
			in->b->theme[i] = (uint32_t)strtoul(a, NULL, 16) & 0xffffff;
	}
	xml_close(&x), zip_end(&f);
}

/* the file's own colours for those that go by number: they're after all that asks for them */
static void palette_in(In *in)
{
	ZipIn f;
	char q[16384 + 16];
	size_t k, had = 0;
	int is = 0, n = 0;
	Xml x;
	if (zip_entry(&in->z, "xl/styles.xml", &f) != 0)
		return;
	while (!is && (k = zip_read(&f, q + had, 16384)) > 0) {   /* (most have none: only looked for) */
		had += k, is = memmem(q, had, "indexedColors", 13) != NULL;
		k = had > 12 ? 12 : had, memmove(q, q + had - k, k), had = k;
	}
	zip_end(&f);
	if (!is || zip_entry(&in->z, "xl/styles.xml", &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	for (int e; (e = xml_next(&x)) > 0 && n < 64;) {
		const char *a = e == XML_START && !strcmp(xml_local(x.name), "rgbColor") ? xml_attr(&x, "rgb") : NULL;
		if (!a)
			continue;
		if (!in->b->palette) {
			in->b->palette = grown(NULL, 64 * sizeof *in->b->palette);
			for (int i = 0; i < 64; i++)
				in->b->palette[i] = palette[i < 8 ? i : i - 8];
		}
		in->b->palette[n++] = (uint32_t)strtoul(strlen(a) > 6 ? a + strlen(a) - 6 : a, NULL, 16) & 0xffffff;
	}
	xml_close(&x), zip_end(&f);
}

static const char *const unders[] = {"single", "double", "singleAccounting", "doubleAccounting"};

int line_in(const char *s)
{
	return !s || !strcmp(s, "none") ? L_NONE : !strcmp(s, "medium") ? L_MEDIUM : !strcmp(s, "thick") ? L_THICK : !strcmp(s, "double") ? L_DOUBLE
	       : !strncmp(s, "mediumDash", 10) || !strcmp(s, "slantDashDot") || !strncmp(s, "dash", 4) ? L_DASHED : !strcmp(s, "dotted") || !strcmp(s, "hair") ? L_DOTTED : L_THIN;
}

/* the names an .xlsx has for a fill's pattern (Unseen's) */
static const char *const patterns[PATTERNS] = {"", "solid", "mediumGray", "darkGray", "lightGray", "darkHorizontal", "darkVertical", "darkDown", "darkUp", "darkGrid", "darkTrellis",
	"lightHorizontal", "lightVertical", "lightDown", "lightUp", "lightGrid", "lightTrellis", "gray125", "gray0625"};

static void font_part(const In *in, const Xml *x, const char *n, Font *o)
{
	const char *a = xml_attr(x, "val");
	int yes = !a || (strcmp(a, "0") && strcmp(a, "false") && strcmp(a, "none"));
	if (!strcmp(n, "b")) o->flags |= yes ? S_BOLD : 0;
	else if (!strcmp(n, "i")) o->flags |= yes ? S_ITALIC : 0;
	else if (!strcmp(n, "u")) {
		o->flags |= yes ? S_UNDER : 0;
		for (int i = 1; a && i < 4; i++)
			o->under = !strcmp(a, unders[i]) ? i : o->under;
	} else if (!strcmp(n, "strike")) o->flags |= yes ? S_STRIKE : 0;
	else if (!strcmp(n, "sz")) o->size = (uint16_t)(fmin(fmax(attr_num(x, "val", 11), 1), 400) * 2 + 0.5);
	else if (!strcmp(n, "name") && a) snprintf(o->font, sizeof o->font, "%.47s", a);
	else if (!strcmp(n, "color") && color_from(in, x, &o->color, &o->from, 0) && o->color) o->flags |= S_COLOR;
	else if (!strcmp(n, "vertAlign") && a) o->raised = !strcmp(a, "superscript") ? 1 : !strcmp(a, "subscript") ? 2 : 0;
	else if (!strcmp(n, "family")) o->family = (int)between(attr_num(x, "val", 0), 0, 14);
	else if (!strcmp(n, "scheme") && a) o->scheme = !strcmp(a, "minor") ? 1 : !strcmp(a, "major") ? 2 : 0;
}

/* one that goes from one colour to another: its angle or its box, then where each of its colours is */
static void grad_part(const In *in, const Xml *x, const char *n, Grad *g, int *cap)
{
	static const char *const sides[4] = {[B_LEFT] = "left", [B_TOP] = "top", [B_RIGHT] = "right", [B_BOTTOM] = "bottom"};
	const char *a;
	if (!strcmp(n, "gradientFill")) {
		g->n = 0, g->path = (a = xml_attr(x, "type")) && !strcmp(a, "path");
		g->turn = attr_num(x, "degree", 0), g->turn = isfinite(g->turn) ? g->turn : 0;
		for (int i = 0; i < 4; i++)
			g->box[i] = between(attr_num(x, sides[i], 0), 0, 1);
	} else if (!strcmp(n, "stop")) {
		PUSH(g->stop, g->n, *cap);
		g->stop[g->n++] = (Stop){.at = between(attr_num(x, "position", 0), 0, 1), .rgb = 0xffffff};
	} else if (!strcmp(n, "color") && g->n)
		(void)color_from(in, x, &g->stop[g->n - 1].rgb, &g->stop[g->n - 1].from, 0), g->stop[g->n - 1].rgb &= 0xffffff;
}

static void grad_done(In *in, Grad *g, int *cap, Fill *o)
{
	if (g->n)
		o->from = book_grad(in->b, *g), o->color = o->from ? 0xff000000u | in->b->color[o->from - 1].rgb : 0, *g = (Grad){0}, *cap = 0;
	in->b->lost |= o->from ? 0 : LOSE_LOOK;   /* (it says no colour, or there are thousands) */
}

static void fill_part(const In *in, const Xml *x, const char *n, Fill *o)
{
	const char *a;
	uint32_t c = 0;
	if (!strcmp(n, "patternFill") && (a = xml_attr(x, "patternType")) && strcmp(a, "none")) {
		o->color = 0xffffffffu, o->from = book_color(in->b, (Color){.rgb = 0xffffff, .kind = AS_NOTHING});
		for (int i = 2; i < PATTERNS; i++)
			o->pattern = !strcmp(a, patterns[i]) ? i : o->pattern;
	} else if (!strcmp(n, "fgColor") && o->color) {
		o->color = color_from(in, x, &c, &o->from, 0) ? 0xff000000u | c : 0;
		o->pattern = o->color || o->pattern ? o->pattern : 1;   /* (a plain one of the system's own colour: there, though it isn't seen) */
	} else if (!strcmp(n, "bgColor") && o->pattern > 1)
		(void)color_from(in, x, &c, &o->back, 1);
}

/* a font, a fill and a border together (cell: a cell's look; else a named style's, which says its letters in full) */
static Style xf_style(In *in, const Xml *x, const Font *font, int nfont, const Fill *fill, int nfill, const Edges *edge, int nedge, int cell)
{
	int fo = (int)attr_num(x, "fontId", 0), fi = (int)attr_num(x, "fillId", 0), bo = (int)attr_num(x, "borderId", 0);
	Style s = {0};
	if (fo >= 0 && fo < nfont) {
		const Font *o = &font[fo];
		if (cell && !in->nxf) {   /* (the first is what the workbook's in) */
			snprintf(in->b->font, sizeof in->b->font, "%s", *o->font ? o->font : "Calibri");
			in->b->size = o->size;
		}
		if (!cell || strcmp(o->font, in->b->font))
			snprintf(s.font, sizeof s.font, "%s", o->font);
		s.size = cell && o->size == in->b->size ? 0 : o->size, s.flags = o->flags, s.color = o->color;
		s.kept.under = (uint8_t)o->under, s.kept.raised = (uint8_t)o->raised, s.from.color[C_INK] = o->from, s.from.scheme = (uint8_t)o->scheme, s.from.family = (uint8_t)o->family;
	}
	if (fi > 1 && fi < nfill) {
		const Fill *o = &fill[fi];
		if (o->color)
			s.flags |= S_FILL, s.fill = o->color & 0xffffff;
		s.kept.pattern = (uint8_t)o->pattern, s.from.color[C_FILL] = o->from, s.from.color[C_BACK] = o->back;
	}
	if (bo >= 0 && bo < nedge) {
		const Edges *o = &edge[bo];
		memcpy(s.border, o->line, 4), memcpy(s.bcolor, o->color, sizeof s.bcolor), memcpy(&s.from.color[C_EDGE], o->from, 4 * sizeof *o->from);
		s.kept.slant = o->line[4], s.kept.scolor = o->color[4], s.kept.ways = (uint8_t)o->ways, s.from.color[C_SLANT] = o->from[4];
	}
	return s;
}

/* which of its parts a named style leaves alone, and how a cell's look says those are its own */
static const char *const applies[] = {"applyNumberFormat", "applyFont", "applyFill", "applyBorder", "applyAlignment", "applyProtection"};

static void name_in(In *in, const Xml *x, Text *names)   /* (a cell style's: its element again, without what's only for whoever wrote it) */
{
	static const char *const says[] = {"name", "xfId", "builtinId", "iLevel", "hidden", "customBuiltin"};
	double id = attr_num(x, "xfId", -1);
	if (!(id >= 0 && id < in->b->nnamed) || !xml_attr(x, "name"))
		return;
	text_add(names, "<cellStyle", 10);
	for (int i = 0; i < LEN(says); i++) {
		const char *a = xml_attr(x, says[i]);
		if (a)
			text_printf(names, " %s=\"", says[i]), text_xml(names, a, strlen(a)), text_add(names, "\"", 1);
	}
	text_add(names, "/>", 2), in->b->nnames++;
}

static void styles(In *in)
{
	Font *font = NULL;
	Fill *fill = NULL;
	Edges *edge = NULL;
	Grad grad = {0};
	Text names = {0};
	struct { int id; uint16_t fmt; } *fmt = NULL;
	int nfont = 0, cfont = 0, nfill = 0, cfill = 0, nedge = 0, cedge = 0, nfmt = 0, cfmt = 0, cxf = 0, cdxf = 0, cnamed = 0, cstop = 0, k, side = -1, diff = 0, without = 0, other = 0;
	enum { NOT, FONTS, FILLS, BORDERS, NAMED, XFS } at = NOT;
	Style s = {0};
	ZipIn f;
	Xml x;
	palette_in(in);
	if (zip_entry(&in->z, "xl/styles.xml", &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT)
			continue;
		const char *n = xml_local(x.name), *a;
		int on = k == XML_START;
		if (!strcmp(n, "Choice"))   /* (for who knows more than the format has: what's for the others comes after it) */
			other = on;
		if (other)
			continue;
		if (!strcmp(n, "fonts")) at = on ? FONTS : NOT;
		else if (!strcmp(n, "fills")) at = on ? FILLS : NOT;
		else if (!strcmp(n, "borders")) at = on ? BORDERS : NOT;
		else if (!strcmp(n, "cellStyleXfs")) at = on ? NAMED : NOT;
		else if (!strcmp(n, "cellXfs")) at = on ? XFS : NOT;
		else if (!strcmp(n, "dxfs")) diff = on;
		else if (diff) {
			if (on && !strcmp(n, "dxf")) {
				PUSH(in->dxf, in->ndxf, cdxf);
				in->dxf[in->ndxf++] = (Dxf){0};
			} else if (on && in->ndxf)
				dxf_part(in->b, &x, n, &in->dxf[in->ndxf - 1]);
		}
		else if (on && !strcmp(n, "cellStyle"))
			name_in(in, &x, &names);
		else if (on && !strcmp(n, "numFmt") && (a = xml_attr(&x, "formatCode"))) {
			PUSH(fmt, nfmt, cfmt);
			fmt[nfmt].fmt = book_fmt(in->b, a), fmt[nfmt++].id = (int)attr_num(&x, "numFmtId", -1);
		} else if (at == FONTS && on) {
			if (!strcmp(n, "font")) {
				PUSH(font, nfont, cfont);
				font[nfont++] = (Font){.size = 22};
			} else if (nfont)
				font_part(in, &x, n, &font[nfont - 1]);
		} else if (at == FILLS && on) {
			if (!strcmp(n, "fill")) {
				PUSH(fill, nfill, cfill);
				fill[nfill++] = (Fill){0};
			} else if (nfill)
				grad_part(in, &x, n, &grad, &cstop), fill_part(in, &x, n, &fill[nfill - 1]);
		} else if (at == FILLS && nfill && !strcmp(n, "gradientFill")) {
			grad_done(in, &grad, &cstop, &fill[nfill - 1]);
		} else if (at == BORDERS && on) {
			if (!strcmp(n, "border")) {
				PUSH(edge, nedge, cedge);
				edge[nedge++] = (Edges){.ways = attr_on(&x, "diagonalUp", 0) | attr_on(&x, "diagonalDown", 0) << 1}, side = -1;
			} else if (!strcmp(n, "color") && side >= 0 && nedge)
				(void)color_from(in, &x, &edge[nedge - 1].color[side], &edge[nedge - 1].from[side], 0);
			else if (nedge) {
				side = !strcmp(n, "left") || !strcmp(n, "start") ? B_LEFT : !strcmp(n, "right") || !strcmp(n, "end") ? B_RIGHT : !strcmp(n, "top") ? B_TOP : !strcmp(n, "bottom") ? B_BOTTOM : !strcmp(n, "diagonal") ? 4 : -1;
				if (side >= 0)
					edge[nedge - 1].line[side] = (uint8_t)line_in(xml_attr(&x, "style")), edge[nedge - 1].from[side] = book_color(in->b, (Color){.kind = AS_NOTHING});
			}
		} else if ((at == XFS || at == NAMED) && !strcmp(n, "xf")) {
			if (on) {
				int nf = (int)attr_num(&x, "numFmtId", 0);
				double id = attr_num(&x, "xfId", 0);
				s = xf_style(in, &x, font, nfont, fill, nfill, edge, nedge, at == XFS), without = 0;
				if (at == XFS)
					s.from.named = id > 0 && id < in->b->nnamed ? (uint16_t)id : 0;
				for (int i = 0; i < LEN(applies); i++)
					without |= !attr_on(&x, applies[i], 1) << i;
				for (int i = 0; i < nfmt; i++)
					if (fmt[i].id == nf)
						s.fmt = fmt[i].fmt, nf = 0;
				char d[40];
				snprintf(d, sizeof d, "%s hh:mm", loc_date());
				if (nf == 14 || nf == 22)
					s.fmt = book_fmt(in->b, nf == 14 ? loc_date() : d);
				else if (nf > 0 && nf < 50 && builtin[nf])
					s.fmt = book_fmt(in->b, builtin[nf]);
			} else if (at == NAMED) {
				if (in->b->nnamed == 65535)
					continue;
				PUSH(in->b->named, in->b->nnamed, cnamed);
				style_tidy(in->b, &s), in->b->named[in->b->nnamed++] = (CellStyle){s, without};
			} else {
				Style plain = {.from = s.from};
				style_tidy(in->b, &s);
				if (!in->nxf && !memcmp(&s, &plain, offsetof(Style, from)))   /* (the usual look: whatever's typed where there's nothing yet has its colours too) */
					in->b->style[0] = in->b->style[1] = s;
				PUSH(in->xf, in->nxf, cxf);
				in->xf[in->nxf++] = book_style(in->b, &s);
			}
		} else if ((at == XFS || at == NAMED) && on && !strcmp(n, "alignment")) {
			if ((a = xml_attr(&x, "horizontal")))
				s.h = !strcmp(a, "left") ? H_LEFT : !strncmp(a, "center", 6) ? H_CENTER : !strcmp(a, "right") ? H_RIGHT : !strcmp(a, "justify") ? H_JUSTIFY : H_AUTO;
			if ((a = xml_attr(&x, "vertical")))
				s.v = !strcmp(a, "top") ? V_TOP : !strcmp(a, "center") ? V_MIDDLE : V_BOTTOM;
			if (attr_on(&x, "wrapText", 0))
				s.flags |= S_WRAP;
			s.kept.indent = (uint8_t)between(attr_num(&x, "indent", 0), 0, 250), s.kept.turn = (uint8_t)between(attr_num(&x, "textRotation", 0), 0, 255), s.kept.shrink = (uint8_t)attr_on(&x, "shrinkToFit", 0);
		}
	}
	xml_close(&x), zip_end(&f);
	in->b->names = names.p;
	free(font), free(fill), free(edge), free(fmt), free(grad.stop);
}

static void text_read(Text *t)   /* (what it stands for; and a line ends with one letter, not two) */
{
	size_t w = 0;
	t->n = xtext_in(t->p, t->n);
	for (size_t i = 0; i < t->n; i++)
		if (t->p[i] != '\r' || i + 1 == t->n || t->p[i + 1] != '\n')
			t->p[w++] = t->p[i];
	if (t->p)
		t->p[t->n = w] = 0;
}

static void shared_strings(In *in)
{
	ZipIn f;
	Xml x;
	Text t = {0};
	uint32_t cap = 0;
	int k, on = 0, skip = 0, runs = 0;
	if (zip_entry(&in->z, "xl/sharedStrings.xml", &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (on && !skip)
				text_add(&t, x.text, x.ntext);
			continue;
		}
		const char *n = xml_local(x.name);
		if (!strcmp(n, "t"))
			on = k == XML_START;
		else if (!strcmp(n, "rPh"))   /* (how it's read, in Japanese: not the text) */
			skip = k == XML_START;
		else if (!strcmp(n, "r"))   /* (a part of it with letters of its own) */
			runs += k == XML_START;
		else if (!strcmp(n, "si")) {
			if (k == XML_START)
				t.n = 0;
			else {
				in->b->lost |= runs > 1 ? LOST_LETTERS : 0, runs = 0;
				text_read(&t);
				PUSH(in->str, in->nstr, cap);
				in->str[in->nstr++] = book_intern(in->b, text_of(&t), t.n);
			}
		}
	}
	in->bad |= k < 0 || f.bad;
	xml_close(&x), zip_end(&f), free(t.p);
}

static int range_in(const char *a, Rect *q)
{
	int n = cell_parse(a, &q->r0, &q->c0);
	if (!n)
		return 0;
	q->r1 = q->r0, q->c1 = q->c0;
	return a[n] != ':' || cell_parse(a + n + 1, &q->r1, &q->c1);
}

/* the papers' numbers (millimetres) */
static const struct { int id; double w, h; } papers[] = {{1, 215.9, 279.4}, {3, 279.4, 431.8}, {5, 215.9, 355.6}, {7, 184.2, 266.7}, {8, 297, 420}, {9, 210, 297}, {11, 148, 210}, {12, 250, 353}, {13, 176, 250}, {70, 105, 148}};

/* a filter, a piece at a time (1: it was one): a sheet's own, or the one of a table that has the sheet's */
static int filter_part(Book *b, const Xml *x, const char *n, Tab *tab, FilterCol **at)
{
	const char *a;
	FilterCol *fc = *at;
	if (!strcmp(n, "autoFilter") && (a = xml_attr(x, "ref")))
		tab->filtered = range_in(a, &tab->filter) && tab->filter.r1 >= tab->filter.r0 && tab->filter.c1 >= tab->filter.c0;
	else if (!strcmp(n, "filterColumn") && tab->filtered) {
		int i = (int)attr_num(x, "colId", -1);
		*at = i >= 0 && i <= tab->filter.c1 - tab->filter.c0 ? filter_col(tab, i, 1) : NULL;
	} else if (!fc)
		return 0;
	else if (!strcmp(n, "filters"))
		fc->blanks = attr_on(x, "blank", 0);
	else if (!strcmp(n, "filter") && (a = xml_attr(x, "val"))) {
		char *v = xname_in(a);
		filter_col_value(fc, v, strlen(v)), free(v);
	}
	else if (!strcmp(n, "customFilters"))
		fc->either = !attr_on(x, "and", 0);
	else if (!strcmp(n, "customFilter") && (a = xml_attr(x, "val")) && !fc->want[1]) {
		static const struct { const char *n, *op; } ops[] = {{"notEqual", "<>"}, {"lessThan", "<"}, {"lessThanOrEqual", "<="}, {"greaterThan", ">"}, {"greaterThanOrEqual", ">="}};
		const char *o = xml_attr(x, "operator"), *op = "=";
		char w[600];
		for (size_t i = 0; o && i < sizeof ops / sizeof *ops; i++)
			op = !strcmp(o, ops[i].n) ? ops[i].op : op;
		file_want(b, w, sizeof w, op, !strcmp(a, " ") ? "" : a);
		fc->want[fc->want[0] != NULL] = strdup(w);
	} else if (!strcmp(n, "dateGroupItem") || !strcmp(n, "top10") || !strcmp(n, "dynamicFilter") || !strcmp(n, "colorFilter") || !strcmp(n, "iconFilter"))
		fc->odd = 1;
	else
		return 0;
	return 1;
}

/* a table, from its part. Its filter is the sheet's, when that has none (filters: only that's looked for) */
static void table_part(In *in, const char *path, int slot, int filters)
{
	Book *b = in->b;
	Tab *tab = b->tab[slot];
	Table *t = NULL;
	FilterCol *fc = NULL;
	ZipIn f;
	Xml x;
	int k, i = 0;
	if (zip_entry(&in->z, path, &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		const char *n = k == XML_START ? xml_local(x.name) : "", *a;
		if (filters) {
			(void)filter_part(b, &x, n, tab, &fc);
			continue;
		}
		if (!strcmp(n, "table") && !t) {
			Rect q;
			int at;
			if (!(a = xml_attr(&x, "ref")) || !range_in(a, &q) || q.r1 < q.r0 || q.c1 < q.c0 || q.c1 >= COLS || q.r1 >= ROWS)
				break;
			a = xml_attr(&x, "displayName");
			a = a ? a : xml_attr(&x, "name");
			if (!a || !*a || table_named(b, a, strlen(a), &at))
				break;
			t = table_add(b, slot, a, q);
			t->head = attr_num(&x, "headerRowCount", 1) != 0, t->total = attr_num(&x, "totalsRowCount", 0) != 0, t->rows = 0;
			if (t->head + t->total > q.r1 - q.r0) {   /* (nothing in it) */
				table_free(t), tab->ntable--, t = NULL;
				break;
			}
		} else if (!t)
			;
		else if (!strcmp(n, "autoFilter"))
			t->filter = 1;
		else if (!strcmp(n, "tableColumn") && (a = xml_attr(&x, "name")) && i <= t->q.c1 - t->q.c0)
			t->col[i++].name = xname_in(a);
		else if (!strcmp(n, "calculatedColumnFormula") && i)
			t->col[i - 1].calc = 1;
		else if (!strcmp(n, "tableStyleInfo")) {
			if ((a = xml_attr(&x, "name")))
				snprintf(t->style, sizeof t->style, "%s", a);
			t->first = attr_on(&x, "showFirstColumn", 0), t->last = attr_on(&x, "showLastColumn", 0), t->rows = attr_on(&x, "showRowStripes", 0), t->cols = attr_on(&x, "showColumnStripes", 0);
		}
	}
	xml_close(&x), zip_end(&f);
}

static void tables_of(In *in, const char *sheet_path, int slot, int filters)
{
	Tab *t = in->b->tab[slot];
	Rel *rel;
	int n = rels_of(&in->z, sheet_path, &rel);
	for (int i = 0; i < n; i++) {
		if (rel[i].kind != REL_TABLE)
			continue;
		if (!filters)
			table_part(in, rel[i].to, slot, 0);
		else if (!t->filtered || !t->nfc) {   /* (one that leaves something out, else the first) */
			Rect was = t->filter;
			int had = t->filtered;
			table_part(in, rel[i].to, slot, 1);
			if (had && !t->nfc)
				t->filter = was, t->filtered = 1;
		} else
			break;
	}
	free(rel);
}

/* a sheet as it's read: where we are in it, what the cell there has said so far, and its formulas that others share (by their numbers) */
typedef struct {
	In *in;
	Book *b;
	Tab *tab;
	int slot;
	int r, c, in_f, in_v, rich, has_f, array, odd, off, si;   /* (in_f, in_v: its formula's text is coming, its value's; rich: how a text is read aloud; odd: a kind only its file knows; off: its value's out of date; si: which shared one) */
	char type;
	uint16_t st;
	Text f, v;
	int64_t *sh; int nsh;
	double wide;               /* (the usual width, in letters) */
	int fit;                   /* (printed on so many pages) */
	FilterCol *fc;
	char drawing[64];
} SheetIn;

static void cell_begun(SheetIn *s, const Xml *x)
{
	const char *a;
	s->f.n = s->v.n = 0, s->has_f = s->array = s->odd = s->off = 0, s->si = -1, s->type = 'n';
	if (!(a = xml_attr(x, "r")) || !cell_parse(a, &s->r, &s->c))
		s->c++;
	if ((a = xml_attr(x, "t")))
		s->type = !strcmp(a, "s") ? 's' : !strcmp(a, "b") ? 'b' : !strcmp(a, "e") ? 'e' : !strcmp(a, "n") ? 'n' : !strcmp(a, "d") ? 'd' : 't';
	int look = (int)attr_num(x, "s", 0);
	s->st = look >= 0 && look < s->in->nxf ? s->in->xf[look] : 0;
}

static void row_begun(SheetIn *s, const Xml *x)
{
	const char *a;
	s->r = (a = xml_attr(x, "r")) ? (int)between(attr_num(x, "r", 0), 0, ROWS + 1) - 1 : s->r + 1, s->c = -1;
	double h = attr_num(x, "ht", 0);
	s->b->lost |= attr_num(x, "outlineLevel", 0) > 0 ? LOST_GROUP : 0;
	if (attr_on(x, "hidden", 0) && s->r >= 0 && s->r < ROWS)
		hide_row(s->tab, s->r, HID_HAND, 1);
	if (h > 0 && h < 500 && s->r >= 0 && s->r < ROWS && attr_on(x, "customHeight", 0)) {
		if (s->r >= s->tab->nrh) {
			int to = s->r * 2 + 64 > ROWS ? ROWS : s->r * 2 + 64;
			s->tab->rh = realloc(s->tab->rh, (size_t)to * 2);
			memset(s->tab->rh + s->tab->nrh, 0, (size_t)(to - s->tab->nrh) * 2), s->tab->nrh = to;
		}
		s->tab->rh[s->r] = (uint16_t)(h * 4 / 3 + 0.5);
	}
}

static void formula_begun(SheetIn *s, const Xml *x)
{
	const char *a;
	s->in_f = s->has_f = 1, s->off = s->in->again && attr_on(x, "ca", 0);
	if ((a = xml_attr(x, "t"))) {
		if (!strcmp(a, "shared"))
			s->si = (int)attr_num(x, "si", -1);
		else if (!strcmp(a, "array")) {
			Rect q;
			s->array = 1;
			if ((a = xml_attr(x, "ref")) && range_in(a, &q) && (q.r1 != q.r0 || q.c1 != q.c0))
				s->odd = 1;   /* (over several cells: only what it came to is kept) */
		} else if (!strcmp(a, "dataTable"))
			s->odd = 1;
	}
}

/* some columns' width, their look, and whether they're shown */
static void columns_in(SheetIn *s, const Xml *x)
{
	int c0 = (int)between(attr_num(x, "min", 1), 1, COLS) - 1, c1 = (int)between(attr_num(x, "max", 1), 1, COLS) - 1, look = (int)attr_num(x, "style", 0);
	double w = attr_num(x, "width", 0);
	int px = (int)((256 * w + 18) / 256 * 7);
	int hid = attr_on(x, "hidden", 0) ? COL_HID : 0;
	s->b->lost |= attr_num(x, "outlineLevel", 0) > 0 ? LOST_GROUP : 0;
	uint16_t cs = look > 0 && look < s->in->nxf ? s->in->xf[look] : 0;
	if (c1 >= COLS - 1 && c0 < COLS && !cs && !hid && c1 - c0 > 200) {   /* (all the rest alike: what's usual, then) */
		s->wide = w;
		return;
	}
	c1 = c1 >= COLS ? COLS - 1 : c1;
	if (c0 < 0 || c0 > c1)
		return;
	if (c1 >= s->tab->ncw) {
		s->tab->cw = realloc(s->tab->cw, (size_t)(c1 + 1) * 2);
		memset(s->tab->cw + s->tab->ncw, 0, (size_t)(c1 + 1 - s->tab->ncw) * 2), s->tab->ncw = c1 + 1;
	}
	if (cs && c1 >= s->tab->ncst) {
		s->tab->cst = realloc(s->tab->cst, (size_t)(c1 + 1) * 2);
		memset(s->tab->cst + s->tab->ncst, 0, (size_t)(c1 + 1 - s->tab->ncst) * 2), s->tab->ncst = c1 + 1;
	}
	for (int i = c0; i <= c1; i++) {
		s->tab->cw[i] = (uint16_t)((px > 2000 ? 2000 : px < 0 ? 0 : px) | hid);
		if (cs)
			s->tab->cst[i] = cs;
	}
}

static void pane_in(Tab *tab, const Xml *x)
{
	const char *a;
	if ((a = xml_attr(x, "state")) && !strncmp(a, "frozen", 6))
		tab->fcol = (int)attr_num(x, "xSplit", 0), tab->frow = (int)attr_num(x, "ySplit", 0);
	tab->fcol = tab->fcol < 0 || tab->fcol > 200 ? 0 : tab->fcol, tab->frow = tab->frow < 0 || tab->frow > 1000 ? 0 : tab->frow;
}

static void merged(Tab *tab, const char *a)
{
	Rect q;
	if (range_in(a, &q) && q.r1 >= q.r0 && q.c1 >= q.c0 && (q.r1 > q.r0 || q.c1 > q.c0)) {
		if (!(tab->nmerge & (tab->nmerge - 1)))
			tab->merge = realloc(tab->merge, (size_t)(tab->nmerge ? tab->nmerge * 2 : 1) * sizeof q);
		tab->merge[tab->nmerge++] = q;
	}
}

static void paper_in(Page *p, const Xml *x, int fit)
{
	const char *a;
	int id = (int)attr_num(x, "paperSize", 0);
	for (size_t i = 0; i < sizeof papers / sizeof *papers; i++)
		if (papers[i].id == id)
			p->w = papers[i].w * 72 / 25.4, p->h = papers[i].h * 72 / 25.4;
	p->across = (a = xml_attr(x, "orientation")) && !strcmp(a, "landscape");
	p->scale = (int)fmin(fmax(attr_num(x, "scale", 100), 10), 400);
	if (fit)
		p->wide = (int)attr_num(x, "fitToWidth", 1), p->tall = (int)attr_num(x, "fitToHeight", 1);
	p->over = (a = xml_attr(x, "pageOrder")) && !strcmp(a, "overThenDown");
}

/* an element of a sheet's begins */
static void sheet_part(SheetIn *s, const Xml *x, const char *n)
{
	const char *a;
	Tab *tab = s->tab;
	if (!strcmp(n, "c"))
		cell_begun(s, x);
	else if (!strcmp(n, "row"))
		row_begun(s, x);
	else if (!strcmp(n, "f"))
		formula_begun(s, x);
	else if (!strcmp(n, "v") || !strcmp(n, "t"))
		s->in_v = 1;
	else if (!strcmp(n, "rPh"))
		s->rich = 1;
	else if (!strcmp(n, "col"))
		columns_in(s, x);
	else if (!strcmp(n, "sheetFormatPr")) {
		double w = attr_num(x, "defaultColWidth", 0), h = attr_num(x, "defaultRowHeight", 0);
		s->wide = w;
		if (h > 0 && h < 500)
			tab->defh = (int)(h * 4 / 3 + 0.5);
	} else if (!strcmp(n, "pane"))
		pane_in(tab, x);
	else if (!strcmp(n, "sheetView"))
		tab->nogrid = (a = xml_attr(x, "showGridLines")) && (*a == '0' || *a == 'f');
	else if (!strcmp(n, "selection")) {
		if ((a = xml_attr(x, "activeCell")) && cell_parse(a, &tab->r, &tab->c))
			tab->ar = tab->r, tab->ac = tab->c;
	} else if (!strcmp(n, "tabColor")) {
		uint32_t co;
		if (color_in(s->in->b, x, &co))
			tab->color = 0xff000000u | co;
	} else if (!strcmp(n, "mergeCell") && (a = xml_attr(x, "ref")))
		merged(tab, a);
	else if (!strcmp(n, "pageMargins"))
		tab->page.left = attr_num(x, "left", 0.7) * 72, tab->page.right = attr_num(x, "right", 0.7) * 72, tab->page.top = attr_num(x, "top", 0.75) * 72,
		tab->page.bottom = attr_num(x, "bottom", 0.75) * 72, tab->page.head = attr_num(x, "header", 0.3) * 72, tab->page.foot = attr_num(x, "footer", 0.3) * 72;
	else if (!strcmp(n, "pageSetup"))
		paper_in(&tab->page, x, s->fit);
	else if (!strcmp(n, "pageSetUpPr"))
		s->fit = attr_on(x, "fitToPage", 0);
	else if (!strcmp(n, "printOptions")) {
		tab->page.grid = attr_on(x, "gridLines", 0), tab->page.heads = attr_on(x, "headings", 0);
		tab->page.midh = attr_on(x, "horizontalCentered", 0), tab->page.midv = attr_on(x, "verticalCentered", 0);
	} else if (!strcmp(n, "oddHeader") || !strcmp(n, "oddFooter"))
		s->in_v = 1, s->v.n = 0;
	else if (filter_part(s->b, x, n, tab, &s->fc))
		;
	else if (!strcmp(n, "dataValidation"))
		s->b->lost |= LOST_VALID;
	else if (!strcmp(n, "legacyDrawing"))
		s->b->lost |= LOST_NOTE;
	else if (!strcmp(n, "picture") || !strcmp(n, "legacyDrawingHF"))   /* (behind the cells; in the head or foot of its pages) */
		s->b->lost |= LOST_PICTURE;
	else if (!strcmp(n, "hyperlink"))
		s->b->lost |= LOST_LINK;
	else if (!strcmp(n, "sheetProtection"))
		s->b->lost |= attr_on(x, "sheet", 0) ? LOST_PROTECT : 0;
	else if (!strcmp(n, "drawing"))
		for (int i = 0; i < x->nat; i++)
			if (!strcmp(xml_local(x->at[i].k), "id"))
				snprintf(s->drawing, sizeof s->drawing, "%s", x->at[i].v);
}

/* what it's said to have in it */
static void cell_value(SheetIn *s, int gc)
{
	if (s->v.n) {
		if (s->type == 's') {
			unsigned long i = strtoul(s->v.p, NULL, 10);
			if (i < s->in->nstr)
				book_put_val(s->b, gc, s->r, (Val){T_STR, s->in->str[i], 0});
		} else if (s->type == 't')
			text_read(&s->v), book_put_val(s->b, gc, s->r, val_str(s->b, s->v.p, s->v.n));
		else if (s->type == 'b')
			book_put_val(s->b, gc, s->r, val_bool(*s->v.p == '1'));
		else if (s->type == 'e')
			book_put_val(s->b, gc, s->r, val_err(error_in(s->v.p)));
		else if (s->type == 'd')   /* (2026-12-22T10:00:00) */
			book_put_val(s->b, gc, s->r, val_num(date_of(s->v.p) - s->b->date1904));
		else
			book_put_val(s->b, gc, s->r, val_num(strtod(s->v.p, NULL)));
	} else if (s->type == 't' && !s->has_f)
		book_put_val(s->b, gc, s->r, val_str(s->b, "", 0));
}

/* its formula: its own, or the one it shares */
static void cell_formula(SheetIn *s, int gc)
{
	if (s->off && !s->odd)
		book_put_off(s->b, gc, s->r);
	if (s->odd)
		s->b->lost |= LOST_FORMULA;
	else if (s->f.n) {
		formula_in(s->b, &s->in->later, s->f.p, gc, s->r, D_XLSX, s->array);
		if (s->si >= 0 && s->si < 1 << 20) {
			if (s->si >= s->nsh) {
				int to = s->si * 2 + 16;
				if (!(s->sh = realloc(s->sh, (size_t)to * sizeof *s->sh)))
					abort();
				for (; s->nsh < to; s->nsh++)
					s->sh[s->nsh] = -1;
			}
			s->sh[s->si] = formula_compile(s->b, s->f.p, s->r, gc, D_XLSX);   /* (as compiled it's how far each is: the same for all of them) */
		}
	} else if (s->si >= 0 && s->si < s->nsh && s->sh[s->si] >= 0)
		book_put_formula(s->b, gc, s->r, (uint32_t)s->sh[s->si]);
	else   /* (the first of them isn't one we know: how it'd go here can't be told) */
		s->b->lost |= LOST_FORMULA;
}

/* one ends */
static void sheet_part_end(SheetIn *s, const char *n)
{
	if (!strcmp(n, "f"))
		s->in_f = 0;
	else if (!strcmp(n, "v") || !strcmp(n, "t"))
		s->in_v = 0;
	else if (!strcmp(n, "oddHeader") || !strcmp(n, "oddFooter"))
		page_head(&s->tab->page, n[3] == 'F', text_of(&s->v)), s->in_v = 0, s->v.n = 0;
	else if (!strcmp(n, "rPh"))
		s->rich = 0;
	else if (!strcmp(n, "c") && s->r >= 0 && s->r < ROWS && s->c >= 0 && s->c < COLS) {
		int gc = GC(s->slot, s->c);
		cell_value(s, gc);
		book_put_style(s->b, gc, s->r, s->st);
		if (s->has_f)
			cell_formula(s, gc);
	}
}

static void sheet(In *in, const char *path, int slot)
{
	SheetIn s = {.in = in, .b = in->b, .tab = in->b->tab[slot], .slot = slot, .r = -1, .c = -1, .si = -1, .type = 'n'};
	Tab *tab = s.tab;
	ZipIn f;
	Xml x;
	int k;
	if (zip_entry(&in->z, path, &f) != 0) {   /* (one that's missing isn't an empty one) */
		in->bad = 1;
		return;
	}
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (cond_part(&in->cond, s.b, slot, &x, k))
			continue;
		if (k == XML_START)
			sheet_part(&s, &x, xml_local(x.name));
		else if (k == XML_END)
			sheet_part_end(&s, xml_local(x.name));
		else if (s.in_f)
			text_add(&s.f, x.text, x.ntext);
		else if (s.in_v && !s.rich)
			text_add(&s.v, x.text, x.ntext);
	}
	if (k < 0 || f.bad)
		in->bad = 1;
	if (s.wide > 0)
		tab->defw = (int)((256 * s.wide + 18) / 256 * 7);
	if (!tab->filtered && tab->ntable) {
		tables_of(in, path, slot, 1);
		Table *t = table_filtered(tab);
		if (t)
			t->filter = 0;
	}
	filter_loaded(s.b, slot);
	xml_close(&x), zip_end(&f), free(s.f.p), free(s.v.p), free(s.sh);
	if (*s.drawing)
		snprintf(in->drawing[slot], sizeof *in->drawing, "%s", s.drawing);
}

/* a sheet's drawing, by the name it has there */
static void drawing_of(In *in, const char *sheet_path, int slot)
{
	Rel *rel;
	const char *to = NULL;
	for (int n = rels_of(&in->z, sheet_path, &rel), i = 0; i < n; i++)
		to = !strcmp(rel[i].id, in->drawing[slot]) ? rel[i].to : to;
	if (to)
		drawing_in_xlsx(in->b, &in->z, to, slot, in->b->theme);
	free(rel);
}

static char *next_place(char **at)   /* (of several, a comma between them: a sheet's name can have one too, in quotes) */
{
	char *is = *at, *p = is;
	for (int quoted = 0; *p && (quoted || *p != ','); p++)
		quoted ^= *p == '\'';
	*at = *p ? p + 1 : p, *p = 0;
	return is;
}

int xlsx_load(Book *b, const char *path)
{
	In in = {.b = b};
	Rel *rel;
	int k, active = 0, name = -1;
	ZipIn f;
	Xml x;
	Text def = {0};
	if (zip_open(&in.z, path) != 0)
		return -1;
	int nrel = rels_of(&in.z, "xl/workbook.xml", &rel);
	if (zip_entry(&in.z, "xl/workbook.xml", &f) != 0) {
		free(rel), zip_close(&in.z);
		return -1;
	}
	char (*file)[256] = calloc(TABS_MAX, sizeof *file);
	in.drawing = calloc(TABS_MAX, sizeof *in.drawing);
	if (!file || !in.drawing)
		abort();
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (name >= 0)
				text_add(&def, x.text, x.ntext);
			continue;
		}
		const char *n = xml_local(x.name), *a;
		if (k == XML_END) {
			if (!strcmp(n, "definedName") && name >= 0) {
				b->name[name].def = strdup(text_of(&def)), b->nname++;
				name = -1;
			}
			continue;
		}
		if (!strcmp(n, "sheet") && (a = xml_attr(&x, "name"))) {
			int s = book_add_tab(b, a, -1);
			if (s < 0)
				break;
			if ((a = xml_attr(&x, "state")) && strcmp(a, "visible"))
				b->tab[s]->hidden = 1;
			for (int i = 0; i < x.nat; i++)
				if (!strcmp(xml_local(x.at[i].k), "id") && strchr(x.at[i].k, ':'))
					for (int j = 0; j < nrel; j++)
						if (!strcmp(rel[j].id, x.at[i].v))
							memcpy(file[s], rel[j].to, sizeof rel->to);
		} else if (!strcmp(n, "calcPr"))
			in.again = attr_on(&x, "fullCalcOnLoad", 0);
		else if (!strcmp(n, "workbookPr")) {
			if (attr_on(&x, "date1904", 0))
				b->date1904 = 1462;
		} else if (!strcmp(n, "workbookProtection"))   /* (some write one that protects nothing) */
			b->lost |= attr_on(&x, "lockStructure", 0) || attr_on(&x, "lockWindows", 0) || attr_on(&x, "lockRevision", 0) ? LOST_PROTECT : 0;
		else if (!strcmp(n, "workbookView"))
			active = (int)attr_num(&x, "activeTab", 0);
		else if (!strcmp(n, "definedName") && (a = xml_attr(&x, "name"))) {
			b->name = realloc(b->name, (size_t)(b->nname + 1) * sizeof *b->name);
			name = b->nname, b->name[name].name = strdup(a), b->name[name].tab = (int)attr_num(&x, "localSheetId", -1), def.n = 0;
		}
	}
	int bad = k < 0 || f.bad;
	if (name >= 0)
		free(b->name[name].name);
	xml_close(&x), zip_end(&f), free(def.p);
	b->loading++;
	const char *its = NULL;
	for (int i = 0; i < nrel; i++)
		its = rel[i].kind == REL_THEME ? rel[i].to : its;
	if (its)
		theme(&in, its);
	free(rel), styles(&in), shared_strings(&in);
	for (int i = 0; i < b->nslot; i++)   /* (before the formulas that read them) */
		if (*file[i])
			tables_of(&in, file[i], i, 0);
	for (int i = 0; i < b->nslot; i++)
		if (*file[i])
			sheet(&in, file[i], i);
	formula_later(b, &in.later, D_XLSX);
	cond_finish(&in.cond, b, in.dxf, in.ndxf, D_XLSX);
	for (int i = 0; i < b->nslot; i++)   /* (their charts and pictures: when every sheet they read is there) */
		if (*in.drawing[i] && *file[i])
			drawing_of(&in, file[i], i);
	for (int i = 0; i < b->nname; i++) {   /* (what's printed, and what's on every page) */
		int area = !strcmp(b->name[i].name, "_xlnm.Print_Area"), at = b->name[i].tab;
		if ((!area && strcmp(b->name[i].name, "_xlnm.Print_Titles")) || at < 0 || at >= b->ntab || !b->name[i].def)
			continue;
		Page *p = &b->tab[b->order[at]]->page;
		char *d = strdup(b->name[i].def);
		for (char *left = d; *left;) {
			int64_t f = formula_compile(b, next_place(&left), 0, GC(b->order[at], 0), D_XLSX);
			const Formula *g = f < 0 ? NULL : &b->f[f];
			if (!g || g->n < 1 || g->n > 2 || (g->code[0].op != O_REF && g->code[0].op != O_RANGE) || g->code[0].fl & DEAD)
				continue;
			const Op *o = &g->code[0], *e = &g->code[g->n - 1];
			if (area && p->area.r1 < p->area.r0)
				p->area = (Rect){o->a, o->b, e->a, e->b};
			else if (!area && o->fl & ALL_C)
				p->r0 = o->a, p->r1 = e->a;
			else if (!area && o->fl & ALL_R)
				p->c0 = o->b, p->c1 = e->b;
		}
		free(d);
	}
	b->loading--;
	b->active = active >= 0 && active < b->ntab ? active : 0;
	pivots_in(b, &in.z, file);
	if (there(&in.z, "xl/vbaProject.bin"))
		b->lost |= LOST_MACRO;
	zip_close(&in.z), free(file), free(in.str), free(in.xf), free(in.drawing), free(in.dxf);
	return bad || in.bad ? -1 : 0;
}

/* ---------- writing ---------- */

/* a colour, said as it was; on: there's one, though nothing else says so */
static void color_out(const Book *b, ZipOut *z, const char *tag, unsigned from, uint32_t c, int on)
{
	const Color *k = from ? &b->color[from - 1] : NULL;
	if (k && k->kind == AS_AUTO)
		zip_printf(z, "<%s auto=\"1\"/>", tag);
	else if (k && (k->kind == AS_THEME || k->kind == AS_INDEXED)) {
		char t[40];
		zip_printf(z, "<%s %s=\"%d\"", tag, k->kind == AS_THEME ? "theme" : "indexed", k->n);
		if (k->tint != 0)
			zip_printf(z, " tint=\"%s\"", num_text(k->tint, t, sizeof t));
		zip_put(z, "/>");
	} else if (k ? k->kind == AS_RGB : on)
		zip_printf(z, "<%s rgb=\"FF%06X\"/>", tag, k ? k->rgb : c);
}

static void font_out(const Book *b, ZipOut *z, const Style *s)
{
	const char *f = *s->font ? s->font : b->font;
	zip_printf(z, "<font>%s%s%s", s->flags & S_BOLD ? "<b/>" : "", s->flags & S_ITALIC ? "<i/>" : "", s->flags & S_STRIKE ? "<strike/>" : "");
	if (s->kept.under)
		zip_printf(z, "<u val=\"%s\"/>", unders[s->kept.under]);
	else if (s->flags & S_UNDER)
		zip_put(z, "<u/>");
	if (s->kept.raised)
		zip_put(z, s->kept.raised == 1 ? "<vertAlign val=\"superscript\"/>" : "<vertAlign val=\"subscript\"/>");
	zip_printf(z, "<sz val=\"%g\"/>", (s->size ? s->size : b->size) / 2.0);
	color_out(b, z, "color", s->from.color[C_INK], s->color, s->flags & S_COLOR);
	zip_put(z, "<name val=\""), zip_text(z, f, strlen(f)), zip_put(z, "\"/>");
	if (s->from.family)
		zip_printf(z, "<family val=\"%d\"/>", s->from.family);
	zip_put(z, s->from.scheme == 1 ? "<scheme val=\"minor\"/></font>" : s->from.scheme ? "<scheme val=\"major\"/></font>" : "</font>");
}

static int filled(const Style *s) { return s->flags & S_FILL || s->kept.pattern; }

static void fill_out(const Book *b, ZipOut *z, const Style *s)
{
	static const char *const sides[4] = {[B_LEFT] = "left", [B_TOP] = "top", [B_RIGHT] = "right", [B_BOTTOM] = "bottom"};
	const Grad *g = style_grad(b, s);
	int p = s->kept.pattern;
	char t[40];
	if (g) {
		zip_put(z, g->path ? "<fill><gradientFill type=\"path\"" : "<fill><gradientFill");
		if (g->turn != 0)
			zip_printf(z, " degree=\"%s\"", num_text(g->turn, t, sizeof t));
		for (int i = 0; i < 4; i++)
			if (g->box[i] != 0)
				zip_printf(z, " %s=\"%s\"", sides[i], num_text(g->box[i], t, sizeof t));
		zip_put(z, ">");
		for (int i = 0; i < g->n; i++) {
			zip_printf(z, "<stop position=\"%s\">", num_text(g->stop[i].at, t, sizeof t));
			color_out(b, z, "color", g->stop[i].from, g->stop[i].rgb, 1), zip_put(z, "</stop>");
		}
		zip_put(z, "</gradientFill></fill>");
		return;
	}
	if (!filled(s)) {
		zip_put(z, "<fill><patternFill patternType=\"none\"/></fill>");
		return;
	}
	zip_printf(z, "<fill><patternFill patternType=\"%s\">", p ? patterns[p] : "solid");
	color_out(b, z, "fgColor", s->from.color[C_FILL], s->fill, s->flags & S_FILL);
	if (p < 2)
		zip_put(z, "<bgColor indexed=\"64\"/>");
	else
		color_out(b, z, "bgColor", s->from.color[C_BACK], 0, 0);
	zip_put(z, "</patternFill></fill>");
}

static void edges_out(const Book *b, ZipOut *z, const Style *s)
{
	static const char *const line[] = {"", "thin", "medium", "thick", "dashed", "dotted", "double"}, *const side[] = {"left", "right", "top", "bottom", "diagonal"};
	static const int as[4] = {B_LEFT, B_RIGHT, B_TOP, B_BOTTOM};
	zip_printf(z, "<border%s%s>", s->kept.ways & 1 ? " diagonalUp=\"1\"" : "", s->kept.ways & 2 ? " diagonalDown=\"1\"" : "");
	for (int k = 0; k < 5; k++) {
		int l = k < 4 ? s->border[as[k]] : s->kept.slant;
		if (!l) {
			zip_printf(z, "<%s/>", side[k]);
			continue;
		}
		zip_printf(z, "<%s style=\"%s\">", side[k], line[l]);
		color_out(b, z, "color", s->from.color[k < 4 ? C_EDGE + as[k] : C_SLANT], k < 4 ? s->bcolor[as[k]] : s->kept.scolor, 1);
		zip_printf(z, "</%s>", side[k]);
	}
	zip_put(z, "</border>");
}

static int edged(const Style *s) { return s->border[0] | s->border[1] | s->border[2] | s->border[3] | s->kept.slant; }

/* which parts of a cell's look aren't its named style's: what it says of those is its own, though the style changes */
static int its_own(const Book *b, const Style *s, const Style *of)
{
	enum { LETTERS = S_BOLD | S_ITALIC | S_UNDER | S_STRIKE | S_COLOR };
	int font = strcmp(*s->font ? s->font : b->font, of->font) || (s->size ? s->size : b->size) != of->size || (s->flags ^ of->flags) & LETTERS || s->color != of->color ||
	           s->kept.under != of->kept.under || s->kept.raised != of->kept.raised || s->from.scheme != of->from.scheme || s->from.color[C_INK] != of->from.color[C_INK];
	int fill = filled(s) != filled(of) || s->fill != of->fill || s->kept.pattern != of->kept.pattern || s->from.color[C_FILL] != of->from.color[C_FILL] || s->from.color[C_BACK] != of->from.color[C_BACK];
	int edges = memcmp(s->border, of->border, sizeof s->border) || memcmp(s->bcolor, of->bcolor, sizeof s->bcolor) || memcmp(&s->from.color[C_SLANT], &of->from.color[C_SLANT], 5 * sizeof *s->from.color) ||
	            s->kept.slant != of->kept.slant || s->kept.ways != of->kept.ways || s->kept.scolor != of->kept.scolor;
	int place = s->h != of->h || s->v != of->v || (s->flags ^ of->flags) & S_WRAP || s->kept.indent != of->kept.indent || s->kept.turn != of->kept.turn || s->kept.shrink != of->kept.shrink;
	return (s->fmt != of->fmt) | font << 1 | fill << 2 | edges << 3 | place << 4;
}

/* what goes with a font, a fill and a border by their number, i, in the file (cell: a cell's look, the styles with a name come after
 * those) */
static void xf_out(const Book *b, ZipOut *z, const Style *s, int i, int cell, int without)
{
	static const char *const h[] = {"", "left", "center", "right", "justify"}, *const v[] = {"bottom", "center", "top"};
	const char *f = b->fmt[s->fmt];
	int id = !*f ? 0 : !strcmp(f, loc_date()) ? 14 : b->fmt0 + s->fmt, place = s->h || s->v || s->flags & S_WRAP || s->kept.indent || s->kept.turn || s->kept.shrink;
	for (int k = 1; k < 50 && id > 163; k++)
		if (builtin[k] && k != 5 && k != 6 && k != 7 && k != 8 && !strcmp(builtin[k], f))
			id = k;
	zip_printf(z, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"%d\"", id, i, filled(s) ? i + 2 : 0, i);
	if (cell)
		zip_printf(z, " xfId=\"%d\"", s->from.named);
	int own = !cell ? without : b->nnamed ? its_own(b, s, &b->named[s->from.named].s) : (id != 0) | (i != 0) << 1 | (filled(s) != 0) << 2 | (edged(s) != 0) << 3 | place << 4;
	for (int k = 0; k < LEN(applies); k++)
		if (own >> k & 1)
			zip_printf(z, " %s=\"%d\"", applies[k], cell);
	if (!place) {
		zip_put(z, "/>");
		return;
	}
	zip_put(z, "><alignment");
	if (s->h)
		zip_printf(z, " horizontal=\"%s\"", h[s->h]);
	if (s->v)
		zip_printf(z, " vertical=\"%s\"", v[s->v]);
	if (s->kept.turn)
		zip_printf(z, " textRotation=\"%d\"", s->kept.turn);
	if (s->kept.indent)
		zip_printf(z, " indent=\"%d\"", s->kept.indent);
	if (s->kept.shrink)
		zip_put(z, " shrinkToFit=\"1\"");
	zip_put(z, s->flags & S_WRAP ? " wrapText=\"1\"/></xf>" : "/></xf>");
}

static void write_styles(const Book *b, ZipOut *z, int old)   /* (old: its file's own, that its pivot tables go by, beside ours) */
{
	int n = b->nstyle + b->nnamed;
	zip_begin(z, "xl/styles.xml", 1);
	zip_printf(z, "%s<styleSheet " NS "><numFmts count=\"%d\">", decl, b->nfmt + (old ? b->nold_fmt : 0));
	zip_put(z, old && b->old_fmt ? b->old_fmt : "");   /* (however long they are) */
	for (int i = 0; i < b->nfmt; i++) {
		zip_printf(z, "<numFmt numFmtId=\"%d\" formatCode=\"", b->fmt0 + i);
		zip_text(z, *b->fmt[i] ? b->fmt[i] : "General", strlen(*b->fmt[i] ? b->fmt[i] : "General"));
		zip_put(z, "\"/>");
	}
	zip_printf(z, "</numFmts><fonts count=\"%d\">", n);
	for (int i = 0; i < n; i++)
		font_out(b, z, i < b->nstyle ? &b->style[i] : &b->named[i - b->nstyle].s);
	zip_printf(z, "</fonts><fills count=\"%d\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>", n + 2);
	for (int i = 0; i < n; i++)
		fill_out(b, z, i < b->nstyle ? &b->style[i] : &b->named[i - b->nstyle].s);
	zip_printf(z, "</fills><borders count=\"%d\">", n);
	for (int i = 0; i < n; i++)
		edges_out(b, z, i < b->nstyle ? &b->style[i] : &b->named[i - b->nstyle].s);
	zip_printf(z, "</borders><cellStyleXfs count=\"%d\">", b->nnamed ? b->nnamed : 1);
	for (int i = 0; i < b->nnamed; i++)
		xf_out(b, z, &b->named[i].s, b->nstyle + i, 0, b->named[i].without);
	zip_printf(z, "%s</cellStyleXfs><cellXfs count=\"%d\">", b->nnamed ? "" : "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/>", b->nstyle);
	for (int i = 0; i < b->nstyle; i++)
		xf_out(b, z, &b->style[i], i, 1, 0);
	zip_printf(z, "</cellXfs><cellStyles count=\"%d\">", b->nnames ? b->nnames : 1);
	zip_put(z, b->nnames ? b->names : "<cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/>");
	zip_put(z, "</cellStyles>"), dxfs_out(b, z, old);
	if (b->palette) {
		zip_put(z, "<colors><indexedColors>");
		for (int i = 0; i < 64; i++)
			zip_printf(z, "<rgbColor rgb=\"FF%06X\"/>", b->palette[i]);
		zip_put(z, "</indexedColors></colors>");
	}
	zip_put(z, "</styleSheet>");
}

static void write_filter(const Book *b, ZipOut *z, const Tab *t)
{
	char n[40], m[40];
	cell_name(n, sizeof n, t->filter.r0, t->filter.c0), cell_name(m, sizeof m, t->filter.r1, t->filter.c1);
	zip_printf(z, "<autoFilter ref=\"%s:%s\"%s>", n, m, t->nfc ? "" : "/");
	for (int i = 0; i < t->nfc; i++) {
		const FilterCol *k = &t->fc[i];
		zip_printf(z, "<filterColumn colId=\"%d\">", k->c);
		if (k->want[0]) {
			zip_put(z, k->want[1] && !k->either ? "<customFilters and=\"1\">" : "<customFilters>");
			for (int j = 0; j < 2 && k->want[j]; j++) {
				static const struct { const char *op, *n; } ops[] = {{"<>", "notEqual"}, {"<=", "lessThanOrEqual"}, {">=", "greaterThanOrEqual"}, {"<", "lessThan"}, {">", "greaterThan"}, {"=", NULL}, {"", NULL}};
				int o = 0;
				while (strncmp(k->want[j], ops[o].op, strlen(ops[o].op)))
					o++;
				char v[600];
				file_wanted(b, v, sizeof v, k->want[j] + strlen(ops[o].op));
				if (ops[o].n)
					zip_printf(z, "<customFilter operator=\"%s\" val=\"", ops[o].n);
				else
					zip_put(z, "<customFilter val=\"");
				zip_text(z, *v ? v : " ", *v ? strlen(v) : 1), zip_put(z, "\"/>");
			}
			zip_put(z, "</customFilters>");
		} else {
			zip_put(z, k->blanks ? "<filters blank=\"1\">" : "<filters>");
			for (int j = 0; j < k->n; j++)
				zip_put(z, "<filter val=\""), xtext_out(z, k->v[j], strlen(k->v[j]), 1), zip_put(z, "\"/>");
			zip_put(z, "</filters>");
		}
		zip_put(z, "</filterColumn>");
	}
	if (t->nfc)
		zip_put(z, "</autoFilter>");
}

/* the texts the sheets have, each once: which number each of the book's has (+ 1; 0: none yet), which those are in their order, and how many
   cells have one */
typedef struct { uint32_t *num, *order, count, uses; } Strings;

/* how the sheet's shown: its tab's colour, what's kept in sight, where one is in it, and the usual sizes */
static void view_out(const Book *b, ZipOut *z, int slot)
{
	const Tab *t = b->tab[slot];
	char n[40];
	int fit = t->page.wide || t->page.tall;
	if (t->color || fit) {
		zip_put(z, "<sheetPr>");
		if (t->color)
			zip_printf(z, "<tabColor rgb=\"FF%06X\"/>", t->color & 0xffffff);
		zip_put(z, fit ? "<pageSetUpPr fitToPage=\"1\"/></sheetPr>" : "</sheetPr>");
	}
	zip_printf(z, "<sheetViews><sheetView%s workbookViewId=\"0\"%s>", t->nogrid ? " showGridLines=\"0\"" : "", slot == b->active ? " tabSelected=\"1\"" : "");
	if (t->frow || t->fcol) {
		cell_name(n, sizeof n, t->frow, t->fcol);
		zip_put(z, "<pane");
		if (t->fcol)
			zip_printf(z, " xSplit=\"%d\"", t->fcol);
		if (t->frow)
			zip_printf(z, " ySplit=\"%d\"", t->frow);
		const char *p = !t->frow ? "topRight" : !t->fcol ? "bottomLeft" : "bottomRight";
		zip_printf(z, " topLeftCell=\"%s\" activePane=\"%s\" state=\"frozen\"/><selection pane=\"%s\"", n, p, p);
	} else
		zip_put(z, "<selection");
	cell_name(n, sizeof n, t->r, t->c);
	zip_printf(z, " activeCell=\"%s\" sqref=\"%s\"/></sheetView></sheetViews><sheetFormatPr", n, n);
	if (t->defw)
		zip_printf(z, " defaultColWidth=\"%.6g\"", t->defw / 7.0);
	zip_printf(z, " defaultRowHeight=\"%g\"/>", (t->defh ? t->defh : 20) * 0.75);
}

static void columns_out(ZipOut *z, const Tab *t)
{
	int cols = t->ncw > t->ncst ? t->ncw : t->ncst, open = 0;
	for (int c = 0; c < cols;) {
		int w = c < t->ncw ? t->cw[c] : 0, s = c < t->ncst ? t->cst[c] : 0, e = c + 1;
		while (e < cols && (e < t->ncw ? t->cw[e] : 0) == w && (e < t->ncst ? t->cst[e] : 0) == s)
			e++;
		if (w || s) {
			if (!open++)
				zip_put(z, "<cols>");
			int own = w & ~COL_HID;
			zip_printf(z, "<col min=\"%d\" max=\"%d\" width=\"%.8g\"%s%s", c + 1, e, (own ? own : t->defw ? t->defw : 64) / 7.0, own ? " customWidth=\"1\"" : "", w & COL_HID ? " hidden=\"1\"" : "");
			if (s)
				zip_printf(z, " style=\"%d\"", s);
			zip_put(z, "/>");
		}
		c = e;
	}
	zip_put(z, open ? "</cols>" : "");
}

static void cell_out(const Book *b, ZipOut *z, Strings *u, int slot, int r, int c)
{
	char n[40], m[40];
	cell_name(n, sizeof n, r, c);
	Cell q = book_get(b, GC(slot, c), r);
	zip_printf(z, "<c r=\"%s\"", n);
	if (q.st)
		zip_printf(z, " s=\"%d\"", q.st);
	if (!q.v.t && !q.f) {
		zip_put(z, "/>");
		return;
	}
	zip_put(z, q.v.t == T_STR ? q.f ? " t=\"str\">" : " t=\"s\">" : q.v.t == T_BOOL ? " t=\"b\">" : q.v.t == T_ERR ? " t=\"e\">" : ">");
	if (q.f && formula_kept(&b->f[q.f - 1], FILE_XLSX)) {
		const char *off = book_old(b, GC(slot, c), r) == 1 ? " ca=\"1\"" : "";   /* (out of date: Excel works it out again) */
		char *f = formula_text(b, q.f - 1, r, GC(slot, c), D_XLSX);
		if (b->f[q.f - 1].array)
			zip_printf(z, "<f t=\"array\" ref=\"%s\"%s>", n, off);
		else
			zip_printf(z, "<f%s>", off);
		zip_text(z, f, strlen(f)), zip_put(z, "</f>");
		free(f);
	}
	if (q.v.t == T_NUM)
		zip_printf(z, "<v>%s</v>", num_text(q.v.d, m, sizeof m));
	else if (q.v.t == T_BOOL)
		zip_printf(z, "<v>%u</v>", q.v.s);
	else if (q.v.t == T_ERR)
		zip_printf(z, "<v>%s</v>", error_text(q.v.s == E_CIRC ? E_NUM : q.v.s, 0));
	else if (q.v.t == T_STR && q.f)
		zip_put(z, "<v>"), xtext_out(z, b->str[q.v.s], b->slen[q.v.s], 0), zip_put(z, "</v>");
	else if (q.v.t == T_STR) {
		if (!u->num[q.v.s])
			u->order[u->count] = q.v.s, u->num[q.v.s] = ++u->count;
		++u->uses;
		zip_printf(z, "<v>%u</v>", u->num[q.v.s] - 1);
	}
	zip_put(z, "</c>");
}

static void rows_out(const Book *b, ZipOut *z, Strings *u, int slot)
{
	const Tab *t = b->tab[slot];
	int last = t->maxrow > t->nrh - 1 ? t->maxrow : t->nrh - 1;
	last = t->nhid - 1 > last ? t->nhid - 1 : last;
	int *has = grown(NULL, (size_t)(t->ncol + 1) * sizeof *has), nhas = 0;   /* (the columns with something in the rows about here) */
	for (int r = 0; r <= last; r++) {
		int h = r < t->nrh ? t->rh[r] : 0, begun = 0;
		const char *hid = row_hidden(t, r) ? " hidden=\"1\"" : "";
		if (!(r & 255))
			nhas = cols_used(t, r >> 8, has);
		if (!(r & 255) && !nhas && r >= t->nrh && r >= t->nhid) {
			r += 255;
			continue;
		}
		if (h)
			zip_printf(z, "<row r=\"%d\" ht=\"%g\" customHeight=\"1\"%s>", r + 1, h * 0.75, hid), begun = 1;
		else if (*hid)
			zip_printf(z, "<row r=\"%d\"%s>", r + 1, hid), begun = 1;
		for (int j = 0; j < nhas; j++) {
			const Block *k = block_at(b, r, GC(slot, has[j]));
			int i = r & 255;
			if (!k || (!k->t[i] && !(k->f && k->f[i]) && !(k->st && k->st[i])))
				continue;
			if (!begun++)
				zip_printf(z, "<row r=\"%d\">", r + 1);
			cell_out(b, z, u, slot, r, has[j]);
		}
		if (begun)
			zip_put(z, "</row>");
	}
	free(has);
}

static void merges_out(ZipOut *z, const Tab *t)
{
	char n[40], m[40];
	if (!t->nmerge)
		return;
	zip_printf(z, "<mergeCells count=\"%d\">", t->nmerge);
	for (int i = 0; i < t->nmerge; i++) {
		cell_name(n, sizeof n, t->merge[i].r0, t->merge[i].c0), cell_name(m, sizeof m, t->merge[i].r1, t->merge[i].c1);
		zip_printf(z, "<mergeCell ref=\"%s:%s\"/>", n, m);
	}
	zip_put(z, "</mergeCells>");
}

/* how it's printed: the order they go in is the schema's */
static void page_out(ZipOut *z, const Page *p)
{
	if (p->grid | p->heads | p->midh | p->midv)
		zip_printf(z, "<printOptions%s%s%s%s/>", p->midh ? " horizontalCentered=\"1\"" : "", p->midv ? " verticalCentered=\"1\"" : "", p->heads ? " headings=\"1\"" : "",
		           p->grid ? " gridLines=\"1\" gridLinesSet=\"1\"" : "");
	zip_printf(z, "<pageMargins left=\"%.4g\" right=\"%.4g\" top=\"%.4g\" bottom=\"%.4g\" header=\"%.4g\" footer=\"%.4g\"/><pageSetup", p->left / 72, p->right / 72, p->top / 72, p->bottom / 72, p->head / 72, p->foot / 72);
	for (size_t i = 0; i < sizeof papers / sizeof *papers; i++)
		if (fabs(papers[i].w * 72 / 25.4 - p->w) < 3 && fabs(papers[i].h * 72 / 25.4 - p->h) < 3) {
			zip_printf(z, " paperSize=\"%d\"", papers[i].id);
			break;
		}
	if (p->wide || p->tall)
		zip_printf(z, " fitToWidth=\"%d\" fitToHeight=\"%d\"", p->wide, p->tall);
	else if (p->scale != 100)
		zip_printf(z, " scale=\"%d\"", p->scale);
	zip_printf(z, "%s orientation=\"%s\"/>", p->over ? " pageOrder=\"overThenDown\"" : "", p->across ? "landscape" : "portrait");
	int texts = 0;
	for (int i = 0; i < 6; i++)
		texts |= p->text[i] ? i < 3 ? 1 : 2 : 0;
	if (texts)
		zip_put(z, "<headerFooter>");
	for (int f = 0; f < 2; f++) {
		if (!(texts & 1 << f))
			continue;
		zip_put(z, f ? "<oddFooter>" : "<oddHeader>");
		for (int i = 0; i < 3; i++)
			if (p->text[f * 3 + i])
				zip_put(z, i == 0 ? "&amp;L" : i == 1 ? "&amp;C" : "&amp;R"), zip_text(z, p->text[f * 3 + i], strlen(p->text[f * 3 + i]));
		zip_put(z, f ? "</oddFooter>" : "</oddHeader>");
	}
	zip_put(z, texts ? "</headerFooter>" : "");
}

static void write_sheet(Book *b, ZipOut *z, int slot, Strings *u, int *dxf)
{
	const Tab *t = b->tab[slot];
	zip_printf(z, "%s<worksheet " NS " xmlns:r=\"" REL "\">", decl);
	view_out(b, z, slot), columns_out(z, t);
	zip_put(z, "<sheetData>"), rows_out(b, z, u, slot), zip_put(z, "</sheetData>");
	if (t->filtered && !filter_in_table(t))
		write_filter(b, z, t);
	merges_out(z, t);
	conds_out_xlsx(b, z, slot, dxf);
	page_out(z, &t->page);
	if (t->nchart)
		zip_put(z, "<drawing r:id=\"rId1\"/>");
	if (t->ntable) {
		zip_printf(z, "<tableParts count=\"%d\">", t->ntable);
		for (int i = 0; i < t->ntable; i++)
			zip_printf(z, "<tablePart r:id=\"table%d\"/>", i + 1);
		zip_put(z, "</tableParts>");
	}
	conds_ext_xlsx(b, z, slot);
	zip_put(z, "</worksheet>");
}

/* what a file must have of tables: headings that are texts, each other than the rest. What was there instead is put back */
typedef struct { int gc, r; Cell was; } Head;
static Head *heads_put(Book *b, int *n)
{
	Head *v = NULL;
	char h[1024], o[1024];
	*n = 0;
	b->loading++;
	for (int s = 0; s < b->nslot; s++)
		for (int i = 0; b->tab[s] && i < b->tab[s]->ntable; i++) {
			const Table *t = &b->tab[s]->table[i];
			for (int c = 0; t->head && c <= t->q.c1 - t->q.c0; c++) {
				int gc = GC(s, t->q.c0 + c), more = 1, again = 1;
				table_col(b, s, t, c, h, sizeof h - 16);
				size_t l = strlen(h);
				while (again) {
					again = 0;
					for (int k = 0; k < c && !again; k++)
						table_col(b, s, t, k, o, sizeof o), again = !strcasecmp(h, o);
					if (again)
						snprintf(h + l, sizeof h - l, "%d", ++more);
				}
				Cell k = book_get(b, gc, t->q.r0);
				if (k.v.t == T_STR && !k.f && more == 1)
					continue;
				if (!(v = realloc(v, (size_t)(*n + 1) * sizeof *v)))
					abort();
				v[(*n)++] = (Head){gc, t->q.r0, k};
				book_put_val(b, gc, t->q.r0, val_str(b, h, strlen(h)));
			}
		}
	b->loading--;
	return v;
}
static void heads_back(Book *b, Head *v, int n)
{
	b->loading++;
	while (n--) {
		book_put_val(b, v[n].gc, v[n].r, v[n].was.v);
		if (v[n].was.f)
			book_put_formula(b, v[n].gc, v[n].r, v[n].was.f - 1);
	}
	b->loading--;
	free(v);
}

static void write_table(Book *b, ZipOut *z, int slot, const Table *t, int id)
{
	const Tab *tab = b->tab[slot];
	char n[40], m[40], h[1024];
	static const struct { int n; const char *f; } sums[] = {{1, "average"}, {2, "countNums"}, {3, "count"}, {4, "max"}, {5, "min"}, {7, "stdDev"}, {9, "sum"}, {10, "var"}};
	cell_name(n, sizeof n, t->q.r0, t->q.c0), cell_name(m, sizeof m, t->q.r1, t->q.c1);
	zip_printf(z, "%s<table " NS " id=\"%d\" name=\"", decl, id);
	zip_text(z, t->name, strlen(t->name)), zip_put(z, "\" displayName=\""), zip_text(z, t->name, strlen(t->name));
	zip_printf(z, "\" ref=\"%s:%s\"%s%s>", n, m, t->head ? "" : " headerRowCount=\"0\"", t->total ? " totalsRowCount=\"1\"" : " totalsRowShown=\"0\"");
	if (table_filtered(tab) == t)
		write_filter(b, z, tab);
	else if (t->filter && t->head) {
		cell_name(m, sizeof m, t->q.r1 - t->total, t->q.c1);
		zip_printf(z, "<autoFilter ref=\"%s:%s\"/>", n, m);
	}
	zip_printf(z, "<tableColumns count=\"%d\">", t->q.c1 - t->q.c0 + 1);
	for (int c = 0; c <= t->q.c1 - t->q.c0; c++) {
		int gc = GC(slot, t->q.c0 + c), first = t->q.r0 + t->head;
		Cell k = t->total ? book_get(b, gc, t->q.r1) : (Cell){0}, d = book_get(b, gc, first);
		table_col(b, slot, t, c, h, sizeof h);
		zip_printf(z, "<tableColumn id=\"%d\" name=\"", c + 1), xtext_out(z, h, strlen(h), 1), zip_put(z, "\"");
		char *total = NULL, *each = NULL;
		if (k.f && formula_kept(&b->f[k.f - 1], FILE_XLSX)) {   /* (one of the usual sums of its column, or something else) */
			const Formula *f = &b->f[k.f - 1];
			const char *as = "custom";
			Part p = f->n == 4 && f->code[0].op == O_NUM && f->code[1].op == O_RANGE && f->code[1].d && f->code[3].op == O_CALL && !strcasecmp(functions[f->code[3].fl == 255 ? 0 : f->code[3].fl].name, "SUBTOTAL") ? part_of(f->code[1].d) : (Part){0};
			for (size_t i = 0; p.id == t->id && p.rows == (PART_DATA | PART_COLS) && p.c0 == c && p.c1 == c && i < sizeof sums / sizeof *sums; i++)
				as = f->code[0].d == 100 + sums[i].n ? sums[i].f : as;
			zip_printf(z, " totalsRowFunction=\"%s\"", as);
			if (!strcmp(as, "custom"))
				total = formula_text(b, k.f - 1, t->q.r1, gc, D_XLSX);
		} else if (k.v.t == T_STR)
			zip_put(z, " totalsRowLabel=\""), zip_text(z, b->str[k.v.s], b->slen[k.v.s]), zip_put(z, "\"");
		if (t->col[c].calc && d.f && formula_kept(&b->f[d.f - 1], FILE_XLSX))
			each = formula_text(b, d.f - 1, first, gc, D_XLSX);
		zip_put(z, each || total ? ">" : "/>");
		if (each)
			zip_put(z, "<calculatedColumnFormula>"), zip_text(z, each, strlen(each)), zip_put(z, "</calculatedColumnFormula>");
		if (total)
			zip_put(z, "<totalsRowFormula>"), zip_text(z, total, strlen(total)), zip_put(z, "</totalsRowFormula>");
		if (each || total)
			zip_put(z, "</tableColumn>");
		free(each), free(total);
	}
	zip_put(z, "</tableColumns><tableStyleInfo");
	if (*t->style)
		zip_put(z, " name=\""), zip_text(z, t->style, strlen(t->style)), zip_put(z, "\"");
	zip_printf(z, " showFirstColumn=\"%d\" showLastColumn=\"%d\" showRowStripes=\"%d\" showColumnStripes=\"%d\"/></table>", t->first, t->last, t->rows, t->cols);
}

/* a filter's place (0), what's printed (1), or what's on every page (2), "$A$1:$D$9" (two of them, maybe); 0: it has none */
static int name_place(const Tab *t, int k, char *out, size_t n)
{
	const Page *p = &t->page;
	Rect q = k ? p->area : t->filter;
	if (k == 2) {
		int l = 0;
		char a[16], z[16];
		if (p->c0 >= 0) {
			cell_name(a, sizeof a, 0, p->c0), cell_name(z, sizeof z, 0, p->c1);
			l = snprintf(out, n, "$%.*s:$%.*s%s", (int)strlen(a) - 1, a, (int)strlen(z) - 1, z, p->r0 >= 0 ? "," : "");
		}
		if (p->r0 >= 0)
			snprintf(out + l, n - (size_t)l, "$%d:$%d", p->r0 + 1, p->r1 + 1);
		return p->c0 >= 0 || p->r0 >= 0;
	}
	if (k ? q.r1 < q.r0 : !t->filtered || filter_in_table(t))
		return 0;
	int l = 0;
	for (int i = 0; i < 2; i++) {
		char c[16];
		cell_name(c, sizeof c, i ? q.r1 : q.r0, i ? q.c1 : q.c0);
		size_t w = strcspn(c, "0123456789");
		l += snprintf(out + l, n - (size_t)l, "%s$%.*s$%s", i ? ":" : "", (int)w, c, c + w);
	}
	return 1;
}

/* Excel has sheets' names of 31 characters at most: the longer ones cut, each still its own (was: what they were, to be put back) */
static void names_cut(Book *b, char **was)
{
	for (int i = 0; i < b->ntab; i++) {
		Tab *t = b->tab[b->order[i]];
		size_t l = 0, chars = 0, keep = 0;
		for (; t->name[l]; l++)
			if (((unsigned char)t->name[l] & 0xc0) != 0x80) {
				chars += (unsigned char)t->name[l] >= 0xf0 ? 2 : 1;   /* (as UTF-16 counts them) */
				keep = chars <= 27 ? l + 1 : keep;
			}
		if (chars <= 31)
			continue;
		while (((unsigned char)t->name[keep] & 0xc0) == 0x80)
			keep++;
		char *n = malloc(keep + 16);
		if (!n)
			abort();
		for (int k = 1; k < 1000; k++) {
			snprintf(n, keep + 16, "%.*s~%d", (int)keep, t->name, k);
			if (book_find_tab(b, n, strlen(n)) < 0)
				break;
		}
		was[b->order[i]] = t->name, t->name = n;
	}
}

static int save(Book *b, const char *path, int macros, const int64_t *name);

int xlsx_save(Book *b, const char *path, int macros)
{
	char **was = calloc(TABS_MAX, sizeof *was);
	if (!was)
		return -1;
	int64_t *name = names_read(b);
	names_cut(b, was);
	int heads;
	Head *head = heads_put(b, &heads);
	int bad = save(b, path, macros, name);
	heads_back(b, head, heads);
	for (int i = 0; i < b->nslot; i++)
		if (was[i])
			free(b->tab[i]->name), b->tab[i]->name = was[i];
	free(was), free(name);
	return bad;
}

#define TYPE "application/vnd.openxmlformats-officedocument.spreadsheetml."
static void content_types(const Book *b, ZipOut *z, const Pics *pics, int macros)
{
	zip_begin(z, "[Content_Types].xml", 1);
	zip_printf(z, "%s<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
	              "<Default Extension=\"xml\" ContentType=\"application/xml\"/>", decl);
	for (int i = 0; i < pics->n; i++) {
		int k = 0;
		while (strcmp(pics->v[k]->kind, pics->v[i]->kind))
			k++;
		if (k == i && strcmp(pics->v[i]->kind, "xml") && strcmp(pics->v[i]->kind, "rels"))   /* (the first of its kind) */
			zip_printf(z, "<Default Extension=\"%s\" ContentType=\"%s\"/>", pics->v[i]->kind, pic_type(pics->v[i]));
	}
	zip_put(z, macros ? "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.ms-excel.sheet.macroEnabled.main+xml\"/>" : "<Override PartName=\"/xl/workbook.xml\" ContentType=\"" TYPE "sheet.main+xml\"/>");
	zip_put(z, "<Override PartName=\"/xl/styles.xml\" ContentType=\"" TYPE "styles+xml\"/>"
	           "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"" TYPE "sharedStrings+xml\"/>");
	for (int i = 0; i < b->ntab; i++)
		zip_printf(z, "<Override PartName=\"/xl/worksheets/sheet%d.xml\" ContentType=\"" TYPE "worksheet+xml\"/>", i + 1);
	for (int i = 0; i < b->nkeep; i++)
		if (b->keep[i].on && *b->keep[i].type)
			zip_put(z, "<Override PartName=\"/"), zip_text(z, b->keep[i].name, strlen(b->keep[i].name)), zip_printf(z, "\" ContentType=\"%s\"/>", b->keep[i].type);
	for (int i = 0, n = 0; i < b->ntab; i++)
		for (int k = 0; k < b->tab[b->order[i]]->ntable; k++)
			zip_printf(z, "<Override PartName=\"/xl/tables/table%d.xml\" ContentType=\"" TYPE "table+xml\"/>", ++n);
	for (int i = 0, n = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		if (t->nchart)
			zip_printf(z, "<Override PartName=\"/xl/drawings/drawing%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.drawing+xml\"/>", i + 1);
		for (int k = charts_in(t); k > 0; k--)
			zip_printf(z, "<Override PartName=\"/xl/charts/chart%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.drawingml.chart+xml\"/>", ++n);
	}
	zip_put(z, "</Types>");
}

/* what the file has, and what its workbook has */
static void book_rels(const Book *b, ZipOut *z)
{
	zip_begin(z, "_rels/.rels", 1);
	zip_printf(z, "%s" PREL "<Relationship Id=\"rId1\" Type=\"" REL "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>", decl);
	zip_begin(z, "xl/_rels/workbook.xml.rels", 1);
	zip_printf(z, "%s" PREL, decl);
	for (int i = 0; i < b->ntab; i++)
		zip_printf(z, "<Relationship Id=\"rId%d\" Type=\"" REL "/worksheet\" Target=\"worksheets/sheet%d.xml\"/>", i + 1, i + 1);
	zip_printf(z, "<Relationship Id=\"rId%d\" Type=\"" REL "/styles\" Target=\"styles.xml\"/><Relationship Id=\"rId%d\" Type=\"" REL "/sharedStrings\" Target=\"sharedStrings.xml\"/>", b->ntab + 1, b->ntab + 2);
	for (int i = 0; i < b->nkeep; i++)
		if (!strcmp(b->keep[i].name, "xl/theme/theme1.xml"))
			zip_put(z, "<Relationship Id=\"theme\" Type=\"" REL "/theme\" Target=\"theme/theme1.xml\"/>");
	pivots_book_rels(b, z), zip_put(z, "</Relationships>");
}

/* what's filtered, printed, and on every page: Excel has them as names. (names: how many there've been) */
static void names_of_sheets(const Book *b, ZipOut *z, int *names)
{
	for (int i = 0; i < b->ntab; i++)
		for (int k = 0; k < 3; k++) {
			const Tab *t = b->tab[b->order[i]];
			static const char *const as[] = {"_FilterDatabase\" hidden=\"1", "Print_Area", "Print_Titles"};
			char w[200];
			if (!name_place(t, k, w, sizeof w))
				continue;
			if (!(*names)++)
				zip_put(z, "<definedNames>");
			zip_printf(z, "<definedName name=\"_xlnm.%s\" localSheetId=\"%d\">", as[k], i);
			for (char *q = strtok(w, ","); q; q = strtok(NULL, ",")) {
				zip_put(z, q == w ? "'" : ",'");
				for (const char *u = t->name; *u; u++)
					zip_text(z, *u == '\'' ? "''" : u, *u == '\'' ? 2 : 1);
				zip_printf(z, "'!%s", q);
			}
			zip_put(z, "</definedName>");
		}
}

static void names_out(Book *b, ZipOut *z, const int64_t *name, int *names)
{
	for (int i = 0; i < b->nname; i++) {
		if (!strcmp(b->name[i].name, "_xlnm._FilterDatabase") || !strcmp(b->name[i].name, "_xlnm.Print_Area") || !strcmp(b->name[i].name, "_xlnm.Print_Titles"))
			continue;
		int at = -1;
		for (int k = 0; k < b->ntab; k++)
			at = b->order[k] == b->name[i].tab ? k : at;
		if (at < 0 && b->name[i].tab >= 0)   /* (its sheet's gone: it would be everybody's, and there may be one of those) */
			continue;
		if (!(*names)++)
			zip_put(z, "<definedNames>");
		zip_put(z, "<definedName name=\""), zip_text(z, b->name[i].name, strlen(b->name[i].name));
		if (at >= 0)
			zip_printf(z, "\" localSheetId=\"%d", at);
		char *d = name[i] < 0 ? strdup(b->name[i].def) : formula_text(b, (uint32_t)name[i], 0, name_at(b, i), D_XLSX);
		zip_put(z, "\">"), zip_text(z, d, strlen(d)), zip_put(z, "</definedName>");
		free(d);
	}
}

static void workbook_out(Book *b, ZipOut *z, const int64_t *name)
{
	zip_begin(z, "xl/workbook.xml", 1);
	int active = 0, names = 0;
	for (int i = 0; i < b->ntab; i++)
		active = b->order[i] == b->active ? i : active;
	zip_printf(z, "%s<workbook " NS " xmlns:r=\"" REL "\"><workbookPr%s/><bookViews><workbookView activeTab=\"%d\"/></bookViews><sheets>", decl, b->date1904 != 0 ? " date1904=\"1\"" : "", active);
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		zip_put(z, "<sheet name=\""), zip_text(z, t->name, strlen(t->name));
		zip_printf(z, "\" sheetId=\"%d\"%s r:id=\"rId%d\"/>", i + 1, t->hidden ? " state=\"hidden\"" : "", i + 1);
	}
	zip_put(z, "</sheets>");
	names_of_sheets(b, z, &names), names_out(b, z, name, &names);
	zip_printf(z, "%s<calcPr calcId=\"191029\"%s/>", names ? "</definedNames>" : "", b->some_old ? " fullCalcOnLoad=\"1\"" : "");
	pivots_book(b, z), zip_put(z, "</workbook>");
}

/* a sheet's charts and pictures, and the charts themselves (charts: how many there've been in the file) */
static void drawing_out(const Book *b, ZipOut *z, const Tab *t, int i, const Pics *pics, int *charts)
{
	char name[64];
	snprintf(name, sizeof name, "xl/drawings/drawing%d.xml", i + 1), zip_begin(z, name, 1);
	drawing_out_xlsx(z, t);
	snprintf(name, sizeof name, "xl/drawings/_rels/drawing%d.xml.rels", i + 1), zip_begin(z, name, 1);
	zip_printf(z, "%s" PREL, decl);
	for (int k = 0, c = *charts; k < t->nchart; k++) {
		const Pic *p = t->chart[k].pic;
		if (p)
			zip_printf(z, "<Relationship Id=\"rId%d\" Type=\"" REL "/image\" Target=\"../media/image%d.%s\"/>", k + 1, pic_at(pics, p) + 1, p->kind);
		else
			zip_printf(z, "<Relationship Id=\"rId%d\" Type=\"" REL "/chart\" Target=\"../charts/chart%d.xml\"/>", k + 1, ++c);
	}
	zip_put(z, "</Relationships>");
	for (int k = 0; k < t->nchart; k++) {
		if (t->chart[k].pic)
			continue;
		snprintf(name, sizeof name, "xl/charts/chart%d.xml", ++*charts), zip_begin(z, name, 1);
		chart_out_xlsx(b, z, &t->chart[k]);
	}
}

/* what goes with each sheet: its relations, its tables, its drawing */
static void sheets_parts(Book *b, ZipOut *z, const Pics *pics)
{
	int charts = 0, tables = 0;
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		char name[64];
		if (!t->nchart && !t->ntable && !t->npivot)
			continue;
		snprintf(name, sizeof name, "xl/worksheets/_rels/sheet%d.xml.rels", i + 1), zip_begin(z, name, 1);
		zip_printf(z, "%s" PREL, decl);
		if (t->nchart)
			zip_printf(z, "<Relationship Id=\"rId1\" Type=\"" REL "/drawing\" Target=\"../drawings/drawing%d.xml\"/>", i + 1);
		for (int k = 0; k < t->ntable; k++)
			zip_printf(z, "<Relationship Id=\"table%d\" Type=\"" REL "/table\" Target=\"../tables/table%d.xml\"/>", k + 1, tables + k + 1);
		pivots_rels(b, t, z), zip_put(z, "</Relationships>");
		for (int k = 0; k < t->ntable; k++) {
			snprintf(name, sizeof name, "xl/tables/table%d.xml", ++tables), zip_begin(z, name, 1);
			write_table(b, z, b->order[i], &t->table[k], tables);
		}
		if (t->nchart)
			drawing_out(b, z, t, i, pics, &charts);
	}
}

static void pictures_out(ZipOut *z, const Pics *pics)
{
	for (int i = 0; i < pics->n; i++) {
		char name[64];
		snprintf(name, sizeof name, "xl/media/image%d.%s", i + 1, pics->v[i]->kind);
		zip_begin(z, name, strcmp(pics->v[i]->kind, "png") && strcmp(pics->v[i]->kind, "jpeg"));   /* (those are packed already) */
		zip_write(z, pics->v[i]->data, pics->v[i]->n);
	}
}

static void strings_out(const Book *b, ZipOut *z, const Strings *u)
{
	zip_begin(z, "xl/sharedStrings.xml", 1);
	zip_printf(z, "%s<sst " NS " count=\"%u\" uniqueCount=\"%u\">", decl, u->uses, u->count);
	for (uint32_t i = 0; i < u->count; i++) {
		const char *s = b->str[u->order[i]];
		size_t l = b->slen[u->order[i]];
		int sp = l && (isspace((unsigned char)*s) || isspace((unsigned char)s[l - 1]) || memchr(s, '\n', l));
		zip_put(z, sp ? "<si><t xml:space=\"preserve\">" : "<si><t>"), xtext_out(z, s, l, 0), zip_put(z, "</t></si>");
	}
	zip_put(z, "</sst>");
}

static int save(Book *b, const char *path, int macros, const int64_t *name)   /* (name: what each of its names is for, as a formula) */
{
	ZipOut *z = zip_make(path);
	int pivots = pivots_ready(b);
	if (!z)
		return -1;
	Pics pics = pics_of(b);
	content_types(b, z, &pics, macros), book_rels(b, z);
	parts_out(b, z);
	workbook_out(b, z, name);
	write_styles(b, z, pivots > 0);
	Strings u = {.num = calloc(b->ns + 1, 4), .order = calloc(b->ns + 1, 4)};
	int dxf = pivots ? b->nold_dxf : 0;
	for (int i = 0; u.num && u.order && i < b->ntab; i++) {
		char n[64];
		snprintf(n, sizeof n, "xl/worksheets/sheet%d.xml", i + 1);
		zip_begin(z, n, 1);
		write_sheet(b, z, b->order[i], &u, &dxf);
	}
	sheets_parts(b, z, &pics), pictures_out(z, &pics);
	free(pics.v);
	strings_out(b, z, &u);
	int bad = !u.num || !u.order;
	free(u.num), free(u.order);
	return zip_make_end(z) != 0 || bad ? -1 : 0;
}
