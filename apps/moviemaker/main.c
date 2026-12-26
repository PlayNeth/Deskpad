/* Movie Maker's window, laid out as Vegas's: the menus and a toolbar along the top, the docked panels in the
 * middle (Project Media, Transitions and Media Generators on the left, the Video Preview, the Master bus's
 * meters), the timeline across the foot, a status bar under it. */
#define _GNU_SOURCE
#include "mm.h"
#include "browse.h"
#include "config.h"
#include "evsound.h"
#include "toolband.h"

#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <libavutil/log.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MENU_H 20
#define STATUS_H 20
#define PANEL_BAR 26     /* (a docked panel's toolbar) */
#define DOCK_TAB 20      /* (its tabs along its foot) */
#define MASTER_W 96
#define TRANSPORT_H 30   /* (under the preview's picture) */

static UiWindow *win;
static Widget *menubar, *band, *mbar, *mlist, *mtabs, *prev, *master, *status, *tlw, *tbar;
static int panel_page;   /* (0 Project Media, 1 Transitions, 2 Media Generators) */
static char status_text[512];
static float meter[2], meter_hold[2];
static int dragging_media = -1;

void export_dialog(UiWindow *owner);   /* (export.c) */
void export_free(void);                /* (a render still going given up, its unfinished file removed) */
void project_props_dialog(UiWindow *owner);

/* ---------- small things ---------- */

const char *tc_format(double t, char *buf, size_t n)
{
	double fps = project_fps();
	if (t < 0)
		t = 0;
	long long frames = (long long)floor(t * fps + 1e-6);
	int ifps = (int)lround(fps);
	ifps = ifps < 1 ? 1 : ifps;
	long long secs = (long long)floor(t + 1e-9);
	int ff = (int)(frames - (long long)floor(secs * fps + 1e-6));
	ff = ff < 0 ? 0 : ff >= ifps ? ifps - 1 : ff;
	snprintf(buf, n, "%02lld:%02lld:%02lld%c%02d", secs / 3600, secs / 60 % 60, secs % 60,
	         fabs(fps - ifps) > 0.01 ? ';' : ':', ff);
	return buf;
}

void mm_put(Surface *s, const uint32_t *px, int stride, int w, int h, int x, int y)
{
	if (w <= 0 || h <= 0)
		return;
	Display *dp = ui_display();
	XImage *im = XCreateImage(dp, DefaultVisual(dp, DefaultScreen(dp)), 24, ZPixmap, 0, (char *)px, (unsigned)w, (unsigned)h, 32,
	                          stride * 4);
	if (!im)
		return;
	XPutImage(dp, s->pm, draw_gc(), im, 0, 0, x, y, (unsigned)w, (unsigned)h);
	im->data = NULL;   /* (the caller's) */
	XDestroyImage(im);
}

void mm_status(const char *s)
{
	snprintf(status_text, sizeof status_text, "%s", s ? s : "");
	if (status)
		ui_damage(status);
}

static void title(void)
{
	char t[600];
	const char *name = *P.path ? (strrchr(P.path, '/') ? strrchr(P.path, '/') + 1 : P.path) : _("Untitled");
	snprintf(t, sizeof t, "%.400s%s - %s", name, P.modified ? " *" : "", _("Movie Maker"));
	Display *dp = ui_display();
	XStoreName(dp, win->xwin, t);
	XChangeProperty(dp, win->xwin, XInternAtom(dp, "_NET_WM_NAME", False), XInternAtom(dp, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

/* the preview's picture size: the project's shape fitted in its area */
static void preview_size(int *w, int *h)
{
	int aw = prev->w - 8, ah = prev->h - PANEL_BAR - TRANSPORT_H - 40 - DOCK_TAB - 4;
	aw = aw < 16 ? 16 : aw, ah = ah < 9 ? 9 : ah;
	double s = fmin((double)aw / P.w, (double)ah / P.h);
	*w = (int)(P.w * s) & ~1, *h = (int)(P.h * s) & ~1;
	*w = *w < 2 ? 2 : *w, *h = *h < 2 ? 2 : *h;
}

static void ask_preview(double t)
{
	int w, h;
	preview_size(&w, &h);
	titles_prepare(w, h);
	preview_request(frame_snap(t), w, h);
}

/* ---------- the media list ---------- */

static int thumb_done[1024];

static void media_refill(void)
{
	if (panel_page != 0)   /* (the list's showing the transitions or the generators: filled when its tab's chosen again) */
		return;
	const char **items = calloc((size_t)P.nmedia + 1, sizeof *items), **icons = calloc((size_t)P.nmedia + 1, sizeof *icons);
	if (!items || !icons) {
		free(items), free(icons);
		return;
	}
	for (int i = 0; i < P.nmedia; i++) {
		const char *b = strrchr(P.media[i], '/');
		items[i] = b ? b + 1 : P.media[i];
		MediaInfo *mi = media_info(P.media[i]);
		static char names[1024][300];
		if (access(P.media[i], F_OK) != 0)   /* (not where the project says: Locate File finds it again) */
			icons[i] = "image-missing";
		else if (i < 1024 && thumb_done[i] && mi && mi->ok && mi->info.has_video) {
			snprintf(names[i], sizeof names[i], "#thumb/%s", P.media[i]);
			icons[i] = names[i];
		} else
			icons[i] = mi && mi->ok && !mi->info.has_video ? "audio-x-generic"
			         : mi && mi->ok && mi->info.still ? "image-x-generic" : "video-x-generic";
	}
	ui_set_items(mlist, items, P.nmedia);
	ui_set_item_icons(mlist, icons, P.nmedia);
	free(items), free(icons);
	ui_damage(mlist);
}

/* pictures for the media list's cards, as they come in from the cache */
static void media_thumbs(void)
{
	int any = 0;
	for (int i = 0; i < P.nmedia && i < 1024; i++) {
		if (thumb_done[i])
			continue;
		MediaInfo *mi = media_info(P.media[i]);
		if (!mi || !mi->ok || !mi->info.has_video)
			continue;
		double t = mi->info.still ? 0 : fmin(1.0, mi->info.duration / 3);
		const MmFrame *f = cache_thumb(P.media[i], t, 54);
		if (!f)
			continue;
		/* (a 96 square: the picture fitted in it, transparent round it) */
		uint32_t *sq = calloc(96 * 96, sizeof *sq);
		if (!sq)
			continue;
		int w = f->w > 96 ? 96 : f->w, h = f->h > 96 ? 96 : f->h, ox = (96 - w) / 2, oy = (96 - h) / 2;
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				sq[(oy + y) * 96 + ox + x] = f->px[y * f->w + x] | 0xff000000u;
		char name[300];
		snprintf(name, sizeof name, "#thumb/%s", P.media[i]);
		icons_register(name, 96, sq, 96, 96);
		free(sq);
		thumb_done[i] = 1;
		any = 1;
	}
	if (any)
		media_refill();
}

static void cache_changed(void)
{
	media_thumbs();
	timeline_changed();
	trimmer_redraw();
}

static void import_one(const char *path)
{
	MediaInfo *mi = media_info(path);
	if (!mi || !mi->ok) {
		char t[700];
		snprintf(t, sizeof t, "%.400s\n\n%.250s", path, mi ? mi->err : _("There isn't enough memory."));
		ui_message(_("Movie Maker"), t);
		return;
	}
	if (media_find(path) < 0) {
		undo_push(_("Import Media"));
		media_add(path);
		mm_changed(_("Import Media"));
	}
	media_refill();
	media_thumbs();
}

static const char *const media_exts[] = {".mp4", ".mkv", ".mov", ".webm", ".avi", ".m4v", ".mts", ".m2ts", ".ts", ".mpg",
                                         ".mpeg", ".wmv", ".flv", ".3gp", ".ogv", ".mp3", ".ogg", ".oga", ".opus", ".flac",
                                         ".wav", ".m4a", ".aac", ".wma", ".png", ".jpg", ".jpeg", ".webp", ".bmp", ".gif",
                                         ".tif", ".tiff", NULL};

static void import_media(void)
{
	if (file_dialog_open())
		return;
	char dir[PATH_MAX];
	if (!config_user_dir("VIDEOS", "Videos", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	file_dialog_set_title(_("Import Media"));
	file_browse(win, P.nmedia ? P.media[P.nmedia - 1] : dir, media_exts, "video-x-generic", import_one);
}

/* ---------- files that aren't there: said when the project opens, found again with Locate File ---------- */

static char locating[PATH_MAX];   /* (the file being looked for) */

static void located(const char *path)
{
	int i = media_find(locating);
	if (i < 0 || !strcmp(path, locating))
		return;
	MediaInfo *mi = media_info(path);
	if (!mi || !mi->ok) {
		char t[700];
		snprintf(t, sizeof t, "%.400s\n\n%.250s", path, mi ? mi->err : _("There isn't enough memory."));
		ui_message(_("Movie Maker"), t);
		return;
	}
	undo_push(_("Locate File"));
	if (media_find(path) >= 0) {   /* (already in the project: the two become one) */
		free(P.media[i]);
		memmove(&P.media[i], &P.media[i + 1], sizeof *P.media * (size_t)(P.nmedia - i - 1));
		P.nmedia--;
		memset(thumb_done, 0, sizeof thumb_done);
	} else if (i < 1024)
		thumb_done[i] = 0;
	media_relink(locating, path);
	/* (the others missing, when they're in the same folder as this one now: found with it, as a folder moved
	   whole would have them) */
	const char *sl = strrchr(path, '/');
	int also = 0;
	for (int k = 0; sl && k < P.nmedia; k++) {
		if (access(P.media[k], F_OK) == 0)
			continue;
		const char *b = strrchr(P.media[k], '/');
		char cand[PATH_MAX + 256], was[PATH_MAX];
		snprintf(cand, sizeof cand, "%.*s/%s", (int)(sl - path), path, b ? b + 1 : P.media[k]);
		if (access(cand, F_OK) != 0)
			continue;
		snprintf(was, sizeof was, "%s", P.media[k]);
		media_relink(was, cand);   /* (one already in the project: the two become one, below) */
		also++;
	}
	for (int k = 0; k < P.nmedia; k++)
		for (int j = k + 1; j < P.nmedia; j++)
			if (!strcmp(P.media[k], P.media[j])) {
				free(P.media[j]);
				memmove(&P.media[j], &P.media[j + 1], sizeof *P.media * (size_t)(P.nmedia - j - 1));
				P.nmedia--, j--;
			}
	if (also)
		memset(thumb_done, 0, sizeof thumb_done);
	if (also) {
		char t[200];
		snprintf(t, sizeof t, P_("%d more file was found in the same folder.", "%d more files were found in the same folder.", also),
		         also);
		mm_status(t);
	}
	mm_changed(_("Locate File"));
	media_refill();
	media_thumbs();
	timeline_changed();
	ask_preview(timeline_cursor());
}

static void locate_file(int i)
{
	if (i < 0 || i >= P.nmedia || file_dialog_open())
		return;
	snprintf(locating, sizeof locating, "%s", P.media[i]);
	const char *base = strrchr(locating, '/');
	char t[300];
	snprintf(t, sizeof t, _("Locate \"%s\""), base ? base + 1 : locating);
	file_dialog_set_title(t);
	char dir[PATH_MAX];   /* (from the project's folder, where it's likeliest to be) */
	snprintf(dir, sizeof dir, "%s", *P.path ? P.path : getenv("HOME") ? getenv("HOME") : "/");
	file_browse(win, dir, media_exts, "video-x-generic", located);
}

enum { MM_LOCATE = 1, MM_TRIM };
static int menu_media;

static void media_menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id == MM_LOCATE)
		locate_file(menu_media);
	else if (id == MM_TRIM && menu_media < P.nmedia)
		trimmer_open(P.media[menu_media]);
}

static void media_context(Widget *w, int item, int x, int y)
{
	(void)w;
	if (panel_page != 0 || item < 0 || item >= P.nmedia)
		return;
	menu_media = item;
	int gone = access(P.media[item], F_OK) != 0;
	UiMenuItem m[] = {{.label = _("Open in Trimmer"), .id = MM_TRIM, .disabled = gone}, {.separator = 1},
	                  {.label = _("Locate File..."), .id = MM_LOCATE, .bold = gone}};
	ui_menu(win, m, 3, x, y, media_menu_chosen);
}

/* the files the project names that aren't there: said once it's open (and found ones, beside it, said too) */
static void missing_check(void *arg)
{
	(void)arg;
	char list[1200] = "";
	size_t u = 0;
	int n = 0;
	for (int i = 0; i < P.nmedia; i++)
		if (access(P.media[i], F_OK) != 0) {
			if (n < 8 && u + 8 < sizeof list)
				u += (size_t)snprintf(list + u, sizeof list - u, "%.200s\n", P.media[i]);
			n++;
		}
	if (n > 8 && u + 8 < sizeof list)
		snprintf(list + u, sizeof list - u, "...\n");
	if (!n) {
		if (project_relinked)
			mm_status(_("The project's files were found in its folder: save it to keep where they are now."));
		return;
	}
	char head[200], t[1800];
	snprintf(head, sizeof head, P_("This file of the project can't be found:", "These %d files of the project can't be found:", n),
	         n);
	snprintf(t, sizeof t, "%s\n\n%s\n%s", head, list,
	         P_("Its events stay empty until it's found. Right-click it in Project Media and choose Locate File.",
	            "Their events stay empty until they're found. Right-click each in Project Media and choose Locate File.",
	            n));
	ui_message(_("Movie Maker"), t);
}

static void media_activated(Widget *w)
{
	if (w->value >= 0 && w->value < P.nmedia)
		timeline_drop_media(P.media[w->value], -1, -1);
}

/* dragging a card onto the timeline: the pointer grabbed, dropped where it's let go */
static void media_drag(Widget *w, int xr, int yr)
{
	(void)xr, (void)yr;
	if (w->value < 0 || w->value >= P.nmedia)
		return;
	dragging_media = w->value;
	Cursor c = XCreateFontCursor(ui_display(), XC_plus);
	XGrabPointer(ui_display(), win->xwin, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, c,
	             CurrentTime);
	XFreeCursor(ui_display(), c);
}

/* ---------- the docked panels' own drawing ---------- */

static const char *const tab_names[3] = {N_("Project Media"), N_("Transitions"), N_("Media Generators")};
static const char *const trans_names[TX_COUNT] = {N_("Crossfade"), N_("Dip to Black"), N_("Wipe"), N_("Slide"), N_("Iris")};

static void draw_dock_tabs(Surface *s, int x, int y, int w, const char *const *names, int n, int active, int *tx)
{
	BFont *f = ui_font(0);
	fill(s->pm, x, y, w, DOCK_TAB, C_FACE);
	line(s->pm, x, y, x + w, y, C_SHADOW);
	int cx = x + 3;
	for (int i = 0; i < n; i++) {
		int tw = font_width(f, names[i], -1) + 14;
		if (tx)
			tx[i] = cx, tx[i + 8] = tw;
		if (i == active) {   /* (the chosen one: raised, joined to the panel above) */
			fill(s->pm, cx, y, tw, DOCK_TAB - 2, C_FACE);
			line(s->pm, cx, y, cx, y + DOCK_TAB - 3, C_HILIGHT);
			line(s->pm, cx, y + DOCK_TAB - 3, cx + tw, y + DOCK_TAB - 3, C_DKSHADOW);
			line(s->pm, cx + tw, y, cx + tw, y + DOCK_TAB - 3, C_DKSHADOW);
		} else
			line(s->pm, cx + tw, y + 4, cx + tw, y + DOCK_TAB - 5, C_SHADOW);
		font_draw(f, s, cx + 7, y + (DOCK_TAB - 2 - font_height(f)) / 2 + font_ascent(f), C_TEXT, names[i], -1);
		cx += tw + 1;
	}
}

static int tab_x[16];

static void draw_mtabs(Widget *w, Surface *s)
{
	const char *names[3] = {_(tab_names[0]), _(tab_names[1]), _(tab_names[2])};
	draw_dock_tabs(s, w->x, w->y, w->w, names, 3, panel_page, tab_x);
}

static void set_page(int p);

static int mtabs_event(Widget *w, XEvent *e)
{
	(void)w;
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 1;
	for (int i = 0; i < 3; i++)
		if (e->xbutton.x >= tab_x[i] && e->xbutton.x < tab_x[i] + tab_x[i + 8])
			set_page(i);
	return 1;
}

static void draw_mbar(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	BFont *f = ui_font(0);
	if (panel_page == 0) {
		Picture p = icons_lookup("document-open", 16);
		if (p)
			icons_draw(s, p, w->x + 5, w->y + 5, 16);
		font_draw(f, s, w->x + 26, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), C_TEXT, _("Import Media..."), -1);
	} else
		font_draw(f, s, w->x + 6, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), C_TEXT,
		          panel_page == 1 ? _("Double-click a transition to use it where the selected events overlap.")
		                          : _("Double-click to add at the cursor."),
		          -1);
}

static int mbar_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1 && panel_page == 0 &&
	    e->xbutton.x < w->x + 26 + font_width(ui_font(0), _("Import Media..."), -1) + 6)
		import_media();
	return 1;
}

/* the Transitions tab's pictures: each transition halfway through, from a blue picture to an orange one (drawn
   once, 96 square, the picture 16:9 in its middle) */
static void tx_thumbs(void)
{
	static int done;
	if (done)
		return;
	done = 1;
	enum { W = 96, H = 54, OY = (96 - 54) / 2 };
	uint32_t a[W * H], b[W * H];
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {   /* (A: a blue sky over a hill; B: an orange evening with a sun) */
			double u = (double)y / H;
			int hill = y > H * 0.62 + 6 * sin(x * 0.07);
			uint32_t ca = hill ? 0x2a6a3a : (uint32_t)(40 + 60 * u) << 16 | (uint32_t)(90 + 60 * u) << 8 | (uint32_t)(170 + 50 * u);
			double dx = x - W * 0.68, dy = y - H * 0.42;
			int sun = dx * dx + dy * dy < 90;
			uint32_t cb = sun ? 0xfff0b0 : (uint32_t)(250 - 40 * u) << 16 | (uint32_t)(150 - 70 * u) << 8 | (uint32_t)(60 - 30 * u);
			a[y * W + x] = ca | 0xff000000u, b[y * W + x] = cb | 0xff000000u;
		}
	for (int k = 0; k < TX_COUNT; k++) {
		uint32_t sq[96 * 96] = {0};
		double q = k == TX_DIP ? 0.3 : 0.5;
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				uint32_t pa = a[y * W + x], pb = b[y * W + x], p = pa;
				switch (k) {
				case TX_CROSSFADE: {
					uint32_t r = ((pa >> 16 & 255) + (pb >> 16 & 255)) / 2, g = ((pa >> 8 & 255) + (pb >> 8 & 255)) / 2;
					p = 0xff000000u | r << 16 | g << 8 | ((pa & 255) + (pb & 255)) / 2;
					break;
				}
				case TX_DIP:   /* (on its way to black) */
					p = 0xff000000u | ((pa >> 16 & 255) * 2 / 5) << 16 | ((pa >> 8 & 255) * 2 / 5) << 8 | (pa & 255) * 2 / 5;
					break;
				case TX_WIPE:
					p = x < W * q ? pb : pa;
					break;
				case TX_SLIDE: {   /* (B coming in from the right, over A) */
					int sx = x - (int)(W * (1 - q));
					p = sx >= 0 ? b[y * W + sx] : pa;
					break;
				}
				default: {   /* (the iris: B in a circle growing from the middle) */
					double dx = x + 0.5 - W / 2.0, dy = y + 0.5 - H / 2.0;
					p = dx * dx + dy * dy < 22 * 22 ? pb : pa;
				}
				}
				sq[(OY + y) * 96 + x] = p;
			}
		char name[24];
		snprintf(name, sizeof name, "#thumb/tx/%d", k);
		icons_register(name, 96, sq, 96, 96);
	}
}

static void set_page(int p)
{
	panel_page = p;
	if (p == 0) {
		ui_set_items(mlist, NULL, 0);
		mlist->view = UI_VIEW_THUMBS;
		media_refill();
	} else if (p == 1) {
		const char *items[TX_COUNT], *icons[TX_COUNT];
		static char names[TX_COUNT][24];
		tx_thumbs();
		for (int i = 0; i < TX_COUNT; i++) {
			snprintf(names[i], sizeof names[i], "#thumb/tx/%d", i);
			items[i] = _(trans_names[i]), icons[i] = names[i];
		}
		mlist->view = UI_VIEW_THUMBS;
		ui_set_items(mlist, items, TX_COUNT);
		ui_set_item_icons(mlist, icons, TX_COUNT);
	} else {
		const char *items[2] = {_("Title"), _("Solid Color")}, *icons[2] = {"font-x-generic", "applications-graphics"};
		mlist->view = UI_VIEW_ICONS;
		ui_set_items(mlist, items, 2);
		ui_set_item_icons(mlist, icons, 2);
	}
	mlist->value = -1;
	mlist->scroll = 0;
	ui_redraw(win);
}

static void list_activated(Widget *w)
{
	if (panel_page == 0) {
		media_activated(w);
		return;
	}
	if (w->value < 0)
		return;
	if (panel_page == 1) {   /* (the selected events: this transition where they come in over another) */
		if (!timeline_has_selection()) {
			mm_status(_("Select the events first."));
			return;
		}
		undo_push(_("Transition"));
		for (int i = 0; i < P.ntr; i++)
			for (int k = 0; k < P.tr[i].nev; k++)
				if (P.tr[i].ev[k].selected)
					P.tr[i].ev[k].trans = (TransKind)w->value;
		mm_changed(_("Transition"));
		return;
	}
	/* (a generator: at the cursor, on a video track free there) */
	double at = frame_snap(timeline_cursor());
	if (w->value == 0) {
		title_dialog(win, -1, at, 0);   /* (its track found once its length is known) */
		return;
	}
	undo_push(_("Solid Color"));
	int vt = timeline_overlay_track(at, at + 5);
	Event e = {.kind = EV_COLOR, .start = frame_snap(timeline_cursor()), .length = 5, .level = 1, .color = 0x000000, .selected = 1};
	event_add(vt, &e);
	mm_changed(_("Solid Color"));
}

/* ---------- the preview ---------- */

static void draw_prev(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	BFont *f = ui_font(0);
	font_draw(f, s, w->x + 6, w->y + (PANEL_BAR - font_height(f)) / 2 + font_ascent(f), C_TEXT, _("Video Preview"), -1);
	int ax = w->x + 3, ay = w->y + PANEL_BAR, aw = w->w - 6, ah = w->h - PANEL_BAR - TRANSPORT_H - 40 - DOCK_TAB;
	fill(s->pm, ax, ay, aw, ah, (RGB){0, 0, 0});
	bevel(s->pm, ax - 1, ay - 1, aw + 2, ah + 2, BEVEL_THIN_IN);
	int pw = 0, ph = 0;
	double pt;
	const uint32_t *px = preview_pixels(&pw, &ph, &pt);
	if (px && pw <= aw && ph <= ah) {
		draw_upright_begin(s, ax + (aw - pw) / 2, ay + (ah - ph) / 2, pw, ph);
		mm_put(s, px, pw, pw, ph, ax + (aw - pw) / 2, ay + (ah - ph) / 2);
		draw_upright(s, ax + (aw - pw) / 2, ay + (ah - ph) / 2, pw, ph);   /* (the frame the right way round) */
	}
	/* (the details under it, as Vegas's) */
	char l1[160], l2[160], fps[32], fr[32];
	i18n_number(fps, (int)sizeof fps, project_fps(), 3);
	snprintf(l1, sizeof l1, _("Project: %dx%d, %sp"), P.w, P.h, fps);
	snprintf(fr, sizeof fr, "%lld", (long long)floor(timeline_cursor() * project_fps() + 1e-6));
	snprintf(l2, sizeof l2, _("Frame: %s"), fr);
	int iy = ay + ah + TRANSPORT_H + 4;
	font_draw(f, s, w->x + 8, iy + font_ascent(f), C_TEXT, l1, -1);
	font_draw(f, s, w->x + w->w / 2 + 10, iy + font_ascent(f), C_TEXT, l2, -1);
	char l3[160];
	snprintf(l3, sizeof l3, _("Preview: %dx%d"), pw > 0 && px ? pw : 0, ph > 0 && px ? ph : 0);
	font_draw(f, s, w->x + 8, iy + 16 + font_ascent(f), C_TEXT, l3, -1);
	const char *names[2] = {_("Video Preview"), NULL};
	draw_dock_tabs(s, w->x, w->y + w->h - DOCK_TAB, w->w, names, 1, 0, NULL);
}

static void frame_ready(void)
{
	ui_damage(prev);
}

/* ---------- the master's meters ---------- */

static void draw_master(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	BFont *f = ui_font(0);
	font_draw(f, s, w->x + 6, w->y + (PANEL_BAR - font_height(f)) / 2 + font_ascent(f), C_TEXT, _("Master"), -1);
	int top = w->y + PANEL_BAR + 4, bot = w->y + w->h - DOCK_TAB - 22, mh = bot - top;
	static const int marks[] = {0, -3, -6, -9, -12, -18, -24, -36, -48};
	for (int c = 0; c < 2; c++) {
		int x = w->x + 14 + c * 14;
		fill(s->pm, x, top, 10, mh, (RGB){32, 32, 32});
		bevel(s->pm, x - 1, top - 1, 12, mh + 2, BEVEL_THIN_IN);
		double db = meter[c] > 0.00001 ? 20 * log10(meter[c]) : -60;
		double frac = (db + 54) / 54;
		frac = frac < 0 ? 0 : frac > 1 ? 1 : frac;
		int lit = (int)(frac * mh);
		for (int y = 0; y < lit; y++) {   /* (green, then yellow near the top, red at it) */
			double u = (double)y / mh;
			RGB col = u > 0.94 ? (RGB){230, 0, 0} : u > 0.8 ? (RGB){230, 230, 0} : (RGB){0, 200, 0};
			fill(s->pm, x + 1, bot - 1 - y, 8, 1, col);
		}
		double hdb = meter_hold[c] > 0.00001 ? 20 * log10(meter_hold[c]) : -60;
		double hf = (hdb + 54) / 54;
		if (hf > 0)
			fill(s->pm, x + 1, bot - 1 - (int)(fmin(hf, 1) * mh), 8, 1, (RGB){255, 255, 255});
		char v[16];
		if (hdb <= -59)
			snprintf(v, sizeof v, "-Inf");
		else
			i18n_number(v, (int)sizeof v, hdb, 1);
		font_draw(f, s, x - 6 + c * 6, bot + 4 + font_ascent(f), C_TEXT, v, -1);
	}
	for (size_t i = 0; i < sizeof marks / sizeof *marks; i++) {
		int y = bot - (int)((marks[i] + 54) / 54.0 * mh);
		char m[8];
		snprintf(m, sizeof m, "%d", marks[i]);
		font_draw(f, s, w->x + 46, y - font_height(f) / 2 + font_ascent(f), C_TEXT, m, -1);
	}
	const char *names[2] = {_("Master"), NULL};
	draw_dock_tabs(s, w->x, w->y + w->h - DOCK_TAB, w->w, names, 1, 0, NULL);
}

static void meter_tick(void *arg)
{
	(void)arg;
	float pk[2];
	play_peaks(pk);
	for (int c = 0; c < 2; c++) {
		meter[c] = pk[c] > meter[c] * 0.82f ? pk[c] : meter[c] * 0.82f;   /* (falling back gently) */
		meter_hold[c] = pk[c] > meter_hold[c] ? pk[c] : meter_hold[c];
	}
	if (play_running())
		ui_timer(50, meter_tick, NULL);
	else
		meter[0] = meter[1] = 0;
	ui_damage(master);
}

/* ---------- the toolbar ---------- */

enum { B_NEW, B_OPEN, B_SAVE, B_RENDER, B_PROPS, B_CUT, B_COPY, B_PASTE, B_UNDO, B_REDO, B_IMPORT, NB };
static const char *const b_icons[NB] = {"document-new", "document-open", "document-save", "media-record", "document-properties",
                                        "edit-cut", "edit-copy", "edit-paste", "edit-undo", "edit-redo", "list-add"};
static const char *const b_tips[NB] = {N_("New"), N_("Open"), N_("Save"), N_("Render As"), N_("Project Properties"), N_("Cut"),
                                       N_("Copy"), N_("Paste"), N_("Undo"), N_("Redo"), N_("Import Media")};
static int b_x[NB], b_hover = -1, b_pressed = -1;

static void draw_band(Widget *w, Surface *s)
{
	band_draw(s, w->x, w->y, w->w, w->h);
	int x = w->x + 4, by = w->y + (BAND_H - 1 - BAND_BTN_H) / 2;
	for (int i = 0; i < NB; i++) {
		if (i == B_CUT || i == B_UNDO || i == B_IMPORT) {
			band_sep(s->pm, x + 2, by + 4, BAND_BTN_H - 8);
			x += 8;
		}
		b_x[i] = x;
		if (b_hover == i || b_pressed == i)
			band_button(s, x, by, 28, BAND_BTN_H, b_pressed == i && b_hover == i);
		Picture p = icons_lookup(b_icons[i], 16);
		if (p)
			icons_draw(s, p, x + 6, by + (BAND_BTN_H - 16) / 2, 16);
		x += 29;
	}
}

static void command(int id);

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVE_AS, M_IMPORT, M_RENDER, M_PROPS, M_QUIT, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE,
       M_DELETE, M_SELALL, M_SPLIT, M_FADE_IN, M_FADE_OUT, M_ZOOM_IN, M_ZOOM_OUT, M_WAVE_FIT, M_VTRACK, M_ATRACK, M_MARKER, M_TITLE,
       M_COLOR, M_PLAY, M_HW_DECODE, M_ABOUT, M_TRIMMER,
       M_TRIM_START, M_TRIM_END, M_GROUP, M_UNGROUP, M_LOOP, M_SNAP };

static int hw_decode = 1;   /* (the graphics card decoding the files, when it can: moviemaker.conf's [options]) */

static int band_at(int x)
{
	for (int i = 0; i < NB; i++)
		if (x >= b_x[i] && x < b_x[i] + 28)
			return i;
	return -1;
}

static int band_event(Widget *w, XEvent *e)
{
	(void)w;
	static const int cmd[NB] = {M_NEW, M_OPEN, M_SAVE, M_RENDER, M_PROPS, M_CUT, M_COPY, M_PASTE, M_UNDO, M_REDO, M_IMPORT};
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		b_pressed = band_at(e->xbutton.x);
		ui_damage(band);
	} else if (e->type == MotionNotify || (e->type == LeaveNotify && b_hover >= 0)) {
		int h = e->type == MotionNotify ? band_at(e->xmotion.x) : -1;
		if (h != b_hover) {
			b_hover = h;
			ui_damage(band);
			mm_status(h >= 0 ? _(b_tips[h]) : NULL);
		}
	} else if (e->type == ButtonRelease) {
		int h = band_at(e->xbutton.x), was = b_pressed;
		b_pressed = -1;
		ui_damage(band);
		if (h >= 0 && h == was)
			command(cmd[h]);
	}
	return 1;
}

/* ---------- the menus ---------- */

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	command(id);
}

static void menubar_clicked(Widget *w)
{
	char u[96], r[96];
	snprintf(u, sizeof u, undo_name() ? _("Undo %s\tCtrl+Z") : _("Undo\tCtrl+Z"), undo_name() ? undo_name() : "");
	snprintf(r, sizeof r, redo_name() ? _("Redo %s\tCtrl+Y") : _("Redo\tCtrl+Y"), redo_name() ? redo_name() : "");
	int sel = timeline_has_selection();
	switch (w->value) {
	case 0: {
		UiMenuItem m[] = {{.label = _("New\tCtrl+N"), .id = M_NEW}, {.label = _("Open...\tCtrl+O"), .id = M_OPEN},
		                  {.label = _("Save\tCtrl+S"), .id = M_SAVE}, {.label = _("Save As...\tCtrl+Shift+S"), .id = M_SAVE_AS}, {.separator = 1},
		                  {.label = _("Import Media...\tCtrl+I"), .id = M_IMPORT}, {.label = _("Render As...\tCtrl+R"), .id = M_RENDER},
		                  {.separator = 1}, {.label = _("Properties...\tAlt+Enter"), .id = M_PROPS}, {.separator = 1},
		                  {.label = _("Exit"), .id = M_QUIT}};
		ui_menubar_open(w, m, (int)(sizeof m / sizeof *m), menu_chosen);
		break;
	}
	case 1: {
		UiMenuItem m[] = {{.label = u, .id = M_UNDO, .disabled = !undo_name()}, {.label = r, .id = M_REDO, .disabled = !redo_name()},
		                  {.separator = 1}, {.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !sel},
		                  {.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !sel}, {.label = _("Paste\tCtrl+V"), .id = M_PASTE},
		                  {.label = _("Delete\tDel"), .id = M_DELETE, .disabled = !sel}, {.separator = 1},
		                  {.label = _("Select All\tCtrl+A"), .id = M_SELALL}, {.label = _("Split\tS"), .id = M_SPLIT},
		                  {.label = _("Trim Start\tAlt+["), .id = M_TRIM_START, .disabled = !sel}, {.label = _("Trim End\tAlt+]"), .id = M_TRIM_END, .disabled = !sel},
		                  {.separator = 1}, {.label = _("Group\tG"), .id = M_GROUP, .disabled = !timeline_can_group(1)},
		                  {.label = _("Ungroup\tU"), .id = M_UNGROUP, .disabled = !timeline_can_group(0)},
		                  {.separator = 1}, {.label = _("Fade In (1 Second)"), .id = M_FADE_IN, .disabled = !sel},
		                  {.label = _("Fade Out (1 Second)"), .id = M_FADE_OUT, .disabled = !sel}};
		ui_menubar_open(w, m, (int)(sizeof m / sizeof *m), menu_chosen);
		break;
	}
	case 2: {
		int one = panel_page == 0 && mlist->value >= 0 && mlist->value < P.nmedia;   /* (a file chosen in Project Media) */
		UiMenuItem m[] = {{.label = _("Zoom In\tUp"), .id = M_ZOOM_IN}, {.label = _("Zoom Out\tDown"), .id = M_ZOOM_OUT},
		                  {.separator = 1}, {.label = _("Fit Waveforms"), .id = M_WAVE_FIT, .checked = timeline_wave_fit()},
		                  {.separator = 1}, {.label = _("Trimmer"), .id = M_TRIMMER, .disabled = !one}};
		ui_menubar_open(w, m, (int)(sizeof m / sizeof *m), menu_chosen);
		break;
	}
	case 3: {
		UiMenuItem m[] = {{.label = _("Video Track\tCtrl+Shift+Q"), .id = M_VTRACK}, {.label = _("Audio Track\tCtrl+Q"), .id = M_ATRACK},
		                  {.separator = 1}, {.label = _("Marker\tM"), .id = M_MARKER}, {.separator = 1},
		                  {.label = _("Title..."), .id = M_TITLE}, {.label = _("Solid Color"), .id = M_COLOR}};
		ui_menubar_open(w, m, (int)(sizeof m / sizeof *m), menu_chosen);
		break;
	}
	case 4: {
		UiMenuItem m[] = {{.label = play_running() ? _("Stop\tSpace") : _("Play\tSpace"), .id = M_PLAY},
		                  {.label = _("Loop Playback\tQ"), .id = M_LOOP, .checked = timeline_looping()}, {.separator = 1},
		                  {.label = _("Enable Snapping\tF8"), .id = M_SNAP, .checked = timeline_snapping()},
		                  {.label = _("Use Hardware Decoding"), .id = M_HW_DECODE, .checked = hw_decode}};
		ui_menubar_open(w, m, (int)(sizeof m / sizeof *m), menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Movie Maker"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
	}
}

/* ---------- files ---------- */

static void (*after_ask)(void);

static void save_as(void);

static void saved_then(const char *path, int type)
{
	(void)type;
	char err[256];
	if (project_save(path, err, sizeof err)) {
		char t[700];
		snprintf(t, sizeof t, "%.400s\n\n%.250s", path, err);
		ui_message(_("Movie Maker"), t);
		after_ask = NULL;
		return;
	}
	title();
	if (after_ask) {
		void (*f)(void) = after_ask;
		after_ask = NULL;
		f();
	}
}

static void save_as(void)
{
	if (file_dialog_open())
		return;
	char dir[PATH_MAX];
	if (*P.path)
		snprintf(dir, sizeof dir, "%s", P.path);
	else if (!config_user_dir("VIDEOS", "Videos", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	const char *types[1] = {_("Movie Maker Project (*.dpv)")}, *exts[1] = {".dpv"};
	const char *name = *P.path ? (strrchr(P.path, '/') ? strrchr(P.path, '/') + 1 : P.path) : _("Untitled.dpv");
	file_save_as(win, dir, name, types, exts, 1, 0, saved_then);
}

static void save(void)
{
	if (*P.path)
		saved_then(P.path, 0);
	else
		save_as();
}

static UiWindow *ask_win;

static void ask_gone(UiWindow *uw)   /* (its own close button, or Escape: as Cancel) */
{
	(void)uw;
	ask_win = NULL;
	after_ask = NULL;
}

static void ask_cancel(Widget *w)
{
	ui_close(w->win);
}

static void ask_save(Widget *w)
{
	void (*f)(void) = after_ask;
	ui_close(w->win);
	after_ask = f;
	save();   /* (after_ask runs once it's saved) */
}

static void ask_dont(Widget *w)
{
	void (*f)(void) = after_ask;
	ui_close(w->win);
	f();
}

/* changes not saved: asked about first (Save, Don't Save, or Cancel: nothing's done), then f */
static void ask_save_then(void (*f)(void))
{
	if (!P.modified) {
		f();
		return;
	}
	if (ask_win) {   /* (one question at a time) */
		XRaiseWindow(ui_display(), ask_win->xwin);
		return;
	}
	char t[600];
	snprintf(t, sizeof t, _("Save the changes to %s?"), *P.path ? P.path : _("Untitled"));
	static const struct { const char *label; void (*clicked)(Widget *w); } b[3] = {
	    {N_("Save"), ask_save}, {N_("Don't Save"), ask_dont}, {N_("Cancel"), ask_cancel}};
	int bw = 75, tw = ui_text_w(t, 0);
	for (int i = 0; i < 3; i++)
		bw = ui_text_w(_(b[i].label), 0) + 18 > bw ? ui_text_w(_(b[i].label), 0) + 18 : bw;
	int W = (tw < 400 ? tw : 400) + 80, lines = ui_text_lines(t, 400, 0), th = lines * 14 < 32 ? 32 : lines * 14;
	W = W < 3 * bw + 32 ? 3 * bw + 32 : W;
	ask_win = ui_window(_("Movie Maker"), W, 14 + th + 14 + 23 + 12, 1);
	if (!ask_win)
		return;
	ask_win->on_destroy = ask_gone;
	after_ask = f;
	sound_event("question");
	Widget *ic = ui_add(ask_win, UI_ICON, 14, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-question");
	ui_add(ask_win, UI_LABEL, 58, 18, W - 70, th, t);
	int x = (W - 3 * bw - 12) / 2;
	for (int i = 0; i < 3; i++, x += bw + 6) {
		Widget *w = ui_add(ask_win, UI_BUTTON, x, 14 + th + 14, bw, 23, _(b[i].label));
		w->on_change = b[i].clicked;
		w->is_default = i == 0, w->is_cancel = i == 2;
	}
	XSetTransientForHint(ui_display(), ask_win->xwin, win->xwin);
	ui_show(ask_win);
}

static void project_reset_view(void)
{
	trimmer_close();
	memset(thumb_done, 0, sizeof thumb_done);
	set_page(panel_page);
	timeline_set_cursor(0, 1);
	mm_changed(NULL);
	title();
}

static void do_new(void)
{
	play_stop();
	project_new();
	project_reset_view();
	P.modified = 0;
	title();
}

static void opened(const char *path)
{
	play_stop();
	char err[256];
	if (project_load(path, err, sizeof err)) {
		char t[700];
		snprintf(t, sizeof t, "%.400s\n\n%.250s", path, err);
		ui_message(_("Movie Maker"), t);
		return;
	}
	project_reset_view();
	P.modified = project_relinked > 0;   /* (found somewhere else: saving keeps where) */
	title();
	ui_timer(300, missing_check, NULL);   /* (once the window's up) */
}

static void do_open(void)
{
	if (file_dialog_open())
		return;
	static const char *const exts[] = {".dpv", NULL};
	char dir[PATH_MAX];
	if (!config_user_dir("VIDEOS", "Videos", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	file_browse(win, *P.path ? P.path : dir, exts, "video-x-generic", opened);
}

static void quit_now(void) { ui_quit(); }

static void closed(UiWindow *uw)
{
	(void)uw;
	ask_save_then(quit_now);
}

/* ---------- commands ---------- */

void mm_changed(const char *what)
{
	(void)what;
	play_project_changed();
	timeline_changed();
	if (prev)
		ask_preview(timeline_cursor());
	title();
	trimmer_check();
}

static void cursor_moved(double t)
{
	if (!play_running())
		ask_preview(t);
	ui_damage(prev);
}

static void play_pos(double t)
{
	static int was;
	if (play_running() != was) {   /* (Play lit, or not, under the preview) */
		was = play_running();
		ui_damage(tbar);
	}
	timeline_set_cursor(t, 1);
	int w, h;
	preview_size(&w, &h);
	preview_request(frame_snap(t), w, h);
}

static void timeline_edited(void)
{
	mm_changed(NULL);
}

void mm_play(int on)
{
	if (!on) {
		play_stop();
		ask_preview(timeline_cursor());
	} else {
		trimmer_stop();
		play_start(timeline_cursor(), timeline_looping());
		if (play_sound_error())   /* (playing on, silent: said why, in the status bar) */
			mm_status(play_sound_error());
		meter_hold[0] = meter_hold[1] = 0;
		ui_timer_cancel(meter_tick, NULL);
		ui_timer(50, meter_tick, NULL);
	}
	ui_damage(tlw);
	ui_damage(tbar);
}

static void toggle_play(void)
{
	mm_play(!play_running());
}

/* ---------- options ---------- */

int mm_hw_decoding(void)
{
	return hw_decode;
}

static void hw_decode_load(void)
{
	char cfg[1024];
	config_path(cfg, sizeof cfg, "moviemaker.conf");
	Config *c = config_load(cfg);
	hw_decode = config_bool(c, "options", "hw_decode", 1);
	config_free(c);
	play_set_hw_decode(hw_decode);
}

static void hw_decode_toggle(void)
{
	hw_decode = !hw_decode;
	play_set_hw_decode(hw_decode);
	char cfg[1024];
	config_path(cfg, sizeof cfg, "moviemaker.conf");
	Config *c = config_load(cfg);
	config_set_bool(c, "options", "hw_decode", hw_decode);
	config_save(c, cfg);
	config_free(c);
}

static void about(void)
{
	ui_message(_("About Movie Maker"), _("Deskpad Movie Maker\n\nA video editor: tracks of video, titles and sound, "
	                                     "rendered to MP4, WebM and other formats through FFmpeg."));
}

static void command(int id)
{
	switch (id) {
	case M_NEW: ask_save_then(do_new); break;
	case M_OPEN: ask_save_then(do_open); break;
	case M_SAVE: case M_SAVE_AS:
		after_ask = NULL;   /* (a Save As given up on the way out: this one only saves) */
		if (id == M_SAVE)
			save();
		else
			save_as();
		break;
	case M_IMPORT: import_media(); break;
	case M_RENDER: play_stop(); export_dialog(win); break;
	case M_PROPS: project_props_dialog(win); break;
	case M_QUIT: closed(win); break;
	case M_UNDO: case M_REDO:
		if (id == M_UNDO ? undo() : redo()) {
			memset(thumb_done, 0, sizeof thumb_done);   /* (the files may be others now) */
			media_refill();
			media_thumbs();
			mm_changed(NULL);
		}
		break;
	case M_CUT: timeline_copy(1); break;
	case M_COPY: timeline_copy(0); break;
	case M_PASTE: timeline_paste(); break;
	case M_DELETE: timeline_delete(); break;
	case M_SELALL: timeline_select_all(); break;
	case M_SPLIT: timeline_split(); break;
	case M_TRIM_START: case M_TRIM_END: timeline_trim(id == M_TRIM_END); break;
	case M_GROUP: case M_UNGROUP: timeline_group(id == M_GROUP); break;
	case M_LOOP: case M_SNAP: timeline_toggle(id == M_SNAP); break;
	case M_FADE_IN: timeline_fade(0, 1); break;
	case M_FADE_OUT: timeline_fade(1, 1); break;
	case M_ZOOM_IN: timeline_zoom(1.25); break;
	case M_ZOOM_OUT: timeline_zoom(0.8); break;
	case M_WAVE_FIT: {   /* (kept for next time) */
		timeline_set_wave_fit(!timeline_wave_fit());
		char cfg[PATH_MAX];
		config_path(cfg, sizeof cfg, "moviemaker.conf");
		Config *c = config_load(cfg);
		config_set_bool(c, "view", "fit_waveforms", timeline_wave_fit());
		config_save(c, cfg);
		config_free(c);
		break;
	}
	case M_VTRACK: case M_ATRACK:
		undo_push(id == M_VTRACK ? _("Insert Video Track") : _("Insert Audio Track"));
		track_add(id == M_VTRACK ? TR_VIDEO : TR_AUDIO, -1);
		mm_changed(NULL);
		break;
	case M_MARKER: timeline_key(XK_m, 0); break;
	case M_TITLE: case M_COLOR:
		set_page(2);
		mlist->value = id == M_TITLE ? 0 : 1;
		list_activated(mlist);
		break;
	case M_PLAY: toggle_play(); break;
	case M_HW_DECODE: hw_decode_toggle(); break;
	case M_ABOUT: about(); break;
	case M_TRIMMER:
		if (panel_page == 0 && mlist->value >= 0 && mlist->value < P.nmedia)
			trimmer_open(P.media[mlist->value]);
		break;
	}
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int ctrl = state & ControlMask, shift = state & ShiftMask, alt = state & Mod1Mask;
	if (win->focus && win->focus->type == UI_EDIT)
		return 0;
	if (ctrl) {
		switch (sym) {
		case XK_n: case XK_N: command(M_NEW); return 1;
		case XK_o: case XK_O: command(M_OPEN); return 1;
		case XK_s: case XK_S: command(shift ? M_SAVE_AS : M_SAVE); return 1;
		case XK_i: case XK_I: command(M_IMPORT); return 1;
		case XK_r: case XK_R: command(M_RENDER); return 1;
		case XK_z: case XK_Z: command(shift ? M_REDO : M_UNDO); return 1;
		case XK_y: case XK_Y: command(M_REDO); return 1;
		case XK_x: case XK_X: command(M_CUT); return 1;
		case XK_c: case XK_C: command(M_COPY); return 1;
		case XK_v: case XK_V: command(M_PASTE); return 1;
		case XK_a: case XK_A: command(M_SELALL); return 1;
		case XK_q: case XK_Q: command(shift ? M_VTRACK : M_ATRACK); return 1;
		case XK_Left: case XK_Right: return alt && timeline_key(sym, state);   /* (wherever the keyboard is) */
		}
		return 0;
	}
	if (alt && (sym == XK_Return || sym == XK_KP_Enter)) {
		command(M_PROPS);
		return 1;
	}
	if (sym == XK_space) {
		toggle_play();
		return 1;
	}
	if (sym == XK_Escape)   /* (not a dialog: Escape doesn't close it) */
		return 1;
	if (win->focus == mlist && (sym == XK_Up || sym == XK_Down || sym == XK_Left || sym == XK_Right || sym == XK_Return))
		return 0;   /* (the list's own keys) */
	return timeline_key(sym, state);
}

int mm_shortcut(KeySym sym, unsigned state)
{
	return (state & (ControlMask | Mod1Mask)) && on_key(win, sym, state);
}

/* ---------- the status bar ---------- */

static void draw_status(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 3, BEVEL_THIN_IN);
	BFont *f = ui_font(0);
	draw_clip(s, w->x + 4, w->y, w->w - 8, w->h);
	font_draw(f, s, w->x + 6, w->y + 2 + (w->h - 3 - font_height(f)) / 2 + font_ascent(f), C_TEXT,
	          *status_text ? status_text : _("Ready"), -1);
	draw_unclip(s);
}

/* ---------- laying it out ---------- */

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	band->x = 0, band->y = MENU_H, band->w = W, band->h = BAND_H;
	status->x = 0, status->y = H - STATUS_H, status->w = W, status->h = STATUS_H;
	int y0 = MENU_H + BAND_H + 3, y1 = H - STATUS_H - 2;
	int th = (y1 - y0) * 48 / 100;
	th = th < 230 ? 230 : th;
	int top_h = y1 - y0 - th - 3;
	top_h = top_h < 120 ? 120 : top_h;
	th = y1 - y0 - top_h - 3;
	int pw = W * 36 / 100;
	pw = pw < 300 ? 300 : pw;
	int mx = 3, mw = W - 6 - pw - 3 - MASTER_W - 3;
	mbar->x = mx, mbar->y = y0, mbar->w = mw, mbar->h = PANEL_BAR;
	mlist->x = mx + 3, mlist->y = y0 + PANEL_BAR, mlist->w = mw - 6, mlist->h = top_h - PANEL_BAR - DOCK_TAB - 3;
	mtabs->x = mx, mtabs->y = y0 + top_h - DOCK_TAB, mtabs->w = mw, mtabs->h = DOCK_TAB;
	prev->x = mx + mw + 3, prev->y = y0, prev->w = pw, prev->h = top_h;
	tbar->x = prev->x + 3, tbar->w = pw - 6, tbar->h = TRANSPORT_H - 2;
	tbar->y = y0 + top_h - DOCK_TAB - 40 - TRANSPORT_H + 1;
	master->x = prev->x + pw + 3, master->y = y0, master->w = MASTER_W, master->h = top_h;
	timeline_layout(3, y0 + top_h + 3, W - 6, th);
	ui_redraw(uw);
	if (prev->w > 0)
		ask_preview(timeline_cursor());
}

/* ---------- X events the toolkit doesn't take: a card dragged, the pointer over the timeline ---------- */

static int hook(XEvent *e)
{
	if (dragging_media >= 0 && (e->type == MotionNotify || e->type == ButtonRelease)) {
		if (e->type == ButtonRelease) {
			XUngrabPointer(ui_display(), CurrentTime);
			int x = e->xbutton.x, y = e->xbutton.y, m = dragging_media;
			if (win->buf.mirror)   /* (the timeline keeps its left to right in a window laid out right to left) */
				x = 2 * tlw->x + tlw->w - 1 - x;
			dragging_media = -1;
			if (x >= tlw->x + 250 && x < tlw->x + tlw->w && y >= tlw->y + 32 && y < tlw->y + tlw->h - 16 && m < P.nmedia)
				timeline_drop_media(P.media[m], x, y);
		}
		return 1;
	}
	return timeline_hover(e);
}

int main(int argc, char **argv)
{
	setlocale(LC_ALL, "");
	i18n_init();
	av_log_set_level(AV_LOG_ERROR);   /* (FFmpeg's warnings aren't the user's business) */
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels) */
	ui_set_class("deskpad-moviemaker");
	if (ui_init())
		return 1;
	project_new();
	win = ui_window(_("Movie Maker"), 1260, 780, 0);
	ui_main_window(win);
	ui_window_icon_named(win, "deskpad-moviemaker");
	win->on_close = closed;
	win->on_resize = layout;
	win->on_key = on_key;
	win->alt_keys = "lms";   /* (the timeline's S, M and L, which it takes with Alt too: no access key is given them) */
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Insert"), _("Options"), _("Help")};
	ui_set_items(menubar, menus, 6);
	menubar->on_change = menubar_clicked;
	band = ui_add(win, UI_CUSTOM, 0, 0, 10, BAND_H, "");
	band->draw = draw_band, band->event = band_event;
	mbar = ui_add(win, UI_CUSTOM, 0, 0, 10, PANEL_BAR, "");
	mbar->draw = draw_mbar, mbar->event = mbar_event;
	mlist = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	mlist->view = UI_VIEW_THUMBS;
	mlist->value = -1;
	mlist->on_activate = list_activated;
	mlist->on_drag = media_drag;
	mlist->on_context = media_context;
	mtabs = ui_add(win, UI_CUSTOM, 0, 0, 10, DOCK_TAB, "");
	mtabs->draw = draw_mtabs, mtabs->event = mtabs_event;
	prev = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	prev->draw = draw_prev;
	master = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	master->draw = draw_master;
	tlw = timeline_new(win);
	tbar = transport_new(win);   /* (after the preview: drawn over its foot) */
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, STATUS_H, "");
	status->draw = draw_status;
	timeline_on_cursor(cursor_moved);
	timeline_on_edit(timeline_edited);
	ui_event_hook(hook);
	cache_init(cache_changed);
	{   /* (View > Fit Waveforms, as it was left) */
		char cfg[PATH_MAX];
		config_path(cfg, sizeof cfg, "moviemaker.conf");
		Config *c = config_load(cfg);
		timeline_set_wave_fit(config_bool(c, "view", "fit_waveforms", 1));
		config_free(c);
	}
	hw_decode_load();   /* (before the preview's thread starts) */
	play_init(frame_ready, play_pos);
	for (int i = 1; i < argc; i++) {   /* (a project, or files to import) */
		size_t n = strlen(argv[i]);
		char real[PATH_MAX];
		const char *path = realpath(argv[i], real) ? real : argv[i];
		if (n > 4 && !strcasecmp(argv[i] + n - 4, ".dpv"))
			opened(path);
		else
			import_one(path);
	}
	P.modified = project_relinked > 0 && *P.path;
	layout(win);
	ui_show(win);
	set_page(0);
	mm_changed(NULL);
	ui_run();
	export_free();
	trimmer_free();
	play_free();
	cache_free();
	titles_free();
	project_free();
	return 0;
}
