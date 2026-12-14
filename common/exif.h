/* What a camera wrote into a photo (EXIF: in a JPEG, a TIFF, a PNG or a WebP), as rows to show: the camera and its
 * lens, when the picture was taken, the exposure, where. Read only. */
#ifndef DESKPAD_EXIF_H
#define DESKPAD_EXIF_H

typedef struct {
	char label[48];    /* in the user's language ("Camera Model") */
	char value[256];
} ExifRow;

/* the rows a file has, at most max of them; 0 when it has none (or isn't one of those kinds of file) */
int exif_read(const char *path, ExifRow *rows, int max);

#endif
