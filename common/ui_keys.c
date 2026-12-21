/* The toolkit's access keys: the letters underlined in buttons, check boxes, tabs, labels, menu bars and menus, Alt
 * with the letter doing what a click would. As KDE's accelerator manager does, they're worked out for each window
 * from the words as they are (no & in the strings: every language has them as it's translated), and kept while the
 * window's open. Windows 2000 hid the lines until Alt was used (Display Properties > Effects): so do these. */
#include "ui_internal.h"
#include "config.h"
#include "i18n.h"

#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <stdint.h>
#include <string.h>

int ui_keys_hide = 1;   /* (Effects' "Hide keyboard navigation indicators until I use the Alt key") */
int ui_keys_alt;        /* (Alt held, as of the last key) */
int ui_keys_by_key;     /* (a key being handled: a menu it opens shows its letters, its first item lit) */

void ui_keys_init(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	ui_keys_hide = config_bool(c, "effects", "hide_keyboard_cues", 1);
	config_free(c);
}

/* the lines gone from a window (Alt let go, or the window left with it held) */
void ui_keys_unshow(UiWindow *uw)
{
	if (!uw->cues)
		return;
	uw->cues = 0;
	if (ui_keys_hide)
		ui_refresh(uw);
}

/* a window given the keyboard: whether Alt's down now, its press (or its release) having gone to another */
void ui_keys_focused(UiWindow *uw)
{
	XkbStateRec st;
	if (XkbGetState(ui_dpy, XkbUseCoreKbd, &st) != Success)
		return;
	ui_keys_alt = !!(st.mods & Mod1Mask);
	if (!ui_keys_alt)
		ui_keys_unshow(uw);
	else if (!uw->cues) {
		uw->cues = 1;
		if (ui_keys_hide)
			ui_refresh(uw);
	}
}

/* whether Alt's held, from each key's event; let go, the lines go too, from every window (one opened by Alt and a
   letter may not have the keyboard yet). A menu keeps its own: its letters are typed without Alt */
void ui_keys_alt_event(XKeyEvent *e)
{
	KeySym sym = XLookupKeysym(e, 0);
	int alt = sym == XK_Alt_L || sym == XK_Alt_R || sym == XK_Meta_L || sym == XK_Meta_R;
	if (e->type == KeyPress)
		ui_keys_alt = alt || (e->state & Mod1Mask);
	else if (alt) {
		ui_keys_alt = 0;
		for (UiWindow *uw = ui_windows; uw; uw = uw->next)
			ui_keys_unshow(uw);
	}
}

int ui_keys_shown(const UiWindow *uw)
{
	return !ui_keys_hide || (uw && uw->cues);
}

static unsigned decode(const char *s, int len, int *i)
{
	const unsigned char *u = (const unsigned char *)s;
	unsigned c = u[*i];
	int n = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
	if (n > 1)
		c &= 0xffu >> (n + 1);
	for (int k = 1; k < n; k++) {
		if (*i + k >= len || (u[*i + k] & 0xc0) != 0x80) {
			n = k;
			break;
		}
		c = c << 6 | (u[*i + k] & 0x3f);
	}
	*i += n;
	return c;
}

/* the scripts whose letters a keyboard types one key each (Chinese and Japanese characters it doesn't: none for
   them, as there's no room for Windows' "(&F)" after them without changing the layout) */
enum { SC_NONE, SC_LATIN, SC_CYRILLIC, SC_GREEK, SC_ARABIC, SC_HEBREW };

static int script_of(unsigned c)
{
	if (((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || (c >= 0xc0 && c <= 0x24f && c != 0xd7 && c != 0xf7))
		return SC_LATIN;
	if (c >= 0x400 && c <= 0x45f)
		return SC_CYRILLIC;
	if (c >= 0x391 && c <= 0x3c9 && c != 0x3a2)
		return SC_GREEK;
	if ((c >= 0x621 && c <= 0x64a && c != 0x640) || (c >= 0x671 && c <= 0x6d3))
		return SC_ARABIC;
	if (c >= 0x5d0 && c <= 0x5ea)
		return SC_HEBREW;
	return SC_NONE;
}

/* (one that's a key of its own: Latin's without accents, which every Latin keyboard has) */
static int usable(unsigned c, int script)
{
	if (c >= '0' && c <= '9')
		return 1;
	if (script == SC_LATIN)
		return (c | 0x20) >= 'a' && (c | 0x20) <= 'z';
	return script != SC_NONE && script_of(c) == script;
}

static unsigned lower(unsigned c)
{
	if (c >= 'A' && c <= 'Z')
		return c + 0x20;
	if (c >= 0x410 && c <= 0x42f)
		return c + 0x20;
	if (c >= 0x400 && c <= 0x40f)
		return c + 0x50;
	if (c >= 0x391 && c <= 0x3a9)
		return c + 0x20;
	return c;
}

/* the text's script: its first letter's that has one a keyboard types (a Chinese label's Latin "Wi-Fi" has keys) */
static int text_script(const char *t, int len)
{
	for (int i = 0; i < len;) {
		int s = script_of(decode(t, len, &i));
		if (s)
			return s;
	}
	return SC_NONE;
}

static int word_char(unsigned c)
{
	return script_of(c) || (c >= '0' && c <= '9') || c > 0x2e7f;   /* (and a CJK character: part of a word) */
}

typedef struct {
	Widget *wd;
	int item;
	const char *t;
	int len, prio;
	unsigned was;   /* (the letter it had last: 0 none) */
	int at;         /* (the result: byte + 1) */
} Cand;

#define MAX_CAND 256
#define MAX_TAKEN 128

static int taken_has(const unsigned *taken, int nt, unsigned c)
{
	for (int i = 0; i < nt; i++)
		if (taken[i] == c)
			return 1;
	return 0;
}

/* a letter for each, unique: the one it had before when that's free, else the label's first letter, else a later
   word's first, else any. Each step for all of them before the next, so a later one's first letter isn't taken by an
   earlier one's third choice. Up to step `last` (3: any letter). */
static void assign(Cand *c, int n, unsigned *taken, int *nt, int sticky, int last)
{
	for (int phase = sticky ? 0 : 1; phase <= last; phase++)
		for (int k = 0; k < n; k++) {
			Cand *d = &c[k];
			if (d->at || (phase == 0 && !d->was))
				continue;
			int script = text_script(d->t, d->len), first = 1;
			unsigned prev = ' ';
			for (int i = 0; i < d->len;) {
				int at = i;
				unsigned cp = decode(d->t, d->len, &i), lc = lower(cp);
				int word_start = !word_char(prev) && word_char(cp);
				prev = cp;
				if (!usable(cp, script)) {
					first = first && !word_char(cp);
					continue;
				}
				int want = phase == 0 ? lc == d->was : phase == 1 ? first : phase == 2 ? word_start : 1;
				first = 0;
				if (want && !taken_has(taken, *nt, lc) && *nt < MAX_TAKEN) {
					taken[(*nt)++] = lc;
					d->at = at + 1;
					break;
				}
				if (phase == 1)
					break;   /* (only the first) */
			}
		}
}

static int is_input(const Widget *o)
{
	if (!ui_focusable(o))
		return 0;
	return o->type == UI_EDIT || o->type == UI_COMBO || o->type == UI_LIST || o->type == UI_TRACKBAR ||
	       (o->type == UI_CUSTOM && o->on_text);
}

/* the smallest group box round a widget's middle (NULL: none): a label names no control in another box */
static Widget *group_of(UiWindow *uw, const Widget *wd)
{
	int cx = wd->x + wd->w / 2, cy = wd->y + wd->h / 2;
	Widget *best = NULL;
	for (Widget *g = uw->first; g; g = g->next)
		if (g->type == UI_GROUP && ui_visible(g) && cx >= g->x && cy >= g->y && cx < g->x + g->w && cy < g->y + g->h &&
		    (!best || g->w * g->h < best->w * best->h))
			best = g;
	return best;
}

/* the control a label names, as Windows' static text does for the control after it: the next in the window's order
   when it's beside the label or under it, else the nearest one that is. NULL for a label that names none (a
   paragraph, a note, a value shown). */
static Widget *label_control(UiWindow *uw, Widget *lab)
{
	if (!*lab->text || strchr(lab->text, '\n') || lab->disabled || !ui_visible(lab))
		return NULL;
	int tw = font_width(lab->value ? ui_bold : ui_plain, lab->text, -1);
	if (tw > lab->w + 2)
		return NULL;   /* (wraps: words of their own, not a field's name) */
	int right = lab->x + tw, bottom = lab->y + lab->h;
	Widget *best = NULL, *box = NULL;
	int best_d = 1 << 30, boxed = 0;   /* (the label's group box: found when it's first needed) */
	for (int pass = 0; pass < 2 && !best; pass++)
		for (Widget *o = pass ? uw->first : lab->next; o; o = o->next) {
			if (pass == 0 && (!ui_visible(o) || o->type == UI_ICON || o->type == UI_GROUP ||
			                  (o->type == UI_LABEL && !*o->text)))
				continue;   /* (the next one that's something) */
			int d = -1;
			if (o->y < bottom && lab->y < o->y + o->h && o->x >= right - 2 && o->x - right <= 120)
				d = o->x - right;   /* (beside it) */
			else if (o->y >= bottom - 4 && o->y - bottom <= 12 && o->x <= lab->x + 24 && o->x + o->w > lab->x)
				d = o->y - bottom + 4;   /* (under it) */
			if (d >= 0 && is_input(o) && !boxed)
				box = group_of(uw, lab), boxed = 1;
			if (d >= 0 && (!is_input(o) || group_of(uw, o) != box))
				d = -1;
			if (pass == 0) {
				if (d >= 0)
					best = o;
				break;
			}
			if (d >= 0 && d < best_d)
				best = o, best_d = d;
		}
	return best;
}

Widget *ui_keys_label_control(UiWindow *uw, Widget *lab)
{
	return label_control(uw, lab);
}

/* (OK and Cancel: Enter and Escape are theirs; a letter only when one's left over) */
static int closer(const Widget *wd)
{
	return wd->is_cancel || !strcmp(wd->text, _("OK")) || !strcmp(wd->text, _("Cancel"));
}

static int collect(UiWindow *uw, Cand *c)
{
	int n = 0;
	for (Widget *wd = uw->first; wd && n < MAX_CAND; wd = wd->next) {
		if (!ui_visible(wd) || wd->disabled)
			continue;
		int prio = -1;
		switch (wd->type) {
		case UI_MENUBAR:
		case UI_TABS:
			if (wd->type == UI_TABS && wd->hide_tabs)
				break;
			for (int i = 0; i < wd->nitems && i < 24 && n < MAX_CAND; i++)
				c[n++] = (Cand){wd, i, wd->items[i], (int)strlen(wd->items[i]), wd->type == UI_MENUBAR ? 0 : 1,
				                wd->item_key_was[i], 0};
			break;
		case UI_BUTTON:
		case UI_CHECK:
		case UI_RADIO:
			if (*wd->text)
				prio = wd->type == UI_BUTTON && closer(wd) ? 3 : 2;
			break;
		case UI_LABEL:
			if (label_control(uw, wd))
				prio = 2;
			break;
		default:
			break;
		}
		if (prio >= 0)
			c[n++] = (Cand){wd, -1, wd->text, (int)strlen(wd->text), prio, wd->key_was, 0};
	}
	return n;
}

/* the window's access keys, worked out again when what can have one changed (a tab page shown, a button enabled, a
   label's words): each keeps the letter it had when it can */
void ui_keys_update(UiWindow *uw)
{
	static Cand c[MAX_CAND], sorted[MAX_CAND];
	/* (first a quick look at the widgets as they stand, as this runs at each refresh: what can bear a letter, where,
	   shown, enabled and saying what; the same as last time and there's nothing to work out) */
	unsigned q = 2166136261u;
#define QMIX(v) (q = (q ^ (unsigned)(v)) * 16777619u)
	for (Widget *wd = uw->first; wd; wd = wd->next) {
		QMIX((uintptr_t)wd), QMIX(ui_visible(wd)), QMIX(wd->disabled), QMIX(wd->nitems), QMIX(wd->hide_tabs);
		QMIX(wd->x), QMIX(wd->y), QMIX(wd->w), QMIX(wd->h);
		for (const char *t = wd->text; *t; t++)
			QMIX(*t);
		if (wd->type == UI_MENUBAR || wd->type == UI_TABS)
			for (int i = 0; i < wd->nitems && i < 24; i++)
				for (const char *t = wd->items[i]; t && *t; t++)
					QMIX(*t);
	}
	for (const char *p = uw->alt_keys; p && *p; p++)
		QMIX(*p);
#undef QMIX
	if (q == uw->keys_quick && uw->keys_sig)
		return;
	uw->keys_quick = q;
	int n = collect(uw, c);
	unsigned h = 2166136261u;
#define MIX(v) (h = (h ^ (unsigned)(v)) * 16777619u)
	for (int k = 0; k < n; k++) {
		MIX((uintptr_t)c[k].wd), MIX(c[k].item), MIX(c[k].prio);
		for (int i = 0; i < c[k].len; i++)
			MIX(c[k].t[i]);
	}
	for (const char *p = uw->alt_keys; p && *p; p++)
		MIX(*p);
#undef MIX
	h |= 1;   /* (0: never worked out) */
	if (h == uw->keys_sig)
		return;
	uw->keys_sig = h;
	int m = 0;
	for (int prio = 0; prio < 4; prio++)   /* (menu bar, tabs, the rest in the window's order, OK and Cancel) */
		for (int k = 0; k < n; k++)
			if (c[k].prio == prio)
				sorted[m++] = c[k];
	unsigned taken[MAX_TAKEN];
	int nt = 0;
	for (int i = 0; uw->alt_keys && uw->alt_keys[i] && nt < MAX_TAKEN;)
		taken[nt++] = lower(decode(uw->alt_keys, (int)strlen(uw->alt_keys), &i));
	int closers = 0;
	while (closers < m && sorted[m - 1 - closers].prio == 3)
		closers++;
	assign(sorted, m - closers, taken, &nt, 1, 3);
	assign(sorted + m - closers, closers, taken, &nt, 0, 2);   /* (afresh each time, and only a word's first letter) */
	for (Widget *wd = uw->first; wd; wd = wd->next) {
		wd->key_at = 0;
		memset(wd->item_key_at, 0, sizeof wd->item_key_at);
	}
	for (int k = 0; k < m; k++) {
		Cand *d = &sorted[k];
		if (!d->at)
			continue;
		int i = d->at - 1;
		unsigned lc = lower(decode(d->t, d->len, &i));
		if (d->item >= 0) {
			d->wd->item_key_at[d->item] = (short)d->at;
			d->wd->item_key_was[d->item] = lc;
		} else {
			d->wd->key_at = (short)d->at;
			d->wd->key_was = lc;
		}
	}
}

/* a menu's: the same choice among its items (one assignment while it's open; a menu's gone when it closes) */
void ui_keys_assign(const char *const *texts, const int *lens, int n, short *at)
{
	static Cand c[MAX_CAND];
	if (n > MAX_CAND)
		n = MAX_CAND;
	for (int k = 0; k < n; k++)
		c[k] = (Cand){NULL, k, texts[k] ? texts[k] : "", texts[k] ? lens[k] : 0, 0, 0, 0};
	unsigned taken[MAX_TAKEN];
	int nt = 0;
	assign(c, n, taken, &nt, 0, 3);
	for (int k = 0; k < n; k++)
		at[k] = (short)c[k].at;
}

/* the letter at an access key's place (byte + 1), as keys are matched to it */
unsigned ui_keys_char(const char *t, int at)
{
	if (at <= 0)
		return 0;
	int i = at - 1;
	return lower(decode(t, (int)strlen(t), &i));
}

/* a keysym's character (Latin-1 and Unicode ones; and the Arabic and Cyrillic ones of X's own numbering, which
   keyboard layouts for those languages still give) */
static unsigned sym_char(KeySym s)
{
	static const char koi[] = "\xd1\x8e\xd0\xb0\xd0\xb1\xd1\x86\xd0\xb4\xd0\xb5\xd1\x84\xd0\xb3\xd1\x85\xd0\xb8\xd0\xb9"
	                          "\xd0\xba\xd0\xbb\xd0\xbc\xd0\xbd\xd0\xbe\xd0\xbf\xd1\x8f\xd1\x80\xd1\x81\xd1\x82\xd1\x83"
	                          "\xd0\xb6\xd0\xb2\xd1\x8c\xd1\x8b\xd0\xb7\xd1\x88\xd1\x8d\xd1\x89\xd1\x87\xd1\x8a";
	if (s >= 0x20 && s <= 0xff)
		return (unsigned)s;
	if ((s & 0xff000000) == 0x01000000)
		return (unsigned)(s & 0xffffff);
	if (s >= 0x5c1 && s <= 0x5da)
		return (unsigned)(0x621 + (s - 0x5c1));
	if (s >= 0x5e0 && s <= 0x5f2)
		return (unsigned)(0x640 + (s - 0x5e0));
	if (s >= 0x6c0 && s <= 0x6ff) {   /* (KOI8-R's order, small then capital) */
		int i = (int)((s - 0x6c0) & 31) * 2;
		return lower(decode(koi, (int)sizeof koi - 1, &i));
	}
	if ((s >= 0x6a1 && s <= 0x6af) || (s >= 0x6b1 && s <= 0x6bf)) {   /* (Serbian, Macedonian, Ukrainian, Belarusian) */
		static const unsigned short cyr[15] = {0x452, 0x453, 0x451, 0x454, 0x455, 0x456, 0x457, 0x458,
		                                       0x459, 0x45a, 0x45b, 0x45c, 0x491, 0x45e, 0x45f};
		return cyr[(s & 0xf) - 1];
	}
	if (s == 0x7d2 || s == 0x7f2 || s == 0x7f3)   /* (Greek sigma: its keysyms out of Unicode's order) */
		return 0x3c3;
	if (s >= 0x7c1 && s <= 0x7d9)   /* (Greek, capital and small: Unicode's order otherwise) */
		return (unsigned)(0x3b1 + (s - 0x7c1));
	if (s >= 0x7e1 && s <= 0x7f9)
		return (unsigned)(0x3b1 + (s - 0x7e1));
	if (s >= 0xce0 && s <= 0xcfa)   /* (Hebrew) */
		return (unsigned)(0x5d0 + (s - 0xce0));
	return 0;
}

/* the letters a key press could mean: what it types, and what the key is in each keyboard layout set (an English
   layout on, Alt and the key with an Arabic label's letter still reaches it, as Windows goes by the key) */
int ui_keys_event_chars(XKeyEvent *e, const char *chars, int n, unsigned out[UI_KEYS_CHARS])
{
	int k = 0, i = 0;
	unsigned c = n > 0 ? decode(chars, n, &i) : 0;
	if (!c || c < 0x20)
		c = sym_char(XLookupKeysym(e, 0));
	if (c >= 0x20)
		out[k++] = lower(c);
	/* (what the key types unshifted in each layout installed, as XKB keeps them: its client-side copy, no asking the
	   server; NoSymbol past the layouts there are) */
	for (int g = 0; g < 4 && k < UI_KEYS_CHARS; g++) {
		unsigned gc = lower(sym_char(XkbKeycodeToKeysym(e->display, (KeyCode)e->keycode, (unsigned)g, 0)));
		int dup = gc < 0x20;
		for (int j = 0; j < k && !dup; j++)
			dup = out[j] == gc;
		if (!dup)
			out[k++] = gc;
	}
	return k;
}

/* the widget (and its item: -1 for none) with this letter, in the window as it is */
Widget *ui_keys_find(UiWindow *uw, const unsigned *want, int nw, int *item)
{
	ui_keys_update(uw);
	for (int w = 0; w < nw; w++)
		for (Widget *wd = uw->first; wd; wd = wd->next) {
			if (!ui_visible(wd) || wd->disabled)
				continue;
			if (wd->key_at && ui_keys_char(wd->text, wd->key_at) == want[w]) {
				*item = -1;
				return wd;
			}
			if (wd->type == UI_TABS || wd->type == UI_MENUBAR)
				for (int i = 0; i < wd->nitems && i < 24; i++)
					if (wd->item_key_at[i] && ui_keys_char(wd->items[i], wd->item_key_at[i]) == want[w]) {
						*item = i;
						return wd;
					}
		}
	return NULL;
}
