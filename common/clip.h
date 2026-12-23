/* The clipboard, for Deskpad's programs: text or a picture (PNG) put on it, text taken from it. What's put on it
 * stays there after the program closes: a clipboard manager takes a copy, or a little process of our own keeps it. */
#ifndef DESKPAD_CLIP_H
#define DESKPAD_CLIP_H
#include <X11/Xlib.h>
#include <stddef.h>

void clip_init(Display *d);
void clip_set_text(const char *s);
void clip_set_png(const void *data, size_t len);
void clip_set_rich(const char *s, const void *rtf, size_t len);   /* (text, and as it looks: RTF) */
/* every X event (ui_event_hook): 1 when it was the clipboard's */
int clip_event(XEvent *e);
/* the clipboard's text, to cb when it comes (at once when it's ours; NULL when there's none); -1 when there's
   no text to have */
int clip_paste_text(void (*cb)(const char *s, size_t len));
/* the same for a picture on the clipboard, as a PNG */
int clip_paste_png(void (*cb)(const char *data, size_t len));
/* text as it looks (RTF); NULL when what's there isn't offered so */
int clip_paste_rtf(void (*cb)(const char *data, size_t len));
/* a process of its own, for keeping the clipboard after the program's gone (xfd: the X connection's, closed there: it
   opens another). 1 in it; 0 in the program, which goes on */
int clip_detach(int xfd);
/* before the program exits: what's on the clipboard stays there */
void clip_keep(void);
#endif
