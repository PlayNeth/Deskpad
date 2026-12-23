/* What an encrypted PDF needs undone, and done again. MD5, SHA-2 and AES are libcrypto's, found when they're first wanted. */
#ifndef FOLIO_CRYPT_H
#define FOLIO_CRYPT_H
#include <stddef.h>
#include <stdint.h>

enum { HASH_MD5, HASH_SHA256, HASH_SHA384, HASH_SHA512 };
int hash_of(int kind, const void *data, size_t n, uint8_t out[64]);   /* (its length; 0: it can't be done here) */
void rc4(const uint8_t *key, int nkey, const uint8_t *in, uint8_t *out, size_t n);
/* nkey 16 or 32; n a multiple of 16; no padding is looked at */
int aes_cbc(int encrypt, const uint8_t *key, int nkey, const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n);   /* 0 ok */
#endif
