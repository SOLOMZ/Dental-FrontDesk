/* fd_doc.h - the text of a Word, Excel or PDF file, for the agent to read.
 *
 * Word: paragraphs, headings with #, table rows with | between the cells, also
 * headers, footers and footnotes. Excel: every sheet, each row with its number;
 * what formulas gave, dates as 2026-12-28. PDF: line by line as on the page, with
 * | between the cells of a table, columns one after the other, filled-in forms.
 * Also .xlsb, .doc and .xls from Word 6 and Excel 5 on, and files with a password. Pages that are
 * pictures (a scan, a photo) are read by the system's text recognition, fd_scan.
 * Reading only. */
#ifndef FD_DOC_H
#define FD_DOC_H

#include <stdbool.h>
#include <stddef.h>

#include "fd_json.h"
#include "fd_net.h"

/* A word that was recognised, with its place in the picture, from the top left. */
typedef struct { float x, y, w, h; int line; bool arabic; char text[100]; } FdWord;

/* A page that is a picture. words is a list of FdWord; hand = they hardly make sense:
 * handwriting, or another language. seen = what a model that can see wrote down, which
 * then counts instead of the words. */
typedef struct { int no; bool done, hand; float w, h; FdStr words, seen; } FdSheet;

/* Is this one of them? By what is in it; the name helps with a damaged PDF. */
bool fd_doc_is(const char *name, const char *p, size_t n);

/* False: why says what is wrong. p[n] must be 0. Never trusts what is in the file.
 * password: "" = none. sheets (a list of FdSheet) gets the pages that are
 * pictures; when it brings their words with it, these are in the text. */
bool fd_doc_text(const char *p, size_t n, const char *password, FdStr *sheets, FdStr *out, char *why, size_t cap);

/* A picture file, by its name; and the text of its pages when they are done. */
bool fd_doc_picture(const char *name);
void fd_doc_sheets(const FdStr *sheets, FdStr *out);
void fd_doc_sheets_free(FdStr *sheets);

/* Reads the words on the pages in sheets, all pages of a picture if there are none.
 * path as the system writes it. It takes about a second a page: on gets FD_TOK_TOOL
 * "see 3 12" for the third of twelve, and its false stops it. */
bool fd_scan(const char *path, const char *password, FdStr *sheets, FdTokOn on, void *ud, char *err, size_t cap);

/* That page as a picture for a model: "image/jpeg;base64,..." */
bool fd_scan_picture(const char *path, const char *password, int page, FdStr *out, FdTokOn on, void *ud,
                     char *err, size_t cap);

#endif
