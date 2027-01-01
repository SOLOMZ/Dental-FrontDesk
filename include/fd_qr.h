/* fd_qr.h - a QR code small enough for a terminal, for a phone to read. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* ponytail: always version 4 with error correction L, 33 x 33 squares, 78 bytes at
 * most: just what a sign-in key needs. Longer texts need other versions. */
enum { FD_QR = 33, FD_QR_TEXT = 78 };

bool fd_qr(const char *text, uint8_t out[FD_QR][FD_QR]); /* 1 = dark; false: too long */
