/* A text file's encoding, as Notepad finds it, and its bytes made UTF-8: for Notepad and Explorer's Preview Pane. */
#ifndef DESKPAD_TEXTENC_H
#define DESKPAD_TEXTENC_H

#include <stddef.h>

enum { EOL_CRLF, EOL_LF, EOL_CR };
enum { ENC_UTF8, ENC_UTF8_BOM, ENC_UTF16LE, ENC_UTF16BE, ENC_ANSI, ENC_LATIN1, ENC_ASCII, NENC };

int enc_valid_utf8(const unsigned char *s, size_t n);
/* the encoding a file seems to be in; skip: its mark's length (left alone when it has none) */
int enc_guess(const unsigned char *raw, size_t n, size_t *skip);
/* to UTF-8, lines ending in '\n', from byte skip to n: the length written in o (room for n * 3 + 4), and in eol which
   end of line is the commonest */
size_t enc_to_utf8(const unsigned char *raw, size_t skip, size_t n, int e, char *o, int *eol);

#endif
