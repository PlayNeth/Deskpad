/* The visualizations, for sound without pictures. Bars: a spectrum, as a graphic equalizer's lights (green, then
 * yellow, then red at the top), falling back slowly, each with a peak that lingers. The others, as the players of
 * the 2000s had them: Scope (the wave, glowing), Swirl (each frame the last one turned and drawn in, the wave
 * round the middle), Starburst (sparks thrown out, each band its colour), Kaleidoscope and Tunnel; they move with the music (the bass, and its beats). Those
 * are drawn into a picture at half the size, faded and warped there with SSE2 where it can, then doubled.
 * 1024 samples, a Hann window and a radix-2 FFT (SSE2 four at a time where it can), bands spaced as the ear hears
 * them. */
#include "media.h"

#include <X11/Xutil.h>
#include <emmintrin.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define N 1024
#define MAX_BARS 64

static float win[N] __attribute__((aligned(16)));
static float cosv[N / 2], sinv[N / 2];
static float tw_r[N] __attribute__((aligned(16))), tw_i[N] __attribute__((aligned(16)));
static int ready;
static float level[MAX_BARS], peak[MAX_BARS];
static int peak_hold[MAX_BARS];

static void init(void)
{
	for (int i = 0; i < N; i++)
		win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / (N - 1));
	for (int i = 0; i < N / 2; i++) {
		cosv[i] = cosf(2 * (float)M_PI * i / N);
		sinv[i] = -sinf(2 * (float)M_PI * i / N);
	}
	for (int len = 8; len <= N; len <<= 1) {
		int half = len >> 1, step = N / len;
		for (int k = 0; k < half; k++) {
			tw_r[half + k] = cosv[k * step];
			tw_i[half + k] = sinv[k * step];
		}
	}
	ready = 1;
}

static uint32_t *pic, *prev, *full;   /* (half size: this frame and the last; full size: what's shown) */
static int pw_, ph_, fw_, fh_;
static float t_now, bass_avg, energy, gain = 1;
static int beat, beat_glow;
static int nspark;   /* (Starburst's sparks in flight) */

void viz_reset(void)
{
	memset(level, 0, sizeof level);
	memset(peak, 0, sizeof peak);
	memset(peak_hold, 0, sizeof peak_hold);
	if (pic)
		memset(pic, 0, (size_t)pw_ * ph_ * 4);
	if (prev)
		memset(prev, 0, (size_t)pw_ * ph_ * 4);
	nspark = 0;
	bass_avg = 0, beat_glow = 0;
}

const char *const viz_names[VIZ_STYLES] = {N_("Bars"), N_("Scope"), N_("Swirl"), N_("Starburst"), N_("Kaleidoscope"),
                                           N_("Tunnel")};

/* in place: re, im (bit-reversed first) */
static void fft(float *re, float *im)
{
	for (int i = 1, j = 0; i < N; i++) {
		int bit = N >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			float t = re[i];
			re[i] = re[j], re[j] = t;
			t = im[i];
			im[i] = im[j], im[j] = t;
		}
	}
	for (int len = 2; len <= 4; len <<= 1) {
		int half = len >> 1, step = N / len;
		for (int i = 0; i < N; i += len)
			for (int k = 0; k < half; k++) {
				float wr = cosv[k * step], wi = sinv[k * step];
				float xr = re[i + k + half] * wr - im[i + k + half] * wi;
				float xi = re[i + k + half] * wi + im[i + k + half] * wr;
				re[i + k + half] = re[i + k] - xr;
				im[i + k + half] = im[i + k] - xi;
				re[i + k] += xr;
				im[i + k] += xi;
			}
	}
	for (int len = 8; len <= N; len <<= 1) {
		int half = len >> 1;
		const float *tr = tw_r + half, *ti = tw_i + half;
		for (int i = 0; i < N; i += len)
			for (int k = 0; k < half; k += 4) {
				__m128 wr = _mm_load_ps(tr + k), wi = _mm_load_ps(ti + k);
				__m128 ur = _mm_load_ps(re + i + k), ui = _mm_load_ps(im + i + k);
				__m128 vr = _mm_load_ps(re + i + k + half), vi = _mm_load_ps(im + i + k + half);
				__m128 xr = _mm_sub_ps(_mm_mul_ps(vr, wr), _mm_mul_ps(vi, wi));
				__m128 xi = _mm_add_ps(_mm_mul_ps(vr, wi), _mm_mul_ps(vi, wr));
				_mm_store_ps(re + i + k + half, _mm_sub_ps(ur, xr));
				_mm_store_ps(im + i + k + half, _mm_sub_ps(ui, xi));
				_mm_store_ps(re + i + k, _mm_add_ps(ur, xr));
				_mm_store_ps(im + i + k, _mm_add_ps(ui, xi));
			}
	}
}

/* ---------- what the music's doing ---------- */

static float re[N] __attribute__((aligned(16))), im[N] __attribute__((aligned(16))), pw[N / 2] __attribute__((aligned(16)));
static float wave[N];

static void analyse(const float *samples, int n)
{
	if (n >= N) {
		const float *src = samples + n - N;
		memcpy(wave, src, sizeof wave);
		for (int i = 0; i < N; i += 4)   /* (windowed: four at a time) */
			_mm_store_ps(re + i, _mm_mul_ps(_mm_loadu_ps(src + i), _mm_load_ps(win + i)));
		memset(im, 0, sizeof im);
		fft(re, im);
		for (int i = 0; i < N / 2; i += 4) {   /* (power: re² + im²) */
			__m128 r = _mm_load_ps(re + i), m = _mm_load_ps(im + i);
			_mm_store_ps(pw + i, _mm_add_ps(_mm_mul_ps(r, r), _mm_mul_ps(m, m)));
		}
	} else {
		memset(pw, 0, sizeof pw);
		memset(wave, 0, sizeof wave);
	}
	/* the wave made as tall as the room, whatever the volume (following its loudest, slowly): SSE2, |x| as the
	   sign bit cleared, four at a time */
	const __m128 nosign = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
	__m128 mx = _mm_setzero_ps(), sum = _mm_setzero_ps();
	for (int i = 0; i < N; i += 4)
		mx = _mm_max_ps(mx, _mm_and_ps(_mm_loadu_ps(wave + i), nosign));
	mx = _mm_max_ps(mx, _mm_shuffle_ps(mx, mx, _MM_SHUFFLE(1, 0, 3, 2)));
	mx = _mm_max_ps(mx, _mm_shuffle_ps(mx, mx, _MM_SHUFFLE(2, 3, 0, 1)));
	float top = _mm_cvtss_f32(mx);
	float want = top > 0.01f ? 0.9f / top : 1;
	gain = want < gain ? want : gain + (want - gain) * 0.05f;
	gain = gain > 30 ? 30 : gain;
	const __m128 g = _mm_set1_ps(gain);
	for (int i = 0; i < N; i += 4)
		_mm_storeu_ps(wave + i, _mm_mul_ps(_mm_loadu_ps(wave + i), g));
	/* the bass (up to 280 Hz), against how loud it's been lately: a beat when it jumps */
	float b = 0;
	for (int k = 1; k < 7; k++)
		b += pw[k];
	for (int k = 4; k < N / 2; k += 4)
		sum = _mm_add_ps(sum, _mm_load_ps(pw + k));
	sum = _mm_add_ps(sum, _mm_shuffle_ps(sum, sum, _MM_SHUFFLE(1, 0, 3, 2)));
	sum = _mm_add_ps(sum, _mm_shuffle_ps(sum, sum, _MM_SHUFFLE(2, 3, 0, 1)));
	float all = _mm_cvtss_f32(sum) + pw[1] + pw[2] + pw[3];
	b = sqrtf(b) / (N / 4.0f);
	energy = energy * 0.8f + 0.2f * (sqrtf(all) / (N / 4.0f));
	beat = b > bass_avg * 1.45f + 0.02f && beat_glow < 6;
	bass_avg = bass_avg * 0.93f + b * 0.07f;
	beat_glow = beat ? 12 : beat_glow > 0 ? beat_glow - 1 : 0;
	t_now += 0.033f * (1 + energy * 2);
}

/* band [f0, f1) in Hz (48 kHz: 46.9 Hz a bin): 0 to 1, -60 dB to 0 */
static float band_range(double f0, double f1)
{
	const double bin_hz = 48000.0 / N;
	int k0 = (int)(f0 / bin_hz), k1 = (int)(f1 / bin_hz);
	if (k1 <= k0)
		k1 = k0 + 1;
	if (k1 > N / 2)
		k1 = N / 2;
	float sum = 0;
	for (int k = k0; k < k1; k++)
		sum = sum > pw[k] ? sum : pw[k];
	/* (dB: a full-scale sine is about (N/4)² here) */
	float db = 10 * log10f(sum / ((N / 4.0f) * (N / 4.0f)) + 1e-12f);
	float v = (db + 60) / 60;
	return v < 0 ? 0 : v > 1 ? 1 : v;
}

static void draw_bars(Surface *s, int x, int y, int w, int h)
{
	fill(s->pm, x, y, w, h, (RGB){0, 0, 0});
	int bars = w / 9;
	if (bars > MAX_BARS)
		bars = MAX_BARS;
	if (bars < 4 || h < 16)
		return;
	double f0 = 40.0, ratio = pow(16000.0 / 40.0, 1.0 / bars);
	for (int b = 0; b < bars; b++) {
		double f1 = f0 * ratio;
		float v = band_range(f0, f1);
		f0 = f1;
		level[b] = v > level[b] ? v : level[b] - 0.035f > 0 ? level[b] - 0.035f : 0;
		if (level[b] >= peak[b]) {
			peak[b] = level[b];
			peak_hold[b] = 12;
		} else if (peak_hold[b] > 0)
			peak_hold[b]--;
		else
			peak[b] = peak[b] - 0.02f > 0 ? peak[b] - 0.02f : 0;
	}
	int bw = w / bars, ox = x + (w - bw * bars) / 2, top = y + 4, H = h - 8;
	const RGB green = {0, 200, 0}, yellow = {230, 220, 0}, red = {230, 30, 0};
	for (int b = 0; b < bars; b++) {
		int bx = ox + b * bw + 1, bwid = bw - 2;
		int bh = (int)(level[b] * H);
		int y_red = top + H / 8, y_yel = top + H * 3 / 8;   /* (the top eighth red, the next quarter yellow) */
		int ytop = top + H - bh;
		if (bh > 0) {
			int g0 = ytop > y_yel ? ytop : y_yel;
			fill(s->pm, bx, g0, bwid, top + H - g0, green);
			if (ytop < y_yel) {
				int y0 = ytop > y_red ? ytop : y_red;
				fill(s->pm, bx, y0, bwid, y_yel - y0, yellow);
			}
			if (ytop < y_red)
				fill(s->pm, bx, ytop, bwid, y_red - ytop, red);
		}
		int py = top + H - (int)(peak[b] * H);
		if (peak[b] > 0.01f)
			fill(s->pm, bx, py - 2, bwid, 2, py < y_red ? red : py < y_yel ? yellow : green);
	}
	for (int ly = top + H - 3; ly > top; ly -= 4)   /* (the lights: a dark line between each) */
		fill(s->pm, x, ly, w, 1, (RGB){0, 0, 0});
}

/* ---------- the pictures: half size, doubled for showing ---------- */

static uint32_t hsv(float h, float sat, float v)   /* (h in turns) */
{
	h -= floorf(h);
	float f = h * 6;
	int i = (int)f;
	f -= (float)i;
	float p = v * (1 - sat), q = v * (1 - sat * f), t = v * (1 - sat * (1 - f));
	float r, g, b;
	switch (i % 6) {
	case 0: r = v, g = t, b = p; break;
	case 1: r = q, g = v, b = p; break;
	case 2: r = p, g = v, b = t; break;
	case 3: r = p, g = q, b = v; break;
	case 4: r = t, g = p, b = v; break;
	default: r = v, g = p, b = q;
	}
	return (uint32_t)(r * 255) << 16 | (uint32_t)(g * 255) << 8 | (uint32_t)(b * 255);
}

/* the brighter of each channel (a line over what's there: its colour kept, not washed out to white) */
static void plot(int x, int y, uint32_t c)
{
	if (x < 0 || y < 0 || x >= pw_ || y >= ph_)
		return;
	__m128i p = _mm_cvtsi32_si128((int)pic[y * pw_ + x]);
	pic[y * pw_ + x] = (uint32_t)_mm_cvtsi128_si32(_mm_max_epu8(p, _mm_cvtsi32_si128((int)c)));
}

static void line_(int x0, int y0, int x1, int y1, uint32_t c)
{
	int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
	for (int k = 0; k < 4096; k++) {
		plot(x0, y0, c);
		plot(x0 + 1, y0, c >> 1 & 0x7f7f7f);   /* (a little glow beside it) */
		if (x0 == x1 && y0 == y1)
			break;
		int e2 = 2 * e;
		if (e2 >= dy)
			e += dy, x0 += sx;
		if (e2 <= dx)
			e += dx, y0 += sy;
	}
}

static void fade(uint32_t *p, int n, int by)   /* (each channel down by `by`, sixteen bytes at a time) */
{
	__m128i f = _mm_set1_epi32(by << 16 | by << 8 | by);
	int i = 0;
	for (; i + 4 <= n; i += 4)
		_mm_storeu_si128((__m128i *)(p + i), _mm_subs_epu8(_mm_loadu_si128((const __m128i *)(p + i)), f));
	for (; i < n; i++)
		p[i] = (uint32_t)_mm_cvtsi128_si32(_mm_subs_epu8(_mm_cvtsi32_si128((int)p[i]), f));
}

/* the last frame, turned by `angle`, grown by `zoom` about the middle, and faded by `by` in one pass */
static void warp_fade(float angle, float zoom, int by)
{
	uint32_t *t = prev;
	prev = pic;
	pic = t;
	float cs = cosf(angle) / zoom, sn = sinf(angle) / zoom, cx = pw_ / 2.0f, cy = ph_ / 2.0f;
	int fx = (int)(cs * 65536), fy = (int)(sn * 65536);
	__m128i vfade = _mm_set1_epi32(by << 16 | by << 8 | by);
	for (int y = 0; y < ph_; y++) {
		float yy = y - cy;
		int sx = (int)((cx + (-cx) * cs - yy * sn) * 65536), sy = (int)((cy + (-cx) * sn + yy * cs) * 65536);
		uint32_t *o = pic + (size_t)y * pw_;
		int x = 0;
		for (; x + 4 <= pw_; x += 4) {
			uint32_t a[4], b[4];
			for (int k = 0; k < 4; k++, sx += fx, sy += fy) {
				int ix = sx >> 16, iy = sy >> 16;
				if ((unsigned)ix < (unsigned)(pw_ - 1) && (unsigned)iy < (unsigned)(ph_ - 1)) {
					const uint32_t *q = prev + (size_t)iy * pw_ + ix;
					a[k] = q[0], b[k] = q[pw_ + 1];
				} else
					a[k] = b[k] = 0;
			}
			__m128i va = _mm_loadu_si128((const __m128i *)a), vb = _mm_loadu_si128((const __m128i *)b);
			_mm_storeu_si128((__m128i *)(o + x), _mm_subs_epu8(_mm_avg_epu8(va, vb), vfade));
		}
		for (; x < pw_; x++, sx += fx, sy += fy) {   /* (two neighbours averaged: soft, not grainy) */
			int ix = sx >> 16, iy = sy >> 16;
			if ((unsigned)ix >= (unsigned)(pw_ - 1) || (unsigned)iy >= (unsigned)(ph_ - 1)) {
				o[x] = 0;
				continue;
			}
			const uint32_t *q = prev + (size_t)iy * pw_ + ix;
			__m128i a = _mm_cvtsi32_si128((int)q[0]), b = _mm_cvtsi32_si128((int)q[pw_ + 1]);
			o[x] = (uint32_t)_mm_cvtsi128_si32(_mm_subs_epu8(_mm_avg_epu8(a, b), vfade));
		}
	}
}

static void scope(void)
{
	fade(pic, pw_ * ph_, 26);
	float amp = ph_ * 0.42f;
	uint32_t c = hsv(t_now * 0.05f, 0.7f, 1);
	int lx = 0, ly = ph_ / 2;
	for (int x = 0; x < pw_; x++) {
		int y = ph_ / 2 + (int)(wave[x * N / pw_] * amp);
		if (x)
			line_(lx, ly, x, y, c);
		lx = x, ly = y;
	}
}

static void ring(float r0, float amp, uint32_t c, int folds)   /* (the wave round the middle; folds: mirrored) */
{
	float cx = pw_ / 2.0f, cy = ph_ / 2.0f;
	int lx = 0, ly = 0, steps = 256;
	for (int i = 0; i <= steps; i++) {
		float a = 2 * (float)M_PI * i / steps;
		int si = folds ? (int)(fabsf(sinf(a * folds / 2.0f)) * (N - 1)) : i * (N - 1) / steps;
		float r = r0 + wave[si] * amp;
		int x = (int)(cx + cosf(a + t_now * 0.3f) * r), y = (int)(cy + sinf(a + t_now * 0.3f) * r);
		if (i)
			line_(lx, ly, x, y, c);
		lx = x, ly = y;
	}
}

static void swirl(void)
{
	warp_fade(0.02f + bass_avg * 0.12f, 1.025f + (beat_glow ? 0.03f : 0), 9);
	ring(ph_ * 0.18f + beat_glow * 1.5f, ph_ * 0.25f, hsv(t_now * 0.04f, 0.8f, 1), 0);
}

static void kaleidoscope(void)
{
	warp_fade(-0.01f - energy * 0.05f, 0.975f, 10);   /* (drawn out from the middle, and turning back) */
	uint32_t c = hsv(t_now * 0.07f + 0.5f, 0.9f, 1);
	ring(ph_ * 0.1f + beat_glow * 2.0f, ph_ * 0.3f, c, 6);
	ring(ph_ * 0.3f, ph_ * 0.15f, hsv(t_now * 0.07f, 0.9f, 0.7f), 12);
}

static uint32_t rnd(void)   /* (xorshift: quick, and random enough to flicker) */
{
	static uint32_t x = 2463534242u;
	x ^= x << 13, x ^= x >> 17, x ^= x << 5;
	return x;
}

/* Starburst: sparks thrown out from the middle, each band of the spectrum its own colour (the bass red, round the
   colour wheel to the treble), as many and as fast as it's loud; a beat throws a ring of them. Their trails are
   the last frame, drawn out from the middle and faded. */
#define SPARKS 1500
static struct { float x, y, vx, vy; uint32_t c; int life; } spark[SPARKS];

static void throw_spark(float speed, uint32_t c, int life)
{
	if (nspark == SPARKS)
		return;
	float a = (float)(rnd() & 4095) * (2 * (float)M_PI / 4096);
	spark[nspark].x = pw_ / 2.0f, spark[nspark].y = ph_ / 2.0f;
	spark[nspark].vx = cosf(a) * speed, spark[nspark].vy = sinf(a) * speed;
	spark[nspark].c = c, spark[nspark].life = life;
	nspark++;
}

static void starburst(void)
{
	warp_fade(0.004f, 1.018f, 15);
	float k = ph_ / 150.0f;   /* (the speeds: for this size) */
	enum { BANDS = 24 };
	double f0 = 40.0, ratio = pow(16000.0 / 40.0, 1.0 / BANDS);
	for (int b = 0; b < BANDS; b++) {
		double f1 = f0 * ratio;
		float v = band_range(f0, f1);
		f0 = f1;
		v *= v;
		int n = (int)(v * 3 + (float)(rnd() & 255) / 256);
		uint32_t c = hsv(b / (float)BANDS * 0.8f + t_now * 0.01f, 0.75f, 1);
		for (int i = 0; i < n; i++)
			throw_spark(k * (0.6f + v * 2.5f + (float)(rnd() & 255) / 400), c, 60);
	}
	if (beat)   /* (a ring: all at one speed) */
		for (int i = 0; i < 90; i++)
			throw_spark(k * 3.2f, hsv(t_now * 0.05f, 0.3f, 1), 40);
	for (int i = 0; i < nspark;) {
		spark[i].x += spark[i].vx, spark[i].y += spark[i].vy;
		int x = (int)spark[i].x, y = (int)spark[i].y;
		if (--spark[i].life <= 0 || x < 0 || y < 0 || x >= pw_ || y >= ph_) {
			spark[i] = spark[--nspark];   /* (gone: the last one in its place) */
			continue;
		}
		plot(x, y, spark[i].c);
		plot(x + 1, y, spark[i].c);
		plot(x, y + 1, spark[i].c >> 1 & 0x7f7f7f);
		i++;
	}
}

static unsigned char *tun_a, *tun_d;   /* (each pixel's angle and depth in the tunnel) */

static void tunnel(void)
{
	if (!tun_a) {
		tun_a = malloc((size_t)pw_ * ph_);
		tun_d = malloc((size_t)pw_ * ph_);
		if (!tun_a || !tun_d) {
			free(tun_a), free(tun_d);
			tun_a = tun_d = NULL;
			return;
		}
		for (int y = 0; y < ph_; y++)
			for (int x = 0; x < pw_; x++) {
				float dx = x - pw_ / 2.0f, dy = y - ph_ / 2.0f, r = sqrtf(dx * dx + dy * dy) + 1;
				tun_a[y * pw_ + x] = (unsigned char)(int)(256 * (atan2f(dy, dx) / (2 * (float)M_PI) + 0.5f));
				float depth = 32.0f * ph_ / r;   /* (the middle: as far as it goes, not wrapped round) */
				tun_d[y * pw_ + x] = (unsigned char)(depth > 255 ? 255 : (int)depth);
			}
	}
	int move = (int)(t_now * 60), turn = (int)(t_now * 20 + bass_avg * 40);
	float hue = t_now * 0.03f;
	uint32_t pal[256];
	for (int i = 0; i < 256; i++)
		pal[i] = hsv(hue + i / 512.0f, 0.8f, i / 255.0f);
	/* each pixel's shade, sixteen at a time (SSE2, in 16 bits): the walls' pattern ((angle ^ depth) & 63, four times
	   over), darker far away, a glow on a beat, the far end black; then its colour from the palette */
	unsigned char idx[16];
	const __m128i vturn = _mm_set1_epi8((char)turn), vmove = _mm_set1_epi8((char)move), m63 = _mm_set1_epi8(63),
	              zero = _mm_setzero_si128(), far = _mm_set1_epi8((char)201), all = _mm_set1_epi16(255),
	              glow = _mm_set1_epi16((short)(beat_glow * 4));
	int n = pw_ * ph_, i = 0;
	for (; i + 16 <= n; i += 16) {
		__m128i a = _mm_loadu_si128((const __m128i *)(tun_a + i)), d = _mm_loadu_si128((const __m128i *)(tun_d + i));
		__m128i tex = _mm_and_si128(_mm_xor_si128(_mm_add_epi8(a, vturn), _mm_add_epi8(d, vmove)), m63);
		__m128i dark = _mm_cmpeq_epi8(_mm_max_epu8(d, far), d);   /* (d > 200, unsigned: max(d, 201) is d) */
		__m128i r[2];
		for (int h = 0; h < 2; h++) {
			__m128i t16 = _mm_slli_epi16(h ? _mm_unpackhi_epi8(tex, zero) : _mm_unpacklo_epi8(tex, zero), 2);
			__m128i sh = _mm_sub_epi16(all, h ? _mm_unpackhi_epi8(d, zero) : _mm_unpacklo_epi8(d, zero));
			r[h] = _mm_add_epi16(_mm_srli_epi16(_mm_mullo_epi16(t16, sh), 8), glow);
		}
		__m128i c = _mm_andnot_si128(dark, _mm_packus_epi16(r[0], r[1]));   /* (the far end: black) */
		_mm_storeu_si128((__m128i *)idx, c);
		for (int k = 0; k < 16; k++)
			pic[i + k] = pal[idx[k]];
	}
	for (; i < n; i++) {
		int u = tun_a[i] + turn, v = tun_d[i] + move;
		int tex = ((u ^ v) & 63) * 4;
		int c = tun_d[i] > 200 ? 0 : tex * (255 - tun_d[i]) / 256 + beat_glow * 4;
		pic[i] = pal[c > 255 ? 255 : c];
	}
}

/* the half-size picture, doubled into the full one (SSE2: each pixel twice, each row twice) and put up */
static void show(Surface *s, int x, int y, int w, int h)
{
	for (int yy = 0; yy < h; yy++) {
		uint32_t *o = full + (size_t)yy * w;
		if (yy & 1) {
			memcpy(o, o - w, (size_t)w * 4);
			continue;
		}
		const uint32_t *src = pic + (size_t)(yy / 2 < ph_ ? yy / 2 : ph_ - 1) * pw_;
		int xx = 0, k = 0;
		for (; k + 4 <= pw_ && xx + 8 <= w; k += 4, xx += 8) {
			__m128i v = _mm_loadu_si128((const __m128i *)(src + k));
			_mm_storeu_si128((__m128i *)(o + xx), _mm_unpacklo_epi32(v, v));
			_mm_storeu_si128((__m128i *)(o + xx + 4), _mm_unpackhi_epi32(v, v));
		}
		for (; xx < w; xx++)
			o[xx] = src[xx / 2 < pw_ ? xx / 2 : pw_ - 1];
	}
	Display *d = draw_display();
	XImage *img = XCreateImage(d, DefaultVisual(d, DefaultScreen(d)), (unsigned)DefaultDepth(d, DefaultScreen(d)), ZPixmap,
	                           0, (char *)full, (unsigned)w, (unsigned)h, 32, w * 4);
	if (!img)
		return;
	XPutImage(d, s->pm, plain_gc(), img, 0, 0, x, y, (unsigned)w, (unsigned)h);
	img->data = NULL;   /* (ours) */
	XDestroyImage(img);
}

void viz_draw(Surface *s, int x, int y, int w, int h, const float *samples, int n, int style)
{
	if (!ready)
		init();
	analyse(samples, n);
	if (style <= 0 || style >= VIZ_STYLES || w < 8 || h < 8) {
		draw_bars(s, x, y, w, h);
		return;
	}
	if (w != fw_ || h != fh_) {   /* (a new size: the pictures made again, black) */
		free(pic), free(prev), free(full), free(tun_a), free(tun_d);
		tun_a = tun_d = NULL, nspark = 0;
		pw_ = (w + 1) / 2, ph_ = (h + 1) / 2, fw_ = w, fh_ = h;
		pic = calloc((size_t)pw_ * ph_, 4);
		prev = calloc((size_t)pw_ * ph_, 4);
		full = malloc((size_t)w * h * 4);
		if (!pic || !prev || !full) {
			free(pic), free(prev), free(full);
			pic = prev = full = NULL;
			fw_ = fh_ = 0;
			draw_bars(s, x, y, w, h);
			return;
		}
	}
	switch (style) {
	case 1: scope(); break;
	case 2: swirl(); break;
	case 3: starburst(); break;
	case 4: kaleidoscope(); break;
	default: tunnel(); break;
	}
	show(s, x, y, w, h);
}
