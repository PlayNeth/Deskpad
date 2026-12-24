/* What the kernel says of the hardware, and hwdata's names for it: see hwinfo.h. The lists are mapped once and
 * searched where they are (pci.ids is over a megabyte: no copy, no parsing of the rest). */
#define _GNU_SOURCE
#include "hwinfo.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int hw_read(const char *path, char *out, size_t n)
{
	if (!n)
		return 0;
	*out = 0;
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	if (!fgets(out, (int)n, f))
		*out = 0;
	fclose(f);
	size_t l = strlen(out);
	while (l && isspace((unsigned char)out[l - 1]))
		out[--l] = 0;
	size_t s = 0;
	while (out[s] == ' ' || out[s] == '\t')
		s++;
	if (s)
		memmove(out, out + s, l - s + 1);
	return *out != 0;
}

int hw_readf(char *out, size_t n, const char *fmt, ...)
{
	char path[4096];
	va_list ap;
	va_start(ap, fmt);
	int k = vsnprintf(path, sizeof path, fmt, ap);
	va_end(ap);
	if (k < 0 || (size_t)k >= sizeof path) {
		if (n)
			*out = 0;
		return 0;
	}
	return hw_read(path, out, n);
}

unsigned long hw_number(const char *path, unsigned long none)
{
	char t[64], *end;
	if (!hw_read(path, t, sizeof t))
		return none;
	unsigned long v = strtoul(t, &end, 0);
	return end == t ? none : v;
}

int hw_bios_date(const char *dmi, char *out, size_t n)
{
	struct tm t = {0};
	int len = 0;
	if (!hw_readf(out, n, "%s/bios_date", dmi))
		return 0;
	if (sscanf(out, "%2d/%2d/%4d%n", &t.tm_mon, &t.tm_mday, &t.tm_year, &len) == 3 && !out[len] && t.tm_mon >= 1 && t.tm_mon <= 12 &&
	    t.tm_mday >= 1 && t.tm_mday <= 31 && t.tm_year >= 1980) {
		char d[64];
		t.tm_mon--, t.tm_year -= 1900;
		if (strftime(d, sizeof d, "%x", &t))
			snprintf(out, n, "%s", d);
	}
	return 1;
}

int hw_disk_firmware(const char *dev, char *out, size_t n)
{
	/* (NVMe's, then SD cards') */
	if (hw_readf(out, n, "%s/firmware_rev", dev) || hw_readf(out, n, "%s/fwrev", dev))
		return 1;
	/* SATA's: whole only in what the disk says of itself, kept in this page (words 23 to 26, their letters in pairs, turned
	   round); "rev" has no more than four letters of it */
	char path[4096];
	unsigned char page[572];
	size_t got = 0;
	snprintf(path, sizeof path, "%s/vpd_pg89", dev);
	FILE *f = fopen(path, "rb");
	if (f) {
		got = fread(page, 1, sizeof page, f);
		fclose(f);
	}
	if (got == sizeof page && page[1] == 0x89) {
		char v[9] = "";
		int ok = 1;
		for (int i = 0; i < 8; i++) {
			unsigned char c = page[60 + 46 + (i ^ 1)];
			ok &= c >= ' ' && c < 0x7f;
			v[i] = (char)c;
		}
		char *s = v;
		while (*s == ' ')
			s++;
		for (size_t l = strlen(s); l && s[l - 1] == ' '; )
			s[--l] = 0;
		if (ok && *s) {
			snprintf(out, n, "%s", s);
			return 1;
		}
	}
	return hw_readf(out, n, "%s/rev", dev);
}

int hw_link_name(const char *path, char *out, size_t n)
{
	char t[4096];
	ssize_t l = readlink(path, t, sizeof t - 1);
	if (l <= 0 || !n)
		return 0;
	t[l] = 0;
	const char *b = strrchr(t, '/');
	snprintf(out, n, "%s", b ? b + 1 : t);
	return 1;
}

/* ---------- pci.ids, usb.ids ---------- */

typedef struct { const char *p; size_t len; int tried; } Ids;
static Ids pci, usb;

static const Ids *ids(Ids *d, const char *name)
{
	if (!d->tried) {
		d->tried = 1;
		static const char *const dirs[] = {"/usr/share/hwdata", "/usr/share/misc", "/usr/share"};
		for (size_t i = 0; i < sizeof dirs / sizeof *dirs && !d->p; i++) {
			char path[256];
			snprintf(path, sizeof path, "%s/%s", dirs[i], name);
			int fd = open(path, O_RDONLY | O_CLOEXEC);
			struct stat st;
			if (fd < 0)
				continue;
			if (fstat(fd, &st) == 0 && st.st_size > 0) {
				void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
				if (m != MAP_FAILED)
					d->p = m, d->len = (size_t)st.st_size;
			}
			close(fd);
		}
	}
	return d->p ? d : NULL;
}

/* the text after "<key>  " up to the line's end */
static void rest_of_line(const char *s, const char *end, char *out, size_t n)
{
	const char *e = memchr(s, '\n', (size_t)(end - s));
	if (!e)
		e = end;
	size_t l = (size_t)(e - s);
	if (n)
		snprintf(out, n, "%.*s", (int)(l < n ? l : n - 1), s);
}

/* a top-level entry ("\n<key>  name"), then within it a sub-entry ("\n\t<sub>  name"); the names copied */
static int lookup(const Ids *d, const char *key, const char *sub, char *vname, size_t vn, char *dname, size_t dn)
{
	if (vname && vn)
		*vname = 0;
	if (dname && dn)
		*dname = 0;
	if (!d)
		return 0;
	char pat[32];
	int pl = snprintf(pat, sizeof pat, "\n%s  ", key);
	const char *end = d->p + d->len, *v = memmem(d->p, d->len, pat, (size_t)pl);
	if (!v)
		return 0;
	v += pl;
	if (vname)
		rest_of_line(v, end, vname, vn);
	if (!sub)
		return 0;
	pl = snprintf(pat, sizeof pat, "\n\t%s  ", sub);
	for (const char *l = memchr(v, '\n', (size_t)(end - v)); l && l + 1 < end; l = memchr(l + 1, '\n', (size_t)(end - l - 1))) {
		if (l[1] != '\t' && l[1] != '#')   /* (the next maker's) */
			return 0;
		if ((size_t)(end - l) > (size_t)pl && !memcmp(l, pat, (size_t)pl)) {
			if (dname)
				rest_of_line(l + pl, end, dname, dn);
			return 1;
		}
	}
	return 0;
}

int hw_pci_name(unsigned vendor, unsigned device, char *vname, size_t vn, char *dname, size_t dn)
{
	char k[8], s[8];
	snprintf(k, sizeof k, "%04x", vendor & 0xffff);
	snprintf(s, sizeof s, "%04x", device & 0xffff);
	return lookup(ids(&pci, "pci.ids"), k, s, vname, vn, dname, dn);
}

int hw_usb_name(unsigned vendor, unsigned product, char *vname, size_t vn, char *dname, size_t dn)
{
	char k[8], s[8];
	snprintf(k, sizeof k, "%04x", vendor & 0xffff);
	snprintf(s, sizeof s, "%04x", product & 0xffff);
	return lookup(ids(&usb, "usb.ids"), k, s, vname, vn, dname, dn);
}

int hw_pci_class_name(unsigned cls, char *out, size_t n)
{
	char k[8], s[8], base[128];
	snprintf(k, sizeof k, "C %02x", (cls >> 8) & 0xff);
	snprintf(s, sizeof s, "%02x", cls & 0xff);
	if (lookup(ids(&pci, "pci.ids"), k, s, base, sizeof base, out, n))
		return 1;
	if (*base && n)   /* (no subclass of its own: the class's) */
		snprintf(out, n, "%s", base);
	return *base != 0;
}

/* ---------- monitors ---------- */

int hw_edid_name(const unsigned char *e, size_t n, char *out, size_t on)
{
	static const unsigned char magic[8] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
	if (n < 128 || memcmp(e, magic, 8) || !on)
		return 0;
	for (int d = 54; d <= 108; d += 18)   /* (the four descriptors: 0xfc is the name, ended by a newline) */
		if (!e[d] && !e[d + 1] && e[d + 3] == 0xfc) {
			char t[14];
			int k = 0;
			for (int i = 5; i < 18 && e[d + i] != '\n'; i++)
				t[k++] = (char)(e[d + i] >= 0x20 && e[d + i] < 0x7f ? e[d + i] : ' ');
			while (k && t[k - 1] == ' ')
				k--;
			t[k] = 0;
			if (k) {
				snprintf(out, on, "%s", t);
				return 1;
			}
		}
	unsigned m = (unsigned)e[8] << 8 | e[9];   /* (the maker's letters: three of five bits, 'A' being 1) */
	snprintf(out, on, "%c%c%c %04X", '@' + (m >> 10 & 31), '@' + (m >> 5 & 31), '@' + (m & 31),
	         (unsigned)(e[10] | e[11] << 8));
	return 1;
}
