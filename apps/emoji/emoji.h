/* deskpad-emoji's parts */
#ifndef DESKPAD_EMOJI_H
#define DESKPAD_EMOJI_H

#include "font.h"

#define GROUPS 9        /* (smileys, people, animals, food, travel, activities, objects, symbols, flags) */
#define TONES 5
#define EMOJI_MAX 64    /* (one's bytes, with a skin tone, and the 0) */

typedef struct {
	char text[40];
	char tones[4];      /* the characters a skin tone goes after, counted from 1 (0 ends them; none: it takes none) */
	int group;
	const char *name;   /* in the user's language */
	char *find, *find_en;   /* "|name|word|word", as they're looked for: in the user's language, and in English */
} Emoji;

/* table.c: the ones there are, but those the emoji font hasn't; how many (0: no data, or no such font) */
int emoji_load(BFont *f, Emoji **out);
void emoji_toned(const Emoji *e, int tone, char *out);   /* (tone 0: as it is; 1..TONES) */
/* the ones that what's typed finds, the best first; how many (out: room for all n) */
int emoji_search(const Emoji *all, int n, const char *typed, int *out);

/* send.c: text typed into whatever has the keyboard, a character no key has too (XTest, on keys the keyboard hasn't) */
int send_ready(Display *d);                    /* (can it be done at all?) */
int send_idle(Display *d);                     /* no key is held down */
int send_text(Display *d, const char *utf8);   /* 0 on success; the keys stay as they are till send_done */
void send_done(Display *d);

#endif
