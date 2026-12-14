/* The file dialog: files' icons and descriptions, the Places Bar, and the toolbar. */
#include "browse_internal.h"
#include "config.h"
#include "i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

/* ---------- file icons, types, and formatting ---------- */

void b_describe_file(const char *name, int is_dir, mode_t mode, const char **icon, char *desc, size_t dn)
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

void b_fmt_size(off_t sz, char *out, size_t n)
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

void b_fmt_date(time_t t, char *out, size_t n)
{
	if (!t) {
		out[0] = 0;
		return;
	}
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(out, n, "%x %H:%M", &tm);
}

int b_cmp_entry(const void *pa, const void *pb)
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

void b_expand_tilde(const char *in, char *out, size_t n)
{
	if (in[0] == '~' && (in[1] == 0 || in[1] == '/')) {
		const char *home = getenv("HOME");
		snprintf(out, n, "%s%s", home ? home : "", in + 1);
	} else
		snprintf(out, n, "%s", in);
}

void b_norm_path(char *p)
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

void b_init_places(void)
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

void b_draw_places(Widget *wd, Surface *s)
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

int b_places_event(Widget *wd, XEvent *e)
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
			b_end_rename(0);
			b_navigate_to(b_places_list[p].path, 1);
		}
		return 1;
	}
	return 0;
}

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

void b_draw_toolbar(Widget *wd, Surface *s)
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
	ui_menu(b_win, m, (int)(sizeof m / sizeof *m), x_root, y_root, b_menu_chosen);
}

int b_tb_event(Widget *wd, XEvent *e)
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
			b_end_rename(0);
			if (p == TB_BACK)
				b_go_back();
			else if (p == TB_FWD)
				b_go_forward();
			else if (p == TB_UP)
				b_go_up();
			else if (p == TB_NEWDIR)
				b_create_new_folder();
			else if (p == TB_REFRESH)
				b_browse_fill(NULL);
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
