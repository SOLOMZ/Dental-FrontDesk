/* fd_qr.c - see fd_qr.h. ISO/IEC 18004, version 4-L, bytes, mask 0. */
#include "fd_qr.h"

#include <string.h>

enum { DATA = 80, CHECKS = 20 };

static uint8_t times(uint8_t a, uint8_t b) { /* in GF(256) with 0x11D */
    unsigned r = 0;
    for (int i = 7; i >= 0; i--) r = (r << 1) ^ ((r >> 7) * 0x11Du) ^ (((unsigned)b >> i & 1u) * a);
    return (uint8_t)r;
}

bool fd_qr(const char *text, uint8_t out[FD_QR][FD_QR]) {
    uint8_t cw[DATA + CHECKS] = { 0 }, gen[CHECKS] = { 0 }, rest[CHECKS] = { 0 }, fixed[FD_QR][FD_QR] = { { 0 } };
    const size_t n = strlen(text);
    if (n > FD_QR_TEXT) return false;
    /* 4 bits "bytes", 8 bits length, the text, 4 bits end, then filler */
    cw[0] = (uint8_t)(0x40 | n >> 4);
    cw[1] = (uint8_t)(n << 4);
    for (size_t i = 0; i < n; i++) {
        cw[i + 1] |= (uint8_t)((uint8_t)text[i] >> 4);
        cw[i + 2] = (uint8_t)((uint8_t)text[i] << 4);
    }
    for (size_t i = n + 2, k = 0; i < DATA; i++, k++) cw[i] = k % 2 ? 0x11 : 0xEC;
    /* Reed-Solomon */
    gen[CHECKS - 1] = 1;
    for (uint8_t i = 0, root = 1; i < CHECKS; i++, root = times(root, 2))
        for (int k = 0; k < CHECKS; k++) gen[k] = times(gen[k], root) ^ (k + 1 < CHECKS ? gen[k + 1] : 0);
    for (int i = 0; i < DATA; i++) {
        const uint8_t f = cw[i] ^ rest[0];
        memmove(rest, rest + 1, CHECKS - 1);
        rest[CHECKS - 1] = 0;
        for (int k = 0; k < CHECKS; k++) rest[k] ^= times(gen[k], f);
    }
    memcpy(cw + DATA, rest, CHECKS);
    /* the three large squares with their margin, the small one, the dotted lines */
    memset(out, 0, FD_QR * FD_QR);
    static const int CORNER[3][2] = { { 3, 3 }, { 3, FD_QR - 4 }, { FD_QR - 4, 3 } };
    for (int i = 0; i < FD_QR; i++) {
        out[6][i] = out[i][6] = i % 2 == 0;
        fixed[6][i] = fixed[i][6] = 1;
    }
    for (int c = 0; c < 3; c++)
        for (int y = -4; y <= 4; y++)
            for (int x = -4; x <= 4; x++) {
                const int r = CORNER[c][0] + y, q = CORNER[c][1] + x;
                const int ay = y < 0 ? -y : y, ax = x < 0 ? -x : x, d = ay > ax ? ay : ax;
                if (r < 0 || q < 0 || r >= FD_QR || q >= FD_QR) continue;
                out[r][q] = d != 2 && d != 4;
                fixed[r][q] = 1;
            }
    for (int y = -2; y <= 2; y++)
        for (int x = -2; x <= 2; x++) {
            out[26 + y][26 + x] = y == 2 || y == -2 || x == 2 || x == -2 || (!x && !y);
            fixed[26 + y][26 + x] = 1;
        }
    /* level L with mask 0, and its check bits: the same 15 bits twice */
    unsigned bits = 1u << 3, check = bits;
    for (int i = 0; i < 10; i++) check = (check << 1) ^ ((check >> 9) * 0x537u);
    bits = (bits << 10 | check) ^ 0x5412u;
    for (int i = 0; i < 15; i++) {
        const uint8_t b = bits >> i & 1u;
        const int r = i < 6 ? i : i < 8 ? i + 1 : 8, q = i < 8 ? 8 : i == 8 ? 7 : 14 - i;
        out[r][q] = b;
        fixed[r][q] = 1;
        if (i < 8) out[8][FD_QR - 1 - i] = b, fixed[8][FD_QR - 1 - i] = 1;
        else out[FD_QR - 15 + i][8] = b, fixed[FD_QR - 15 + i][8] = 1;
    }
    out[FD_QR - 8][8] = fixed[FD_QR - 8][8] = 1;
    /* the rest, two columns at a time, up and down from the right */
    size_t at = 0;
    for (int right = FD_QR - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int v = 0; v < FD_QR; v++)
            for (int k = 0; k < 2; k++) {
                const int x = right - k, y = (right + 1) & 2 ? v : FD_QR - 1 - v;
                if (fixed[y][x]) continue;
                const uint8_t b = at < sizeof(cw) * 8 ? cw[at >> 3] >> (7 - (at & 7)) & 1 : 0;
                at++;
                out[y][x] = b ^ ((x + y) % 2 == 0);
            }
    }
    return true;
}
