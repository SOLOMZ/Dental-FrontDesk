/* fd_work.c - the agent's folders and files: see fd_work.h. */
#define _GNU_SOURCE
#include "fd_work.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __CYGWIN__
#include <windows.h>
#endif

#include "fd_chat.h"
#include "fd_doc.h"
#include "fd_files.h"
#include "fd_lang.h"
#include "fd_net.h"

enum { PATH = 1200, MOST = 8 << 20 /* bytes of a file */, MOST_DOC = 64 << 20 /* with its pictures */, WALK_MS = 2000 };

#ifdef PATH_MAX
enum { REAL = PATH_MAX > 4096 ? PATH_MAX : 4096 };
#else
enum { REAL = 4096 };
#endif

/* ------------------------------- where --------------------------------- */

static bool real_path(const char *p, char out[PATH]) {
    char b[REAL + 1];
    if (!realpath(p, b) || strlen(b) >= PATH) return false;
    strcpy(out, b);
    return true;
}

static bool same(const struct stat *a, const struct stat *b) {
    return a->st_ino == b->st_ino && a->st_dev == b->st_dev;
}

static const FdPlace *place_at(const FdWork *w, int i) {
    return i < FD_PLACES ? &w->place[i] : &w->now[i - FD_PLACES];
}

bool fd_work_any(const FdWork *w) {
    for (int i = 0; i < 2 * FD_PLACES; i++) if (place_at(w, i)->path[0]) return true;
    return false;
}

static bool hidden(const char *name) {
    const char *dot = strrchr(name, '.');
    return name[0] == '.' || strcasecmp(name, "AppData") == 0 ||
           (dot && (strcasecmp(dot, ".key") == 0 || strcasecmp(dot, ".pem") == 0));
}

/* The nearest open place that holds a real path. By the files' own numbers, not
 * by their names: those differ in case, and Windows has short ones besides. */
static const FdPlace *holder(const FdWork *w, const char *real) {
    static const char *const OURS[] = { "agent", "old-files", "patients" };
    char at[PATH];
    struct stat sb, ps;
    snprintf(at, sizeof(at), "%s", real);
    for (bool shy = false;;) {
        const FdPlace *best = NULL;
        if (stat(at, &sb) != 0) return NULL;
        for (int i = 0; i < (w->contact ? 2 : 3) && w->home[0]; i++) {
            char own[PATH];
            snprintf(own, sizeof(own), "%s/%s", w->home, OURS[i]);
            if (stat(own, &ps) == 0 && same(&ps, &sb)) return NULL;
        }
        for (int i = 0; i < 2 * FD_PLACES; i++) {
            const FdPlace *p = place_at(w, i);
            if (p->path[0] && stat(p->path, &ps) == 0 && same(&ps, &sb) && (!best || p->save)) best = p;
        }
        if (best) return shy ? NULL : best;
        char *cut = strrchr(at, '/');
        if (!cut || !cut[1]) return NULL; /* the top */
        shy = shy || hidden(cut + 1);
        cut[cut == at] = '\0';
    }
}

/* A name for something new that every system takes. */
static bool good_name(const char *s) {
    static const char *const DEV[] = { "con", "prn", "aux", "nul", "com", "lpt" };
    const size_t n = strlen(s), stem = strcspn(s, ".");
    if (!n || n > 200 || hidden(s) || s[n - 1] == '.' || s[n - 1] == ' ') return false;
    for (const char *p = s; *p; p++)
        if ((unsigned char)*p < 32 || *p == 127 || strchr("<>:\"\\|?*", *p)) return false;
    for (size_t i = 0; i < 6; i++)
        if (stem == (i < 4 ? 3u : 4u) && strncasecmp(s, DEV[i], 3) == 0) return false;
    return true;
}

/* Where a path leads that may not exist yet: the part that does is followed, and
 * the names after it have to be plain ones. */
static bool future(const char *p, char real[PATH], const FdWork *w, const FdPlace **in) {
    char head[PATH], tail[PATH] = "";
    snprintf(head, sizeof(head), "%s", p);
    while (!real_path(head, real)) {
        char *cut = strrchr(head, '/'), more[PATH];
        if (!cut || cut == head || !good_name(cut + 1)) return false;
        const int n = snprintf(more, sizeof(more), "/%s%s", cut + 1, tail);
        if (n < 0 || n >= PATH) return false;
        strcpy(tail, more);
        *cut = '\0';
    }
    struct stat sb;
    if (stat(real, &sb) != 0 || (tail[0] && !S_ISDIR(sb.st_mode))) return false;
    *in = holder(w, real);
    const size_t n = strlen(real);
    if (!*in || n + strlen(tail) >= PATH) return false;
    strcpy(real + (n == 1 ? 0 : n), tail[0] ? tail : n == 1 ? "/" : "");
    return true;
}

void fd_work_name(const FdWork *w, int i, char *out, size_t cap) {
    const FdPlace *const p = place_at(w, i);
    const char *base = strrchr(p->path, '/');
    struct stat sb;
    base = base && base[1] ? base + 1 : p->path;
    for (int k = 0; k < 2 * FD_PLACES; k++) { /* two of that name: only whole paths tell them apart */
        const FdPlace *const o = place_at(w, k);
        const char *const b = strrchr(o->path, '/');
        if (strcmp(o->path, p->path) != 0 && b && strcasecmp(b + 1, base) == 0) base = p->path;
    }
    snprintf(out, cap, "%s%s", base, p->path[0] && stat(p->path, &sb) == 0 && S_ISDIR(sb.st_mode) ? "/" : "");
}

/* A real path by the name that the model knows. */
static void called(const FdWork *w, const char *real, char *out, size_t cap) {
    const FdPlace *const in = holder(w, real);
    char top[PATH], name[PATH];
    for (int i = 0; in && i < 2 * FD_PLACES; i++) {
        if (place_at(w, i) != in || !real_path(in->path, top)) continue;
        const size_t n = strlen(top);
        if (strncmp(real, top, n) != 0 || (real[n] && real[n] != '/')) break;
        fd_work_name(w, i, name, sizeof(name));
        snprintf(out, cap, "%s%s", name, real[n] ? real + n + 1 : "");
        return;
    }
    fd_os_path(real, out, cap);
}

/* Small models write a path as an address (My%20Letters) and take the words that
 * follow it for a part. What comes out is looked at like any other path. */
static bool ungarble(char *p) {
    char *o = p, *cut = strstr(p, " (read ");
    bool did = cut != NULL;
    if (cut) *cut = '\0';
    for (char *c = p; *c; c++, o++) {
        unsigned v = 0;
        *o = *c;
        if (*c != '%' || !isxdigit((unsigned char)c[1]) || !isxdigit((unsigned char)c[2]) ||
            sscanf(c + 1, "%2x", &v) != 1 || v < 32 || v == 127) continue;
        *o = (char)v;
        c += 2;
        did = true;
    }
    *o = '\0';
    return did;
}

/* What the model calls a path: a whole one, or one from an open folder on, with
 * or without that folder's own name. make = it may be new. */
static const FdPlace *locate(const FdWork *w, const char *name, bool make, char real[PATH],
                             char *err, size_t cap) {
    char p[PATH], cand[PATH];
    const FdPlace *in = NULL;
    bool again = false;
    snprintf(p, sizeof(p), "%.1100s", name ? name : "");
    fd_files_unquote(p);
#ifdef __CYGWIN__
    for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
    const bool whole = p[0] == '/' || (p[0] && p[1] == ':');
#else
    const bool whole = p[0] == '/';
#endif
    for (int pass = 0; p[0] && pass < (make ? 2 : 1); pass++) { /* what exists goes first */
        for (int i = 0; i < (whole ? 1 : 4 * FD_PLACES); i++) { /* with the folder's name, then without */
            const FdPlace *at = place_at(w, i % (2 * FD_PLACES));
            const char *base = strrchr(at->path, '/');
            const size_t n = base ? strlen(++base) : 0;
            if (!whole && (!n || (pass && !at->save))) continue;
            if (whole) strcpy(cand, p);
            else if (i >= 2 * FD_PLACES) snprintf(cand, sizeof(cand), "%s/%.600s", at->path, p);
            else if (strncasecmp(p, base, n) == 0 && (p[n] == '/' || !p[n]))
                snprintf(cand, sizeof(cand), "%s%.600s", at->path, p + n);
            else continue;
            if (pass ? future(cand, real, w, &in) : real_path(cand, real) && (in = holder(w, real)) != NULL)
                return in;
        }
        if (!pass && !again && ungarble(p)) { again = true; pass--; } /* once more */
    }
    size_t n = 0;
    err[0] = '\0';
    fd_chat_sbadd(err, cap, &n, "\"%.300s\" is not there, or the user has not opened it to you. Open are:", p);
    for (int i = 0; i < 2 * FD_PLACES; i++)
        if (place_at(w, i)->path[0]) {
            fd_work_name(w, i, cand, sizeof(cand));
            fd_chat_sbadd(err, cap, &n, " %s;", cand);
        }
    fd_chat_sbadd(err, cap, &n, " The user opens more by writing @ and the path in the chat.");
    return NULL;
}

/* The person's own folder, with / : "" when the system does not say. */
static void own_folder(char *out, size_t cap) {
    const char *home = getenv("USERPROFILE");
    if (!home || !home[0]) home = getenv("HOME");
    snprintf(out, cap, "%s", home ? home : "");
    for (char *c = out; *c; c++) if (*c == '\\') *c = '/';
}

bool fd_work_place(FdPlace *p, const char *path, bool save, char *err, size_t cap) {
    char in[PATH], real[PATH], show[PATH];
    struct stat sb;
    snprintf(in, sizeof(in), "%s", path);
    fd_files_unquote(in);
    if (in[0] == '~' && (in[1] == '/' || in[1] == '\\' || !in[1])) {
        char b[PATH];
        own_folder(real, sizeof(real));
        snprintf(b, sizeof(b), "%.500s%.600s", real, in + 1);
        strcpy(in, b);
    }
    if (!in[0] || !real_path(in, real) || stat(real, &sb) != 0 ||
        (!S_ISDIR(sb.st_mode) && !S_ISREG(sb.st_mode))) {
        snprintf(err, cap, "there is no such file or folder: %.150s", in);
        return false;
    }
    fd_os_path(real, show, sizeof(show));
    const size_t n = strlen(show);
    if (n < 2 || (n <= 3 && show[1] == ':')) {
        snprintf(err, cap, "choose a folder, not the whole disk");
        return false;
    }
    if (n >= sizeof(p->path)) {
        snprintf(err, cap, "this path is too long");
        return false;
    }
    strcpy(p->path, show);
    p->save = save;
    return true;
}

/* ------------------------------- text ---------------------------------- */

typedef struct {
    FdStr s;      /* UTF-8, without a mark in front, line ends as \n */
    bool  crlf, bom, old; /* old = in an encoding of its own; it cannot be saved so */
    bool  unread;         /* it has pages that are pictures, and nobody has looked at them */
} Text;

static const char *file_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static bool is_utf8(const char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        const unsigned char c = (unsigned char)s[i++];
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2
                   : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        if (more < 0) return false;
        for (; more; more--, i++) if (i >= n || ((unsigned char)s[i] & 0xC0) != 0x80) return false;
    }
    return true;
}

/* Notepad's "Unicode", and the letters of Windows before UTF-8, as Excel still
 * writes them into .csv: Arabic ones when the program speaks Arabic. */
static bool decode(FdStr *s) {
#ifdef __CYGWIN__
    const unsigned char *b = (const unsigned char *)s->p;
    const bool wide = s->n >= 2 && b[0] == 0xFF && b[1] == 0xFE;
    DWORD cp = 1256;
    if (!fd_arabic) GetLocaleInfoW(LOCALE_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                                   (LPWSTR)&cp, sizeof(cp) / sizeof(WCHAR));
    if (!wide && memchr(s->p, 0, s->n)) return false;
    const int n = wide ? (int)(s->n / 2 - 1) : MultiByteToWideChar(cp, 0, s->p, (int)s->n, NULL, 0);
    wchar_t *w = n > 0 ? (wchar_t *)malloc((size_t)n * sizeof(*w)) : NULL;
    if (!w) return false;
    if (wide) memcpy(w, s->p + 2, (size_t)n * sizeof(*w));
    else MultiByteToWideChar(cp, 0, s->p, (int)s->n, w, n);
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, n, NULL, 0, NULL, NULL);
    FdStr to = { 0 };
    if (m > 0 && str_room(&to, (size_t)m)) {
        WideCharToMultiByte(CP_UTF8, 0, w, n, to.p, m, NULL, NULL);
        to.p[to.n = (size_t)m] = '\0';
    }
    free(w);
    if (!to.p) return false;
    free(s->p);
    *s = to;
    return true;
#else
    (void)s;
    return false;
#endif
}

/* \r\n to \n, when all its lines end so. */
static bool one_ending(FdStr *s) {
    size_t n = 0, to = 0;
    for (size_t i = 0; i < s->n; i++) {
        if (s->p[i] != '\n') continue;
        if (!i || s->p[i - 1] != '\r') return false;
        n++;
    }
    for (size_t i = 0; n && i < s->n; i++)
        if (!(s->p[i] == '\r' && s->p[i + 1] == '\n')) s->p[to++] = s->p[i];
    if (n) s->p[s->n = to] = '\0';
    return n > 0;
}

static bool load(const char *path, Text *t, char *err, size_t cap);

bool fd_work_text(const char *path, FdStr *out) {
    char err[400];
    Text t;
    if (!load(path, &t, err, sizeof(err))) return false;
    *out = t.s;
    return true;
}

static bool is_doc(const char *path) { /* by its name */
    static const char *const EXT[] = { ".pdf", ".docx", ".xlsx", ".docm", ".xlsm", ".xlsb", ".doc", ".xls" };
    const char *dot = strrchr(file_name(path), '.');
    for (size_t i = 0; dot && i < sizeof(EXT) / sizeof(EXT[0]); i++) if (strcasecmp(dot, EXT[i]) == 0) return true;
    return false;
}

/* What came of documents, for as long as the program runs: a scan takes a second a
 * page, and a password is not asked for twice. Nothing of it goes to the disk. */
typedef struct {
    char   path[PATH];
    time_t when;
    off_t  size;
    FdStr  text;
    bool   bad, hand;                         /* hand: the user said that it is handwriting */
    char   tried[sizeof(((FdWork *)0)->said)]; /* words that did not open it */
} Kept;
static Kept g_kept[8];
static unsigned g_kept_n;
static pthread_mutex_t g_kept_mx = PTHREAD_MUTEX_INITIALIZER;

static Kept *kept(const char *path, const struct stat *sb) { /* under the lock */
    for (size_t i = 0; i < sizeof(g_kept) / sizeof(g_kept[0]); i++)
        if (g_kept[i].text.p && g_kept[i].when == sb->st_mtime && g_kept[i].size == sb->st_size &&
            strcmp(g_kept[i].path, path) == 0) return &g_kept[i];
    return NULL;
}

/* 1 = there, 0 = it could not be read, err says why: once, then it is tried anew; -1 = not known */
static int kept_get(const char *path, const struct stat *sb, FdStr *out, char *err, size_t cap) {
    pthread_mutex_lock(&g_kept_mx);
    Kept *const k = kept(path, sb);
    const int is = !k ? -1 : !k->bad;
    if (is == 1) str_addn(out, k->text.p, k->text.n);
    if (is == 0) {
        snprintf(err, cap, "%s", k->text.p);
        free(k->text.p);
        memset(&k->text, 0, sizeof(k->text));
    }
    pthread_mutex_unlock(&g_kept_mx);
    return is;
}

static bool slurp(const char *path, struct stat *sb, FdStr *s, char *err, size_t cap) {
    const int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0 || fstat(fd, sb) != 0 || !S_ISREG(sb->st_mode)) {
        snprintf(err, cap, "%.200s cannot be read: %s", file_name(path), fd < 0 ? strerror(errno) : "it is no file");
        if (fd >= 0) close(fd);
        return false;
    }
    if (sb->st_size > (is_doc(path) ? MOST_DOC : MOST)) {
        snprintf(err, cap, "%.200s is larger than %d MB", file_name(path), is_doc(path) ? 64 : 8);
        close(fd);
        return false;
    }
    bool ok = str_room(s, (size_t)sb->st_size + 1);
    for (ssize_t r = 1; ok && r > 0 && s->n < (size_t)sb->st_size;) {
        r = read(fd, s->p + s->n, (size_t)sb->st_size - s->n);
        if (r < 0) ok = false;
        else s->n += (size_t)r;
    }
    close(fd);
    if (ok) s->p[s->n] = '\0';
    else {
        snprintf(err, cap, "%.200s cannot be read", file_name(path));
        free(s->p);
        *s = (FdStr){ 0 };
    }
    return ok;
}

static bool load(const char *path, Text *t, char *err, size_t cap) {
    struct stat sb;
    memset(t, 0, sizeof(*t));
    const bool doc = is_doc(path), picture = fd_doc_picture(path);
    if ((doc || picture) && stat(path, &sb) == 0) {
        const int is = kept_get(path, &sb, &t->s, err, cap);
        t->old = true;
        if (is >= 0) return is;
    }
    if (picture) {
        t->unread = true;
        snprintf(err, cap, "%.200s is a picture, and what is written on it was not read yet: read does that", file_name(path));
        return false;
    }
    if (!slurp(path, &sb, &t->s, err, cap)) return false;
    bool ok = true;
    t->old = false;
    if (fd_doc_is(file_name(path), t->s.p, t->s.n)) { /* what is read is not what is in it: never saved back */
        FdStr text = { 0 }, sheets = { 0 };
        char why[200];
        t->old = true;
        ok = fd_doc_text(t->s.p, t->s.n, "", &sheets, &text, why, sizeof(why));
        t->unread = sheets.n > 0;
        fd_doc_sheets_free(&sheets);
        free(t->s.p);
        t->s = text;
        if (!ok) snprintf(err, cap, "%.200s cannot be read: %s", file_name(path), why);
        return ok;
    }
    if (ok && t->s.n >= 3 && memcmp(t->s.p, "\xEF\xBB\xBF", 3) == 0) {
        t->bom = true;
        memmove(t->s.p, t->s.p + 3, t->s.n -= 3);
        t->s.p[t->s.n] = '\0';
    }
    if (ok && (memchr(t->s.p, 0, t->s.n) || !is_utf8(t->s.p, t->s.n))) {
        t->old = true;
        ok = decode(&t->s) && !memchr(t->s.p, 0, t->s.n);
    }
    if (!ok) {
        snprintf(err, cap, "%.200s is no text in UTF-8, and no Word, Excel or PDF file. From another program "
                 " the user can save it as .pdf, .xlsx or .txt", file_name(path));
        free(t->s.p);
        memset(t, 0, sizeof(*t));
        return false;
    }
    t->crlf = one_ending(&t->s);
    return true;
}

static bool hand_said(const char *s) {
    static const char *const SAID[] = { "handwrit", "hand-writ", "hand writ", "written by hand", "خط اليد", "بخط يد", "بخط اليد", "مكتوب باليد", "مكتوبة باليد" };
    for (size_t i = 0; i < sizeof(SAID) / sizeof(SAID[0]); i++) if (strcasestr(s, SAID[i])) return true;
    return false;
}

/* Handwriting goes to a model that can see, one page after the other. */
static void see_pages(const char *os, const char *password, bool all, const FdEyes *eyes, FdStr *sheets, FdTokOn on, void *ud,
                      char *why, size_t cap) {
    enum { MOST_SEEN = 20 }; /* a page can take a small computer a minute */
    FdSheet *const s = (FdSheet *)(void *)sheets->p;
    const size_t n = sheets->n / sizeof(*s);
    int todo = 0, k = 0;
    char b[60], no[300] = "";
    for (size_t i = 0; i < n; i++) todo += s[i].done && (all || s[i].hand);
    if (todo > MOST_SEEN) todo = MOST_SEEN;
    for (size_t i = 0; eyes && i < n && k < todo; i++) {
        if (!s[i].done || !(all || s[i].hand)) continue;
        FdStr picture = { 0 }, text = { 0 };
        snprintf(b, sizeof(b), "see %d %d", ++k, todo);
        if (on && !on(ud, FD_TOK_TOOL, b)) snprintf(no, sizeof(no), "stopped");
        else if (fd_scan_picture(os, password, s[i].no, &picture, on, ud, no, sizeof(no)) &&
                 eyes->see(eyes->ud, picture.p, &text, no, sizeof(no)) && !text.oom) {
            free(s[i].seen.p);
            s[i].seen = text;
            text = (FdStr){ 0 };
        }
        free(picture.p);
        free(text.p);
        if (no[0]) break; /* the next page would fare no better */
    }
    if (!no[0]) return;
    const size_t at = strcmp(no, "stopped") == 0 ? 0 : strlen(why); /* what was missing before is still true */
    snprintf(why + at, cap - at, at ? "; %s" : "%s", no);
}

bool fd_work_slow(const FdWork *w, const char *path, const char *password) {
    char real[PATH], err[1600];
    struct stat sb;
    if (!path || !locate(w, path, false, real, err, sizeof(err)) || stat(real, &sb) != 0 || !S_ISREG(sb.st_mode) ||
        !(is_doc(real) || fd_doc_picture(real))) return false;
    pthread_mutex_lock(&g_kept_mx);
    const Kept *const k = kept(real, &sb);
    const bool slow = !k || (k->bad && ((password && password[0]) || strcmp(k->tried, w->said) != 0)) ||
                      (!k->hand && hand_said(w->said));
    pthread_mutex_unlock(&g_kept_mx);
    return slow;
}

void fd_work_look(const FdWork *w, const char *path, const char *password, const FdEyes *eyes, FdTokOn on, void *ud) {
    char real[PATH], os[PATH], err[1600] = "", why[500] = "";
    struct stat sb;
    FdStr file = { 0 }, sheets = { 0 }, text = { 0 };
    char whole[sizeof(w->said)], words[sizeof(w->said)];
    strcpy(whole, w->said);
    strcpy(words, w->said);
    if (!password) password = "";
    if (!locate(w, path, false, real, err, sizeof(err)) || stat(real, &sb) != 0) return;
    fd_os_path(real, os, sizeof(os));
    const bool hand = hand_said(w->said);
    bool ok = false, theirs = false;
    if (fd_doc_picture(real)) {
        ok = fd_scan(os, "", &sheets, on, ud, why, sizeof(why));
        if (ok) see_pages(os, "", hand, eyes, &sheets, on, ud, why, sizeof(why));
        if (ok) fd_doc_sheets(&sheets, &text);
    } else if (slurp(real, &sb, &file, err, sizeof(err)) && fd_doc_is(file_name(real), file.p, file.n)) {
        ok = fd_doc_text(file.p, file.n, password, &sheets, &text, why, sizeof(why));
        /* Small models ask for the password and then forget to hand it on: is it in what the user just wrote? */
        if (!ok && strstr(why, "password")) {
            char *p = whole, *at = NULL, no[300];
            for (int i = 0; p && i < 40; i++) {
                free(text.p);
                text = (FdStr){ 0 };
                ok = fd_doc_text(file.p, file.n, p, &sheets, &text, no, sizeof(no));
                if (ok) { password = p; theirs = true; why[0] = '\0'; break; }
                const size_t n = strlen(p);
                if (p != whole && n > 1 && strchr(".,;:!?)", p[n - 1])) p[n - 1] = '\0';
                else p = strtok_r(p == whole ? words : NULL, " \t\r\n\"'", &at);
            }
        }
        if (ok && sheets.n && fd_scan(os, password, &sheets, on, ud, why, sizeof(why))) {
            char again[200];
            see_pages(os, password, hand, eyes, &sheets, on, ud, why, sizeof(why));
            free(text.p);
            text = (FdStr){ 0 };
            ok = fd_doc_text(file.p, file.n, password, &sheets, &text, again, sizeof(again));
        } else if (ok && !sheets.n) why[0] = '\0';
    } else why[0] = '\0'; /* a letter in another format that is called .doc: load sees to it */
    const bool part = ok && why[0] && strcmp(why, "stopped") != 0; /* pages are missing, and this is why */
    if (part || theirs) {
        FdStr all = { 0 };
        if (theirs) str_add(&all, "(opened with the password that the user gave)\n");
        if (part) { str_add(&all, "("); str_add(&all, why); str_add(&all, ")\n"); }
        str_addn(&all, text.p, text.n);
        free(text.p);
        text = all;
    }
    if (!ok && why[0]) {
        snprintf(err, sizeof(err), "%.200s cannot be read: %s", file_name(real), why);
        free(text.p);
        text = (FdStr){ 0 };
        str_add(&text, err);
    }
    if (strcmp(why, "stopped") != 0 && text.p && !text.oom && strlen(real) < PATH) {
        pthread_mutex_lock(&g_kept_mx);
        Kept *k = kept(real, &sb);
        if (!k) k = &g_kept[g_kept_n++ % (sizeof(g_kept) / sizeof(g_kept[0]))];
        free(k->text.p);
        strcpy(k->path, real);
        k->when = sb.st_mtime;
        k->size = sb.st_size;
        k->text = text;
        k->bad = !ok;
        k->hand = hand;
        strcpy(k->tried, w->said);
        text = (FdStr){ 0 };
        pthread_mutex_unlock(&g_kept_mx);
    }
    free(file.p);
    free(text.p);
    fd_doc_sheets_free(&sheets);
}

/* ------------------------------- read ---------------------------------- */

static void size_text(long long n, char *b, size_t cap) {
    if (n < 1000) snprintf(b, cap, "%lld bytes", n);
    else snprintf(b, cap, "%lld KB", (n + 512) / 1024);
}

/* "letter.txt  2 KB  2026-12-28", a folder "Letters/". False: not for the model. */
static bool entry(const FdWork *w, const char *dir, const char *name, char *b, size_t cap) {
    char p[PATH + 300], day[24], size[32];
    struct stat sb;
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    if (hidden(name) || lstat(p, &sb) != 0) return false;
    if (S_ISDIR(sb.st_mode)) {
        if (!holder(w, p)) return false;
        snprintf(b, cap, "%s/", name);
        return true;
    }
    if (!S_ISREG(sb.st_mode)) return false;
    fd_local_fmt(sb.st_mtime, "%Y-%m-%d", day, sizeof(day));
    size_text((long long)sb.st_size, size, sizeof(size));
    snprintf(b, cap, "%s  %s  %s", name, size, day);
    return true;
}

static bool list_dir(const FdWork *w, const char *real, char *out, size_t cap) {
    struct dirent **e = NULL;
    char show[PATH], b[700];
    size_t n = 0;
    int cut = 0, all = 0;
    const int m = scandir(real, &e, NULL, alphasort);
    called(w, real, show, sizeof(show));
    fd_chat_sbadd(out, cap, &n, "In %s:\n", show);
    for (int i = 0; i < m; i++) {
        if (entry(w, real, e[i]->d_name, b, sizeof(b))) {
            all++;
            if (n + strlen(b) + 90 > cap || !fd_chat_sbadd(out, cap, &n, "%s\n", b)) cut++;
        }
        free(e[i]);
    }
    free(e);
    if (m < 0) fd_chat_sbadd(out, cap, &n, "(cannot be opened: %s)\n", strerror(errno));
    else if (!all) fd_chat_sbadd(out, cap, &n, "(empty)\n");
    if (cut) fd_chat_sbadd(out, cap, &n, "(%d more: use find with a name)\n", cut);
    return m >= 0;
}

/* After "is not there": what is nearly called so. Models like to write a blank as
 * _ or to leave out the folder. */
static void nearly(const FdWork *w, const char *path, char *err, size_t cap) {
    char name[256], hits[600];
    size_t letters = 0, n = strlen(err);
    snprintf(name, sizeof(name), "*%.250s", file_name(path));
    for (char *c = name + 1; *c; c++)
        if (isalnum((unsigned char)*c) || (unsigned char)*c >= 128) letters++;
        else *c = '*';
    if (letters < 3 || strstr(path, "..") || !fd_work_find(w, name, NULL, NULL, hits, sizeof(hits)) ||
        strncmp(hits, "nothing", 7) == 0) return;
    fd_chat_sbadd(err, cap, &n, " Did you mean:\n%s", hits);
}

static bool read_it(const FdWork *w, const char *path, long from, long lines, char *out, size_t cap, bool *unread) {
    char real[PATH];
    struct stat sb;
    Text t = { 0 };
    size_t n = 0;
    out[0] = '\0';
    if (!path || !path[strspn(path, " ./\\")]) { /* what is there at all? */
        for (int i = 0; i < 2 * FD_PLACES; i++) {
            const FdPlace *p = place_at(w, i);
            fd_work_name(w, i, real, sizeof(real));
            if (p->path[0]) fd_chat_sbadd(out, cap, &n, "%s%s  (%s)\n", real, stat(p->path, &sb) != 0
                                          ? "  NOT THERE NOW" : "", p->save ? "read and save" : "read only");
        }
        return true;
    }
    if (!locate(w, path, false, real, out, cap) || stat(real, &sb) != 0) {
        nearly(w, path, out, cap);
        return false;
    }
    if (S_ISDIR(sb.st_mode)) return list_dir(w, real, out, cap);
    const bool ok = load(real, &t, out, cap);
    *unread = t.unread;
    if (!ok) return false;
    long all = 0, no = 1;
    for (const char *p = t.s.p; *p; all++) p += strcspn(p, "\n"), p += *p == '\n';
    if (from < 1 || !all) from = 1;
    if (from > all && all) {
        snprintf(out, cap, "%.200s has only %ld lines", file_name(real), all);
        free(t.s.p);
        return false;
    }
    const char *p = t.s.p;
    for (; no < from; no++) p = strchr(p, '\n') + 1;
    const size_t most = cap - 160; /* room for the last line */
    bool part = false;
    for (long left = lines > 0 ? lines : all; *p && left; left--, no++) {
        size_t l = strcspn(p, "\n");
        if (n + l + 1 > most) {
            if (n) break;
            part = true;
            l = most - 1;
            while (((unsigned char)p[l] & 0xC0) == 0x80) l--;
        }
        memcpy(out + n, p, l);
        n += l;
        out[n++] = '\n';
        out[n] = '\0';
        p += strcspn(p, "\n");
        p += *p == '\n';
    }
    if (!all) fd_chat_sbadd(out, cap, &n, "(the file is empty)\n");
    if (part) fd_chat_sbadd(out, cap, &n, "(line %ld is longer than fits: this is its beginning)\n", from);
    if (all && (from > 1 || no <= all)) fd_chat_sbadd(out, cap, &n, "(lines %ld-%ld of %ld", from, no - 1, all);
    if (no <= all) fd_chat_sbadd(out, cap, &n, "; go on with offset %ld", no);
    if (all && (from > 1 || no <= all)) fd_chat_sbadd(out, cap, &n, ")\n");
    free(t.s.p);
    return true;
}

bool fd_work_read(const FdWork *w, const char *path, long from, long lines, char *out, size_t cap) {
    bool unread;
    return read_it(w, path, from, lines, out, cap, &unread);
}

/* ------------------------------- find ---------------------------------- */

typedef struct {
    const FdWork *w;
    const char *text;
    char  name[300];
    char *out;
    size_t cap, n;
    int   hits, skipped, unread;
    bool  stop, late;
    struct timespec end;
} Hunt;

static void lower(char *s) { for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32); }

/* Text without regard to the case of Latin letters. */
static const char *has_text(const char *s, size_t n, const char *find) {
    const size_t l = strlen(find);
    for (size_t i = 0; i + l <= n; i++) if (strncasecmp(s + i, find, l) == 0) return s + i;
    return NULL;
}

static void hunt_add(Hunt *h, const char *line) {
    if (h->n + strlen(line) + 160 > h->cap) h->stop = true;
    else if (fd_chat_sbadd(h->out, h->cap, &h->n, "%s\n", line)) h->hits++;
}

static void hunt_file(Hunt *h, const char *path, const char *show) {
    char b[PATH + 400], err[400];
    Text t;
    if (!h->text) {
        char *cut = strrchr(strcpy(b, path), '/');
        *cut = '\0';
        char e[700];
        if (!entry(h->w, b, cut + 1, e, sizeof(e))) return;
        snprintf(b, sizeof(b), "%.*s%s", (int)(strlen(show) - strlen(file_name(show))), show, e);
        hunt_add(h, b);
        return;
    }
    const bool ok = load(path, &t, err, sizeof(err));
    if (t.unread) h->unread++;
    else if (!ok) h->skipped++;
    if (!ok) return;
    int here = 0;
    long no = 1;
    for (const char *p = t.s.p; *p && !h->stop; no++) {
        const size_t l = strcspn(p, "\n");
        const char *at = has_text(p, l, h->text);
        if (at && ++here > 20) { /* one file must not fill the answer */
            snprintf(b, sizeof(b), "%s: more lines with it: read the file", show);
            hunt_add(h, b);
            break;
        }
        if (at) {
            const char *a = at - p > 80 ? at - 80 : p;
            while (a > p && ((unsigned char)*a & 0xC0) == 0x80) a--;
            size_t m = (size_t)(p + l - a);
            if (m > 240) for (m = 240; ((unsigned char)a[m] & 0xC0) == 0x80;) m--;
            snprintf(b, sizeof(b), "%s:%ld: %.*s", show, no, (int)m, a);
            hunt_add(h, b);
        }
        p += l + (p[l] == '\n');
    }
    free(t.s.p);
}

static void hunt(Hunt *h, const char *path, const char *show, int deep) {
    struct stat sb;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (now.tv_sec > h->end.tv_sec || (now.tv_sec == h->end.tv_sec && now.tv_nsec > h->end.tv_nsec))
        h->stop = h->late = true;
    if (h->stop || lstat(path, &sb) != 0) return;
    if (S_ISREG(sb.st_mode)) {
        char low[PATH];
        snprintf(low, sizeof(low), "%s", strchr(h->name, '/') ? show : file_name(show));
        lower(low);
        if (!h->name[0] || fnmatch(h->name, low, 0) == 0) hunt_file(h, path, show);
        return;
    }
    if (!S_ISDIR(sb.st_mode) || deep > 12 || !holder(h->w, path)) return; /* links are not followed */
    struct dirent **e = NULL;
    const int m = scandir(path, &e, NULL, alphasort);
    for (int i = 0; i < m; i++) {
        char p[PATH], s[PATH];
        if (!hidden(e[i]->d_name) && snprintf(p, sizeof(p), "%s/%s", path, e[i]->d_name) < PATH &&
            snprintf(s, sizeof(s), "%s/%s", show, e[i]->d_name) < PATH) hunt(h, p, s, deep + 1);
        free(e[i]);
    }
    free(e);
}

bool fd_work_find(const FdWork *w, const char *name, const char *text, const char *path, char *out,
                  size_t cap) {
    Hunt h = { .w = w, .text = text && text[0] ? text : NULL, .out = out, .cap = cap };
    char real[PATH], show[PATH];
    out[0] = '\0';
    if (!h.text && !(name && name[0])) return fd_work_read(w, path, 1, 0, out, cap); /* only a place: what is there */
    if (name && name[0]) { /* a bare word is a part of the name */
        const bool bare = !name[strcspn(name, "*?[")];
        snprintf(h.name, sizeof(h.name), bare ? "*%.290s*" : strchr(name, '/') ? "*/%.290s" : "%.290s", name);
        lower(h.name);
    }
    clock_gettime(CLOCK_MONOTONIC, &h.end);
    h.end.tv_sec += WALK_MS / 1000;
    if (path && path[strspn(path, " ./\\")]) {
        if (!locate(w, path, false, real, out, cap)) return false;
        called(w, real, show, sizeof(show));
        if (show[0] && show[strlen(show) - 1] == '/') show[strlen(show) - 1] = '\0';
        hunt(&h, real, show, 0);
    } else for (int i = 0; i < 2 * FD_PLACES; i++) {
        const FdPlace *p = place_at(w, i);
        fd_work_name(w, i, show, sizeof(show));
        if (show[0] && show[strlen(show) - 1] == '/') show[strlen(show) - 1] = '\0';
        if (p->path[0] && real_path(p->path, real)) hunt(&h, real, show, 0);
    }
    if (!h.hits) fd_chat_sbadd(out, cap, &h.n, "nothing found\n");
    if (h.late) fd_chat_sbadd(out, cap, &h.n, "(stopped after 2 seconds, not everything was seen: name a folder in path)\n");
    else if (h.stop) fd_chat_sbadd(out, cap, &h.n, "(there is more: ask for something narrower)\n");
    if (h.unread) fd_chat_sbadd(out, cap, &h.n, "(%d scans or pictures were not searched: read shows what is on them)\n", h.unread);
    if (h.skipped) fd_chat_sbadd(out, cap, &h.n, "(%d files are no text, protected, or too large to look into)\n", h.skipped);
    return true;
}

/* ------------------------------- change -------------------------------- */

typedef struct { const char *p; size_t n; } Line;

static Line *split_lines(const char *s, size_t *n) {
    size_t m = 1;
    for (const char *p = s; *p; p++) m += *p == '\n';
    Line *l = (Line *)malloc(m * sizeof(*l));
    *n = 0;
    while (l && *s) {
        const size_t k = strcspn(s, "\n");
        l[(*n)++] = (Line){ s, k };
        s += k + (s[k] == '\n');
    }
    return l;
}

static bool same_line(Line a, Line b) { return a.n == b.n && memcmp(a.p, b.p, a.n) == 0; }

static void show_line(FdStr *out, const char *mark, Line l) {
    str_add(out, mark);
    for (size_t i = 0; i < l.n; i++) str_addn(out, l.p[i] ? &l.p[i] : " ", 1);
    str_add(out, "\n");
}

/* "    - " what goes, "    + " what comes, with a line around for the place.
 * ponytail: beyond 2000 x 2000 changed lines, all go and all come. */
static bool diff(FdStr *out, const char *was, const char *is) {
    size_t n, m, top = 0, end = 0;
    Line *a = split_lines(was, &n), *b = split_lines(is, &m);
    uint16_t *t = NULL;
    const size_t from = out->n;
    if (!a || !b) { free(a); free(b); return false; }
    while (top < n && top < m && same_line(a[top], b[top])) top++;
    while (end < n - top && end < m - top && same_line(a[n - 1 - end], b[m - 1 - end])) end++;
    const size_t x = n - top - end, y = m - top - end;
    if (x && y && x < 60000 && y < 60000 && x * y <= 4000000)
        t = (uint16_t *)calloc((x + 1) * (y + 1), sizeof(*t));
#define AT(i, j) t[(i) * (y + 1) + (j)]
    for (size_t i = x; t && i-- > 0;) /* the longest common part, from the end */
        for (size_t j = y; j-- > 0;)
            AT(i, j) = same_line(a[top + i], b[top + j]) ? (uint16_t)(AT(i + 1, j + 1) + 1)
                       : AT(i + 1, j) > AT(i, j + 1) ? AT(i + 1, j) : AT(i, j + 1);
    if (top && (x || y)) show_line(out, "      ", a[top - 1]);
    size_t i = 0, j = 0;
    while (i < x || j < y) {
        if (t && i < x && j < y && same_line(a[top + i], b[top + j])) {
            size_t k = 0;
            while (i + k < x && j + k < y && same_line(a[top + i + k], b[top + j + k])) k++;
            show_line(out, "      ", a[top + i]);
            if (k > 2) str_add(out, "      ...\n");
            if (k > 1) show_line(out, "      ", a[top + i + k - 1]);
            i += k;
            j += k;
        } else if (i < x && (!t || j == y || AT(i + 1, j) >= AT(i, j + 1))) show_line(out, "    - ", a[top + i++]);
        else show_line(out, "    + ", b[top + j++]);
    }
#undef AT
    if (end && (x || y)) show_line(out, "      ", a[n - end]);
    if (out->n == from) str_add(out, "      (only the line break at the end)\n");
    free(t);
    free(a);
    free(b);
    return !out->oom;
}

/* The first of these keys that is there: models have their own habits. */
static const JNode *any(const JNode *o, const char *const *key) {
    for (; *key; key++) if (jd_get(o, *key)) return jd_get(o, *key);
    return NULL;
}

/* A model's text as it will be stored: no codes, no marks that turn the reading
 * direction round. Tabs stay, they are the columns of a table. */
static void tidy(FdStr *s) {
    if (!s->p) return;
    (void)one_ending(s);
    for (char *p = s->p, *tab; p; p = tab) {
        if ((tab = strchr(p, '\t')) != NULL) *tab = '\0';
        fd_scrub(p);
        if (tab) *tab++ = '\t';
    }
}

static const char *const PATH_KEY[] = { "path", "file_path", "file", "filename", NULL };
static const char *const TEXT_KEY[] = { "content", "text", NULL };
static const char *const OLD_KEY[] = { "old_text", "oldText", "old_string", "old", NULL };
static const char *const NEW_KEY[] = { "new_text", "newText", "new_string", "new", NULL };

typedef struct { size_t at, n; FdStr with; } Cut;

static int by_place(const void *a, const void *b) {
    const Cut *x = (const Cut *)a, *y = (const Cut *)b;
    return (x->at > y->at) - (x->at < y->at);
}

/* Every edit is looked for in the file as it is, not as an earlier one leaves it. */
static bool apply_edits(const char *was, const JNode *in, FdStr *to, char *err, size_t cap) {
    enum { MANY = 50 };
    static const char *const EDITS[] = { "edits", NULL };
    const JNode *e = any(in, EDITS);
    JNode *parsed = NULL;
    size_t pos = 0, n = 0, done = 0;
    Cut c[MANY] = { 0 };
    bool ok = true;
    if (jd_is_str(e)) e = parsed = json_parse_at(e->s, &pos); /* a list in quotes */
    if (!e && any(in, OLD_KEY)) e = in;                       /* a single one, bare */
    const size_t all = !e ? 0 : e->type == JJ_ARR ? e->n_items : 1;
    if (!all || all > MANY) {
        snprintf(err, cap, "edits must be a list of 1-%d, each with old_text and new_text", MANY);
        ok = false;
    }
    for (; ok && n < all; n++) {
        const JNode *one = e->type == JJ_ARR ? e->items[n] : e, *from = any(one, OLD_KEY), *with = any(one, NEW_KEY);
        FdStr old = { 0 };
        if (!jd_is_str(from) || !jd_is_str(with) || !from->s[0]) {
            snprintf(err, cap, "edit %zu needs old_text (not empty) and new_text", n + 1);
            ok = false;
            break;
        }
        str_add(&old, from->s);
        (void)one_ending(&old);
        str_add(&c[n].with, with->s);
        tidy(&c[n].with);
        const char *at = old.p ? strstr(was, old.p) : NULL;
        if (!at) snprintf(err, cap, "old_text of edit %zu is not in the file: copy it exactly as read shows it. "
                          "Nothing was changed.", n + 1);
        else if (strstr(at + 1, old.p)) snprintf(err, cap, "old_text of edit %zu is in the file more than once: "
                                                 "add the text around it. Nothing was changed.", n + 1);
        else c[n].at = (size_t)(at - was);
        c[n].n = old.n;
        ok = at && !strstr(at + 1, old.p) && !old.oom && !c[n].with.oom;
        free(old.p);
    }
    if (ok) qsort(c, n, sizeof(c[0]), by_place);
    for (size_t i = 0; ok && i < n; i++) {
        if (c[i].at < done) {
            snprintf(err, cap, "two edits touch the same text: make them one. Nothing was changed.");
            ok = false;
            break;
        }
        str_addn(to, was + done, c[i].at - done);
        str_addn(to, c[i].with.p ? c[i].with.p : "", c[i].with.n);
        done = c[i].at + c[i].n;
    }
    if (ok) str_add(to, was + done);
    for (size_t i = 0; i < MANY; i++) free(c[i].with.p);
    jnode_free(parsed);
    return ok;
}

/* Text only, and nothing that a double click would run. */
static bool may_save(const char *path) {
    static const char *const EXT[] = { "txt", "md", "csv", "tsv", "json", "xml", "yaml", "yml", "log",
                                       "ics", "vcf", "srt", "tex", NULL };
    const char *dot = strrchr(file_name(path), '.');
    for (size_t i = 0; dot && EXT[i]; i++) if (strcasecmp(dot + 1, EXT[i]) == 0) return true;
    return false;
}

bool fd_work_draft(const FdWork *w, const JNode *in, bool edit, FdDraft *d, char *err, size_t cap) {
    const JNode *path = any(in, PATH_KEY), *text = any(in, TEXT_KEY);
    char show[PATH];
    struct stat sb;
    Text t = { 0 };
    memset(d, 0, sizeof(*d));
    if (!jd_is_str(path) || !path->s[0] || (!edit && !jd_is_str(text))) {
        snprintf(err, cap, edit ? "edit needs path and edits" : "write needs path, and content as text");
        return false;
    }
    const FdPlace *in_place = locate(w, path->s, true, d->path, err, cap);
    if (!in_place) return false;
    fd_os_path(d->path, show, sizeof(show));
    d->fresh = stat(d->path, &sb) != 0;
    if (!in_place->save) {
        snprintf(err, cap, "%s is open to read only. The user can change that in the list of folders (F in "
                 "the agent's tab).", in_place->path);
        return false;
    }
    if (!d->fresh && S_ISDIR(sb.st_mode)) {
        snprintf(err, cap, "%s is a folder: add the name of a file", show);
        return false;
    }
    if (d->fresh && edit) {
        snprintf(err, cap, "there is no file %.600s to edit. Read the folder to see the names; only a new file is for write.", show);
        nearly(w, path->s, err, cap);
        return false;
    }
    if (!may_save(d->path)) {
        snprintf(err, cap, "%sonly text files can be saved: .txt .md .csv .tsv .json .xml .yaml .log .ics .vcf .srt .tex",
                 is_doc(d->path) ? "Word, Excel and PDF files can only be read. Write what is new to a file of its own: " : "");
        return false;
    }
    if (!d->fresh && !load(d->path, &t, err, cap)) return false;
    if (t.old) {
        snprintf(err, cap, "%.200s is in an old encoding and would lose letters: save the change as a new file", file_name(show));
        free(t.s.p);
        return false;
    }
    FdStr to = { 0 };
    bool ok = true;
    if (edit) ok = apply_edits(t.s.p, in, &to, err, cap);
    else {
        str_add(&to, text->s);
        tidy(&to);
    }
    const char *const now = to.p ? to.p : "";
    if (ok && !d->fresh && strcmp(now, t.s.p) == 0) {
        snprintf(err, cap, "that changes nothing: the file has exactly this text already");
        ok = false;
    }
    if (ok) {
        size_t n;
        free(split_lines(now, &n));
        d->lines = (int)n;
        str_add(&d->plan, d->fresh ? T("[1] new file: ") : T("[1] change file: "));
        str_add(&d->plan, show);
        str_add(&d->plan, "\n");
        ok = diff(&d->plan, d->fresh ? "" : t.s.p, now) && d->plan.p;
        if (d->plan.p) fd_scrub(d->plan.p);
        /* Excel takes a .csv for the old letters unless a mark says UTF-8 */
        const char *dot = strrchr(d->path, '.');
        bool mark = t.bom;
        for (const char *c = now; d->fresh && dot && strcasecmp(dot, ".csv") == 0 && *c; c++) mark |= (unsigned char)*c >= 0x80;
        if (mark) str_add(&d->text, "\xEF\xBB\xBF");
        for (const char *c = now; *c; c++) {
            if (*c == '\n' && t.crlf) str_add(&d->text, "\r");
            str_addn(&d->text, c, 1);
        }
        if (!d->text.p) str_add(&d->text, "");
        ok = ok && !to.oom && !d->text.oom;
        if (!ok) snprintf(err, cap, "out of memory");
    }
    free(to.p);
    free(t.s.p);
    return ok;
}

void fd_work_drop(FdDraft *d) {
    free(d->plan.p);
    free(d->text.p);
    memset(d, 0, sizeof(*d));
}

static bool keep_old(const FdWork *w, const char *path, char *kept, size_t cap) {
    char dir[PATH], day[24], name[300];
    struct tm tm;
    const time_t now = time(NULL);
    localtime_r(&now, &tm);
    strftime(day, sizeof(day), "%Y-%m-%d", &tm);
    snprintf(dir, sizeof(dir), "%s/old-files/%s", w->home, day);
    char *cut = strrchr(dir, '/');
    *cut = '\0';
    (void)mkdir(dir, 0700);
    *cut = '/';
    (void)mkdir(dir, 0700);
    *cut = '\0';
    if (!fd_files_add(dir, day, path, name, sizeof(name))) return false;
    snprintf(kept, cap, "%s/%s", dir, name);
    return true;
}

/* Written beside it and then put in its place: a crash leaves the old or the new
 * one, never a half. */
bool fd_work_save(const FdWork *w, const FdDraft *d, char *res, size_t cap) {
    char tmp[PATH + 16], kept[PATH + 400] = "", show[PATH];
    struct stat sb;
    fd_os_path(d->path, show, sizeof(show));
    if (!d->fresh && w->home[0] && !keep_old(w, d->path, kept, sizeof(kept))) {
        snprintf(res, cap, "nothing was saved: no copy of the old file could be kept");
        return false;
    }
    for (char *c = tmp + (snprintf(tmp, sizeof(tmp), "%s", d->path) > 0); d->fresh && (c = strchr(c, '/')); c++) {
        *c = '\0';
        (void)mkdir(tmp, 0755); /* there already, mostly */
        *c = '/';
    }
    snprintf(tmp, sizeof(tmp), "%s.fd-new", d->path);
    (void)unlink(tmp);
    const mode_t mode = !d->fresh && stat(d->path, &sb) == 0 ? sb.st_mode & 0777 : 0644;
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, mode);
    bool ok = fd >= 0;
    for (size_t i = 0; ok && i < d->text.n;) {
        const ssize_t r = write(fd, d->text.p + i, d->text.n - i);
        if (r <= 0) ok = false;
        else i += (size_t)r;
    }
    if (fd >= 0) {
        ok = fsync(fd) == 0 && ok;
        ok = close(fd) == 0 && ok;
    }
    /* a new one must not land on one that somebody made in the meantime */
    if (ok && d->fresh && access(d->path, F_OK) == 0) { errno = EEXIST; ok = false; }
    if (ok) ok = rename(tmp, d->path) == 0;
    if (!ok) {
        snprintf(res, cap, "nothing was saved: %s. Is the file open in another program?", strerror(errno));
        (void)unlink(tmp);
        return false;
    }
    snprintf(res, cap, "saved %s (%d lines)%s%s", show, d->lines, kept[0] ? ". The old one is kept: " : "", kept);
    return true;
}

FdPlace *fd_work_add(FdPlace all[FD_PLACES], const char *path, bool save, char *err, size_t cap) {
    FdPlace got, *at = NULL;
    if (!fd_work_place(&got, path, save, err, cap)) return NULL;
    for (int i = FD_PLACES - 1; i >= 0; i--)
        if (!all[i].path[0] && (!at || !at->path[0])) at = &all[i];
        else if (strcmp(all[i].path, got.path) == 0) at = &all[i];
    if (at) *at = got;
    else snprintf(err, cap, "%d folders and files are the most: close one first", FD_PLACES);
    return at;
}

/* ------------------------------ pointing ------------------------------- */

/* A path that is meant as one, wherever the program was started. */
static bool from_top(const char *p) {
    if (*p == '"') p++;
    return *p == '/' || *p == '~' || *p == '\\' || (((*p | 32) >= 'a' && (*p | 32) <= 'z') && p[1] == ':');
}

static bool at_sign(const char *line, const char *p) {
    return *p == '@' && (p == line || strchr(" \t\n(\"'", p[-1])) && p[1] && p[1] != ' ';
}

bool fd_work_point(FdWork *w, const char *text, FdStr *told, const FdEyes *eyes, FdTokOn on, void *ud) {
    const bool only = !told;
    bool slow = false;
    FdStr none = { 0 };
    if (only) told = &none;
    snprintf(w->said, sizeof(w->said), "%s", text);
    for (const char *p = strchr(text, '@'); p; p = strchr(p + 1, '@')) {
        char s[PATH], real[PATH], err[1600], *b;
        FdPlace got;
        if (!at_sign(text, p)) continue;
        size_t n = strcspn(p + 1, "\n");
        const char *const q = p[1] == '"' ? strchr(p + 2, '"') : NULL;
        if (q && (size_t)(q - p) <= n) n = (size_t)(q - p);
        if (n > 1000) n = 1000;
        bool found = false, in = false;
        /* the longest beginning of what follows that is there */
        for (; n && !found; n--) {
            const char next = p[n + 1];
            if (next && !strchr(" \n.,;:!?)\"'", next)) continue;
            snprintf(s, sizeof(s), "%.*s", (int)n, p + 1);
            in = locate(w, s, false, real, err, sizeof(err)) != NULL;
            found = in || (from_top(s) && fd_work_place(&got, s, true, err, sizeof(err)));
        }
        if (!found) {
            snprintf(s, sizeof(s), "%.*s", (int)strcspn(p + 1, " \n"), p + 1);
            if (strpbrk(s, "/\\")) { /* it was meant as one */
                str_add(told, "(The user points to ");
                str_add(told, s);
                str_add(told, ", but there is no such file or folder: say so)\n");
            }
            continue;
        }
        if (!in) {
            int k = 0;
            while (k < FD_PLACES && w->now[k].path[0]) k++;
            w->now[k % FD_PLACES] = got; /* more than eight: the first gives way */
            if (!locate(w, got.path, false, real, err, sizeof(err))) { /* it is one of ours */
                w->now[k % FD_PLACES].path[0] = '\0';
                str_add(told, "(What the user points to is closed to you: it is hidden, or holds contact "
                              "info that the settings withhold)\n");
                continue;
            }
        }
        const FdPlace *at = holder(w, real);
        called(w, real, s, sizeof(s));
        if (only) {
            if (!fd_work_slow(w, s, "")) continue;
            slow = true;
            if (eyes) fd_work_look(w, s, "", eyes, on, ud);
            continue;
        }
        str_add(told, "(The user points to ");
        str_add(told, s);
        str_add(told, at && at->save ? ", open to read and save" : ", open to read only");
        if ((b = (char *)malloc(4000)) != NULL) { /* data, as anything that is read */
            bool unread = false;
            const bool ok = read_it(w, s, 1, 0, b, 4000, &unread);
            str_add(told, unread ? ". It is a scan or a picture and was not read yet, so nothing is known of it: call read before you answer" : ok ? ". It holds:\n" : ". ");
            if (!unread) str_add(told, b);
            free(b);
        }
        str_add(told, ")\n");
    }
    free(none.p);
    return slow;
}

bool fd_work_complete(char *line, size_t cap, char *hint, size_t hcap) {
    char *p = NULL, full[PATH], dir[PATH], real[PATH], best[300] = "";
    for (char *q = line; (q = strchr(q, '@')) != NULL; q++)
        if (q == line || strchr(" (\"'", q[-1])) p = q + 1;
    if (!p) return false;
    hint[0] = '\0';
    if (*p == '"') p++;
    if (from_top(p) && *p != '~') snprintf(full, sizeof(full), "%s", p);
    else { /* begins in the person's own folder */
        own_folder(dir, sizeof(dir));
        snprintf(full, sizeof(full), "%.500s/%.600s", dir, p + strspn(p, "~/"));
    }
#ifdef __CYGWIN__
    for (char *c = full; *c; c++) if (*c == '\\') *c = '/';
#endif
    char *const cut = strrchr(full, '/');
    if (!cut) return true;
    char stem[300];
    snprintf(stem, sizeof(stem), "%s", cut + 1);
    cut[1] = '\0';
    if (!real_path(full, real)) return true;
    struct dirent **e = NULL;
    size_t hn = 0, common = 0;
    int hits = 0;
    const int m = scandir(real, &e, NULL, alphasort);
    for (int i = 0; i < m; i++) {
        const char *name = e[i]->d_name;
        if (!hidden(name) && strncasecmp(name, stem, strlen(stem)) == 0) {
            if (!hits++) common = (size_t)snprintf(best, sizeof(best), "%.299s", name);
            size_t k = 0;
            while (k < common && strncasecmp(best + k, name + k, 1) == 0) k++;
            common = k;
            fd_chat_sbadd(hint, hcap, &hn, "%s%s", hn ? "   " : "", name);
        }
        free(e[i]);
    }
    free(e);
    while (common && ((unsigned char)best[common] & 0xC0) == 0x80) common--; /* no half letter */
    if (!hits || (size_t)(p - line) + strlen(full) + common + 2 > cap) return true;
    best[common] = '\0';
    sprintf(p, "%s%s", full, best);
    if (hits == 1) {
        struct stat sb;
        hint[0] = '\0';
        if (real_path(p, real) && stat(real, &sb) == 0 && S_ISDIR(sb.st_mode)) strcat(p, "/");
    }
    return true;
}
