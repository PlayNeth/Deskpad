/* Icons, 16x16: from the icon theme (PNG, freedesktop icon theme layout) or a window's own _NET_WM_ICON.
 * They become 32-bit ARGB XRender pictures, composited over whatever is drawn below. */
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include "icons.h"
#include "config.h"

#include <X11/Xatom.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_SIZE 192   /* (the biggest asked for: a 96-pixel picture, Explorer's thumbnails, at the text size's biggest, 200%;
                          the buffers sized by it, 144 KB, are on the stack while a picture is made) */

static XRenderPictFormat *argb;
static GC gc32;

typedef struct { char *name; int size; Picture pic; int own; unsigned long used; } Cached;   /* (own: registered) */
static Cached *cache;
static int ncache, ccache, cache_limit;
static unsigned long cache_clock;
static char themes[5][128];   /* the user's theme, what it inherits, Deskpad's, then hicolor */
static int nthemes = -1;

/* premultiplied ARGB, size x size, into a picture */
Picture icons_picture(const uint32_t *px, int size)
{
	Display *dpy = draw_display();
	if (!argb) {
		argb = XRenderFindStandardFormat(dpy, PictStandardARGB32);
		if (!argb)
			return 0;
	}
	Pixmap pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)size, (unsigned)size, 32);
	if (!gc32)
		gc32 = XCreateGC(dpy, pm, 0, NULL);
	XImage *img = XCreateImage(dpy, NULL, 32, ZPixmap, 0, (char *)px, (unsigned)size, (unsigned)size, 32, size * 4);
	if (!img) {
		XFreePixmap(dpy, pm);
		return 0;
	}
	/* the pixels are in this machine's order; Xlib swaps them if the server's differs */
	uint16_t probe = 1;
	img->byte_order = *(unsigned char *)&probe ? LSBFirst : MSBFirst;
	XPutImage(dpy, pm, gc32, img, 0, 0, 0, 0, (unsigned)size, (unsigned)size);
	img->data = NULL;   /* (the pixels are the caller's) */
	XDestroyImage(img);
	Picture p = XRenderCreatePicture(dpy, pm, argb, 0, NULL);
	XFreePixmap(dpy, pm);   /* (the picture keeps it alive) */
	return p;
}

/* the same when a pixel's edges fall inside the source's (32 to 20): each counts by how much of it is covered, in whole
   numbers (a source pixel is size wide, a pixel of the result w: size x h in the other direction) */
static void scale_uneven(const uint32_t *src, int w, int h, uint32_t *dst, int size)
{
	const uint64_t all = (uint64_t)w * (uint64_t)h;
	for (int y = 0; y < size; y++)
		for (int x = 0; x < size; x++) {
			const int top = y * h, left = x * w;
			uint64_t a = 0, r = 0, g = 0, b = 0;
			for (int sy = top / size; sy * size < top + h; sy++) {
				int t = sy * size > top ? sy * size : top, u = (sy + 1) * size < top + h ? (sy + 1) * size : top + h;
				for (int sx = left / size; sx * size < left + w; sx++) {
					int l = sx * size > left ? sx * size : left, m = (sx + 1) * size < left + w ? (sx + 1) * size : left + w;
					uint32_t p = src[(size_t)sy * (size_t)w + (size_t)sx];
					uint64_t pa = (uint64_t)(p >> 24) * (uint64_t)(u - t) * (uint64_t)(m - l);
					a += pa;
					r += ((p >> 16) & 0xff) * pa;
					g += ((p >> 8) & 0xff) * pa;
					b += (p & 0xff) * pa;
				}
			}
			dst[y * size + x] = (uint32_t)(a / all) << 24 | (uint32_t)(r / (all * 255)) << 16 |
			                    (uint32_t)(g / (all * 255)) << 8 | (uint32_t)(b / (all * 255));
		}
}

/* straight-alpha ARGB of any size down (or up) to size x size, premultiplied: each output pixel is the
 * average of the source pixels it covers, so big icons shrink cleanly */
static void scale(const uint32_t *src, int w, int h, uint32_t *dst, int size)
{
	if (w % size || h % size) {
		scale_uneven(src, w, h, dst, size);
		return;
	}
	for (int y = 0; y < size; y++) {
		int y0 = y * h / size, y1 = (y + 1) * h / size;
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < size; x++) {
			int x0 = x * w / size, x1 = (x + 1) * w / size;
			if (x1 <= x0)
				x1 = x0 + 1;
			uint64_t a = 0, r = 0, g = 0, b = 0, n = (uint64_t)(y1 - y0) * (uint64_t)(x1 - x0);
#ifdef __SSE2__
			/* (the four channels at once, two pixels a step: each colour times its alpha, the alpha times 1;
			   32-bit sums hold 66049 pixels' worth, far more than an icon this size covers) */
			if (n <= 66049) {
				const __m128i zero = _mm_setzero_si128(), alpha_lane = _mm_set_epi16(-1, 0, 0, 0, -1, 0, 0, 0);
				const __m128i ones = _mm_set1_epi16(1);
				__m128i acc = zero;
				for (int sy = y0; sy < y1; sy++) {
					const uint32_t *row = src + (size_t)sy * (size_t)w;
					int sx = x0;
					for (; sx + 2 <= x1; sx += 2) {
						__m128i p = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(row + sx)), zero);
						__m128i m = _mm_shufflehi_epi16(_mm_shufflelo_epi16(p, 0xff), 0xff);
						m = _mm_or_si128(_mm_andnot_si128(alpha_lane, m), _mm_and_si128(alpha_lane, ones));
						__m128i prod = _mm_mullo_epi16(p, m);   /* (at most 65025: unsigned in 16 bits) */
						acc = _mm_add_epi32(acc, _mm_add_epi32(_mm_unpacklo_epi16(prod, zero), _mm_unpackhi_epi16(prod, zero)));
					}
					if (sx < x1) {
						__m128i p = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)row[sx]), zero);
						__m128i m = _mm_shufflelo_epi16(p, 0xff);
						m = _mm_or_si128(_mm_andnot_si128(alpha_lane, m), _mm_and_si128(alpha_lane, ones));
						acc = _mm_add_epi32(acc, _mm_unpacklo_epi16(_mm_mullo_epi16(p, m), zero));
					}
				}
				uint32_t sum[4];
				_mm_storeu_si128((__m128i *)sum, acc);
				b = sum[0], g = sum[1], r = sum[2], a = sum[3];
			} else
#endif
				for (int sy = y0; sy < y1; sy++)
					for (int sx = x0; sx < x1; sx++) {
						uint32_t p = src[(size_t)sy * (size_t)w + (size_t)sx];
						uint32_t pa = p >> 24;
						a += pa;
						r += ((p >> 16) & 0xff) * pa;
						g += ((p >> 8) & 0xff) * pa;
						b += (p & 0xff) * pa;
					}
			uint32_t oa = (uint32_t)(a / n);
			/* premultiplied: colour sums already carry their alpha, divided by 255 per pixel averaged */
			uint32_t or_ = (uint32_t)(r / (n * 255)), og = (uint32_t)(g / (n * 255)), ob = (uint32_t)(b / (n * 255));
			dst[y * size + x] = oa << 24 | or_ << 16 | og << 8 | ob;
		}
	}
}

/* a PNG scaled to size x size, premultiplied ARGB, into out (size * size words); 0 when it can't be read. Only a
   file's (a launcher's Icon= can name a FIFO or a device: it's not read, so it can't hold the window up) */
static int read_png(const char *path, int size, uint32_t *out)
{
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	struct stat st;
	if (fd < 0)
		return 0;
	FILE *f = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= 32 << 20 ? fdopen(fd, "rb") : NULL;
	if (!f) {
		close(fd);
		return 0;
	}
	png_image img;
	memset(&img, 0, sizeof img);
	img.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_stdio(&img, f)) {
		fclose(f);
		return 0;
	}
	img.flags |= PNG_IMAGE_FLAG_16BIT_sRGB;
	img.format = PNG_FORMAT_BGRA;   /* = 0xAARRGGBB as little-endian uint32 */
	if (img.width == 0 || img.height == 0 || img.width > 1024 || img.height > 1024) {
		png_image_free(&img);
		fclose(f);
		return 0;
	}
	uint32_t *px = malloc(PNG_IMAGE_SIZE(img));
	if (!px) {
		png_image_free(&img);
		fclose(f);
		return 0;
	}
	int ok = png_image_finish_read(&img, NULL, px, 0, NULL);
	fclose(f);
	if (!ok) {
		free(px);
		return 0;
	}
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	for (size_t i = 0; i < (size_t)img.width * img.height; i++)   /* (BGRA bytes read as a big-endian word) */
		px[i] = __builtin_bswap32(px[i]);
#endif
	scale(px, (int)img.width, (int)img.height, out, size);
	free(px);
	return 1;
}

static Picture load_png(const char *path, int size)
{
	uint32_t out[MAX_SIZE * MAX_SIZE];
	return read_png(path, size, out) ? icons_picture(out, size) : 0;
}

static int has(const char *path)
{
	return access(path, R_OK) == 0;
}

/* the icon theme chosen in Display (deskpad.conf, the one Deskpad hands GTK programs: Deskpad's unless changed;
 * "default" there: GTK's own settings.ini's), what it inherits, Deskpad's, and hicolor last */
static char forced[64];   /* (icons_use_theme's) */

static void find_themes(void)
{
	nthemes = 0;
	char path[1024], line[512];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	const char *chosen = *forced ? forced : config_get(c, "appearance", "icon_theme", "deskpad");
	if (*chosen)
		snprintf(themes[nthemes++], sizeof themes[0], "%s", chosen);
	config_free(c);
	config_user_file(path, sizeof path, "gtk-3.0/settings.ini");
	FILE *f = nthemes ? NULL : fopen(path, "r");
	if (f) {
		while (fgets(line, sizeof line, f))
			if (!strncmp(line, "gtk-icon-theme-name", 19)) {
				char *v = strchr(line, '=');
				if (v) {
					v++;
					while (*v == ' ' || *v == '"')
						v++;
					size_t len = strcspn(v, "\"\r\n");
					while (len && (v[len - 1] == ' ' || v[len - 1] == '\t'))
						len--;
					v[len] = 0;
					if (*v)   /* (said twice: the last one) */
						snprintf(themes[0], sizeof themes[0], "%s", v), nthemes = 1;
				}
			}
		fclose(f);
	}
	if (nthemes) {   /* one level of Inherits= (usually enough: Papirus -> breeze -> hicolor) */
		snprintf(path, sizeof path, "/usr/share/icons/%s/index.theme", themes[0]);
		if ((f = fopen(path, "r"))) {
			while (fgets(line, sizeof line, f))
				if (!strncmp(line, "Inherits=", 9)) {
					line[strcspn(line, "\r\n")] = 0;
					for (char *save = NULL, *t = strtok_r(line + 9, ",", &save); t && nthemes < 3;
					     t = strtok_r(NULL, ",", &save))
						if (strcmp(t, "hicolor"))
							snprintf(themes[nthemes++], sizeof themes[0], "%s", t);
					break;
				}
			fclose(f);
		}
	}
	int have = 0;   /* (Deskpad's own: its programs' icons, and the ones other themes lack, under any theme) */
	for (int t = 0; t < nthemes; t++)
		have |= !strcmp(themes[t], "deskpad");
	if (!have)
		snprintf(themes[nthemes++], sizeof themes[0], "deskpad");
	snprintf(themes[nthemes++], sizeof themes[0], "hicolor");
}

/* ---- the index: every PNG icon in the themes, read once (no path guessing per lookup) ---- */

typedef struct { char path[600]; int theme, size; } IconDir;
typedef struct Entry { char *name; int dir; struct Entry *next; } Entry;

static IconDir *dirs;
static int ndirs, cdirs;
static Entry *table[4096];
static int indexed;

static unsigned hash(const char *s)
{
	unsigned h = 2166136261u;   /* FNV-1a */
	for (; *s; s++)
		h = (h ^ (unsigned char)*s) * 16777619u;
	return h % (sizeof table / sizeof *table);
}

static int parse_size(const char *s)   /* "16x16" or "16" (not "16@2x", not "scalable") */
{
	char *end;
	long n = strtol(s, &end, 10);
	if (n <= 0 || n > 1024)
		return 0;
	if (!*end)
		return (int)n;
	if (*end == 'x' && strtol(end + 1, &end, 10) == n && !*end)
		return (int)n;
	return 0;
}

static void add_dir(const char *path, int theme, int size)
{
	DIR *d = opendir(path);
	if (!d)
		return;
	if (ndirs == cdirs) {
		int c = cdirs ? cdirs * 2 : 64;
		IconDir *nd = realloc(dirs, (size_t)c * sizeof *nd);
		if (!nd) {
			closedir(d);
			return;
		}
		dirs = nd;
		cdirs = c;
	}
	int di = ndirs++;
	snprintf(dirs[di].path, sizeof dirs[di].path, "%s", path);
	dirs[di].theme = theme;
	dirs[di].size = size;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t len = strlen(e->d_name);
		if (len < 5 || strcmp(e->d_name + len - 4, ".png"))
			continue;
		Entry *en = malloc(sizeof *en);
		if (!en || !(en->name = strndup(e->d_name, len - 4))) {
			free(en);
			continue;
		}
		unsigned h = hash(en->name);
		en->dir = di;
		en->next = table[h];
		table[h] = en;
	}
	closedir(d);
}

/* a theme's folders, either layout: <size>/<category> (hicolor, Adwaita) or <category>/<size> (Breeze) */
static void index_theme(const char *root, int theme)
{
	DIR *d = opendir(root);
	if (!d)
		return;
	struct dirent *a;
	while ((a = readdir(d))) {
		if (a->d_name[0] == '.')
			continue;
		char p1[600];
		snprintf(p1, sizeof p1, "%.400s/%.100s", root, a->d_name);
		DIR *d2 = opendir(p1);
		if (!d2)
			continue;
		int size_a = parse_size(a->d_name);
		struct dirent *b;
		while ((b = readdir(d2))) {
			if (b->d_name[0] == '.')
				continue;
			int size = size_a ? size_a : parse_size(b->d_name);
			if (!size)
				continue;
			char p2[600];
			snprintf(p2, sizeof p2, "%.480s/%.100s", p1, b->d_name);
			add_dir(p2, theme, size);
		}
		closedir(d2);
	}
	closedir(d);
}

static void build_index(void)
{
	indexed = 1;
	if (nthemes < 0)
		find_themes();
	const char *home = getenv("HOME"), *dh = getenv("XDG_DATA_HOME"), *dd = getenv("XDG_DATA_DIRS");
	char bases[8][512];
	int nb = 0;
	snprintf(bases[nb++], 512, "%s/.icons", home ? home : "");
	if (dh && *dh)
		snprintf(bases[nb++], 512, "%s/icons", dh);
	else
		snprintf(bases[nb++], 512, "%s/.local/share/icons", home ? home : "");
	char list[1024];
	snprintf(list, sizeof list, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
	for (char *save = NULL, *d = strtok_r(list, ":", &save); d && nb < 8; d = strtok_r(NULL, ":", &save))
		snprintf(bases[nb++], 512, "%s/icons", d);
	for (int t = 0; t < nthemes; t++)
		for (int b = 0; b < nb; b++) {
			char root[700];
			snprintf(root, sizeof root, "%.500s/%.127s", bases[b], themes[t]);
			index_theme(root, t);
		}
}

/* how well a size shrinks to the one wanted: itself best, then double, then one a good deal bigger (the nearest: from one
   just a little bigger it'd blur), then any bigger, then smaller */
static int size_rank(int have, int want)
{
	if (have == want)
		return 0;
	if (have == want * 2)
		return 1;
	if (have > want)
		return (2 * have >= 3 * want ? 2 : 2000) + have - want;
	return 4000 + (want - have);
}

/* the best size of an icon, in the user's theme before what it inherits; NULL: no theme has it */
static const Entry *indexed_icon(const char *name, int size)
{
	if (!indexed)
		build_index();
	const Entry *best = NULL;
	int best_score = 0;
	for (const Entry *e = table[hash(name)]; e; e = e->next) {
		if (strcmp(e->name, name))
			continue;
		int score = dirs[e->dir].theme * 100000 + size_rank(dirs[e->dir].size, size);
		if (!best || score < best_score) {
			best = e;
			best_score = score;
		}
	}
	return best;
}

/* in place of what no theme has a picture for: a kind of file ("application-vnd.rar"): the general one the system lists it under
   (/usr/share/mime/generic-icons: "application/vnd.rar:package-x-generic"), else its family's; NULL: neither a kind of
   file nor a program known here */
static const char *general_icon(const char *name, char *line, size_t n)
{
	static const char *const families[] = {"image", "audio", "video", "text", "font", "application"};
	/* programs that may come without a PNG of their own (an SVG only): ours for what they do */
	static const struct { const char *icon, *programs; } stand_ins[] = {
	    {"applications-games", " steam "},
	    {"accessories-archiver", " file-roller org.gnome.FileRoller xarchiver ark "},
	    {"utilities-terminal", " org.gnome.Terminal xterm Alacritty kitty konsole "},
	    {"system-file-manager", " org.gnome.Nautilus thunar pcmanfm nemo "},
	    {"preferences-system", " systemsettings gnome-control-center xcontrol "},
	    {"image-viewer", " eog gpicview org.gnome.eog ristretto "},
	    {"accessories-text-editor", " gedit org.gnome.TextEditor mousepad leafpad "},
	    {"accessories-calculator", " galculator org.gnome.Calculator "},
	    {"multimedia-video-player", " vlc mpv totem celluloid "},
	    {"multimedia-audio-player", " rhythmbox audacious deadbeef "},
	    {"utilities-system-monitor", " gnome-system-monitor htop "},
	    {"preferences-system-power", " gnome-power-manager "},
	    {"deskpad-events", " logviewer org.gnome.Logs "},
	    {"deskpad-sysinfo", " hwinfo hardinfo "},
	    {"deskpad-charmap", " gucharmap org.gnome.Characters "},
	    {"deskpad-notes", " xpad knotes "},
	    {"deskpad-recorder", " gnome-sound-recorder "},
	    {"deskpad-camera", " cheese "},
	    {"deskpad-screenrec", " simplescreenrecorder "},
	    {"deskpad-clock", " org.gnome.clocks "},
	    {"deskpad-osk", " onboard "},
	    {"deskpad-firewall", " firewall-config "},
	    {"web-browser", " firefox org.mozilla.firefox chromium google-chrome "},
	};
	snprintf(line, n, " %s ", name);
	for (size_t i = 0; i < sizeof stand_ins / sizeof *stand_ins; i++)
		if (strstr(stand_ins[i].programs, line))
			return stand_ins[i].icon;
	const char *dash = strchr(name, '-');
	int family = -1;
	for (int i = 0; dash && i < 6; i++)
		if (strlen(families[i]) == (size_t)(dash - name) && !strncmp(name, families[i], (size_t)(dash - name)))
			family = i;
	if (family < 0)
		return NULL;
	const char *found = NULL;
	size_t len = strlen(name);
	FILE *f = fopen("/usr/share/mime/generic-icons", "r");
	while (f && !found && fgets(line, (int)n, f))
		if (!strncmp(line, name, (size_t)(dash - name)) && line[dash - name] == '/' && !strncmp(line + (dash - name) + 1, dash + 1, len - (size_t)(dash - name) - 1) &&
		    line[len] == ':') {
			line[strcspn(line, "\n")] = 0;
			found = line + len + 1;
		}
	if (f)
		fclose(f);
	if (found && indexed_icon(found, 16))
		return found;
	if (family == 5)
		return "application-octet-stream";
	snprintf(line, n, "%s-x-generic", families[family]);
	return line;
}

/* an icon name to a PNG file */
static int resolve(const char *name, int size, char *out, size_t n)
{
	if (name[0] == '/') {
		snprintf(out, n, "%s", name);
		return has(out);
	}
	const Entry *best = indexed_icon(name, size);
	if (best) {
		snprintf(out, n, "%.600s/%.255s.png", dirs[best->dir].path, name);
		return 1;
	}
	snprintf(out, n, "/usr/share/pixmaps/%.255s.png", name);
	if (has(out))
		return 1;
	size_t len = strlen(name);   /* "foo.png" given as a name */
	if (len > 4 && !strcasecmp(name + len - 4, ".png")) {
		snprintf(out, n, "/usr/share/pixmaps/%.255s", name);
		if (has(out))
			return 1;
	}
	char line[256];
	const char *general = general_icon(name, line, sizeof line);
	if (general && (best = indexed_icon(general, size))) {
		snprintf(out, n, "%.600s/%.255s.png", dirs[best->dir].path, best->name);
		return 1;
	}
	return 0;
}

Picture icons_lookup(const char *name, int size)
{
	size = dpx(size);   /* (the picture's in the screen's pixels: crisp at any scale) */
	if (!name || !*name || strlen(name) > 255 || size < 1 || size > MAX_SIZE)
		return 0;
	for (int i = 0; i < ncache; i++)
		if (cache[i].size == size && !strcmp(cache[i].name, name)) {
			cache[i].used = ++cache_clock;
			return cache[i].pic;
		}
	char path[1024];
	Picture p = *name != '#' && resolve(name, size, path, sizeof path) ? load_png(path, size) : 0;
	int found = 0, old = -1;
	for (int i = 0; cache_limit && i < ncache; i++)
		if (!cache[i].own) {
			found++;
			if (old < 0 || cache[i].used < cache[old].used)
				old = i;
		}
	if (cache_limit && found >= cache_limit) {   /* (full: the one unused longest goes) */
		if (cache[old].pic)
			XRenderFreePicture(draw_display(), cache[old].pic);
		free(cache[old].name);
		cache[old] = cache[--ncache];
	}
	if (ncache == ccache) {
		int c = ccache ? ccache * 2 : 64;
		Cached *nc = realloc(cache, (size_t)c * sizeof *nc);
		if (!nc)
			return p;   /* (uncached: it'll be looked up again; not worth dying over) */
		cache = nc;
		ccache = c;
	}
	char *copy = strdup(name);
	if (copy)
		cache[ncache++] = (Cached){copy, size, p, 0, ++cache_clock};   /* (misses too: no second search for them) */
	return p;
}

void icons_use_theme(const char *name)
{
	snprintf(forced, sizeof forced, "%s", name ? name : "");
}

const char *icons_theme(void)
{
	if (nthemes < 0)
		find_themes();
	return nthemes > 0 ? themes[0] : "";
}

/* another theme chosen since (Display Properties): its pictures from now on */
int icons_reload(void)
{
	if (nthemes < 0)
		return 0;   /* (none looked up yet: the first will read it) */
	char was[sizeof themes / sizeof *themes][sizeof *themes];
	int n = nthemes, same = 1;
	memcpy(was, themes, sizeof was);
	find_themes();
	for (int i = 0; i < n && same; i++)
		same = i < nthemes && !strcmp(was[i], themes[i]);
	if (same && n == nthemes)
		return 0;
	int w = 0;
	for (int i = 0; i < ncache; i++) {
		if (cache[i].own) {
			cache[w++] = cache[i];
			continue;
		}
		if (cache[i].pic)
			XRenderFreePicture(draw_display(), cache[i].pic);
		free(cache[i].name);
	}
	ncache = w;
	for (size_t h = 0; h < sizeof table / sizeof *table; h++)
		while (table[h]) {
			Entry *en = table[h];
			table[h] = en->next;
			free(en->name);
			free(en);
		}
	ndirs = indexed = 0;
	return 1;
}

int icons_pixels(const char *name, int size, uint32_t *out)
{
	char path[1024];
	if (!name || !*name || *name == '#' || strlen(name) > 255 || size < 1 || size > MAX_SIZE ||
	    !resolve(name, size, path, sizeof path) || !read_png(path, size, out))
		return 0;
	for (int i = 0; i < size * size; i++) {   /* (its colours without their alpha in them) */
		uint32_t a = out[i] >> 24, c[3] = {out[i] >> 16 & 255, out[i] >> 8 & 255, out[i] & 255};
		if (!a || a == 255)
			continue;
		for (int k = 0; k < 3; k++)
			c[k] = c[k] >= a ? 255 : (c[k] * 255 + a / 2) / a;
		out[i] = a << 24 | c[0] << 16 | c[1] << 8 | c[2];
	}
	return 1;
}

void icons_register(const char *name, int size, const uint32_t *argb, int w, int h)
{
	if (!name || !*name || size < 1 || size > MAX_SIZE || w < 1 || h < 1)
		return;
	size = dpx(size);
	if (size > MAX_SIZE)
		size = MAX_SIZE;
	uint32_t out[MAX_SIZE * MAX_SIZE];
	scale(argb, w, h, out, size);
	Picture p = icons_picture(out, size);
	for (int i = 0; i < ncache; i++)
		if (cache[i].size == size && !strcmp(cache[i].name, name)) {
			if (cache[i].pic)
				XRenderFreePicture(draw_display(), cache[i].pic);
			cache[i].pic = p;
			cache[i].own = 1;
			return;
		}
	if (ncache == ccache) {
		int c = ccache ? ccache * 2 : 64;
		Cached *nc = realloc(cache, (size_t)c * sizeof *nc);
		if (!nc) {
			if (p)
				XRenderFreePicture(draw_display(), p);
			return;
		}
		cache = nc;
		ccache = c;
	}
	char *copy = strdup(name);
	if (copy)
		cache[ncache++] = (Cached){copy, size, p, 1, ++cache_clock};
	else if (p)
		XRenderFreePicture(draw_display(), p);
}

void icons_cache_limit(int n)
{
	cache_limit = n > 0 ? n : 0;
}

void icons_forget(const char *name)
{
	int w = 0;
	for (int i = 0; i < ncache; i++) {
		if (!strcmp(cache[i].name, name)) {
			if (cache[i].pic)
				XRenderFreePicture(draw_display(), cache[i].pic);
			free(cache[i].name);
			continue;
		}
		cache[w++] = cache[i];
	}
	ncache = w;
}

/* a CARDINAL property's pixels: Xlib hands each as a long (64 bits here), 32 of them the pixel */
void icons_from_longs(const unsigned long *v, uint32_t *px, size_t n)
{
	size_t k = 0;
#if defined(__SSE2__) && __SIZEOF_LONG__ == 8
	for (; k + 4 <= n; k += 4) {   /* (the low halves of four longs, picked out together) */
		__m128 a = _mm_castsi128_ps(_mm_loadu_si128((const __m128i *)(v + k)));
		__m128 b = _mm_castsi128_ps(_mm_loadu_si128((const __m128i *)(v + k + 2)));
		_mm_storeu_si128((__m128i *)(px + k), _mm_castps_si128(_mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0))));
	}
#endif
	for (; k < n; k++)
		px[k] = (uint32_t)v[k];
}

/* _NET_WM_ICON: {width, height, pixels...} repeated, as longs; the smallest at least `size` wide, else
 * the biggest */
Picture icons_for_window(Window w, int size)
{
	Display *dpy = draw_display();
	size = dpx(size);
	if (size < 1 || size > MAX_SIZE)
		return 0;
	Atom real;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, w, XInternAtom(dpy, "_NET_WM_ICON", False), 0, 1 << 20, False, XA_CARDINAL, &real, &fmt, &n, &after,
	                       &data) != Success || !data || fmt != 32 || n < 3) {
		if (data)
			XFree(data);
		return 0;
	}
	unsigned long *v = (unsigned long *)data, best = 0, best_w = 0;
	int found = 0;
	for (unsigned long i = 0; i + 2 <= n;) {
		unsigned long iw = v[i], ih = v[i + 1];
		if (!iw || !ih || iw > 1024 || ih > 1024 || iw * ih > n - i - 2)
			break;
		unsigned long want = (unsigned long)size;
		int better = !found || (best_w < want ? iw > best_w : iw >= want && iw < best_w);
		if (better) {
			best = i;
			best_w = iw;
			found = 1;
		}
		i += 2 + iw * ih;
	}
	Picture p = 0;
	if (found) {
		int iw = (int)v[best], ih = (int)v[best + 1];
		uint32_t *px = malloc((size_t)iw * (size_t)ih * sizeof *px);
		if (px) {
			icons_from_longs(v + best + 2, px, (size_t)iw * (size_t)ih);
			uint32_t out[MAX_SIZE * MAX_SIZE];
			scale(px, iw, ih, out, size);
			free(px);
			p = icons_picture(out, size);
		}
	}
	XFree(data);
	return p;
}

void icons_draw(Surface *s, Picture icon, int x, int y, int size)
{
	if (icon && s->mirror)   /* (kept the right way round in a mirrored window, as Windows keeps its icons) */
		draw_flipped(s, icon, dpX(x), dpY(y), dpx(size), dpx(size));
	else if (icon)
		XRenderComposite(draw_display(), PictOpOver, icon, None, s->pic, 0, 0, 0, 0, dpX(x), dpY(y),
		                 (unsigned)dpx(size), (unsigned)dpx(size));
}

int icons_show(Surface *s, const char *name, int x, int y, int size)
{
	Picture p = icons_lookup(name, size);
	if (p)
		icons_draw(s, p, x, y, size);
	return p != 0;
}

int icons_show_off(Surface *s, const char *name, int x, int y, int size)
{
	char key[280];
	snprintf(key, sizeof key, "#off %.255s", name);
	int n = dpx(size), seen = 0;
	for (int i = 0; i < ncache && !seen; i++)
		seen = cache[i].size == n && !strcmp(cache[i].name, key);
	if (!seen) {
		uint32_t px[MAX_SIZE * MAX_SIZE], sharp[MAX_SIZE * MAX_SIZE];
		if (!icons_pixels(name, n, px))
			return 0;
		for (int i = 0; i < n * n; i++) {   /* (its greys, lighter and half seen through; straight alpha, as registered) */
			uint32_t a = px[i] >> 24, r = px[i] >> 16 & 255, g = px[i] >> 8 & 255, b = px[i] & 255;
			uint32_t l = a ? (r * 77 + g * 150 + b * 29) / 256 : 0;
			l = 70 + (l > 255 ? 255 : l) * 150 / 255;
			sharp[i] = a * 150 / 255 << 24 | l << 16 | l << 8 | l;
		}
		icons_register(key, size, sharp, n, n);
	}
	return icons_show(s, key, x, y, size);
}
