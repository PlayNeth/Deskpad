/* The emoji there are, their names and the words that find them: see emoji.h, and tools/make-emoji.py for the files */
#define _GNU_SOURCE
#include "emoji.h"
#include "i18n.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *data_file(const char *name)
{
	char path[1100];
	const char *dir = getenv("DESKPAD_EMOJIDIR");
	snprintf(path, sizeof path, "%s/%.40s.txt", dir && *dir ? dir : DESKPAD_DATADIR "/emoji", name);
	return fopen(path, "r");
}

/* as it's looked for: lowercase, and without its accents, "coracao" finding "coração" (the Latin letters', and Russian's ё) */
static void simplify(const char *s, char *out, size_t n)
{
	/* U+00E0 to U+017F, each by its letter; a space: left as it is */
	static const char base[] =
		"aaaaaa ceeeeiiii nooooo ouuuuy yaaaaaaccccccccddddeeeeeeeeeegggggggghh hiiiiiiii"
		"ii  jjkk llllll  llnnnnnn   oooooo  rrrrrrsssssssstttt tuuuuuuuuuuuuwwyyyzzzzzz ";
	size_t o = 0;
	i18n_fold(s, out, n);
	for (const unsigned char *p = (const unsigned char *)out; *p; p++) {
		unsigned c = p[0] >= 0xc3 && p[0] <= 0xc5 && p[1] ? (p[0] & 0x1fu) << 6 | (p[1] & 0x3fu) : 0;
		if (c >= 0xe0 && c - 0xe0 < sizeof base - 1 && base[c - 0xe0] != ' ')
			out[o++] = base[c - 0xe0], p++;
		else if (p[0] == 0xd1 && p[1] == 0x91)
			out[o++] = (char)0xd0, out[o++] = (char)0xb5, p++;
		else
			out[o++] = (char)*p;
	}
	out[o] = 0;
}

static char *to_find(const char *line)
{
	char tmp[2048], out[2048];
	setf(tmp, sizeof tmp, "|%s", line);
	simplify(tmp, out, sizeof out);
	return xstrdup(out);
}

int emoji_load(BFont *f, Emoji **out)
{
	char names[3][32], line[2048], en[2048], own[2048];
	FILE *t = data_file("emoji"), *e = data_file("en"), *l = NULL;
	int n = 0, cap = 0, group = -1;
	Emoji *v = NULL;
	i18n_language_names(names);
	for (int i = 0; i < 2 && !l; i++)
		if (*names[i] && strcmp(names[i], "en"))
			l = data_file(names[i]);
	while (t && e && fgets(line, sizeof line, t)) {
		if (line[0] == '#' && line[1] == ' ') {
			group = atoi(line + 2);
			continue;
		}
		if (!fgets(en, sizeof en, e) || (l && !fgets(own, sizeof own, l)))
			break;
		char *ver = strchr(line, '\t'), *tones = ver ? strchr(ver + 1, '\t') : NULL;
		if (!tones || group < 0 || group >= GROUPS)
			continue;
		*ver = 0;
		tones[1 + strcspn(tones + 1, "\n")] = 0;
		en[strcspn(en, "\n")] = 0;
		own[l ? strcspn(own, "\n") : 0] = 0;
		if (strlen(line) >= sizeof v->text || !font_emoji_one(f, line))
			continue;
		if (n == cap)
			v = grown(v, sizeof *v * (size_t)(cap = cap ? cap * 2 : 1024));
		Emoji *m = &v[n++];
		memset(m, 0, sizeof *m);
		setf(m->text, sizeof m->text, "%s", line);
		for (int i = 0; i < 3 && tones[1 + i] >= '1' && tones[1 + i] <= '9'; i++)
			m->tones[i] = (char)(tones[1 + i] - '0');
		if (m->tones[0]) {   /* (the font may be from before it had them) */
			char toned[EMOJI_MAX];
			emoji_toned(m, 1, toned);
			if (!font_emoji_one(f, toned))
				m->tones[0] = 0;
		}
		m->group = group;
		m->find_en = to_find(en);
		m->find = l ? to_find(own) : m->find_en;
		char *name = xstrdup(l && *own && *own != '|' ? own : en);
		name[strcspn(name, "|")] = 0;
		m->name = name;
	}
	if (t)
		fclose(t);
	if (e)
		fclose(e);
	if (l)
		fclose(l);
	*out = v;
	return n;
}

void emoji_toned(const Emoji *e, int tone, char *out)
{
	int place = 0, o = 0;
	const char *next = e->tones;
	for (const char *p = e->text; *p;) {
		int len = 1;
		while ((p[len] & 0xc0) == 0x80)
			len++;
		place++;
		memcpy(out + o, p, (size_t)len);
		o += len, p += len;
		if (tone && *next == place) {
			o += utf8_put(0x1f3fa + (unsigned)tone, out + o);
			next++;
			if (!strncmp(p, "\xef\xb8\x8f", 3))   /* (U+FE0F, "as a picture": the tone says so too) */
				p += 3, place++;
		}
	}
	out[o] = 0;
}

/* how well a word typed fits: 0 the name itself, 1 the name's start, 2 one of its words, 3 the start of one, 4 of a word in the
   middle of one (in Chinese and Japanese: anywhere); 9 not at all */
static int fit(const char *in, const char *word, size_t len)
{
	int best = 9;
	int anywhere = (unsigned char)word[0] >= 0xe3;
	for (const char *p = in; (p = strstr(p, word)); p++) {
		int is, whole = !p[len] || p[len] == '|';
		if (p[-1] == '|')   /* (there's always one before) */
			is = p == in + 1 ? !whole : whole ? 2 : 3;
		else if (anywhere || p[-1] == ' ' || p[-1] == '-' || p[-1] == '\'')
			is = 4;
		else
			continue;
		best = is < best ? is : best;
	}
	return best;
}

int emoji_search(const Emoji *all, int n, const char *typed, int *out)
{
	char words[256], *word[8];
	int nw = 0, k = 0;
	simplify(typed, words, sizeof words);
	for (char *save, *w = strtok_r(words, " |", &save); w && nw < 8; w = strtok_r(NULL, " |", &save))
		word[nw++] = w;
	if (!nw)
		return 0;
	unsigned char *rank = grown(NULL, (size_t)n);
	for (int i = 0; i < n; i++) {
		int sum = 0;
		for (int w = 0; w < nw && sum < 255; w++) {   /* (every word, in either language) */
			size_t len = strlen(word[w]);
			int a = fit(all[i].find, word[w], len), b = all[i].find_en == all[i].find ? 9 : fit(all[i].find_en, word[w], len);
			b = b < 9 ? b + 1 : 9;   /* (the user's own first) */
			a = b < a ? b : a;
			sum = a == 9 ? 255 : sum + a;
		}
		rank[i] = (unsigned char)sum;
	}
	for (int r = 0; r < 80; r++)   /* (as they are in the table, of those that fit as well) */
		for (int i = 0; i < n; i++)
			if (rank[i] == r)
				out[k++] = i;
	free(rank);
	return k;
}
