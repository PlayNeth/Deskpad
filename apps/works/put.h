/* A file written whole, or not at all: the one that was there stays till the new one is ready beside it. */
#ifndef WORKS_PUT_H
#define WORKS_PUT_H
#include <stddef.h>

/* make: writes tmp (it's there, empty, nobody else's to read); 0: it did. What it's put over keeps its owner and who may read it, a link goes on
 * being one, and one that can't be written to is left alone. 0, or -1 and errno. */
int put_file(const char *path, int (*make)(const char *tmp, void *arg), void *arg);
int put_bytes(const char *path, const void *data, size_t n);
#endif
