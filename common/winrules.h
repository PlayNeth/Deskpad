/* The rules for programs' windows, ~/.config/deskpad/rules.conf (Control Panel > Taskbar writes them, Deskpad goes
 * by them). */
#ifndef DESKPAD_WINRULES_H
#define DESKPAD_WINRULES_H

#define MAX_WIN_RULES 128

typedef struct {
	char cls[64];          /* (the window's class, or its name) */
	int no_frame, above;   /* (-1: not said) */
	int desktop;           /* (1 to 9; 0: not said; -1: all of them) */
	int monitor;           /* (from 1; 0: not said) */
} WinRule;

int winrules_read(WinRule *out, int max);          /* (how many) */
int winrules_write(const WinRule *rules, int n);   /* (0 when it's written) */

#endif
