/* Grammar: paragraphs checked by LanguageTool, on this computer only (its server at 127.0.0.1, port 8081: the one
 * already running, else one started from the languagetool command when a program first needs it, shared by all of
 * them, and stopped when the last has done with it). Nothing's ever sent over the network. */
#ifndef DESKPAD_GRAMMAR_H
#define DESKPAD_GRAMMAR_H

#define GRAMMAR_REPL 6

typedef struct {
	int at, len;                    /* (bytes of the paragraph) */
	char *message;                  /* what's wrong, in the text's language */
	char *repl[GRAMMAR_REPL];       /* what might go there instead */
	int nrepl;
	unsigned long long rule;        /* (what's ignored when this is: the rule, over these words) */
} GrammarSpan;

enum { GRAMMAR_NONE /* LanguageTool isn't here */, GRAMMAR_OFF, GRAMMAR_STARTING, GRAMMAR_READY };

int grammar_available(void);
void grammar_start(void (*changed)(void));   /* changed(): something asked about was answered, or its state is another */
void grammar_stop(void);
int grammar_state(void);
/* a paragraph's mistakes: *out is the checker's (good until the next event), how many; -1 while it hasn't been
   checked yet (it's asked about, a moment after the asking stops changing). While it's being typed in, what was found
   in the parts that stand is given still */
int grammar_text(const char *s, int n, const GrammarSpan **out);
int grammar_done(const char *s, int n);   /* (it's been checked, or is too short or long to be) */
void grammar_hurry(int on);   /* (asked about at once: a dialog going through the text, not typing) */
void grammar_ignore(const GrammarSpan *g);   /* (until the program ends) */

#endif
