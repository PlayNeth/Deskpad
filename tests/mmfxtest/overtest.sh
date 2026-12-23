#!/bin/bash
# Movie Maker's laying of pictures (render.c over, fill_rect): the SSE2 code and the plain code against the first
# (scalar) version, to the bit. Prints nothing when they agree.
R=${1:-$(dirname "$(dirname "$(dirname "$(readlink -f "$0")")")")}; T=$(mktemp -d); cd $T
git -C $R show 6ccece8:apps/moviemaker/render.c > old.c
cp $R/apps/moviemaker/render.c new.c
python3 - <<'P'
def sect(f):
    s=open(f).read()
    a=s.index('/* ---------- laying one picture on another ---------- */'); b=s.index("/* ---------- an event's look at a moment ---------- */")
    return s[a:b]
hdr='#include <stdint.h>\n#include <stddef.h>\n'
open('ref.c','w').write(hdr+'#define over over_ref\n#define fill_rect fill_ref\n'+sect('old.c').replace('static void over','void over').replace('static void fill_rect','void fill_rect'))
newh=hdr+'#if defined(__SSE2__) && !defined(FX_PLAIN)\n#include <emmintrin.h>\n#define OVER_SSE2 1\n#endif\n'
open('nw.c','w').write(newh+sect('new.c').replace('static void over','void over').replace('static void fill_rect','void fill_rect'))
P
cat > main.c <<'C'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { int x0, y0, x1, y1; int iris; double cx, cy; } Clip;
#define DECL(n) void over##n(uint32_t *, int, int, const uint32_t *, int, int, int, int, int, const Clip *); \
	void fill##n(uint32_t *, int, int, uint32_t, int, const Clip *);
DECL(_ref) DECL(_sse) DECL(_plain)
static unsigned long long st = 0x9e3779b97f4a7c15ull;
static unsigned rnd(void) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return (unsigned)st; }
int main(void)
{
	for (unsigned x = 0; x < 65535; x++)
		if (((x + 1 + (x >> 8)) >> 8 & 0xffff) != x / 255) { printf("div255 %u\n", x); return 1; }
	int bad = 0;
	for (int t = 0; t < 3000 && bad < 5; t++) {
		int dw = 1 + rnd() % 61, dh = 1 + rnd() % 23, sw = 1 + rnd() % 70, sh = 1 + rnd() % 30;
		int ox = (int)(rnd() % 40) - 15, oy = (int)(rnd() % 20) - 5;
		int a = t % 7 == 0 ? 256 : (int)(rnd() % 258) - 1;
		Clip c = {(int)(rnd() % 10) - 3, (int)(rnd() % 5) - 2, dw - (int)(rnd() % 10), dh - (int)(rnd() % 5), 0, 0, 0};
		if (t % 5 == 0) c.iris = (int)(rnd() % 900), c.cx = rnd() % 60, c.cy = rnd() % 20;
		uint32_t *src = malloc((size_t)sw * sh * 4), *d[3];
		for (int i = 0; i < sw * sh; i++) {
			uint32_t al = rnd() % 4 == 0 ? 255 : rnd() % 4 == 0 ? 0 : rnd() % 256;
			src[i] = al << 24 | rnd() % (al + 1) << 16 | rnd() % (al + 1) << 8 | rnd() % (al + 1);
		}
		uint32_t col = rnd();
		for (int k = 0; k < 3; k++) d[k] = malloc((size_t)dw * dh * 4);
		for (int i = 0; i < dw * dh; i++) d[0][i] = d[1][i] = d[2][i] = (t & 1 ? 0xff000000u : rnd() & 0xff000000u) | (rnd() & 0xffffff);
		if (t & 2) {
			fill_ref(d[0], dw, dh, col, a, &c); fill_sse(d[1], dw, dh, col, a, &c); fill_plain(d[2], dw, dh, col, a, &c);
		} else {
			over_ref(d[0], dw, dh, src, sw, sh, ox, oy, a, &c); over_sse(d[1], dw, dh, src, sw, sh, ox, oy, a, &c);
			over_plain(d[2], dw, dh, src, sw, sh, ox, oy, a, &c);
		}
		if (memcmp(d[0], d[1], (size_t)dw * dh * 4)) { printf("sse2 differs: test %d (%s, a %d)\n", t, t & 2 ? "fill" : "over", a); bad++; }
		if (memcmp(d[0], d[2], (size_t)dw * dh * 4)) { printf("plain differs: test %d\n", t); bad++; }
		for (int k = 0; k < 3; k++) free(d[k]);
		free(src);
	}
	return bad != 0;
}
C
gcc -O2 -c ref.c -o ref.o && gcc -O2 -Dover=over_sse -Dfill_rect=fill_sse -c nw.c -o sse.o && gcc -O2 -DFX_PLAIN -Dover=over_plain -Dfill_rect=fill_plain -c nw.c -o plain.o && gcc -O2 main.c ref.o sse.o plain.o -o t && ./t
rc=$?; rm -rf $T; exit $rc
