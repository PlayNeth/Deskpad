/* NetworkManager connections' settings: read whole, changed, written back whole (nmconn.h). */
#define _GNU_SOURCE
#include "conn.h"
#include "util.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CONN_IFACE NM ".Settings.Connection"

/* ---------- values ---------- */

static int basic(char t)
{
	return t && strchr("ybnqiuxtdsogh", t) != NULL;
}

static void val_clear(NmVal *v)
{
	for (int i = 0; i < v->n; i++)
		val_clear(&v->kids[i]);
	free(v->kids);
	if ((v->type == 's' || v->type == 'o' || v->type == 'g') && v->x.s) {
		explicit_bzero(v->x.s, strlen(v->x.s));   /* (keys and passwords among them) */
		free(v->x.s);
	}
	free(v->sig);
	memset(v, 0, sizeof *v);
}

static NmVal *val_push(NmVal *v)
{
	NmVal *k = realloc(v->kids, sizeof *k * (size_t)(v->n + 1));
	if (!k)
		return NULL;
	v->kids = k;
	memset(&k[v->n], 0, sizeof *k);
	return &k[v->n++];
}

static int val_read(sd_bus_message *m, NmVal *v)
{
	char t;
	const char *contents;
	if (sd_bus_message_peek_type(m, &t, &contents) <= 0)
		return -1;
	v->type = t;
	if (basic(t)) {
		union { uint8_t y; int b; int16_t n; uint16_t q; int32_t i; uint32_t u; int64_t x; uint64_t t; double d;
		        const char *s; } r = {0};
		if (sd_bus_message_read_basic(m, t, &r) < 0)
			return -1;
		switch (t) {
		case 'y': v->x.u = r.y; break;
		case 'b': v->x.i = r.b; break;
		case 'n': v->x.i = r.n; break;
		case 'q': v->x.u = r.q; break;
		case 'i': case 'h': v->x.i = r.i; break;
		case 'u': v->x.u = r.u; break;
		case 'x': v->x.i = r.x; break;
		case 't': v->x.u = r.t; break;
		case 'd': v->x.d = r.d; break;
		default: v->x.s = strdup(r.s ? r.s : "");
		}
		return 0;
	}
	v->sig = strdup(contents ? contents : "");
	if (!v->sig)
		return -1;
	if (t == 'a' && contents && !strcmp(contents, "y")) {   /* (bytes: read at once) */
		const void *p;
		size_t len;
		if (sd_bus_message_read_array(m, 'y', &p, &len) < 0)
			return -1;
		for (size_t i = 0; i < len; i++) {
			NmVal *k = val_push(v);
			if (!k)
				return -1;
			k->type = 'y', k->x.u = ((const uint8_t *)p)[i];
		}
		return 0;
	}
	if (sd_bus_message_enter_container(m, t, contents) < 0)
		return -1;
	while (!sd_bus_message_at_end(m, 0)) {
		NmVal *k = val_push(v);
		if (!k || val_read(m, k) < 0)
			return -1;
	}
	return sd_bus_message_exit_container(m) < 0 ? -1 : 0;
}

static int val_write(sd_bus_message *m, const NmVal *v)
{
	if (basic(v->type)) {
		union { uint8_t y; int b; int16_t n; uint16_t q; int32_t i; uint32_t u; int64_t x; uint64_t t; double d; } r;
		switch (v->type) {
		case 'y': r.y = (uint8_t)v->x.u; break;
		case 'b': r.b = v->x.i != 0; break;
		case 'n': r.n = (int16_t)v->x.i; break;
		case 'q': r.q = (uint16_t)v->x.u; break;
		case 'i': case 'h': r.i = (int32_t)v->x.i; break;
		case 'u': r.u = (uint32_t)v->x.u; break;
		case 'x': r.x = v->x.i; break;
		case 't': r.t = v->x.u; break;
		case 'd': r.d = v->x.d; break;
		default: return sd_bus_message_append_basic(m, v->type, v->x.s ? v->x.s : "");
		}
		return sd_bus_message_append_basic(m, v->type, &r);
	}
	if (v->type == 'a' && !strcmp(v->sig, "y")) {
		uint8_t *b = malloc((size_t)v->n + 1);
		if (!b)
			return -1;
		for (int i = 0; i < v->n; i++)
			b[i] = (uint8_t)v->kids[i].x.u;
		int r = sd_bus_message_append_array(m, 'y', b, (size_t)v->n);
		free(b);
		return r;
	}
	int r = sd_bus_message_open_container(m, v->type, v->sig);
	for (int i = 0; r >= 0 && i < v->n; i++)
		r = val_write(m, &v->kids[i]);
	return r < 0 ? r : sd_bus_message_close_container(m);
}

/* value builders */
static void mk_basic(NmVal *v, char type)
{
	memset(v, 0, sizeof *v);
	v->type = type;
}

static void mk_str(NmVal *v, const char *s)
{
	mk_basic(v, 's');
	v->x.s = strdup(s ? s : "");
}

static void mk_container(NmVal *v, char type, const char *sig)
{
	memset(v, 0, sizeof *v);
	v->type = type;
	v->sig = strdup(sig);
}

/* a dict entry {s: v(value)} added to an a{sv}; the variant's value is returned for filling in */
static NmVal *dict_add(NmVal *dict, const char *key, const char *vsig)
{
	NmVal *e = val_push(dict);
	if (!e)
		return NULL;
	mk_container(e, 'e', "sv");
	NmVal *k = val_push(e), *var;
	if (!k)
		return NULL;
	mk_str(k, key);
	if (!(var = val_push(e)))
		return NULL;
	mk_container(var, 'v', vsig);
	NmVal *in = val_push(var);
	if (in)
		memset(in, 0, sizeof *in);
	return in;
}

/* ---------- the tree: sections and keys ---------- */

static NmVal *section(const NmConn *c, const char *sec)
{
	for (int i = 0; i < c->root.n; i++) {
		NmVal *e = &c->root.kids[i];
		if (e->n == 2 && e->kids[0].x.s && !strcmp(e->kids[0].x.s, sec))
			return &e->kids[1];
	}
	return NULL;
}

static NmVal *section_make(NmConn *c, const char *sec)
{
	NmVal *s = section(c, sec);
	if (s)
		return s;
	NmVal *e = val_push(&c->root);
	if (!e)
		return NULL;
	mk_container(e, 'e', "sa{sv}");
	NmVal *k = val_push(e);
	if (!k)
		return NULL;
	mk_str(k, sec);
	if (!(s = val_push(e)))
		return NULL;
	mk_container(s, 'a', "{sv}");
	return s;
}

/* the dict entry of a key in a section */
static NmVal *entry(const NmConn *c, const char *sec, const char *key)
{
	NmVal *s = section(c, sec);
	for (int i = 0; s && i < s->n; i++) {
		NmVal *e = &s->kids[i];
		if (e->n == 2 && e->kids[0].x.s && !strcmp(e->kids[0].x.s, key))
			return e;
	}
	return NULL;
}

const NmVal *nmc_get(const NmConn *c, const char *sec, const char *key)
{
	NmVal *e = entry(c, sec, key);
	return e && e->kids[1].n == 1 ? &e->kids[1].kids[0] : NULL;
}

void nmc_unset(NmConn *c, const char *sec, const char *key)
{
	NmVal *s = section(c, sec);
	for (int i = 0; s && i < s->n; i++) {
		NmVal *e = &s->kids[i];
		if (e->n == 2 && e->kids[0].x.s && !strcmp(e->kids[0].x.s, key)) {
			val_clear(e);
			memmove(e, e + 1, sizeof *e * (size_t)(s->n - i - 1));
			s->n--;
			return;
		}
	}
}

void nmc_drop(NmConn *c, const char *sec)
{
	for (int i = 0; i < c->root.n; i++) {
		NmVal *e = &c->root.kids[i];
		if (e->n == 2 && e->kids[0].x.s && !strcmp(e->kids[0].x.s, sec)) {
			val_clear(e);
			memmove(e, e + 1, sizeof *e * (size_t)(c->root.n - i - 1));
			c->root.n--;
			return;
		}
	}
}

int nmc_has_section(const NmConn *c, const char *sec)
{
	return section(c, sec) != NULL;
}

/* a key's value replaced by a new, empty one of that signature (to fill in) */
static NmVal *put(NmConn *c, const char *sec, const char *key, const char *vsig)
{
	nmc_unset(c, sec, key);
	NmVal *s = section_make(c, sec);
	return s ? dict_add(s, key, vsig) : NULL;
}

/* ---------- reading ---------- */

const char *nmc_str(const NmConn *c, const char *sec, const char *key, const char *def)
{
	const NmVal *v = nmc_get(c, sec, key);
	return v && (v->type == 's' || v->type == 'o') && v->x.s ? v->x.s : def;
}

int64_t nmc_int(const NmConn *c, const char *sec, const char *key, int64_t def)
{
	const NmVal *v = nmc_get(c, sec, key);
	if (!v)
		return def;
	switch (v->type) {
	case 'y': case 'q': case 'u': case 't': return (int64_t)v->x.u;
	case 'b': case 'n': case 'i': case 'x': return v->x.i;
	}
	return def;
}

static int bytes_of(const NmVal *v, char *out, size_t n)
{
	size_t k = 0;
	for (int i = 0; v && i < v->n && k + 1 < n; i++)
		out[k++] = (char)v->kids[i].x.u;
	if (n)
		out[k] = 0;
	return (int)k;
}

int nmc_bytes(const NmConn *c, const char *sec, const char *key, char *out, size_t n)
{
	const NmVal *v = nmc_get(c, sec, key);
	if (!v || v->type != 'a' || strcmp(v->sig, "y")) {
		if (n)
			out[0] = 0;
		return -1;
	}
	return bytes_of(v, out, n);
}

int nmc_ssid(const NmConn *c, NmSsid *out)
{
	const NmVal *v = nmc_get(c, "802-11-wireless", "ssid");
	out->len = 0;
	for (int i = 0; v && v->type == 'a' && !strcmp(v->sig, "y") && i < v->n && i < 32; i++)
		out->b[out->len++] = (uint8_t)v->kids[i].x.u;
	return out->len ? 0 : -1;
}

void nm_shown(const void *p, size_t len, char *out, size_t n)
{
	const uint8_t *s = p;
	size_t k = 0;
	if (!n)
		return;
	for (size_t i = 0; i < len;) {
		uint8_t c = s[i];
		size_t l = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
		uint32_t u = l == 1 ? c : l == 2 ? c & 0x1fu : l == 3 ? c & 0x0fu : c & 0x07u;
		for (size_t j = 1; l && j < l; j++) {
			if (i + j >= len || (s[i + j] & 0xc0) != 0x80)
				l = 0;
			else
				u = u << 6 | (s[i + j] & 0x3fu);
		}
		/* (too long a form, a surrogate, past U+10FFFF; a control character, a line break or a direction mark) */
		if (l && ((l == 2 && u < 0x80) || (l == 3 && u < 0x800) || (l == 4 && u < 0x10000) ||
		          (u >= 0xd800 && u < 0xe000) || u > 0x10ffff || u < 0x20 || (u >= 0x7f && u < 0xa0) || u == 0x200e ||
		          u == 0x200f || (u >= 0x2028 && u <= 0x202e) || (u >= 0x2066 && u <= 0x2069)))
			l = 0;
		if (l) {
			if (k + l >= n)
				break;
			memcpy(out + k, s + i, l);
			k += l, i += l;
		} else {
			if (k + 4 >= n)
				break;
			snprintf(out + k, 5, "\\x%02x", c);
			k += 4, i++;
		}
	}
	out[k] = 0;
}

void nm_ssid_shown(const NmSsid *s, char *out, size_t n)
{
	nm_shown(s->b, (size_t)s->len, out, n);
}

int nmc_list(const NmConn *c, const char *sec, const char *key, char (*out)[256], int max)
{
	const NmVal *v = nmc_get(c, sec, key);
	int k = 0;
	if (!v || v->type != 'a')
		return 0;
	for (int i = 0; i < v->n && k < max; i++) {
		const NmVal *e = &v->kids[i];
		if (!strcmp(v->sig, "s") && e->x.s)
			snprintf(out[k++], 256, "%s", e->x.s);
		else if (!strcmp(v->sig, "u")) {   /* (IPv4, in network order) */
			struct in_addr a = {.s_addr = (uint32_t)e->x.u};
			inet_ntop(AF_INET, &a, out[k++], 256);
		} else if (!strcmp(v->sig, "ay") && e->n == 16) {
			unsigned char a[16];
			for (int j = 0; j < 16; j++)
				a[j] = (unsigned char)e->kids[j].x.u;
			inet_ntop(AF_INET6, a, out[k++], 256);
		}
	}
	return k;
}

/* a value as text, for the "key=value" dicts */
static void as_text(const NmVal *v, char *out, size_t n)
{
	out[0] = 0;
	if (v->type == 's' || v->type == 'o')
		snprintf(out, n, "%s", v->x.s ? v->x.s : "");
	else if (strchr("yqut", v->type))
		snprintf(out, n, "%llu", (unsigned long long)v->x.u);
	else if (strchr("bnixh", v->type))
		snprintf(out, n, "%lld", (long long)v->x.i);
	else if (v->type == 'a' && !strcmp(v->sig, "s")) {   /* (a list: joined with commas) */
		size_t k = 0;
		for (int i = 0; i < v->n && k < n; i++)
			k += (size_t)snprintf(out + k, n - k, "%s%s", i ? "," : "", v->kids[i].x.s ? v->kids[i].x.s : "");
	}
}

static void dict_text(const NmVal *d, char *out, size_t n)
{
	size_t len = 0;
	out[0] = 0;
	for (int j = 0; j < d->n; j++) {
		const NmVal *e = &d->kids[j];
		if (e->n != 2 || e->kids[1].n != 1 || len >= n)
			continue;
		char t[1024];
		as_text(&e->kids[1].kids[0], t, sizeof t);
		len += (size_t)snprintf(out + len, n - len, "%s%s=%s", len ? "\x1f" : "", e->kids[0].x.s, t);
		explicit_bzero(t, sizeof t);   /* (a preshared key among them) */
	}
}

int nmc_dicts(const NmConn *c, const char *sec, const char *key, char (*out)[1024], int max)
{
	const NmVal *v = nmc_get(c, sec, key);
	int k = 0;
	if (!v || v->type != 'a' || strcmp(v->sig, "a{sv}"))
		return 0;
	for (; k < v->n && k < max; k++)
		dict_text(&v->kids[k], out[k], sizeof out[k]);
	return k;
}

const char *nmc_dict_get(const char *dict, const char *key, char *out, size_t n)
{
	size_t kl = strlen(key);
	out[0] = 0;
	for (const char *p = dict; p && *p;) {
		const char *end = strchr(p, '\x1f');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		if (len > kl && !strncmp(p, key, kl) && p[kl] == '=') {
			snprintf(out, n, "%.*s", (int)(len - kl - 1), p + kl + 1);
			return out;
		}
		p = end ? end + 1 : NULL;
	}
	return NULL;
}

int nmc_map(const NmConn *c, const char *sec, const char *key, char (*out)[1024], int max)
{
	const NmVal *v = nmc_get(c, sec, key);
	int k = 0;
	if (!v || v->type != 'a' || strcmp(v->sig, "{ss}"))
		return 0;
	for (int i = 0; i < v->n && k < max; i++)
		if (v->kids[i].n == 2)
			snprintf(out[k++], 1024, "%s=%s", v->kids[i].kids[0].x.s, v->kids[i].kids[1].x.s);
	return k;
}

const char *nmc_type(const NmConn *c)
{
	return nmc_str(c, "connection", "type", "");
}

/* ---------- writing ---------- */

void nmc_set_str(NmConn *c, const char *sec, const char *key, const char *s)
{
	NmVal *v = put(c, sec, key, "s");
	if (v)
		mk_str(v, s);
}

static void set_num(NmConn *c, const char *sec, const char *key, char type, int64_t n)
{
	char sig[2] = {type, 0};
	NmVal *v = put(c, sec, key, sig);
	if (v) {
		mk_basic(v, type);
		if (type == 'u' || type == 't')
			v->x.u = (uint64_t)n;
		else
			v->x.i = n;
	}
}

void nmc_set_u32(NmConn *c, const char *sec, const char *key, uint32_t n)
{
	set_num(c, sec, key, 'u', n);
}

void nmc_set_i32(NmConn *c, const char *sec, const char *key, int32_t n)
{
	set_num(c, sec, key, 'i', n);
}

void nmc_set_i64(NmConn *c, const char *sec, const char *key, int64_t n)
{
	set_num(c, sec, key, 'x', n);
}

void nmc_set_bool(NmConn *c, const char *sec, const char *key, int b)
{
	set_num(c, sec, key, 'b', b != 0);
}

static void fill_bytes(NmVal *v, const void *p, size_t n)
{
	mk_container(v, 'a', "y");
	for (size_t i = 0; i < n; i++) {
		NmVal *k = val_push(v);
		if (!k)
			return;
		mk_basic(k, 'y');
		k->x.u = ((const uint8_t *)p)[i];
	}
}

void nmc_set_bytes(NmConn *c, const char *sec, const char *key, const void *p, size_t n)
{
	NmVal *v = put(c, sec, key, "ay");
	if (v)
		fill_bytes(v, p, n);
}

void nmc_set_strv(NmConn *c, const char *sec, const char *key, char (*items)[256], int n)
{
	NmVal *v = put(c, sec, key, "as");
	if (!v)
		return;
	mk_container(v, 'a', "s");
	for (int i = 0; i < n; i++) {
		NmVal *k = val_push(v);
		if (k)
			mk_str(k, items[i]);
	}
}

void nmc_set_path(NmConn *c, const char *sec, const char *key, const char *file)
{
	if (!file || !*file) {
		nmc_unset(c, sec, key);
		return;
	}
	char t[1100];   /* (a path, as NetworkManager wants it: file://, and a NUL at the end) */
	int n = snprintf(t, sizeof t, "file://%s", file);
	if (n > 0 && n < (int)sizeof t)
		nmc_set_bytes(c, sec, key, t, (size_t)n + 1);
}

/* a list written again from the items a person sees, the first LE_MAX of it: an item that was there already keeps all that came
   with it (a route's table, a server's name for DNS over TLS), and what wasn't shown stays after them. n -1: nothing in it,
   nor what wasn't shown */
typedef struct {
	/* it's this item. how 0: just as it is; 1: changed, but the same one (a route's gateway): fill makes it as the item is */
	int (*same)(const NmVal *v, const char *item, int how);
	int (*fill)(NmVal *v, const char *item);   /* v empty, or the one that's the same; 0: the item isn't one */
} Shape;

static void refill(NmVal *list, NmVal *old, const char *items, size_t len, int n, const Shape *sh)
{
	int from[LE_MAX], loose[LE_MAX] = {0}, used[LE_MAX] = {0}, shown = old->n < LE_MAX ? old->n : LE_MAX;
	n = n < LE_MAX ? n : LE_MAX;
	for (int i = 0; i < n; i++)
		from[i] = -1;
	for (int how = 0; how < 2; how++)
		for (int i = 0; i < n; i++)
			for (int k = 0; k < shown && from[i] < 0; k++)
				if (!used[k] && sh->same(&old->kids[k], items + (size_t)i * len, how))
					from[i] = k, used[k] = 1, loose[i] = how;
	for (int i = 0; i < n; i++) {
		NmVal *v = val_push(list);
		if (!v)
			return;
		if (from[i] >= 0) {
			*v = old->kids[from[i]];
			memset(&old->kids[from[i]], 0, sizeof *v);
		}
		if ((from[i] < 0 || loose[i]) && !sh->fill(v, items + (size_t)i * len)) {
			val_clear(v);
			list->n--;
		}
	}
	for (int k = shown; n >= 0 && k < old->n; k++) {
		NmVal *v = val_push(list);
		if (!v)
			return;
		*v = old->kids[k];
		memset(&old->kids[k], 0, sizeof *v);
	}
}

/* a key's list, emptied to be filled again: what was in it goes to old (nothing, when it wasn't such a list) */
static NmVal *put_list(NmConn *c, const char *sec, const char *key, const char *of, NmVal *old)
{
	char sig[16];
	NmVal *v = (NmVal *)nmc_get(c, sec, key);
	memset(old, 0, sizeof *old);
	if (v && v->type == 'a' && !strcmp(v->sig, of)) {
		*old = *v;
		memset(v, 0, sizeof *v);
	}
	snprintf(sig, sizeof sig, "a%s", of);
	if ((v = put(c, sec, key, sig)))
		mk_container(v, 'a', of);
	return v;
}

static void set_list(NmConn *c, const char *sec, const char *key, const char *of, const char *items, size_t len, int n,
                     const Shape *sh)
{
	NmVal old, *v = put_list(c, sec, key, of, &old);
	if (v)
		refill(v, &old, items, len, n, sh);
	val_clear(&old);
}

/* a value of an a{sv} */
static const NmVal *field(const NmVal *d, const char *key)
{
	for (int i = 0; i < d->n; i++) {
		const NmVal *e = &d->kids[i];
		if (e->n == 2 && e->kids[0].x.s && !strcmp(e->kids[0].x.s, key) && e->kids[1].n == 1)
			return &e->kids[1].kids[0];
	}
	return NULL;
}

static const char *field_s(const NmVal *d, const char *key)
{
	const NmVal *v = field(d, key);
	return v && v->type == 's' && v->x.s ? v->x.s : "";
}

static long field_u(const NmVal *d, const char *key, long def)
{
	const NmVal *v = field(d, key);
	return v && v->type == 'u' ? (long)v->x.u : def;
}

static void field_unset(NmVal *d, const char *key)
{
	for (int i = 0; i < d->n; i++)
		if (d->kids[i].n == 2 && d->kids[i].kids[0].x.s && !strcmp(d->kids[i].kids[0].x.s, key)) {
			val_clear(&d->kids[i]);
			memmove(&d->kids[i], &d->kids[i + 1], sizeof *d->kids * (size_t)(--d->n - i));
			return;
		}
}

static void field_set_s(NmVal *d, const char *key, const char *s)
{
	field_unset(d, key);
	NmVal *x = dict_add(d, key, "s");
	if (x)
		mk_str(x, s);
}

static void field_set_u(NmVal *d, const char *key, unsigned long u)
{
	field_unset(d, key);
	NmVal *x = dict_add(d, key, "u");
	if (x)
		mk_basic(x, 'u'), x->x.u = u;
}

static int address_same(const NmVal *d, const char *item, int how)
{
	char a[128];
	unsigned prefix = 0;
	return sscanf(item, "%127[^/]/%u", a, &prefix) == 2 && !strcmp(field_s(d, "address"), a) &&
	       (how || field_u(d, "prefix", -1) == (long)prefix);
}

static int address_fill(NmVal *d, const char *item)
{
	char a[128];
	unsigned prefix = 0;
	if (sscanf(item, "%127[^/]/%u", a, &prefix) != 2)
		return 0;
	if (!d->type)
		mk_container(d, 'a', "{sv}");
	field_set_s(d, "address", a);
	field_set_u(d, "prefix", prefix);
	return 1;
}

void nmc_set_addresses(NmConn *c, const char *sec, char (*items)[256], int n)
{
	static const Shape sh = {address_same, address_fill};
	nmc_unset(c, sec, "addresses");   /* (the old form: address-data's used when both are there, but tidier) */
	set_list(c, sec, "address-data", "a{sv}", items[0], sizeof *items, n, &sh);
}

typedef struct { char dest[128], hop[128]; unsigned prefix; long metric; } Route;

static int route_read(const char *item, Route *r)
{
	memset(r, 0, sizeof *r);
	r->metric = -1;
	int got = sscanf(item, "%127[^/]/%u %127s %ld", r->dest, &r->prefix, r->hop, &r->metric);
	if (!strcmp(r->hop, "-"))
		r->hop[0] = 0;
	return got >= 2;
}

static int route_same(const NmVal *d, const char *item, int how)
{
	Route r;
	return route_read(item, &r) && !strcmp(field_s(d, "dest"), r.dest) && field_u(d, "prefix", -1) == (long)r.prefix &&
	       (how || (!strcmp(field_s(d, "next-hop"), r.hop) && field_u(d, "metric", -1) == (r.metric < 0 ? -1 : r.metric)));
}

static int route_fill(NmVal *d, const char *item)
{
	Route r;
	if (!route_read(item, &r))
		return 0;
	if (!d->type)
		mk_container(d, 'a', "{sv}");
	field_set_s(d, "dest", r.dest);
	field_set_u(d, "prefix", r.prefix);
	field_unset(d, "next-hop"), field_unset(d, "metric");
	if (*r.hop)
		field_set_s(d, "next-hop", r.hop);
	if (r.metric >= 0)
		field_set_u(d, "metric", (unsigned long)r.metric);
	return 1;
}

void nmc_set_routes(NmConn *c, const char *sec, char (*items)[256], int n)
{
	static const Shape sh = {route_same, route_fill};
	nmc_unset(c, sec, "routes");
	set_list(c, sec, "route-data", "a{sv}", items[0], sizeof *items, n, &sh);
}

/* a DNS server's address out of the way newer NetworkManagers write it: "tls://1.1.1.1:853#one.one.one.one",
   "[2606:4700::1111]:53", or the address alone */
static void dns_address(const char *s, char *out, size_t n)
{
	const char *p = strstr(s, "://");
	p = p ? p + 3 : s;
	if (*p == '[')
		snprintf(out, n, "%.*s", (int)strcspn(p + 1, "]"), p + 1);
	else {
		int len = (int)strcspn(p, "#");
		const char *colon = memchr(p, ':', (size_t)len);
		if (colon && !memchr(colon + 1, ':', (size_t)(p + len - colon - 1)))   /* (one: a port; more: IPv6) */
			len = (int)(colon - p);
		snprintf(out, n, "%.*s", len, p);
	}
}

static int dns_bytes(const char *s, int six, unsigned char a[16])
{
	return inet_pton(six ? AF_INET6 : AF_INET, s, a) == 1;
}

static int dns_text_same(const NmVal *v, const char *item, int how)
{
	char t[256];
	unsigned char a[16], b[16];
	int six = strchr(item, ':') != NULL;
	if (how || v->type != 's' || !v->x.s)
		return 0;
	dns_address(v->x.s, t, sizeof t);
	return dns_bytes(t, six, a) && dns_bytes(item, six, b) && !memcmp(a, b, six ? 16 : 4);
}

static int dns_text_fill(NmVal *v, const char *item)
{
	mk_str(v, item);
	return *item != 0;
}

static int dns4_same(const NmVal *v, const char *item, int how)
{
	unsigned char a[16];
	uint32_t u = (uint32_t)v->x.u;
	return !how && dns_bytes(item, 0, a) && !memcmp(a, &u, 4);
}

static int dns4_fill(NmVal *v, const char *item)
{
	unsigned char a[16];
	uint32_t u;
	if (!dns_bytes(item, 0, a))
		return 0;
	memcpy(&u, a, 4);
	mk_basic(v, 'u');
	v->x.u = u;
	return 1;
}

static int dns6_same(const NmVal *v, const char *item, int how)
{
	(void)v, (void)item, (void)how;
	return 0;   /* (its bytes are all there is to it: made again) */
}

static int dns6_fill(NmVal *v, const char *item)
{
	unsigned char a[16];
	if (!dns_bytes(item, 1, a))
		return 0;
	fill_bytes(v, a, 16);
	return 1;
}

void nmc_set_dns(NmConn *c, const char *sec, char (*items)[256], int n)
{
	static const Shape text = {dns_text_same, dns_text_fill}, four = {dns4_same, dns4_fill}, six = {dns6_same, dns6_fill};
	char seen[LE_MAX][256];
	int nseen = nmc_list(c, sec, "dns", seen, LE_MAX), nk = 0;
	/* (newer NetworkManagers have them as text too, with more in it: only where it came so) */
	NmVal *v = (NmVal *)nmc_get(c, sec, "dns-data"), kept[LE_MAX];
	/* (one that's only there, such as "https://9.9.9.9/dns-query", was never shown: it stays, after the rest, unless the
	   servers have all been taken out) */
	for (int i = 0; v && v->type == 'a' && !strcmp(v->sig, "s") && (n > 0 || (!n && !nseen)) && i < v->n && nk < LE_MAX; i++) {
		int k = 0;
		while (k < nseen && !dns_text_same(&v->kids[i], seen[k], 0))
			k++;
		if (k == nseen) {
			kept[nk++] = v->kids[i];
			memmove(&v->kids[i], &v->kids[i + 1], sizeof *v->kids * (size_t)(--v->n - i));
			i--;
		}
	}
	if ((n > 0 && v) || nk) {
		set_list(c, sec, "dns-data", "s", items[0], sizeof *items, n, &text);
		v = (NmVal *)nmc_get(c, sec, "dns-data");
		for (int i = 0; i < nk; i++) {
			NmVal *e = v ? val_push(v) : NULL;
			if (e)
				*e = kept[i];
			else
				val_clear(&kept[i]);
		}
	} else
		nmc_unset(c, sec, "dns-data");
	if (!strcmp(sec, "ipv6"))
		set_list(c, sec, "dns", "ay", items[0], sizeof *items, n, &six);
	else
		set_list(c, sec, "dns", "u", items[0], sizeof *items, n, &four);
}

static int map_same(const NmVal *e, const char *item, int how)
{
	char t[LE_LEN];
	if (how || e->n != 2)
		return 0;
	snprintf(t, sizeof t, "%s=%s", e->kids[0].x.s, e->kids[1].x.s);   /* (as it's shown: cut there) */
	int same = !strcmp(t, item);
	explicit_bzero(t, sizeof t);
	return same;
}

static int map_fill(NmVal *e, const char *item)
{
	const char *eq = strchr(item, '=');
	char key[LE_LEN];
	NmVal *k;
	if (!eq || eq == item)
		return 0;
	mk_container(e, 'e', "ss");
	snprintf(key, sizeof key, "%.*s", (int)(eq - item), item);
	if ((k = val_push(e)))
		mk_str(k, key);
	if ((k = val_push(e)))
		mk_str(k, eq + 1);
	return 1;
}

void nmc_set_map(NmConn *c, const char *sec, const char *key, char (*items)[1024], int n)
{
	static const Shape sh = {map_same, map_fill};
	set_list(c, sec, key, "{ss}", items[0], sizeof *items, n, &sh);
}

static int peer_same(const NmVal *d, const char *item, int how)
{
	char t[LE_LEN];
	if (how)
		return 0;
	dict_text(d, t, sizeof t);
	int same = !strcmp(t, item);
	explicit_bzero(t, sizeof t);
	return same;
}

static int peer_fill(NmVal *d, const char *item)
{
	NmVal *x;
	char t[LE_LEN], psk[8];
	mk_container(d, 'a', "{sv}");
	/* (each key with its type; the empty ones left out) */
	static const char *const strs[] = {"public-key", "endpoint", "preshared-key"};
	for (int k = 0; k < 3; k++)
		if (nmc_dict_get(item, strs[k], t, sizeof t) && *t)
			field_set_s(d, strs[k], t);
	if (nmc_dict_get(item, "persistent-keepalive", t, sizeof t) && *t)
		field_set_u(d, "persistent-keepalive", strtoul(t, NULL, 10));
	/* (a preshared key's kept only with its flags said: 0, NetworkManager keeps it) */
	int has_psk = nmc_dict_get(item, "preshared-key", psk, sizeof psk) && *psk;
	int has_flags = nmc_dict_get(item, "preshared-key-flags", t, sizeof t) && *t;
	if (has_flags || has_psk)
		field_set_u(d, "preshared-key-flags", has_flags ? strtoul(t, NULL, 10) : 0);
	if (nmc_dict_get(item, "allowed-ips", t, sizeof t) && (x = dict_add(d, "allowed-ips", "as"))) {
		mk_container(x, 'a', "s");
		for (char *save = NULL, *ip = strtok_r(t, ", ", &save); ip; ip = strtok_r(NULL, ", ", &save)) {
			NmVal *s = val_push(x);
			if (s)
				mk_str(s, ip);
		}
	}
	explicit_bzero(t, sizeof t), explicit_bzero(psk, sizeof psk);
	return 1;
}

void nmc_set_peers(NmConn *c, char (*items)[1024], int n)
{
	static const Shape sh = {peer_same, peer_fill};
	set_list(c, "wireguard", "peers", "a{sv}", items[0], sizeof *items, n, &sh);
}

/* ---------- loading and saving ---------- */

static int got_reply(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)err;
	*(sd_bus_message **)ud = sd_bus_message_ref(m);
	return 0;
}

/* a call whose answer may need this program's own agent first (NetworkManager asks the agents for the secrets they
   keep): the bus keeps being served while it waits, so the agent can say it has none */
static sd_bus_message *call_served(const char *path, const char *method, const char *arg)
{
	sd_bus *b = bus_system();
	sd_bus_message *reply = NULL;
	sd_bus_slot *slot = NULL;
	if (sd_bus_call_method_async(b, &slot, NM, path, CONN_IFACE, method, got_reply, &reply, "s", arg) < 0)
		return NULL;
	const long long until = now_ms() + 10000;
	for (;;) {   /* (however many signals come meanwhile: a scan sends plenty) */
		int r = sd_bus_process(b, NULL);
		if (r < 0 || reply)
			break;
		long long left = until - now_ms();
		if (left <= 0)
			break;
		if (!r)
			sd_bus_wait(b, (uint64_t)left * 1000);
	}
	sd_bus_slot_unref(slot);   /* (no answer in time: none's coming to it now) */
	if (reply && sd_bus_message_is_method_error(reply, NULL)) {
		sd_bus_message_unref(reply);
		return NULL;
	}
	return reply;
}

/* secrets (NetworkManager keeps them apart): merged in where it'll give them without asking; none's fine */
static void merge_secrets(NmConn *c, const char *sec)
{
	sd_bus_message *r = call_served(c->path, "GetSecrets", sec);
	NmVal got = {0};
	if (!r || val_read(r, &got) < 0) {
		sd_bus_message_unref(r);
		val_clear(&got);
		return;
	}
	sd_bus_message_unref(r);
	NmConn tmp = {.root = got};
	NmVal *s = section(&tmp, sec);
	for (int i = 0; s && i < s->n; i++) {
		NmVal *e = &s->kids[i];
		if (e->n != 2 || e->kids[1].n != 1 || !e->kids[0].x.s)
			continue;
		const char *key = e->kids[0].x.s;
		if (!strcmp(key, "peers")) {   /* (WireGuard's: each peer's preshared key, matched by its public key) */
			NmVal *mine = (NmVal *)nmc_get(c, sec, "peers"), *theirs = &e->kids[1].kids[0];
			for (int a = 0; mine && a < theirs->n; a++) {
				char pk[128] = "", psk[128] = "";
				for (int b = 0; b < theirs->kids[a].n; b++) {
					NmVal *ee = &theirs->kids[a].kids[b];
					if (ee->n == 2 && ee->kids[1].n == 1 && ee->kids[1].kids[0].type == 's') {
						if (!strcmp(ee->kids[0].x.s, "public-key"))
							snprintf(pk, sizeof pk, "%s", ee->kids[1].kids[0].x.s);
						else if (!strcmp(ee->kids[0].x.s, "preshared-key"))
							snprintf(psk, sizeof psk, "%s", ee->kids[1].kids[0].x.s);
					}
				}
				for (int m = 0; *psk && m < mine->n; m++) {
					int match = 0;
					for (int b = 0; b < mine->kids[m].n; b++) {
						NmVal *ee = &mine->kids[m].kids[b];
						if (ee->n == 2 && !strcmp(ee->kids[0].x.s, "public-key") && ee->kids[1].n == 1 &&
						    ee->kids[1].kids[0].type == 's' && !strcmp(ee->kids[1].kids[0].x.s, pk))
							match = 1;
					}
					NmVal *x;
					if (match && (x = dict_add(&mine->kids[m], "preshared-key", "s")))
						mk_str(x, psk);
				}
				explicit_bzero(psk, sizeof psk);
			}
			continue;
		}
		NmVal *dst = section_make(c, sec);
		if (!dst)
			break;
		nmc_unset(c, sec, key);
		NmVal *slot = val_push(dst);
		if (!slot)
			break;
		*slot = *e;   /* (taken over: the copy below's emptied, so it isn't freed twice) */
		memset(e, 0, sizeof *e);
	}
	val_clear(&got);
}

static NmConn *load(const char *path, int secrets)
{
	sd_bus *b = bus_system();
	sd_bus_message *r = NULL;
	NmConn *c = calloc(1, sizeof *c);
	if (!c || !b || call_now(&r, NM, path, CONN_IFACE, "GetSettings", "") < 0 ||
	    val_read(r, &c->root) < 0 || c->root.type != 'a') {
		sd_bus_message_unref(r);
		nmc_free(c);
		bus_kick();
		return NULL;
	}
	sd_bus_message_unref(r);
	snprintf(c->path, sizeof c->path, "%s", path);
	static const char *const secret_secs[] = {"802-11-wireless-security", "802-1x", "vpn", "wireguard", "pppoe", "gsm"};
	for (int i = 0; secrets && i < (int)(sizeof secret_secs / sizeof *secret_secs); i++)
		if (section(c, secret_secs[i]))
			merge_secrets(c, secret_secs[i]);
	bus_kick();
	return c;
}

NmConn *nmc_read(sd_bus_message *m)
{
	NmConn *c = calloc(1, sizeof *c);
	if (c && (val_read(m, &c->root) < 0 || c->root.type != 'a')) {
		nmc_free(c);
		return NULL;
	}
	return c;
}

NmConn *nmc_load(const char *path)
{
	return load(path, 1);
}

NmConn *nmc_load_light(const char *path)
{
	return load(path, 0);
}

NmConn *nmc_new(const char *type, const char *id)
{
	NmConn *c = calloc(1, sizeof *c);
	if (!c)
		return NULL;
	mk_container(&c->root, 'a', "{sa{sv}}");
	char uuid[40] = "";
	FILE *f = fopen("/proc/sys/kernel/random/uuid", "r");
	if (f) {
		if (fgets(uuid, sizeof uuid, f))
			uuid[strcspn(uuid, "\n")] = 0;
		fclose(f);
	}
	nmc_set_str(c, "connection", "id", id);
	nmc_set_str(c, "connection", "uuid", uuid);
	nmc_set_str(c, "connection", "type", type);
	return c;
}

void nmc_free(NmConn *c)
{
	if (!c)
		return;
	val_clear(&c->root);
	free(c);
}

typedef struct {
	void (*done)(const char *error, const char *path, void *arg);
	void *arg;
} Pending;

static int saved(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)err;
	Pending *p = ud;
	const sd_bus_error *e = sd_bus_message_get_error(m);
	const char *path = NULL;
	if (!e && sd_bus_message_has_signature(m, "o"))
		sd_bus_message_read(m, "o", &path);
	if (p->done)
		p->done(e ? (e->message ? e->message : e->name) : NULL, path, p->arg);
	free(p);
	return 0;
}

int nmc_save(NmConn *c, void (*done)(const char *error, const char *path, void *arg), void *arg)
{
	sd_bus *b = bus_system();
	sd_bus_message *m = NULL;
	Pending *p = calloc(1, sizeof *p);
	int add = !*c->path;
	if (!p || !b ||
	    sd_bus_message_new_method_call(b, &m, NM, add ? NM_SETTINGS : c->path, add ? NM ".Settings" : CONN_IFACE,
	                                   add ? "AddConnection" : "Update") < 0) {
		free(p);
		return -1;
	}
	/* (polkit may ask for a password: changing a connection for every user is the administrator's) */
	sd_bus_message_set_allow_interactive_authorization(m, 1);
	p->done = done, p->arg = arg;
	if (val_write(m, &c->root) < 0 || sd_bus_call_async(b, NULL, m, saved, p, 120 * 1000000ULL) < 0) {
		sd_bus_message_unref(m);
		free(p);
		return -1;
	}
	sd_bus_message_unref(m);
	bus_kick();
	return 0;
}

/* ---------- addresses ---------- */

int nm_mask_prefix(const char *mask)
{
	struct in_addr a;
	char *end;
	long n = strtol(mask, &end, 10);
	if (*mask && !*end && n >= 0 && n <= 32)
		return (int)n;
	if (inet_pton(AF_INET, mask, &a) != 1)
		return -1;
	uint32_t m = ntohl(a.s_addr);
	int p = 0;
	while (p < 32 && (m & (0x80000000u >> p)))
		p++;
	return (uint32_t)(p ? ~0u << (32 - p) : 0) == m ? p : -1;   /* (the ones must all come first) */
}

void nm_prefix_mask(int prefix, char *out, size_t n)
{
	uint32_t m = prefix <= 0 ? 0 : prefix >= 32 ? 0xffffffffu : ~((1u << (32 - prefix)) - 1);
	snprintf(out, n, "%u.%u.%u.%u", m >> 24, m >> 16 & 255, m >> 8 & 255, m & 255);
}

int nm_psk_valid(const char *s)
{
	size_t n = strlen(s), hex = 0;
	while (hex < n && isxdigit((unsigned char)s[hex]))
		hex++;
	return (n >= 8 && n <= 63) || (n == 64 && hex == 64);
}

int nm_ip_valid(const char *s, int family)
{
	unsigned char a[16];
	return inet_pton(family == 6 ? AF_INET6 : AF_INET, s, a) == 1;
}

const char *nm_me(void)
{
	static char name[64];
	if (!*name) {
		struct passwd *pw = getpwuid(getuid());
		snprintf(name, sizeof name, "%s", pw ? pw->pw_name : "");
	}
	return name;
}
