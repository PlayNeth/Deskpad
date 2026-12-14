#include "exif.h"
#include "i18n.h"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* the TIFF block the tags are in, and which way round its numbers are */
typedef struct {
	const unsigned char *b;
	size_t n;
	int big;
	ExifRow *rows;
	int nrows, max;
	char ns[4], ew[4];   /* (GPS: the side of the world comes before its angle, N or S then the latitude) */
	int below;           /* (...and whether the altitude is under the sea's level) */
} Tiff;

static unsigned u16(const Tiff *t, size_t at)
{
	return t->big ? (unsigned)t->b[at] << 8 | t->b[at + 1] : (unsigned)t->b[at + 1] << 8 | t->b[at];
}

static uint32_t u32(const Tiff *t, size_t at)
{
	const unsigned char *p = t->b + at;
	return t->big ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
	              : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

/* an entry of a directory: its tag, its type, how many values, and where they are (in the entry itself when they
 * fit in four bytes); 0 when they'd be outside the block */
typedef struct { unsigned tag, type; uint32_t count; size_t at; } Entry;

static int entry(const Tiff *t, size_t at, Entry *e)
{
	static const unsigned char size[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8};
	e->tag = u16(t, at);
	e->type = u16(t, at + 2);
	e->count = u32(t, at + 4);
	if (e->type < 1 || e->type > 12 || e->count > 65536)
		return 0;
	size_t len = (size_t)size[e->type] * e->count;
	e->at = len <= 4 ? at + 8 : u32(t, at + 8);
	return e->at <= t->n && len <= t->n - e->at;
}

/* a value as a number: a short, a long, or a fraction (the i-th of the entry's) */
static int number(const Tiff *t, const Entry *e, uint32_t i, double *out)
{
	if (i >= e->count)
		return 0;
	switch (e->type) {
	case 1: case 7: *out = t->b[e->at + i]; return 1;
	case 3: *out = u16(t, e->at + 2 * i); return 1;
	case 4: *out = u32(t, e->at + 4 * i); return 1;
	case 9: *out = (int32_t)u32(t, e->at + 4 * i); return 1;
	case 5: {
		uint32_t a = u32(t, e->at + 8 * i), b = u32(t, e->at + 8 * i + 4);
		if (!b)
			return 0;
		*out = (double)a / b;
		return 1;
	}
	case 10: {
		int32_t a = (int32_t)u32(t, e->at + 8 * i), b = (int32_t)u32(t, e->at + 8 * i + 4);
		if (!b)
			return 0;
		*out = (double)a / b;
		return 1;
	}
	}
	return 0;
}

/* a text value: what's printable of it, its ends' spaces off */
static void text(const Tiff *t, const Entry *e, char *out, size_t n)
{
	size_t k = 0;
	*out = 0;
	if (e->type != 2)
		return;
	for (uint32_t i = 0; i < e->count && t->b[e->at + i] && k + 1 < n; i++) {
		unsigned char c = t->b[e->at + i];
		out[k++] = c >= 0x20 && c != 0x7f ? (char)c : ' ';
	}
	while (k && out[k - 1] == ' ')
		k--;
	out[k] = 0;
	size_t lead = strspn(out, " ");
	memmove(out, out + lead, k - lead + 1);
	/* (what isn't UTF-8 would break the line it's drawn on: such bytes go) */
	for (unsigned char *p = (unsigned char *)out; *p;) {
		int len = *p < 0x80 ? 1 : (*p & 0xe0) == 0xc0 ? 2 : (*p & 0xf0) == 0xe0 ? 3 : (*p & 0xf8) == 0xf0 ? 4 : 0, ok = len > 0;
		for (int i = 1; ok && i < len; i++)
			ok = (p[i] & 0xc0) == 0x80;
		if (ok)
			p += len;
		else
			*p++ = '?';
	}
}

static void add(Tiff *t, const char *label, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void add(Tiff *t, const char *label, const char *fmt, ...)
{
	if (t->nrows >= t->max)
		return;
	for (int i = 0; i < t->nrows; i++)   /* (said once: the first directory's word stands) */
		if (!strcmp(t->rows[i].label, label))
			return;
	ExifRow *r = &t->rows[t->nrows];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(r->value, sizeof r->value, fmt, ap);
	va_end(ap);
	if (!*r->value)
		return;
	snprintf(r->label, sizeof r->label, "%s", label);
	t->nrows++;
}

/* "2024:05:17 14:03:22", as the user's language writes dates */
static void when(const char *s, char *out, size_t n)
{
	struct tm tm = {0};
	*out = 0;
	if (sscanf(s, "%d:%d:%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) < 3 ||
	    tm.tm_year < 1900 || tm.tm_mon < 1 || tm.tm_mon > 12 || tm.tm_mday < 1 || tm.tm_mday > 31)
		return;
	tm.tm_year -= 1900;
	tm.tm_mon--;
	tm.tm_isdst = -1;
	time_t at = mktime(&tm);   /* (for the day of the week some languages' dates have) */
	struct tm full;
	if (at != (time_t)-1 && localtime_r(&at, &full))
		strftime(out, n, "%x %X", &full);
}

/* degrees, minutes and seconds with the side of the world: 9°39'58.2" S */
static void degrees(const Tiff *t, const Entry *e, const char *side, char *out, size_t n)
{
	double d, m, s = 0;
	char num[32];
	*out = 0;
	if (!number(t, e, 0, &d) || !number(t, e, 1, &m))
		return;
	number(t, e, 2, &s);
	if (d < 0 || d > 180 || m < 0 || m >= 60 || s < 0 || s >= 60)
		return;
	if (m != floor(m))   /* (minutes with a fraction, and no seconds) */
		s = (m - floor(m)) * 60, m = floor(m);
	snprintf(out, n, "%d\302\260%02d'%s\" %s", (int)d, (int)m, i18n_number(num, sizeof num, s, 1), side);
}

static void directory(Tiff *t, size_t at, int kind, int depth);

enum { IFD0, EXIF, GPS };

static void tag(Tiff *t, const Entry *e, int kind, int depth)
{
	char s[160], num[32], num2[32];
	double v;
	if (kind == IFD0)
		switch (e->tag) {
		case 0x010f: text(t, e, s, sizeof s); add(t, _("Camera Maker"), "%s", s); break;
		case 0x0110: text(t, e, s, sizeof s); add(t, _("Camera Model"), "%s", s); break;
		case 0x0131: text(t, e, s, sizeof s); add(t, _("Software"), "%s", s); break;
		case 0x013b: text(t, e, s, sizeof s); add(t, _("Author"), "%s", s); break;
		case 0x8298: text(t, e, s, sizeof s); add(t, _("Copyright"), "%s", s); break;
		case 0x0132: {
			char w[64];
			text(t, e, s, sizeof s);
			when(s, w, sizeof w);
			add(t, _("Date Taken"), "%s", w);
			break;
		}
		case 0x8769: case 0x8825:
			if (e->type == 4 && e->count == 1 && depth < 2)
				directory(t, u32(t, e->at), e->tag == 0x8769 ? EXIF : GPS, depth + 1);
			break;
		}
	else if (kind == EXIF)
		switch (e->tag) {
		case 0x9003: {   /* (when the shutter went: before the file's own date, which editing changes) */
			char w[64];
			text(t, e, s, sizeof s);
			when(s, w, sizeof w);
			for (int i = 0; *w && i < t->nrows; i++)
				if (!strcmp(t->rows[i].label, _("Date Taken")))
					snprintf(t->rows[i].value, sizeof t->rows[i].value, "%s", w);
			add(t, _("Date Taken"), "%s", w);
			break;
		}
		case 0xa434: text(t, e, s, sizeof s); add(t, _("Lens"), "%s", s); break;
		case 0x829a:
			if (number(t, e, 0, &v) && v > 0) {
				if (v >= 1)
					add(t, _("Exposure Time"), _("%s s"), i18n_number(num, sizeof num, v, v == floor(v) ? 0 : 1));
				else
					add(t, _("Exposure Time"), _("1/%d s"), (int)(1 / v + 0.5));
			}
			break;
		case 0x829d:
			if (number(t, e, 0, &v) && v > 0)
				add(t, _("Aperture"), "f/%s", i18n_number(num, sizeof num, v, v == floor(v) ? 0 : 1));
			break;
		case 0x8827:
			if (number(t, e, 0, &v) && v > 0)
				add(t, _("ISO Speed"), "ISO %d", (int)v);
			break;
		case 0x9204:
			if (number(t, e, 0, &v) && fabs(v) < 100)
				add(t, _("Exposure Bias"), "%s%s EV", v > 0 ? "+" : "", i18n_number(num, sizeof num, v, v == floor(v) ? 0 : 1));
			break;
		case 0x920a:
			if (number(t, e, 0, &v) && v > 0)
				add(t, _("Focal Length"), "%s mm", i18n_number(num, sizeof num, v, v == floor(v) ? 0 : 1));
			break;
		case 0xa405:
			if (number(t, e, 0, &v) && v > 0)
				add(t, _("35 mm Focal Length"), "%d mm", (int)v);
			break;
		case 0x9209:
			if (number(t, e, 0, &v))
				add(t, _("Flash"), "%s", (int)v & 1 ? _("Fired") : _("Did not fire"));
			break;
		case 0x8822:
			if (number(t, e, 0, &v) && v >= 1 && v <= 8) {
				static const char *const names[] = {N_("Manual"), N_("Normal"), N_("Aperture priority"),
				                                    N_("Shutter priority"), N_("Creative"), N_("Action"),
				                                    N_("Portrait"), N_("Landscape")};
				add(t, _("Exposure Program"), "%s", _(names[(int)v - 1]));
			}
			break;
		case 0xa403:
			if (number(t, e, 0, &v) && (v == 0 || v == 1))
				add(t, _("White Balance"), "%s", v == 0 ? _("Automatic") : _("Manual"));
			break;
		}
	else {
		switch (e->tag) {
		case 1: text(t, e, t->ns, sizeof t->ns); break;
		case 3: text(t, e, t->ew, sizeof t->ew); break;
		case 5: t->below = number(t, e, 0, &v) && v == 1; break;
		case 2: case 4: {
			const char *side = e->tag == 2 ? (t->ns[0] == 'S' ? _("S") : _("N")) : (t->ew[0] == 'W' ? _("W") : _("E"));
			if (e->count == 3 && (e->tag == 2 ? t->ns[0] : t->ew[0])) {
				degrees(t, e, side, s, sizeof s);
				add(t, e->tag == 2 ? _("Latitude") : _("Longitude"), "%s", s);
			}
			break;
		}
		case 6:
			if (number(t, e, 0, &v) && v < 100000)
				add(t, _("Altitude"), _("%s m"), i18n_number(num2, sizeof num2, t->below ? -v : v, 0));
			break;
		}
	}
}

static void directory(Tiff *t, size_t at, int kind, int depth)
{
	if (at > t->n || t->n - at < 2)
		return;
	unsigned count = u16(t, at);
	for (unsigned i = 0; i < count && i < 512; i++) {
		size_t ea = at + 2 + 12 * (size_t)i;
		Entry e;
		if (ea > t->n || t->n - ea < 12)
			return;
		if (entry(t, ea, &e))
			tag(t, &e, kind, depth);
	}
}

static int tiff(const unsigned char *b, size_t n, ExifRow *rows, int max)
{
	Tiff t = {.b = b, .n = n, .rows = rows, .max = max};
	if (n < 8)
		return 0;
	if (!memcmp(b, "II*\0", 4))
		t.big = 0;
	else if (!memcmp(b, "MM\0*", 4))
		t.big = 1;
	else
		return 0;
	directory(&t, u32(&t, 4), IFD0, 0);
	return t.nrows;
}

/* a piece of the file, read whole; NULL when it isn't all there */
static unsigned char *piece(FILE *f, size_t len)
{
	unsigned char *b = len && len <= (4u << 20) ? malloc(len) : NULL;
	if (b && fread(b, 1, len, f) != len) {
		free(b);
		b = NULL;
	}
	return b;
}

int exif_read(const char *path, ExifRow *rows, int max)
{
	FILE *f = fopen(path, "rb");
	unsigned char h[12], *b = NULL;
	size_t len = 0, skip = 0;
	int n = 0;
	if (!f)
		return 0;
	if (max < 1 || fread(h, 1, sizeof h, f) != sizeof h)
		goto out;
	if (h[0] == 0xff && h[1] == 0xd8) {   /* JPEG: the APP1 segment that says "Exif", among those before the picture */
		long at = 2;
		for (int k = 0; k < 64 && !b; k++) {
			unsigned char s[4];
			if (fseek(f, at, SEEK_SET) != 0 || fread(s, 1, 4, f) != 4 || s[0] != 0xff || s[1] == 0xda || s[1] == 0xd9)
				break;
			size_t sl = (size_t)s[2] << 8 | s[3];
			if (sl < 2)
				break;
			if (s[1] == 0xe1 && sl >= 8 + 6) {
				unsigned char id[6];
				if (fread(id, 1, 6, f) == 6 && !memcmp(id, "Exif\0\0", 6))
					b = piece(f, len = sl - 2 - 6);
			}
			at += 2 + (long)sl;
		}
	} else if (!memcmp(h, "II*\0", 4) || !memcmp(h, "MM\0*", 4)) {   /* a TIFF: the file is the block (its start) */
		long end;
		if (fseek(f, 0, SEEK_END) == 0 && (end = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0)
			b = piece(f, len = (size_t)end < (4u << 20) ? (size_t)end : (4u << 20));
	} else if (!memcmp(h, "\211PNG\r\n\032\n", 8)) {   /* PNG: its eXIf chunk */
		long at = 8;
		for (int k = 0; k < 4096 && !b; k++) {
			unsigned char c[8];
			if (fseek(f, at, SEEK_SET) != 0 || fread(c, 1, 8, f) != 8)
				break;
			size_t cl = (size_t)c[0] << 24 | (size_t)c[1] << 16 | (size_t)c[2] << 8 | c[3];
			if (cl > 0x7fffffff || !memcmp(c + 4, "IEND", 4))
				break;
			if (!memcmp(c + 4, "eXIf", 4))
				b = piece(f, len = cl);
			at += 12 + (long)cl;
		}
	} else if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WEBP", 4)) {   /* WebP: its EXIF chunk */
		long at = 12;
		for (int k = 0; k < 256 && !b; k++) {
			unsigned char c[8];
			if (fseek(f, at, SEEK_SET) != 0 || fread(c, 1, 8, f) != 8)
				break;
			size_t cl = (size_t)c[7] << 24 | (size_t)c[6] << 16 | (size_t)c[5] << 8 | c[4];
			if (cl > 0x7fffffff)
				break;
			if (!memcmp(c, "EXIF", 4))
				b = piece(f, len = cl);
			at += 8 + (long)(cl + (cl & 1));
		}
		if (b && len > 6 && !memcmp(b, "Exif\0\0", 6))   /* (some writers keep JPEG's heading on it) */
			skip = 6;
	}
	if (b)
		n = tiff(b + skip, len - skip, rows, max);
	free(b);
out:
	fclose(f);
	return n;
}
