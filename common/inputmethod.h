/* Input methods (fcitx, ibus: Chinese, Japanese, Korean...): which there is, and which is wanted (Control Panel > Keyboard >
 * Input Locales; deskpad.conf [keyboard] input_method = auto|fcitx|ibus|none). Deskpad tells every program which it is when
 * the session begins, and starts it if nothing else does (src/typing.c). */
#ifndef DESKPAD_INPUTMETHOD_H
#define DESKPAD_INPUTMETHOD_H

#include "config.h"

enum { IM_AUTO, IM_FCITX, IM_IBUS, IM_NONE, IM_CHOICES };

int im_choice(const Config *c);
const char *im_id(int im);               /* as it's saved, and as programs are told it ("fcitx") */
const char *im_title(int im);            /* as it's called ("fcitx5") */
int im_installed(int im);
int im_of_command(const char *exec);     /* the one a command starts; IM_NONE: it's no input method */
int im_starts(int im);                   /* does it start with the session, by itself? */
int im_find(void);                       /* what IM_AUTO comes to: the one that starts with the session (by the user's own entry before the
                                          * system's; fcitx before ibus), else fcitx if it's installed; IM_NONE */

#endif
