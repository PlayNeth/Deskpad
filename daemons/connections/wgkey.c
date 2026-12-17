/* WireGuard's keys: a new private key, and the public key that goes with one (Curve25519, as TweetNaCl does it:
 * small and constant-time; a key or two a dialog needs no faster). Keys are 32 bytes, written in base64. */
#define _GNU_SOURCE
#include "conn.h"

#include <string.h>
#include <sys/random.h>

typedef int64_t gf[16];

static void car(gf o)
{
	for (int i = 0; i < 16; i++) {
		o[i] += (int64_t)1 << 16;
		int64_t c = o[i] >> 16;
		o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
		o[i] -= c * ((int64_t)1 << 16);
	}
}

static void sel(gf p, gf q, int b)
{
	int64_t c = ~(b - 1);
	for (int i = 0; i < 16; i++) {
		int64_t t = c & (p[i] ^ q[i]);
		p[i] ^= t;
		q[i] ^= t;
	}
}

static void pack(uint8_t *o, const gf n)
{
	gf m, t;
	memcpy(t, n, sizeof t);
	car(t), car(t), car(t);
	for (int j = 0; j < 2; j++) {
		m[0] = t[0] - 0xffed;
		for (int i = 1; i < 15; i++) {
			m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
			m[i - 1] &= 0xffff;
		}
		m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
		int b = (int)((m[15] >> 16) & 1);
		m[14] &= 0xffff;
		sel(t, m, 1 - b);
	}
	for (int i = 0; i < 16; i++) {
		o[2 * i] = (uint8_t)(t[i] & 0xff);
		o[2 * i + 1] = (uint8_t)(t[i] >> 8);
	}
}

static void unpack(gf o, const uint8_t *n)
{
	for (int i = 0; i < 16; i++)
		o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
	o[15] &= 0x7fff;
}

static void add(gf o, const gf a, const gf b)
{
	for (int i = 0; i < 16; i++)
		o[i] = a[i] + b[i];
}

static void sub(gf o, const gf a, const gf b)
{
	for (int i = 0; i < 16; i++)
		o[i] = a[i] - b[i];
}

static void mul(gf o, const gf a, const gf b)
{
	int64_t t[31] = {0};
	for (int i = 0; i < 16; i++)
		for (int j = 0; j < 16; j++)
			t[i + j] += a[i] * b[j];
	for (int i = 0; i < 15; i++)
		t[i] += 38 * t[i + 16];
	memcpy(o, t, sizeof(gf));
	car(o), car(o);
}

static void inv(gf o, const gf in)
{
	gf c;
	memcpy(c, in, sizeof c);
	for (int a = 253; a >= 0; a--) {
		mul(c, c, c);
		if (a != 2 && a != 4)
			mul(c, c, in);
	}
	memcpy(o, c, sizeof c);
}

static void scalarmult(uint8_t *q, const uint8_t *n, const uint8_t *p)
{
	static const gf a24 = {0xDB41, 1};
	uint8_t z[32];
	gf x, a, b, c, d, e, f;
	memcpy(z, n, 32);
	z[31] = (uint8_t)((z[31] & 127) | 64);
	z[0] &= 248;
	unpack(x, p);
	for (int i = 0; i < 16; i++)
		b[i] = x[i], d[i] = a[i] = c[i] = 0;
	a[0] = d[0] = 1;
	for (int i = 254; i >= 0; --i) {
		int r = (z[i >> 3] >> (i & 7)) & 1;
		sel(a, b, r), sel(c, d, r);
		add(e, a, c), sub(a, a, c), add(c, b, d), sub(b, b, d);
		mul(d, e, e), mul(f, a, a), mul(a, c, a), mul(c, b, e);
		add(e, a, c), sub(a, a, c), mul(b, a, a), sub(c, d, f);
		mul(a, c, a24), add(a, a, d), mul(c, c, a), mul(a, d, f);
		mul(d, b, x), mul(b, e, e);
		sel(a, b, r), sel(c, d, r);
	}
	inv(c, c);
	mul(a, a, c);
	pack(q, a);
	explicit_bzero(z, sizeof z);
}

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void encode(const uint8_t k[32], char out[45])
{
	int o = 0;
	for (int i = 0; i < 33; i += 3) {
		uint32_t v = (uint32_t)k[i] << 16 | (i + 1 < 32 ? (uint32_t)k[i + 1] << 8 : 0) | (i + 2 < 32 ? k[i + 2] : 0);
		out[o++] = b64[v >> 18 & 63];
		out[o++] = b64[v >> 12 & 63];
		out[o++] = i + 1 < 32 ? b64[v >> 6 & 63] : '=';
		out[o++] = i + 2 < 32 ? b64[v & 63] : '=';
	}
	out[o] = 0;
}

static int decode(const char *s, uint8_t k[32])
{
	if (strlen(s) != 44 || s[43] != '=')
		return -1;
	uint8_t raw[33];
	int n = 0;
	for (int i = 0; i < 44; i += 4) {
		uint32_t v = 0;
		for (int j = 0; j < 4; j++) {
			char c = s[i + j];
			const char *p = (i + j == 43 && c == '=') ? b64 : strchr(b64, c);
			if (!p || !c) {
				explicit_bzero(raw, sizeof raw);
				return -1;
			}
			v = v << 6 | (uint32_t)(p - b64);
		}
		raw[n++] = (uint8_t)(v >> 16);
		raw[n++] = (uint8_t)(v >> 8);
		if (n < 33)
			raw[n++] = (uint8_t)v;
	}
	int spare = raw[32];   /* (the last character's spare bits: zero, so a key is written one way only) */
	if (!spare)
		memcpy(k, raw, 32);
	explicit_bzero(raw, sizeof raw);
	return spare ? -1 : 0;
}

int wg_key_valid(const char *b64key)
{
	uint8_t k[32];
	int ok = decode(b64key, k) == 0;
	explicit_bzero(k, sizeof k);
	return ok;
}

int wg_public_key(const char *private_b64, char out[45])
{
	static const uint8_t nine[32] = {9};
	uint8_t priv[32], pub[32];
	out[0] = 0;
	if (decode(private_b64, priv) != 0)
		return -1;
	scalarmult(pub, priv, nine);
	explicit_bzero(priv, sizeof priv);
	encode(pub, out);
	return 0;
}

int wg_new_private_key(char out[45])
{
	uint8_t k[32];
	if (getrandom(k, sizeof k, 0) != (ssize_t)sizeof k)
		return -1;
	k[0] &= 248;   /* (clamped, as `wg genkey` does) */
	k[31] = (uint8_t)((k[31] & 127) | 64);
	encode(k, out);
	explicit_bzero(k, sizeof k);
	return 0;
}
