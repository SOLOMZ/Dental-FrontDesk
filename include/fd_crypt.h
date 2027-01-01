/* fd_crypt.h - what it takes to open a protected PDF, Word or Excel file: the old
 * ciphers and hashes those formats use. For reading documents only: nothing of
 * the program's own is protected with this (see fd_sha256.h, and curl for TLS). */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef enum { FD_MD5 = 16, FD_SHA1 = 20, FD_SHA256 = 32, FD_SHA384 = 48, FD_SHA512 = 64 } FdHash; /* = its bytes */

/* The hash of a, b and c, one after the other; each may be NULL. out: 64 bytes. */
void fd_hash(FdHash how, const void *a, size_t na, const void *b, size_t nb, const void *c, size_t nc, uint8_t *out);

void fd_rc4(const uint8_t *key, size_t nkey, uint8_t *data, size_t n);

/* AES in whole blocks, in place: n is rounded down to 16. key: 16, 24 or 32 bytes.
 * iv NULL = each block on its own (ECB), else CBC. */
void fd_aes(const uint8_t *key, size_t nkey, const uint8_t iv[16], uint8_t *data, size_t n, int encrypt);
