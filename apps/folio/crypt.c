#include "crypt.h"

#include <dlfcn.h>
#include <string.h>

static struct {
	int tried;
	int (*digest)(const void *, size_t, unsigned char *, unsigned *, const void *, void *);
	const void *(*kind[4])(void), *(*aes128)(void), *(*aes256)(void);
	void *(*ctx_new)(void);
	void (*ctx_free)(void *);
	int (*init)(void *, const void *, void *, const unsigned char *, const unsigned char *, int);
	int (*pad)(void *, int);
	int (*update)(void *, unsigned char *, int *, const unsigned char *, int);
} c;

static int have(void)
{
	if (!c.tried) {
		c.tried = -1;
		void *l = dlopen("libcrypto.so.3", RTLD_NOW | RTLD_LOCAL);
		if (!l)
			l = dlopen("libcrypto.so", RTLD_NOW | RTLD_LOCAL);
		int ok = l != NULL;
#define SYM(f, name) ok = ok && (*(void **)&c.f = dlsym(l, name)) != NULL
		SYM(digest, "EVP_Digest"), SYM(kind[0], "EVP_md5"), SYM(kind[1], "EVP_sha256"), SYM(kind[2], "EVP_sha384"), SYM(kind[3], "EVP_sha512");
		SYM(aes128, "EVP_aes_128_cbc"), SYM(aes256, "EVP_aes_256_cbc"), SYM(ctx_new, "EVP_CIPHER_CTX_new"), SYM(ctx_free, "EVP_CIPHER_CTX_free");
		SYM(init, "EVP_CipherInit_ex"), SYM(pad, "EVP_CIPHER_CTX_set_padding"), SYM(update, "EVP_CipherUpdate");
#undef SYM
		if (ok)
			c.tried = 1;
	}
	return c.tried > 0;
}

int hash_of(int kind, const void *data, size_t n, uint8_t out[64])
{
	unsigned len = 0;
	return have() && c.digest(data, n, out, &len, c.kind[kind](), NULL) ? (int)len : 0;
}

void rc4(const uint8_t *key, int nkey, const uint8_t *in, uint8_t *out, size_t n)
{
	uint8_t s[256], t;
	int i, j = 0;
	for (i = 0; i < 256; i++)
		s[i] = (uint8_t)i;
	for (i = 0; i < 256; i++)
		j = (j + s[i] + key[i % nkey]) & 255, t = s[i], s[i] = s[j], s[j] = t;
	i = j = 0;
	for (size_t k = 0; k < n; k++) {
		i = (i + 1) & 255, j = (j + s[i]) & 255, t = s[i], s[i] = s[j], s[j] = t;
		out[k] = in[k] ^ s[(s[i] + s[j]) & 255];
	}
}

int aes_cbc(int encrypt, const uint8_t *key, int nkey, const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n)
{
	void *x = have() ? c.ctx_new() : NULL;
	int bad = !x || !c.init(x, nkey == 32 ? c.aes256() : c.aes128(), NULL, key, iv, encrypt), got = 0;
	if (!bad)
		c.pad(x, 0);
	for (size_t k = 0; !bad && k < n; k += 1 << 20)
		bad = !c.update(x, out + k, &got, in + k, (int)(n - k < 1 << 20 ? n - k : 1 << 20));
	if (x)
		c.ctx_free(x);
	return bad ? -1 : 0;
}
