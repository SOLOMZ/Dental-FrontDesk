/* fd_doc.c - the text of Word, Excel and PDF files: see fd_doc.h.
 *
 * The files come from anywhere, so nothing in them is believed: each length is
 * held against what is really there, unpacking has a limit for the whole file,
 * and nesting has one too. tests/test_work.c feeds it damaged files. */
#define _GNU_SOURCE
#include "fd_doc.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#ifdef __CYGWIN__
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <iconv.h>
#endif

#include "fd_crypt.h"
#include "fd_lang.h"

enum { MOST_TEXT = 8 << 20, MOST_WORK = 128 << 20 /* bytes unpacked for one file */,
       MOST_LOOK = 256 << 20 /* gone through to find things */, LINE = 400, MOST_TIME = 20 /* seconds */ };

typedef unsigned char Byte;
typedef struct { const Byte *p, *e; } Span; /* p == e: nothing */

static const Span NONE = { NULL, NULL };

static size_t len(Span s) { return (size_t)(s.e - s.p); }

/* A few hundred bytes can ask for hours of work: asked wherever a file says how often something is done. */
static _Thread_local time_t g_until;
static time_t second(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec;
}
static bool late(void) { return second() > g_until; }

#include "parts/doc_zip.c"         /* Letters of old code pages, zip archives and XML */
#include "parts/doc_office.c"      /* Word and Excel since 2007 */
#include "parts/doc_office97.c"    /* Word and Excel before 2007, files with a password, and  */
#include "parts/doc_pdf.c"         /* PDF */

/* ------------------------------- which one ----------------------------- */

static bool pdf_from(const char *name, Span *s) { /* some have a few bytes before their beginning */
    const char *dot = strrchr(name, '.');
    const Byte *at;
    if (!find((Span){ s->p, len(*s) > 1024 ? s->p + 1024 : s->e }, "%PDF-", &at)) return false;
    return at == s->p || (dot && strcasecmp(dot, ".pdf") == 0);
}

bool fd_doc_is(const char *name, const char *p, size_t n) {
    Span s = span(p, p + n);
    return n > 8 && (memcmp(p, "PK\3\4", 4) == 0 || memcmp(p, "\xD0\xCF\x11\xE0", 4) == 0 || pdf_from(name, &s));
}

bool fd_doc_picture(const char *name) {
    static const char *const EXT[] = { ".png", ".jpg", ".jpeg", ".tif", ".tiff", ".bmp", ".gif", ".webp", ".heic" };
    const char *dot = strrchr(name, '.');
    for (size_t i = 0; dot && i < sizeof(EXT) / sizeof(EXT[0]); i++) if (strcasecmp(dot, EXT[i]) == 0) return true;
    return false;
}

void fd_doc_sheets(const FdStr *sheets, FdStr *out) {
    Pdf *d = (Pdf *)calloc(1, sizeof(*d));
    if (!d) return;
    d->out = out;
    for (size_t i = 0; i < ITEMS(FdSheet, *sheets); i++) sheet_out(d, &ITEM(FdSheet, *sheets, i));
    free(d->glyphs.p); free(d->segs.p); free(d->text.p);
    free(d);
    wrap(out);
}

void fd_doc_sheets_free(FdStr *sheets) {
    for (size_t i = 0; i < ITEMS(FdSheet, *sheets); i++) {
        free(ITEM(FdSheet, *sheets, i).words.p);
        free(ITEM(FdSheet, *sheets, i).seen.p);
    }
    free(sheets->p);
    *sheets = (FdStr){ 0 };
}

bool fd_doc_text(const char *p, size_t n, const char *password, FdStr *sheets, FdStr *out, char *why, size_t cap) {
    const Span s = span(p, p + n);
    size_t work = MOST_WORK;
    g_until = second() + MOST_TIME;
    bool ok = false;
    snprintf(why, cap, "it is damaged, or there is no memory for it");
    if (memcmp(p, "\xD0\xCF\x11\xE0", 4) == 0) ok = old_office(s, password, out, &work, why, cap);
    else if (memcmp(p, "PK\3\4", 4) != 0) ok = pdf(s, password, sheets, out, &work, why, cap);
    else if (!(ok = word(s, out, &work) || excel(s, out, &work) || excel_bin(s, out, &work)) && !out->oom)
        snprintf(why, cap, "it is no Word or Excel file, or damaged");
    if (ok && (out->n >= MOST_TEXT || work < 258 /* used up */ || late())) str_add(out, "\n(The file goes on, but this is all that can be read of it)\n");
    if (ok) wrap(out);
    if (ok && !out->oom && out->p) return true;
    free(out->p);
    *out = (FdStr){ 0 };
    return false;
}
