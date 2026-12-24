/* The files Show opens and saves: .odp and .pptx. */
#ifndef SHOW_DECKFILE_H
#define SHOW_DECKFILE_H
#include "art.h"

enum { DECK_ODP, DECK_PPTX, DECK_KINDS };
Deck *deckfile_load(const char *path, int *kind);
int deckfile_save(Deck *d, const char *path, int kind);

/* (each kind's own: deckfile_load and deckfile_save go by them) */
int pptx_load(Deck *d, const Zip *z);
int pptx_save(Deck *d, const char *path);
int odp_load(Deck *d, const Zip *z);
int odp_save(Deck *d, const char *path);
void deckfile_ends(Deck *d);                  /* (at least one slide and one design; every text with a paragraph) */
#endif
