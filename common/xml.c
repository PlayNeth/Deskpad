/* Reading XML (see xml.h). No DTDs, so no entities but the five and the numbered ones: nothing can be made to grow. */
#include "xml.h"
#include "util.h"
#include <stdlib.h>
#include <string.h>

#define CHUNK 65536
#define MAX_TAG (16u << 20)

int xml_open(Xml *x, size_t (*read)(void *, char *, size_t), void *arg)
{
	memset(x, 0, sizeof *x);
	x->read = read, x->arg = arg, x->cap = 2 * CHUNK;
	return (x->buf = malloc(x->cap + 1)) ? 0 : -1;
}

void xml_close(Xml *x) { free(x->buf); x->buf = NULL; }

size_t xml_from_mem(void *arg, char *buf, size_t n)
{
	XmlMem *m = arg;
	n = n < m->n ? n : m->n;
	memcpy(buf, m->p, n), m->p += n, m->n -= n;
	return n;
}

uint32_t xml_color(const char *v, uint32_t other) { return v && *v == '#' && strlen(v) == 7 ? (uint32_t)strtoul(v + 1, NULL, 16) : other; }

/* more of it after what's kept from pos on; 0: there's no more */
static int fill(Xml *x)
{
	if (x->eof)
		return 0;
	if (x->pos) {
		memmove(x->buf, x->buf + x->pos, x->len - x->pos);
		x->len -= x->pos, x->pos = 0;
	}
	if (x->cap - x->len < CHUNK) {
		char *n = x->cap > MAX_TAG ? NULL : realloc(x->buf, x->cap * 2 + 1);
		if (!n)
			return 0;
		x->buf = n, x->cap *= 2;
	}
	size_t got = x->read(x->arg, x->buf + x->len, CHUNK);
	x->eof = !got;
	x->len += got;
	return got > 0;
}

static size_t unescape(char *s, size_t n)
{
	char *e = memchr(s, '&', n), *o = e, *end = s + n;
	if (!e)
		return n;
	while (e < end) {
		char *semi = *e == '&' ? memchr(e, ';', end - e > 12 ? 12 : (size_t)(end - e)) : NULL;
		if (!semi) {
			*o++ = *e++;
			continue;
		}
		size_t l = (size_t)(semi - e - 1);
		unsigned long c = 0;
		if (l == 2 && !memcmp(e + 1, "lt", 2)) c = '<';
		else if (l == 2 && !memcmp(e + 1, "gt", 2)) c = '>';
		else if (l == 3 && !memcmp(e + 1, "amp", 3)) c = '&';
		else if (l == 4 && !memcmp(e + 1, "quot", 4)) c = '"';
		else if (l == 4 && !memcmp(e + 1, "apos", 4)) c = '\'';
		else if (l > 1 && e[1] == '#') c = e[2] == 'x' ? strtoul(e + 3, NULL, 16) : strtoul(e + 2, NULL, 10);
		if (!c || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {
			*o++ = *e++;
			continue;
		}
		o += utf8_put((uint32_t)c, o);
		e = semi + 1;
	}
	return (size_t)(o - s);
}

static int blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* where what ends with `end` does, from off bytes after pos (reading on as needed); 0: it doesn't */
static size_t find_end(Xml *x, size_t off, const char *end)
{
	size_t l = strlen(end);
	for (;;) {
		char *a = x->buf + x->pos + off, *z = x->buf + x->len;
		while (a + l <= z && (a = memchr(a, end[0], (size_t)(z - a) - l + 1))) {
			if (!memcmp(a, end, l))
				return (size_t)(a - (x->buf + x->pos)) + l;
			a++;
		}
		off = x->len - x->pos > l ? x->len - x->pos - l + 1 : off;
		if (!fill(x))
			return 0;
	}
}

static int tag(Xml *x)
{
	size_t i = 1;
	char q = 0;
	for (;; i++) {   /* (its '>', not one inside quotes) */
		if (x->pos + i >= x->len && !fill(x))
			return XML_BAD;
		char c = x->buf[x->pos + i];
		if (q) {
			if (c == q)
				q = 0;
		} else if (c == '"' || c == '\'')
			q = c;
		else if (c == '>')
			break;
	}
	char *p = x->buf + x->pos + 1, *e = x->buf + x->pos + i;
	x->pos += i + 1, x->nat = 0;
	*e = 0;
	if (*p == '/') {
		x->name = ++p;
		while (*p && !blank(*p))
			p++;
		*p = 0;
		x->open -= x->open > 0;
		return XML_END;
	}
	if (e > p && e[-1] == '/')
		*--e = 0, x->closing = 1;
	x->name = p;
	while (*p && !blank(*p))
		p++;
	while (*p) {
		*p++ = 0;
		while (blank(*p))
			p++;
		if (!*p)
			break;
		char *k = p;
		while (*p && *p != '=' && !blank(*p))
			p++;
		char *ke = p;
		while (blank(*p))
			p++;
		if (*p != '=')
			return XML_BAD;
		p++;
		while (blank(*p))
			p++;
		q = *p;
		if (q != '"' && q != '\'')
			return XML_BAD;
		*ke = 0;
		char *v = ++p;
		if (!(p = strchr(p, q)))
			return XML_BAD;
		v[unescape(v, (size_t)(p - v))] = 0;
		if (x->nat < XML_ATTRS)
			x->at[x->nat].k = k, x->at[x->nat++].v = v;
		*p = ' ';
		if (p[1] && !blank(p[1]))
			return XML_BAD;
	}
	x->open++;
	return XML_START;
}

int xml_next(Xml *x)
{
	if (x->closing) {
		x->closing = 0, x->open--;
		return XML_END;
	}
	for (;;) {
		while (x->len - x->pos < 9 && fill(x))
			;
		if (x->pos == x->len)
			return x->open ? XML_BAD : XML_DONE;
		char *p = x->buf + x->pos;
		size_t have = x->len - x->pos;
		if (*p != '<') {
			char *e = memchr(p, '<', have);
			size_t n = e ? (size_t)(e - p) : have;
			if (!e && !x->eof) {   /* (cut where the reading was: not through a character or an entity) */
				char *amp = NULL;
				for (size_t k = 1; k <= 12 && k <= n; k++)
					if (p[n - k] == '&') {
						amp = p + n - k;
						break;
					}
				size_t m = amp ? (size_t)(amp - p) : n;
				while (m && !amp && m == n && ((unsigned char)p[m - 1] & 0x80))
					m--, n--;
				n = m;
				if (!n) {
					if (!fill(x))
						n = x->len - x->pos;
					else
						continue;
				}
				p = x->buf + x->pos;
			}
			x->pos += n;
			x->text = p, x->ntext = unescape(p, n);
			return XML_TEXT;
		}
		if (have >= 4 && !memcmp(p, "<!--", 4)) {
			size_t n = find_end(x, 4, "-->");
			if (!n)
				return XML_BAD;
			x->pos += n;
		} else if (have >= 9 && !memcmp(p, "<![CDATA[", 9)) {
			size_t n = find_end(x, 9, "]]>");
			if (!n)
				return XML_BAD;
			x->text = x->buf + x->pos + 9, x->ntext = n - 12;
			x->pos += n;
			return XML_TEXT;
		} else if (have >= 2 && (p[1] == '?' || p[1] == '!')) {
			int dtd = p[1] == '!';
			size_t n = find_end(x, 2, ">");
			if (!n || dtd)   /* (a DTD: no document of ours has one) */
				return XML_BAD;
			x->pos += n;
		} else
			return tag(x);
	}
}

const char *xml_attr(const Xml *x, const char *k)
{
	for (int i = 0; i < x->nat; i++)
		if (!strcmp(x->at[i].k, k))
			return x->at[i].v;
	return NULL;
}
