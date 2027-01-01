/* fd_lang.h - the languages of the screen: English, and Arabic.
 *
 * The texts in the program are English. T() looks the Arabic one up; the table
 * is src/core/fd_lang_ar.h. Below the screen everything stays English: what the
 * model reads, the audit log, the database.
 *
 * Terminals draw a line cell by cell from the left and most neither join Arabic
 * letters nor order them, so both are done here. An Arabic screen is drawn as
 * if it ran from the left and turned over as a whole at the end. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern bool fd_arabic;              /* the language chosen */

/* The text in the language chosen; the English one when there is no other. */
const char *T(const char *en) __attribute__((format_arg(1)));
#define N_(s) s /* marks a text in a table; T() is called where it is drawn */

/* The same for a message that is already filled in, such as an error from the
 * storage layer: found by the pattern it was made with. Returns msg or out. */
const char *fd_say(const char *msg, char *out, size_t cap);

/* s as terminal cells: letters joined, at most w of them ("..." marks a cut),
 * in the order they stand on the screen. mirror = for a screen that is going to
 * be turned over. An emoji or a Chinese sign takes two, the second is FD_HALF.
 * Returns how many. */
#define FD_CELLS 512
#define FD_HALF  0u
size_t fd_cells(const char *s, uint32_t out[FD_CELLS], size_t w, bool mirror);
size_t fd_cols(const char *s);      /* how many it takes */
int fd_width_of(uint32_t cp);
/* The same for one character: 0, 1 or 2. It is asked for every cell of a frame, so
 * Latin, the lines of the frames and joined Arabic letters are known here. */
static inline int fd_width(uint32_t c) {
    return c < 0x300u || (c >= 0x2500u && c < 0x25FDu) || (c >= 0xFE70u && c < 0xFEFDu) ? 1 : fd_width_of(c);
}

/* One terminal line for a terminal that orders right-to-left text itself: to[i]
 * = the cell to send as the i-th so that the line looks as it stands here. */
void fd_unbidi(const uint32_t *cp, uint16_t *to, size_t n);

/* The Latin letter on the same key of an Arabic keyboard, or the digit; 0 = none. */
int fd_key_latin(uint32_t cp);

/* A character of UTF-8; p moves on. Broken bytes come back one by one. */
uint32_t fd_utf8(const char **p);

/* The way back from fd_cells, for a line as a PDF holds it: joined forms from left
 * to right as on paper -> plain letters in the order of writing. out: 2n. */
size_t fd_as_typed(const uint32_t *seen, size_t n, uint32_t *out);
bool fd_is_arabic(uint32_t c); /* or Hebrew: read from right to left */
