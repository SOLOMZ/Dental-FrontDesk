/* fd_vault.c - the encrypted database: see fd_vault.h. */
#include "fd_vault.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#ifdef __APPLE__
#define st_mtim st_mtimespec /* its own name for the same */
#endif

#include "fd_host.h"
#include "fd_net.h"
#include "fd_sha256.h"
#include "sqlite3.h"

enum { KEY = 73, PATH = 1100 }; /* "raw:hex:" and 64 digits, as SQLite takes it */
static char g_key[KEY];
static char g_from[PATH + 300]; /* the key file that it came from; empty after a recovery code */
#define MOST_BYTES (1024LL * 1024 * 1024) /* of a clinic that goes into memory */

void fd_vault_forget(void) { fd_wipe(g_key, sizeof(g_key)); }
bool fd_vault_on(void) { return g_key[0] != '\0'; }

/* The first value of the first row. */
static bool ask_sql(sqlite3 *db, const char *sql, char *out, size_t cap) {
    sqlite3_stmt *st = NULL;
    out[0] = '\0';
    const bool ok = sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW;
    const unsigned char *t = ok ? sqlite3_column_text(st, 0) : NULL;
    if (t) snprintf(out, cap, "%s", (const char *)t);
    sqlite3_finalize(st);
    return ok;
}

static bool there(const char *path) {
    struct stat sb;
    return stat(path, &sb) == 0;
}

bool fd_vault_sealed(const char *file) {
    char b[16], j[PATH + 16];
    bool locked = false;
    snprintf(j, sizeof(j), "%.*s-journal", PATH, file);
    if (there(j)) { /* cut off while it changed: SQLite takes that back, unless what was there before was encrypted */
        sqlite3 *db = NULL;
        if (sqlite3_open_v2(file, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK)
            locked = !ask_sql(db, "SELECT count(*) FROM sqlite_master", b, sizeof(b)) && sqlite3_errcode(db) == SQLITE_NOTADB;
        sqlite3_close(db);
    }
    FILE *f = fopen(file, "rb");
    const size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
    if (f) fclose(f);
    return locked || (n > 0 && !(n == sizeof(b) && memcmp(b, "SQLite format 3", sizeof(b)) == 0));
}

static int set_key(sqlite3 *db, const char *key) {
    return sqlite3_key(db, key, (int)strlen(key));
}

int fd_vault_sqlite(const char *file, sqlite3 **db, int flags) {
    const bool sealed = fd_vault_sealed(file);
    const int rc = sqlite3_open_v2(file, db, flags, NULL);
    return rc == SQLITE_OK && sealed && g_key[0] ? set_key(*db, g_key) : rc;
}

/* ----------------------------- the key file ----------------------------- */

static void key_path(const char *db, char *out, size_t cap) { snprintf(out, cap, "%.*s.key", PATH, db); }

/* FILE.key as a database that the password opens. "fd:" in front, because SQLite would
 * take a password that begins with raw: for a key. */
static sqlite3 *key_db(const char *path, const char *password, int flags) {
    char pw[400];
    sqlite3 *k = NULL;
    const int n = snprintf(pw, sizeof(pw), "fd:%.390s", password);
    const bool ok = sqlite3_open_v2(path, &k, flags, NULL) == SQLITE_OK &&
                    sqlite3mc_config_cipher(k, "aes256gcm", "preset", 2) == 2 && sqlite3_key(k, pw, n) == SQLITE_OK;
    fd_wipe(pw, sizeof(pw));
    if (ok) return k;
    sqlite3_close(k);
    return NULL;
}

static bool key_read(const char *path, const char *password, char out[KEY]) {
    sqlite3 *k = there(path) ? key_db(path, password, SQLITE_OPEN_READONLY) : NULL;
    const bool ok = k && ask_sql(k, "SELECT k FROM key", out, KEY) && strlen(out) == KEY - 1;
    sqlite3_close(k);
    if (!ok) fd_wipe(out, KEY);
    return ok;
}

/* Only for its owner, and really on the disk. */
static bool settled(const char *path) {
    const int fd = open(path, O_RDWR);
    const bool ok = fd >= 0 && fchmod(fd, 0600) == 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    return ok;
}

/* Under another name, flushed, read back, renamed: never half a key file. */
static bool key_write(const char *path, const char *password) {
    char tmp[PATH + 20], sql[160], back[KEY];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH + 5, path);
    (void)unlink(tmp);
    sqlite3 *k = key_db(tmp, password, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    snprintf(sql, sizeof(sql), "PRAGMA journal_mode=MEMORY;CREATE TABLE key(k TEXT);INSERT INTO key VALUES('%s')", g_key);
    bool ok = k && sqlite3_exec(k, sql, NULL, NULL, NULL) == SQLITE_OK;
    ok = sqlite3_close(k) == SQLITE_OK && ok;
    fd_wipe(sql, sizeof(sql));
    ok = ok && settled(tmp) && key_read(tmp, password, back) && strcmp(back, g_key) == 0 && rename(tmp, path) == 0;
    fd_wipe(back, sizeof(back));
    if (!ok) (void)unlink(tmp);
    return ok;
}

bool fd_vault_copy_file(const char *from, const char *to) {
    char b[65536], tmp[PATH + 420];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH + 405, to);
    FILE *in = fopen(from, "rb");
    const int fd = in ? open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
    bool ok = fd >= 0;
    for (size_t n; ok && (n = fread(b, 1, sizeof(b), in)) > 0;) ok = write(fd, b, n) == (ssize_t)n;
    ok = ok && !ferror(in) && fsync(fd) == 0;
    if (in) fclose(in);
    if (fd >= 0 && close(fd) != 0) ok = false;
    ok = ok && rename(tmp, to) == 0;
    if (!ok && fd >= 0) (void)unlink(tmp);
    return ok;
}

/* "C:/clinic/" and "clinic.db" */
static int split(const char *path, const char **name) {
    const char *cut = strrchr(path, '/'), *back = strrchr(path, '\\');
    if (back && (!cut || back > cut)) cut = back;
    *name = cut ? cut + 1 : path;
    return (int)(*name - path);
}

void fd_vault_copy_key(const char *db) {
    char from[PATH + 8], to[PATH + 40];
    const char *name;
    const int n = split(db, &name);
    key_path(db, from, sizeof(from));
    snprintf(to, sizeof(to), "%.*sbackups/%.200s.key", n > 800 ? 800 : n, db, name);
    if (fd_vault_on() && there(from)) (void)fd_vault_copy_file(from, to);
}

/* ---------------------------- the recovery code ------------------------- */

enum { RAW = 32, SUM = 3, LETTERS = (RAW + SUM) * 8 / 5 }; /* 56 */

void fd_vault_code(char out[FD_VAULT_CODE]) {
    uint8_t raw[RAW + SUM], h[32];
    char l[LETTERS + 1];
    size_t n = 0;
    for (size_t i = 0; i < RAW; i++) {
        unsigned v = 0;
        (void)sscanf(g_key + 8 + i * 2, "%2x", &v);
        raw[i] = (uint8_t)v;
    }
    fd_sha256(raw, RAW, h);
    memcpy(raw + RAW, h, SUM);
    fd_host_letters(raw, LETTERS, l);
    for (size_t i = 0; i < LETTERS; i++) {
        if (i && i % 4 == 0) out[n++] = '-';
        out[n++] = l[i];
    }
    out[n] = '\0';
    fd_wipe(raw, sizeof(raw));
    fd_wipe(l, sizeof(l));
}

static bool code_read(const char *s, char key[KEY]) {
    static const char ABC[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    uint8_t raw[RAW + SUM] = { 0 }, h[32];
    size_t n = 0;
    for (; *s; s++) {
        char c = (char)toupper((unsigned char)*s);
        if (c == '-' || c == ' ') continue;
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        const char *at = strchr(ABC, c);
        if (!at || n == LETTERS) return false;
        for (int b = 4; b >= 0; b--) {
            const size_t bit = n * 5 + (size_t)(4 - b);
            if ((at - ABC) >> b & 1) raw[bit / 8] = (uint8_t)(raw[bit / 8] | 128u >> bit % 8);
        }
        n++;
    }
    fd_sha256(raw, RAW, h);
    const bool ok = n == LETTERS && memcmp(h, raw + RAW, SUM) == 0;
    if (ok) {
        strcpy(key, "raw:hex:");
        for (size_t i = 0; i < RAW; i++) snprintf(key + 8 + i * 2, 3, "%02x", raw[i]);
    }
    fd_wipe(raw, sizeof(raw));
    return ok;
}

/* ------------------------------- opening -------------------------------- */

/* Not read-only: something cut off half way has to be taken back first. A wrong key is
 * found out before that and changes nothing. SALT becomes the start of the file then. With
 * a key like ours it means nothing, but without it the start that is there would stay, and
 * after half a decryption that says "SQLite format 3", as if the rest were not encrypted. */
#define SALT "46726f6e744465736b20656e63727970" /* "FrontDesk encryp" */

static bool fits(const char *file, const char *key) {
    sqlite3 *db = NULL;
    char v[24], salted[KEY + sizeof(SALT)];
    snprintf(salted, sizeof(salted), "%s" SALT, key);
    const bool ok = sqlite3_open_v2(file, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK &&
                    set_key(db, salted) == SQLITE_OK && ask_sql(db, "SELECT count(*) FROM sqlite_master", v, sizeof(v));
    sqlite3_close(db);
    fd_wipe(salted, sizeof(salted));
    return ok;
}

static bool take(const char *file, const char *path, const char *password) {
    char key[KEY];
    const bool ok = key_read(path, password, key) && fits(file, key);
    if (ok) memcpy(g_key, key, KEY);
    if (ok) snprintf(g_from, sizeof(g_from), "%s", path);
    fd_wipe(key, sizeof(key));
    return ok;
}

bool fd_vault_open(const char *file, const char *db, const char *secret) {
    char own[PATH + 8], path[PATH + 300], key[KEY];
    key_path(db, own, sizeof(own));
    bool ok = code_read(secret, key) && fits(file, key);
    if (ok) memcpy(g_key, key, KEY), g_from[0] = '\0';
    fd_wipe(key, sizeof(key));
    if (!ok) {
        key_path(file, path, sizeof(path));
        ok = take(file, path, secret) || (strcmp(own, path) != 0 && take(file, own, secret));
        if (ok && !there(own)) (void)fd_vault_copy_file(path, own);
    }
    /* a copy lies beside the key file of its clinic */
    const char *name;
    const int n = split(file, &name);
    char dir[PATH + 4];
    snprintf(dir, sizeof(dir), "%.*s.", n > PATH ? PATH : n, file);
    DIR *d = ok ? NULL : opendir(dir);
    for (struct dirent *e; d && !ok && (e = readdir(d)) != NULL;) {
        const size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".key") != 0) continue;
        snprintf(path, sizeof(path), "%.*s%.256s", n > PATH ? PATH : n, file, e->d_name);
        ok = strcmp(path, own) != 0 && take(file, path, secret);
        if (ok && !there(own)) (void)fd_vault_copy_file(path, own);
    }
    if (d) closedir(d);
    return ok;
}

/* The key file of a copy lies beside the clinic before that copy takes its place, where fd_vault_open finds it if the
 * power is cut in between. Files of patients from the same clinic open with that key and no other. */
static void key_new(const char *db, char *out, size_t cap) { snprintf(out, cap, "%.*s.new.key", PATH, db); }

int fd_vault_key_brought(const char *db) {
    char own[PATH + 8], to[PATH + 16];
    key_path(db, own, sizeof(own));
    key_new(db, to, sizeof(to));
    if (!fd_vault_on() || !there(own) || strcmp(g_from, own) == 0 || fits(db, g_key)) return 0;
    return !g_from[0] || fd_vault_copy_file(g_from, to) ? 1 : -1;
}

void fd_vault_key_swap(const char *db, const char *stamp) {
    char own[PATH + 8], keep[PATH + 80], to[PATH + 80];
    const char *name;
    key_new(db, to, sizeof(to));
    if (!stamp) { (void)unlink(to); return; }
    const int n = split(db, &name);
    key_path(db, own, sizeof(own));
    snprintf(to, sizeof(to), "%.*sbackups/%.200s.before-restore-%s.key", n > 800 ? 800 : n, db, name, stamp);
    (void)fd_vault_copy_file(own, to); /* the daily copies from before still need it */
    snprintf(keep, sizeof(keep), "%.*s.before-restore-%s.key", PATH, db, stamp);
    key_new(db, to, sizeof(to));
    if (rename(own, keep) == 0 && there(to)) (void)rename(to, own);
}

bool fd_vault_secret(const char *prompt, char *out, size_t cap) {
    struct termios was, raw;
    size_t n = 0;
    char c = 0;
    if (tcgetattr(0, &was) != 0) return false;
    raw = was;
    raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    fputs(prompt, stderr);
    fflush(stderr);
    if (tcsetattr(0, TCSAFLUSH, &raw) != 0) return false;
    while (read(0, &c, 1) == 1 && c != '\r' && c != '\n' && c != 3 && c != 4 && c != 27) {
        if (c == 127 || c == 8) {
            while (n && ((unsigned char)out[n - 1] & 0xC0) == 0x80) n--;
            if (n) n--;
        } else if ((unsigned char)c >= 32 && n + 1 < cap) out[n++] = c;
    }
    out[n] = '\0';
    (void)tcsetattr(0, TCSAFLUSH, &was);
    fputs("\n", stderr);
    return n > 0 && (c == '\r' || c == '\n');
}

bool fd_vault_ask(const char *file, const char *db) {
    char own[PATH + 8], pw[300], again[300], err[300];
    const char *env = getenv("FD_DB_PASSWORD");
    bool ok = false;
    key_path(db, own, sizeof(own));
    if (env && env[0]) {
        ok = fd_vault_open(file, db, env);
        if (!ok) fprintf(stderr, "FD_DB_PASSWORD does not open %s\n", file);
        (void)unsetenv("FD_DB_PASSWORD"); /* no business of the programs that we start */
        return ok;
    }
    if (!isatty(0)) {
        fprintf(stderr, "%s is encrypted: start it in a terminal, or set FD_DB_PASSWORD\n", file);
        return false;
    }
    fprintf(stderr, "\n%s\nis encrypted. Its password opens it, or the recovery code.\n"
            "البيانات مشفّرة. اكتب كلمة المرور أو رمز الاسترداد.\n", file);
    if (!there(own) && strcmp(file, db) == 0)
        fprintf(stderr, "Its key file %s is missing, so only the recovery code can open it. If there never was "
                "a password, the file is damaged: --restore brings back a copy.\n", own);
    while (!ok && fd_vault_secret("\nPassword / كلمة المرور: ", pw, sizeof(pw))) {
        ok = fd_vault_open(file, db, pw);
        if (!ok) fputs("That does not open it. / لا يفتحها.\n", stderr);
    }
    while (ok && !there(own)) { /* it was the recovery code */
        if (!fd_vault_secret("\nA new password / كلمة مرور جديدة: ", pw, sizeof(pw)) ||
            !fd_vault_secret("Once more / مرة أخرى: ", again, sizeof(again))) break; /* the code goes on working */
        if (strcmp(pw, again) != 0) fputs("They are not the same. / غير متطابقتين.\n", stderr);
        else if (!fd_vault_password(db, pw, err, sizeof(err))) fprintf(stderr, "%s\n", err);
    }
    fd_wipe(pw, sizeof(pw));
    fd_wipe(again, sizeof(again));
    return ok;
}

/* ------------------------------- changing ------------------------------- */

static bool long_enough(const char *password, char *err, size_t cap) {
    size_t n = 0;
    for (const char *p = password; *p; p++) n += ((unsigned char)*p & 0xC0) != 0x80;
    if (n < FD_VAULT_MIN) snprintf(err, cap, "The password needs 10 characters or more: a sentence is best");
    return n >= FD_VAULT_MIN;
}

int fd_vault_rekey(sqlite3 *db) { return sqlite3_rekey(db, g_key, (int)strlen(g_key)); }

/* Leaving WAL needs the file for oneself, and leaves nothing in the -wal. */
static bool alone(sqlite3 *db, char *err, size_t cap) {
    char v[24];
    if (ask_sql(db, "PRAGMA journal_mode=DELETE", v, sizeof(v)) && strcmp(v, "delete") == 0) return true;
    snprintf(err, cap, "Another program has the clinic open, or the agent is at work: close it first");
    return false;
}

/* The read takes the lock by which another program, --restore say, sees that the file is in use. */
#define WAL_AGAIN "PRAGMA journal_mode=WAL;SELECT count(*) FROM sqlite_master"

static bool sound(sqlite3 *db) {
    char v[80];
    return ask_sql(db, "PRAGMA quick_check(1)", v, sizeof(v)) && strcmp(v, "ok") == 0;
}

static bool copy_encrypt(const char *path) {
    sqlite3 *db = NULL;
    char e[200];
    if (fd_vault_sealed(path)) return true;
    const bool ok = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK && alone(db, e, sizeof(e)) &&
                    sqlite3_exec(db, "PRAGMA temp_store=MEMORY", NULL, NULL, NULL) == SQLITE_OK &&
                    fd_vault_rekey(db) == SQLITE_OK;
    sqlite3_close(db);
    return ok && fd_vault_sealed(path);
}

/* The daily copies, and what a restore has set aside; how many stayed readable. */
static int copies_encrypt(const char *file) {
    char dir[PATH], path[PATH + 300], aside[300];
    const char *name;
    const int n = split(file, &name);
    int bad = 0;
    snprintf(aside, sizeof(aside), "%.250s.before-restore-", name);
    for (int k = 0; k < 2; k++) {
        snprintf(dir, sizeof(dir), "%.*s%s", n > 900 ? 900 : n, file, k ? "backups/" : "");
        DIR *d = opendir(dir[0] ? dir : ".");
        for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
            const size_t l = strlen(e->d_name);
            const bool db = l > 3 && strcmp(e->d_name + l - 3, ".db") == 0;
            const bool part = l > 4 && (strcmp(e->d_name + l - 4, "-wal") == 0 || strcmp(e->d_name + l - 4, "-shm") == 0);
            snprintf(path, sizeof(path), "%s%.256s", dir, e->d_name);
            if (k && l > 8 && strcmp(e->d_name + l - 8, ".partial") == 0) (void)unlink(path); /* half a copy */
            else if (k ? db : !part && strncmp(e->d_name, aside, strlen(aside)) == 0) bad += !copy_encrypt(path);
        }
        if (d) closedir(d);
    }
    return bad;
}

bool fd_vault_encrypt(sqlite3 *db, const char *password, char *err, size_t cap) {
    const char *name = sqlite3_db_filename(db, "main");
    char file[PATH], own[PATH + 8];
    uint8_t raw[RAW];
    err[0] = '\0';
    if (!name || !name[0] || strlen(name) >= PATH - 300) {
        snprintf(err, cap, "This clinic is not kept in a file");
        return false;
    }
    if (fd_vault_on()) {
        snprintf(err, cap, "The clinic is encrypted already");
        return false;
    }
    if (!long_enough(password, err, cap)) return false;
    snprintf(file, sizeof(file), "%s", name);
    key_path(file, own, sizeof(own));
    const bool made = !there(own);
    if (made) {
        const int fd = open("/dev/urandom", O_RDONLY);
        const bool got = fd >= 0 && read(fd, raw, sizeof(raw)) == (ssize_t)sizeof(raw);
        if (fd >= 0) close(fd);
        strcpy(g_key, "raw:hex:");
        for (size_t i = 0; got && i < RAW; i++) snprintf(g_key + 8 + i * 2, 3, "%02x", raw[i]);
        fd_wipe(raw, sizeof(raw));
        if (!got || !key_write(own, password)) {
            fd_vault_forget();
            snprintf(err, cap, "The key file could not be written: is the disk full?");
            return false;
        }
    } else if (!key_read(own, password, g_key)) { /* older copies need this key */
        snprintf(err, cap, "There is a key from an earlier time: type the password of that time");
        return false;
    }
    bool ok = alone(db, err, cap);
    if (ok) {
        ok = sound(db) && fd_vault_rekey(db) == SQLITE_OK && sound(db);
        if (!ok) snprintf(err, cap, "It could not be encrypted: %.150s", sqlite3_errmsg(db));
    }
    if (!ok && !fd_vault_sealed(file)) { /* as before */
        fd_vault_forget();
        if (made) (void)unlink(own);
    }
    (void)sqlite3_exec(db, WAL_AGAIN, NULL, NULL, NULL);
    if (!ok) return false;
    const int bad = copies_encrypt(file);
    if (bad) snprintf(err, cap, "%d older copies in \"backups\" could not be encrypted: delete them", bad);
    fd_vault_copy_key(file);
    return true;
}

bool fd_vault_decrypt(sqlite3 *db, char *err, size_t cap) {
    if (!fd_vault_on()) {
        snprintf(err, cap, "The clinic is not encrypted");
        return false;
    }
    bool ok = alone(db, err, cap);
    if (ok) {
        ok = sound(db) && sqlite3_rekey(db, NULL, 0) == SQLITE_OK && sound(db);
        if (!ok) snprintf(err, cap, "It could not be decrypted: %.150s", sqlite3_errmsg(db));
    }
    if (ok) fd_vault_forget();
    (void)sqlite3_exec(db, WAL_AGAIN, NULL, NULL, NULL);
    return ok;
}

/* ---------------------------- single files ------------------------------ */

/* "C:/clinic/patients/1001/xrays/left.dcm": 1001. 0 = it lies in no patient's folder. */
static long long whose(const char *path) {
    long long n = 0;
    for (const char *p = path; (p = strstr(p, "patients")) != NULL; p += 8)
        if ((p == path || strchr("/\\", p[-1])) && (p[8] == '/' || p[8] == '\\')) n = strtoll(p + 9, NULL, 10);
    return n;
}

/* All of it to out, or against what in holds. Not if somebody has put it into another patient's
 * folder; ponytail: a file from before 2026-12-31 does not say whose it is and passes. */
static bool pour(const char *sealed, FILE *out, FILE *in) {
    static _Thread_local char b[65536];
    char who[24];
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    bool ok = fd_vault_sqlite(sealed, &db, SQLITE_OPEN_READONLY) == SQLITE_OK &&
              (!ask_sql(db, "SELECT n FROM who WHERE n>0", who, sizeof(who)) || !whose(sealed) || atoll(who) == whose(sealed)) &&
              sqlite3_prepare_v2(db, "SELECT b FROM f ORDER BY rowid", -1, &st, NULL) == SQLITE_OK;
    int rc = SQLITE_DONE;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const void *p = sqlite3_column_blob(st, 0);
        const size_t n = (size_t)sqlite3_column_bytes(st, 0);
        ok = p && n <= sizeof(b) && (out ? fwrite(p, 1, n, out) == n : fread(b, 1, n, in) == n && memcmp(b, p, n) == 0);
    }
    ok = ok && rc == SQLITE_DONE && (out ? fflush(out) == 0 : fgetc(in) == EOF && !ferror(in));
    sqlite3_finalize(st);
    sqlite3_close(db);
    return ok;
}

bool fd_vault_same(const char *sealed, const char *plain) {
    FILE *in = fopen(plain, "rb");
    const bool ok = in && pour(sealed, NULL, in);
    if (in) fclose(in);
    return ok;
}

/* On the disk, with the date of from, under its real name. */
static bool settle(const char *tmp, const char *from, const char *to) {
    struct stat sb;
    const int fd = open(tmp, O_RDWR);
    const bool ok = fd >= 0 && stat(from, &sb) == 0 &&
                    futimens(fd, (struct timespec[2]){ sb.st_mtim, sb.st_mtim }) == 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    return ok && !there(to) && rename(tmp, to) == 0; /* ponytail: one program writes there at a time */
}

bool fd_vault_seal(const char *from, const char *to) {
    static _Thread_local char b[65536];
    char tmp[PATH + 700], sql[160];
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    snprintf(sql, sizeof(sql), "PRAGMA journal_mode=OFF;PRAGMA synchronous=OFF;BEGIN;CREATE TABLE f(b BLOB);CREATE TABLE who(n INTEGER);"
             "INSERT INTO who VALUES(%lld)", whose(to));
    if (!fd_vault_on() || snprintf(tmp, sizeof(tmp), "%s.part", to) >= (int)sizeof(tmp)) return false;
    (void)unlink(tmp);
    FILE *in = fopen(from, "rb");
    bool ok = in && sqlite3_open_v2(tmp, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK &&
              chmod(tmp, 0600) == 0 && set_key(db, g_key) == SQLITE_OK &&
              sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK &&
              sqlite3_prepare_v2(db, "INSERT INTO f VALUES(?)", -1, &st, NULL) == SQLITE_OK;
    for (size_t n; ok && (n = fread(b, 1, sizeof(b), in)) > 0;)
        ok = sqlite3_bind_blob(st, 1, b, (int)n, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(st) == SQLITE_DONE &&
             sqlite3_reset(st) == SQLITE_OK;
    ok = ok && !ferror(in);
    sqlite3_finalize(st);
    ok = ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK;
    sqlite3_close(db);
    if (in) fclose(in);
    ok = ok && fd_vault_sealed(tmp) && fd_vault_same(tmp, from) && settle(tmp, from, to);
    if (!ok) (void)unlink(tmp);
    return ok;
}

bool fd_vault_unseal(const char *from, const char *to) {
    char tmp[PATH + 700];
    if (!fd_vault_on() || snprintf(tmp, sizeof(tmp), "%s.part", to) >= (int)sizeof(tmp)) return false;
    (void)unlink(tmp);
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
    FILE *out = fd < 0 ? NULL : fdopen(fd, "wb");
    bool ok = out && pour(from, out, NULL);
    if (out && fclose(out) != 0) ok = false;
    ok = ok && settle(tmp, from, to);
    if (!ok) (void)unlink(tmp);
    return ok;
}

/* ------------------------------- packing -------------------------------- */

/* A compressor for databases. It guesses each bit from what followed the same bytes before, in
 * several contexts at once, and writes down only how far the guesses were off (context mixing):
 * slow, and smaller than any zip. Whole numbers only: another computer has to guess the same. */
enum { CTX = 9, IN = CTX + 3, MIX = 3, CELL = 16, LEN = 64, SEEN = 1 << 20 };

typedef struct {
    const uint8_t *b;                      /* what came so far, */
    size_t   at, match, size;              /* so many bytes; what looks like now; bytes in table */
    uint32_t len, c0, word, h[CTX];        /* how long it has matched; bits of this byte, a 1 in front */
    uint8_t *table, *cell[CTX];            /* CELL bytes: a check, and a history for each of 15 nodes */
    uint32_t *last;                        /* where these six bytes were seen last */
    uint8_t  next[256][2];
    uint16_t sure[CTX][256], run[LEN * 2]; /* how likely a 1 is after a history, after a match */
    uint16_t late[2][65536 * 33], *fix[2]; /* what the last guess was worth */
    int      in[IN], w[MIX][LEN * 256][IN], p[MIX], sel[MIX], mid;
    int16_t  stretch[4096];
} Pack;

static int squash(int d) { /* 4096 / (1 + e^(-d/256)) */
    static const int16_t P[] = { 1, 2, 3, 6, 10, 16, 27, 45, 73, 120, 194, 310, 488, 747, 1101, 1546, 2047, 2549, 2994, 3348, 3607,
                                 3785, 3901, 3975, 4024, 4050, 4068, 4079, 4085, 4089, 4092, 4093, 4094 };
    if (d > 2047) return 4095;
    if (d < -2047) return 1;
    const int w = d & 127, i = (d + 2048) >> 7;
    return (P[i] * (128 - w) + P[i + 1] * w + 64) >> 7;
}

/* A history: how many zeros and ones a context has seen, and which came last. */
static void histories(Pack *m) {
    static const uint8_t MOST[] = { 40, 22, 12, 8, 6, 5 };
    int seen[256][3], n = 0;
    for (int a = 0; a <= 40; a++)
        for (int b = 0; b <= 40; b++)
            for (int y = 0; y < 2; y++) {
                const int few = a < b ? a : b, many = a < b ? b : a;
                if (few > 5 || many > MOST[few] || (few == 0 && y != (b > 0))) continue;
                seen[n][0] = a, seen[n][1] = b, seen[n++][2] = y;
            }
    for (int s = 0; s < n; s++) {
        for (int y = 0; y < 2; y++) {
            int c[2] = { seen[s][0], seen[s][1] }, to = n;
            if (c[!y] > 2) c[!y] = 2 + c[!y] / 5; /* what was long ago counts less */
            for (c[y]++; to == n; c[y]--) /* or the nearest there is */
                for (to = 0; to < n && !(seen[to][0] == c[0] && seen[to][1] == c[1] && seen[to][2] == y);) to++;
            m->next[s][y] = (uint8_t)to;
        }
        for (int i = 0; i < CTX; i++) m->sure[i][s] = (uint16_t)((seen[s][1] * 2 + 1) * 65535 / ((seen[s][0] + seen[s][1]) * 2 + 2));
    }
}

static void pack_free(Pack *m) {
    if (m) free(m->table), free(m->last);
    free(m);
}

static Pack *pack_new(const uint8_t *b, size_t n) {
    Pack *const m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->b = b;
    for (m->size = 1u << 20; m->size < n * 16 && m->size < 64u << 20;) m->size *= 2;
    m->table = calloc(1, m->size);
    m->last = calloc(SEEN, sizeof(*m->last));
    if (!m->table || !m->last) return pack_free(m), NULL;
    histories(m);
    for (int d = -2047, i = 0; i < 4096; d++)
        for (const int to = d < 2047 ? squash(d) : 4095; i <= to; i++) m->stretch[i] = (int16_t)(d < 2047 ? d : 2047);
    for (int i = 0; i < LEN * 2; i++) m->run[i] = i & 1 ? 60000 : 5535;
    for (int k = 0; k < MIX; k++)
        for (int j = 0; j < LEN * 256; j++)
            for (int i = 0; i <= CTX; i++) m->w[k][j][i] = 1 << 14;
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 65536 * 33; i++) m->late[k][i] = (uint16_t)(squash((i % 33 - 16) * 128) * 16);
    return m;
}

/* The cell of this context for this half of the byte: its own, or the emptier of two. */
static uint8_t *cell(Pack *m, uint32_t h) {
    h *= 0x9E3779B1u;
    const uint8_t check = (uint8_t)(h >> 24);
    const size_t at = (h ^ h >> 15) * (size_t)CELL & (m->size - 1);
    uint8_t *const a = m->table + at, *const b = m->table + (at ^ CELL), *const c = a[1] <= b[1] ? a : b;
    if (a[0] == check) return a;
    if (b[0] == check) return b;
    memset(c, 0, CELL);
    c[0] = check;
    return c;
}

static uint32_t back(const Pack *m, size_t i) { return m->at >= i ? m->b[m->at - i] : 0; }

static void contexts(Pack *m) { /* at the start of a byte */
    const uint32_t c1 = back(m, 1), c4 = c1 | back(m, 2) << 8 | back(m, 3) << 16 | back(m, 4) << 24,
                   c8 = back(m, 5) | back(m, 6) << 8 | back(m, 7) << 16 | back(m, 8) << 24;
    m->word = (c1 | 32) - 'a' < 26 || c1 > 127 ? (m->word + c1 + 1) * 0x2F0B4C47u : 0;
    const uint32_t c[CTX] = { c1, c4 & 0xFFFF, c4 & 0xFFFFFF, c4, c4 ^ (c8 & 0xFFFF) * 0x3D4D51CBu, m->word ^ c1, c4 & 0xFFFF00,
                              c4 & 0xFFFF0000u, c4 ^ c8 * 0x2C1B3C6Du };
    for (uint32_t i = 0; i < CTX; i++) m->h[i] = (c[i] + i + 1) * 0x9E3779B1u ^ ((c[i] + i) >> 13) * 0x85EBCA6Bu ^ i << 28;
    if (m->len) m->len++, m->match++;
    if (m->at < 6) return;
    uint32_t *const l = &m->last[(c4 * 0x2F0B4C47u ^ (c8 & 0xFFFF) * 0x9E3779B1u) >> 12];
    if (!m->len) {
        m->match = *l;
        while (m->len < 400 && m->match > m->len && m->b[m->match - 1 - m->len] == m->b[m->at - 1 - m->len]) m->len++;
        if (m->len < 6) m->len = 0;
    }
    *l = (uint32_t)m->at;
}

static uint32_t node(const Pack *m, int bit) { return bit < 4 ? m->c0 : 1u << (bit - 4) | (m->c0 & ((1u << (bit - 4)) - 1)); }

/* How likely is a 1 now, of 4096? */
static uint32_t guess(Pack *m, int bit) {
    if (bit == 0) contexts(m);
    if (bit % 4 == 0)
        for (int i = 0; i < CTX; i++) m->cell[i] = cell(m, m->h[i] + m->c0 * 0x1F35A7BDu);
    if (m->len && (m->b[m->match] | 256u) >> (8 - bit) != m->c0) m->len = 0;
    const uint32_t far = m->len < 32 ? m->len : 32 + (m->len - 32) / 16, l = far < LEN ? far : LEN - 1;
    const int one = m->len ? m->b[m->match] >> (7 - bit) & 1 : 0;
    for (int i = 0; i < CTX; i++) {
        const uint8_t s = m->cell[i][node(m, bit)];
        m->in[i] = s ? m->stretch[m->sure[i][s] >> 4] : 0; /* 0 = never seen: no opinion */
    }
    m->mid = m->len ? (int)l * 2 + one : -1;
    m->in[CTX] = m->len ? m->stretch[m->run[m->mid] >> 4] : 0;
    m->in[CTX + 1] = (one ? 16 : -16) * (int)l;
    m->in[CTX + 2] = 256;
    m->sel[0] = (int)m->c0;
    m->sel[1] = (int)l * 8 + bit;
    m->sel[2] = (int)back(m, 1) + 256 * bit;
    int st = 0, late = 0;
    for (int k = 0; k < MIX; k++) {
        int64_t sum = 0;
        for (int i = 0; i < IN; i++) sum += (int64_t)m->in[i] * m->w[k][m->sel[k]][i];
        sum >>= 16;
        const int d = sum > 2047 ? 2047 : sum < -2047 ? -2047 : (int)sum;
        m->p[k] = squash(d);
        st += d;
    }
    st /= MIX;
    const int at = (st + 2048) * 32, w = at & 4095;
    const uint32_t x = m->c0 | back(m, 1) << 8, y[2] = { x, ((x | back(m, 2) << 16) * 0x9E3779B1u) >> 16 };
    for (int k = 0; k < 2; k++) {
        uint16_t *const e = &m->late[k][y[k] * 33 + (uint32_t)(at >> 12)];
        m->fix[k] = e + (w >= 2048);
        late += (e[0] * (4096 - w) + e[1] * w) >> 16;
    }
    const int p = (squash(st) * 2 + late + 2) >> 2;
    return (uint32_t)(p < 1 ? 1 : p > 4095 ? 4095 : p);
}

static uint16_t toward(uint16_t p, int y, int slow) { return (uint16_t)(p + ((y ? 65535 : 0) - p) / slow); }

static void learn(Pack *m, int bit, int y) {
    for (int i = 0; i < CTX; i++) {
        uint8_t *const s = &m->cell[i][node(m, bit)];
        m->sure[i][*s] = toward(m->sure[i][*s], y, 128);
        *s = m->next[*s][y];
    }
    if (m->mid >= 0) m->run[m->mid] = toward(m->run[m->mid], y, 128);
    for (int k = 0; k < 2; k++) *m->fix[k] = toward(*m->fix[k], y, 64);
    for (int k = 0; k < MIX; k++)
        for (int i = 0; i < IN; i++) m->w[k][m->sel[k]][i] += (m->in[i] * (((y << 12) - m->p[k]) * 16) + 0x8000) >> 16;
    m->c0 = m->c0 << 1 | (uint32_t)y;
}

/* n bytes of plain into packed, which has room for cap, or back again. How many bytes packed has; 0 = no room. */
static size_t squeeze(uint8_t *plain, size_t n, uint8_t *packed, size_t cap, bool open) {
    Pack *const m = pack_new(plain, n);
    uint32_t low = 0, high = 0xFFFFFFFFu, code = 0;
    size_t k = 0;
    bool ok = m != NULL;
    for (; open && k < 4; k++) code = code << 8 | (k < cap ? packed[k] : 0u);
    for (; ok && m->at < n; m->at++) {
        m->c0 = 1;
        for (int bit = 0; bit < 8; bit++) {
            const uint32_t mid = low + ((high - low) >> 12) * guess(m, bit);
            const int y = open ? code <= mid : plain[m->at] >> (7 - bit) & 1;
            if (y) high = mid;
            else low = mid + 1;
            learn(m, bit, y);
            for (; ((low ^ high) & 0xFF000000u) == 0; low <<= 8, high = high << 8 | 255, k++) {
                if (open) code = code << 8 | (k < cap ? packed[k] : 0u);
                else if (k + 4 < cap) packed[k] = (uint8_t)(high >> 24);
                else ok = false;
            }
        }
        if (open) plain[m->at] = (uint8_t)m->c0;
    }
    for (int i = 0; ok && !open && i < 4; i++, k++) packed[k] = (uint8_t)(low >> (24 - 8 * i));
    pack_free(m);
    return ok ? k : 0;
}

/* The one row of the file, opened with its key: NULL = the wrong key, or damaged. */
static uint8_t *image(const char *from, const char *key, size_t *n) {
    sqlite3 *k = there(from) ? key_db(from, key, SQLITE_OPEN_READONLY) : NULL;
    sqlite3_stmt *st = NULL;
    uint8_t *b = NULL;
    char sum[65];
    if (k && sqlite3_prepare_v2(k, "SELECT b, n, sum FROM pack", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
        const void *const packed = sqlite3_column_blob(st, 0);
        const sqlite3_int64 size = sqlite3_column_int64(st, 1);
        const unsigned char *const want = sqlite3_column_text(st, 2);
        /* a few bytes that claim to be a gigabyte would keep the program busy for a quarter of an hour */
        *n = size > 0 && size <= MOST_BYTES && size <= (4 << 20) + 256LL * sqlite3_column_bytes(st, 0) ? (size_t)size : 0;
        b = *n && packed && want ? sqlite3_malloc64(*n) : NULL;
        if (b) (void)squeeze(b, *n, (uint8_t *)(uintptr_t)packed, (size_t)sqlite3_column_bytes(st, 0), true);
        if (b) fd_sha256_hex(b, *n, sum);
        if (b && strcmp((const char *)want, sum) != 0) sqlite3_free(b), b = NULL;
    }
    sqlite3_finalize(st);
    sqlite3_close(k);
    return b;
}

/* A database in memory from its bytes, which it takes over. */
static sqlite3 *in_memory(uint8_t *b, size_t n) {
    sqlite3 *m = NULL;
    if (b && n > 100) b[18] = b[19] = 1; /* there is no -wal in memory */
    if (b && sqlite3_open_v2(":memory:", &m, SQLITE_OPEN_READWRITE | SQLITE_OPEN_URI, NULL) == SQLITE_OK &&
        sqlite3_deserialize(m, "main", b, (sqlite3_int64)n, (sqlite3_int64)n,
                            SQLITE_DESERIALIZE_FREEONCLOSE | SQLITE_DESERIALIZE_RESIZEABLE) == SQLITE_OK &&
        sqlite3_exec(m, "PRAGMA temp_store=MEMORY", NULL, NULL, NULL) == SQLITE_OK) return m; /* or VACUUM writes it to the disk, readable */
    sqlite3_close(m);
    return NULL;
}

/* Indexes say nothing new and are a tenth of the size. Who opens the copy has its own; fd_index is for a FrontDesk from
 * before 2026-12-31, which makes them from that. */
static bool indexes_drop(sqlite3 *m) {
    char sql[600];
    if (sqlite3_exec(m, "CREATE TABLE fd_index AS SELECT name, sql FROM sqlite_master WHERE type='index' AND sql IS NOT NULL",
                     NULL, NULL, NULL) != SQLITE_OK) return false;
    while (ask_sql(m, "SELECT printf('DROP INDEX \"%w\"',name) FROM fd_index WHERE name IN(SELECT name FROM sqlite_master) LIMIT 1", sql, sizeof(sql)))
        if (sqlite3_exec(m, sql, NULL, NULL, NULL) != SQLITE_OK) return false;
    return true;
}

bool fd_vault_new_key(char out[FD_PACK_KEY]) {
    uint8_t raw[15];
    char l[25];
    const int fd = open("/dev/urandom", O_RDONLY);
    const bool ok = fd >= 0 && read(fd, raw, sizeof(raw)) == (ssize_t)sizeof(raw);
    if (fd >= 0) close(fd);
    out[0] = '\0';
    if (!ok) return false;
    fd_host_letters(raw, 24, l);
    snprintf(out, FD_PACK_KEY, "%.4s-%.4s-%.4s-%.4s-%.4s-%.4s", l, l + 4, l + 8, l + 12, l + 16, l + 20);
    fd_wipe(raw, sizeof(raw));
    fd_wipe(l, sizeof(l));
    return true;
}

bool fd_vault_pack(const char *db, const char *to, const char *key, char *err, size_t cap) {
    char tmp[PATH + 20], sum[65] = "";
    int none = 0;
    sqlite3 *live = NULL, *m = NULL, *k = NULL;
    sqlite3_stmt *st = NULL;
    sqlite3_int64 size = 0;
    size_t n = 0, got = 0;
    if (!long_enough(key, err, cap)) return false;
    if (there(to) || snprintf(tmp, sizeof(tmp), "%s.part", to) >= (int)sizeof(tmp)) {
        snprintf(err, cap, "%.200s is there already", to);
        return false;
    }
    /* as it is at this moment, even if somebody goes on writing */
    uint8_t *b = fd_vault_sqlite(db, &live, SQLITE_OPEN_READONLY) == SQLITE_OK && sqlite3_busy_timeout(live, 5000) == SQLITE_OK &&
                 sqlite3_exec(live, "BEGIN;SELECT count(*) FROM patients", NULL, NULL, NULL) == SQLITE_OK
                 ? sqlite3_serialize(live, "main", &size, 0) : NULL;
    sqlite3_close(live);
    m = in_memory(b, (size_t)size);
    /* what was deleted, the answers kept to save time, the room for a cipher: none of that */
    b = m && sound(m) && sqlite3_exec(m, "DELETE FROM llm_cache", NULL, NULL, NULL) == SQLITE_OK && indexes_drop(m) &&
                sqlite3_file_control(m, "main", SQLITE_FCNTL_RESERVE_BYTES, &none) == SQLITE_OK && sqlite3_exec(m, "VACUUM", NULL, NULL, NULL) == SQLITE_OK
        ? sqlite3_serialize(m, "main", &size, 0) : NULL;
    sqlite3_close(m);
    if (size <= MOST_BYTES) n = (size_t)size;
    uint8_t *const packed = b && n ? malloc(n + n / 8 + 64) : NULL;
    if (packed) got = squeeze(b, n, packed, n + n / 8 + 64, false);
    if (packed) fd_sha256_hex(b, n, sum);
    sqlite3_free(b);
    if (!got) {
        free(packed);
        snprintf(err, cap, "The clinic could not be packed: too little memory, or the database is damaged");
        return false;
    }
    (void)unlink(tmp);
    k = key_db(tmp, key, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    bool ok = k && sqlite3_exec(k, "PRAGMA journal_mode=OFF;CREATE TABLE pack(n INTEGER, sum TEXT, b BLOB)", NULL, NULL, NULL) == SQLITE_OK &&
              sqlite3_prepare_v2(k, "INSERT INTO pack VALUES(?,?,?)", -1, &st, NULL) == SQLITE_OK &&
              sqlite3_bind_int64(st, 1, size) == SQLITE_OK && sqlite3_bind_text(st, 2, sum, -1, SQLITE_STATIC) == SQLITE_OK &&
              sqlite3_bind_blob64(st, 3, packed, got, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    ok = sqlite3_close(k) == SQLITE_OK && ok;
    free(packed);
    ok = ok && settled(tmp);
    if (!ok) snprintf(err, cap, "cannot write %.200s", to);
    else {
        b = image(tmp, key, &n); /* a copy that nobody has read back is none */
        ok = b != NULL && !there(to) && rename(tmp, to) == 0;
        sqlite3_free(b);
        if (!ok) snprintf(err, cap, "The copy could not be read back: is the disk damaged?");
    }
    if (!ok) (void)unlink(tmp);
    return ok;
}

sqlite3 *fd_vault_unpack(const char *from, const char *key, char *err, size_t cap) {
    char made[FD_PACK_KEY], v[24];
    size_t n = 0, l = 0;
    if (!there(from)) {
        snprintf(err, cap, "%.200s is not there", from);
        return NULL;
    }
    uint8_t *b = image(from, key, &n);
    for (const char *p = key; !b && *p && l < sizeof(made); p++) { /* one of ours, written down and typed in small letters */
        const char c = (char)toupper((unsigned char)*p);
        if (c == '-' || c == ' ') continue;
        if (l % 5 == 4) made[l++] = '-';
        if (l < sizeof(made)) made[l++] = (char)(c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c);
    }
    if (!b && l == FD_PACK_KEY - 1) {
        made[l] = '\0';
        if (strcmp(made, key) != 0) b = image(from, made, &n);
    }
    fd_wipe(made, sizeof(made));
    if (!b) {
        snprintf(err, cap, "This key does not open it, or the file is damaged");
        return NULL;
    }
    sqlite3 *m = in_memory(b, n);
    if (m && sound(m) && ask_sql(m, "SELECT 1 FROM pragma_table_list WHERE type='table' AND name='patients'", v, sizeof(v))) return m;
    snprintf(err, cap, "It opens, but there is no usable clinic in it");
    sqlite3_close(m);
    return NULL;
}

sqlite3 *fd_vault_unpack_ask(const char *from, char *err, size_t cap) {
    char key[300];
    const char *const env = getenv("FD_PACK_KEY");
    sqlite3 *m = NULL;
    if (env && env[0]) {
        m = fd_vault_unpack(from, env, err, cap);
        (void)unsetenv("FD_PACK_KEY");
        return m;
    }
    snprintf(err, cap, "%.200s needs its key: start it in a terminal, or set FD_PACK_KEY", from);
    while (!m && isatty(0) && fd_vault_secret("\nKey of this copy / مفتاح هذه النسخة: ", key, sizeof(key)))
        if (!(m = fd_vault_unpack(from, key, err, cap))) fprintf(stderr, "%s\n", err);
    fd_wipe(key, sizeof(key));
    return m;
}

bool fd_vault_right(const char *db, const char *password) {
    char own[PATH + 8], key[KEY];
    key_path(db, own, sizeof(own));
    const bool ok = key_read(own, password, key) && strcmp(key, g_key) == 0;
    fd_wipe(key, sizeof(key));
    return ok;
}

bool fd_vault_password(const char *db, const char *password, char *err, size_t cap) {
    char own[PATH + 8];
    err[0] = '\0';
    if (!long_enough(password, err, cap)) return false;
    key_path(db, own, sizeof(own));
    if (!fd_vault_on() || !key_write(own, password)) {
        snprintf(err, cap, "The key file could not be written: is the disk full?");
        return false;
    }
    fd_vault_copy_key(db);
    return true;
}
