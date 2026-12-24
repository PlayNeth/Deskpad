/* Thumbnails (common/thumbs.c): freedesktop.org's cache, ~/.cache/thumbnails, shared with other file managers;
 * the missing ones made by deskpad-media --thumbnail in the background. Explorer's View > Thumbnails and Picture
 * Viewer's strip use them. */
#ifndef DESKPAD_THUMBS_H
#define DESKPAD_THUMBS_H

#include <stddef.h>

void thumbs_init(void (*on_arrived)(void));    /* on_arrived: some came in: ask again */
const char *thumbs_get(const char *path);      /* its icon's name (registered at 96 pixels); NULL: none (yet) */
void thumbs_forget_pending(void);              /* (another folder) */
void thumbs_uri(const char *path, char *out, size_t n);   /* what they're named by: file://, the path escaped as GLib escapes it */

#endif
