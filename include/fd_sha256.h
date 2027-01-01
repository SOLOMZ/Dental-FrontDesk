/*
 * fd_sha256.h - Minimal self-contained SHA-256 (FIPS 180-4) for the
 * hash-chained audit log. No third-party dependencies.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  data[64];
    uint32_t datalen;
} FdSha256;

void fd_sha256_init(FdSha256 *ctx);
void fd_sha256_update(FdSha256 *ctx, const void *data, size_t len);
void fd_sha256_final(FdSha256 *ctx, uint8_t out[32]);

/* One-shot helpers. */
void fd_sha256(const void *data, size_t len, uint8_t out[32]);
/* hex_out must hold 65 bytes (64 hex chars + NUL). */
void fd_sha256_hex(const void *data, size_t len, char hex_out[65]);
/* PBKDF2-HMAC-SHA256, one 32-byte block, as hex. pw: up to 64 bytes count. */
void fd_pbkdf2_hex(const char *pw, const char *salt, int rounds,
                   char hex_out[65]);