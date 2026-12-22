/* The text's colours: the ready-made schemes (Default is the desktop's own colours, so High Contrast stays so), the
 * one made in Color Scheme's dialog, and which colour each style of word is drawn in. */
#define _GNU_SOURCE
#include "notepad.h"
#include "i18n.h"
#include "config.h"

#include <stdio.h>
#include <string.h>

static int current = THEME_DEFAULT, have_custom;
static RGB custom[NTC];

static const char *const ids[NTHEME] = {"default", "dark", "blue", "sepia", "custom"};
static const char *const names[NTHEME] = {N_("Default"), N_("Dark"), N_("Classic Blue"), N_("Sepia"), N_("Custom")};
static const char *const keys[NTC] = {"text", "background", "current_line", "selected_text", "selection", "margin",
                                      "line_numbers", "keywords", "types", "strings", "comments", "preprocessor",
                                      "numbers", "variables", "links", "commented_out"};
static const char *const parts[NTC] = {
    N_("Text"), N_("Background"), N_("Current line"), N_("Selected text"), N_("Selection"), N_("Margin"),
    N_("Line numbers"), N_("Keywords and headings"), N_("Types and settings"), N_("Strings"), N_("Comments"),
    N_("Preprocessor and code"), N_("Numbers"), N_("Variables and addresses"), N_("Links"),
    N_("Lines commented out (INI, Markdown)")};

/* (Default's: the words' colours Geany's and Scintilla's own, in Windows 2000's darker shades) */
static const RGB schemes[THEME_CUSTOM][NTC] = {
    [THEME_DEFAULT] = {[TC_CURLINE] = {255, 251, 224}, [TC_MARGIN] = {236, 236, 236}, [TC_KEYWORD] = {0, 0, 127},
                       [TC_TYPE] = {0, 0, 127}, [TC_STRING] = {127, 0, 0}, [TC_COMMENT] = {0, 127, 0},
                       [TC_PREPROC] = {127, 0, 127}, [TC_NUMBER] = {127, 79, 0}, [TC_VAR] = {0, 112, 112},
                       [TC_LINK] = {0, 0, 192}, [TC_OFF] = {128, 128, 128}},
    [THEME_DARK] = {{212, 212, 212}, {30, 30, 30}, {42, 42, 46}, {255, 255, 255}, {38, 79, 120}, {37, 37, 38},
                    {133, 133, 133}, {86, 156, 214}, {78, 201, 176}, {206, 145, 120}, {106, 153, 85},
                    {197, 134, 192}, {181, 206, 168}, {156, 220, 254}, {92, 166, 255}, {128, 128, 128}},
    [THEME_BLUE] = {{224, 224, 224}, {0, 0, 128}, {0, 0, 160}, {0, 0, 128}, {192, 192, 192}, {0, 0, 104},
                    {144, 144, 208}, {255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {152, 208, 152},
                    {128, 255, 128}, {255, 176, 255}, {255, 255, 144}, {128, 224, 255}, {152, 152, 200}},
    [THEME_SEPIA] = {{70, 58, 40}, {253, 246, 227}, {245, 235, 208}, {255, 255, 255}, {120, 88, 48}, {240, 231, 208},
                     {146, 130, 100}, {32, 84, 144}, {0, 104, 104}, {160, 56, 28}, {92, 112, 40},
                     {140, 56, 120}, {150, 84, 8}, {0, 104, 116}, {24, 84, 184}, {146, 134, 112}},
};

static int is_dark(RGB c) { return c.r * 77 + c.g * 150 + c.b * 29 < 128 * 256; }

const char *theme_name(int theme) { return theme >= 0 && theme < NTHEME ? _(names[theme]) : ""; }
const char *theme_part(int what) { return what >= 0 && what < NTC ? _(parts[what]) : ""; }
int theme_current(void) { return current; }
int theme_has(int theme) { return theme >= 0 && (theme < THEME_CUSTOM || (theme == THEME_CUSTOM && have_custom)); }

void theme_get(int theme, RGB out[NTC])
{
	if (theme == THEME_CUSTOM && have_custom) {
		memcpy(out, custom, sizeof custom);
		return;
	}
	if (theme < 0 || theme >= THEME_CUSTOM)
		theme = THEME_DEFAULT;
	/* (Default on a dark desktop, High Contrast's: the words in Dark's colours, that can be read there) */
	memcpy(out, schemes[theme == THEME_DEFAULT && is_dark(C_WINDOW) ? THEME_DARK : theme], sizeof custom);
	if (theme == THEME_DEFAULT) {
		out[TC_TEXT] = C_TEXT, out[TC_BACK] = C_WINDOW, out[TC_SELTEXT] = C_SELTEXT, out[TC_SELECT] = C_SELECT;
		out[TC_LINENO] = C_GRAYTEXT;
	}
}

void theme_set(int theme)
{
	if (theme_has(theme))
		current = theme;
}

void theme_set_custom(const RGB t[NTC])
{
	memcpy(custom, t, sizeof custom);
	have_custom = 1;
	current = THEME_CUSTOM;
}

int theme_dark(const RGB t[NTC]) { return is_dark(t[TC_BACK]); }

/* a selection's back in a window without the keyboard: the desktop's grey, or between the two colours, where the
   text's own colours can still be read on it */
RGB theme_select_away(const RGB t[NTC])
{
	if (current == THEME_DEFAULT)
		return C_FACE;
	RGB a = t[TC_SELECT], b = t[TC_BACK];
	return (RGB){(unsigned char)((a.r + b.r * 2) / 3), (unsigned char)((a.g + b.g * 2) / 3),
	             (unsigned char)((a.b + b.b * 2) / 3)};
}

/* the line between the numbers' margin and the text */
RGB theme_edge(const RGB t[NTC])
{
	RGB m = t[TC_MARGIN], x = t[TC_TEXT];
	return (RGB){(unsigned char)((m.r * 209 + x.r * 47) >> 8), (unsigned char)((m.g * 209 + x.g * 47) >> 8),
	             (unsigned char)((m.b * 209 + x.b * 47) >> 8)};
}

/* a style of word: its colour in t, bold, italic */
void syn_style(const RGB t[NTC], int style, RGB *c, int *bold, int *italic)
{
	static const struct { unsigned char tc, bold, italic; } st[NSY] = {
	    [SY_TEXT] = {TC_TEXT, 0, 0}, [SY_KEYWORD] = {TC_KEYWORD, 1, 0}, [SY_TYPE] = {TC_TYPE, 0, 0},
	    [SY_STRING] = {TC_STRING, 0, 0}, [SY_COMMENT] = {TC_COMMENT, 0, 1}, [SY_PREPROC] = {TC_PREPROC, 0, 0},
	    [SY_NUMBER] = {TC_NUMBER, 0, 0}, [SY_VAR] = {TC_VAR, 0, 0}, [SY_TARGET] = {TC_TEXT, 1, 0},
	    [SY_HEADING] = {TC_KEYWORD, 1, 0}, [SY_STRONG] = {TC_TEXT, 1, 0}, [SY_EMPH] = {TC_TEXT, 0, 1},
	    [SY_CODE] = {TC_PREPROC, 0, 0}, [SY_LINK] = {TC_LINK, 0, 0}, [SY_URL] = {TC_VAR, 0, 0},
	    [SY_QUOTE] = {TC_COMMENT, 0, 1}, [SY_OFF] = {TC_OFF, 0, 1}};
	if (style < 0 || style >= NSY)
		style = SY_TEXT;
	*c = t[st[style].tc], *bold = st[style].bold, *italic = st[style].italic;
}

/* "#1e1e1e", its # or not; 0: not a colour */
int color_parse(const char *s, RGB *c)
{
	unsigned r, g, b;
	s += *s == '#';
	if (strlen(s) != 6 || strspn(s, "0123456789abcdefABCDEF") != 6 || sscanf(s, "%2x%2x%2x", &r, &g, &b) != 3)
		return 0;
	*c = (RGB){(unsigned char)r, (unsigned char)g, (unsigned char)b};
	return 1;
}

void theme_load(const Config *c)
{
	theme_get(THEME_DEFAULT, custom);   /* (a colour missing from it: Default's) */
	have_custom = 0;
	for (int i = 0; i < NTC; i++)
		have_custom |= color_parse(config_get(c, "colors", keys[i], ""), &custom[i]);
	const char *id = config_get(c, "colors", "scheme", ids[THEME_DEFAULT]);
	current = THEME_DEFAULT;
	for (int i = 0; i < NTHEME; i++)
		if (!strcmp(id, ids[i]))
			theme_set(i);
}

void theme_save(Config *c)
{
	config_set(c, "colors", "scheme", ids[current]);
	for (int i = 0; have_custom && i < NTC; i++) {
		char h[8];
		snprintf(h, sizeof h, "#%02x%02x%02x", custom[i].r, custom[i].g, custom[i].b);
		config_set(c, "colors", keys[i], h);
	}
}
