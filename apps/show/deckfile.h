/* The files Show opens and saves: .odp and .pptx. */
#ifndef SHOW_DECKFILE_H
#define SHOW_DECKFILE_H
#include "../../common/xml.h"
#include "../../common/zip.h"
#include "../write/files.h"
#include "deck.h"

enum { DECK_ODP, DECK_PPTX, DECK_KINDS };
Deck *deckfile_load(const char *path, int *kind);
int deckfile_save(Deck *d, const char *path, int kind);

/* (each kind's own: deckfile_load and deckfile_save go by them) */
int pptx_load(Deck *d, const Zip *z);
int pptx_save(Deck *d, const char *path);
int odp_load(Deck *d, const Zip *z);
int odp_save(Deck *d, const char *path);
void deckfile_ends(Deck *d);                  /* (at least one slide and one design; every text with a paragraph) */

/* an XML file as a tree: a slide's parts are looked for here and there in it */
typedef struct Node Node;
struct Node {
	char *name;                           /* (without its prefix; NULL: text) */
	char *text;                           /* (a text's) */
	struct { char *k, *v; } *at; int nat; /* (without their prefixes, but r:id and the like: "r:id") */
	Node *kid, *last, *next, *up;
};
Node *tree_read(const Zip *z, const char *part);          /* (NULL: there's none) */
void deckfile_broken(void);                              /* (a part that should be there isn't) */
void tree_free(Node *n);
Node *kid(const Node *n, const char *name);              /* (the first such, or NULL; n may be) */
Node *kid_at(const Node *n, const char *path);           /* ("spPr/xfrm/off") */
const char *at(const Node *n, const char *k);            /* (NULL: not there) */
double at_num(const Node *n, const char *k, double other);
int is(const Node *n, const char *name);
#endif
