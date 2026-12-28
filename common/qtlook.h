/* What Qt programs are told of how to look: by their environment, as Qt reads it nowhere else. */
#ifndef DESKPAD_QTLOOK_H
#define DESKPAD_QTLOOK_H

/* the variables, and what each is made when it's for Deskpad to say (see qtlook_apply) */
#define QTLOOK_VARS 2
extern const char *const qtlook_vars[QTLOOK_VARS];

/* the session begins: what the user has set already stays theirs, for all of it */
void qtlook_begin(void);
/* the environment as the settings say it now, before a program's started (outside Deskpad's session: nothing) */
void qtlook_apply(void);
/* it's for Deskpad to say: the user hasn't */
int qtlook_ours(int var);

#endif
