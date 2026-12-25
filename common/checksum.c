/* MD5 (RFC 1321), SHA-1 and SHA-256 (FIPS 180-4). For telling whether a file is the one that was meant, no more. */
#include "checksum.h"

#include <ctype.h>
#include <string.h>

const char *const sum_names[NSUMS] = {"MD5", "SHA-1", "SHA-256"};
static const int words[NSUMS] = {4, 5, 8};

static inline uint32_t rol(uint32_t x, int n) { return x << n | x >> (32 - n); }
static inline uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static inline uint32_t le(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }

static void md5(uint32_t *h, const uint8_t *p, size_t blocks)
{
	static const uint32_t K[64] = {   /* (2^32 |sin(i + 1)|) */
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
		0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
		0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
		0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
		0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
		0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
	for (; blocks--; p += 64) {
		uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
		for (int i = 0; i < 16; i++)
			w[i] = le(p + 4 * i);
#define STEP(f, a, b, c, d, i, k, r) a = b + rol(a + (f) + K[i] + w[(k) & 15], r)
#define FOUR(F, i, m, n, r0, r1, r2, r3) \
	STEP(F(b, c, d), a, b, c, d, i, (i) * m + n, r0); STEP(F(a, b, c), d, a, b, c, i + 1, (i + 1) * m + n, r1); \
	STEP(F(d, a, b), c, d, a, b, i + 2, (i + 2) * m + n, r2); STEP(F(c, d, a), b, c, d, a, i + 3, (i + 3) * m + n, r3)
#define F1(x, y, z) (z ^ (x & (y ^ z)))
#define F2(x, y, z) (y ^ (z & (x ^ y)))
#define F3(x, y, z) (x ^ y ^ z)
#define F4(x, y, z) (y ^ (x | ~z))
		for (int i = 0; i < 16; i += 4) {
			FOUR(F1, i, 1, 0, 7, 12, 17, 22);
		}
		for (int i = 16; i < 32; i += 4) {
			FOUR(F2, i, 5, 1, 5, 9, 14, 20);
		}
		for (int i = 32; i < 48; i += 4) {
			FOUR(F3, i, 3, 5, 4, 11, 16, 23);
		}
		for (int i = 48; i < 64; i += 4) {
			FOUR(F4, i, 7, 0, 6, 10, 15, 21);
		}
		h[0] += a, h[1] += b, h[2] += c, h[3] += d;
	}
}

static void sha1(uint32_t *h, const uint8_t *p, size_t blocks)
{
	for (; blocks--; p += 64) {
		uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
		for (int i = 0; i < 16; i++)
			w[i] = be(p + 4 * i);
		/* (each word is made as it's come to, from those before it: all of them first, GCC did two at a time, and waited on
		   itself for most of it. Five steps at a time: each comes out in the place of the last, and nothing's moved) */
#define WORD(i) (i < 16 ? w[i] : (w[(i) & 15] = rol(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[(i) & 15], 1)))
#define ONE(f, a, b, c, d, e, i, k) e += rol(a, 5) + f(b, c, d) + k + WORD(i), b = rol(b, 30)
#define FIVE(f, i, k) \
	ONE(f, a, b, c, d, e, i, k); ONE(f, e, a, b, c, d, i + 1, k); ONE(f, d, e, a, b, c, i + 2, k); \
	ONE(f, c, d, e, a, b, i + 3, k); ONE(f, b, c, d, e, a, i + 4, k)
#define CH(x, y, z) (z ^ (x & (y ^ z)))
#define PARITY(x, y, z) (x ^ y ^ z)
#define MAJ(x, y, z) ((x & y) | (z & (x | y)))
		for (int i = 0; i < 20; i += 5) {
			FIVE(CH, i, 0x5a827999);
		}
		for (int i = 20; i < 40; i += 5) {
			FIVE(PARITY, i, 0x6ed9eba1);
		}
		for (int i = 40; i < 60; i += 5) {
			FIVE(MAJ, i, 0x8f1bbcdc);
		}
		for (int i = 60; i < 80; i += 5) {
			FIVE(PARITY, i, 0xca62c1d6);
		}
		h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
	}
}

static void sha256(uint32_t *h, const uint8_t *p, size_t blocks)
{
	static const uint32_t K[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
		0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
		0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
		0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
		0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
		0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) rol(x, 32 - (n))
	for (; blocks--; p += 64) {
		uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], j = h[7];
		for (int i = 0; i < 16; i++)
			w[i] = be(p + 4 * i);
#define NEXT(i) (i < 16 ? w[i] : (w[(i) & 15] += w[(i + 9) & 15] + (ROR(w[(i + 1) & 15], 7) ^ ROR(w[(i + 1) & 15], 18) ^ w[(i + 1) & 15] >> 3) + \
	(ROR(w[(i + 14) & 15], 17) ^ ROR(w[(i + 14) & 15], 19) ^ w[(i + 14) & 15] >> 10)))
#define TURN(a, b, c, d, e, f, g, h, i) \
	h += (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + CH(e, f, g) + K[i] + NEXT(i), d += h, h += (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + MAJ(a, b, c)
		for (int i = 0; i < 64; i += 8) {
			TURN(a, b, c, d, e, f, g, j, i);
			TURN(j, a, b, c, d, e, f, g, i + 1);
			TURN(g, j, a, b, c, d, e, f, i + 2);
			TURN(f, g, j, a, b, c, d, e, i + 3);
			TURN(e, f, g, j, a, b, c, d, i + 4);
			TURN(d, e, f, g, j, a, b, c, i + 5);
			TURN(c, d, e, f, g, j, a, b, i + 6);
			TURN(b, c, d, e, f, g, j, a, i + 7);
		}
		h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += j;
	}
}

static void (*const take[NSUMS])(uint32_t *, const uint8_t *, size_t) = {md5, sha1, sha256};

void sum_start(Sum *s, int kind)
{
	static const uint32_t one[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
	static const uint32_t two[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
	memset(s, 0, sizeof *s);
	s->kind = kind;
	memcpy(s->h, kind == SUM_SHA256 ? two : one, (size_t)words[kind] * 4);
}

void sum_add(Sum *s, const void *data, size_t n)
{
	const uint8_t *p = data;
	size_t had = s->len & 63;
	s->len += n;
	if (had) {
		size_t k = 64 - had < n ? 64 - had : n;
		memcpy(s->rest + had, p, k);
		p += k, n -= k;
		if (had + k < 64)
			return;
		take[s->kind](s->h, s->rest, 1);
	}
	take[s->kind](s->h, p, n / 64);
	if (n & 63)
		memcpy(s->rest, p + (n & ~(size_t)63), n & 63);
}

void sum_end(Sum *s, char *hex)
{
	static const uint8_t pad[64] = {0x80};
	uint64_t bits = s->len * 8;
	uint8_t end[8];
	for (int i = 0; i < 8; i++)
		end[i] = (uint8_t)(bits >> (s->kind == SUM_MD5 ? 8 * i : 56 - 8 * i));
	sum_add(s, pad, 1 + ((119 - (s->len & 63)) & 63));
	sum_add(s, end, 8);
	for (int i = 0; i < words[s->kind] * 4; i++) {
		int b = s->h[i / 4] >> (s->kind == SUM_MD5 ? 8 * (i % 4) : 24 - 8 * (i % 4)) & 255;
		*hex++ = "0123456789abcdef"[b >> 4], *hex++ = "0123456789abcdef"[b & 15];
	}
	*hex = 0;
}

/* ---------- one that was written down ---------- */

/* n characters of t, spaces left out: which it is, or -1 */
static int all_hex(const char *t, size_t n, char *hex)
{
	int k = 0;
	for (size_t i = 0; i < n; i++) {
		if (isspace((unsigned char)t[i]))
			continue;
		if (!isxdigit((unsigned char)t[i]) || k == SUM_HEX - 1)
			return -1;
		hex[k++] = (char)tolower((unsigned char)t[i]);
	}
	hex[k] = 0;
	for (int i = 0; i < NSUMS; i++)
		if (k == words[i] * 8)
			return i;
	return -1;
}

int sum_read(const char *text, char *hex)
{
	/* the whole, then what's after the last ':' or '=' ("sha256:...", "SHA256 (file.iso) = ..."), then the first word
	   ("...  file.iso") */
	int kind = all_hex(text, strlen(text), hex);
	const char *t = text + strlen(text);
	while (t > text && t[-1] != ':' && t[-1] != '=')
		t--;
	if (kind < 0 && t > text)
		kind = all_hex(t, strlen(t), hex);
	for (int from = 0; kind < 0 && from < 2; from++) {   /* (of the whole, or of what's after "sha256:") */
		t = text;
		if (from) {
			t += strcspn(t, ":=");
			if (!*t++)
				break;
		}
		t += strspn(t, " \t\r\n");
		kind = all_hex(t, strcspn(t, " \t\r\n"), hex);
	}
	if (kind < 0)
		*hex = 0;
	return kind;
}
