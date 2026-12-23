/* Finding: page after page, each one's words asked of the worker, from the one one's at and round. Accents, capitals and how the lines
 * break make no difference (unless it's asked that they do). */
#include "../../common/i18n.h"
#include "../../common/util.h"
#include "folio.h"

#include <stdlib.h>
#include <wctype.h>

Found *found;
int nfound, found_at = -1, finding;
static uint32_t *want; static int nwant, same, whole_;
static int from_, seen, asked;
static char last_[256];
static int times;                        /* (which search it is: what comes for an earlier one is let go of) */
enum { MOST = 20000 };

static uint32_t code(const char *s, int *n)
{
	const unsigned char *c = (const unsigned char *)s;
	int more = *c >= 0xf0 ? 3 : *c >= 0xe0 ? 2 : *c >= 0xc0 ? 1 : 0;
	uint32_t v = more == 3 ? *c & 7u : more == 2 ? *c & 15u : more ? *c & 31u : *c;
	*n = 1;
	while (more-- && (c[*n] & 0xc0) == 0x80)
		v = v << 6 | (c[(*n)++] & 63);
	return v;
}

static uint32_t plain(uint32_t c)   /* (small, and without its accent) */
{
	static const char low[] = "aaaaaaaceeeeiiiidnooooo*ouuuuypsaaaaaaaceeeeiiiidnooooo/ouuuuypy";   /* (0xc0 on) */
	static const char more[] = "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";   /* (0x100 on) */
	c = (uint32_t)towlower((wint_t)c);
	if (c >= 0xc0 && c < 0x100 && c != 0xd7 && c != 0xf7)
		return (unsigned char)low[c - 0xc0];
	if (c >= 0x100 && c < 0x180)
		return (unsigned char)more[c - 0x100];
	if (c == 0x2018 || c == 0x2019) return '\'';
	if (c == 0x201c || c == 0x201d) return '"';
	if (c == 0x2013 || c == 0x2014 || c == 0x2010 || c == 0x2011) return '-';
	return c;
}

static int blank(uint32_t c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xa0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200a); }
static int inword(uint32_t c) { return c > 127 ? !blank(c) && iswalnum((wint_t)c) : (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

int find_on(int page, const PageText *t, int (**out)[2])
{
	int n = 0;
	(void)page;
	*out = NULL;
	if (!nwant || !t->n)
		return 0;
	uint32_t *c = grown(NULL, (size_t)(t->n * 3 + 1) * sizeof *c);   /* (a letter can be two or three: "fi") */
	int *of = grown(NULL, (size_t)(t->n * 3 + 1) * sizeof *of), m = 0;
	for (int i = 0; i < t->n; i++) {
		int k;
		uint32_t v = code(t->t + t->g[i].from, &k);
		if (blank(v)) {
			if (v == '\n' && m > 1 && c[m - 1] == '-' && inword(c[m - 2])) {   /* (a word broken at a line's end) */
				int j = i + 1;
				uint32_t w = j < t->n ? code(t->t + t->g[j].from, &k) : 0;
				if (inword(w) && towlower((wint_t)w) == (wint_t)w) {
					m--;
					continue;
				}
			}
			if (m && c[m - 1] != ' ')
				c[m] = ' ', of[m++] = i;
			continue;
		}
		if (v == 0xad)
			continue;
		if (v >= 0xfb00 && v <= 0xfb04) {
			static const char *const l[] = {"ff", "fi", "fl", "ffi", "ffl"};
			for (const char *q = l[v - 0xfb00]; *q; q++)
				c[m] = (unsigned char)*q, of[m++] = i;
			continue;
		}
		c[m] = same ? v : plain(v), of[m++] = i;
	}
	for (int i = 0; i + nwant <= m; i++) {
		int k = 0;
		while (k < nwant && c[i + k] == want[k])
			k++;
		if (k < nwant || (whole_ && ((i && inword(c[i - 1]) && inword(c[i])) || (i + k < m && inword(c[i + k]) && inword(c[i + k - 1])))))
			continue;
		if (!(n & 15))
			*out = grown(*out, (size_t)(n + 16) * sizeof **out);
		(*out)[n][0] = of[i], (*out)[n++][1] = of[i + k - 1] + 1;
		i += k - 1;
	}
	free(c), free(of);
	return n;
}

static void let_go(void)
{
	for (int i = 0; i < nfound; i++)
		free(found[i].around);
	free(found);
	found = NULL, nfound = 0, found_at = -1;
}

void find_stop(void)
{
	work_drop(JOB_TEXT, TAG_FIND);
	finding = 0, nwant = 0;
	let_go();
	if (panel)
		ui_damage(panel);
}

static void ask(void)   /* (a few at a time: what's on the screen comes first) */
{
	int n = src->pages();
	while (finding && asked < n && asked - seen < 4) {
		work_ask((Work){.what = JOB_TEXT, .page = (from_ + asked) % n, .rank = 4, .tag = TAG_FIND, .stamp = times});
		asked++;
	}
}

static void came(int page, const PageText *t)
{
	int (*l)[2], n = t ? find_on(page, t, &l) : 0, first = !nfound && n, had = nfound, to = 0;
	for (int i = 0; i < n && nfound < MOST; i++) {
		int a = l[i][0], z = l[i][1], p = a, q = z;
		while (p > 0 && a - p < 18) p--;
		while (p > 0 && p < a && t->t[t->g[p].from] != ' ' && t->t[t->g[p].from] != '\n') p++;
		while (q < t->n && q - z < 60) q++;
		size_t f = (size_t)t->g[p].from, e = q < t->n ? (size_t)t->g[q].from : strlen(t->t), fa = (size_t)t->g[a].from, fz = z < t->n ? (size_t)t->g[z].from : strlen(t->t);
		Found r = {.page = page, .from = a, .to = z, .around = strndup(t->t + f, e - f), .at = (int)(fa - f), .len = (int)(fz - fa)};
		for (char *c = r.around; *c; c++)
			*c = *c == '\n' || *c == '\t' || *c == '\r' ? ' ' : *c;
		if (!(nfound & 63))
			found = grown(found, (size_t)(nfound + 64) * sizeof *found);
		found[nfound++] = r;
	}
	if (n)
		free(l);
	n = nfound - had;
	for (int z = had; to < z;) {   /* (in their place among the pages) */
		int m = (to + z) / 2;
		if (found[m].page < page) to = m + 1;
		else z = m;
	}
	if (n && to < had) {
		Found *k = grown(NULL, (size_t)n * sizeof *k);
		memcpy(k, found + had, (size_t)n * sizeof *k);
		memmove(found + to + n, found + to, (size_t)(had - to) * sizeof *k);
		memcpy(found + to, k, (size_t)n * sizeof *k), free(k);
		if (found_at >= to)
			found_at += n;
	}
	if (first) {
		found_at = 0;
		words_show(found[0].page, found[0].from, found[0].to);
	}
}

void find_worked(Work *w)
{
	int n = src->pages();
	if (!finding || w->stamp != times)   /* (one that an earlier search asked for) */
		return;
	seen++;
	came(w->page, w->text);
	if (seen >= n)
		finding = 0, side_follow();
	else
		ask();
	refresh();
	ui_damage(panel);
	if (nfound || !finding)
		ui_damage(view);
}

void find_start(const char *what, int same_case, int whole, int by)
{
	char key[256];
	setf(key, sizeof key, "%d%d%s", same_case, whole, what);
	if (nwant && !strcmp(key, last_) && (nfound || finding)) {   /* (the same again) */
		find_step(by);
		return;
	}
	find_stop(), times++;
	setf(last_, sizeof last_, "%s", key);
	free(want), want = grown(NULL, (strlen(what) + 1) * sizeof *want), nwant = 0;
	same = same_case, whole_ = whole;
	for (int k; *what; what += k) {
		uint32_t v = code(what, &k);
		if (blank(v)) {
			if (nwant && want[nwant - 1] != ' ')
				want[nwant++] = ' ';
		} else
			want[nwant++] = same ? v : plain(v);
	}
	while (nwant && want[nwant - 1] == ' ')
		nwant--;
	if (!nwant || !src || !src->text)
		return;
	from_ = here, seen = asked = 0, finding = 1, side_shows = SIDE_FOUND;
	if (src->draw) {   /* (a book's are here) */
		int n = src->pages();
		for (int i = 0; i < n; i++) {
			book_words_only = 1;
			PageText *t = src->text((from_ + i) % n);
			book_words_only = 0;
			came((from_ + i) % n, t), pagetext_free(t);
		}
		finding = 0, side_follow();
	} else
		ask();
	refresh(), ui_damage(panel), ui_damage(view);
}

void find_step(int by)
{
	if (!nfound)
		return;
	if (words_chosen() || found_at < 0)
		found_at += by;
	found_at = found_at < 0 ? nfound - 1 : found_at >= nfound ? 0 : found_at;
	words_show(found[found_at].page, found[found_at].from, found[found_at].to);
	side_follow();
}
