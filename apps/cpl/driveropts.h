/* 3D Graphics > Advanced: the OpenGL driver's own options (driveropts.c). */
#ifndef DESKPAD_CPL_DRIVEROPTS_H
#define DESKPAD_CPL_DRIVEROPTS_H
#include "games.h"
#include "ui.h"

void driver_page_add(UiSheet *sheet, int tab);
void driver_page_show(GameSettings *s);   /* (the profile shown now: changed in place) */
void driver_page_opened(void);            /* (its tab's the one shown: the driver's asked, the first time) */
void driver_page_forget(void);
#endif
