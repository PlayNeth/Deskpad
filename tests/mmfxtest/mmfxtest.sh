#!/bin/bash
# Movie Maker's Video FX: the SSE2 code against the plain code and against 3.1.0's first (scalar) version, to the bit.
# Prints nothing when they all agree.
R=${1:-$(dirname "$(dirname "$(dirname "$(readlink -f "$0")")")")}; T=$(mktemp -d); cd $T
CF="-O2 -I$R/common -I$R/apps/moviemaker $(pkg-config --cflags freetype2 harfbuzz fribidi x11 2>/dev/null)"
git -C $R show 0d9ba99:apps/moviemaker/render.c > old_render.c
python3 - <<'P'
s=open('old_render.c').read()
a=s.index('/* ---------- Video FX ---------- */'); b=s.index("/* ---------- an event's look at a moment ---------- */")
open('ref.c','w').write('#include "mm.h"\n#include <math.h>\n#include <stdlib.h>\n#define fx_apply fx_apply_ref\n#define box box_ref\n'+s[a:b])
P
cat > main.c <<'C'
#include "mm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void fx_apply_ref(const Event *e, uint32_t *px, int w, int h, double scale);
void fx_apply_plain(const Event *e, uint32_t *px, int w, int h, double scale);
int fx_any(const Event *e) { return e->fx_bright != 0 || e->fx_contrast != 0 || e->fx_sat != 0 || e->fx_blur > 0 || e->fx_sepia; }
static unsigned long long st = 88172645463325252ull;
static unsigned rnd(void) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return (unsigned)st; }
int main(void)
{
	/* (the division trick, every value it meets) */
	for (unsigned x = 0; x <= 255 * 240; x++)
		if ((x + 1 + (x >> 8)) >> 8 != x / 255) { printf("div255 %u\n", x); return 1; }
	int bad = 0;
	for (int t = 0; t < 400 && bad < 5; t++) {
		int w = 1 + rnd() % 97, h = 1 + rnd() % 83;
		Event e; memset(&e, 0, sizeof e);
		int k = rnd() % 8;
		if (k & 1) e.fx_bright = ((int)(rnd() % 201) - 100) / 100.0;
		if (k & 2) e.fx_contrast = ((int)(rnd() % 201) - 100) / 100.0;
		if (k & 4 || t % 5 == 0) e.fx_sat = ((int)(rnd() % 201) - 100) / 100.0;
		if (t % 3 == 0) e.fx_sepia = 1;
		if (t % 4 == 0) e.fx_blur = rnd() % 21;
		if (t == 7) e.fx_sat = 20.0;   /* (past the fast path's range: sat 5376) */
		if (t == 11) e.fx_blur = 3000; /* (a huge radius: the plain way) */
		double scale = (rnd() % 4 + 1) / 2.0;
		size_t n = (size_t)w * h;
		uint32_t *a = malloc(n * 4), *b = malloc(n * 4), *c = malloc(n * 4);
		for (size_t i = 0; i < n; i++) {   /* (premultiplied: colour at most alpha; many opaque, as video is) */
			uint32_t al = rnd() % 3 ? 255 : rnd() % 256, r = rnd() % (al + 1), g = rnd() % (al + 1), bl = rnd() % (al + 1);
			a[i] = al << 24 | r << 16 | g << 8 | bl;
		}
		memcpy(b, a, n * 4), memcpy(c, a, n * 4);
		fx_apply_ref(&e, a, w, h, scale);
		fx_apply(&e, b, w, h, scale);
		fx_apply_plain(&e, c, w, h, scale);
		if (memcmp(a, b, n * 4)) { printf("sse2 differs: %dx%d test %d\n", w, h, t); bad++; }
		if (memcmp(a, c, n * 4)) { printf("plain differs: %dx%d test %d\n", w, h, t); bad++; }
		free(a), free(b), free(c);
	}
	return bad != 0;
}
C
gcc $CF -c ref.c -o ref.o 2>&1 | grep -v "^$" | head -3
gcc $CF -c $R/apps/moviemaker/fx.c -o fx.o
gcc $CF -DFX_PLAIN -Dfx_apply=fx_apply_plain -c $R/apps/moviemaker/fx.c -o fxp.o
gcc $CF -c main.c -o main.o && gcc main.o ref.o fx.o fxp.o -lm -o t && ./t
rc=$?; rm -rf $T; exit $rc
