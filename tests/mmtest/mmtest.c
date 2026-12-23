/* mmtest DIR [all|frames|stills|audio|peaks|export|out|perf]: apps/moviemaker's media backend against the files
 * mmtest.sh makes in DIR. mmio.c is compiled into this file, with FFmpeg's two seeking calls counted, so playing
 * in order can be checked not to seek. One line per problem on stdout; exit 1 if there were any. */
#include <libavformat/avformat.h>

static int nseeks;
static int counted_seek_frame(AVFormatContext *s, int i, int64_t ts, int fl)
{
	nseeks++;
	return av_seek_frame(s, i, ts, fl);
}
static int counted_seek_file(AVFormatContext *s, int i, int64_t a, int64_t b, int64_t c, int fl)
{
	nseeks++;
	return avformat_seek_file(s, i, a, b, c, fl);
}
#define av_seek_frame counted_seek_frame
#define avformat_seek_file counted_seek_file
#include "mmio.c"
#undef av_seek_frame
#undef avformat_seek_file

#include <dirent.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int problems;
static const char *D;

static void problem(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
	problems++;
}

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void nap(double s)
{
	struct timespec ts = {(time_t)s, (long)((s - (time_t)s) * 1e9)};
	nanosleep(&ts, NULL);
}

static unsigned long long rng = 88172645463325252ULL;
static unsigned rnd(void)
{
	rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
	return (unsigned)(rng >> 16);
}
static double rndf(void) { return (rnd() & 0xffffff) / 16777216.0; }

static char *path_of(const char *name)
{
	static char buf[8][4096];
	static int i;
	i = (i + 1) % 8;
	snprintf(buf[i], sizeof buf[i], "%s/%s", D, name);
	return buf[i];
}

/* ---------- reading the pattern back ---------- */

/* a point (u, v) of the picture as made, 0..1, where it's shown once turned as EXIF's orientation says */
static void shown_at(int orient, double u, double v, double *x, double *y)
{
	switch (orient) {
	case 2: *x = 1 - u, *y = v; break;
	case 3: *x = 1 - u, *y = 1 - v; break;
	case 4: *x = u, *y = 1 - v; break;
	case 5: *x = v, *y = u; break;
	case 6: *x = 1 - v, *y = u; break;
	case 7: *x = 1 - v, *y = 1 - u; break;
	case 8: *x = v, *y = 1 - u; break;
	default: *x = u, *y = v; break;
	}
}

static uint32_t pixel(const MmFrame *f, int orient, double u, double v)
{
	double x, y;
	shown_at(orient, u, v, &x, &y);
	int px = (int)(x * f->w), py = (int)(y * f->h);
	px = px < 0 ? 0 : px >= f->w ? f->w - 1 : px;
	py = py < 0 ? 0 : py >= f->h ? f->h - 1 : py;
	return f->px[(size_t)py * f->w + px];
}

/* the frame's number from its ten blocks (-1: a block neither black nor white) */
static int frame_number(const MmFrame *f, int orient)
{
	if (!f)
		return -2;
	int n = 0;
	for (int k = 0; k < 10; k++) {
		uint32_t p = pixel(f, orient, (k + 0.5) / 10, 0.25);
		int l = ((p >> 16 & 255) + (p >> 8 & 255) + (p & 255)) / 3;
		if (l > 70 && l < 185)
			return -1;
		if (l >= 185)
			n |= 1 << k;
	}
	return n;
}

static int patches_right(const MmFrame *f, int orient)
{
	uint32_t r = pixel(f, orient, 0.25, 0.75), b = pixel(f, orient, 0.75, 0.75);
	return (r >> 24) == 255 && (r >> 16 & 255) > 190 && (r >> 8 & 255) < 70 && (r & 255) < 70 && (b >> 24) == 255 &&
	       (b >> 16 & 255) < 70 && (b >> 8 & 255) < 70 && (b & 255) > 190;
}

/* the pattern drawn, as the editor would hand a picture over */
static void draw_pattern(uint32_t *px, int w, int h, int stride, int n)
{
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint32_t p;
			if (y < h / 2)
				p = (n >> (x * 10 / w) & 1) ? 0xffffffff : 0xff000000;
			else
				p = x < w / 2 ? 0xffff0000 : 0xff0000ff;
			px[(size_t)y * stride + x] = p;
		}
}

/* ---------- films ---------- */

typedef double (*PtsFn)(int k);
static double pts25(int k) { return k / 25.0; }
static double pts30(int k) { return k * 1001 / 30000.0; }
static double ptsvfr(int k) { return (k + k / 2) * 0.04; }   /* (40 ms, 80 ms, 40 ms, ...) */

typedef struct {
	const char *name;
	int n;                  /* frames */
	PtsFn pts;
	int orient, w, h, fnum, fden;
	const char *raw;        /* (ffmpeg's own turned first frame, to compare with) */
} Film;

static void test_film(const Film *fl, int hw)
{
	char err[256] = "";
	MmInfo in;
	MmMedia *m = mm_open(path_of(fl->name), hw, &in, err, sizeof err);
	if (!m) {
		problem("%s: mm_open failed: %s", fl->name, err);
		return;
	}
	if (!in.has_video || in.still || in.w != fl->w || in.h != fl->h)
		problem("%s: has_video %d still %d size %dx%d, not a %dx%d film", fl->name, in.has_video, in.still, in.w, in.h, fl->w, fl->h);
	if (fl->fnum && (int64_t)in.fps_num * fl->fden != (int64_t)fl->fnum * in.fps_den)
		problem("%s: %d/%d fps, not %d/%d", fl->name, in.fps_num, in.fps_den, fl->fnum, fl->fden);
	double lastdur = fl->pts(fl->n) - fl->pts(fl->n - 1);
	double len = fl->pts(fl->n - 1) + lastdur;
	if (fabs(in.duration - len) > 1.5 * lastdur + 0.03)
		problem("%s: duration %.4f, not %.4f", fl->name, in.duration, len);
	/* before the first frame: the first; its start is where the others are counted from */
	MmFrame *f = mm_frame(m, -1, 0, 0);
	int got = frame_number(f, fl->orient);
	if (!f || got != 0) {
		problem("%s: before the start: frame %d, not 0", fl->name, got);
		mm_frame_free(f);
		mm_close(m);
		return;
	}
	double d = f->pts;
	if (f->w != fl->w || f->h != fl->h || !patches_right(f, fl->orient))
		problem("%s: the first frame is %dx%d%s", fl->name, f->w, f->h, patches_right(f, fl->orient) ? "" : ", its patches wrong (turned wrongly?)");
	if (fl->raw) {   /* (ffmpeg turns it the same way) */
		FILE *fp = fopen(path_of(fl->raw), "rb");
		size_t sz = (size_t)f->w * f->h * 4;
		unsigned char *raw = malloc(sz + 1);
		size_t rd = fp && raw ? fread(raw, 1, sz + 1, fp) : 0;
		if (rd != sz)
			problem("%s: ffmpeg's frame is %zu bytes, ours %zu", fl->name, rd, sz);
		else {
			double diff = 0;
			const unsigned char *ours = (const unsigned char *)f->px;
			for (size_t i = 0; i < sz; i++)
				diff += abs(ours[i] - raw[i]);
			if (diff / sz > 6)
				problem("%s: differs from ffmpeg's turned frame by %.1f a byte", fl->name, diff / sz);
		}
		free(raw);
		if (fp)
			fclose(fp);
	}
	mm_frame_free(f);
	/* in order, from each frame's start: no seeking; each frame's start and length right */
	nseeks = 0;
	int bad = 0;
	for (int k = 0; k < fl->n && bad < 3; k++) {
		double t = d + fl->pts(k);
		f = mm_frame(m, t, 0, 0);
		got = frame_number(f, fl->orient);
		double dur = fl->pts(k + 1) - fl->pts(k);
		if (got != k || fabs(f->pts - t) > 0.0011 || (k < fl->n - 1 && fabs(f->dur - dur) > 0.0021)) {
			problem("%s: in order, at %.5f: frame %d (pts %.5f dur %.5f), not %d (%.5f, %.5f)", fl->name, t, got,
			        f ? f->pts : NAN, f ? f->dur : NAN, k, t, dur);
			bad++;
		}
		mm_frame_free(f);
	}
	if (nseeks)
		problem("%s: playing in order sought %d times", fl->name, nseeks);
	/* each frame again, a little way into it, and asked for twice: still no seeking (a seek back to the start) */
	f = mm_frame(m, d, 0, 0);
	mm_frame_free(f);
	nseeks = 0;
	for (int k = 0; k < fl->n && bad < 3; k++) {
		double t = d + fl->pts(k) + 0.6 * (fl->pts(k + 1) - fl->pts(k));
		for (int rep = 0; rep < 2; rep++) {
			f = mm_frame(m, t, rep ? 160 : 0, 0);
			got = frame_number(f, fl->orient);
			if (got != k) {
				problem("%s: in order, inside frame %d at %.5f: frame %d", fl->name, k, t, got);
				bad++;
			}
			mm_frame_free(f);
		}
	}
	if (nseeks)
		problem("%s: playing in order (inside frames) sought %d times", fl->name, nseeks);
	/* at random */
	for (int i = 0; i < 150 && bad < 3; i++) {
		int k = rnd() % fl->n;
		double t = d + fl->pts(k) + rndf() * 0.95 * (fl->pts(k + 1) - fl->pts(k));
		f = mm_frame(m, t, 0, 0);
		got = frame_number(f, fl->orient);
		if (got != k) {
			problem("%s: at random, at %.5f: frame %d, not %d", fl->name, t, got, k);
			bad++;
		}
		mm_frame_free(f);
	}
	/* stepping back a frame at a time */
	for (int k = fl->n - 1; k >= 0 && bad < 3; k--) {
		double t = d + fl->pts(k);
		f = mm_frame(m, t, 0, 0);
		got = frame_number(f, fl->orient);
		if (got != k) {
			problem("%s: stepping back, at %.5f: frame %d, not %d", fl->name, t, got, k);
			bad++;
		}
		mm_frame_free(f);
	}
	/* past the end: the last */
	for (int i = 0; i < 2; i++) {
		f = mm_frame(m, d + len + (i ? 100 : 0.001), 0, 0);
		got = frame_number(f, fl->orient);
		if (got != fl->n - 1)
			problem("%s: past the end: frame %d, not the last (%d)", fl->name, got, fl->n - 1);
		mm_frame_free(f);
	}
	/* fitted, smaller or bigger, its shape kept */
	f = mm_frame(m, d + fl->pts(7), fl->w / 2, 10000);
	if (!f || f->w != fl->w / 2 || abs(f->h - fl->h / 2) > 1 || frame_number(f, fl->orient) != 7)
		problem("%s: half width: %dx%d frame %d", fl->name, f ? f->w : 0, f ? f->h : 0, frame_number(f, fl->orient));
	mm_frame_free(f);
	f = mm_frame(m, d + fl->pts(7), 10000, fl->h / 3);
	if (!f || f->h != fl->h / 3 || abs(f->w - fl->w / 3) > 1 || frame_number(f, fl->orient) != 7)
		problem("%s: a third high: %dx%d frame %d", fl->name, f ? f->w : 0, f ? f->h : 0, frame_number(f, fl->orient));
	mm_frame_free(f);
	f = mm_frame(m, d + fl->pts(7), fl->w * 3, fl->h * 3);   /* (a small clip fills a big project) */
	if (!f || f->w != fl->w * 3 || abs(f->h - fl->h * 3) > 1 || frame_number(f, fl->orient) != 7)
		problem("%s: three times bigger: %dx%d frame %d", fl->name, f ? f->w : 0, f ? f->h : 0, frame_number(f, fl->orient));
	mm_frame_free(f);
	f = mm_frame(m, d + fl->pts(7), fl->w * 2, fl->h * 10);   /* (the narrower limit wins: twice as big) */
	if (!f || f->w != fl->w * 2 || abs(f->h - fl->h * 2) > 1)
		problem("%s: fitted by width: %dx%d", fl->name, f ? f->w : 0, f ? f->h : 0);
	mm_frame_free(f);
	/* odd sizes (rows that don't line up for swscale) */
	f = mm_frame(m, d + fl->pts(3), 101, 0);
	if (!f || f->w != 101 || frame_number(f, fl->orient) != 3)
		problem("%s: 101 wide: %dx%d frame %d", fl->name, f ? f->w : 0, f ? f->h : 0, frame_number(f, fl->orient));
	mm_frame_free(f);
	mm_close(m);
}

typedef struct {
	const char *name;
	int frames;
	int ok;
} Job;

static void *frames_job(void *arg)
{
	Job *j = arg;
	MmMedia *m = mm_open(path_of(j->name), 0, NULL, NULL, 0);
	j->ok = m != NULL;
	for (int k = 0; m && k < j->frames; k++) {
		MmFrame *f = mm_frame(m, k / 25.0, 0, 0);
		if (frame_number(f, 1) != k)
			j->ok = 0;
		mm_frame_free(f);
	}
	mm_close(m);
	return NULL;
}

static void *audio_job(void *arg)
{
	Job *j = arg;
	MmMedia *m = mm_open(path_of(j->name), 0, NULL, NULL, 0);
	j->ok = m != NULL;
	float buf[2 * 1000];
	for (int k = 0; m && k < 240; k++)
		if (mm_audio(m, k * 1000 / 48000.0, buf, 1000) < 0)
			j->ok = 0;
	mm_close(m);
	return NULL;
}

static void test_frames(void)
{
	static const Film films[] = {
	    {"b25.mp4", 125, pts25, 1, 320, 240, 25, 1, NULL},
	    {"ntsc.mkv", 120, pts30, 1, 320, 240, 30000, 1001, NULL},
	    {"ntsc.mp4", 120, pts30, 1, 320, 240, 30000, 1001, NULL},
	    {"vfr.mkv", 100, ptsvfr, 1, 320, 240, 0, 0, NULL},
	    {"vfr.mp4", 100, ptsvfr, 1, 320, 240, 0, 0, NULL},
	    {"offset.ts", 125, pts25, 1, 320, 240, 25, 1, NULL},
	    {"mpeg2.ts", 125, pts25, 1, 320, 240, 25, 1, NULL},
	    {"sar2.mp4", 50, pts25, 1, 640, 240, 25, 1, NULL},
	    {"rot90.mp4", 125, pts25, 8, 240, 320, 25, 1, "rot90.raw"},
	    {"rot180.mp4", 125, pts25, 3, 320, 240, 25, 1, "rot180.raw"},
	    {"rot270.mp4", 125, pts25, 6, 240, 320, 25, 1, "rot270.raw"},
	    {"rot90f.mp4", 125, pts25, 7, 240, 320, 25, 1, "rot90f.raw"},
	};
	for (size_t i = 0; i < sizeof films / sizeof *films; i++)
		test_film(&films[i], 0);
	test_film(&films[0], 1);   /* (VA-API asked for: there's no device here, so the processor's) */
	/* the TS's times start well after 0 */
	MmMedia *m = mm_open(path_of("offset.ts"), 0, NULL, NULL, 0);
	MmFrame *f = m ? mm_frame(m, 0, 0, 0) : NULL;
	if (!f || f->pts > 0.1)
		problem("offset.ts: the first frame at %.3f, not near 0 (the file's start not taken away?)", f ? f->pts : NAN);
	mm_frame_free(f);
	mm_close(m);
	/* a sound file has no pictures */
	m = mm_open(path_of("st48.flac"), 0, NULL, NULL, 0);
	f = m ? mm_frame(m, 0, 0, 0) : (MmFrame *)1;
	if (f)
		problem("st48.flac: a frame from a sound file");
	mm_close(m);
	/* two files at once on two threads, one for pictures and one for sound */
	Job a = {"b25.mp4", 125, 0}, b = {"b25.mp4", 0, 0};
	pthread_t ta, tb;
	pthread_create(&ta, NULL, frames_job, &a);
	pthread_create(&tb, NULL, audio_job, &b);
	pthread_join(ta, NULL);
	pthread_join(tb, NULL);
	if (!a.ok || !b.ok)
		problem("b25.mp4 on two threads: pictures %s, sound %s", a.ok ? "right" : "wrong", b.ok ? "right" : "wrong");
	/* not a media file at all, and no file */
	char err[256] = "";
	if ((m = mm_open(path_of("../mmtest-logs"), 0, NULL, err, sizeof err)) || !*err)
		problem("a folder opened (or no error said)");
	mm_close(m);
	err[0] = 0;
	if ((m = mm_open("/nonexistent.mp4", 0, NULL, err, sizeof err)) || !*err)
		problem("a missing file opened (or no error said)");
	mm_close(m);
}

/* ---------- stills ---------- */

static void test_still(const char *name, int orient, int w, int h)
{
	MmInfo in;
	char err[256] = "";
	MmMedia *m = mm_open(path_of(name), 1, &in, err, sizeof err);
	if (!m) {
		problem("%s: mm_open failed: %s", name, err);
		return;
	}
	if (!in.still || !in.has_video || in.has_audio || in.duration != 0 || in.w != w || in.h != h || in.fps_num)
		problem("%s: still %d video %d audio %d duration %g size %dx%d fps %d, not a %dx%d still", name, in.still,
		        in.has_video, in.has_audio, in.duration, in.w, in.h, in.fps_num, w, h);
	static const double ts[] = {0, 3.7, -1, 1000, 0.04};
	for (int i = 0; i < 5; i++) {
		MmFrame *f = mm_frame(m, ts[i], i == 4 ? w / 2 : 0, 0);
		int got = frame_number(f, orient);
		if (got != 5 || !patches_right(f, orient) || f->w != (i == 4 ? w / 2 : w))
			problem("%s: at %g: number %d (not 5), %dx%d, patches %s", name, ts[i], got, f ? f->w : 0, f ? f->h : 0,
			        f && patches_right(f, orient) ? "right" : "wrong");
		mm_frame_free(f);
	}
	float buf[2 * 64];
	if (mm_audio(m, 0, buf, 64) != 0 || buf[0] != 0)
		problem("%s: sound from a still", name);
	mm_close(m);
}

static void test_stills(void)
{
	test_still("still.jpg", 1, 320, 240);
	test_still("still.bmp", 1, 320, 240);
	test_still("still.webp", 1, 320, 240);
	test_still("exif6.jpg", 6, 240, 320);
	/* transparency: straight alpha in the file, premultiplied out */
	MmInfo in;
	MmMedia *m = mm_open(path_of("alpha.png"), 0, &in, NULL, 0);
	MmFrame *f = m ? mm_frame(m, 0, 0, 0) : NULL;
	if (!f || f->w != 64 || f->h != 48 || !in.still) {
		problem("alpha.png: %s", f ? "not a 64x48 still" : "no frame");
	} else {
		int bad = 0;
		for (int y = 0; y < 48 && !bad; y++)
			for (int x = 0; x < 64 && !bad; x++) {
				uint32_t p = f->px[y * 64 + x], a = x * 4;
				int er = (255 * a + 127) / 255, eg = (128 * a + 127) / 255, eb = (40 * a + 127) / 255;
				if ((p >> 24) != a || abs((int)(p >> 16 & 255) - er) > 1 || abs((int)(p >> 8 & 255) - eg) > 1 ||
				    abs((int)(p & 255) - eb) > 1) {
					problem("alpha.png at %d,%d: %08x, not premultiplied %02x%02x%02x%02x", x, y, p, a, er, eg, eb);
					bad = 1;
				}
			}
	}
	mm_frame_free(f);
	mm_close(m);
}

/* ---------- sound ---------- */

typedef double (*Wave)(int64_t i, int ch);
static double st48(int64_t i, int ch)
{
	if (i < 0 || i >= 144000)
		return 0;
	return ch ? 0.3 * sin(2 * M_PI * 375 * i / 48000) : 0.5 * sin(2 * M_PI * 1000 * i / 48000);
}
static double sine441(int64_t i, int ch)
{
	(void)ch;
	if (i < 0 || i >= 144000)
		return 0;
	return 0.5 * sin(2 * M_PI * 441 * i / 48000.0);
}

/* n samples from t compared with the wave (edge: samples this close to the file's ends not compared) */
static int check_read(MmMedia *m, const char *name, const char *how, double t, int n, Wave w, double tol, int64_t edge,
                      int64_t len)
{
	float *buf = malloc((size_t)n * 2 * sizeof *buf);
	int r = mm_audio(m, t, buf, n);
	int64_t s0 = llround(t * 48000);
	int ok = r == 0;
	if (r)
		problem("%s: %s: mm_audio at %.6f gave %d", name, how, t, r);
	for (int i = 0; ok && i < n; i++) {
		int64_t at = s0 + i;
		if ((at >= -edge && at < edge) || (at >= len - edge && at < len + edge))
			continue;
		for (int c = 0; c < 2; c++) {
			double e = w(at, c);
			if (fabs(buf[2 * i + c] - e) > tol) {
				problem("%s: %s: at sample %lld (read from %.6f, n %d), channel %d: %.5f, not %.5f", name, how,
				        (long long)at, t, n, c, buf[2 * i + c], e);
				ok = 0;
				break;
			}
		}
	}
	free(buf);
	return ok;
}

static void test_wave(const char *name, Wave w, double tol, int64_t edge)
{
	MmInfo in;
	MmMedia *m = mm_open(path_of(name), 0, &in, NULL, 0);
	if (!m || !in.has_audio || in.has_video || fabs(in.duration - 3) > 0.01) {
		problem("%s: %s", name, m ? "not 3 s of sound" : "didn't open");
		mm_close(m);
		return;
	}
	int64_t len = 144000;
	/* in order, in chunks of any size, the time summed as the editor would: no seeking after the first */
	double t = 0;
	int first = 1;
	for (int bad = 0; t < 3.3 && !bad;) {
		int n = 1 + rnd() % 3000;
		if (first)
			nseeks = 0;
		bad = !check_read(m, name, "in order", t, n, w, tol, edge, len);
		if (first)
			first = 0, nseeks = 0;
		t += n / 48000.0;
	}
	if (nseeks)
		problem("%s: reading in order sought %d times", name, nseeks);
	/* anywhere at all, before and after the sound too */
	for (int i = 0, bad = 0; i < 150 && !bad; i++) {
		double at = rnd() % 4 ? rndf() * 3.4 - 0.2 : (int)(rndf() * 3.4 * 48000 - 9600) / 48000.0;
		bad = !check_read(m, name, "at random", at, 1 + rnd() % 6000, w, tol, edge, len);
	}
	/* stepping back a little at a time */
	for (int i = 0, bad = 0; i < 30 && !bad; i++)
		bad = !check_read(m, name, "backwards", 2.0 - i * 0.05, 1200, w, tol, edge, len);
	/* a short way on, not where the last read ended: decoded on to (no seek) */
	check_read(m, name, "on", 1.0, 480, w, tol, edge, len);
	nseeks = 0;
	check_read(m, name, "on", 1.0 + 0.1, 480, w, tol, edge, len);
	if (nseeks)
		problem("%s: 0.1 s on sought", name);
	mm_close(m);
}

/* the clicks found: the biggest sample within 400 of where each should be (offset: where the file's 0 is) */
static void test_clicks(const char *name, const double *at, int n, double rate, double tol, int seq)
{
	MmInfo in;
	MmMedia *m = mm_open(path_of(name), 0, &in, NULL, 0);
	if (!m || !in.has_audio) {
		problem("%s: %s", name, m ? "no sound" : "didn't open");
		mm_close(m);
		return;
	}
	double d = 0;   /* (a film: its sound is placed by its first frame's time) */
	if (in.has_video) {
		MmFrame *f = mm_frame(m, 0, 0, 0);
		d = f ? f->pts : 0;
		mm_frame_free(f);
	}
	float buf[2 * 1000];
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < n; i++) {
			double e = round(at[i] * rate) * 48000 / rate + d * 48000;
			int64_t from = (int64_t)e - 400;
			if (pass == 1 && seq) {   /* (the second time from a little before, read up to it in pieces) */
				for (int64_t s = from - 48000; s < from; s += 1000)
					mm_audio(m, s / 48000.0, buf, 1000);
			}
			mm_audio(m, from / 48000.0, buf, 801);
			int best = 0;
			for (int k = 1; k < 801; k++)
				if (fabsf(buf[2 * k]) > fabsf(buf[2 * best]))
					best = k;
			if (fabs(from + best - e) > tol || fabsf(buf[2 * best]) < 0.3 || buf[2 * best] != buf[2 * best + 1])
				problem("%s: the click at %.6f s found at sample %lld (%.3f), not %.1f (+-%g)", name, at[i],
				        (long long)(from + best), buf[2 * best], e, tol);
		}
	mm_close(m);
}

static void test_audio(void)
{
	test_wave("st48.flac", st48, 1e-4, 0);
	test_wave("st48.wav", st48, 1e-4, 0);
	test_wave("sine44.wav", sine441, 3e-3, 64);   /* (resampled: the filter's edges at the ends aren't compared) */
	static const double clicks[] = {0.5, 1.234567, 2.5}, film[] = {0.5, 1.234567, 2.5, 4.0};
	test_clicks("imp44.wav", clicks, 3, 44100, 1.0, 1);
	test_clicks("imp48.wav", clicks, 3, 48000, 0.0, 1);
	test_clicks("imp44.m4a", clicks, 3, 44100, 2.0, 1);
	test_clicks("imp44.mp3", clicks, 3, 44100, 2.0, 1);
	test_clicks("b25.mp4", film, 4, 48000, 2.0, 1);
	test_clicks("offset.ts", film, 4, 48000, 2.0, 1);
	/* no sound in the file: silence, and no error */
	MmMedia *m = mm_open(path_of("vfr.mkv"), 0, NULL, NULL, 0);
	float buf[2 * 100];
	buf[0] = 1;
	if (!m || mm_audio(m, 1, buf, 100) != 0 || buf[0] != 0)
		problem("vfr.mkv: no sound, but mm_audio didn't give silence");
	mm_close(m);
	/* pictures and sound from the one MmMedia, taking turns */
	MmInfo in;
	m = mm_open(path_of("b25.mp4"), 0, &in, NULL, 0);
	for (int k = 0; m && k < 50; k++) {
		MmFrame *f = mm_frame(m, k / 25.0, 0, 0);
		if (frame_number(f, 1) != k)
			problem("b25.mp4, taking turns with sound: frame %d, not %d", frame_number(f, 1), k);
		mm_frame_free(f);
		float b2[2 * 1920];
		mm_audio(m, k / 25.0, b2, 1920);
		int click = k == 12 || k == 30;   /* (the clicks at 0.5 s and 1.234567 s) */
		float mx = 0;
		for (int i = 0; i < 1920; i++)
			mx = fmaxf(mx, fabsf(b2[2 * i]));
		if ((mx > 0.3) != click)
			problem("b25.mp4, taking turns with pictures: the loudest at frame %d is %.3f", k, mx);
	}
	mm_close(m);
}

/* ---------- loudness ---------- */

static void test_peaks(void)
{
	MmMedia *m = mm_open(path_of("imp44.wav"), 0, NULL, NULL, 0);
	float *pk = NULL;
	int n = 0;
	if (!m || mm_peaks(m, 100, &pk, &n, NULL) || n != 300)
		problem("imp44.wav: mm_peaks: %d buckets, not 300", n);
	else {
		static const double clicks[] = {0.5, 1.234567, 2.5};
		for (int i = 0; i < n; i++) {
			int click = 0;
			for (int c = 0; c < 3; c++)
				click |= i == (int)(round(clicks[c] * 44100) * 100 / 44100);
			if (click ? fabsf(pk[i] - 0.9f) > 0.001f : pk[i] != 0) {
				problem("imp44.wav: bucket %d is %.4f, not %.1f", i, pk[i], click ? 0.9 : 0.0);
				break;
			}
		}
		/* sound read afterwards, from the same MmMedia, still sample-exact */
		float buf[2 * 801];
		double e = round(1.234567 * 44100) * 48000 / 44100;
		mm_audio(m, ((int64_t)e - 400) / 48000.0, buf, 801);
		int best = 0;
		for (int k = 1; k < 801; k++)
			if (fabsf(buf[2 * k]) > fabsf(buf[2 * best]))
				best = k;
		if (fabs((int64_t)e - 400 + best - e) > 1)
			problem("imp44.wav: after mm_peaks the click is %g samples out", (int64_t)e - 400 + best - e);
	}
	free(pk);
	mm_close(m);
	m = mm_open(path_of("sine44.wav"), 0, NULL, NULL, 0);
	pk = NULL;
	if (!m || mm_peaks(m, 30, &pk, &n, NULL) || n != 90)
		problem("sine44.wav: mm_peaks: %d buckets, not 90", n);
	else
		for (int i = 0; i < n; i++)
			if (pk[i] < 0.49f || pk[i] > 0.501f) {
				problem("sine44.wav: bucket %d is %.4f, not 0.5", i, pk[i]);
				break;
			}
	free(pk);
	mm_close(m);
	/* a film's sound, at a rate that doesn't divide the samples evenly; and given up */
	MmInfo in;
	m = mm_open(path_of("b25.mp4"), 0, &in, NULL, 0);
	pk = NULL;
	if (!m || mm_peaks(m, 7, &pk, &n, NULL) || n != (int)ceil(in.duration * 7))
		problem("b25.mp4: mm_peaks: %d buckets, not %d", n, m ? (int)ceil(in.duration * 7) : 0);
	else {
		static const double film[] = {0.5, 1.234567, 2.5, 4.0};
		for (int c = 0; c < 4; c++)
			if (pk[(int)(film[c] * 7)] < 0.5f)
				problem("b25.mp4: the click at %g isn't in bucket %d (%.3f)", film[c], (int)(film[c] * 7), pk[(int)(film[c] * 7)]);
	}
	free(pk);
	volatile int cancel = 1;
	pk = (float *)1;
	if (m && (mm_peaks(m, 100, &pk, &n, &cancel) != -1 || pk))
		problem("b25.mp4: mm_peaks didn't give up when cancelled");
	if (pk != (float *)1)
		free(pk);
	MmFrame *f = m ? mm_frame(m, 2.0, 0, 0) : NULL;   /* (the pictures don't mind) */
	if (frame_number(f, 1) != 50)
		problem("b25.mp4: after mm_peaks, frame %d at 2 s", frame_number(f, 1));
	mm_frame_free(f);
	mm_close(m);
	m = mm_open(path_of("vfr.mkv"), 0, &in, NULL, 0);   /* (no sound: silence, as long as the film) */
	pk = NULL;
	if (!m || mm_peaks(m, 10, &pk, &n, NULL) || n != (int)ceil(in.duration * 10) || (n && pk[0] != 0))
		problem("vfr.mkv: mm_peaks with no sound: %d buckets", n);
	free(pk);
	mm_close(m);
}

/* ---------- rendering out ---------- */

#define EX_N 50          /* frames, at 25 fps: 2 s */
#define EX_A 96000       /* samples */
static double ex_wave(int64_t i, int ch)
{
	(void)ch;
	double v = 0.3 * sin(2 * M_PI * 440 * i / 48000.0);
	if (i == 38400 || i == 72000)   /* (clicks at 0.8 s, frame 20, and at 1.5 s) */
		v += 0.6;
	return v;
}

static int lossless_audio(MmFormat f)
{
	return f == MM_MKV_H264_FLAC || f == MM_MOV_PRORES || f == MM_AUDIO_FLAC || f == MM_AUDIO_WAV;
}

static int write_export(const char *path, const MmExportSettings *s, int abort_after)
{
	char err[256] = "";
	MmExport *e = mm_export_open(path, s, err, sizeof err);
	if (!e) {
		problem("export %s: mm_export_open: %s", path, err);
		return -1;
	}
	if (!*mm_export_encoder(e))
		problem("export %s: no encoder named", path);
	int stride = s->w + 7;
	uint32_t *px = malloc((size_t)stride * s->h * 4);
	float *pcm = malloc(5000 * 2 * sizeof *pcm);
	int vi = 0, ai = 0, r = 0;
	while ((vi < EX_N || ai < EX_A) && !r) {
		if (abort_after && vi == abort_after) {
			mm_export_abort(e);
			free(px);
			free(pcm);
			return 0;
		}
		if (vi < EX_N && (ai >= EX_A || rnd() % 2)) {
			draw_pattern(px, s->w, s->h, stride, vi++);
			r = mm_export_video(e, px, stride);
		} else {
			int n = 1 + rnd() % 5000;
			if (n > EX_A - ai)
				n = EX_A - ai;
			for (int i = 0; i < n; i++)
				pcm[2 * i] = pcm[2 * i + 1] = (float)ex_wave(ai + i, 0);
			r = mm_export_audio(e, pcm, n);
			ai += n;
		}
	}
	free(px);
	free(pcm);
	if (r) {
		problem("export %s: writing failed", path);
		mm_export_abort(e);
		return -1;
	}
	if (mm_export_close(e, err, sizeof err)) {
		problem("export %s: mm_export_close: %s", path, err);
		return -1;
	}
	return 0;
}

static void check_export_audio(MmMedia *m, const char *path, MmFormat fmt, double d)
{
	/* the whole of it read in order: the clicks where they were, the end where the pictures end */
	int n = EX_A + 48000;
	float *buf = calloc((size_t)n * 2, sizeof *buf);
	for (int at = 0; at < n; at += 1000)
		mm_audio(m, d + at / 48000.0, buf + 2 * at, n - at < 1000 ? n - at : 1000);
	double tol = lossless_audio(fmt) ? 0 : 2;
	static const int clicks[] = {38400, 72000};
	for (int c = 0; c < 2; c++) {
		int best = clicks[c] - 400;   /* (the sine taken away: what's left is the click) */
		double most = 0;
		for (int k = clicks[c] - 400; k < clicks[c] + 400; k++)
			if (fabs(buf[2 * k] - 0.3 * sin(2 * M_PI * 440 * k / 48000.0)) > most)
				most = fabs(buf[2 * k] - 0.3 * sin(2 * M_PI * 440 * k / 48000.0)), best = k;
		if (abs(best - clicks[c]) > tol)
			problem("export %s: the click at sample %d found at %d", path, clicks[c], best);
	}
	int last = 0;
	for (int k = 0; k < n; k++)
		if (fabsf(buf[2 * k]) > 0.05f)
			last = k;
	if (abs((last + 1) - EX_A) > 1920)   /* (a frame) */
		problem("export %s: the sound ends at %.4f s, the pictures at %.4f", path, (last + 1) / 48000.0, EX_A / 48000.0);
	if (lossless_audio(fmt)) {   /* (sample for sample, 16-bit) */
		for (int k = 0; k < EX_A; k++)
			if (fabs(buf[2 * k] - ex_wave(k, 0)) > 2e-4 || buf[2 * k] != buf[2 * k + 1]) {
				problem("export %s: sample %d is %.5f, not %.5f", path, k, buf[2 * k], ex_wave(k, 0));
				break;
			}
		for (int k = EX_A; k < n; k++)
			if (buf[2 * k] != 0) {
				problem("export %s: sound after the end, at sample %d", path, k);
				break;
			}
	}
	free(buf);
}

static void test_export_format(MmFormat fmt, int w, int h, int hw, int quality)
{
	char path[4096];
	snprintf(path, sizeof path, "%s/out/x%d_%dx%d%s%s", D, fmt, w, h, hw ? "_hw" : "", mm_format_ext(fmt));
	MmExportSettings s = {fmt, w, h, 25, 1, quality, 900, 160, hw};
	if (write_export(path, &s, 0))
		return;
	char part[4200];
	snprintf(part, sizeof part, "%s/out/.%s.part", D, strrchr(path, '/') + 1);
	if (access(part, F_OK) == 0)
		problem("export %s: the .part file was left", path);
	int ew = fmt == MM_GIF || fmt == MM_PNG_SEQ ? w : w & ~1, eh = fmt == MM_GIF || fmt == MM_PNG_SEQ ? h : h & ~1;
	if (fmt == MM_PNG_SEQ) {   /* (a folder of numbered pictures) */
		for (int k = 1; k <= EX_N + 1; k++) {
			char name[4200];
			snprintf(name, sizeof name, "%s/%06d.png", path, k);
			if ((access(name, F_OK) == 0) != (k <= EX_N))
				problem("export %s: %06d.png %s", path, k, k <= EX_N ? "missing" : "there, past the end");
		}
		for (int k = 1; k <= EX_N; k += 7) {
			char name[4200];
			snprintf(name, sizeof name, "%s/%06d.png", path, k);
			MmInfo in;
			MmMedia *m = mm_open(name, 0, &in, NULL, 0);
			MmFrame *f = m ? mm_frame(m, 0, 0, 0) : NULL;
			if (!f || frame_number(f, 1) != k - 1 || f->w != w || f->h != h || !patches_right(f, 1))
				problem("export %s: %06d.png has frame %d (%dx%d)", path, k, frame_number(f, 1), f ? f->w : 0, f ? f->h : 0);
			mm_frame_free(f);
			mm_close(m);
		}
		return;
	}
	MmInfo in;
	char err[256] = "";
	MmMedia *m = mm_open(path, 0, &in, err, sizeof err);
	if (!m) {
		problem("export %s: reading it back: %s", path, err);
		return;
	}
	if (in.has_video != mm_format_has_video(fmt) || in.has_audio != mm_format_has_audio(fmt))
		problem("export %s: video %d audio %d", path, in.has_video, in.has_audio);
	if (fabs(in.duration - 2.0) > 0.045)
		problem("export %s: %.4f s long, not 2", path, in.duration);
	double d = 0;
	if (in.has_video) {
		if (in.w != ew || in.h != eh)
			problem("export %s: %dx%d, not %dx%d", path, in.w, in.h, ew, eh);
		if (in.fps_num * 1 != 25 * in.fps_den)
			problem("export %s: %d/%d fps", path, in.fps_num, in.fps_den);
		MmFrame *f = mm_frame(m, -1, 0, 0);
		d = f ? f->pts : 0;
		if (!f || frame_number(f, 1) != 0 || !patches_right(f, 1) || fabs(d) > 0.001)
			problem("export %s: the first frame is %d, at %.4f", path, frame_number(f, 1), d);
		mm_frame_free(f);
		for (int k = 0, bad = 0; k < EX_N && bad < 3; k++)
			for (int half = 0; half < 2; half++) {
				f = mm_frame(m, d + (k + 0.5 * half) / 25.0, 0, 0);
				if (frame_number(f, 1) != k || (half == 0 && fabs(f->pts - d - k / 25.0) > 0.006)) {
					problem("export %s: at %.3f frame %d (pts %.4f), not %d", path, (k + 0.5 * half) / 25.0, frame_number(f, 1),
					        f ? f->pts : NAN, k);
					bad++;
				}
				mm_frame_free(f);
			}
		f = mm_frame(m, d + 10, 0, 0);
		if (frame_number(f, 1) != EX_N - 1)
			problem("export %s: past the end frame %d", path, frame_number(f, 1));
		mm_frame_free(f);
	}
	if (in.has_audio)
		check_export_audio(m, path, fmt, d);
	mm_close(m);
}

static void test_export(void)
{
	char out[4096];
	snprintf(out, sizeof out, "%s/out", D);
	mkdir(out, 0777);
	static const char *const exts[MM_FORMAT_COUNT] = {".mp4", ".mp4", ".webm", ".webm", ".mkv", ".mov", ".gif", "", ".flac", ".mp3", ".wav", ".ogg"};
	for (int f = 0; f < MM_FORMAT_COUNT; f++) {
		if (strcmp(mm_format_ext(f), exts[f]))
			problem("format %d: extension \"%s\", not \"%s\"", f, mm_format_ext(f), exts[f]);
		if (!mm_format_available(f))
			problem("format %d (%s): not available, but this FFmpeg has everything", f, exts[f]);
		if (mm_format_has_video(f) != (f <= MM_PNG_SEQ) || mm_format_has_audio(f) != (f != MM_GIF && f != MM_PNG_SEQ))
			problem("format %d: has_video %d has_audio %d", f, mm_format_has_video(f), mm_format_has_audio(f));
	}
	if (mm_format_available(MM_FORMAT_COUNT) || mm_format_available(-1))
		problem("a format past the end is available");
	for (int f = 0; f < MM_FORMAT_COUNT; f++)
		if (mm_format_available(f))
			test_export_format(f, 320, 240, 0, 70);
	test_export_format(MM_MP4_H264, 321, 241, 1, 70);   /* (odd: rounded down; VA-API asked for, not there) */
	test_export_format(MM_MP4_H264, 320, 240, 0, 0);    /* (by bit rate) */
	test_export_format(MM_WEBM_VP9, 320, 240, 0, 0);
	test_export_format(MM_GIF, 321, 241, 0, 70);
	/* given up: nothing left behind */
	char path[4200];
	snprintf(path, sizeof path, "%s/abandoned.mp4", out);
	MmExportSettings s = {MM_MP4_H264, 320, 240, 25, 1, 70, 0, 160, 0};
	write_export(path, &s, 5);
	char part[4300];
	snprintf(part, sizeof part, "%s/.abandoned.mp4.part", out);
	if (access(path, F_OK) == 0 || access(part, F_OK) == 0)
		problem("an abandoned export left a file behind");
	snprintf(path, sizeof path, "%s/abandoned_png", out);
	s.format = MM_PNG_SEQ;
	write_export(path, &s, 5);
	if (access(path, F_OK) == 0)
		problem("an abandoned PNG sequence left its folder behind");
	/* somewhere it can't be written; settings that make no sense */
	char err[256] = "";
	s.format = MM_MP4_H264;
	MmExport *e = mm_export_open("/nonexistent/x.mp4", &s, err, sizeof err);
	if (e || !*err)
		problem("an export into a missing folder opened (or said nothing)");
	if (e)
		mm_export_abort(e);
	s.fps_num = 0;
	err[0] = 0;
	e = mm_export_open(path, &s, err, sizeof err);
	if (e || !*err)
		problem("an export at 0 fps opened (or said nothing)");
	if (e)
		mm_export_abort(e);
}

/* ---------- playing ---------- */

/* until the count moves (and it's checked never to go back): 0, or -1 if it didn't in secs */
static int wait_moving(MmOut *o, double secs)
{
	int64_t first = mm_out_played(o), prev = first;
	for (double t0 = now(); now() - t0 < secs; nap(0.002)) {
		int64_t p = mm_out_played(o);
		if (p < prev)
			problem("mm_out_played went back: %lld after %lld", (long long)p, (long long)prev);
		prev = p;
		if (p > first + 960)
			return 0;
	}
	return -1;
}

/* how fast the count goes, against the clock, over secs (checked never to go back) */
static double played_rate(MmOut *o, double secs)
{
	int64_t p0 = mm_out_played(o), prev = p0;
	double t0 = now();
	while (now() - t0 < secs) {
		int64_t p = mm_out_played(o);
		if (p < prev)
			problem("mm_out_played went back: %lld after %lld", (long long)p, (long long)prev);
		prev = p;
		nap(0.002);
	}
	return (mm_out_played(o) - p0) / 48000.0 / (now() - t0);
}

typedef struct {
	volatile int64_t pulled;
} PullState;

static void pull(float *out, int n, void *arg)
{
	PullState *p = arg;
	for (int i = 0; i < n; i++)
		out[2 * i] = out[2 * i + 1] = 0.1f * (float)sin(2 * M_PI * 440 * (p->pulled + i) / 48000.0);
	p->pulled += n;
}

static void test_out(void)
{
	char err[256] = "";
	PullState ps = {0};
	/* no PulseAudio: NULL, and a reason */
	char *old = getenv("PULSE_SERVER") ? strdup(getenv("PULSE_SERVER")) : NULL;
	setenv("PULSE_SERVER", "unix:/nonexistent/pulse", 1);
	MmOut *o = mm_out_open(pull, &ps, err, sizeof err);
	if (o || !*err)
		problem("mm_out_open with no PulseAudio: %s", o ? "opened" : "no error said");
	mm_out_close(o);
	if (old) {
		setenv("PULSE_SERVER", old, 1);
		free(old);
	} else
		unsetenv("PULSE_SERVER");
	err[0] = 0;
	o = mm_out_open(pull, &ps, err, sizeof err);
	if (!o)
		return;   /* (no server here: nothing more to try) */
	/* (a sink can take a while to start: a null sink waking takes about a second) */
	if (wait_moving(o, 3) < 0) {
		problem("nothing played in 3 s");
		mm_out_close(o);
		return;
	}
	double r = played_rate(o, 0.5);
	if (r < 0.8 || r > 1.2)
		problem("playing, the count went at %.2f times the real time", r);
	if (ps.pulled < mm_out_played(o))
		problem("more played (%lld) than pulled (%lld)", (long long)mm_out_played(o), (long long)ps.pulled);
	mm_out_pause(o, 1);
	int64_t paused_at = mm_out_played(o);
	nap(0.05);
	int64_t pulled = ps.pulled;
	nap(0.3);
	if (ps.pulled != pulled)
		problem("paused, but pull was called (%lld more)", (long long)(ps.pulled - pulled));
	int64_t p2 = mm_out_played(o);
	if (p2 != paused_at)
		problem("paused, but the count moved from %lld to %lld", (long long)paused_at, (long long)p2);
	mm_out_pause(o, 0);
	if (wait_moving(o, 3) < 0)
		problem("nothing played in 3 s after pausing ended");
	else if ((r = played_rate(o, 0.4)) < 0.8 || r > 1.2)
		problem("after pausing, the count went at %.2f times the real time", r);
	mm_out_reset(o);
	int64_t p4 = mm_out_played(o);
	if (p4 != 0)
		problem("just after mm_out_reset: %lld played", (long long)p4);
	if (wait_moving(o, 3) < 0)
		problem("nothing played in 3 s after mm_out_reset");
	else {
		if (mm_out_played(o) > 0.2 * 48000)   /* (from 0 again) */
			problem("after mm_out_reset the count started at %lld", (long long)mm_out_played(o));
		if ((r = played_rate(o, 0.4)) < 0.8 || r > 1.2)
			problem("after mm_out_reset, the count went at %.2f times the real time", r);
	}
	mm_out_close(o);
}

/* ---------- speed ---------- */

#ifdef MM_PERF
static void perf(void)
{
	MmInfo in;
	MmMedia *m = mm_open(path_of("hd.mp4"), 0, &in, NULL, 0);
	if (!m) {
		problem("hd.mp4 didn't open");
		return;
	}
	static const int sizes[][2] = {{0, 0}, {480, 270}};
	for (int s = 0; s < 2; s++) {
		MmFrame *f = mm_frame(m, 0, sizes[s][0], sizes[s][1]);
		mm_frame_free(f);
		double t0 = now();
		int bad = 0;
		for (int k = 0; k < 300; k++) {
			f = mm_frame(m, k / 30.0, sizes[s][0], sizes[s][1]);
			bad += frame_number(f, 1) != k;
			mm_frame_free(f);
		}
		double dt = now() - t0;
		printf("1080p30 H.264, frames in order at %s: %.0f frames/s (%d wrong)\n", s ? "480x270" : "full size", 300 / dt, bad);
	}
	double t0 = now();
	for (int i = 0; i < 30; i++) {
		MmFrame *f = mm_frame(m, rndf() * 9.9, 480, 270);
		mm_frame_free(f);
	}
	printf("1080p30 H.264, a frame at random (GOP 2 s): %.0f ms each\n", (now() - t0) / 30 * 1000);
	/* the conversion alone: the same frame asked for again and again */
	t0 = now();
	for (int i = 0; i < 100; i++) {
		MmFrame *f = mm_frame(m, 5.0, 0, 0);
		mm_frame_free(f);
	}
	printf("1080p, converting a decoded frame (yuv420p to BGRA, full size, plus the copy out): %.2f ms\n", (now() - t0) / 100 * 1000);
	float *buf = malloc(48000 * 2 * sizeof *buf);
	MmMedia *ma = mm_open(path_of("hd.mp4"), 0, NULL, NULL, 0);
	mm_close(ma);
	ma = mm_open(path_of("st48.flac"), 0, NULL, NULL, 0);
	t0 = now();
	for (int i = 0; i < 200; i++)
		mm_audio(ma, rndf() * 2.5, buf, 4800);
	printf("FLAC, 100 ms of sound from anywhere: %.2f ms each\n", (now() - t0) / 200 * 1000);
	mm_close(ma);
	free(buf);
	mm_close(m);
	for (int hd = 0; hd < 2; hd++) {
		int w = hd ? 1920 : 1280, h = hd ? 1080 : 720, n = 150;
		char path[4096];
		snprintf(path, sizeof path, "%s/out/perf%d.mp4", D, h);
		MmExportSettings s = {MM_MP4_H264, w, h, 30, 1, 70, 0, 160, 0};
		char err[256];
		MmExport *e = mm_export_open(path, &s, err, sizeof err);
		uint32_t *px = malloc((size_t)w * h * 4);
		float *pcm = calloc(1600 * 2, sizeof *pcm);
		t0 = now();
		for (int k = 0; k < n && e; k++) {
			draw_pattern(px, w, h, w, k);
			for (int y = h / 2; y < h; y += 2)   /* (some moving detail, so it's not all flat) */
				for (int x = (k * 7) % 64; x < w; x += 64)
					px[(size_t)y * w + x] = 0xff000000 | (uint32_t)(x * y * 2654435761u >> 8);
			mm_export_video(e, px, w);
			mm_export_audio(e, pcm, 1600);
		}
		if (e)
			mm_export_close(e, err, sizeof err);
		printf("exporting %dp30 H.264 (libx264 \"fast\", CRF 23) + AAC: %.1f frames/s\n", h, n / (now() - t0));
		free(px);
		free(pcm);
	}
}
#endif

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "mmtest DIR [all|frames|stills|audio|peaks|export|out|perf]\n");
		return 2;
	}
	D = argv[1];
	const char *what = argc > 2 ? argv[2] : "all";
	int all = !strcmp(what, "all");
	av_log_set_level(AV_LOG_QUIET);
	if (all || !strcmp(what, "frames"))
		test_frames();
	if (all || !strcmp(what, "stills"))
		test_stills();
	if (all || !strcmp(what, "audio"))
		test_audio();
	if (all || !strcmp(what, "peaks"))
		test_peaks();
	if (all || !strcmp(what, "export"))
		test_export();
	if (all || !strcmp(what, "out"))
		test_out();
#ifdef MM_PERF
	if (!strcmp(what, "perf"))
		perf();
#endif
	return problems ? 1 : 0;
}
