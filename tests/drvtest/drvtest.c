/* drvtest FILE.xml: what common/drvopts.c makes of a driver's answer: whole, cut short anywhere, changed at random, huge;
 * and which values it takes. Prints problems only */
#include "drvopts.h"
#include "games.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int bad;
#define CHECK(c) ((c) ? (void)0 : (void)(bad++, printf("drvtest.c:%d: %s\n", __LINE__, #c)))

static void takes(const DrvOptions *o, const char *name, const char *value, int want)
{
	const DrvOption *p = drv_find(o, name);
	if (!p || drv_value_ok(p, value) != want)
		bad++, printf("%s = \"%s\": %s\n", name, value, !p ? "no such option" : want ? "refused" : "taken");
}

static int status(const char *text)
{
	DrvOptions o;
	int s = drv_parse(&o, text);
	if (s != DRV_OK && (o.n || o.opts || o.nsections))
		bad++, printf("options left behind with status %d\n", s);
	drv_free(&o);
	return s;
}

static char *with_head(const char *xml)
{
	char *t = malloc(strlen(xml) + 64);
	sprintf(t, "deskpad-driver: ok radeonsi\n%s", xml);
	return t;
}

static int status_xml(const char *xml)
{
	char *t = with_head(xml);
	int s = status(t);
	free(t);
	return s;
}

static void whole(const char *text)
{
	DrvOptions o;
	CHECK(drv_parse(&o, text) == DRV_OK);
	CHECK(!strcmp(o.driver, "radeonsi"));
	CHECK(o.n == 9 && o.nsections == 3);
	static const char *const order[] = {"mesa_glthread_driver", "force_glsl_version", "force_gl_vendor", "override_vram_size", "some_mask",
	                                    "radeonsi_zerovram", "radeonsi_any_int", "lower_depth_range_rate", "three_ways"};
	for (int i = 0; i < 9 && i < o.n; i++)
		if (strcmp(o.opts[i].name, order[i]))
			bad++, printf("option %d is %s, not %s\n", i, o.opts[i].name, order[i]);
	CHECK(!drv_find(&o, "vblank_mode") && !drv_find(&o, "adaptive_sync") && !drv_find(&o, "radeonsi_halt_shaders") && !drv_find(&o, "LD_PRELOAD"));
	const DrvOption *p = drv_find(&o, "mesa_glthread_driver");
	CHECK(p && !strcmp(p->def, "true"));   /* (the driver's own, after everybody's) */
	p = drv_find(&o, "force_glsl_version");
	CHECK(p && !strcmp(p->text, "A version for shaders without a #version & more, <so>"));
	p = drv_find(&o, "three_ways");
	CHECK(p && p->nchoices == 2 && !strcmp(p->choices[1].value, "1") && !strcmp(p->choices[1].text, "The second"));

	static const struct { const char *name, *value; int ok; } v[] = {
	    {"mesa_glthread_driver", "true", 1}, {"mesa_glthread_driver", "false", 1}, {"mesa_glthread_driver", "1", 0},
	    {"mesa_glthread_driver", "TRUE", 0}, {"mesa_glthread_driver", "", 0}, {"mesa_glthread_driver", "true ", 0},
	    {"force_glsl_version", "130", 1}, {"force_glsl_version", "0", 1}, {"force_glsl_version", "999", 1}, {"force_glsl_version", "1000", 0},
	    {"force_glsl_version", "-1", 0}, {"force_glsl_version", "0x10", 1}, {"force_glsl_version", "09", 0}, {"force_glsl_version", "", 0},
	    {"force_glsl_version", "-", 0}, {"force_glsl_version", "0x", 0}, {"force_glsl_version", "12a", 0}, {"force_glsl_version", "1.5", 0},
	    {"force_glsl_version", "4294967426", 0}, {"force_glsl_version", "18446744073709551746", 0},
	    {"override_vram_size", "-1", 1}, {"override_vram_size", "2147483647", 1}, {"override_vram_size", "2147483648", 0},
	    {"radeonsi_any_int", "-2147483648", 1}, {"radeonsi_any_int", "-2147483649", 0},
	    {"some_mask", "18446744073709551615", 1}, {"some_mask", "18446744073709551616", 0}, {"some_mask", "-1", 0},
	    {"some_mask", "0xffffffffffffffff", 1},
	    {"lower_depth_range_rate", "0.5", 1}, {"lower_depth_range_rate", ".5", 1}, {"lower_depth_range_rate", "1.01", 0},
	    {"lower_depth_range_rate", "0,5", 0}, {"lower_depth_range_rate", ".", 0}, {"lower_depth_range_rate", "nan", 0},
	    {"lower_depth_range_rate", "1", 1}, {"three_ways", "2", 1}, {"three_ways", "3", 0},
	    {"force_gl_vendor", "", 1}, {"force_gl_vendor", "A \"maker\" ção", 1}, {"force_gl_vendor", "a\nb", 0}, {"force_gl_vendor", "a\033b", 0}};
	for (size_t i = 0; i < sizeof v / sizeof *v; i++)
		takes(&o, v[i].name, v[i].value, v[i].ok);
	char longer[1100];
	memset(longer, 'x', sizeof longer);
	longer[1025] = 0;
	takes(&o, "force_gl_vendor", longer, 0);
	longer[1024] = 0;
	takes(&o, "force_gl_vendor", longer, 1);
	drv_free(&o);
}

static void broken(const char *text)
{
	size_t n = strlen(text);
	char *t = malloc(n + 1);
	size_t end = (size_t)(strstr(text, "</driinfo>") - text) + 10;
	for (size_t i = 0; i < end; i++) {   /* (cut short: never part of a list) */
		memcpy(t, text, i);
		t[i] = 0;
		int s = status(t);
		if (s == DRV_OK) {
			bad++, printf("cut at %zu of %zu, it's taken as whole\n", i, n);
			break;
		}
	}
	srand(7);
	for (int k = 0; k < 20000; k++) {   /* (anything may come of these, but nothing bad) */
		memcpy(t, text, n + 1);
		for (int c = rand() % 6; c >= 0; c--)
			t[rand() % n] = (char)(rand() % 3 ? "<>\"'&;/ =:0"[rand() % 11] : 1 + rand() % 255);
		status(t);
	}
	free(t);
	CHECK(status("") == DRV_NO_ANSWER);
	CHECK(status("ERROR: ld.so: something\nmore") == DRV_NO_ANSWER);
	CHECK(status("noise\ndeskpad-driver: no-egl \n") == DRV_NO_EGL);
	CHECK(status("deskpad-driver: no-display \n") == DRV_NO_DISPLAY);
	CHECK(status("deskpad-driver: ") == DRV_BAD && status("deskpad-driver: ok") == DRV_BAD && status("deskpad-driver: ok x\n") == DRV_BAD);
	DrvOptions o;
	CHECK(drv_parse(&o, "deskpad-driver: not-mesa NVIDIA\n") == DRV_NOT_MESA && !strcmp(o.driver, "NVIDIA"));
	drv_free(&o);
	CHECK(status_xml("<driinfo></driinfo>") == DRV_BAD);   /* (it has none) */
	/* (a DTD past the beginning; entities that would grow, before it: never read) */
	CHECK(status_xml("<driinfo><!DOCTYPE a [<!ENTITY b \"c\">]><section><option name=\"a\" type=\"bool\" default=\"true\"/></section></driinfo>") == DRV_BAD);
	char *g = with_head("<!DOCTYPE driinfo [<!ENTITY a \"xxxxxxxxxx\"><!ENTITY b \"&a;&a;&a;\">]><driinfo><section><option name=\"o\" "
	                    "type=\"string\" default=\"&b;\"/></section></driinfo>");
	CHECK(drv_parse(&o, g) == DRV_OK && o.n == 1 && !strcmp(o.opts[0].def, "&b;") && !strcmp(o.opts[0].text, "o"));
	drv_free(&o);
	free(g);
}

static void huge(void)
{
	size_t cap = 6u << 20;
	char *x = malloc(cap);
	for (int most = 0; most < 2; most++) {   /* (more options than are kept, just short of the most that's read; then more than that) */
		size_t n = (size_t)sprintf(x, "deskpad-driver: ok many\n<driinfo>");
		for (int i = 0; n < (most ? cap - 1000 : DRV_ANSWER - 1000); i++)
			n += (size_t)sprintf(x + n, "<section><description lang=\"en\" text=\"S%d\"/><option name=\"o%d\" type=\"enum\" default=\"1\"><description "
			                     "lang=\"en\" text=\"d\"><enum value=\"%d\" text=\"t\"/></description></option></section>", i, i, i);
		strcpy(x + n, "</driinfo>");
		DrvOptions o;
		int s = drv_parse(&o, x);
		CHECK(most ? s == DRV_BAD && !o.n : s == DRV_OK && o.n == 1000 && o.nsections == DRV_SECTIONS);
		drv_free(&o);
	}
	memset(x, 'a', cap - 1);   /* (one tag that never ends) */
	x[cap - 1] = 0;
	memcpy(x, "deskpad-driver: ok a\n<driinfo a=\"", 33);
	CHECK(status(x) == DRV_BAD);
	free(x);
}

/* what games.conf gets, and gives back */
static void kept(void)
{
	Games g;
	games_load(&g);
	CHECK(!g.global.ndrv && !g.n);
	games_set_driver_option(&g.global, "mesa_glthread_driver", "false");
	games_set_driver_option(&g.global, "gone", "1");
	Game *x = games_add(&g, "A game", "a.exe", "");   /* (a copy of the global ones, its own from there on) */
	games_set_driver_option(&x->s, "mesa_glthread_driver", "true");
	games_set_driver_option(&x->s, "force_gl_vendor", " C:\\new \"x\" ");
	games_set_driver_option(&x->s, "gone", NULL);
	games_set_driver_option(&x->s, "never_there", NULL);
	games_add(&g, "Another", "b.exe", "");
	games_remove(&g, 1);
	CHECK(games_save(&g) == 0);
	games_free(&g);
	games_load(&g);
	const char *v;
	CHECK(g.global.ndrv == 2 && (v = games_driver_option(&g.global, "mesa_glthread_driver")) && !strcmp(v, "false"));
	CHECK(g.n == 1 && g.games[0].s.ndrv == 2 && !games_driver_option(&g.games[0].s, "gone"));
	CHECK(g.n == 1 && (v = games_driver_option(&g.games[0].s, "force_gl_vendor")) && !strcmp(v, " C:\\new \"x\" "));
	CHECK(g.n == 1 && (v = games_driver_option(&g.games[0].s, "mesa_glthread_driver")) && !strcmp(v, "true"));
	if (g.n == 1)
		games_clear_driver_options(&g.games[0].s);
	CHECK(games_save(&g) == 0);
	games_free(&g);
	games_load(&g);
	CHECK(g.n == 1 && !g.games[0].s.ndrv && g.global.ndrv == 2);
	games_free(&g);
}

int main(int argc, char **argv)
{
	static char xml[65536];
	FILE *f = fopen(argv[1], "r");
	if (!f || !fread(xml, 1, sizeof xml - 1, f))
		return 2;
	fclose(f);
	char *text = with_head(xml);
	whole(text);
	broken(text);
	free(text);
	huge();
	kept();
	return bad != 0;
}
