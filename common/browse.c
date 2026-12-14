/* Open, Save As, and Browse for Folder: a full Windows 2000-style file dialog shared by Deskpad's programs
 * and the XDG Desktop Portal. Features a Places Bar (Desktop, My Documents, Home, Downloads, Pictures, Music,
 * My Computer), navigation history (Back/Forward/Up), New Folder with inline rename, Refresh, View switcher
 * (Large Icons, Small Icons, List, Details with sortable Name/Size/Type/Date columns), Show Hidden Files,
 * right-click context menu (Open, New Folder, Rename, Delete to Trash), keyboard shortcuts, and resizable layout. */
#define _GNU_SOURCE
#include "browse.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "icons.h"
#include "ui.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define COMPUTER_DIR "::computer"
#define MAX_PLACES 8
#define MAX_HIST 64
#define MAX_EXTS 32

typedef struct {
	char *name;
	char *path;       /* full path (set in My Computer view; NULL in normal dirs) */
	char *dev;        /* (My Computer: a disk that isn't mounted, its device, "/dev/sdb1": opened, it's mounted) */
	int dir;
	int hidden;
	off_t size;
	time_t mtime;
	const char *icon;
	char type_desc[64];
} BrowseEntry;

typedef struct {
	char label[64];
	char path[1024];
	const char *icon;
} Place;

enum {
	BM_OPEN = 1,
	BM_NEWFOLDER,
	BM_RENAME,
	BM_DELETE,
	BM_REFRESH,
	BM_HIDDEN,
	BM_VIEW_ICONS,
	BM_VIEW_SMALL,
	BM_VIEW_LIST,
	BM_VIEW_DETAILS,
	BM_SORT_NAME,
	BM_SORT_SIZE,
	BM_SORT_TYPE,
	BM_SORT_DATE,
};

enum { TB_BACK, TB_FWD, TB_UP, TB_NEWDIR, TB_REFRESH, TB_VIEW, TB_COUNT };

static UiWindow *browse;
static Widget *b_in_lbl, *b_path, *b_toolbar, *b_places, *b_list;
static Widget *b_name_lbl, *b_name, *b_type_lbl, *b_type, *b_ok, *b_cancel, *b_rename, *b_ac;

static char b_dir[1024];
static BrowseEntry *b_ents;
static int b_n;

static int b_save, b_folder;
static int b_view = UI_VIEW_DETAILS;
static int b_hidden;
static int b_sort_col, b_sort_desc;

/* copied extension filters (so caller stack arrays are always safe) */
static char b_open_exts_buf[MAX_EXTS][24];
static const char *b_open_exts[MAX_EXTS + 1];
static int b_has_open_exts;
static int b_open_all;   /* 1 when "All Files (*.*)" is selected in Open dialog */
static char b_glob[128]; /* optional user-typed wildcard filter (e.g. "*.png") */

static char b_save_exts[16][16];
static const char *b_filter[2];
static const char *const *b_exts;
static const char *b_default_icon;
static char b_custom_title[256];

static void (*b_picked)(const char *path);
static void (*b_saved)(const char *path, int type);
static UiWindow *b_owner;

/* navigation history */
static char b_hist[MAX_HIST][1024];
static int b_hist_n, b_hist_pos;

/* places sidebar */
static Place b_places_list[MAX_PLACES];
static int b_nplaces, b_place_hover = -1, b_place_press = -1;

/* toolbar hover/press state */
static int b_tb_hover = -1, b_tb_press = -1;

/* inline rename & delete state */
static int b_rename_idx = -1;
static char b_del_path[2048];
static char b_replace_path[2048];

/* filename autocomplete popup (Save As / Open) */
#define AC_MAX 8
#define AC_ROW_H 18
static int b_ac_idx[AC_MAX];
static int b_ac_n;
static int b_ac_sel = -1;
static int b_ac_suppress;

void file_dialog_set_title(const char *title)
{
	snprintf(b_custom_title, sizeof b_custom_title, "%s", title ? title : "");
}

int file_has_ext(const char *name, const char *const *exts)
{
	if (!exts)
		return 1;
	const char *e = strrchr(name, '.');
	for (int i = 0; e && exts[i]; i++)
		if (!strcasecmp(e, exts[i]))
			return 1;
	return 0;
}

static void prefs_load(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int v = config_int(c, "file_dialog", "view", UI_VIEW_DETAILS);
	if (v != UI_VIEW_ICONS && v != UI_VIEW_SMALL && v != UI_VIEW_LIST && v != UI_VIEW_DETAILS)
		v = UI_VIEW_DETAILS;
	b_view = v;
	b_hidden = config_bool(c, "file_dialog", "hidden", 0);
	config_free(c);
}

static void prefs_save(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_int(c, "file_dialog", "view", b_view);
	config_set_bool(c, "file_dialog", "hidden", b_hidden);
	config_save(c, path);
	config_free(c);
}

static void entries_free(void)
{
	for (int i = 0; i < b_n; i++) {
		free(b_ents[i].name);
		free(b_ents[i].path);
		free(b_ents[i].dev);
	}
	free(b_ents);
	b_ents = NULL, b_n = 0;
}

static void mount_stop(void);

static void browse_gone(UiWindow *uw)
{
	(void)uw;
	mount_stop();
	browse = NULL;
	b_picked = NULL;
	b_saved = NULL;
	b_save = b_folder = 0;
	b_rename_idx = -1;
	b_ac = NULL;
	b_ac_n = 0;
	b_ac_sel = -1;
	b_ac_suppress = 0;
	b_glob[0] = 0;
	b_custom_title[0] = 0;
	b_tb_hover = b_tb_press = b_place_hover = b_place_press = -1;
	entries_free();
}

/* ---------- file icons, types, and formatting ---------- */

static void describe_file(const char *name, int is_dir, mode_t mode, const char **icon, char *desc, size_t dn)
{
	if (is_dir) {
		*icon = "folder";
		snprintf(desc, dn, "%s", _("File Folder"));
		return;
	}
	const char *dot = strrchr(name, '.');
	const char *ext = (dot && dot[1]) ? dot + 1 : "";
	static const struct {
		const char *ext;
		const char *icon;
		const char *desc;
	} table[] = {
	    {"png", "image-x-generic", "PNG Image"},
	    {"jpg", "image-x-generic", "JPEG Image"},
	    {"jpeg", "image-x-generic", "JPEG Image"},
	    {"bmp", "image-x-generic", "Bitmap Image"},
	    {"gif", "image-x-generic", "GIF Image"},
	    {"webp", "image-x-generic", "WebP Image"},
	    {"tif", "image-x-generic", "TIFF Image"},
	    {"tiff", "image-x-generic", "TIFF Image"},
	    {"svg", "image-x-generic", "SVG Image"},
	    {"ico", "image-x-generic", "Icon"},
	    {"mp3", "audio-x-generic", "MP3 Audio"},
	    {"wav", "audio-x-generic", "Wave Sound"},
	    {"ogg", "audio-x-generic", "Ogg Audio"},
	    {"oga", "audio-x-generic", "Ogg Audio"},
	    {"flac", "audio-x-generic", "FLAC Audio"},
	    {"m4a", "audio-x-generic", "AAC Audio"},
	    {"opus", "audio-x-generic", "Opus Audio"},
	    {"mp4", "video-x-generic", "MP4 Video"},
	    {"mkv", "video-x-generic", "Matroska Video"},
	    {"webm", "video-x-generic", "WebM Video"},
	    {"avi", "video-x-generic", "AVI Video"},
	    {"mov", "video-x-generic", "QuickTime Video"},
	    {"zip", "package-x-generic", "ZIP Archive"},
	    {"7z", "package-x-generic", "7z Archive"},
	    {"rar", "package-x-generic", "RAR Archive"},
	    {"tar", "package-x-generic", "TAR Archive"},
	    {"gz", "package-x-generic", "Gzip Archive"},
	    {"xz", "package-x-generic", "XZ Archive"},
	    {"zst", "package-x-generic", "Zstd Archive"},
	    {"bz2", "package-x-generic", "Bzip2 Archive"},
	    {"pdf", "application-pdf", "PDF Document"},
	    {"txt", "text-x-generic", "Text Document"},
	    {"md", "text-x-generic", "Markdown Document"},
	    {"log", "text-x-generic", "Log File"},
	    {"ini", "text-x-generic", "Configuration File"},
	    {"conf", "text-x-generic", "Configuration File"},
	    {"cfg", "text-x-generic", "Configuration File"},
	    {"json", "text-x-generic", "JSON File"},
	    {"xml", "text-x-generic", "XML Document"},
	    {"html", "text-html", "HTML Document"},
	    {"htm", "text-html", "HTML Document"},
	    {"c", "text-x-script", "C Source File"},
	    {"h", "text-x-script", "C Header File"},
	    {"cpp", "text-x-script", "C++ Source File"},
	    {"py", "text-x-script", "Python Script"},
	    {"sh", "text-x-script", "Shell Script"},
	    {"doc", "x-office-document", "Document"},
	    {"docx", "x-office-document", "Document"},
	    {"odt", "x-office-document", "Document"},
	    {"rtf", "x-office-document", "Rich Text Document"},
	    {"exe", "application-x-executable", "Application"},
	    {"msi", "package-x-generic", "Installer Package"},
	    {"jar", "package-x-generic", "Java Archive"},
	};
	for (size_t i = 0; i < sizeof table / sizeof *table; i++) {
		if (!strcasecmp(ext, table[i].ext)) {
			*icon = table[i].icon;
			snprintf(desc, dn, "%s", _(table[i].desc));
			return;
		}
	}
	if (mode & (S_IXUSR | S_IXGRP | S_IXOTH)) {
		*icon = "application-x-executable";
		snprintf(desc, dn, "%s", _("Application"));
		return;
	}
	*icon = b_default_icon && *b_default_icon ? b_default_icon : "text-x-generic";
	if (*ext && strlen(ext) <= 8) {
		char up[16];
		size_t k = 0;
		for (; ext[k] && k + 1 < sizeof up; k++)
			up[k] = (char)toupper((unsigned char)ext[k]);
		up[k] = 0;
		snprintf(desc, dn, _("%s File"), up);
	} else
		snprintf(desc, dn, "%s", _("File"));
}

static void fmt_size(off_t sz, char *out, size_t n)
{
	if (sz < 0) {
		out[0] = 0;
		return;
	}
	if (sz == 0)
		snprintf(out, n, "0 KB");
	else if (sz < 1024LL * 1024)
		snprintf(out, n, "%lld KB", (long long)((sz + 1023) / 1024));
	else if (sz < 1024LL * 1024 * 1024)
		snprintf(out, n, "%.1f MB", (double)sz / (1024.0 * 1024.0));
	else
		snprintf(out, n, "%.2f GB", (double)sz / (1024.0 * 1024.0 * 1024.0));
}

static void fmt_date(time_t t, char *out, size_t n)
{
	if (!t) {
		out[0] = 0;
		return;
	}
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(out, n, "%x %H:%M", &tm);
}

static int cmp_entry(const void *pa, const void *pb)
{
	const BrowseEntry *a = pa, *b = pb;
	if (a->dir != b->dir)
		return a->dir ? -1 : 1;
	int r = 0;
	switch (b_sort_col) {
	case 1:
		r = a->size < b->size ? -1 : a->size > b->size ? 1 : 0;
		break;
	case 2:
		r = strcasecmp(a->type_desc, b->type_desc);
		break;
	case 3:
		r = a->mtime < b->mtime ? -1 : a->mtime > b->mtime ? 1 : 0;
		break;
	default:
		r = strcasecmp(a->name, b->name);
		break;
	}
	if (r == 0)
		r = strcasecmp(a->name, b->name);
	return b_sort_desc ? -r : r;
}

static void expand_tilde(const char *in, char *out, size_t n)
{
	if (in[0] == '~' && (in[1] == 0 || in[1] == '/')) {
		const char *home = getenv("HOME");
		snprintf(out, n, "%s%s", home ? home : "", in + 1);
	} else
		snprintf(out, n, "%s", in);
}

static void norm_path(char *p)
{
	size_t n = strlen(p);
	while (n > 1 && p[n - 1] == '/')
		p[--n] = 0;
}

/* ---------- Places Bar ---------- */

static void add_place(const char *label, const char *path, const char *icon)
{
	if (b_nplaces >= MAX_PLACES || !path || !*path)
		return;
	for (int i = 0; i < b_nplaces; i++)
		if (!strcmp(b_places_list[i].path, path))
			return;
	if (strcmp(path, COMPUTER_DIR) != 0) {
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))
			return;
	}
	Place *pl = &b_places_list[b_nplaces++];
	snprintf(pl->label, sizeof pl->label, "%s", label);
	snprintf(pl->path, sizeof pl->path, "%s", path);
	pl->icon = icon;
}

static void init_places(void)
{
	b_nplaces = 0;
	const char *home = getenv("HOME");
	char d[1024];
	if (config_user_dir("DESKTOP", "Desktop", d, sizeof d))
		add_place(_("Desktop"), d, "user-desktop");
	if (config_user_dir("DOCUMENTS", "Documents", d, sizeof d))
		add_place(_("My Documents"), d, "folder-documents");
	if (home && *home)
		add_place(_("Home"), home, "user-home");
	if (config_user_dir("DOWNLOAD", "Downloads", d, sizeof d))
		add_place(_("Downloads"), d, "folder-download");
	if (config_user_dir("PICTURES", "Pictures", d, sizeof d))
		add_place(_("Pictures"), d, "folder-pictures");
	if (config_user_dir("MUSIC", "Music", d, sizeof d))
		add_place(_("Music"), d, "folder-music");
	add_place(_("My Computer"), COMPUTER_DIR, "computer");
}

static void navigate_to(const char *dir, int record);
static void browse_fill(const char *select_name);
static void end_rename(int commit);

static int places_item_h(const Widget *wd)
{
	if (b_nplaces <= 0)
		return 54;
	int h = (wd->h - 8) / b_nplaces;
	if (h > 58)
		h = 58;
	if (h < 42)
		h = 42;
	return h;
}

static int wrap_place_label(BFont *f, const char *text, int maxw, char lines[2][64])
{
	if (font_width(f, text, -1) <= maxw) {
		snprintf(lines[0], 64, "%.63s", text);
		return 1;
	}
	int len = (int)strlen(text), fit = 0, last_space = -1;
	for (int k = 1; k <= len; k++) {
		if (((unsigned char)text[k] & 0xc0) == 0x80)
			continue;
		if (font_width(f, text, k) > maxw)
			break;
		fit = k;
		if (text[k - 1] == ' ')
			last_space = k - 1;
	}
	int split = last_space > 0 ? last_space : (fit > 0 ? fit : 1);
	snprintf(lines[0], 64, "%.*s", split, text);
	const char *rest = text + split;
	while (*rest == ' ')
		rest++;
	snprintf(lines[1], 64, "%.63s", rest);
	if (font_width(f, lines[1], -1) > maxw) {
		int k = (int)strlen(lines[1]), ell = font_width(f, "...", 3);
		while (k > 0 && font_width(f, lines[1], k) + ell > maxw)
			k--;
		while (k > 0 && ((unsigned char)lines[1][k] & 0xc0) == 0x80)
			k--;
		snprintf(lines[1] + k, 64 - (size_t)k, "...");
	}
	return *lines[1] ? 2 : 1;
}

static void draw_places(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_SHADOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	BFont *f = ui_font(0);
	int ih = places_item_h(wd);
	int lh = font_height(f);
	draw_clip(s, wd->x + 2, wd->y + 2, wd->w - 4, wd->h - 4);
	for (int i = 0; i < b_nplaces; i++) {
		int bx = wd->x + 4, by = wd->y + 4 + i * ih, bw = wd->w - 8, bh = ih - 2;
		int active = !strcmp(b_dir, b_places_list[i].path);
		int down = (i == b_place_press);
		int hov = (i == b_place_hover);
		if (active || down) {
			if (active && !down)
				dither(s->pm, bx, by, bw, bh);
			bevel(s->pm, bx, by, bw, bh, BEVEL_THIN_IN);
		} else if (hov) {
			bevel(s->pm, bx, by, bw, bh, BEVEL_THIN_OUT);
		}
		int off = down ? 1 : 0;
		char lines[2][64];
		int nl = wrap_place_label(f, b_places_list[i].label, bw - 4, lines);
		int isz = (nl == 1 && bh >= 52) ? 32 : 24;
		int total_h = isz + 2 + nl * lh;
		int iy = by + (bh - total_h) / 2 + off;
		if (iy < by + 2 + off)
			iy = by + 2 + off;
		Picture p = icons_lookup(b_places_list[i].icon, isz);
		int ix = bx + (bw - isz) / 2 + off;
		if (p)
			icons_draw(s, p, ix, iy, isz);
		RGB fg = active && !down ? C_TEXT : C_HILIGHT;
		for (int k = 0; k < nl; k++) {
			int tw = font_width(f, lines[k], -1);
			int tx = bx + (bw - tw) / 2 + off;
			int ty = iy + isz + 2 + k * lh + font_ascent(f);
			font_draw(f, s, tx, ty, fg, lines[k], -1);
		}
	}
	draw_unclip(s);
}

static int places_hit(Widget *wd, int x, int y)
{
	if (x < wd->x + 4 || x >= wd->x + wd->w - 4 || y < wd->y + 4)
		return -1;
	int ih = places_item_h(wd);
	int idx = (y - (wd->y + 4)) / ih;
	return idx >= 0 && idx < b_nplaces ? idx : -1;
}

static int places_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify) {
		int h = places_hit(wd, e->xmotion.x, e->xmotion.y);
		if (h != b_place_hover) {
			b_place_hover = h;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == LeaveNotify) {
		if (b_place_hover >= 0) {
			b_place_hover = -1;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		b_place_press = places_hit(wd, e->xbutton.x, e->xbutton.y);
		ui_damage(wd);
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int h = places_hit(wd, e->xbutton.x, e->xbutton.y);
		int p = b_place_press;
		b_place_press = -1;
		ui_damage(wd);
		if (p >= 0 && p == h) {
			end_rename(0);
			navigate_to(b_places_list[p].path, 1);
		}
		return 1;
	}
	return 0;
}

/* ---------- Top Toolbar (Back, Forward, Up, New Folder, Refresh, View) ---------- */

#define TB_BTN_W 24
#define TB_BTN_H 23
#define TB_GAP 2
#define TB_TOTAL_W (TB_COUNT * TB_BTN_W + (TB_COUNT - 1) * TB_GAP + 6)

static int tb_disabled(int i)
{
	int in_comp = !strcmp(b_dir, COMPUTER_DIR);
	if (i == TB_BACK)
		return b_hist_pos <= 0;
	if (i == TB_FWD)
		return b_hist_pos + 1 >= b_hist_n;
	if (i == TB_UP)
		return in_comp || !strcmp(b_dir, "/");
	if (i == TB_NEWDIR)
		return in_comp;
	return 0;
}

static int tb_btn_x(const Widget *wd, int i)
{
	return wd->x + i * (TB_BTN_W + TB_GAP);
}

static int tb_btn_w(int i)
{
	return i == TB_VIEW ? TB_BTN_W + 6 : TB_BTN_W;
}

static void draw_toolbar(Widget *wd, Surface *s)
{
	static const char *const icons[TB_COUNT] = {
	    "go-previous", "go-next", "go-up", "folder-new", "view-refresh", "view-list-details",
	};
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	Display *d = ui_display();
	for (int i = 0; i < TB_COUNT; i++) {
		int bx = tb_btn_x(wd, i), bw = tb_btn_w(i), by = wd->y, bh = TB_BTN_H;
		int dis = tb_disabled(i);
		int down = !dis && i == b_tb_press;
		int hov = !dis && i == b_tb_hover;
		if (down)
			bevel(s->pm, bx, by, bw, bh, BEVEL_THIN_IN);
		else if (hov)
			bevel(s->pm, bx, by, bw, bh, BEVEL_THIN_OUT);
		int off = down ? 1 : 0;
		Picture p = icons_lookup(icons[i], 16);
		int ix = bx + (i == TB_VIEW ? 3 : (bw - 16) / 2) + off;
		int iy = by + (bh - 16) / 2 + off;
		if (p) {
			if (dis) {
				XRenderColor ga = {0x6000, 0x6000, 0x6000, 0x6000};
				Picture mask = XRenderCreateSolidFill(d, &ga);
				XRenderComposite(d, PictOpOver, p, mask, s->pic, 0, 0, 0, 0, ix, iy, 16, 16);
				XRenderFreePicture(d, mask);
			} else
				icons_draw(s, p, ix, iy, 16);
		}
		if (i == TB_VIEW) {   /* tiny dropdown triangle */
			int ax = bx + bw - 9 + off, ay = by + bh / 2 - 1 + off;
			XSetForeground(d, draw_gc(), pixel(dis ? C_GRAYTEXT : C_TEXT));
			XDrawLine(d, s->pm, draw_gc(), ax, ay, ax + 4, ay);
			XDrawLine(d, s->pm, draw_gc(), ax + 1, ay + 1, ax + 3, ay + 1);
			XDrawPoint(d, s->pm, draw_gc(), ax + 2, ay + 2);
		}
	}
}

static int tb_hit(const Widget *wd, int x, int y)
{
	if (y < wd->y || y >= wd->y + TB_BTN_H)
		return -1;
	for (int i = 0; i < TB_COUNT; i++) {
		int bx = tb_btn_x(wd, i), bw = tb_btn_w(i);
		if (x >= bx && x < bx + bw)
			return i;
	}
	return -1;
}

static void go_back(void);
static void go_forward(void);
static void go_up(void);
static void create_new_folder(void);
static void menu_chosen(UiWindow *uw, int id);

static void open_view_menu(int x_root, int y_root)
{
	UiMenuItem m[] = {
	    {.label = _("Large Icons"), .id = BM_VIEW_ICONS, .radio = 1, .checked = b_view == UI_VIEW_ICONS},
	    {.label = _("Small Icons"), .id = BM_VIEW_SMALL, .radio = 1, .checked = b_view == UI_VIEW_SMALL},
	    {.label = _("List"), .id = BM_VIEW_LIST, .radio = 1, .checked = b_view == UI_VIEW_LIST},
	    {.label = _("Details"), .id = BM_VIEW_DETAILS, .radio = 1, .checked = b_view == UI_VIEW_DETAILS},
	    {.separator = 1},
	    {.label = _("Show Hidden Files"), .id = BM_HIDDEN, .checked = b_hidden},
	};
	ui_menu(browse, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
}

static int tb_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify) {
		int h = tb_hit(wd, e->xmotion.x, e->xmotion.y);
		if (h != b_tb_hover) {
			b_tb_hover = h;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == LeaveNotify) {
		if (b_tb_hover >= 0) {
			b_tb_hover = -1;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int h = tb_hit(wd, e->xbutton.x, e->xbutton.y);
		b_tb_press = (h >= 0 && !tb_disabled(h)) ? h : -1;
		ui_damage(wd);
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int h = tb_hit(wd, e->xbutton.x, e->xbutton.y);
		int p = b_tb_press;
		b_tb_press = -1;
		ui_damage(wd);
		if (p >= 0 && p == h && !tb_disabled(p)) {
			end_rename(0);
			if (p == TB_BACK)
				go_back();
			else if (p == TB_FWD)
				go_forward();
			else if (p == TB_UP)
				go_up();
			else if (p == TB_NEWDIR)
				create_new_folder();
			else if (p == TB_REFRESH)
				browse_fill(NULL);
			else if (p == TB_VIEW) {
				int rx, ry;
				ui_root_pos(wd, &rx, &ry);
				open_view_menu(rx + tb_btn_x(wd, TB_VIEW) - wd->x, ry + TB_BTN_H);
			}
		}
		return 1;
	}
	return 0;
}

/* ---------- directory listing & Computer drives ---------- */

static int push_entry(BrowseEntry **arr, int *n, int *cap, const BrowseEntry *e)
{
	if (*n == *cap) {
		int nc = *cap ? *cap * 2 : 64;
		BrowseEntry *na = realloc(*arr, sizeof **arr * (size_t)nc);
		if (!na)
			return 0;
		*arr = na, *cap = nc;
	}
	(*arr)[(*n)++] = *e;
	return 1;
}

static int is_real_fs(const char *fstype, const char *mnt)
{
	static const char *const skip_fs[] = {
	    "proc", "sysfs", "devtmpfs", "devpts", "tmpfs", "cgroup", "cgroup2", "pstore", "bpf",
	    "tracefs", "debugfs", "securityfs", "configfs", "fusectl", "hugetlbfs", "mqueue",
	    "autofs", "efivarfs", "ramfs", "squashfs", "overlay", "nsfs", "fuse.portal",
	    "fuse.gvfsd-fuse", "rpc_pipefs", NULL,
	};
	for (int i = 0; skip_fs[i]; i++)
		if (!strcmp(fstype, skip_fs[i]))
			return 0;
	if (!strcmp(mnt, "/"))
		return 1;
	if (!strncmp(mnt, "/run/media/", 11) || !strncmp(mnt, "/media/", 7) || !strncmp(mnt, "/mnt/", 5))
		return 1;
	if (!strcmp(mnt, "/home"))
		return 1;
	return 0;
}

static void unescape_mount(const char *in, char *out, size_t n)
{
	size_t o = 0;
	for (size_t i = 0; in[i] && o + 1 < n; i++) {
		if (in[i] == '\\' && in[i + 1] >= '0' && in[i + 1] <= '7' &&
		    in[i + 2] >= '0' && in[i + 2] <= '7' && in[i + 3] >= '0' && in[i + 3] <= '7') {
			out[o++] = (char)(((in[i + 1] - '0') << 6) | ((in[i + 2] - '0') << 3) | (in[i + 3] - '0'));
			i += 3;
		} else
			out[o++] = in[i];
	}
	out[o] = 0;
}

/* ---------- My Computer's disks that aren't mounted: listed too, and mounted when opened ---------- */

/* one of udev's properties for a block device ("E:ID_FS_TYPE=ntfs" in /run/udev/data/b8:17) */
static int udev_prop(const char *text, const char *key, char *out, size_t n)
{
	size_t kl = strlen(key);
	*out = 0;
	for (const char *p = text; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL)
		if (!strncmp(p, "E:", 2) && !strncmp(p + 2, key, kl) && p[2 + kl] == '=') {
			snprintf(out, n, "%.*s", (int)strcspn(p + 3 + kl, "\n"), p + 3 + kl);
			return 1;
		}
	return 0;
}

static int read_small(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "r");
	size_t got = f ? fread(out, 1, n - 1, f) : 0;
	if (f)
		fclose(f);
	out[got] = 0;
	out[strcspn(out, "\n")] = 0;
	return f != NULL;
}

/* the file systems udev knows of that aren't mounted (nor hidden, nor part of something else: an encrypted
   disk's inside, a RAID's member), as "Games (sdb1)": what Explorer's My Computer calls them */
static void fill_unmounted(int *cap)
{
	const char *root = getenv("DESKPAD_SYSFS"), *udev = getenv("DESKPAD_UDEV_DATA");
	root = root ? root : "";
	udev = udev && *udev ? udev : "/run/udev/data";
	/* what's mounted: by device number, and by name (Btrfs mounts show a number of their own) */
	char mounted[8192] = " ", line[2048], p[PATH_MAX];
	FILE *f = fopen("/proc/self/mountinfo", "r");
	while (f && fgets(line, sizeof line, f)) {
		char num[32], src[256] = "";
		const char *dash = strstr(line, " - ");
		if (sscanf(line, "%*d %*d %31s", num) != 1)
			continue;
		if (dash)
			sscanf(dash + 3, "%*s %255s", src);
		size_t l = strlen(mounted);
		snprintf(mounted + l, sizeof mounted - l, "%s %s ", num, src);
	}
	if (f)
		fclose(f);
	snprintf(p, sizeof p, "%s/sys/class/block", root);
	DIR *d = opendir(p);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		const char *nm = de->d_name;
		if (nm[0] == '.' || !strncmp(nm, "loop", 4) || !strncmp(nm, "ram", 3) || !strncmp(nm, "zram", 4))
			continue;
		char num[32], text[16384], v[256], label[128], key[300];   /* (udev lists the device's links first: long) */
		snprintf(p, sizeof p, "%s/sys/class/block/%s/dev", root, nm);
		if (!read_small(p, num, sizeof num) || !*num)
			continue;
		snprintf(key, sizeof key, " %s ", num);
		if (strstr(mounted, key))
			continue;
		snprintf(key, sizeof key, " /dev/%.255s ", nm);
		if (strstr(mounted, key))
			continue;
		snprintf(p, sizeof p, "%s/b%s", udev, num);
		FILE *u = fopen(p, "r");
		if (!u)
			continue;
		size_t got = fread(text, 1, sizeof text - 1, u);
		fclose(u);
		text[got] = 0;
		if (!udev_prop(text, "ID_FS_USAGE", v, sizeof v) || strcmp(v, "filesystem"))
			continue;
		if (udev_prop(text, "UDISKS_IGNORE", v, sizeof v) && !strcmp(v, "1"))
			continue;
		if (udev_prop(text, "ID_PART_ENTRY_TYPE", v, sizeof v) && !strcasecmp(v, "c12a7328-f81f-11d2-ba4b-00a0c93ec93b"))
			continue;   /* (the EFI system partition) */
		snprintf(p, sizeof p, "%s/sys/class/block/%s/holders", root, nm);
		DIR *h = opendir(p);
		int held = 0;
		for (struct dirent *he; h && (he = readdir(h));)
			held |= he->d_name[0] != '.';
		if (h)
			closedir(h);
		if (held)
			continue;
		int removable = udev_prop(text, "ID_BUS", v, sizeof v) && !strcmp(v, "usb");
		snprintf(p, sizeof p, "%s/sys/class/block/%s/removable", root, nm);
		removable |= read_small(p, v, sizeof v) && !strcmp(v, "1");
		snprintf(p, sizeof p, "%s/sys/class/block/%s/../removable", root, nm);   /* (a partition: its disk's) */
		removable |= read_small(p, v, sizeof v) && !strcmp(v, "1");
		udev_prop(text, "ID_FS_LABEL", label, sizeof label);
		const char *kind = removable ? _("Removable Disk") : _("Local Disk");
		char name[512], devp[300];
		snprintf(name, sizeof name, "%s (%.255s)", *label ? label : kind, nm);
		snprintf(devp, sizeof devp, "/dev/%.255s", nm);
		BrowseEntry e = {.name = strdup(name), .dev = strdup(devp), .dir = 1, .size = -1,
		                 .icon = removable ? "drive-removable-media" : "drive-harddisk"};
		snprintf(e.type_desc, sizeof e.type_desc, "%s", kind);
		if (!e.name || !e.dev || !push_entry(&b_ents, &b_n, cap, &e)) {
			free(e.name);
			free(e.dev);
		}
	}
	if (d)
		closedir(d);
}

/* mounting one: udisksctl does it (as the user, asking for a password where the system wants one), away from
   this program (not its child: nothing to wait for), what it says read here: "Mounted /dev/sdb1 at /run/..." */
static struct {
	int fd;              /* (-1: none being mounted) */
	char out[1024];
	size_t n;
} b_mnt = {.fd = -1};

static void mount_stop(void)
{
	if (b_mnt.fd < 0)
		return;
	ui_unwatch(b_mnt.fd);
	close(b_mnt.fd);
	b_mnt.fd = -1;
}

static void mount_readable(void *arg)
{
	(void)arg;
	size_t room = b_mnt.n < sizeof b_mnt.out - 1 ? sizeof b_mnt.out - 1 - b_mnt.n : 0;
	char more[256];
	ssize_t got = read(b_mnt.fd, more, sizeof more);
	if (got < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (got > 0) {   /* (what doesn't fit is read and dropped: it's waited for to the end) */
		size_t take = (size_t)got < room ? (size_t)got : room;
		memcpy(b_mnt.out + b_mnt.n, more, take);
		b_mnt.n += take;
		return;
	}
	b_mnt.out[b_mnt.n] = 0;
	mount_stop();
	if (!browse)
		return;
	char *at = !strncmp(b_mnt.out, "Mounted ", 8) ? strstr(b_mnt.out, " at ") : NULL;
	if (at) {
		char *path = at + 4;
		struct stat st;
		path[strcspn(path, "\n")] = 0;
		size_t l = strlen(path);
		if (l > 1 && path[l - 1] == '.' && stat(path, &st) != 0)   /* (older ones end the sentence) */
			path[l - 1] = 0;
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			navigate_to(path, 1);
			return;
		}
	}
	char msg[1200];
	while (b_mnt.n && (b_mnt.out[b_mnt.n - 1] == '\n' || b_mnt.out[b_mnt.n - 1] == ' '))
		b_mnt.out[--b_mnt.n] = 0;
	snprintf(msg, sizeof msg, "%s%s%s", _("The disk couldn't be mounted."), b_mnt.n ? "\n\n" : "", b_mnt.out);
	ui_message(_("My Computer"), msg);
	if (browse && !strcmp(b_dir, COMPUTER_DIR))   /* (mounted by something else meanwhile, say) */
		navigate_to(COMPUTER_DIR, 0);
}

static void mount_start(const char *dev)
{
	int fds[2];
	if (b_mnt.fd >= 0 || pipe(fds) != 0)
		return;   /* (one at a time) */
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			dup2(fds[1], 1);
			dup2(fds[1], 2);
			close(fds[0]);
			close(fds[1]);
			setenv("LC_ALL", "C", 1);
			execlp("udisksctl", "udisksctl", "mount", "-b", dev, (char *)NULL);
			printf("udisksctl: %s\n", strerror(errno));
			fflush(stdout);
		}
		_exit(0);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		return;
	}
	waitpid(pid, NULL, 0);
	b_mnt.fd = fds[0];
	b_mnt.n = 0;
	ui_watch(b_mnt.fd, mount_readable, NULL);
}

static void fill_computer(void)
{
	int cap = 0;
	BrowseEntry root_e = {
	    .name = strdup(_("File System (/)")),
	    .path = strdup("/"),
	    .dir = 1,
	    .size = -1,
	    .icon = "drive-harddisk",
	};
	snprintf(root_e.type_desc, sizeof root_e.type_desc, "%s", _("Local Disk"));
	if (root_e.name && root_e.path)
		push_entry(&b_ents, &b_n, &cap, &root_e);
	else {
		free(root_e.name);
		free(root_e.path);
	}

	FILE *fp = fopen("/proc/mounts", "r");
	if (fp) {
		char line[2048];
		while (fgets(line, sizeof line, fp)) {
			char dev[256], mnt_raw[1024], fs[128];
			if (sscanf(line, "%255s %1023s %127s", dev, mnt_raw, fs) != 3)
				continue;
			char mnt[1024];
			unescape_mount(mnt_raw, mnt, sizeof mnt);
			if (!strcmp(mnt, "/") || !is_real_fs(fs, mnt))
				continue;
			int dup = 0;
			for (int i = 0; i < b_n; i++)
				if (b_ents[i].path && !strcmp(b_ents[i].path, mnt))
					dup = 1;
			if (dup)
				continue;
			const char *sl = strrchr(mnt, '/');
			const char *base = (sl && sl[1]) ? sl + 1 : mnt;
			char label[512];
			snprintf(label, sizeof label, "%.180s (%.300s)", base, mnt);
			BrowseEntry e = {
			    .name = strdup(label),
			    .path = strdup(mnt),
			    .dir = 1,
			    .size = -1,
			    .icon = (!strncmp(mnt, "/run/media/", 11) || !strncmp(mnt, "/media/", 7))
			                ? "drive-removable-media"
			                : "drive-harddisk",
			};
			snprintf(e.type_desc, sizeof e.type_desc, "%s",
			         (!strncmp(mnt, "/run/media/", 11) || !strncmp(mnt, "/media/", 7))
			             ? _("Removable Disk")
			             : _("Local Disk"));
			if (e.name && e.path) {
				if (!push_entry(&b_ents, &b_n, &cap, &e)) {
					free(e.name);
					free(e.path);
				}
			} else {
				free(e.name);
				free(e.path);
			}
		}
		fclose(fp);
	}
	fill_unmounted(&cap);
}

static void entry_full_path(int i, char *out, size_t n)
{
	if (i < 0 || i >= b_n || b_ents[i].dev) {
		out[0] = 0;
		return;
	}
	if (b_ents[i].path)
		snprintf(out, n, "%s", b_ents[i].path);
	else
		snprintf(out, n, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", b_ents[i].name);
}

static void ac_hide(void)
{
	if (!b_ac)
		return;
	int was = !b_ac->hidden;
	b_ac->hidden = 1;
	b_ac_n = 0;
	b_ac_sel = -1;
	if (was && browse)
		ui_redraw(browse);
}

static void ac_set_name(const char *s)
{
	if (!b_name)
		return;
	b_ac_suppress = 1;
	ui_set_text(b_name, s);
	b_name->caret = (int)strlen(b_name->text);
	b_name->sel_on = 0;
	b_name->all_selected = 0;
	b_ac_suppress = 0;
}

static void ac_update(void)
{
	if (!b_ac || !b_name || b_ac_suppress || b_folder || !strcmp(b_dir, COMPUTER_DIR)) {
		ac_hide();
		return;
	}
	const char *typed = b_name->text;
	size_t len = strlen(typed);
	if (len == 0 || strchr(typed, '/') || strchr(typed, '*') || strchr(typed, '?')) {
		ac_hide();
		return;
	}
	b_ac_n = 0;
	for (int i = 0; i < b_n && b_ac_n < AC_MAX; i++) {
		if (b_ents[i].name && strncasecmp(b_ents[i].name, typed, len) == 0)
			b_ac_idx[b_ac_n++] = i;
	}
	if (b_ac_n == 0 || (b_ac_n == 1 && !strcasecmp(b_ents[b_ac_idx[0]].name, typed))) {
		ac_hide();
		return;
	}
	int h = b_ac_n * AC_ROW_H + 2;
	int y = b_name->y - h;
	if (y < b_list->y) {
		int avail = b_name->y - b_list->y - 2;
		int fit = avail / AC_ROW_H;
		if (fit <= 0) {
			ac_hide();
			return;
		}
		if (fit < b_ac_n)
			b_ac_n = fit;
		h = b_ac_n * AC_ROW_H + 2;
		y = b_name->y - h;
	}
	b_ac->x = b_name->x;
	b_ac->y = y;
	b_ac->w = b_name->w;
	b_ac->h = h;
	b_ac->hidden = 0;
	b_ac_sel = -1;
	ui_redraw(browse);
}

static void name_changed(Widget *w)
{
	(void)w;
	ac_update();
}

static void name_blur(Widget *w)
{
	(void)w;
	if (browse && browse->focus != b_ac)
		ac_hide();
}

static void draw_ac(Widget *w, Surface *s)
{
	if (w->hidden || b_ac_n <= 0)
		return;
	fill(s->pm, w->x, w->y, w->w, w->h, C_DKSHADOW);
	fill(s->pm, w->x + 1, w->y + 1, w->w - 2, w->h - 2, C_WINDOW);
	BFont *f = ui_font(0);
	int ty = (AC_ROW_H - font_height(f)) / 2 + font_ascent(f);
	for (int i = 0; i < b_ac_n; i++) {
		int idx = b_ac_idx[i];
		if (idx < 0 || idx >= b_n)
			continue;
		int ry = w->y + 1 + i * AC_ROW_H;
		int sel = (i == b_ac_sel);
		if (sel)
			fill(s->pm, w->x + 1, ry, w->w - 2, AC_ROW_H, C_SELECT);
		Picture p = icons_lookup(b_ents[idx].icon, 16);
		if (p)
			icons_draw(s, p, w->x + 4, ry + 1, 16);
		font_draw_fit(f, s, w->x + 24, ry + ty, w->w - 28, sel ? C_SELTEXT : C_TEXT, b_ents[idx].name);
	}
}

static int ac_event(Widget *w, XEvent *e)
{
	if (w->hidden || b_ac_n <= 0)
		return 0;
	if (e->type == MotionNotify) {
		int row = (e->xmotion.y - w->y - 1) / AC_ROW_H;
		if (row >= 0 && row < b_ac_n && row != b_ac_sel) {
			b_ac_sel = row;
			ui_damage(w);
		}
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int row = (e->xbutton.y - w->y - 1) / AC_ROW_H;
		if (row >= 0 && row < b_ac_n) {
			int idx = b_ac_idx[row];
			if (idx >= 0 && idx < b_n)
				ac_set_name(b_ents[idx].name);
		}
		ac_hide();
		if (browse) {
			browse->focus = b_name;
			ui_redraw(browse);
		}
		return 1;
	}
	return 0;
}

static void browse_fill(const char *select_name)
{
	ac_hide();
	end_rename(0);
	entries_free();
	int in_comp = !strcmp(b_dir, COMPUTER_DIR);
	if (in_comp) {
		fill_computer();
	} else {
		int cap = 0;
		DIR *d = opendir(b_dir);
		struct dirent *de;
		while (d && (de = readdir(d))) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			int hid = de->d_name[0] == '.';
			if (hid && !b_hidden)
				continue;
			char p[2048];
			struct stat st;
			snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", de->d_name);
			if (stat(p, &st) != 0)
				continue;
			int is_dir = S_ISDIR(st.st_mode);
			if (!is_dir) {
				if (b_folder)
					continue;
				if (*b_glob) {
					if (fnmatch(b_glob, de->d_name, FNM_CASEFOLD) != 0)
						continue;
				} else if (b_save) {
					if (!file_has_ext(de->d_name, b_exts))
						continue;
				} else if (b_has_open_exts && !b_open_all) {
					if (!file_has_ext(de->d_name, b_open_exts))
						continue;
				}
			}
			BrowseEntry e = {0};
			e.name = strdup(de->d_name);
			if (!e.name)
				break;
			e.dir = is_dir;
			e.hidden = hid;
			e.size = is_dir ? -1 : st.st_size;
			e.mtime = st.st_mtime;
			describe_file(de->d_name, is_dir, st.st_mode, &e.icon, e.type_desc, sizeof e.type_desc);
			if (!push_entry(&b_ents, &b_n, &cap, &e)) {
				free(e.name);
				break;
			}
		}
		if (d)
			closedir(d);
		if (b_n > 1)
			qsort(b_ents, (size_t)b_n, sizeof *b_ents, cmp_entry);
	}

	char **rows = malloc(sizeof *rows * (size_t)(b_n + 1));
	const char **icons = malloc(sizeof *icons * (size_t)(b_n + 1));
	if (rows && icons) {
		for (int i = 0; i < b_n; i++) {
			char ssz[32], sdt[64], row[1024];
			fmt_size(b_ents[i].size, ssz, sizeof ssz);
			fmt_date(b_ents[i].mtime, sdt, sizeof sdt);
			snprintf(row, sizeof row, "%s\t%s\t%s\t%s", b_ents[i].name, ssz, b_ents[i].type_desc, sdt);
			rows[i] = strdup(row);
			if (!rows[i])
				rows[i] = strdup(b_ents[i].name);
			icons[i] = b_ents[i].icon;
		}
		ui_set_items(b_list, (const char *const *)rows, b_n);
		ui_set_item_icons(b_list, icons, b_n);
		for (int i = 0; i < b_n; i++)
			free(rows[i]);
	}
	free(rows);
	free(icons);

	b_list->view = b_view;
	b_list->sort_col = b_sort_col;
	b_list->sort_desc = b_sort_desc;

	int sel = -1;
	if (select_name && *select_name) {
		for (int i = 0; i < b_n; i++)
			if (!strcmp(b_ents[i].name, select_name)) {
				sel = i;
				break;
			}
	}
	b_list->value = sel;
	b_list->scroll = 0;
	b_list->hscroll = 0;
	if (sel >= 0)
		ui_list_show(b_list, sel);

	ui_set_text(b_path, in_comp ? _("My Computer") : b_dir);
	ui_redraw(browse);
}

static void navigate_to(const char *dir, int record)
{
	if (!dir || !*dir)
		return;
	char target[1024];
	if (!strcmp(dir, COMPUTER_DIR)) {
		snprintf(target, sizeof target, "%s", COMPUTER_DIR);
	} else {
		expand_tilde(dir, target, sizeof target);
		norm_path(target);
		struct stat st;
		if (stat(target, &st) != 0 || !S_ISDIR(st.st_mode) || access(target, R_OK) != 0) {
			ui_message(b_save ? _("Save As") : _("Open"),
			           _("The folder couldn't be opened. Check the path and try again."));
			return;
		}
	}
	if (record && (!b_hist_n || strcmp(b_hist[b_hist_pos], target) != 0)) {
		if (b_hist_pos + 1 < MAX_HIST) {
			b_hist_pos = b_hist_n ? b_hist_pos + 1 : 0;
			snprintf(b_hist[b_hist_pos], sizeof b_hist[0], "%s", target);
			b_hist_n = b_hist_pos + 1;
		} else {
			memmove(b_hist[0], b_hist[1], sizeof b_hist[0] * (MAX_HIST - 1));
			b_hist_pos = MAX_HIST - 1;
			b_hist_n = MAX_HIST;
			snprintf(b_hist[b_hist_pos], sizeof b_hist[0], "%s", target);
		}
	}
	snprintf(b_dir, sizeof b_dir, "%s", target);
	b_glob[0] = 0;
	browse_fill(NULL);
}

static void go_back(void)
{
	if (b_hist_pos <= 0)
		return;
	b_hist_pos--;
	navigate_to(b_hist[b_hist_pos], 0);
}

static void go_forward(void)
{
	if (b_hist_pos + 1 >= b_hist_n)
		return;
	b_hist_pos++;
	navigate_to(b_hist[b_hist_pos], 0);
}

static void go_up(void)
{
	if (!strcmp(b_dir, COMPUTER_DIR) || !strcmp(b_dir, "/"))
		return;
	char parent[1024];
	snprintf(parent, sizeof parent, "%s", b_dir);
	char *s = strrchr(parent, '/');
	if (s && s != parent)
		*s = 0;
	else
		snprintf(parent, sizeof parent, "/");
	navigate_to(parent, 1);
}

/* ---------- inline rename, new folder, and delete to Trash ---------- */

static void end_rename(int commit)
{
	if (b_rename_idx < 0 || !b_rename)
		return;
	int idx = b_rename_idx;
	b_rename_idx = -1;
	b_rename->hidden = 1;
	b_list->editing = -1;
	if (commit && idx < b_n && !b_ents[idx].path) {
		char nname[512];
		snprintf(nname, sizeof nname, "%s", b_rename->text);
		/* trim whitespace */
		char *s = nname;
		while (*s == ' ')
			s++;
		size_t l = strlen(s);
		while (l && s[l - 1] == ' ')
			s[--l] = 0;
		if (*s && !strchr(s, '/') && strcmp(s, ".") && strcmp(s, "..") && strcmp(s, b_ents[idx].name)) {
			char oldp[2048], newp[2048];
			entry_full_path(idx, oldp, sizeof oldp);
			snprintf(newp, sizeof newp, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", s);
			if (rename(oldp, newp) != 0)
				ui_message(_("Rename"), _("Couldn't rename the item. A file with that name may already exist."));
			else {
				browse_fill(s);
				browse->focus = b_list;
				return;
			}
		}
	}
	browse->focus = b_list;
	ui_redraw(browse);
}

static void rename_enter(Widget *w)
{
	(void)w;
	end_rename(1);
}

static void rename_escape(Widget *w)
{
	(void)w;
	end_rename(0);
}

static void rename_blur(Widget *w)
{
	(void)w;
	end_rename(1);
}

static void start_rename(int idx)
{
	if (idx < 0 || idx >= b_n || b_ents[idx].path || !b_rename)
		return;
	b_list->value = idx;
	ui_list_show(b_list, idx);
	int rx, ry, rw, rh;
	if (!ui_list_item_rect(b_list, idx, &rx, &ry, &rw, &rh))
		return;
	if (rw < 140)
		rw = 140;
	if (rx + rw > b_list->x + b_list->w - UI_SCROLL_W - 2)
		rw = b_list->x + b_list->w - UI_SCROLL_W - 2 - rx;
	if (rw < 60)
		rw = 60;
	b_rename->x = rx;
	b_rename->y = ry - 2;
	b_rename->w = rw;
	b_rename->h = rh + 4 < 21 ? 21 : rh + 4;
	ui_set_text(b_rename, b_ents[idx].name);
	b_rename->hidden = 0;
	b_rename_idx = idx;
	b_list->editing = idx;
	browse->focus = b_rename;
	const char *dot = !b_ents[idx].dir ? strrchr(b_ents[idx].name, '.') : NULL;
	if (dot && dot != b_ents[idx].name)
		ui_edit_select(b_rename, 0, (int)(dot - b_ents[idx].name));
	else
		b_rename->all_selected = 1;
	ui_redraw(browse);
}

static void create_new_folder(void)
{
	if (!strcmp(b_dir, COMPUTER_DIR))
		return;
	const char *base = _("New Folder");
	char name[256], path[2048];
	snprintf(name, sizeof name, "%s", base);
	snprintf(path, sizeof path, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", name);
	struct stat st;
	for (int k = 2; stat(path, &st) == 0 && k < 1000; k++) {
		snprintf(name, sizeof name, "%s (%d)", base, k);
		snprintf(path, sizeof path, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", name);
	}
	if (mkdir(path, 0755) != 0) {
		ui_message(_("New Folder"), _("Couldn't create the folder here."));
		return;
	}
	browse_fill(name);
	if (b_list->value >= 0)
		start_rename(b_list->value);
}

static int move_to_trash(const char *path)
{
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	char tdir[1024], fdir[1100], idir[1100];
	if (dh && *dh)
		snprintf(tdir, sizeof tdir, "%s/Trash", dh);
	else if (home && *home)
		snprintf(tdir, sizeof tdir, "%s/.local/share/Trash", home);
	else
		return -1;
	snprintf(fdir, sizeof fdir, "%s/files", tdir);
	snprintf(idir, sizeof idir, "%s/info", tdir);
	mkdir(tdir, 0700);
	mkdir(fdir, 0700);
	mkdir(idir, 0700);
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	char tname[512], dst[2048], info[2048];
	struct stat st;
	int found_slot = 0;
	for (int k = 0; k < 1000; k++) {
		if (k == 0)
			snprintf(tname, sizeof tname, "%.480s", base);
		else
			snprintf(tname, sizeof tname, "%.480s.%d", base, k);
		snprintf(dst, sizeof dst, "%s/%s", fdir, tname);
		snprintf(info, sizeof info, "%s/%s.trashinfo", idir, tname);
		if (lstat(dst, &st) != 0 && lstat(info, &st) != 0) {
			found_slot = 1;
			break;
		}
	}
	if (!found_slot)
		return -1;
	FILE *fp = fopen(info, "w");
	if (fp) {
		time_t now = time(NULL);
		struct tm tm;
		localtime_r(&now, &tm);
		char dt[32];
		strftime(dt, sizeof dt, "%Y-%m-%dT%H:%M:%S", &tm);
		fprintf(fp, "[Trash Info]\nPath=");
		for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
			if (isalnum(*p) || *p == '/' || *p == '-' || *p == '_' || *p == '.' || *p == '~')
				fputc(*p, fp);
			else
				fprintf(fp, "%%%02X", *p);
		}
		fprintf(fp, "\nDeletionDate=%s\n", dt);
		fclose(fp);
	}
	if (rename(path, dst) == 0)
		return 0;
	int err = errno;
	unlink(info);
	if (err == EXDEV) {
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
			return rmdir(path);
		return unlink(path);
	}
	errno = err;
	return -1;
}

static void delete_answered(int yes, void *arg)
{
	(void)arg;
	if (!yes || !browse || !*b_del_path)
		return;
	if (move_to_trash(b_del_path) != 0)
		ui_message(_("Delete"), _("Couldn't delete the selected item."));
	b_del_path[0] = 0;
	browse_fill(NULL);
}

static void delete_selected(void)
{
	int i = b_list->value;
	if (i < 0 || i >= b_n || b_ents[i].path)
		return;
	entry_full_path(i, b_del_path, sizeof b_del_path);
	char q[1024];
	snprintf(q, sizeof q, _("Are you sure you want to send '%s' to the Recycle Bin?"), b_ents[i].name);
	ui_confirm(_("Confirm Delete"), q, "dialog-warning", _("Yes"), _("No"), delete_answered, NULL);
}

/* ---------- picking, saving, and actions ---------- */

static void pick(const char *path)
{
	void (*cb)(const char *) = b_picked;
	char p[2048];
	snprintf(p, sizeof p, "%s", path);
	ui_close(browse);
	if (cb)
		cb(p);
}

static void saved(const char *path)
{
	void (*cb)(const char *, int) = b_saved;
	int type = b_type ? b_type->value : 0;
	char p[2048];
	snprintf(p, sizeof p, "%s", path);
	ui_close(browse);
	if (cb)
		cb(p, type);
}

static void replace_answered(int yes, void *arg)
{
	(void)arg;
	if (yes && browse)
		saved(b_replace_path);
}

static void save_clicked(Widget *w);
static void ok_clicked(Widget *w);

static void open_item(Widget *w)
{
	int i = w->value;
	if (i < 0 || i >= b_n)
		return;
	char p[2048];
	entry_full_path(i, p, sizeof p);
	if (b_ents[i].dev) {   /* a disk that isn't mounted: mounted, then gone into */
		mount_start(b_ents[i].dev);
	} else if (b_ents[i].dir) {
		navigate_to(p, 1);
	} else if (b_save) {
		ui_set_text(b_name, b_ents[i].name);
		save_clicked(NULL);
	} else {
		pick(p);
	}
}

static void item_chosen(Widget *w)
{
	ac_hide();
	int i = w->value;
	if (i < 0 || i >= b_n)
		return;
	if (b_ents[i].dev)
		return;   /* (not a folder yet) */
	if (b_folder) {
		if (b_ents[i].dir && b_name) {
			ui_set_text(b_name, b_ents[i].name);
			ui_redraw(browse);
		}
	} else if (!b_ents[i].dir && b_name) {
		ui_set_text(b_name, b_ents[i].name);
		ui_redraw(browse);
	}
}

static void save_clicked(Widget *w)
{
	(void)w;
	end_rename(1);
	const char *raw = b_name->text;
	if (!*raw)
		return;
	char name[1024];
	expand_tilde(raw, name, sizeof name);
	if (!strcmp(b_dir, COMPUTER_DIR) && name[0] != '/') {
		if (b_list->value >= 0 && b_list->value < b_n && b_ents[b_list->value].dir)
			open_item(b_list);
		return;
	}
	char p[2048];
	if (name[0] == '/')
		snprintf(p, sizeof p, "%s", name);
	else
		snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", name);
	struct stat st;
	if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
		ui_set_text(b_name, "");
		navigate_to(p, 1);
		return;
	}
	const char *base = strrchr(p, '/') ? strrchr(p, '/') + 1 : p;
	const char *ext = b_type && b_type->value >= 0 && b_type->value < 16 ? b_save_exts[b_type->value] : "";
	if (!strchr(base, '.') && ext && *ext && strlen(p) + strlen(ext) < sizeof p)
		strcat(p, ext);
	char *slash = strrchr(p, '/');
	if (slash && slash != p) {
		*slash = 0;
		int ok = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
		*slash = '/';
		if (!ok) {
			ui_message(_("Save As"), _("The folder isn't there. Check the name and try again."));
			return;
		}
	}
	if (stat(p, &st) == 0) {
		snprintf(b_replace_path, sizeof b_replace_path, "%s", p);
		char q[2300];
		snprintf(q, sizeof q, _("%s already exists.\nDo you want to replace it?"), base);
		ui_confirm(_("Save As"), q, "dialog-warning", _("Yes"), _("No"), replace_answered, NULL);
		return;
	}
	saved(p);
}

static void ok_clicked(Widget *w)
{
	(void)w;
	end_rename(1);
	if (b_save) {
		save_clicked(NULL);
		return;
	}
	if (b_folder) {
		char p[2048];
		int i = b_list->value;
		if (i >= 0 && i < b_n && b_ents[i].dir) {
			entry_full_path(i, p, sizeof p);
			pick(p);
			return;
		}
		if (b_name && *b_name->text) {
			char exp[1024];
			expand_tilde(b_name->text, exp, sizeof exp);
			if (exp[0] == '/')
				snprintf(p, sizeof p, "%s", exp);
			else if (strcmp(b_dir, COMPUTER_DIR) != 0)
				snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", exp);
			else
				p[0] = 0;
			struct stat st;
			if (*p && stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
				pick(p);
				return;
			}
		}
		if (strcmp(b_dir, COMPUTER_DIR) != 0)
			pick(b_dir);
		return;
	}
	/* Open mode: if a wildcard was typed in File name, filter by it */
	const char *raw = b_name ? b_name->text : "";
	if (*raw && (strchr(raw, '*') || strchr(raw, '?'))) {
		snprintf(b_glob, sizeof b_glob, "%.127s", raw);
		browse_fill(NULL);
		return;
	}
	if (*raw) {
		char exp[1024], p[2048];
		expand_tilde(raw, exp, sizeof exp);
		if (exp[0] == '/')
			snprintf(p, sizeof p, "%s", exp);
		else if (strcmp(b_dir, COMPUTER_DIR) != 0)
			snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", exp);
		else
			p[0] = 0;
		struct stat st;
		if (*p && stat(p, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				ui_set_text(b_name, "");
				navigate_to(p, 1);
				return;
			}
			pick(p);
			return;
		}
	}
	open_item(b_list);
}

static void type_changed(Widget *w)
{
	if (b_save) {
		const char *ext = w->value >= 0 && w->value < 16 ? b_save_exts[w->value] : "";
		b_filter[0] = ext && *ext ? ext : NULL;
		b_exts = b_filter[0] ? b_filter : NULL;
		char *sl = strrchr(b_name->text, '/');
		char *dot = strrchr(b_name->text, '.');
		if (dot && (!sl || dot > sl) && ext && *ext) {
			char n[512];
			snprintf(n, sizeof n, "%.*s%s", (int)(dot - b_name->text), b_name->text, ext);
			ui_set_text(b_name, n);
		}
	} else {
		b_open_all = !b_has_open_exts || w->value > 0;
		b_glob[0] = 0;
	}
	browse_fill(NULL);
}

static void path_entered(Widget *w)
{
	if (!*w->text)
		return;
	if (!strcasecmp(w->text, _("My Computer")) || !strcmp(w->text, COMPUTER_DIR)) {
		navigate_to(COMPUTER_DIR, 1);
		return;
	}
	char exp[1024];
	expand_tilde(w->text, exp, sizeof exp);
	struct stat st;
	if (stat(exp, &st) != 0) {
		ui_message(b_save ? _("Save As") : _("Open"), _("The path doesn't exist."));
		return;
	}
	if (S_ISDIR(st.st_mode))
		navigate_to(exp, 1);
	else if (!b_save && !b_folder)
		pick(exp);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	ui_close(browse);
}

static void header_clicked(Widget *w, int col)
{
	(void)w;
	if (b_sort_col == col)
		b_sort_desc = !b_sort_desc;
	else
		b_sort_col = col, b_sort_desc = 0;
	const char *cur = b_list->value >= 0 && b_list->value < b_n ? b_ents[b_list->value].name : NULL;
	char keep[256];
	snprintf(keep, sizeof keep, "%s", cur ? cur : "");
	browse_fill(*keep ? keep : NULL);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (!browse)
		return;
	switch (id) {
	case BM_OPEN:
		open_item(b_list);
		break;
	case BM_NEWFOLDER:
		create_new_folder();
		break;
	case BM_RENAME:
		start_rename(b_list->value);
		break;
	case BM_DELETE:
		delete_selected();
		break;
	case BM_REFRESH:
		browse_fill(NULL);
		break;
	case BM_HIDDEN:
		b_hidden = !b_hidden;
		prefs_save();
		browse_fill(NULL);
		break;
	case BM_VIEW_ICONS:
	case BM_VIEW_SMALL:
	case BM_VIEW_LIST:
	case BM_VIEW_DETAILS:
		b_view = id == BM_VIEW_ICONS ? UI_VIEW_ICONS
		       : id == BM_VIEW_SMALL ? UI_VIEW_SMALL
		       : id == BM_VIEW_LIST  ? UI_VIEW_LIST
		                             : UI_VIEW_DETAILS;
		prefs_save();
		browse_fill(NULL);
		break;
	case BM_SORT_NAME:
	case BM_SORT_SIZE:
	case BM_SORT_TYPE:
	case BM_SORT_DATE:
		header_clicked(b_list, id - BM_SORT_NAME);
		break;
	}
}

static void list_context(Widget *wd, int item, int x_root, int y_root)
{
	(void)wd;
	end_rename(0);
	int in_comp = !strcmp(b_dir, COMPUTER_DIR);
	if (item >= 0 && !in_comp && (ui_context_mods() & ShiftMask)) {
		b_list->value = -1;
		ui_damage(b_list);
		item = -1;
	}
	if (item >= 0 && item < b_n)
		b_list->value = item;
	static UiMenuItem view_sub[4];
	view_sub[0] = (UiMenuItem){.label = _("Large Icons"), .id = BM_VIEW_ICONS, .radio = 1, .checked = b_view == UI_VIEW_ICONS};
	view_sub[1] = (UiMenuItem){.label = _("Small Icons"), .id = BM_VIEW_SMALL, .radio = 1, .checked = b_view == UI_VIEW_SMALL};
	view_sub[2] = (UiMenuItem){.label = _("List"), .id = BM_VIEW_LIST, .radio = 1, .checked = b_view == UI_VIEW_LIST};
	view_sub[3] = (UiMenuItem){.label = _("Details"), .id = BM_VIEW_DETAILS, .radio = 1, .checked = b_view == UI_VIEW_DETAILS};

	static UiMenuItem sort_sub[4];
	sort_sub[0] = (UiMenuItem){.label = _("Name"), .id = BM_SORT_NAME, .radio = 1, .checked = b_sort_col == 0};
	sort_sub[1] = (UiMenuItem){.label = _("Size"), .id = BM_SORT_SIZE, .radio = 1, .checked = b_sort_col == 1};
	sort_sub[2] = (UiMenuItem){.label = _("Type"), .id = BM_SORT_TYPE, .radio = 1, .checked = b_sort_col == 2};
	sort_sub[3] = (UiMenuItem){.label = _("Date Modified"), .id = BM_SORT_DATE, .radio = 1, .checked = b_sort_col == 3};

	UiMenuItem m[16];
	int n = 0;
	if (item >= 0 && item < b_n) {
		m[n++] = (UiMenuItem){.label = b_ents[item].dir || !b_save ? _("Open") : _("Select"), .id = BM_OPEN, .bold = 1};
		if (!in_comp) {
			m[n++] = (UiMenuItem){.separator = 1};
			m[n++] = (UiMenuItem){.label = _("New Folder"), .id = BM_NEWFOLDER};
			m[n++] = (UiMenuItem){.label = _("Rename"), .id = BM_RENAME};
			m[n++] = (UiMenuItem){.label = _("Delete"), .id = BM_DELETE};
		}
		m[n++] = (UiMenuItem){.separator = 1};
	}
	m[n++] = (UiMenuItem){.label = _("View"), .sub = view_sub, .nsub = 4};
	if (!in_comp)
		m[n++] = (UiMenuItem){.label = _("Sort By"), .sub = sort_sub, .nsub = 4};
	m[n++] = (UiMenuItem){.separator = 1};
	if (!in_comp && item < 0)
		m[n++] = (UiMenuItem){.label = _("New Folder"), .id = BM_NEWFOLDER};
	m[n++] = (UiMenuItem){.label = _("Show Hidden Files"), .id = BM_HIDDEN, .checked = b_hidden};
	m[n++] = (UiMenuItem){.label = _("Refresh"), .id = BM_REFRESH};
	ui_menu(browse, m, n, x_root, y_root, menu_chosen);
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	int ctrl = (state & ControlMask) != 0;
	int alt = (state & Mod1Mask) != 0;
	int shift = (state & ShiftMask) != 0;
	if (b_ac && !b_ac->hidden && uw->focus == b_name && b_ac_n > 0) {
		if (sym == XK_Down) {
			b_ac_sel = (b_ac_sel + 1) % b_ac_n;
			int idx = b_ac_idx[b_ac_sel];
			if (idx >= 0 && idx < b_n)
				ac_set_name(b_ents[idx].name);
			ui_redraw(uw);
			return 1;
		}
		if (sym == XK_Up) {
			b_ac_sel = b_ac_sel <= 0 ? b_ac_n - 1 : b_ac_sel - 1;
			int idx = b_ac_idx[b_ac_sel];
			if (idx >= 0 && idx < b_n)
				ac_set_name(b_ents[idx].name);
			ui_redraw(uw);
			return 1;
		}
		if (sym == XK_Tab) {
			int pick_i = b_ac_sel >= 0 ? b_ac_sel : 0;
			int idx = b_ac_idx[pick_i];
			if (idx >= 0 && idx < b_n)
				ac_set_name(b_ents[idx].name);
			ac_hide();
			return 1;
		}
		if (sym == XK_Escape) {
			ac_hide();
			return 1;
		}
		if (sym == XK_Return || sym == XK_KP_Enter) {
			if (b_ac_sel >= 0) {
				int idx = b_ac_idx[b_ac_sel];
				if (idx >= 0 && idx < b_n)
					ac_set_name(b_ents[idx].name);
				ac_hide();
				return 1;
			}
			ac_hide();
			return 0;
		}
	}
	if (b_rename_idx >= 0) {
		if (sym == XK_Escape) {
			end_rename(0);
			return 1;
		}
		return 0;
	}
	if (sym == XK_F5) {
		browse_fill(NULL);
		return 1;
	}
	if (sym == XK_F2 && b_list->value >= 0 && strcmp(b_dir, COMPUTER_DIR) != 0) {
		start_rename(b_list->value);
		return 1;
	}
	if (sym == XK_Delete && uw->focus == b_list && b_list->value >= 0 && strcmp(b_dir, COMPUTER_DIR) != 0) {
		delete_selected();
		return 1;
	}
	if (alt && sym == XK_Left) {
		go_back();
		return 1;
	}
	if (alt && sym == XK_Right) {
		go_forward();
		return 1;
	}
	if (alt && sym == XK_Up) {
		go_up();
		return 1;
	}
	if (sym == XK_BackSpace && uw->focus == b_list) {
		go_up();
		return 1;
	}
	if (ctrl && shift && (sym == XK_N || sym == XK_n)) {
		create_new_folder();
		return 1;
	}
	if (ctrl && (sym == XK_h || sym == XK_H)) {
		b_hidden = !b_hidden;
		prefs_save();
		browse_fill(NULL);
		return 1;
	}
	if (ctrl && (sym == XK_l || sym == XK_L)) {
		uw->focus = b_path;
		b_path->all_selected = 1;
		ui_redraw(uw);
		return 1;
	}
	return 0;
}

/* ---------- layout ---------- */

static void browse_layout(UiWindow *uw)
{
	ac_hide();
	int W = uw->w, H = uw->h;
	int in_w = ui_text_w(b_in_lbl->text, 0) + 6;
	if (in_w < 58)
		in_w = 58;
	b_in_lbl->x = 10, b_in_lbl->y = 14, b_in_lbl->w = in_w, b_in_lbl->h = 16;

	int tb_w = TB_TOTAL_W;
	b_toolbar->x = W - 10 - tb_w, b_toolbar->y = 10, b_toolbar->w = tb_w, b_toolbar->h = TB_BTN_H;

	b_path->x = 10 + in_w + 4;
	b_path->y = 11;
	b_path->w = b_toolbar->x - 8 - b_path->x;
	if (b_path->w < 100)
		b_path->w = 100;
	b_path->h = 21;

	int places_w = 96;
	int bottom_h = b_type ? 76 : 46;
	int top_y = 40;
	b_places->x = 10;
	b_places->y = top_y;
	b_places->w = places_w;
	b_places->h = H - top_y - 10;

	int rx = 10 + places_w + 8;
	int rw = W - rx - 10;
	b_list->x = rx;
	b_list->y = top_y;
	b_list->w = rw;
	b_list->h = H - top_y - bottom_h - 6;

	/* adjust Name column dynamically so Details view fills nicely */
	int other_cols = 72 + 114 + 132 + UI_SCROLL_W + 8;
	int name_w = rw - other_cols;
	if (name_w < 140)
		name_w = 140;
	b_list->col_w[0] = name_w;

	int bw = ui_text_w(b_ok->text, 0) + 22;
	int cw = ui_text_w(b_cancel->text, 0) + 22;
	if (cw > bw)
		bw = cw;
	if (bw < 80)
		bw = 80;

	int flw = ui_text_w(b_name_lbl->text, 0) + 8;
	if (b_type_lbl) {
		int tlw = ui_text_w(b_type_lbl->text, 0) + 8;
		if (tlw > flw)
			flw = tlw;
		if (flw < 74)
			flw = 74;
	} else if (flw < 46)
		flw = 46;

	int row1_y = b_type ? H - 68 : H - 36;
	int edit_x = rx + flw;
	int edit_w = W - 10 - bw - 8 - edit_x;
	if (edit_w < 100)
		edit_w = 100;

	b_name_lbl->x = rx, b_name_lbl->y = row1_y + 3, b_name_lbl->w = flw - 4, b_name_lbl->h = 16;
	b_name->x = edit_x, b_name->y = row1_y, b_name->w = edit_w, b_name->h = 21;
	b_ok->x = W - 10 - bw, b_ok->y = row1_y - 1, b_ok->w = bw, b_ok->h = 23;

	if (b_type && b_type_lbl) {
		int row2_y = H - 37;
		b_type_lbl->x = rx, b_type_lbl->y = row2_y + 3, b_type_lbl->w = flw - 4, b_type_lbl->h = 16;
		b_type->x = edit_x, b_type->y = row2_y, b_type->w = edit_w, b_type->h = 21;
		b_cancel->x = W - 10 - bw, b_cancel->y = row2_y - 1, b_cancel->w = bw, b_cancel->h = 23;
	} else {
		/* Folder mode: single bottom row with Cancel left of OK */
		b_name->w = W - 10 - bw * 2 - 14 - edit_x;
		if (b_name->w < 80)
			b_name->w = 80;
		b_ok->x = W - 10 - bw * 2 - 6;
		b_cancel->x = W - 10 - bw;
		b_cancel->y = row1_y - 1;
		b_cancel->w = bw;
		b_cancel->h = 23;
	}
}

/* ---------- shared dialog setup ---------- */

static void start_dir(const char *start)
{
	struct stat st;
	char tmp[1024];
	if (start && *start) {
		expand_tilde(start, tmp, sizeof tmp);
		if (stat(tmp, &st) == 0 && !S_ISDIR(st.st_mode)) {
			char *sl = strrchr(tmp, '/');
			if (sl && sl != tmp)
				*sl = 0;
			else if (sl == tmp)
				tmp[1] = 0;
		}
		if (stat(tmp, &st) == 0 && S_ISDIR(st.st_mode) && access(tmp, R_OK) == 0) {
			norm_path(tmp);
			snprintf(b_dir, sizeof b_dir, "%s", tmp);
			return;
		}
	}
	const char *home = getenv("HOME");
	snprintf(b_dir, sizeof b_dir, "%s", home && *home ? home : "/");
}

static UiWindow *create_dialog(UiWindow *owner, const char *def_title, int save, int folder)
{
	const char *title = *b_custom_title ? b_custom_title : def_title;
	int W = 660, H = 450;
	UiWindow *uw = ui_window(title, W, H, 0);
	b_custom_title[0] = 0;
	if (!uw)
		return NULL;
	XSizeHints sh = {.flags = PMinSize, .min_width = 500, .min_height = 350};
	XSetWMNormalHints(ui_display(), uw->xwin, &sh);

	prefs_load();
	init_places();
	b_hist_n = b_hist_pos = 0;
	b_sort_col = 0, b_sort_desc = 0;
	b_glob[0] = 0;
	b_rename_idx = -1;
	b_tb_hover = b_tb_press = b_place_hover = b_place_press = -1;
	b_save = save, b_folder = folder, b_owner = owner;

	uw->on_destroy = browse_gone;
	uw->on_resize = browse_layout;
	uw->on_key = on_key;

	b_in_lbl = ui_add(uw, UI_LABEL, 0, 0, 60, 16, save ? _("Save in:") : _("Look in:"));
	b_path = ui_add(uw, UI_EDIT, 0, 0, 200, 21, "");
	b_path->on_activate = path_entered;

	b_toolbar = ui_add(uw, UI_CUSTOM, 0, 0, TB_TOTAL_W, TB_BTN_H, "");
	b_toolbar->draw = draw_toolbar;
	b_toolbar->event = tb_event;

	b_places = ui_add(uw, UI_CUSTOM, 0, 0, 90, 300, "");
	b_places->draw = draw_places;
	b_places->event = places_event;

	b_list = ui_add(uw, UI_LIST, 0, 0, 400, 300, "");
	b_list->view = b_view;
	b_list->full_row = 1;
	const char *const cols[] = {_("Name"), _("Size"), _("Type"), _("Date Modified")};
	const int widths[] = {210, 72, 114, 132};
	const int right[] = {0, 1, 0, 0};
	ui_list_columns(b_list, cols, widths, right, 4);
	b_list->on_activate = open_item;
	b_list->on_change = item_chosen;
	b_list->on_header = header_clicked;
	b_list->on_context = list_context;

	b_name_lbl = ui_add(uw, UI_LABEL, 0, 0, 80, 16, folder ? _("Folder:") : _("File name:"));
	b_name = ui_add(uw, UI_EDIT, 0, 0, 200, 21, "");
	b_name->on_activate = save ? save_clicked : ok_clicked;
	b_name->on_change = name_changed;
	b_name->on_blur = name_blur;

	b_ok = ui_add(uw, UI_BUTTON, 0, 0, 80, 23, save ? _("Save") : folder ? _("OK") : _("Open"));
	b_ok->is_default = 1;
	b_ok->on_change = save ? save_clicked : ok_clicked;

	if (!folder) {
		b_type_lbl = ui_add(uw, UI_LABEL, 0, 0, 80, 16, save ? _("Save as type:") : _("Files of type:"));
		b_type = ui_add(uw, UI_COMBO, 0, 0, 200, 21, "");
		b_type->on_change = type_changed;
	} else {
		b_type_lbl = NULL;
		b_type = NULL;
	}

	b_cancel = ui_add(uw, UI_BUTTON, 0, 0, 80, 23, _("Cancel"));
	b_cancel->is_cancel = 1;
	b_cancel->on_change = cancel_clicked;

	/* inline rename edit overlay */
	b_rename = ui_add(uw, UI_EDIT, 0, 0, 140, 21, "");
	b_rename->hidden = 1;
	b_rename->on_activate = rename_enter;
	b_rename->on_escape = rename_escape;
	b_rename->on_blur = rename_blur;

	/* filename autocomplete popup (added last so it renders and hit-tests above b_list) */
	b_ac = ui_add(uw, UI_CUSTOM, 0, 0, 200, 20, "");
	b_ac->hidden = 1;
	b_ac->draw = draw_ac;
	b_ac->event = ac_event;

	return uw;
}

/* ---------- public entry points ---------- */

void file_save_as(UiWindow *owner, const char *start, const char *name, const char *const *types,
                  const char *const *exts, int ntypes, int type, void (*cb)(const char *path, int type))
{
	if (browse) {
		XRaiseWindow(ui_display(), browse->xwin);
		return;
	}
	browse = create_dialog(owner, _("Save As"), 1, 0);
	if (!browse)
		return;
	b_saved = cb;
	b_picked = NULL;
	b_default_icon = "text-x-generic";
	b_has_open_exts = 0;
	if (ntypes > 16)
		ntypes = 16;
	for (int i = 0; i < ntypes; i++)
		snprintf(b_save_exts[i], sizeof b_save_exts[i], "%s", exts[i] ? exts[i] : "");
	ui_set_items(b_type, types, ntypes);
	b_type->value = type >= 0 && type < ntypes ? type : 0;
	b_filter[0] = (b_type->value < ntypes && *b_save_exts[b_type->value]) ? b_save_exts[b_type->value] : NULL;
	b_filter[1] = NULL;
	b_exts = b_filter[0] ? b_filter : NULL;

	ui_set_text(b_name, name ? name : "");
	browse_layout(browse);
	start_dir(start);
	navigate_to(b_dir, 1);

	browse->focus = b_name;
	const char *dot = name ? strrchr(name, '.') : NULL;
	if (dot && dot != name)
		ui_edit_select(b_name, 0, (int)(dot - name));
	else
		b_name->all_selected = 1;

	if (owner)
		XSetTransientForHint(ui_display(), browse->xwin, owner->xwin);
	ui_show(browse);
}

static void browse_open(UiWindow *owner, const char *title, const char *start, const char *const *exts,
                        const char *icon, int folder, void (*picked)(const char *path))
{
	if (browse) {
		XRaiseWindow(ui_display(), browse->xwin);
		return;
	}
	browse = create_dialog(owner, title, 0, folder);
	if (!browse)
		return;
	b_picked = picked;
	b_saved = NULL;
	b_default_icon = icon ? icon : "text-x-generic";
	b_has_open_exts = 0;
	b_open_all = 0;
	if (exts && !folder) {
		int k = 0;
		for (; exts[k] && k < MAX_EXTS; k++) {
			snprintf(b_open_exts_buf[k], sizeof b_open_exts_buf[k], "%s", exts[k]);
			b_open_exts[k] = b_open_exts_buf[k];
		}
		b_open_exts[k] = NULL;
		b_has_open_exts = k > 0;
	}
	if (!folder && b_type) {
		if (b_has_open_exts) {
			char sup[256];
			int r = snprintf(sup, sizeof sup - 2, "%s (", _("Supported Files"));
			size_t o = r > 0 ? ((size_t)r < sizeof sup - 2 ? (size_t)r : sizeof sup - 3) : 0;
			for (int k = 0; b_open_exts[k] && o + 8 < sizeof sup; k++) {
				if (k > 0) {
					r = snprintf(sup + o, sizeof sup - 2 - o, "; ");
					if (r > 0 && (size_t)r < sizeof sup - 2 - o)
						o += (size_t)r;
					else
						break;
				}
				if (k >= 5) {
					r = snprintf(sup + o, sizeof sup - 2 - o, "...");
					if (r > 0 && (size_t)r < sizeof sup - 2 - o)
						o += (size_t)r;
					break;
				}
				r = snprintf(sup + o, sizeof sup - 2 - o, "*%s", b_open_exts[k]);
				if (r > 0 && (size_t)r < sizeof sup - 2 - o)
					o += (size_t)r;
				else
					break;
			}
			snprintf(sup + o, sizeof sup - o, ")");
			const char *const items[] = {sup, _("All Files (*.*)")};
			ui_set_items(b_type, items, 2);
			b_type->value = 0;
		} else {
			const char *const items[] = {_("All Files (*.*)")};
			ui_set_items(b_type, items, 1);
			b_type->value = 0;
			b_open_all = 1;
		}
	}

	browse_layout(browse);
	start_dir(start);
	navigate_to(b_dir, 1);
	browse->focus = b_list;

	if (owner)
		XSetTransientForHint(ui_display(), browse->xwin, owner->xwin);
	ui_show(browse);
}

void file_browse(UiWindow *owner, const char *start, const char *const *exts, const char *icon,
                 void (*picked)(const char *path))
{
	browse_open(owner, _("Open"), start, exts, icon, 0, picked);
}

void folder_browse(UiWindow *owner, const char *start, void (*picked)(const char *path))
{
	browse_open(owner, _("Browse for Folder"), start, NULL, "folder", 1, picked);
}

int file_dialog_open(void)
{
	return browse != NULL;
}

void file_browse_close(UiWindow *owner)
{
	if (browse && b_owner == owner)
		ui_close(browse);
}
