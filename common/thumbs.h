/* Thumbnails (common/thumbs.c): freedesktop.org's cache, ~/.cache/thumbnails, shared with other file managers;
 * the missing ones made by deskpad-media --thumbnail in the background. Explorer's View > Thumbnails and Picture
 * Viewer's strip use them, and its Preview Pane the cache's bigger sizes (and deskpad-folio --thumbnail's: PDFs'). */
#ifndef DESKPAD_THUMBS_H
#define DESKPAD_THUMBS_H

#include <stddef.h>
#include <stdint.h>

void thumbs_init(void (*on_arrived)(void));    /* on_arrived: some came in: ask again */
const char *thumbs_get(const char *path);      /* its icon's name (registered at 96 pixels); NULL: none (yet) */
void thumbs_forget_pending(void);              /* (another folder) */
void thumbs_uri(const char *path, char *out, size_t n);   /* what they're named by: file://, the path escaped as GLib escapes it */

/* one read here and now, or made: on a thread of the caller's own (it may take 15 seconds, or as long as a disk that
 * doesn't answer) */
typedef struct {
	uint32_t *px;          /* (straight ARGB, w x h: the caller's to free) */
	int w, h;
	int full_w, full_h;    /* (what it's a thumbnail of: its size in pixels; 0: not said) */
	double seconds;        /* (and a film's length; 0: not said) */
} Thumb;
/* path: as it was at mtime; size: 128, 256, 512 or 1024 pixels at most a side; maker: the program that makes one (NULL:
 * deskpad-media); stop(arg): asked now and then while it's being made, 1 when it isn't wanted any more. 1: there's one */
int thumbs_read(const char *path, long long mtime, int size, const char *maker, int (*stop)(void *arg), void *arg, Thumb *out);
/* one written, by what makes them: straight RGBA bytes. 0 on success */
int thumbs_save(const char *out, const uint8_t *px, const char *path, long long mtime, const Thumb *t);

/* what a maker ends with when it's for want of a program or a library, and not the file's fault: tried again another time */
#define THUMBS_NOT_NOW 3

#endif
