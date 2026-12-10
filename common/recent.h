/* What was opened lately: GTK's recently-used.xbel (what GTK programs, Explorer and the Start menu note), the
 * files still there, newest first. The Start menu's Documents and Explorer's Quick access show them. */
#ifndef DESKPAD_RECENT_H
#define DESKPAD_RECENT_H

typedef struct { char path[2048], when[40]; } Recent;   /* (when: ISO 8601, as the file has it) */

int recent_list(Recent *out, int max);   /* how many (at most max) */

#endif
