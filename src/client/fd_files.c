/* fd_files.c - the patients' folders: see fd_files.h. */
#include "fd_files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __CYGWIN__
#include <windows.h>
#include <shellapi.h>
#include <sys/cygwin.h>
#endif

#include "fd_clinic.h"
#include "fd_dentcpu.h"
#include "fd_json.h"
#include "fd_net.h"
#include "fd_vault.h"

enum { PATH = 1200 };
static const char EXT[] = ".fdx"; /* an encrypted one */
static char g_open[PATH]; /* patients/.open */
static const char *const SUB[] = { "xrays", "images", "documents" };

/* A name that every system takes, Windows being the strictest. */
static void safe_name(char *s, size_t max) {
    fd_scrub(s);
    size_t n = strnlen(s, max), i = n;
    while (i && ((unsigned char)s[i - 1] & 0xC0) == 0x80) i--;
    if (i && (unsigned char)s[i - 1] >= 0xC0) { /* no half letter at the end: macOS refuses it */
        const unsigned char c = (unsigned char)s[i - 1];
        if (n - i + 1 < (c >= 0xF0 ? 4u : c >= 0xE0 ? 3u : 2u)) n = i - 1;
    }
    while (n && (s[n - 1] == '.' || s[n - 1] == ' ')) n--;
    s[n] = '\0';
    for (; *s; s++) if ((unsigned char)*s < 32 || strchr("<>:\"/\\|?*", *s)) *s = '_';
}

/* The folder of all the folders. */
static bool base_dir(FdStore *store, char base[PATH]) {
    if (!fd_store_beside(store, "patients", base, PATH - 299)) return false;
    snprintf(g_open, sizeof(g_open), "%.850s/.open", base);
    return true;
}

bool fd_files_dir(FdStore *store, const Patient *p, char *out, size_t cap) {
    char base[PATH], name[200], want[PATH], old[300] = "";
    if (p->patient_id < 1 || !base_dir(store, base)) return false;
    (void)mkdir(base, 0700);
    snprintf(name, sizeof(name), fd_vault_on() ? "%lld" : "%lld %.127s", (long long)p->patient_id, p->name);
    safe_name(name, 120);
    snprintf(want, sizeof(want), "%.850s/%s", base, name);
    DIR *d = opendir(base);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        char *end;
        if (strtoll(e->d_name, &end, 10) == p->patient_id && end > e->d_name &&
            e->d_name[0] != '+' && (*end == ' ' || !*end) && strcmp(old, name) != 0)
            snprintf(old, sizeof(old), "%.299s", e->d_name);
    }
    if (d) closedir(d);
    if (old[0] && strcmp(old, name) != 0) {
        char was[PATH];
        snprintf(was, sizeof(was), "%.850s/%s", base, old);
        if (rename(was, want) != 0) memcpy(want, was, sizeof(want)); /* somebody has it open */
    }
    if (mkdir(want, 0700) != 0 && errno != EEXIST) return false;
    for (size_t i = 0; i < 3; i++) {
        char sub[PATH + 16];
        snprintf(sub, sizeof(sub), "%s/%s", want, SUB[i]);
        if (mkdir(sub, 0700) != 0 && errno != EEXIST) return false;
    }
    return snprintf(out, cap, "%s", want) < (int)cap;
}

/* Its length without .fdx; 0 = it does not end so. */
static size_t sealed_name(const char *s) {
    const size_t n = strlen(s), x = sizeof(EXT) - 1;
    return n > x && strcmp(s + n - x, EXT) == 0 ? n - x : 0;
}

static bool there(const char *path) {
    struct stat sb;
    return lstat(path, &sb) == 0;
}

/* The files of one patient, one way or the other; how many were done. */
static int turn(const char *dir, bool seal, int *bad) {
    int done = 0;
    for (size_t i = 0; i < 4; i++) {
        char path[PATH + 16], at[PATH + 300], to[PATH + 320];
        snprintf(path, sizeof(path), "%.*s%s%s", PATH, dir, i < 3 ? "/" : "", i < 3 ? SUB[i] : "");
        DIR *d = opendir(path);
        for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
            struct stat sb;
            const size_t n = sealed_name(e->d_name), l = strlen(e->d_name);
            snprintf(at, sizeof(at), "%s/%.256s", path, e->d_name);
            if (e->d_name[0] == '.' || (n != 0) == seal || lstat(at, &sb) != 0 || !S_ISREG(sb.st_mode)) continue;
            if (l > 5 && strcmp(e->d_name + l - 5, ".part") == 0) { (void)unlink(at); continue; } /* half of one */
            if (seal && i == 3 && strcmp(e->d_name, "summary.txt") == 0) { (void)unlink(at); continue; } /* it is all in the database */
            snprintf(to, sizeof(to), "%s", at);
            if (seal) strcat(to, EXT);
            else to[strlen(to) - (sizeof(EXT) - 1)] = '\0';
            const bool twice = there(to) && (seal ? fd_vault_same(to, at) : fd_vault_same(at, to)); /* stopped in between */
            if ((twice || (seal ? fd_vault_seal(at, to) : fd_vault_unseal(at, to))) && unlink(at) == 0) done++;
            else ++*bad;
        }
        if (d) closedir(d);
    }
    return done;
}

void fd_files_seal(const char *dir) {
    int bad = 0;
    if (fd_vault_on()) (void)turn(dir, true, &bad);
}

/* ponytail: on the thread that calls; one very large file holds the screen for its seconds. */
bool fd_files_turn(FdStore *store, bool seal, int *bad) {
    static DIR *d;
    char base[PATH], dir[PATH];
    struct timespec a, b;
    if (!base_dir(store, base)) return false;
    if (!d) d = opendir(base);
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        const size_t n = strspn(e->d_name, "0123456789");
        if (!n || (e->d_name[n] && e->d_name[n] != ' ')) continue;
        snprintf(dir, sizeof(dir), "%.850s/%.256s", base, e->d_name);
        if (seal && e->d_name[n]) { /* the name goes too */
            char want[PATH];
            snprintf(want, sizeof(want), "%.850s/%.*s", base, (int)n, e->d_name);
            if (!there(want) && rename(dir, want) == 0) memcpy(dir, want, sizeof(dir));
            else ++*bad;
        }
        const int done = turn(dir, seal, bad);
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (done || (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000 > 20) return true;
    }
    if (d) closedir(d);
    d = NULL;
    return false;
}

static void mirror(const char *from, const char *to, bool sealed, int *bad) {
    DIR *d = opendir(from);
    if (!d) return;
    if (mkdir(to, 0700) != 0 && errno != EEXIST) ++*bad;
    else for (struct dirent *e; (e = readdir(d)) != NULL;) {
        char a[PATH + 300], b[PATH + 300];
        struct stat sb, was;
        const char *half = strstr(e->d_name, ".part"); /* .part, .partial: not finished */
        if (e->d_name[0] == '.' || (half && (!half[5] || strcmp(half, ".partial") == 0))) continue;
        if (snprintf(a, sizeof(a), "%s/%s", from, e->d_name) >= (int)sizeof(a) ||
            snprintf(b, sizeof(b), "%s/%s", to, e->d_name) >= (int)sizeof(b)) { ++*bad; continue; }
        if (lstat(a, &sb) != 0) continue;
        if (S_ISDIR(sb.st_mode)) { mirror(a, b, sealed, bad); continue; }
        if (!S_ISREG(sb.st_mode) || (sealed && !sealed_name(a))) continue; /* it is encrypted soon */
        if (stat(b, &was) == 0 && was.st_size == sb.st_size && was.st_mtime + 2 >= sb.st_mtime) continue; /* FAT counts in 2 s */
        if (!fd_vault_copy_file(a, b) && there(a)) ++*bad;
    }
    closedir(d);
}

int fd_files_second(const char *db, const char *to) {
    char from[PATH], at[PATH], sub[PATH];
    struct stat sb;
    int bad = 0;
    const bool sealed = fd_vault_on();
    const char *cut = strrchr(db, '/'), *back = strrchr(db, '\\');
    if (back && (!cut || back > cut)) cut = back;
    const int n = cut ? (int)(cut - db) + 1 : 0;
    if (stat(to, &sb) != 0 || !S_ISDIR(sb.st_mode)) return -1;
    snprintf(at, sizeof(at), "%.800s/frontdesk-copy%s", to, sealed ? "-encrypted" : "");
    if (mkdir(at, 0700) != 0 && errno != EEXIST) return 1;
    snprintf(from, sizeof(from), "%.*sbackups", n > 800 ? 800 : n, db);
    mirror(from, at, false, &bad);
    fd_store_newest(at, db);
    snprintf(from, sizeof(from), "%.*spatients", n > 800 ? 800 : n, db);
    snprintf(sub, sizeof(sub), "%.850s/patients", at);
    mirror(from, sub, sealed, &bad);
    return bad;
}

void fd_files_tidy(FdStore *store) {
    const char *const db = fd_store_file(store);
    if (db) fd_files_tidy_at(db);
}

void fd_files_tidy_at(const char *db) {
    char at[PATH + 300];
    size_t n = strlen(db);
    while (n && db[n - 1] != '/' && db[n - 1] != '\\') n--;
    snprintf(g_open, sizeof(g_open), "%.*spatients/.open", n > 800 ? 800 : (int)n, db);
    DIR *d = opendir(g_open);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        snprintf(at, sizeof(at), "%s/%.256s", g_open, e->d_name);
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) (void)unlink(at);
    }
    if (d) closedir(d);
    if (d) (void)rmdir(g_open);
}

bool fd_files_plain(const char *path, char *out, size_t cap) {
    char enc[PATH + 8], name[300];
    size_t n = sealed_name(path);
    if (!n && there(path)) return snprintf(out, cap, "%s", path) < (int)cap;
    if (snprintf(enc, sizeof(enc), "%s%s", path, n ? "" : EXT) >= PATH || !there(enc) || !fd_vault_sealed(enc) || !g_open[0]) return false;
    if (!n) n = strlen(path);
    const size_t in = strlen(g_open) - 5; /* "C:\\clinic\\patients/" */
    const char *base = path + n, *who = strncmp(path, g_open, in) == 0 ? path + in : NULL;
    while (base > path && base[-1] != '/') base--;
    snprintf(name, sizeof(name), "%lld-%.*s", who ? strtoll(who, NULL, 10) : 0, (int)(path + n - base), base);
    (void)mkdir(g_open, 0700);
    for (int i = 0; i < 100; i++) { /* a viewer may still hold the last one */
        char num[16] = "";
        if (i) snprintf(num, sizeof(num), "%d-", i);
        if (snprintf(out, cap, "%s/%s%s", g_open, num, name) >= (int)cap) return false;
        if (there(out) ? fd_vault_same(enc, out) : fd_vault_unseal(enc, out)) return true;
        if (!there(out)) return false;
    }
    return false;
}

static int newer(const void *a, const void *b) {
    const FdFile *x = (const FdFile *)a, *y = (const FdFile *)b;
    return x->when != y->when ? (x->when < y->when) - (x->when > y->when) : strcmp(x->name, y->name);
}

int fd_files_list(const char *dir, FdFile *f, int max) {
    int n = 0;
    for (size_t i = 0; i < 4; i++) { /* the last one: beside the three folders */
        char path[PATH + 300];
        snprintf(path, sizeof(path), "%.*s/%s", PATH, dir, i < 3 ? SUB[i] : "");
        DIR *d = opendir(path);
        for (struct dirent *e; d && n < max && (e = readdir(d)) != NULL;) {
            struct stat sb;
            char at[PATH + 600];
            const int l = snprintf(f[n].name, sizeof(f[n].name), "%s%s%s", i < 3 ? SUB[i] : "",
                                   i < 3 ? "/" : "", e->d_name);
            if (e->d_name[0] == '.' || l >= (int)sizeof(f[n].name)) continue;
            snprintf(at, sizeof(at), "%.*s/%s", PATH, dir, f[n].name);
            if (lstat(at, &sb) != 0 || !S_ISREG(sb.st_mode)) continue;
            if (l > 5 && strcmp(f[n].name + l - 5, ".part") == 0) continue;
            f[n].name[sealed_name(f[n].name) ? sealed_name(f[n].name) : (size_t)l] = '\0';
            f[n++].when = sb.st_mtime;
        }
        if (d) closedir(d);
    }
    qsort(f, (size_t)n, sizeof(*f), newer);
    return n;
}

void fd_files_unquote(char *path) {
    size_t n = strlen(path), a = strspn(path, " \"'");
    while (n > a && strchr(" \"'", path[n - 1])) n--;
    memmove(path, path + a, n - a);
    path[n - a] = '\0';
#ifndef __CYGWIN__ /* macOS drags "a b" in as a\ b */
    char *to = path;
    for (const char *s = path; (*to = *s) != '\0'; s++, to++) if (*s == '\\' && s[1]) *to = *++s;
#endif
}

static bool same_file(FILE *a, const char *path) {
    FILE *b = fopen(path, "rb");
    int c = b ? 0 : 1;
    rewind(a);
    while (!c) {
        const int x = fgetc(a), y = fgetc(b);
        c = x != y;
        if (x == EOF) break;
    }
    if (b) fclose(b);
    return !c;
}

bool fd_files_add(const char *dir, const char *sub, const char *from, char *name, size_t cap) {
    char src[PATH], real[PATH], home[PATH], base[256], to[PATH + 400];
    struct stat sb;
    snprintf(src, sizeof(src), "%s", from);
    fd_files_unquote(src);
    if (stat(src, &sb) != 0 || !S_ISREG(sb.st_mode)) return false;
    fd_os_path(src, real, sizeof(real));
    fd_os_path(dir, home, sizeof(home));
    if (strncmp(real, home, strlen(home)) == 0 && real[strlen(home)] == '/') /* there already */
        return snprintf(name, cap, "%s", real + strlen(home) + 1) < (int)cap;
    snprintf(base, sizeof(base), "%.250s", strrchr(real, '/') ? strrchr(real, '/') + 1 : real);
    safe_name(base, 150);
    const char *dot = strrchr(base, '.');
    const int stem = dot && dot > base ? (int)(dot - base) : (int)strlen(base);
    const char *up = strrchr(home, '/');
    const bool seal = fd_vault_on() && up && up - home >= 9 && strncmp(up - 9, "/patients", 9) == 0;
    FILE *in = fopen(src, "rb");
    for (int i = 1; in && i < 1000; i++) {
        char num[16] = "";
        if (i > 1) snprintf(num, sizeof(num), " (%d)", i);
        if (snprintf(name, cap, "%s/%.*s%s%s", sub, stem, base, num, base + stem) >= (int)cap) break;
        snprintf(to, sizeof(to), "%s/%s", dir, name);
        if (seal && !there(to)) {
            strcat(to, EXT);
            const bool is = there(to), same = is && fd_vault_same(to, src);
            if (is && !same) continue;
            fclose(in);
            return same || fd_vault_seal(src, to);
        }
        const int fd = open(to, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0 && errno == EEXIST) {
            if (same_file(in, to)) { fclose(in); return true; }
            continue;
        }
        FILE *out = fd < 0 ? NULL : fdopen(fd, "wb");
        bool ok = out != NULL;
        char b[65536];
        rewind(in);
        for (size_t n; ok && (n = fread(b, 1, sizeof(b), in)) > 0;) ok = fwrite(b, 1, n, out) == n;
        ok = ok && !ferror(in) && fflush(out) == 0;
        if (ok) (void)fsync(fileno(out)); /* it may be the only copy of what comes next */
        if (out && fclose(out) != 0) ok = false;
        fclose(in);
        if (!ok && fd >= 0) unlink(to); /* the disk is full: no half X-ray */
        return ok;
    }
    if (in) fclose(in);
    return false;
}

/* An X-ray as a grey picture that every viewer knows. */
static bool to_bmp(const char *from, const char *to) {
    struct stat sb;
    if (stat(from, &sb) != 0) return false;
    int w = (int)lround(sqrt((double)sb.st_size / 2.0)), h = w; /* only for .raw: square */
    FILE *none = fopen("/dev/null", "w");
    uint16_t *img = none ? fd_dentcpu_load(from, &w, &h, none) : NULL;
    if (none) fclose(none);
    FILE *f = img ? fopen(to, "wb") : NULL;
    if (f) {
        const uint32_t row = ((uint32_t)w + 3) & ~3u, size = row * (uint32_t)h;
        const uint32_t head[] = { 1078 + size, 0, 1078, 40, (uint32_t)w, (uint32_t)h,
                                  1 | 8u << 16, 0, size, 2835, 2835, 256, 0 };
        fputs("BM", f);
        for (size_t i = 0; i < 13; i++)
            for (int k = 0; k < 32; k += 8) fputc((int)(head[i] >> k & 255), f);
        for (int i = 0; i < 1024; i++) fputc(i % 4 == 3 ? 0 : i / 4, f);
        for (int y = h - 1; y >= 0; y--)
            for (uint32_t x = 0; x < row; x++)
                fputc(x < (uint32_t)w ? img[(size_t)y * (size_t)w + x] >> 8 : 0, f);
    }
    bool ok = f && !ferror(f);
    if (f && fclose(f) != 0) ok = false;
    if (f && !ok) unlink(to);
    free(img);
    return ok;
}

static bool ends(const char *s, const char *const *ext) {
    const char *dot = strrchr(s, '.');
    for (; dot && *ext; ext++) if (strcasecmp(dot + 1, *ext) == 0) return true;
    return false;
}

static bool launch(const char *path) {
    const char *prog = getenv("FD_OPENER");
#ifdef __CYGWIN__
    if (!prog || !prog[0]) {
        wchar_t w[PATH];
        __typeof__(ShellExecuteW) *open_it;
        fd_win("shell32.dll", "ShellExecuteW", &open_it);
        return open_it && cygwin_conv_path(CCP_POSIX_TO_WIN_W | CCP_ABSOLUTE, path, w, sizeof(w)) == 0 &&
               (INT_PTR)open_it(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32;
    }
#endif
#ifdef __APPLE__
    if (!prog || !prog[0]) prog = "open";
#endif
    if (!prog || !prog[0]) prog = "xdg-open";
    const pid_t p = fork();
    if (p == 0) { /* twice, so that nobody has to wait for the viewer */
        if (fork() != 0) _exit(0);
        const int nul = open("/dev/null", O_RDWR);
        for (int i = 0; nul >= 0 && i < 3; i++) dup2(nul, i);
        setsid();
        execlp(prog, prog, path, (char *)NULL);
        _exit(127);
    }
    int st;
    return p > 0 && waitpid(p, &st, 0) == p;
}

bool fd_files_open(const char *path) {
    static const char *const XRAY[] = { "dcm", "raw", NULL };
    static const char *const SHOW[] = { "png", "jpg", "jpeg", "bmp", "gif", "tif", "tiff", "webp",
        "heic", "pdf", "txt", "csv", "rtf", "odt", "ods", "docx", "xlsx", NULL }; /* no macros */
    char at[PATH + 8], plain[PATH];
    struct stat sb;
    if (!fd_files_plain(path, plain, sizeof(plain)) || stat(plain, &sb) != 0) return false;
    path = plain;
    snprintf(at, sizeof(at), "%s", path);
    if (S_ISDIR(sb.st_mode)) return launch(at);
    if (ends(path, XRAY)) {
        strcat(at, ".bmp");
        if (stat(at, &sb) == 0 || to_bmp(path, at)) return launch(at);
        at[strlen(at) - 4] = '\0';
    } else if (ends(path, SHOW)) return launch(at);
    char *cut = strrchr(at, '/');
    if (cut) *cut = '\0';
    return launch(at);
}
