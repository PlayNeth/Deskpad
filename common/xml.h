/* XML read a piece at a time (a start tag, an end tag, some text), straight from the zip: no tree is made of it. */
#ifndef DESKPAD_XML_H
#define DESKPAD_XML_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { XML_BAD = -1, XML_DONE, XML_START, XML_END, XML_TEXT };
#define XML_ATTRS 48
typedef struct {
	size_t (*read)(void *arg, char *buf, size_t n);
	void *arg;
	char *buf;
	size_t cap, pos, len;
	int eof, closing, open;     /* (open: how many elements we're in) */
	char *name;                 /* (a tag's, with its prefix) */
	struct { char *k, *v; } at[XML_ATTRS];
	int nat;
	char *text;                 /* (XML_TEXT: ntext bytes; long text may come in several) */
	size_t ntext;
} Xml;

int xml_open(Xml *x, size_t (*read)(void *, char *, size_t), void *arg);
int xml_next(Xml *x);          /* (XML_BAD at the end too, when some of its elements are still open: it's been cut short) */
const char *xml_attr(const Xml *x, const char *k);   /* (NULL: not there) */
void xml_close(Xml *x);
typedef struct { const char *p; size_t n; } XmlMem;
size_t xml_from_mem(void *arg, char *buf, size_t n);     /* (for xml_open, when it's in memory: arg is an XmlMem, used up as it's read) */
uint32_t xml_color(const char *v, uint32_t other);       /* ("#rrggbb"; anything else, NULL too, is the other) */
static inline const char *xml_local(const char *name)   /* (a tag's or an attribute's, without its prefix) */
{
	const char *p = strchr(name, ':');
	return p ? p + 1 : name;
}
#endif
