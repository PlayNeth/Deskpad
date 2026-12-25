/* slides FOLDER: the slide show's list and order (common/slides.c), against what they should be. Prints problems only */
#include "slides.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SAY(...) (printf(__VA_ARGS__), bad = 1)

/* wallpaper_set and slides_put (Explorer's, Paint's): what deskpad.conf and the list say after */
static int from_elsewhere(const char *dir)
{
	int bad = 0;
	char conf[1024], list[1024], p[5][1024], *some[5];
	config_path(conf, sizeof conf, "deskpad.conf");
	config_path(list, sizeof list, "slideshow.list");
	unlink(list);
	for (int i = 0; i < 5; i++)
		snprintf(some[i] = p[i], sizeof p[i], "%s/put %d.png", dir, i);
	static const struct { const char *was, *asked, *is; } fits[] = {{NULL, NULL, "(none)"}, {"center", NULL, "center"}, {"tile", NULL, "fill"},
	                                                                {"stretch", "tile", "tile"}, {"tile", "center", "center"}};
	for (int i = 0; i < 5; i++) {
		Config *c = config_load("/dev/null");
		if (fits[i].was)
			config_set(c, "desktop", "fit", fits[i].was);
		config_set(c, "taskbar", "clock", "true");
		config_set_bool(c, "slideshow", "on", 1);
		if (config_save(c, conf) || wallpaper_set(p[i], fits[i].asked))
			SAY("wallpaper_set: couldn't be kept\n");
		config_free(c);
		c = config_load(conf);
		if (strcmp(config_get(c, "desktop", "wallpaper", ""), p[i]) || strcmp(config_get(c, "desktop", "fit", "(none)"), fits[i].is) ||
		    config_bool(c, "slideshow", "on", 1) || !config_bool(c, "taskbar", "clock", 0))
			SAY("wallpaper_set %d: laid out as %s\n", i, config_get(c, "desktop", "fit", "(none)"));
		config_free(c);
	}
	if (wallpaper_set("/two\nlines.png", NULL) != -1 || wallpaper_set("relative.png", NULL) != -1)
		SAY("wallpaper_set: a path that can't be kept was taken\n");
	for (int step = 0; step < 4; step++) {   /* (one: not on yet; the same: nor then; two more: on; one that can't be kept) */
		static char odd[] = "/two\nlines.png";
		char *one[] = {odd};
		int on = -1;
		if (slides_put(step == 3 ? one : some + (step == 2), step == 2 ? 2 : 1, &on) != (step == 3 ? -1 : 0) || on != (step > 1))
			SAY("slides_put %d: not as it should have gone\n", step);
		Config *c = config_load(conf);
		Slides s;
		slides_load(&s, c);
		if (s.on != (step > 1) || s.n != (step > 1 ? 3 : 1) || slides_shown(&s) != s.n)
			SAY("slides_put %d: %d listed, %d shown, on %d\n", step, s.n, slides_shown(&s), s.on);
		slides_free(&s), config_free(c);
	}
	return bad;
}

int main(int argc, char **argv)
{
	int bad = 0;
	char dir[512], p[1024];
	snprintf(dir, sizeof dir, "%s", argc > 1 ? argv[1] : ".");
	Slides s = {.every = 60}, t;
	for (int i = 0; i < 40; i++) {   /* (every fifth isn't in it, every seventh isn't there) */
		snprintf(p, sizeof p, "%s/%s %02d#|.png", dir, i % 3 ? "a" : "é", i);
		if (i % 7)
			fclose(fopen(p, "w"));
		if (slides_add(&s, p, i % 5 != 0) != i || slides_add(&s, p, 1) != i)
			SAY("%s isn't where it was added\n", p);
	}
	if (slides_add(&s, "relative.png", 1) != -1 || slides_add(&s, "/two\nlines.png", 1) != -1)
		SAY("a path that can't be kept was taken\n");
	if (slides_save_list(&s))
		SAY("the list couldn't be saved\n");
	Config *c = config_load("/dev/null");
	s.on = 1, s.shuffle = 1, s.every = 5;
	slides_set(&s, c);
	slides_load(&t, c);
	if (!t.on || !t.shuffle || t.every != SLIDES_LEAST || !t.listed || t.n != s.n || slides_shown(&t) != 32)
		SAY("read back otherwise: on %d, shuffled %d, every %d, %d of %d\n", t.on, t.shuffle, t.every, slides_shown(&t), t.n);
	for (int i = 0; i < t.n && i < s.n; i++)
		if (strcmp(t.path[i], s.path[i]) || t.in[i] != s.in[i])
			SAY("%s read back as %s\n", s.path[i], t.path[i]);
	int there = 0;
	for (int i = 0; i < 40; i++)
		there += i % 7 && i % 5;
	for (int shuffle = 0; shuffle < 2; shuffle++)
		for (unsigned first = 0; first < 200; first++) {
			unsigned seed = first * 7919;
			t.shuffle = shuffle;
			char now[1024] = "";
			for (int round = 0; round < 3; round++) {   /* (each once, and none twice running) */
				int seen[40] = {0}, was = -1, turned = 0;
				for (int k = 0; k < there; k++) {
					const char *n = slides_next(&t, now, &seed);
					int i = 0;
					while (n && i < 40 && strcmp(t.path[i], n))
						i++;
					if (!n || i == 40 || !strcmp(n, now) || i % 5 == 0 || i % 7 == 0) {
						SAY("seed %u, %s: after \"%s\" came %s\n", first, shuffle ? "shuffled" : "in order", now, n ? n : "nothing");
						return 1;
					}
					turned += i < was;
					if (seen[i]++)
						SAY("seed %u: %s twice in a round\n", first, n);
					was = i;
					snprintf(now, sizeof now, "%s", n);
				}
				if (!shuffle && turned)
					SAY("not in order\n");
				if (shuffle && !turned)
					SAY("seed %u: shuffled, and in order\n", first);
			}
			if (!shuffle && first)
				break;
		}
	unsigned seed = 3;
	while (t.n > 1)
		slides_remove(&t, t.n - 2);   /* (one left, that is there) */
	snprintf(p, sizeof p, "%s", t.path[0]);
	if (slides_next(&t, p, &seed))
		SAY("one picture, and another came after it\n");
	if (!slides_next(&t, "", &seed))
		SAY("one picture, and it didn't come\n");
	slides_free(&s), slides_free(&t), config_free(c);
	return bad | from_elsewhere(dir);
}
