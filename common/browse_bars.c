/* The file dialog: files' icons and descriptions, and the toolbar band. */
#include "browse_internal.h"
#include "toolband.h"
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
	    {"ods", "x-office-spreadsheet", "Spreadsheet"},
	    {"xlsx", "x-office-spreadsheet", "Spreadsheet"},
	    {"xlsm", "x-office-spreadsheet", "Spreadsheet"},
	    {"xls", "x-office-spreadsheet", "Spreadsheet"},
	    {"csv", "x-office-spreadsheet", "Spreadsheet"},
	    {"odp", "x-office-presentation", "Presentation"},
	    {"pptx", "x-office-presentation", "Presentation"},
	    {"ppsx", "x-office-presentation", "Presentation"},
	    {"ppt", "x-office-presentation", "Presentation"},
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
	else {
		int gb = sz >= 1024LL * 1024 * 1024;
		char num[32];
		i18n_number(num, sizeof num, (double)sz / (gb ? 1024.0 * 1024.0 * 1024.0 : 1024.0 * 1024.0), gb ? 2 : 1);
		snprintf(out, n, "%s %s", num, gb ? "GB" : "MB");
	}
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
		r = i18n_collate(a->type_desc, b->type_desc);
		break;
	case 3:
		r = a->mtime < b->mtime ? -1 : a->mtime > b->mtime ? 1 : 0;
		break;
	case 4:   /* (a search's: where it is) */
		r = a->path && b->path ? i18n_natural(a->path, b->path) : 0;
		break;
	}
	if (r == 0)
		r = i18n_natural(a->name, b->name);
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

/* ---------- the toolbar band ---------- */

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

static int tb_btn_w(int i)
{
	if (i == TB_SEP1 || i == TB_SEP2)
		return 12;
	if (i == TB_BACK)
		return 6 + 20 + 5 + font_width(ui_font(0), _("Back"), -1) + 7;
	if (i == TB_NEWDIR)
		return 6 + 20 + 5 + font_width(ui_font(0), _("New folder"), -1) + 7;
	if (i == TB_VIEW)
		return 6 + 20 + 4 + 7 + 6;
	return 6 + 20 + 6;
}

static int tb_btn_x(const Widget *wd, int i)
{
	int x = wd->x + 6;
	for (int k = 0; k < i; k++)
		x += tb_btn_w(k);
	return x;
}

void b_draw_toolbar(Widget *wd, Surface *s)
{
	static const int which[TB_COUNT] = {BAND_BACK, BAND_FWD, BAND_UP, 0, BAND_NEWFOLDER, 0, BAND_VIEWS};
	band_draw(s, wd->x, wd->y, wd->w, wd->h);
	int by = wd->y + (wd->h - 1 - BAND_BTN_H) / 2;
	BFont *f = ui_font(0);
	for (int i = 0; i < TB_COUNT; i++) {
		int bx = tb_btn_x(wd, i), bw = tb_btn_w(i);
		if (i == TB_SEP1 || i == TB_SEP2) {
			band_sep(s->pm, bx + 5, by + 3, 22);
			continue;
		}
		int on = !tb_disabled(i), down = on && i == b_tb_press && i == b_tb_hover;
		if (down || (on && i == b_tb_hover))
			band_button(s, bx, by, bw, BAND_BTN_H, down);
		band_glyph(which[i], s, bx + 6, by + 4, on);
		if (i == TB_BACK || i == TB_NEWDIR)
			font_draw(f, s, bx + 31, by + (BAND_BTN_H - font_height(f)) / 2 + font_ascent(f), on ? C_TEXT : band_text_off(),
			          i == TB_BACK ? _("Back") : _("New folder"), -1);
	}
}

static int tb_hit(const Widget *wd, int x, int y)
{
	if (y < wd->y || y >= wd->y + wd->h)
		return -1;
	for (int i = 0; i < TB_COUNT; i++) {
		int bx = tb_btn_x(wd, i), bw = tb_btn_w(i);
		if (x >= bx && x < bx + bw)
			return i == TB_SEP1 || i == TB_SEP2 ? -1 : i;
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
			else if (p == TB_VIEW) {
				int rx, ry;
				ui_root_off(wd, tb_btn_x(wd, TB_VIEW) - wd->x, wd->h - 3, &rx, &ry);
				open_view_menu(rx, ry);
			}
		}
		return 1;
	}
	return 0;
}
