/* Folder Options: Explorer's Tools menu and the Control Panel open the same sheet (folderopts.c). */
#ifndef DESKPAD_FOLDEROPTS_H
#define DESKPAD_FOLDEROPTS_H

/* page: 0 View, 1 File Types, 2 Default Programs, 3 Windows Programs; applied: after OK or Apply (NULL: none) */
void folderopts_open(int page, void (*applied)(void));

#endif
