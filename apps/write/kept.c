/* What Write keeps of a Word file as it came (kept.h). */
#include "../../common/i18n.h"
#include "../show/art.h"
#include "../works/plotfile.h"
#include "lay.h"
#include "kept.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define MC "http://schemas.openxmlformats.org/markup-compatibility/2006"
enum { MOST_PARTS = 200, MOST_LINKS = 900 };
#define MOST_BYTES ((size_t)200 << 20)

static char *own(const char *s)
{
	char *t = strdup(s);
	if (!t)
		abort();
	return t;
}

/* ---------- names ---------- */

void names_seen(Names *n, const Xml *x)
{
	for (int i = 0; i < x->nat; i++) {
		const char *k = x->at[i].k;
		if (*k == 'm' && !strcmp(k, "mc:Ignorable")) {
			size_t l = strlen(n->pass);
			if (!strstr(n->pass, x->at[i].v) && l + strlen(x->at[i].v) + 2 < sizeof n->pass)
				snprintf(n->pass + l, sizeof n->pass - l, " %s", x->at[i].v);
		}
		if (*k != 'x' || strncmp(k, "xmlns", 5) || (k[5] && k[5] != ':'))
			continue;
		const char *pre = k[5] ? k + 6 : "";
		int j = 0;
		while (j < n->n && strcmp(n->ns[j].pre, pre))
			j++;
		if (strlen(pre) >= sizeof n->ns->pre || j >= 200)
			continue;
		if (j == n->n) {
			n->ns = grown(n->ns, (size_t)++n->n * sizeof *n->ns);
			memset(&n->ns[j], 0, sizeof *n->ns), strcpy(n->ns[j].pre, pre);
		} else if (!strcmp(n->ns[j].uri, x->at[i].v))
			continue;
		free(n->ns[j].uri), n->ns[j].uri = own(x->at[i].v);
	}
}

void names_free(Names *n)
{
	for (int i = 0; i < n->n; i++)
		free(n->ns[i].uri);
	free(n->ns), *n = (Names){0};
}

static const char *name_of(const Names *n, const char *pre)
{
	for (int i = 0; i < n->n; i++)
		if (!strcmp(n->ns[i].pre, pre))
			return n->ns[i].uri;
	return NULL;
}

static int passed_over(const Names *n, const char *pre)
{
	size_t l = strlen(pre);
	for (const char *p = n->pass; l && (p = strstr(p, pre)); p += l)
		if ((p == n->pass || p[-1] == ' ') && (!p[l] || p[l] == ' '))
			return 1;
	return 0;
}

/* ---------- one ---------- */

Kept *kept_new(int what)
{
	Kept *k = calloc(1, sizeof *k);
	if (!k)
		abort();
	k->ref = 1, k->what = what;
	return k;
}

static void links_free(KeptLink *l, int n)
{
	for (int i = 0; i < n; i++)
		free(l[i].id), free(l[i].kind), free(l[i].to);
	free(l);
}

void kept_drop(Kept *k)
{
	if (!k || --k->ref > 0)
		return;
	for (int i = 0; i < k->npart; i++)
		free(k->part[i].type), free(k->part[i].data), links_free(k->part[i].link, k->part[i].nlink);
	for (int i = 0; i < k->ns; i++)
		free(k->s[i].s.path), free(k->s[i].s.alt), free(k->s[i].t);
	if (k->plot)
		plot_free(k->plot), free(k->plot);
	links_free(k->link, k->nlink);
	free(k->xml.p), free(k->part), free(k->say), free(k->s), free(k);
}

int kept_put(Doc *d, Kept *k)
{
	if (d->nkept >= 65000) {
		kept_drop(k);
		return 0;
	}
	d->kept = grown(d->kept, (size_t)(d->nkept + 1) * sizeof *d->kept);
	d->kept[d->nkept++] = k;
	return d->nkept;
}

/* ---------- its XML ---------- */

static void escaped(Buf *b, const char *s, size_t n, int attr)
{
	for (size_t i = 0; i < n; i++) {
		const char c = s[i], *t = c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '"' && attr ? "&quot;" : c == '\n' && attr ? "&#10;" : c == '\t' && attr ? "&#9;" : c == '\r' ? "&#13;" : NULL;
		if (t)
			buf_put(b, t);
		else if ((unsigned char)c >= ' ' || c == '\n' || c == '\t')   /* (no other has a place in XML) */
			buf_add(b, &c, 1);
	}
}

typedef struct { char pre[24]; int rel, deep; } Said;     /* (a name said within it: how deep; rel: it's the relations') */
typedef struct { Kept *k; const Names *in; Said *said; int nsaid; char (*from)[24]; int nfrom, deep, bad; } Copy;

static int is_rel(const char *uri) { return uri && !strcmp(uri, REL); }

/* a tag's or an attribute's prefix: said within, or taken from where it is. 1: it's the relations' */
static int prefix(Copy *c, const char *name)
{
	const char *colon = strchr(name, ':');
	size_t l = colon ? (size_t)(colon - name) : 0;
	char pre[24];
	if (l >= sizeof pre) {
		c->bad = 1;
		return 0;
	}
	memcpy(pre, name, l), pre[l] = 0;
	if (!strcmp(pre, "xml"))
		return 0;
	for (int i = c->nsaid - 1; i >= 0; i--)
		if (!strcmp(c->said[i].pre, pre))
			return c->said[i].rel;
	const char *uri = name_of(c->in, pre);
	if (!uri) {
		c->bad |= colon != NULL;
		return 0;
	}
	for (int i = 0; i < c->nfrom; i++)
		if (!strcmp(c->from[i], pre))
			return is_rel(uri);
	c->from = grown(c->from, (size_t)(c->nfrom + 1) * sizeof *c->from), strcpy(c->from[c->nfrom++], pre);
	return is_rel(uri);
}

static int link_named(Kept *k, const char *id)
{
	for (int i = 0; i < k->nlink; i++)
		if (!strcmp(k->link[i].id, id))
			return i;
	k->link = grown(k->link, (size_t)(k->nlink + 1) * sizeof *k->link);
	k->link[k->nlink] = (KeptLink){.id = own(id), .part = -1};
	return k->nlink++;
}

static size_t tag_out(Copy *c, const Xml *x)   /* (where its name ends) */
{
	Buf *b = &c->k->xml;
	c->deep++;
	for (int i = 0; i < x->nat; i++) {
		const char *k = x->at[i].k;
		if (strncmp(k, "xmlns", 5) || (k[5] && k[5] != ':'))
			continue;
		c->said = grown(c->said, (size_t)(c->nsaid + 1) * sizeof *c->said);
		Said *s = &c->said[c->nsaid++];
		c->bad |= k[5] && strlen(k + 6) >= sizeof s->pre;
		snprintf(s->pre, sizeof s->pre, "%s", k[5] ? k + 6 : ""), s->deep = c->deep, s->rel = is_rel(x->at[i].v);
	}
	(void)prefix(c, x->name);
	buf_add(b, "<", 1), buf_put(b, x->name);
	size_t at = b->n;
	c->bad |= x->nat == XML_ATTRS;   /* (there may have been more) */
	for (int i = 0; i < x->nat; i++) {
		const char *k = x->at[i].k, *v = x->at[i].v;
		int rel = strncmp(k, "xmlns", 5) && strchr(k, ':') ? prefix(c, k) : 0;
		buf_add(b, " ", 1), buf_put(b, k), buf_put(b, "=\"");
		if (rel && *v && c->k->nlink < MOST_LINKS)
			buf_putf(b, "%c%03d", KEPT_MARK, link_named(c->k, v));
		else
			c->bad |= rel && *v, escaped(b, v, strlen(v), 1);
		buf_add(b, "\"", 1);
	}
	buf_add(b, ">", 1);
	return at;
}

int kept_xml(Kept *k, Xml *x, const Names *in)
{
	Copy c = {.k = k, .in = in};
	Buf names = {0}, pass = {0};
	size_t at = tag_out(&c, x);
	int e = 0;
	while (c.deep > 0 && (e = xml_next(x)) > 0)
		if (k->xml.n > MOST_BYTES)
			c.bad = 1, c.deep += e == XML_START ? 1 : e == XML_END ? -1 : 0;
		else if (e == XML_START)
			(void)tag_out(&c, x);
		else if (e == XML_TEXT)
			escaped(&k->xml, x->text, x->ntext, 0);
		else {
			buf_put(&k->xml, "</"), buf_put(&k->xml, x->name), buf_add(&k->xml, ">", 1);
			while (c.nsaid && c.said[c.nsaid - 1].deep == c.deep)
				c.nsaid--;
			c.deep--;
		}
	c.bad |= c.deep > 0 || !utf8_is(k->xml.p, k->xml.n);
	/* (the names it has from where it was, said on it) */
	int mc = 0;
	for (int i = 0; i < c.nfrom; i++) {
		const char *uri = name_of(in, c.from[i]);
		buf_put(&names, *c.from[i] ? " xmlns:" : " xmlns"), buf_put(&names, c.from[i]), buf_put(&names, "=\""), escaped(&names, uri, strlen(uri), 1), buf_add(&names, "\"", 1);
		mc |= !strcmp(c.from[i], "mc");
		if (passed_over(in, c.from[i]))
			buf_put(&pass, pass.n ? " " : ""), buf_put(&pass, c.from[i]);
	}
	if (pass.n && !strstr(buf_str(&k->xml), "mc:Ignorable"))
		buf_putf(&names, "%s mc:Ignorable=\"%s\"", mc ? "" : " xmlns:mc=\"" MC "\"", pass.p);
	buf_room(&k->xml, names.n);
	memmove(k->xml.p + at + names.n, k->xml.p + at, k->xml.n - at + 1);
	if (names.n)
		memcpy(k->xml.p + at, names.p, names.n);
	k->xml.n += names.n;
	free(names.p), free(pass.p), free(c.said), free(c.from);
	return c.bad ? -1 : 0;
}

/* (from the memory it's in, its marks and all: names of relations are looked at nowhere) */
typedef struct { const char *p; size_t n; } Mem;
static size_t mem_read(void *arg, char *buf, size_t n)
{
	Mem *m = arg;
	n = n < m->n ? n : m->n;
	memcpy(buf, m->p, n), m->p += n, m->n -= n;
	return n;
}

Node *kept_tree(const void *xml, size_t n, int (*take)(void *arg, Xml *x), void *arg)
{
	Mem m = {xml, n};
	Xml x;
	Node *t = NULL;
	int k;
	if (!n || xml_open(&x, mem_read, &m))
		return NULL;
	while ((k = xml_next(&x)) > 0 && k != XML_START)
		;
	if (k == XML_START)
		t = tree_from(&x, take, arg);
	xml_close(&x);
	return t;
}

/* ---------- the parts it leads to ---------- */

typedef struct { Kept *k; const Zip *z; Node *types; char **seen; size_t bytes; int bad; } Parts;

static const char *type_of(const Parts *in, const char *part)   /* (what [Content_Types].xml says it is) */
{
	const char *ext = strrchr(part, '.'), *usual = "application/octet-stream";
	for (const Node *n = in->types ? in->types->kid : NULL; n; n = n->next) {
		const char *p = at(n, "PartName"), *e = at(n, "Extension"), *t = at(n, "ContentType");
		if (t && p && !strcasecmp(p + (*p == '/'), part))
			return t;
		if (t && e && ext && !strcasecmp(e, ext + 1))
			usual = t;
	}
	return usual;
}

static void leads(const char *from, const char *to, char *out, size_t n)   /* (what a part's relation is to: the whole of its name) */
{
	const char *s = strrchr(from, '/');
	size_t l = *to == '/' || !s ? 0 : (size_t)(s - from);
	l = l < n ? l : n - 1, memcpy(out, from, l), out[l] = 0;
	for (to += *to == '/'; *to;) {
		size_t w = strcspn(to, "/");
		if (w == 2 && !strncmp(to, "..", 2))
			*(strrchr(out, '/') ? strrchr(out, '/') : out) = 0, l = strlen(out);
		else if (w && !(w == 1 && *to == '.') && l + w + 2 < n)
			l += (size_t)snprintf(out + l, n - l, "%s%.*s", l ? "/" : "", (int)w, to);
		to += w + (to[w] == '/');
	}
}

static int part_kept(Parts *in, const char *name)   /* (its number; -1) */
{
	Kept *k = in->k;
	for (int i = 0; i < k->npart; i++)
		if (!strcmp(in->seen[i], name))
			return i;
	size_t n = 0;
	uint8_t *data = k->npart < MOST_PARTS && in->bytes < MOST_BYTES ? zip_whole(in->z, name, &n) : NULL;
	if (!data) {
		in->bad = 1;
		return -1;
	}
	const int me = k->npart++;
	const char *file = strrchr(name, '/') ? strrchr(name, '/') + 1 : name, *ext = strrchr(file, '.');
	k->part = grown(k->part, (size_t)k->npart * sizeof *k->part), in->seen = grown(in->seen, (size_t)k->npart * sizeof *in->seen);
	KeptPart *p = &k->part[me];
	*p = (KeptPart){.type = own(type_of(in, name)), .data = data, .n = n}, in->seen[me] = own(name), in->bytes += n;
	for (size_t i = 0; ext && ext[i + 1] && i + 1 < sizeof p->ext; i++)
		p->ext[i] = isalnum((unsigned char)ext[i + 1]) ? ext[i + 1] : 'x';
	char r[600], to[500];
	snprintf(r, sizeof r, "%.*s_rels/%s.rels", (int)(file - name), name, file);
	Node *rels = tree_read(in->z, r);
	for (const Node *n1 = rels ? rels->kid : NULL; n1; n1 = n1->next) {
		const char *id = at(n1, "Id"), *kind = at(n1, "Type"), *t = at(n1, "Target"), *mode = at(n1, "TargetMode");
		if (!id || !kind || !t || !utf8_is(id, strlen(id)) || !utf8_is(kind, strlen(kind)) || !utf8_is(t, strlen(t)))
			continue;
		int out = mode && !strcmp(mode, "External"), one = -1;
		if (!out) {
			leads(name, t, to, sizeof to);
			if ((one = part_kept(in, to)) < 0)
				continue;
		}
		p = &k->part[me];   /* (there may be more of them now) */
		p->link = grown(p->link, (size_t)(p->nlink + 1) * sizeof *p->link);
		p->link[p->nlink++] = (KeptLink){own(id), own(kind), own(out ? t : ""), one};
	}
	tree_free(rels);
	return me;
}

static int ends(const char *s, const char *with)
{
	size_t l = strlen(s), w = strlen(with);
	return l >= w && !strcmp(s + l - w, with);
}

int kept_parts(Kept *k, const Zip *z, KeptRel rel, void *arg)
{
	Parts in = {.k = k, .z = z, .types = k->nlink ? tree_read(z, "[Content_Types].xml") : NULL};
	for (int i = 0; i < k->nlink; i++) {   /* (there may be more as it goes) */
		const char *kind = NULL;
		int out = 0;
		const char *to = rel(arg, k->link[i].id, &kind, &out);
		if (!to || !kind || !*kind || !utf8_is(to, strlen(to)) || !utf8_is(kind, strlen(kind))) {
			in.bad = 1;
			break;
		}
		k->link[i].kind = own(kind), k->link[i].to = own(out ? to : "");
		if (out)
			continue;
		char name[500];
		leads("", to, name, sizeof name);
		int p = k->link[i].part = part_kept(&in, name);
		/* (a diagram's data says by which of the document's relations it's drawn) */
		static const char says[] = "relId=\"";
		char *a = p >= 0 && ends(kind, "/diagramData") ? memmem(k->part[p].data, k->part[p].n, says, sizeof says - 1) : NULL, *e;
		if (!a)
			continue;
		a += sizeof says - 1, e = memchr(a, '"', (size_t)((char *)k->part[p].data + k->part[p].n - a));
		char id[64];
		if (!e || e == a || (size_t)(e - a) >= sizeof id)
			continue;
		memcpy(id, a, (size_t)(e - a)), id[e - a] = 0;
		if (!rel(arg, id, &kind, &out) || k->nlink >= MOST_LINKS)
			continue;
		k->part[p].at = (size_t)(a - (char *)k->part[p].data), k->part[p].len = (size_t)(e - a), k->part[p].own = link_named(k, id) + 1;
	}
	for (int i = 0; i < k->npart; i++)
		free(in.seen[i]);
	free(in.seen), tree_free(in.types);
	return in.bad ? -1 : 0;
}

const KeptPart *kept_part(const Kept *k, const char *kind)
{
	for (int i = 0; i < k->nlink; i++)
		if (k->link[i].kind && k->link[i].part >= 0 && ends(k->link[i].kind, kind))
			return &k->part[k->link[i].part];
	return NULL;
}

/* ---------- an equation, in a line ---------- */

/* small letters above or below, as Unicode has them; 0: one of them has none */
static int small_ones(const char *s, int up, char *out, size_t n)
{
	static const struct { const char *c, *up, *down; } k[] = {{"0", "⁰", "₀"}, {"1", "¹", "₁"}, {"2", "²", "₂"}, {"3", "³", "₃"}, {"4", "⁴", "₄"}, {"5", "⁵", "₅"}, {"6", "⁶", "₆"}, {"7", "⁷", "₇"}, {"8", "⁸", "₈"}, {"9", "⁹", "₉"},
		{"+", "⁺", "₊"}, {"-", "⁻", "₋"}, {"−", "⁻", "₋"}, {"=", "⁼", "₌"}, {"(", "⁽", "₍"}, {")", "⁾", "₎"}, {"n", "ⁿ", "ₙ"}, {"i", "ⁱ", "ᵢ"}, {"a", "ᵃ", "ₐ"}, {"b", "ᵇ", ""}, {"c", "ᶜ", ""}, {"d", "ᵈ", ""}, {"e", "ᵉ", "ₑ"}, {"j", "ʲ", "ⱼ"}, {"k", "ᵏ", "ₖ"},
		{"m", "ᵐ", "ₘ"}, {"o", "ᵒ", "ₒ"}, {"p", "ᵖ", "ₚ"}, {"r", "ʳ", "ᵣ"}, {"s", "ˢ", "ₛ"}, {"t", "ᵗ", "ₜ"}, {"u", "ᵘ", "ᵤ"}, {"v", "ᵛ", "ᵥ"}, {"x", "ˣ", "ₓ"}, {"y", "ʸ", ""}, {" ", " ", " "}};
	size_t at = 0;
	*out = 0;
	while (*s) {
		int len, found = 0;
		(void)utf8_get(s, (int)strlen(s), &len);
		for (size_t i = 0; i < sizeof k / sizeof *k && !found; i++) {
			const char *t = up ? k[i].up : k[i].down;
			if (strlen(k[i].c) == (size_t)len && !strncmp(k[i].c, s, (size_t)len) && *t && at + strlen(t) < n)
				at += (size_t)snprintf(out + at, n - at, "%s", t), found = 1;
		}
		if (!found)
			return 0;
		s += len;
	}
	return at > 0;
}

static int alone(const char *s)   /* (it needs nothing round it: a number, a name, or something in brackets already) */
{
	int deep = 0, plain = 1;
	size_t n = strlen(s);
	for (size_t i = 0; i < n; i++) {   /* (signs begin with 0xc2 or 0xe2: ±, −, √, ≤; but so do small letters, above and below) */
		const unsigned char c = (unsigned char)s[i], next = (unsigned char)s[i + 1];
		plain &= isalnum(c) || c == '.' || c == ',' || (c & 0xc0) == 0x80 || (c >= 0xc3 && c != 0xe2) || (c == 0xc2 && (next == 0xb2 || next == 0xb3 || next == 0xb9)) || (c == 0xe2 && (next == 0x81 || next == 0x82));
	}
	if (plain)
		return 1;
	if (!n || *s != '(' || s[n - 1] != ')')
		return 0;
	for (size_t i = 0; i < n; i++) {
		deep += s[i] == '(' ? 1 : s[i] == ')' ? -1 : 0;
		if (!deep && i + 1 < n)
			return 0;
	}
	return 1;
}

static void sum_in(Buf *b, const Node *n, int deep);

static char *part_said(const Node *n, int deep)
{
	Buf t = {0};
	if (n)
		sum_in(&t, n, deep + 1);
	buf_add(&t, "", 0);
	return t.p;
}

static void held(Buf *b, const Node *n, int deep)   /* (what's in it, in brackets unless it stands alone) */
{
	char *t = part_said(n, deep);
	buf_put(b, alone(t) ? "" : "("), buf_put(b, t), buf_put(b, alone(t) ? "" : ")");
	free(t);
}

static void raised(Buf *b, const Node *n, int up, int deep)
{
	char *t = part_said(n, deep), s[200];
	if (small_ones(t, up, s, sizeof s))
		buf_put(b, s);
	else if (*t)
		buf_put(b, up ? "^" : "_"), buf_put(b, alone(t) ? "" : "("), buf_put(b, t), buf_put(b, alone(t) ? "" : ")");
	free(t);
}

static const char *sign(const Node *n, const char *path, const char *usual)   /* (a character that's said: its own, or the usual) */
{
	const char *v = at(kid_at(n, path), "val");
	return v ? v : usual;
}

static int off(const Node *n, const char *path)   /* (it's said that it isn't seen) */
{
	const Node *k = kid_at(n, path);
	const char *v = at(k, "val");
	return k && (!v || (strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "off")));
}

static void one_said(Buf *b, const Node *n, int deep)
{
	const Node *e = kid(n, "e"), *sup = kid(n, "sup"), *sub = kid(n, "sub");
	int i = 0;
	if (is(n, "t")) {
		for (const Node *t = n->kid; t; t = t->next)
			buf_put(b, t->text ? t->text : "");
	} else if (is(n, "f")) {
		const char *kind = at(kid_at(n, "fPr/type"), "val");
		held(b, kid(n, "num"), deep), buf_put(b, kind && !strcmp(kind, "noBar") ? "¦" : "/"), held(b, kid(n, "den"), deep);
	} else if (is(n, "rad")) {
		char *g = off(n, "radPr/degHide") ? NULL : part_said(kid(n, "deg"), deep), s[60];
		if (g && *g && strcmp(g, "2") && small_ones(g, 1, s, sizeof s))
			buf_put(b, s);
		buf_put(b, "√"), held(b, e, deep), free(g);
	} else if (is(n, "sSup") || is(n, "sSub") || is(n, "sSubSup"))
		held(b, e, deep), sub ? raised(b, sub, 0, deep) : (void)0, sup ? raised(b, sup, 1, deep) : (void)0;
	else if (is(n, "sPre"))
		raised(b, sub, 0, deep), raised(b, sup, 1, deep), held(b, e, deep);
	else if (is(n, "nary")) {
		buf_put(b, sign(n, "naryPr/chr", "∫"));
		if (!off(n, "naryPr/subHide"))
			raised(b, sub, 0, deep);
		if (!off(n, "naryPr/supHide"))
			raised(b, sup, 1, deep);
		buf_put(b, " "), sum_in(b, e, deep + 1);
	} else if (is(n, "d")) {
		buf_put(b, sign(n, "dPr/begChr", "("));
		for (const Node *k = n->kid; k; k = k->next)
			if (is(k, "e"))
				buf_put(b, i++ ? sign(n, "dPr/sepChr", "|") : ""), sum_in(b, k, deep + 1);
		buf_put(b, sign(n, "dPr/endChr", ")"));
	} else if (is(n, "func"))
		sum_in(b, kid(n, "fName"), deep + 1), buf_put(b, " "), sum_in(b, e, deep + 1);
	else if (is(n, "limLow") || is(n, "limUpp"))
		sum_in(b, e, deep + 1), raised(b, kid(n, "lim"), is(n, "limUpp"), deep);
	else if (is(n, "acc")) {
		const char *over = sign(n, "accPr/chr", "\xcc\x82");   /* (an arrow over it, beside it: fonts for text hardly have the other) */
		sum_in(b, e, deep + 1), buf_put(b, !strncmp(over, "\xe2\x83", 2) ? "→" : over);
	} else if (is(n, "bar")) {
		sum_in(b, e, deep + 1), buf_put(b, "\xcc\x85");
	} else if (is(n, "m") || is(n, "eqArr")) {   /* (a row after another) */
		buf_put(b, is(n, "m") ? "[" : "");
		for (const Node *r = n->kid; r; r = r->next) {
			if (is(r, "e"))
				buf_put(b, i++ ? "; " : ""), sum_in(b, r, deep + 1);
			else if (is(r, "mr")) {
				int c = 0;
				buf_put(b, i++ ? "; " : "");
				for (const Node *k = r->kid; k; k = k->next)
					if (is(k, "e"))
						buf_put(b, c++ ? "  " : ""), sum_in(b, k, deep + 1);
			}
		}
		buf_put(b, is(n, "m") ? "]" : "");
	} else if (is(n, "oMath")) {
		buf_put(b, b->n ? "   " : ""), sum_in(b, n, deep + 1);
	} else if (!(n->name && (ends(n->name, "Pr") || is(n, "del") || is(n, "moveFrom"))))   /* (a run, a box, what's put in: what it has) */
		sum_in(b, n, deep + 1);
}

static void sum_in(Buf *b, const Node *n, int deep)
{
	for (const Node *k = n && deep < 60 ? n->kid : NULL; k; k = k->next)
		if (k->name && b->n < 4000)
			one_said(b, k, deep);
}

char *sum_said(const Node *n)
{
	Buf b = {0};
	sum_in(&b, n, 0);
	for (char *p = b.p; p && *p; p++)
		*p = *p == '\n' || *p == '\t' || *p == '\r' ? ' ' : *p;
	if (!b.n)
		buf_put(&b, "□");
	return b.p;
}

/* ---------- drawn ---------- */

static void words_draw(Paper *p, const KeptShape *s, const char *font)   /* (in the middle of its place, as many lines as it takes; smaller when they don't fit) */
{
	Face *f = face_of(font, 0, 0);
	double size = s->size, high = 0;
	for (int pass = 0; pass < 2; pass++) {
		double y = s->y + (s->h - high) / 2;
		for (double less = 1; !pass; less *= 0.9) {   /* (how tall, and so what size) */
			high = 0;
			for (const char *t = s->t; *t;) {
				int len = (int)strcspn(t, "\n"), at = 0;
				do {
					int n = face_fit(f, size, t + at, len - at, s->w > 4 ? s->w : 4);
					at += n > 0 ? n : len - at, high += face_line(f, size);
				} while (at < len);
				t += len + (t[len] == '\n');
			}
			if (high <= s->h || size < 5)
				break;
			size *= 0.9;
			(void)less;
		}
		for (const char *t = s->t; *t && pass;) {
			int len = (int)strcspn(t, "\n"), at = 0;
			do {
				int n = face_fit(f, size, t + at, len - at, s->w > 4 ? s->w : 4), e;
				n = n > 0 ? n : len - at;
				for (e = n; e > 0 && t[at + e - 1] == ' '; e--)
					;
				paper_text(p, f, size, s->x + (s->w - face_width(f, size, t + at, e)) / 2, y + face_ascent(f, size), rgb_of(s->c), t + at, e);
				at += n, y += face_line(f, size);
			} while (at < len);
			t += len + (t[len] == '\n');
		}
	}
}

void kept_draw(Paper *p, Doc *d, const Kept *k, double w, double h)
{
	if (k->plot) {
		plot_draw(p, k->plot, 0, 0, w, h, 1);
		return;
	}
	if (k->ns && k->w > 0 && k->h > 0) {
		double z = fmin(w / k->w, h / k->h);
		paper_push(p, (w - k->w * z) / 2, (h - k->h * z) / 2, z, 0, 0, 0);
		for (int i = 0; i < k->ns; i++) {
			const KeptShape *s = &k->s[i];
			paper_push(p, s->s.x, s->s.y, 1, s->s.turn, s->s.w, s->s.h), shape_paint(p, d, &s->s), paper_pop(p);
			if (s->t && *s->t)
				words_draw(p, s, k->font);
		}
		paper_pop(p);
		return;
	}
	const char *t = k->what == KEPT_CHART ? _("Chart") : k->what == KEPT_DIAGRAM ? _("Diagram") : _("Object");
	const double xy[] = {0, 0, w, 0, w, h, 0, h};
	Face *f = face_of("Liberation Sans", 0, 0);
	paper_fill(p, 0, 0, w, h, (RGB){244, 244, 244}), paper_lines(p, xy, 4, 1, 0.75, (RGB){160, 160, 160});
	int n = face_fit(f, 10, t, (int)strlen(t), w);
	paper_text(p, f, 10, (w - face_width(f, 10, t, n)) / 2, (h + face_ascent(f, 10)) / 2, (RGB){96, 96, 96}, t, n);
}

/* ---------- into a file ---------- */

static int kept_there(const Doc *d, int text, uint8_t *used, int notes)
{
	int n = 0;
	for (int i = 0; d->nkept && i < d->text[text].n; i++) {
		const Para *p = &d->text[text].p[i];
		for (int r = 0; r < p->nrun; r++) {
			const Look *l = &d->look[p->run[r].look];
			const Drawn *w = l->drawn ? d->drawn[l->drawn - 1] : NULL;
			int one = l->kept ? l->kept : w ? w->kept : 0;
			if (one)
				used[one - 1] = 1, n++;
			if (w && w->text)
				n += kept_there(d, w->text, used, notes);
			if (notes && l->field == FIELD_NOTE && l->note && text == BODY)
				n += kept_there(d, d->note[l->note - 1].text, used, notes);
		}
	}
	return n;
}

int kept_here(const Doc *d, int text, uint8_t *used) { return kept_there(d, text, used, 0); }
int kept_in(const Doc *d, int text, uint8_t *used) { return kept_there(d, text, used, 1); }

unsigned kept_lost(const Doc *d)
{
	uint8_t *used = d->nkept ? calloc((size_t)d->nkept, 1) : NULL;
	unsigned lost = 0;
	for (int t = 0; used && t < TEXTS; t++)
		(void)(margin_there(d, t) ? kept_in(d, t, used) : 0);
	for (int i = 0; used && i < d->nkept; i++)
		lost |= !used[i] ? 0 : d->kept[i]->what == KEPT_OBJECT ? LOST_OBJECTS : LOST_SHAPES;
	free(used);
	return lost;
}

static void part_name(char *t, size_t n, const Kept *k, int number, int part)
{
	snprintf(t, n, "%d-%d%s%s", number, part + 1, *k->part[part].ext ? "." : "", k->part[part].ext);
}

void kept_out(ZipOut *z, const Doc *d, int number)
{
	const Kept *k = d->kept[number - 1];
	const char *p = k->xml.p, *e = p + k->xml.n, *m;
	for (; p && (m = memchr(p, KEPT_MARK, (size_t)(e - p))); p = m + 4)
		zip_write(z, p, (size_t)(m - p)), zip_printf(z, "k%d_%d", number, atoi((char[4]){m[1], m[2], m[3], 0}));
	if (p)
		zip_write(z, p, (size_t)(e - p));
}

static void link_out(ZipOut *z, const Kept *k, int number, const KeptLink *l, const char *id, const char *dir)
{
	char t[40];
	zip_put(z, "<Relationship"), zip_attr(z, "Id", id), zip_attr(z, "Type", l->kind);
	if (l->part < 0)
		zip_attr(z, "Target", l->to), zip_put(z, " TargetMode=\"External\"/>");
	else
		part_name(t, sizeof t, k, number, l->part), zip_printf(z, " Target=\"%s%s\"/>", dir, t);
}

void kept_types_out(ZipOut *z, const Doc *d, const uint8_t *used)
{
	char t[40];
	for (int i = 0; i < d->nkept; i++)
		for (int p = 0; used[i] && p < d->kept[i]->npart; p++)
			part_name(t, sizeof t, d->kept[i], i + 1, p), zip_printf(z, "<Override PartName=\"/word/kept/%s\"", t), zip_attr(z, "ContentType", d->kept[i]->part[p].type), zip_put(z, "/>");
}

void kept_rels_out(ZipOut *z, const Doc *d, const uint8_t *used)
{
	char id[40];
	for (int i = 0; i < d->nkept; i++)
		for (int k = 0; used[i] && k < d->kept[i]->nlink; k++)
			snprintf(id, sizeof id, "k%d_%d", i + 1, k), link_out(z, d->kept[i], i + 1, &d->kept[i]->link[k], id, "kept/");
}

void kept_parts_out(ZipOut *z, const Doc *d, const uint8_t *used)
{
	char t[40], name[80];
	for (int i = 0; i < d->nkept; i++)
		for (int j = 0; used[i] && j < d->kept[i]->npart; j++) {
			const KeptPart *p = &d->kept[i]->part[j];
			part_name(t, sizeof t, d->kept[i], i + 1, j);
			snprintf(name, sizeof name, "word/kept/%s", t), zip_begin(z, name, 1);
			if (p->own)
				zip_write(z, p->data, p->at), zip_printf(z, "k%d_%d", i + 1, p->own - 1), zip_write(z, p->data + p->at + p->len, p->n - p->at - p->len);
			else
				zip_write(z, p->data, p->n);
			if (!p->nlink)
				continue;
			snprintf(name, sizeof name, "word/kept/_rels/%s.rels", t), zip_begin(z, name, 1);
			zip_put(z, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
			for (int l = 0; l < p->nlink; l++)   /* (by the names it has for them itself) */
				link_out(z, d->kept[i], i + 1, &p->link[l], p->link[l].id, "");
			zip_put(z, "</Relationships>");
		}
}
