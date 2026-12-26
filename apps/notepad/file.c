/* Files in and out, as Notepad reads them: UTF-8 (with or without its byte order mark), UTF-16 either way round
 * (by its mark, or by the zeros of mostly Latin text), and otherwise Windows' "ANSI" (code page 1252); ISO-8859-1
 * and ASCII when asked for (reopened in them, or saved so). Lines may
 * end in CR LF, LF or CR; the commonest is kept to write them back with. Saving writes a new file beside the old
 * and renames it over: a full disk never leaves half a file. */
#define _GNU_SOURCE
#include "notepad.h"
#include "i18n.h"
#include "util.h"

#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FILE ((size_t)512 << 20)

/* code page 1252's 0x80..0x9f (0: unused there; Latin-1's control characters then) */
static const uint16_t cp1252[32] = {0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
                                    0x2039, 0x0152, 0, 0x017d, 0, 0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013,
                                    0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178};

const char *eol_name(int eol)
{
	return eol == EOL_CRLF ? "Windows (CRLF)" : eol == EOL_CR ? "Macintosh (CR)" : "Unix (LF)";
}

const char *enc_name(int enc)
{
	static const char *const n[] = {"UTF-8", N_("UTF-8 with BOM"), "UTF-16 LE", "UTF-16 BE", "ANSI (Windows-1252)",
	                                "ISO-8859-1", "ASCII"};
	return enc >= 0 && enc < NENC ? _(n[enc]) : "UTF-8";
}

static int valid_utf8(const unsigned char *s, size_t n)
{
	for (size_t i = 0; i < n;) {
#ifdef __SSE2__
		while (i + 16 <= n && _mm_movemask_epi8(_mm_loadu_si128((const __m128i *)(s + i))) == 0)
			i += 16;
		if (i >= n)
			break;
#endif
		unsigned char c = s[i];
		if (c < 0x80) {
			i++;
			continue;
		}
		int k = c >= 0xc2 && c <= 0xdf ? 1 : c >= 0xe0 && c <= 0xef ? 2 : c >= 0xf0 && c <= 0xf4 ? 3 : -1;
		if (k < 0)
			return 0;
		for (int j = 1; j <= k; j++)
			if (i + (size_t)j >= n || (s[i + (size_t)j] & 0xc0) != 0x80)
				return 0;
		i += (size_t)k + 1;
	}
	return 1;
}

/* a file's bytes, all of them; NULL when they can't be had, err saying why */
static unsigned char *read_whole(const char *path, size_t *n, char *err, size_t errn)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);   /* (a pipe with no one writing isn't waited on) */
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0) {
		snprintf(err, errn, "%s", strerror(errno));
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	if (!S_ISREG(st.st_mode) || (size_t)st.st_size > MAX_FILE) {   /* (folders, devices, pipes: not text to edit) */
		snprintf(err, errn, "%s", S_ISDIR(st.st_mode) ? strerror(EISDIR) : !S_ISREG(st.st_mode)
		         ? _("This is not a file Notepad can open.") : _("The file is too large for Notepad."));
		close(fd);
		return NULL;
	}
	/* (read to its end: the size said is only where to start, as files in /proc and pipes say none) */
	size_t cap = (size_t)st.st_size + 4096, got = 0;
	unsigned char *raw = malloc(cap);
	int failed = !raw;
	while (!failed) {
		if (got == cap) {
			if (cap >= MAX_FILE) {
				snprintf(err, errn, "%s", _("The file is too large for Notepad."));
				free(raw);
				close(fd);
				return NULL;
			}
			unsigned char *more = realloc(raw, cap * 2);
			if (!more) {
				failed = 1;
				break;
			}
			raw = more, cap *= 2;
		}
		ssize_t r = read(fd, raw + got, cap - got);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0) {
			snprintf(err, errn, "%s", strerror(errno));
			free(raw);
			close(fd);
			return NULL;
		}
		if (r == 0)
			break;
		got += (size_t)r;
	}
	close(fd);
	if (failed) {
		free(raw);
		snprintf(err, errn, "%s", strerror(ENOMEM));
		return NULL;
	}
	*n = got;
	return raw;
}

/* the encoding a file seems to be in; skip: its mark's length */
static int guess_encoding(const unsigned char *raw, size_t n, size_t *skip)
{
	int e = ENC_UTF8;
	if (n >= 3 && raw[0] == 0xef && raw[1] == 0xbb && raw[2] == 0xbf)
		e = ENC_UTF8_BOM, *skip = 3;
	else if (n >= 2 && raw[0] == 0xff && raw[1] == 0xfe)
		e = ENC_UTF16LE, *skip = 2;
	else if (n >= 2 && raw[0] == 0xfe && raw[1] == 0xff)
		e = ENC_UTF16BE, *skip = 2;
	else if (n >= 4 && n % 2 == 0) {   /* (no mark: UTF-16 by the zeros on one side) */
		size_t z0 = 0, z1 = 0, look = n < 4096 ? n : 4096;
		for (size_t i = 0; i + 1 < look; i += 2)
			z0 += !raw[i], z1 += !raw[i + 1];
		if (z1 * 3 > look / 2 * 2 && !z0)
			e = ENC_UTF16LE;
		else if (z0 * 3 > look / 2 * 2 && !z1)
			e = ENC_UTF16BE;
	}
	if (e == ENC_UTF8 && !valid_utf8(raw, n))
		e = ENC_ANSI;
	return e;
}

/* the mark of an encoding chosen (its length: 0 when it isn't there) */
static size_t mark_len(const unsigned char *raw, size_t n, int force)
{
	size_t skip = 0;
	if ((force == ENC_UTF8_BOM || force == ENC_UTF8) && n >= 3 && raw[0] == 0xef && raw[1] == 0xbb && raw[2] == 0xbf)
		skip = 3;
	else if ((force == ENC_UTF16LE && n >= 2 && raw[0] == 0xff && raw[1] == 0xfe) ||
	         (force == ENC_UTF16BE && n >= 2 && raw[0] == 0xfe && raw[1] == 0xff))
		skip = 2;
	return skip;
}

/* the character at *i in UTF-16, *i moved past it */
static unsigned utf16_at(const unsigned char *raw, size_t n, size_t *i, int e)
{
	size_t at = *i;
	unsigned cp = e == ENC_UTF16LE ? (unsigned)(raw[at] | raw[at + 1] << 8) : (unsigned)(raw[at] << 8 | raw[at + 1]);
	at += 2;
	if (cp >= 0xd800 && cp < 0xdc00 && at + 1 < n) {   /* (a surrogate pair) */
		unsigned lo = e == ENC_UTF16LE ? (unsigned)(raw[at] | raw[at + 1] << 8) : (unsigned)(raw[at] << 8 | raw[at + 1]);
		if (lo >= 0xdc00 && lo < 0xe000) {
			cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
			at += 2;
		}
	}
	*i = at;
	return cp;
}

/* to UTF-8, lines ending in '\n'; the length written in o, and which end of line is the commonest */
static size_t to_utf8(const unsigned char *raw, size_t skip, size_t n, int e, char *o, int *eol)
{
	size_t on = 0, crlf = 0, lf = 0, cr = 0;
	int prev_cr = 0;
	for (size_t i = skip; i < n;) {
		unsigned cp;
		if (e == ENC_UTF16LE || e == ENC_UTF16BE) {
			if (i + 1 < n)
				cp = utf16_at(raw, n, &i, e);
			else   /* (half a character at the end: shown, not left out) */
				cp = 0xfffd, i = n;
		} else if (e == ENC_ANSI) {
			cp = raw[i++];
			if (cp >= 0x80 && cp < 0xa0 && cp1252[cp - 0x80])
				cp = cp1252[cp - 0x80];
		} else if (e == ENC_LATIN1 || e == ENC_ASCII) {   /* (ASCII's bytes past 127 aren't its: read as Latin-1) */
			cp = raw[i++];
		} else {   /* (valid UTF-8: the bytes as they are) */
			cp = raw[i++];
			if (cp >= 0x80) {
				o[on++] = (char)cp;
				while (i < n && (raw[i] & 0xc0) == 0x80)
					o[on++] = (char)raw[i++];
				if (prev_cr)
					cr++;
				prev_cr = 0;
				continue;
			}
		}
		if (cp == '\r') {
			if (prev_cr)
				cr++;
			o[on++] = '\n';
			prev_cr = 1;
			continue;
		}
		if (cp == '\n') {
			if (prev_cr)
				crlf++;   /* (the CR's '\n' stands for both) */
			else {
				lf++;
				o[on++] = '\n';
			}
			prev_cr = 0;
			continue;
		}
		if (prev_cr)
			cr++;
		prev_cr = 0;
		if (!cp)
			cp = ' ';   /* (a NUL, as Notepad shows it) */
		on += (size_t)utf8_put(cp, o + on);
	}
	if (prev_cr)
		cr++;
	*eol = crlf >= lf && crlf >= cr && crlf ? EOL_CRLF : cr > lf ? EOL_CR : EOL_LF;
	return on;
}

int file_read_as(const char *path, Text *t, int force, int *enc, int *eol, char *err, size_t errn)
{
	size_t n, skip = 0;
	unsigned char *raw = read_whole(path, &n, err, errn);
	if (!raw)
		return -1;
	int e = guess_encoding(raw, n, &skip);
	if (force >= 0 && force < NENC && force != e) {   /* (reopened in an encoding chosen: that one, its mark skipped) */
		skip = mark_len(raw, n, force);
		if ((force == ENC_UTF8 || force == ENC_UTF8_BOM) && !valid_utf8(raw + skip, n - skip)) {
			free(raw);
			snprintf(err, errn, "%s", _("The file isn't valid UTF-8."));
			return -1;
		}
		e = force;
	}
	char *o = malloc(n * 3 + 4);
	if (!o) {
		free(raw);
		snprintf(err, errn, "%s", strerror(ENOMEM));
		return -1;
	}
	size_t on = to_utf8(raw, skip, n, e, o, eol);
	free(raw);
	*enc = e;
	text_set(t, o, on);
	free(o);
	if (text_len(t) != on) {   /* (no memory for it: an empty page isn't this file) */
		snprintf(err, errn, "%s", strerror(ENOMEM));
		return -1;
	}
	return 0;
}

/* a character's byte in the encodings of one byte each (-1: it has none) */
static int one_byte(unsigned u, int enc)
{
	if (enc != ENC_ANSI)
		return u < (enc == ENC_ASCII ? 0x80u : 0x100u) ? (int)u : -1;
	if (u < 0x80 || (u >= 0xa0 && u < 0x100))
		return (int)u;
	if (u < 0xa0)   /* (a byte 1252 has no character for: read as that number, and written back as it was) */
		return cp1252[u - 0x80] ? -1 : (int)u;
	for (int q = 0; q < 32; q++)
		if (cp1252[q] == u)
			return 0x80 + q;
	return -1;
}

int file_loses(const Text *t, int enc, char *out, size_t n)
{
	size_t len = text_len(t), o = 0;
	int count = 0;
	*out = 0;
	if (enc != ENC_ANSI && enc != ENC_LATIN1 && enc != ENC_ASCII)
		return 0;
	unsigned seen[8];
	for (size_t p = 0; p < len && count < 8;) {
		if ((unsigned char)text_at(t, p) < 0x80) {
			p++;
			continue;
		}
		unsigned cp = text_char(t, p, &p);
		int had = one_byte(cp, enc) >= 0;
		for (int i = 0; i < count; i++)
			had |= seen[i] == cp;
		if (had || o + 6 > n)
			continue;
		seen[count++] = cp;
		if (o)
			out[o++] = ' ';
		o += (size_t)utf8_put(cp, out + o);
		out[o] = 0;
	}
	return count;
}

static int write_all(int fd, const unsigned char *o, size_t n)
{
	for (size_t w = 0; w < n;) {
		ssize_t r = write(fd, o + w, n - w);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		w += (size_t)r;
	}
	return 0;
}

/* written over what's there, for a folder that takes no new file: the room a longer one needs is had first, so that a
   full disk leaves the file as it was */
static int write_in_place(const char *path, off_t was, const unsigned char *o, size_t n)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	int e = (off_t)n > was ? posix_fallocate(fd, was, (off_t)n - was) : 0;
	if (e == ENOSPC || e == EDQUOT || e == EFBIG) {
		(void)!ftruncate(fd, was);
		close(fd);
		errno = e;
		return -1;
	}
	int ok = !write_all(fd, o, n) && !ftruncate(fd, (off_t)n) && !fsync(fd);
	e = errno;
	if (close(fd) < 0 && ok)
		ok = 0, e = errno;
	errno = e;
	return ok ? 0 : -1;
}

int file_write(const char *path, const Text *t, int enc, int eol, char *err, size_t errn)
{
	char real[PATH_MAX];
	const char *target = realpath(path, real) ? real : path;   /* (a link: what it points at is written) */
	struct stat st;
	int had = stat(target, &st) == 0;
	if (had && access(target, W_OK) != 0) {   /* (a read-only file: not one to put another in the place of) */
		snprintf(err, errn, "%s", strerror(errno));
		return -1;
	}
	size_t len = text_len(t);
	char *s = text_get(t, 0, len);
	unsigned char *o = s ? malloc(len * 4 + 8) : NULL;   /* (UTF-16 of '\n' as CR LF: four bytes) */
	if (!o) {
		free(s);
		snprintf(err, errn, "%s", strerror(ENOMEM));
		return -1;
	}
	size_t on = 0;
	if (enc == ENC_UTF8_BOM)
		o[on++] = 0xef, o[on++] = 0xbb, o[on++] = 0xbf;
	else if (enc == ENC_UTF16LE)
		o[on++] = 0xff, o[on++] = 0xfe;
	else if (enc == ENC_UTF16BE)
		o[on++] = 0xfe, o[on++] = 0xff;
	for (size_t i = 0; i < len;) {
		unsigned char c = (unsigned char)s[i];
		unsigned cp;
		int k = c < 0x80 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		cp = k == 0 ? c : k == 1 ? c & 0x1f : k == 2 ? c & 0x0f : c & 0x07;
		size_t start = i++;
		for (int j = 0; j < k && i < len && ((unsigned char)s[i] & 0xc0) == 0x80; j++)
			cp = cp << 6 | ((unsigned char)s[i++] & 0x3f);
		unsigned out[2] = {cp, 0};
		int nout = 1;
		if (c == '\n') {
			out[0] = eol == EOL_CR ? '\r' : eol == EOL_CRLF ? '\r' : '\n';
			if (eol == EOL_CRLF)
				out[1] = '\n', nout = 2;
		}
		for (int m = 0; m < nout; m++) {
			unsigned u = out[m];
			if (enc == ENC_UTF16LE || enc == ENC_UTF16BE) {
				unsigned units[2] = {u, 0};
				int nu = 1;
				if (u >= 0x10000)
					units[0] = 0xd800 + ((u - 0x10000) >> 10), units[1] = 0xdc00 + ((u - 0x10000) & 0x3ff), nu = 2;
				for (int q = 0; q < nu; q++) {
					if (enc == ENC_UTF16LE)
						o[on++] = (unsigned char)units[q], o[on++] = (unsigned char)(units[q] >> 8);
					else
						o[on++] = (unsigned char)(units[q] >> 8), o[on++] = (unsigned char)units[q];
				}
			} else if (enc == ENC_ANSI || enc == ENC_LATIN1 || enc == ENC_ASCII) {
				int b = one_byte(u, enc);
				o[on++] = b < 0 ? '?' : (unsigned char)b;   /* (what it hasn't: a question mark, as Windows writes it) */
			} else if (c != '\n') {   /* (UTF-8: the bytes as they were) */
				memcpy(o + on, s + start, i - start);
				on += i - start;
			} else
				o[on++] = (unsigned char)u;
		}
	}
	free(s);
	/* beside it, then renamed over it (its permissions kept, and whose it is where that can be) */
	char tmp[PATH_MAX + 32];
	snprintf(tmp, sizeof tmp, "%s.~np%d", target, (int)getpid());
	mode_t mode = had ? st.st_mode & 07777 : 0666;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode), ok = fd >= 0;
	if (ok) {
		if (had)   /* (exactly the permissions it had, whatever the umask) */
			(void)!fchown(fd, st.st_uid, st.st_gid), (void)!fchmod(fd, mode);
		ok = !write_all(fd, o, on) && !fsync(fd);
		int e = errno;
		if (close(fd) < 0 && ok)
			ok = 0, e = errno;
		if (ok && rename(tmp, target) < 0)
			ok = 0, e = errno;
		if (!ok)
			unlink(tmp);
		errno = e;
	} else if (had && (errno == EACCES || errno == ENAMETOOLONG))   /* (a folder we can't write in, a file we can) */
		ok = !write_in_place(target, st.st_size, o, on);
	if (!ok)
		snprintf(err, errn, "%s", strerror(errno ? errno : EIO));
	free(o);
	return ok ? 0 : -1;
}

int file_read(const char *path, Text *t, int *enc, int *eol, char *err, size_t errn)
{
	return file_read_as(path, t, -1, enc, eol, err, errn);
}
