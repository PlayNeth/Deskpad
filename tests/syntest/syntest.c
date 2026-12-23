/* Notepad's INI and Markdown colouring: lines as they're expected coloured, then random ones (order, bounds). */
#include "notepad.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
const char *i18n(const char *s) { return s; }
static int bad;
static const char L[] = "tKYsCpnvTHSEcluQ-";
static void one(int lang, int *st, const char *s, const char *want)
{
	SynRun r[128]; int nr, n = (int)strlen(s); char got[600];
	*st = syn_line(lang, s, n, *st, r, 128, &nr);
	for (int k = 0; k < nr; k++)
		for (int i = r[k].at; i < (k + 1 < nr ? r[k + 1].at : n); i++) got[i] = L[r[k].style];
	got[n] = 0;
	if (strcmp(got, want)) { bad++; printf("%s\n%s got\n%s want\n", s, got, want); }
}
int main(void)
{
	int s = 0;
#define I(a, b) one(LANG_INI, &s, a, b)
	I("; off=1", "-------"); I("  # x", "-----"); I("[desk top] ; c", "HHHHHHHHHHt---"); I("a=1", "Ytn"); I("a = yes", "YYttnnn");
	I("p=C:\\x\\", "Ytttttt"); if (s) bad++, puts("C:\\ goes on"); I("n=\"a;b\" ; c", "Ytssssst---"); I("u=http://x/#a", "Ytttttttttttt");
	I("c=#ff8000", "Ytnnnnnnn"); I("N[pt_BR]=Don't", "YvvvvvvvtttttT" + 0 ? "Yvvvvvvvtttttt" : ""); I("x=$HOME/a", "Ytvvvvvtt"); I("x=%(a)s-", "Ytvvvvvt");
	I("e=a \\", "Ytttt"); if (s != 1) bad++, puts("no continuation"); I("# c", "---"); I(" b=2", "tttt"); if (s) bad++, puts("still on"); I("l=a;b;c;", "Yttttttt"); I("k: v", "Yttt"); I("listen 80", "ttttttttt"); I("", "");
	I("x=0xFF", "Ytnnnn"); I("x=-5", "Ytnn"); I("x=-", "Ytt"); I("x= ; c", "Ytt---");
	s = 0;
#define M(a, b) one(LANG_MARKDOWN, &s, a, b)
	M("# T", "HHH"); M("a **b** *c*", "ttSSSSStEEE"); M("***x***", "SSSSSSS"); M("*a **b** c*", "EEEEEEEEEEE"); M("~~x~~ ~y", "-----ttt");
	M("- [x] d", "ntKKKtt"); M("![a](b) z", "llllcccc" + 0 ? "lllluuutt" : ""); M("|a|`|`|", "ntncccn"); M("<br>a", "ppppt"); M("a<b", "ttt");
	M("see https://x.y/z.", "ttttuuuuuuuuuuuuut"); M("```c", "cccc"); M("```x", "cccc"); M("# no", "cccc"); M("~~~", "ccc"); M("````", "cccc"); if (s) bad++, puts("fence open");
	M("```a```", "ccccccc"); if (s) bad++, puts("inline fence"); M("a <!-- b", "tt------"); M("c", "-"); M("--> d", "---tt"); M("snake_case_x", "tttttttttttt"); M("[a]: http://b", "lllttuuuuuuuu" + 0 ? "llltuuuuuuuuu" : ""); M("===", "HHH"); M("2 * 3 * 4", "ttttttttt"); M("> q **b**", "QQQQSSSSS"); M("1. a", "nntt");
	srand(1);
	static const char al[] = "[]()=;#\"'\\ $%{}`~*_-<>!|:ahtp/.x0\t1";
	for (int t = 0; t < 2000000; t++) {
		int n = rand() % 40, st = rand() % 3 ? 0 : rand() % 64, nr, lang = rand() % 2 ? LANG_INI : LANG_MARKDOWN;
		char *b = malloc((size_t)n + 1); SynRun r[6];
		for (int i = 0; i < n; i++) b[i] = al[rand() % (sizeof al - 1)];
		int max = rand() % 6 + 1; char *e = malloc((size_t)(n ? n : 1)); memcpy(e, b, (size_t)n);
		syn_line(lang, e, n, st, r, max, &nr);
		if (nr < 1 || nr > max || r[0].at != 0) { bad++; puts("runs"); break; }
		for (int k = 0; k < nr; k++) if (r[k].at > n || (k && r[k].at <= r[k - 1].at) || r[k].style >= NSY) { bad++; printf("order lang %d '%.*s'\n", lang, n, b); t = 1 << 30; break; }
		free(b), free(e);
	}
	return bad != 0;
}
