/* deskpad-fonts: the Fonts folder. Every font installed (fontconfig's list of them: the system's and the user's own), a family to
 * a row, its name in its own letters; beside them, the styles the one chosen has, each writing the words typed under it. Opening
 * one shows it whole (viewer.c). File > Install New Font copies a font file into the user's fonts (~/.local/share/fonts), where
 * every program finds it; Delete removes a family of those. The system's fonts belong to its packages and are left alone.
 *
 *   deskpad-fonts          the folder
 *   deskpad-fonts FILE     that font file shown (installed or not), with a button to install it
 */
#define _GNU_SOURCE
#include "fonts.h"
#include "browse.h"
#include "rows.h"

#include <X11/keysym.h>
#include <errno.h>
#include <fontconfig/fontconfig.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
	char family[128], style[72];
	char *file;
	int index, weight, slant;
	int user;         /* it's one of the user's own (it can be deleted) */
	int mono, variable, plain;   /* (variable: the font its named styles are of; plain: its name can't be written in it) */
} FontFile;

typedef struct {
	int first, n;     /* its styles, in fonts[] */
	int user, mono;   /* (any of them is) */
	BFont *face;      /* its name's, once it's been seen */
	int tried;
	unsigned seen;    /* (when: those not seen for longest are closed) */
} Family;

#define FACES 48      /* families' faces kept open */
#define ROW_H 31
#define STYLE_H 27
#define TITLE_H 54
#define LABEL_W 78

enum { SHOW_ALL, SHOW_MINE, SHOW_MONO };

static UiWindow *win;
static Widget *menubar, *find_l, *find_e, *show_l, *show_c, *text_l, *text_e, *open_b, *install_b, *delete_b, *status;
static Rows *list, *styles;
static FontFile *fonts;
static Family *families;
static int nfonts, nfamilies;
static int *shown, nshown;            /* (the families that match what's asked for) */
static int cur = -1;                  /* (the family chosen) */
static BFont *title, **style_faces;   /* its own faces: its name, large, and each style */
static int nstyle_faces;
static unsigned clock_now;

/* ----- the fonts there are ----- */

static int in_order(const void *a, const void *b)
{
	const FontFile *x = a, *y = b;
	int c = strcasecmp(x->family, y->family);
	c = c ? c : strcmp(x->family, y->family);
	c = c ? c : x->weight - y->weight;
	c = c ? c : x->slant - y->slant;
	c = c ? c : strcasecmp(x->style, y->style);
	return c ? c : strcmp(x->file, y->file);
}

/* whether its own name can be written in it: a font of signs, or of another alphabet, would say nothing with it */
static int writes(FcPattern *p, const char *name)
{
	FcCharSet *cs;
	FcBool symbol = FcFalse;
	FcPatternGetBool(p, FC_SYMBOL, 0, &symbol);
	if (symbol || FcPatternGetCharSet(p, FC_CHARSET, 0, &cs) != FcResultMatch)
		return 0;
	FcChar32 c;
	for (int len = (int)strlen(name), k; len > 0 && (k = FcUtf8ToUcs4((const FcChar8 *)name, &c, len)) > 0; name += k, len -= k)
		if (c != ' ' && !FcCharSetHasChar(cs, c))
			return 0;
	return 1;
}

static void font_read(FcPattern *p, const char *home)
{
	FcChar8 *family, *style = NULL, *file;
	FcBool variable = FcFalse;
	int spacing = 0;
	size_t hl = strlen(home);
	FontFile *f = &fonts[nfonts];
	if (FcPatternGetString(p, FC_FAMILY, 0, &family) != FcResultMatch || FcPatternGetString(p, FC_FILE, 0, &file) != FcResultMatch ||
	    !(f->file = strdup((const char *)file)))
		return;
	nfonts++;
	FcPatternGetString(p, FC_STYLE, 0, &style);
	FcPatternGetInteger(p, FC_INDEX, 0, &f->index);
	FcPatternGetInteger(p, FC_SPACING, 0, &spacing);
	FcPatternGetBool(p, FC_VARIABLE, 0, &variable);
	if (FcPatternGetInteger(p, FC_WEIGHT, 0, &f->weight) != FcResultMatch)
		f->weight = FC_WEIGHT_REGULAR;   /* (a variable font: a range of them) */
	FcPatternGetInteger(p, FC_SLANT, 0, &f->slant);
	snprintf(f->family, sizeof f->family, "%s", (const char *)family);
	snprintf(f->style, sizeof f->style, "%s", style ? (const char *)style : "Regular");
	f->user = hl && !strncmp(f->file, home, hl) && f->file[hl] == '/';
	f->mono = spacing >= FC_DUAL;   /* (dual: with letters of twice the width, as Chinese ones are) */
	f->variable = variable;
	f->plain = !writes(p, f->family);
}

/* the same style of the same family, said once: a font a package brings in more than one format (the user's own are all shown:
   each can be deleted), or a variable one beside its styles. The kind kept is .otf or .ttf rather than an older one */
static int same_style(const FontFile *a, const FontFile *b)
{
	if (!strcmp(a->file, b->file))
		return a->variable || b->variable;
	return !a->user && !b->user && !strcasecmp(a->style, b->style);
}

static int old_kind(const FontFile *f)
{
	const char *dot = strrchr(f->file, '.');
	return !dot || (strcasecmp(dot, ".otf") && strcasecmp(dot, ".ttf") && strcasecmp(dot, ".ttc") && strcasecmp(dot, ".otc"));
}

static void once_each(void)
{
	int n = 0;
	for (int i = 0; i < nfonts; i++) {
		int at = -1;
		for (int k = n - 1; at < 0 && k >= 0 && !strcmp(fonts[k].family, fonts[i].family); k--)
			at = same_style(&fonts[k], &fonts[i]) ? k : -1;
		if (at < 0)
			fonts[n++] = fonts[i];
		else {
			int plain = fonts[at].plain || fonts[i].plain;   /* (Dingbats: only its older files say it has no letters) */
			int better = fonts[at].variable || (!fonts[i].variable && old_kind(&fonts[at]) && !old_kind(&fonts[i]));
			free(better ? fonts[at].file : fonts[i].file);
			if (better)
				fonts[at] = fonts[i];
			fonts[at].plain = plain;
		}
	}
	nfonts = n;
}

static void faces_close(void)   /* the chosen family's */
{
	if (title)
		font_close(title);
	title = NULL;
	for (int i = 0; i < nstyle_faces; i++)
		if (style_faces[i])
			font_close(style_faces[i]);
	free(style_faces);
	style_faces = NULL, nstyle_faces = 0;
}

static void forget(void)
{
	faces_close();
	for (int i = 0; i < nfamilies; i++)
		if (families[i].face)
			font_close(families[i].face);
	for (int i = 0; i < nfonts; i++)
		free(fonts[i].file);
	free(fonts), free(families), free(shown);
	fonts = NULL, families = NULL, shown = NULL;
	nfonts = nfamilies = nshown = 0;
	cur = -1;
}

static void gather(void)
{
	const char *home = getenv("HOME");
	forget();
	FcPattern *pat = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_STYLE, FC_FILE, FC_INDEX, FC_WEIGHT, FC_SLANT, FC_SPACING, FC_VARIABLE, FC_SYMBOL,
	                                   FC_CHARSET, (char *)NULL);
	FcFontSet *fs = pat && os ? FcFontList(NULL, pat, os) : NULL;
	fonts = calloc(fs ? (size_t)fs->nfont + 1 : 1, sizeof *fonts);
	for (int i = 0; fonts && fs && i < fs->nfont; i++)
		font_read(fs->fonts[i], home ? home : "");
	if (fs)
		FcFontSetDestroy(fs);
	if (os)
		FcObjectSetDestroy(os);
	if (pat)
		FcPatternDestroy(pat);
	if (fonts)
		qsort(fonts, (size_t)nfonts, sizeof *fonts, in_order);
	once_each();
	families = calloc((size_t)nfonts + 1, sizeof *families);
	shown = calloc((size_t)nfonts + 1, sizeof *shown);
	for (int i = 0; families && shown && i < nfonts; i++) {
		if (!i || strcmp(fonts[i].family, fonts[i - 1].family))
			families[nfamilies++] = (Family){.first = i};
		Family *m = &families[nfamilies - 1];
		m->n++, m->user |= fonts[i].user, m->mono |= fonts[i].mono;
	}
}

int fonts_has(const char *file)
{
	const FcFontSet *all = FcConfigGetFonts(NULL, FcSetSystem);   /* (every file: a style in two of them is one in fonts[]) */
	FcChar8 *f;
	for (int i = 0; all && i < all->nfont; i++)
		if (FcPatternGetString(all->fonts[i], FC_FILE, 0, &f) == FcResultMatch && !strcmp((const char *)f, file))
			return 1;
	return 0;
}

/* the style a family is shown by: the regular one, or the nearest to it */
static const FontFile *regular(const Family *m)
{
	const FontFile *best = &fonts[m->first];
	for (int i = m->first; i < m->first + m->n; i++) {
		int d = abs(fonts[i].weight - FC_WEIGHT_REGULAR) + abs(fonts[i].slant), b = abs(best->weight - FC_WEIGHT_REGULAR) + abs(best->slant);
		if (d < b)
			best = &fonts[i];
	}
	return best;
}

/* ----- the families ----- */

static BFont *family_face(Family *m)
{
	const FontFile *f = regular(m);
	m->seen = ++clock_now;
	if (m->tried || f->plain)
		return m->face;
	m->tried = 1;
	m->face = font_open_file(ui_display(), f->file, f->index, 18);
	int open = 0;
	Family *oldest = NULL;
	for (int i = 0; i < nfamilies; i++)
		if (families[i].face) {
			open++;
			if (!oldest || families[i].seen < oldest->seen)
				oldest = &families[i];
		}
	if (open > FACES && oldest != m) {
		font_close(oldest->face);
		oldest->face = NULL, oldest->tried = 0;
	}
	return m->face;
}

static int fam_count(void) { return nshown; }

static int fam_height(int i, int selected)
{
	(void)i, (void)selected;
	return ROW_H;
}

static void fam_draw(Surface *s, int i, int selected, int x, int y, int w, int h)
{
	Family *m = &families[shown[i]];
	BFont *f = family_face(m), *u = ui_font(0);
	RGB c = selected ? C_SELTEXT : C_TEXT;
	char t[64];
	snprintf(t, sizeof t, P_("%d style", "%d styles", m->n), m->n);
	int right = x + w - 8 - font_width(u, t, -1);
	font_draw(u, s, right, y + (h - font_height(u)) / 2 + font_ascent(u), c, t, -1);
	/* (all on one line, whatever each font says its height is) */
	font_draw_fit(f ? f : u, s, x + 8, y + (f ? 22 : (h - font_height(u)) / 2 + font_ascent(u)), right - x - 16, c, fonts[m->first].family);
}

static void choose(int family)
{
	faces_close();
	cur = family;
	if (cur >= 0) {
		const Family *m = &families[cur];
		const FontFile *r = regular(m);
		if (!r->plain)
			title = font_open_file(ui_display(), r->file, r->index, 28);
		style_faces = calloc((size_t)m->n, sizeof *style_faces);
		nstyle_faces = style_faces ? m->n : 0;
		for (int i = 0; i < nstyle_faces; i++)
			style_faces[i] = font_open_file(ui_display(), fonts[m->first + i].file, fonts[m->first + i].index, 17);
		rows_reset(styles);
		rows_mark(styles, 1 + (int)(r - &fonts[m->first]));
	} else
		rows_reset(styles);
	open_b->disabled = cur < 0;
	delete_b->disabled = cur < 0 || !families[cur].user;
	ui_redraw(win);
}

static void fam_changed(int i) { choose(shown[i]); }
static const char *fam_name(int i) { return fonts[families[shown[i]].first].family; }

/* ----- the chosen one's styles ----- */

static int st_count(void) { return cur < 0 ? 0 : 1 + families[cur].n; }

static int st_height(int i, int selected)
{
	(void)selected;
	return i ? STYLE_H : TITLE_H;
}

static int st_selectable(int i) { return i > 0; }

/* a style's name, in the user's language when it's one every font has */
static const char *style_name(const char *t)
{
	static const struct { const char *said, *name; } known[] = {
		{"Regular", N_("Regular")}, {"Book", N_("Regular")}, {"Roman", N_("Regular")}, {"Normal", N_("Regular")}, {"Bold", N_("Bold")},
		{"Italic", N_("Italic")}, {"Bold Italic", N_("Bold Italic")}};
	for (size_t i = 0; i < sizeof known / sizeof *known; i++)
		if (!strcasecmp(t, known[i].said))
			return _(known[i].name);
	return t;
}

static void st_draw(Surface *s, int i, int selected, int x, int y, int w, int h)
{
	const Family *m = &families[cur];
	BFont *u = ui_font(0);
	if (!i) {
		BFont *f = title ? title : ui_font(1);
		font_draw_fit(f, s, x + 10, y + 34, w - 20, C_TEXT, fonts[m->first].family);
		line(s->pm, x + 10, y + h - 6, x + w - 11, y + h - 6, C_SHADOW);
		return;
	}
	const FontFile *f = &fonts[m->first + i - 1];
	BFont *own = i <= nstyle_faces && style_faces[i - 1] ? style_faces[i - 1] : u;
	RGB c = selected ? C_SELTEXT : C_TEXT;
	font_draw_fit(u, s, x + 10, y + 18, LABEL_W, c, style_name(f->style));
	font_draw(own, s, x + 10 + LABEL_W + 8, y + 19, c, text_e->text, -1);
}

static void open_selected(Widget *w)
{
	(void)w;
	int i = rows_selected(styles);
	if (cur < 0)
		return;
	const FontFile *f = i > 0 ? &fonts[families[cur].first + i - 1] : regular(&families[cur]);
	char name[sizeof f->family + sizeof f->style + 1];
	snprintf(name, sizeof name, "%s %s", f->family, f->style);
	font_view(f->file, f->index, f->index >> 16 ? name : NULL);   /* (one of a variable font's styles) */
}

static void row_opened(int i)
{
	(void)i;
	open_selected(NULL);
}

static void text_typed(Widget *w)
{
	(void)w;
	ui_damage(rows_widget(styles));
}

/* ----- those asked for ----- */

static void sift(const char *want)   /* (want: the family to have chosen, if it's still there) */
{
	nshown = 0;
	int at = -1, mine = show_c->value;
	for (int i = 0; i < nfamilies; i++) {
		const Family *m = &families[i];
		if ((mine == SHOW_MINE && !m->user) || (mine == SHOW_MONO && !m->mono) ||
		    (*find_e->text && !strcasestr(fonts[m->first].family, find_e->text)))
			continue;
		if (want && !strcmp(fonts[m->first].family, want))
			at = nshown;
		shown[nshown++] = i;
	}
	at = at < 0 && nshown ? 0 : at;
	rows_reset(list);
	rows_mark(list, at);
	choose(at < 0 ? -1 : shown[at]);
	int n = 0;
	for (int i = 0; i < nshown; i++)
		n += families[shown[i]].n;
	char a[64], b[64], t[140];
	snprintf(a, sizeof a, P_("%d family", "%d families", nshown), nshown);
	snprintf(b, sizeof b, P_("%d font", "%d fonts", n), n);
	snprintf(t, sizeof t, "%s, %s", a, b);
	ui_set_text(status, t);
	ui_redraw(win);
}

static void asked(Widget *w)
{
	(void)w;
	char keep[128] = "";
	if (cur >= 0)
		snprintf(keep, sizeof keep, "%s", fonts[families[cur].first].family);
	sift(keep);
}

/* A folder's list is good to fontconfig for as long as the folder's time is what it was, and that may be known to the second only:
   a font that came in the very second the list was made would never be seen, by any program. Such a list is made again (the
   user's folders': the others' are the system's to keep) */
static void lists_made_again(void)
{
	const char *home = getenv("HOME");
	size_t hl = home ? strlen(home) : 0;
	FcStrList *dirs = hl ? FcConfigGetFontDirs(NULL) : NULL;
	FcChar8 *dir;
	while (dirs && (dir = FcStrListNext(dirs))) {
		const char *d = (const char *)dir;
		struct stat folder, list;
		FcChar8 *file = NULL;
		if (strncmp(d, home, hl) || d[hl] != '/' || stat(d, &folder) != 0)
			continue;
		FcCache *c = FcDirCacheLoad(dir, NULL, &file);
		int doubtful = c && file && stat((const char *)file, &list) == 0 && list.st_mtime <= folder.st_mtime;
		if (c)
			FcDirCacheUnload(c);
		if (file)
			FcStrFree(file);
		if (doubtful && (c = FcDirCacheRead(dir, FcTrue, NULL)))
			FcDirCacheUnload(c);
	}
	if (dirs)
		FcStrListDone(dirs);
}

/* fontconfig told to look again (a font came or went), and the folder with it: want is chosen, or what was */
static void look_again(const char *want)
{
	char keep[128] = "";
	if (cur >= 0)
		snprintf(keep, sizeof keep, "%s", fonts[families[cur].first].family);
	lists_made_again();
	FcInitReinitialize();
	gather();
	if (win)
		sift(want ? want : keep);
}

void fonts_again(void) { look_again(NULL); }

/* ----- installing and deleting ----- */

static void font_picked(const char *path)
{
	char why[PATH_MAX + 200], want[128] = "";
	if (!path || !*path)
		return;
	if (!font_install(path, why, sizeof why)) {
		ui_message(_("Fonts"), why);
		return;
	}
	fonts_again();
	const char *name = strrchr(path, '/');
	for (int i = 0; name && i < nfonts; i++) {   /* (the newcomer shown) */
		const char *base = strrchr(fonts[i].file, '/');
		if (fonts[i].user && base && !strcmp(base, name))
			snprintf(want, sizeof want, "%s", fonts[i].family);
	}
	ui_set_text(find_e, "");
	show_c->value = SHOW_ALL;
	sift(want);
}

static void install_new(Widget *w)
{
	(void)w;
	static const char *const exts[] = {"ttf", "otf", "ttc", "otc", "pfb", "pfa", "pcf", "bdf", "woff", "woff2", NULL};
	file_dialog_set_title(_("Install New Font"));
	file_browse(win, getenv("HOME"), exts, "font-x-generic", font_picked);
}

/* the files to go: a family's of the user's own, or one style's */
typedef struct { int n; char *files[]; } Doomed;

static void delete_confirmed(int yes, void *arg)
{
	Doomed *d = arg;
	int err = 0;
	for (int i = 0; i < d->n; i++) {
		if (yes && unlink(d->files[i]) != 0 && errno != ENOENT)   /* (a file with several styles: gone already) */
			err = errno;
		free(d->files[i]);
	}
	free(d);
	if (err) {
		char t[300];
		snprintf(t, sizeof t, _("The font couldn't be deleted: %s"), strerror(err));
		ui_message(_("Fonts"), t);
	}
	if (yes)
		fonts_again();
}

static void delete_ask(int style)
{
	if (cur < 0)
		return;
	const Family *m = &families[cur];
	char t[PATH_MAX + 400];
	const char *name = fonts[m->first].family;
	if (style >= 0 ? !fonts[m->first + style].user : !m->user) {
		snprintf(t, sizeof t, _("%s is one of the system's fonts: it came with a package, and goes when the package is "
		                        "removed (Add/Remove Programs)."), name);
		ui_message(_("Fonts"), t);
		return;
	}
	Doomed *d = calloc(1, sizeof *d + (size_t)m->n * sizeof *d->files);
	if (!d)
		return;
	for (int i = 0; i < m->n; i++) {
		const FontFile *f = &fonts[m->first + i];
		int there = !f->user || (style >= 0 && strcmp(f->file, fonts[m->first + style].file));
		for (int k = 0; !there && k < d->n; k++)
			there = !strcmp(d->files[k], f->file);
		if (!there && (d->files[d->n] = strdup(f->file)))
			d->n++;
	}
	if (d->n == 1) {
		const char *base = strrchr(d->files[0], '/');
		snprintf(t, sizeof t, _("Are you sure you want to delete the font %s? Its file, %s, is removed for good."), name,
		         base ? base + 1 : d->files[0]);
	} else
		snprintf(t, sizeof t, P_("Are you sure you want to delete the font %s? Its %d file is removed for good.",
		                         "Are you sure you want to delete the font %s? Its %d files are removed for good.", d->n), name, d->n);
	ui_confirm(_("Fonts"), t, "dialog-warning", _("Yes"), _("No"), delete_confirmed, d);
}

static void delete_clicked(Widget *w)
{
	(void)w;
	delete_ask(-1);
}

/* ----- the window ----- */

enum { M_OPEN = 1, M_INSTALL, M_DELETE, M_CLOSE, M_REFRESH, M_DELETE_ONE };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_OPEN: open_selected(NULL); break;
	case M_INSTALL: install_new(NULL); break;
	case M_DELETE: delete_ask(-1); break;
	case M_DELETE_ONE: delete_ask(rows_selected(styles) - 1); break;
	case M_CLOSE: ui_close(win); break;
	case M_REFRESH: fonts_again(); break;
	default: break;
	}
}

static void context(int i, int x, int y, int one)
{
	const UiMenuItem on_font[] = {
		{.label = _("Open"), .id = M_OPEN, .bold = 1},
		{.separator = 1},
		{.label = _("Delete"), .id = one ? M_DELETE_ONE : M_DELETE},
	};
	const UiMenuItem on_space[] = {
		{.label = _("Install New Font..."), .id = M_INSTALL},
		{.label = _("Refresh"), .id = M_REFRESH},
	};
	if (i >= 0)
		ui_menu(win, on_font, 3, x, y, menu_chosen);
	else
		ui_menu(win, on_space, 2, x, y, menu_chosen);
}

static void fam_context(int i, int x, int y) { context(i, x, y, 0); }
static void st_context(int i, int x, int y) { context(i, x, y, 1); }

static void menubar_clicked(Widget *w)
{
	const UiMenuItem file[] = {
		{.label = _("Open"), .id = M_OPEN, .disabled = cur < 0, .bold = 1},
		{.separator = 1},
		{.label = _("Install New Font..."), .id = M_INSTALL},
		{.label = _("Delete"), .id = M_DELETE, .disabled = cur < 0},
		{.separator = 1},
		{.label = _("Close"), .id = M_CLOSE},
	};
	const UiMenuItem view[] = {{.label = _("Refresh"), .id = M_REFRESH}};
	if (w->value == 0)
		ui_menubar_open(w, file, sizeof file / sizeof *file, menu_chosen);
	else if (w->value == 1)
		ui_menubar_open(w, view, sizeof view / sizeof *view, menu_chosen);
}

static int key(UiWindow *uw, KeySym sym, unsigned state)
{
	if (sym == XK_Delete && (uw->focus == rows_widget(list) || uw->focus == rows_widget(styles))) {
		delete_ask(uw->focus == rows_widget(styles) ? rows_selected(styles) - 1 : -1);
		return 1;
	}
	if (sym == XK_F5) {
		fonts_again();
		return 1;
	}
	if ((state & ControlMask) && (sym == XK_f || sym == XK_F)) {
		uw->focus = find_e;
		ui_redraw(uw);
		return 1;
	}
	return 0;
}

static void place(Widget *wd, int x, int y, int w, int h)
{
	wd->x = x, wd->y = y, wd->w = w, wd->h = h;
}

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h, lw = W * 45 / 100, top = 56, foot = H - 26, rx = 8 + lw + 8, rw = W - rx - 8;
	int fw = ui_text_w(find_l->text, 0) + 6, sw = ui_text_w(show_l->text, 0) + 6, tw = ui_text_w(text_l->text, 0) + 6;
	place(menubar, 0, 0, W, 20);
	place(find_l, 10, 31, fw, 16);
	place(find_e, 10 + fw, 27, 150, 21);
	place(show_l, 10 + fw + 150 + 16, 31, sw, 16);
	place(show_c, 10 + fw + 150 + 16 + sw, 27, 140, 21);
	place(rows_widget(list), 8, top, lw, foot - top - 4);
	int by = foot - 4 - 23, ty = by - 8 - 21, x = W - 8;
	place(rows_widget(styles), rx, top, rw, ty - 8 - top);
	place(text_l, rx, ty + 3, tw, 16);
	place(text_e, rx + tw, ty, rw - tw, 21);
	Widget *const buttons[] = {delete_b, install_b, open_b};
	for (int i = 0; i < 3; i++) {
		int w = ui_text_w(buttons[i]->text, 0) + 24;
		w = w < 75 ? 75 : w;
		place(buttons[i], x -= w, by, w, 23);
		x -= 6;
	}
	place(status, 10, H - 18, W - 20, 16);
}

static void gone(UiWindow *uw)
{
	(void)uw;
	win = NULL;
	forget();
}

int main(int argc, char **argv)
{
	ui_set_class("deskpad-fonts");
	if (ui_init()) {
		fprintf(stderr, "deskpad-fonts: can't open the display\n");
		return 1;
	}
	gather();
	if (argc > 1) {   /* a font file: that one shown, and nothing else */
		char real[PATH_MAX];
		UiWindow *uw = font_view(realpath(argv[1], real) ? real : argv[1], 0, NULL);
		if (uw)
			ui_main_window(uw);
		ui_run();
		return uw ? 0 : 1;
	}
	win = ui_window(_("Fonts"), 640, 440, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-fonts");
	ui_main_window(win);
	win->on_resize = layout;
	win->on_key = key;
	win->on_destroy = gone;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 10, "");
	const char *const menus[] = {_("File"), _("View")};
	ui_set_items(menubar, menus, 2);
	menubar->on_change = menubar_clicked;
	find_l = ui_add(win, UI_LABEL, 0, 0, 0, 0, _("Find:"));
	find_e = ui_add(win, UI_EDIT, 0, 0, 0, 0, "");
	find_e->on_change = asked;
	show_l = ui_add(win, UI_LABEL, 0, 0, 0, 0, _("Show:"));
	show_c = ui_add(win, UI_COMBO, 0, 0, 0, 0, "");
	const char *const kinds[] = {_("All fonts"), _("Installed by you"), _("Fixed width")};
	ui_set_items(show_c, kinds, 3);
	show_c->value = SHOW_ALL;
	show_c->on_change = asked;
	static const RowsKind fam = {.count = fam_count, .height = fam_height, .draw = fam_draw, .changed = fam_changed, .activate = row_opened, .context = fam_context, .name = fam_name},
	                      sty = {.count = st_count, .height = st_height, .selectable = st_selectable, .draw = st_draw, .activate = row_opened, .context = st_context};
	list = rows_add(win, 0, 0, 0, 0, &fam);
	rows_set_empty(list, _("No fonts match."));
	styles = rows_add(win, 0, 0, 0, 0, &sty);
	text_l = ui_add(win, UI_LABEL, 0, 0, 0, 0, _("Text:"));
	text_e = ui_add(win, UI_EDIT, 0, 0, 0, 0, _("The quick brown fox"));
	text_e->on_change = text_typed;
	open_b = ui_add(win, UI_BUTTON, 0, 0, 0, 0, _("Open"));
	open_b->on_change = open_selected;
	install_b = ui_add(win, UI_BUTTON, 0, 0, 0, 0, _("Install New Font..."));
	install_b->on_change = install_new;
	delete_b = ui_add(win, UI_BUTTON, 0, 0, 0, 0, _("Delete"));
	delete_b->on_change = delete_clicked;
	status = ui_add(win, UI_LABEL, 0, 0, 10, 10, "");
	layout(win);
	sift(NULL);
	win->focus = rows_widget(list);
	ui_show(win);
	ui_run();
	return 0;
}
