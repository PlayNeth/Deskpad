/* What the wizard runs as a child of its own (deskpad-scanner --<what> ...), so the window never waits on it:
 *
 *     --to-jpeg <in> <out>         a scan (PNG) made a JPEG
 *     --rotate <file> <quarters>   a picture turned round (clockwise), in place: JPEG or PNG
 *     --fake-scanimage ...         a scanner of our own: answers what the wizard asks scanimage (-f, -A, a scan with
 *                                  -p and -o), scanning a test page it draws itself
 *     --fake-gphoto2 ...           a camera of our own: --auto-detect, --list-files, --get-thumbnail, --get-file and
 *                                  --delete-file, its pictures made by us (in <runtime dir>/deskpad-scanner-fake-<uid>)
 *
 * The fake ones are for DESKPAD_SCANNER_FAKE=1: every page of the wizard can be tried, and looked at, without a
 * scanner or a camera, through the same children and the same reading of what they say as the real tools'.
 */
#define _GNU_SOURCE
#include "scanner.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <png.h>
#include <setjmp.h>
#include <stdio.h>
#include <jpeglib.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---------- writing pictures ---------- */

typedef struct { struct jpeg_error_mgr mgr; jmp_buf out; } JpegErr;

static void jpeg_gave_up(j_common_ptr c)
{
	longjmp(((JpegErr *)c->err)->out, 1);
}

/* (exif: a camera's Exif block (APP1, "Exif" and all) to carry over, or NULL) */
static int save_jpeg_exif(const char *path, const uint32_t *px, int w, int h, int gray, const uint8_t *exif, size_t exif_len)
{
	FILE *f = fopen(path, "wb");
	uint8_t *row = malloc((size_t)w * 3);
	int ok = 0;
	if (f && row) {
		struct jpeg_compress_struct c;
		JpegErr err;
		c.err = jpeg_std_error(&err.mgr);
		err.mgr.error_exit = jpeg_gave_up;
		if (!setjmp(err.out)) {
			jpeg_create_compress(&c);
			jpeg_stdio_dest(&c, f);
			c.image_width = (unsigned)w, c.image_height = (unsigned)h;
			c.input_components = gray ? 1 : 3, c.in_color_space = gray ? JCS_GRAYSCALE : JCS_RGB;
			jpeg_set_defaults(&c);
			jpeg_set_quality(&c, 92, TRUE);
			if (exif)
				c.write_JFIF_header = FALSE;   /* (Exif's APP1 first, as cameras write it) */
			jpeg_start_compress(&c, TRUE);
			if (exif)
				jpeg_write_marker(&c, JPEG_APP0 + 1, exif, (unsigned)exif_len);
			for (int y = 0; y < h; y++) {
				const uint32_t *s = px + (size_t)y * (size_t)w;
				for (int x = 0; x < w; x++)
					if (gray)
						row[x] = (uint8_t)(s[x] >> 8);
					else
						row[x * 3] = (uint8_t)(s[x] >> 16), row[x * 3 + 1] = (uint8_t)(s[x] >> 8), row[x * 3 + 2] = (uint8_t)s[x];
				uint8_t *r = row;
				jpeg_write_scanlines(&c, &r, 1);
			}
			jpeg_finish_compress(&c);
			ok = 1;
		}
		jpeg_destroy_compress(&c);
	}
	free(row);
	if (f && fclose(f) != 0)
		ok = 0;
	return ok ? 0 : -1;
}

static int save_jpeg(const char *path, const uint32_t *px, int w, int h, int gray)
{
	return save_jpeg_exif(path, px, w, h, gray, NULL, 0);
}

/* a JPEG's Exif block (the APP1 segment's contents), with what no longer holds once the pixels are turned taken out:
   its orientation made "as it is" (the turn is in the pixels now) and its thumbnail (IFD1, not turned) cut off;
   0 when there's none (or it isn't one we can read safely) */
static size_t read_exif(const char *path, uint8_t *out, size_t max)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	size_t got = 0;
	uint8_t m[4];
	if (fread(m, 1, 2, f) == 2 && m[0] == 0xff && m[1] == 0xd8)
		while (fread(m, 1, 4, f) == 4 && m[0] == 0xff && m[1] != 0xda && m[1] != 0xd9) {
			size_t len = (size_t)(m[2] << 8 | m[3]);
			if (len < 2)
				break;
			len -= 2;
			if (m[1] == 0xe1 && len >= 14 && len <= max) {
				if (fread(out, 1, len, f) != len)
					break;
				if (!memcmp(out, "Exif\0\0", 6)) {
					got = len;
					break;
				}
				continue;
			}
			if (fseek(f, (long)len, SEEK_CUR) != 0)
				break;
		}
	fclose(f);
	if (!got)
		return 0;
	uint8_t *t = out + 6;   /* (the TIFF part: its offsets count from here) */
	size_t tl = got - 6;
	int le = t[0] == 'I' && t[1] == 'I';
	if (!le && !(t[0] == 'M' && t[1] == 'M'))
		return 0;
#define U16(p) (le ? (unsigned)((p)[0] | (p)[1] << 8) : (unsigned)((p)[0] << 8 | (p)[1]))
#define U32(p) (le ? ((uint32_t)(p)[0] | (uint32_t)(p)[1] << 8 | (uint32_t)(p)[2] << 16 | (uint32_t)(p)[3] << 24) \
                   : ((uint32_t)(p)[0] << 24 | (uint32_t)(p)[1] << 16 | (uint32_t)(p)[2] << 8 | (uint32_t)(p)[3]))
	uint32_t ifd = U32(t + 4);
	if (ifd < 8 || ifd + 2 > tl)
		return 0;
	unsigned n = U16(t + ifd);
	if (ifd + 2 + (size_t)n * 12 + 4 > tl)
		return 0;
	for (unsigned i = 0; i < n; i++) {
		uint8_t *e = t + ifd + 2 + (size_t)i * 12;
		if (U16(e) == 0x0112 && U16(e + 2) == 3) {   /* (Orientation, a SHORT: 1, as it is) */
			e[8] = le ? 1 : 0, e[9] = le ? 0 : 1;
		}
	}
	memset(t + ifd + 2 + (size_t)n * 12, 0, 4);   /* (no IFD1: the thumbnail would be the old way round) */
#undef U16
#undef U32
	return got;
}

static int save_png(const char *path, const uint32_t *px, int w, int h, int gray)
{
	int comp = gray ? 1 : 3;
	uint8_t *buf = malloc((size_t)w * (size_t)h * (size_t)comp);
	if (!buf)
		return -1;
	for (size_t i = 0, n = (size_t)w * (size_t)h; i < n; i++)
		if (gray)
			buf[i] = (uint8_t)(px[i] >> 8);
		else
			buf[i * 3] = (uint8_t)(px[i] >> 16), buf[i * 3 + 1] = (uint8_t)(px[i] >> 8), buf[i * 3 + 2] = (uint8_t)px[i];
	png_image p;
	memset(&p, 0, sizeof p);
	p.version = PNG_IMAGE_VERSION;
	p.width = (png_uint_32)w, p.height = (png_uint_32)h;
	p.format = gray ? PNG_FORMAT_GRAY : PNG_FORMAT_RGB;
	int ok = png_image_write_to_file(&p, path, 0, buf, w * comp, NULL);
	png_image_free(&p);
	free(buf);
	return ok ? 0 : -1;
}

static int is_jpeg_name(const char *path)
{
	const char *dot = strrchr(path, '.');
	return dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"));
}

int picture_save(const char *path, const uint32_t *px, int w, int h, int gray)
{
	return is_jpeg_name(path) ? save_jpeg(path, px, w, h, gray) : save_png(path, px, w, h, gray);
}

static int all_gray(const Image *img)
{
	for (size_t i = 0, n = (size_t)img->w * (size_t)img->h; i < n; i++) {
		uint32_t p = img->px[i];
		if ((p >> 16 & 255) != (p >> 8 & 255) || (p >> 8 & 255) != (p & 255))
			return 0;
	}
	return 1;
}

static int to_jpeg(const char *in, const char *out)
{
	Image img = {0};
	if (image_load(in, &img) != 0) {
		fprintf(stderr, "%s: the picture couldn't be read\n", in);
		return 1;
	}
	int r = save_jpeg(out, img.px, img.w, img.h, all_gray(&img));
	free(img.px);
	if (r != 0) {
		fprintf(stderr, "%s: %s\n", out, strerror(errno));
		unlink(out);
		return 1;
	}
	return 0;
}

static int rotate_file(const char *path, int quarters)
{
	quarters &= 3;
	Image img = {0};
	if (!quarters)
		return 0;
	if (image_load(path, &img) != 0) {
		fprintf(stderr, "%s: the picture couldn't be read\n", path);
		return 1;
	}
	int w = img.w, h = img.h, nw = quarters == 2 ? w : h;
	uint32_t *o = malloc((size_t)w * (size_t)h * sizeof *o);
	if (!o) {
		free(img.px);
		return 1;
	}
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int nx = quarters == 1 ? h - 1 - y : quarters == 2 ? w - 1 - x : y;
			int ny = quarters == 1 ? x : quarters == 2 ? h - 1 - y : w - 1 - x;
			o[(size_t)ny * (size_t)nw + (size_t)nx] = img.px[(size_t)y * (size_t)w + (size_t)x];
		}
	char tmp[PATH_MAX + 16];
	snprintf(tmp, sizeof tmp, "%s.turning", path);
	Image turned = {nw, quarters == 2 ? h : w, o};
	int gray = all_gray(&turned);
	static uint8_t exif[65533];   /* (a camera's date, settings and so on, kept) */
	size_t exif_len = is_jpeg_name(path) ? read_exif(path, exif, sizeof exif) : 0;
	int r = is_jpeg_name(path) ? save_jpeg_exif(tmp, o, turned.w, turned.h, gray, exif_len ? exif : NULL, exif_len)
	                           : save_png(tmp, o, turned.w, turned.h, gray);
	free(o);
	free(img.px);
	if (r != 0 || rename(tmp, path) != 0) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		unlink(tmp);
		return 1;
	}
	return 0;
}

/* ---------- drawing the fake pictures ---------- */

/* a 5x7 letter for each of these, a row a byte (the high bit of five the left) */
static const char font_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";
static const unsigned char font_rows[][7] = {
	{14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}, {14, 17, 16, 16, 16, 17, 14}, {30, 17, 17, 17, 17, 17, 30},
	{31, 16, 16, 30, 16, 16, 31}, {31, 16, 16, 30, 16, 16, 16}, {14, 17, 16, 23, 17, 17, 15}, {17, 17, 17, 31, 17, 17, 17},
	{14, 4, 4, 4, 4, 4, 14},      {7, 2, 2, 2, 2, 18, 12},      {17, 18, 20, 24, 20, 18, 17}, {16, 16, 16, 16, 16, 16, 31},
	{17, 27, 21, 21, 17, 17, 17}, {17, 17, 25, 21, 19, 17, 17}, {14, 17, 17, 17, 17, 17, 14}, {30, 17, 17, 30, 16, 16, 16},
	{14, 17, 17, 17, 21, 18, 13}, {30, 17, 17, 30, 20, 18, 17}, {15, 16, 16, 14, 1, 1, 30},   {31, 4, 4, 4, 4, 4, 4},
	{17, 17, 17, 17, 17, 17, 14}, {17, 17, 17, 17, 17, 10, 4},  {17, 17, 17, 21, 21, 21, 10}, {17, 17, 10, 4, 10, 17, 17},
	{17, 17, 17, 10, 4, 4, 4},    {31, 1, 2, 4, 8, 16, 31},     {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},
	{14, 17, 1, 2, 4, 8, 31},     {31, 2, 4, 2, 1, 17, 14},     {2, 6, 10, 18, 31, 2, 2},     {31, 16, 30, 1, 1, 17, 14},
	{6, 8, 16, 30, 17, 17, 14},   {31, 1, 2, 4, 8, 8, 8},       {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 2, 12},
	{0, 0, 0, 31, 0, 0, 0},
};

/* is (x, y) on a letter of text set at (tx, ty), each dot `dot` big (in whatever units the caller's in)? */
static int on_text(double x, double y, double tx, double ty, double dot, const char *text)
{
	if (y < ty || y >= ty + 7 * dot || x < tx)
		return 0;
	int col = (int)((x - tx) / dot), row = (int)((y - ty) / dot), ch = col / 6, bit = col % 6;
	if (ch >= (int)strlen(text) || bit == 5)
		return 0;
	const char *at = strchr(font_chars, text[ch]);
	if (!at || text[ch] == ' ' || !text[ch])
		return 0;
	return font_rows[at - font_chars][row] >> (4 - bit) & 1;
}

static uint32_t rgb(int r, int g, int b)
{
	r = r < 0 ? 0 : r > 255 ? 255 : r, g = g < 0 ? 0 : g > 255 ? 255 : g, b = b < 0 ? 0 : b > 255 ? 255 : b;
	return 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

/* a landscape (sky, sun, hills, a lake) in the box (x0, y0)-(x1, y1); its colours turned by `hue` (0-5) */
static uint32_t landscape(double x, double y, double x0, double y0, double x1, double y1, int hue)
{
	double u = (x - x0) / (x1 - x0), v = (y - y0) / (y1 - y0);
	double sx = 0.2 + 0.12 * hue, sy = 0.25, dx = (u - sx) * (x1 - x0), dy = (v - sy) * (y1 - y0), r = (y1 - y0) * 0.09;
	double hill = 0.55 + 0.08 * sin(u * 7 + hue) + 0.05 * sin(u * 17 + hue * 2);
	static const int skies[6][3] = {{90, 150, 230}, {240, 150, 90}, {120, 90, 200}, {80, 180, 200}, {230, 110, 140}, {100, 160, 120}};
	const int *sk = skies[hue % 6];
	if (v > 0.8)   /* (the lake: the sky again, darker, in ripples) */
		return rgb(sk[0] / 2 + (int)(20 * sin(y * 1.3)), sk[1] / 2 + 20, sk[2] / 2 + 40);
	if (v > hill)
		return rgb(40 + hue * 12, 120 + (int)(50 * (v - hill) * 3), 50);
	if (dx * dx + dy * dy < r * r)
		return rgb(255, 220, 60);
	return rgb(sk[0] + (int)(v * 100), sk[1] + (int)(v * 70), sk[2] + (int)(v * 20));
}

/* the test page, at (x, y) millimetres on the glass (A4, 215.9 x 297) */
static uint32_t test_page(double x, double y)
{
	if (on_text(x, y, 20, 14, 1.8, "DESKPAD TEST PAGE"))
		return rgb(10, 36, 106);
	if (y >= 40 && y < 70 && x >= 20 && x < 196) {   /* (the colour bars) */
		static const uint32_t bars[8] = {0xffc8c8c8, 0xffffff00, 0xff00ffff, 0xff00c000, 0xffff00ff, 0xffe00000, 0xff0000e0, 0xff000000};
		int b = (int)((x - 20) / 22);
		return bars[b < 0 ? 0 : b > 7 ? 7 : b];
	}
	if (y >= 74 && y < 86 && x >= 20 && x < 196) {   /* (the grey ramp) */
		int g = (int)((x - 20) * 255 / 176);
		return rgb(g, g, g);
	}
	if (y >= 94 && y < 194 && x >= 20 && x < 196)
		return landscape(x, y, 20, 94, 196, 194, 0);
	if (y >= 204 && y < 264) {
		double cx = x - 60, cy = y - 234, d = sqrt(cx * cx + cy * cy);
		if (d < 30)   /* (a target: rings) */
			return (int)(d / 3) & 1 ? rgb(255, 255, 255) : rgb(200, 30, 30);
		if (x >= 110 && x < 196) {   /* (lines closer and closer: how fine it sees) */
			double gap = 0.3 + (196 - x) / 86 * 2.5;
			return fmod(y - 204, gap * 2) < gap ? rgb(0, 0, 0) : rgb(255, 255, 255);
		}
	}
	if (on_text(x, y, 20, 276, 0.9, "SCANNER AND CAMERA WIZARD"))
		return rgb(90, 90, 90);
	return rgb(255, 255, 255);
}

/* ---------- the fake scanner ---------- */

#define FAKE_SCANNER "fake:flatbed"
#define BED_W 215.9
#define BED_H 297.0

static int fake_scanimage(int argc, char **argv)
{
	const char *dev = NULL, *mode = "Color", *out = NULL, *fmt = NULL;
	int dpi = 300, progress = 0, list = 0, all = 0;
	double l = 0, t = 0, w = BED_W, h = BED_H;
	for (int i = 0; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
		if (!strcmp(a, "-d"))
			dev = v, i++;
		else if (!strcmp(a, "--mode"))
			mode = v, i++;
		else if (!strcmp(a, "--resolution"))
			dpi = atoi(v), i++;
		else if (!strcmp(a, "-o"))
			out = v, i++;
		else if (!strcmp(a, "-f"))
			fmt = v, i++;
		else if (!strcmp(a, "-l"))
			l = strtod(v, NULL), i++;
		else if (!strcmp(a, "-t"))
			t = strtod(v, NULL), i++;
		else if (!strcmp(a, "-x"))
			w = strtod(v, NULL), i++;
		else if (!strcmp(a, "-y"))
			h = strtod(v, NULL), i++;
		else if (!strcmp(a, "-p"))
			progress = 1;
		else if (!strcmp(a, "-L"))
			list = 1;
		else if (!strcmp(a, "-A"))
			all = 1;
	}
	usleep(300000);   /* (a scanner takes a moment to answer) */
	if (fmt) {
		for (const char *p = fmt; *p; p++) {
			if (*p != '%' || !p[1]) {
				putchar(*p);
				continue;
			}
			switch (*++p) {
			case 'd': fputs(FAKE_SCANNER, stdout); break;
			case 'v': fputs("Deskpad", stdout); break;
			case 'm': fputs("Test Scanner", stdout); break;
			case 't': fputs("flatbed scanner", stdout); break;
			case 'i': putchar('0'); break;
			case 'n': putchar('\n'); break;
			default: putchar(*p); break;
			}
		}
		return 0;
	}
	if (list) {
		printf("device `%s' is a Deskpad Test Scanner flatbed scanner\n", FAKE_SCANNER);
		return 0;
	}
	if (dev && strcmp(dev, FAKE_SCANNER) != 0) {
		fprintf(stderr, "scanimage: open of device %s failed: Invalid argument\n", dev);
		return 1;
	}
	if (all) {
		printf("\nAll options specific to device `%s':\n  Scan Mode:\n"
		       "    --mode Lineart|Gray|Color [Color]\n        Selects the scan mode (e.g., lineart, monochrome, or color).\n"
		       "    --resolution 50..1200dpi [300]\n        Sets the resolution of the scanned image.\n"
		       "  Geometry:\n    -l 0..%.1fmm [0]\n        Top-left x position of scan area.\n"
		       "    -t 0..%.1fmm [0]\n        Top-left y position of scan area.\n"
		       "    -x 0..%.1fmm [%.1f]\n        Width of scan-area.\n    -y 0..%.1fmm [%.1f]\n        Height of scan-area.\n",
		       FAKE_SCANNER, BED_W, BED_H, BED_W, BED_W, BED_H, BED_H);
		return 0;
	}
	if (!out) {
		fprintf(stderr, "scanimage: no output file (the fake scanner writes with -o only)\n");
		return 1;
	}
	if (dpi < 50)
		dpi = 50;
	int px_dpi = dpi > 600 ? 600 : dpi;   /* (no more than 600 drawn: a fake doesn't need 1200's 140 megapixels) */
	if (l < 0)
		l = 0;
	if (t < 0)
		t = 0;
	if (l + w > BED_W)
		w = BED_W - l;
	if (t + h > BED_H)
		h = BED_H - t;
	int pw = (int)(w / 25.4 * px_dpi + 0.5), ph = (int)(h / 25.4 * px_dpi + 0.5);
	if (pw < 1 || ph < 1) {
		fprintf(stderr, "scanimage: the area is empty\n");
		return 1;
	}
	uint32_t *px = malloc((size_t)pw * (size_t)ph * sizeof *px);
	if (!px)
		return 1;
	int gray = strcasestr(mode, "gray") || strcasestr(mode, "grey"), lineart = strcasestr(mode, "lineart") != NULL;
	/* (as long as a slow scanner takes, more or less: under a second for a preview, a few for a page) */
	long total_us = 400000 + (long)pw * ph / 4, chunk = ph / 40 > 0 ? ph / 40 : 1;
	for (int y = 0; y < ph; y++) {
		double my = t + (y + 0.5) * 25.4 / px_dpi;
		for (int x = 0; x < pw; x++) {
			uint32_t c = test_page(l + (x + 0.5) * 25.4 / px_dpi, my);
			if (gray || lineart) {
				int g = (int)((c >> 16 & 255) * 30 + (c >> 8 & 255) * 59 + (c & 255) * 11) / 100;
				if (lineart)
					g = g < 128 ? 0 : 255;
				c = rgb(g, g, g);
			}
			px[(size_t)y * (size_t)pw + (size_t)x] = c;
		}
		if (y % chunk == chunk - 1 || y == ph - 1) {
			if (progress)
				fprintf(stderr, "Progress: %.1f%%\n", (y + 1) * 100.0 / ph);
			usleep((useconds_t)(total_us * chunk / ph));
		}
	}
	int r = save_png(out, px, pw, ph, gray || lineart);
	free(px);
	if (r != 0) {
		fprintf(stderr, "scanimage: %s: %s\n", out, strerror(errno));
		return 1;
	}
	return 0;
}

/* ---------- the fake camera ---------- */

#define FAKE_PORT "usb:001,099"
#define FAKE_FOLDER "/store_00010001/DCIM/100DESKP"

static void camera_dir(char *out, size_t n)
{
	const char *run = getenv("XDG_RUNTIME_DIR");
	snprintf(out, n, "%s/deskpad-scanner-fake-%d", run && *run ? run : "/tmp", (int)getuid());
}

static int by_name(const struct dirent **a, const struct dirent **b)
{
	return strcmp((*a)->d_name, (*b)->d_name);
}

static int jpg_only(const struct dirent *d)
{
	return d->d_name[0] != '.' && is_jpeg_name(d->d_name);
}

static int camera_files(struct dirent ***list)
{
	char dir[PATH_MAX];
	camera_dir(dir, sizeof dir);
	return scandir(dir, list, jpg_only, by_name);
}

static void free_files(struct dirent **list, int n)
{
	for (int i = 0; i < n; i++)
		free(list[i]);
	free(list);
}

void fake_camera_ready(void)
{
	char dir[PATH_MAX], path[PATH_MAX + 32];
	camera_dir(dir, sizeof dir);
	mkdir(dir, 0700);
	struct dirent **list;
	int n = camera_files(&list);
	if (n > 0) {
		free_files(list, n);
		return;
	}
	if (n == 0)
		free(list);
	for (int k = 1; k <= 7; k++) {   /* (seven pictures, the fourth stood on end: one to turn round) */
		int w = k == 4 ? 480 : 640, h = k == 4 ? 640 : 480;
		uint32_t *px = malloc((size_t)w * (size_t)h * sizeof *px);
		if (!px)
			return;
		char num[8];
		snprintf(num, sizeof num, "%d", k);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				uint32_t c = landscape(x, y, 0, 0, w, h, k - 1);
				if (on_text(x, y, 24, 24, 10, num))
					c = rgb(255, 255, 255);
				else if (on_text(x, y, 22, 22, 10, num) || on_text(x, y, 20, h - 34, 3, "DESKPAD TEST CAMERA"))
					c = rgb(20, 20, 20);
				px[(size_t)y * (size_t)w + (size_t)x] = c;
			}
		snprintf(path, sizeof path, "%s/IMG_%04d.JPG", dir, k);
		save_jpeg(path, px, w, h, 0);
		free(px);
	}
}

/* "1-3,5": is n in it? */
static int in_ranges(const char *list, int n)
{
	for (const char *p = list; *p;) {
		int a = atoi(p), b = a;
		p += strspn(p, "0123456789");
		if (*p == '-') {
			b = atoi(p + 1);
			p++;
			p += strspn(p, "0123456789");
		}
		if (n >= a && n <= b)
			return 1;
		if (*p == ',')
			p++;
		else if (*p)
			break;
	}
	return 0;
}

static int copy_file(const char *from, const char *to)
{
	int in = open(from, O_RDONLY | O_CLOEXEC), out = in >= 0 ? open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
	char buf[65536];
	ssize_t r = -1;
	while (out >= 0 && (r = read(in, buf, sizeof buf)) > 0)
		if (write(out, buf, (size_t)r) != r) {
			r = -1;
			break;
		}
	if (in >= 0)
		close(in);
	if (out >= 0 && close(out) != 0)
		r = -1;
	return r == 0 ? 0 : -1;
}

static int fake_gphoto2(int argc, char **argv)
{
	const char *port = NULL, *thumbs = NULL, *get = NULL, *del = NULL, *filename = NULL;
	int detect = 0, list = 0;
	for (int i = 0; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
		if (!strcmp(a, "--port"))
			port = v, i++;
		else if (!strcmp(a, "--get-thumbnail"))
			thumbs = v, i++;
		else if (!strcmp(a, "--get-file"))
			get = v, i++;
		else if (!strcmp(a, "--delete-file"))
			del = v, i++;
		else if (!strcmp(a, "--filename"))
			filename = v, i++;
		else if (!strcmp(a, "--auto-detect"))
			detect = 1;
		else if (!strcmp(a, "--list-files"))
			list = 1;
	}
	usleep(250000);
	if (detect) {
		printf("Model                          Port                                            \n"
		       "----------------------------------------------------------\n"
		       "Deskpad Test Camera            %s     \n", FAKE_PORT);
		return 0;
	}
	if (port && strcmp(port, FAKE_PORT) != 0) {
		printf("\n*** Error: No camera found. ***\n\n");
		return 1;
	}
	char dir[PATH_MAX], path[PATH_MAX + 300];
	camera_dir(dir, sizeof dir);
	struct dirent **files;
	int n = camera_files(&files);
	if (n < 0)
		n = 0, files = NULL;
	int ret = 0;
	if (list) {
		printf("There is no file in folder '/'.\n");
		if (n)
			printf("There %s %d file%s in folder '%s':\n", n == 1 ? "is" : "are", n, n == 1 ? "" : "s", FAKE_FOLDER);
		for (int i = 0; i < n; i++) {
			struct stat st;
			snprintf(path, sizeof path, "%s/%s", dir, files[i]->d_name);
			long kb = stat(path, &st) == 0 ? (long)(st.st_size + 1023) / 1024 : 0;
			printf("#%-5d %-26s rd %5ld KB %s image/jpeg %ld\n", i + 1, files[i]->d_name, kb,
			       !strcmp(files[i]->d_name, "IMG_0004.JPG") ? "480x640" : "640x480", (long)1700000000 + i * 3600);
		}
	} else if (thumbs) {
		for (int i = 0; i < n; i++) {
			if (!in_ranges(thumbs, i + 1))
				continue;
			Image img = {0};
			snprintf(path, sizeof path, "%s/%s", dir, files[i]->d_name);
			if (image_load(path, &img) != 0)
				continue;
			int tw = img.w > img.h ? 160 : 120, th = img.w > img.h ? 120 : 160;
			uint32_t *t = malloc((size_t)tw * (size_t)th * sizeof *t);
			for (int y = 0; t && y < th; y++)
				for (int x = 0; x < tw; x++)
					t[y * tw + x] = img.px[(size_t)(y * img.h / th) * (size_t)img.w + (size_t)(x * img.w / tw)];
			char name[300];
			snprintf(name, sizeof name, "thumb_%s", files[i]->d_name);
			char *dot = strrchr(name, '.');
			if (dot)
				snprintf(dot, sizeof name - (size_t)(dot - name), ".jpg");
			if (t && save_jpeg(name, t, tw, th, 0) == 0)
				printf("Saving file as %s\n", name);
			fflush(stdout);
			free(t);
			free(img.px);
			usleep(150000);
		}
	} else if (get) {
		int k = atoi(get);
		usleep(400000);   /* (a camera's slow to give a whole picture) */
		if (k < 1 || k > n || !filename) {
			printf("\n*** Error: Bad file number. You specified %d, but there are only %d files available in '%s' or "
			       "its subfolders. Please obtain a valid file number from a file listing first. ***\n", k, n, FAKE_FOLDER);
			ret = 1;
		} else {
			char name[PATH_MAX], *o = name;   /* (its codes: %% the one we use) */
			for (const char *c = filename; *c && o < name + sizeof name - 1; c++)
				*o++ = *c == '%' && c[1] == '%' ? *c++ : *c;
			*o = 0;
			filename = name;
			snprintf(path, sizeof path, "%s/%s", dir, files[k - 1]->d_name);
			if (copy_file(path, filename) == 0)
				printf("Saving file as %s\n", filename);
			else {
				printf("\n*** Error: Could not write %s: %s ***\n", filename, strerror(errno));
				ret = 1;
			}
		}
	} else if (del) {
		int k = atoi(del);
		if (k < 1 || k > n) {
			printf("\n*** Error: Bad file number. ***\n");
			ret = 1;
		} else {
			snprintf(path, sizeof path, "%s/%s", dir, files[k - 1]->d_name);
			printf("Deleting file %s/%s.\n", FAKE_FOLDER, files[k - 1]->d_name);
			ret = unlink(path) != 0;
		}
	}
	free_files(files, n);
	return ret;
}

int helper_main(int argc, char **argv)
{
	if (argc < 2)
		return -1;
	if (!strcmp(argv[1], "--to-jpeg") && argc == 4)
		return to_jpeg(argv[2], argv[3]);
	if (!strcmp(argv[1], "--rotate") && argc == 4)
		return rotate_file(argv[2], atoi(argv[3]));
	if (!strcmp(argv[1], "--fake-scanimage"))
		return fake_scanimage(argc - 2, argv + 2);
	if (!strcmp(argv[1], "--fake-gphoto2"))
		return fake_gphoto2(argc - 2, argv + 2);
	return -1;
}
