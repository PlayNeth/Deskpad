/* table [WORDS...]: the emoji's table as the program reads it (its language, LANG's): every one, in every skin tone, whole and
 * short enough; and what each of WORDS finds first. Needs a color emoji font (3: there is none). */
#include "emoji.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	i18n_init();
	if (ui_init())
		return 2;
	BFont *f = font_open(ui_display(), "sans:pixelsize=24");
	Emoji *all;
	if (!font_emoji_one(f, "\xf0\x9f\x98\x80"))
		return 3;
	int n = emoji_load(f, &all), bad = 0;
	if (n < 1000)
		printf("only %d emoji\n", n);
	for (int i = 0; i < n; i++) {
		if (!*all[i].name || i && all[i].group < all[i - 1].group)
			printf("%s: no name, or out of its group\n", all[i].text);
		for (int t = 0; t <= (all[i].tones[0] ? TONES : 0); t++) {
			char s[EMOJI_MAX * 2];
			memset(s, 1, sizeof s);
			emoji_toned(&all[i], t, s);
			if (strlen(s) >= EMOJI_MAX)
				printf("%s: %zu bytes in tone %d\n", all[i].text, strlen(s), t);
			bad += !font_emoji_one(f, s);
			if (!font_emoji_one(f, s) && bad < 10)
				printf("%s (%s), tone %d: not one picture\n", s, all[i].name, t);
		}
	}
	if (bad)
		printf("%d that aren't one picture\n", bad);
	int *found = grown(NULL, sizeof *found * (size_t)n);
	for (int i = 1; i < argc; i++) {
		int k = emoji_search(all, n, argv[i], found);
		fprintf(stderr, "%s=%s\n", argv[i], k ? all[found[0]].text : "");
	}
	return 0;
}
