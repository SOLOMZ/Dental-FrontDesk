/* guard.c - all tests in one program, and what looks after them. Each block of
 * memory ends at a locked page, a freed one is locked itself, and what is left
 * at the end is listed; the compiler puts traps at array ends and overflows.
 * MSYS2's gcc has no AddressSanitizer, and a Linux system for it takes 1 GB.
 *
 *   fd_test work     one part;  fd_test guard  shows that each mistake is seen
 *
 * The Makefile renames malloc and its family to guard_... in all that it
 * compiles for the tests; SQLite only has to have given all back at the end.
 * ponytail: a read just before a block or of a value never set goes unseen, and
 * so do blocks of SQLite and Mbed TLS; AddressSanitizer on a Linux sees those. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "sqlite3.h"
#ifdef __CYGWIN__
#include <windows.h> /* its mprotect() takes nothing below 64 KB */
#endif

int test_agent(void); int test_ascii(void); int test_chat(void); int test_clinical(void);
int test_domain(void); int test_host(void); int test_safety(void); int test_vault(void); int test_send(void);
int test_work(void);
int test_lan(int argc, char **argv); int test_tui(int argc, char **argv);
int fd_host_main(int argc, char **argv); int fd_server_main(int argc, char **argv);

#define REPORT "build/test/guard.txt" /* also from programs whose output nobody sees */
#define MAGIC 0x9d5ec1a7f00dbabeull

/* Lies right before its block, so at any address. */
typedef struct __attribute__((packed)) Head {
    struct Head *prev, *next;
    void *who;
    size_t n;
    uint64_t magic; /* last: the first to go when somebody writes before the block */
} Head;

static Head *g_all;
/* A freed block stays locked until KEEP others of as many pages were freed, then
 * it is used again. [0]: more pages than SMALL, given back to the system. */
enum { SMALL = 64, KEEP = 256, CHUNK = 256 };
static struct { char *p; size_t n; void *who; } g_old[SMALL + 1][KEEP];
static unsigned g_at[SMALL + 1];
static char *g_free[SMALL + 1]; /* each begins with the address of the next */
static char *g_next;
static size_t g_left;
static size_t g_page = 4096;
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static char g_self[600];

static void lock(void) { pthread_mutex_lock(&g_mx); }
static void unlock(void) { pthread_mutex_unlock(&g_mx); }

static void bar(char *p, size_t len, bool shut) {
#ifdef __CYGWIN__
    DWORD was;
    if (VirtualProtect(p, len, shut ? PAGE_NOACCESS : PAGE_READWRITE, &was)) return;
#else
    if (mprotect(p, len, shut ? PROT_NONE : PROT_READ | PROT_WRITE) == 0) return;
#endif
    if (write(2, "GUARD: cannot lock memory\n", 26) < 0) _exit(98);
    _exit(98);
}

static void say(const char *what, size_t n, void *who) {
    char line[900], cmd[800], at[300] = "?";
    snprintf(cmd, sizeof(cmd), "addr2line -fspi -e '%s' 0x%llx 2>/dev/null", g_self, (unsigned long long)(uintptr_t)who - 1);
    FILE *p = popen(cmd, "r");
    if (p) {
        const size_t k = fread(at, 1, sizeof(at) - 1, p); /* a function in a function: several lines */
        if (k) at[at[k - 1] == '\n' ? k - 1 : k] = '\0';
        for (char *c = at; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
        pclose(p);
    }
    const int k = snprintf(line, sizeof(line), "GUARD: %s: %zu bytes, %s\n", what, n, at);
    const int fd = open(REPORT, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (write(2, line, (size_t)k) < 0 || fd < 0 || write(fd, line, (size_t)k) < 0) _exit(98);
    close(fd);
}

static void stop(const char *what, size_t n, void *who) {
    say(what, n, who);
    _exit(99);
}

static size_t room(size_t n) { return (sizeof(Head) + n + g_page - 1) / g_page * g_page; }
static size_t kind(size_t len) { return len / g_page <= SMALL ? len / g_page : 0; }
static char *map(size_t len) {
    char *b = (char *)mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return b == MAP_FAILED ? NULL : b;
}

/* len bytes with a locked page behind them */
static char *take(size_t len) {
    const size_t k = kind(len);
    char *b = g_free[k];
    if (b) {
        memcpy(&g_free[k], b, sizeof(b));
        return b;
    }
    if (k && g_left < len + g_page) {
        g_next = map(CHUNK * g_page);
        g_left = g_next ? CHUNK * g_page : 0;
    }
    if (!(b = k ? g_next : map(len + g_page))) return NULL;
    if (k) { g_next += len + g_page; g_left -= len + g_page; }
    bar(b + len, g_page, true);
    return b;
}

static void put(char *b, size_t n, void *who) {
    const size_t len = room(n), k = kind(len);
    const unsigned i = g_at[k]++ % (k ? KEEP : 16);
    char *old = g_old[k][i].p;
    bar(b, len, true);
    if (old && k) { /* the oldest */
        bar(old, len, false);
        memcpy(old, &g_free[k], sizeof(old));
        g_free[k] = old;
    } else if (old) munmap(old, room(g_old[k][i].n) + g_page);
    g_old[k][i].p = b;
    g_old[k][i].n = n;
    g_old[k][i].who = who;
}

enum { AS_IS = -1, DIRT = 0xA5 }; /* nobody may count on zeros in a new block */
static void *get(size_t n, void *who, int fill) {
    char *b = NULL;
    if (n < SIZE_MAX / 4) {
        lock();
        b = take(room(n));
        if (b) {
            Head *h = (Head *)(void *)(b + room(n) - n - sizeof(Head));
            *h = (Head){ NULL, g_all, who, n, MAGIC };
            if (g_all) g_all->prev = h;
            g_all = h;
        }
        unlock();
    }
    if (!b) { errno = ENOMEM; return NULL; }
    return fill == AS_IS ? b + room(n) - n : memset(b + room(n) - n, fill, n);
}

static Head *head(void *p, void *who) { /* of a freed one: caught() says so */
    Head *h = (Head *)(void *)((char *)p - sizeof(Head));
    if (h->magic != MAGIC) stop("not a block, or written to before its start", 0, who);
    return h;
}

static void drop(void *p, void *who) {
    if (!p) return;
    Head *h = head(p, who);
    lock();
    if (h->prev) h->prev->next = h->next;
    else g_all = h->next;
    if (h->next) h->next->prev = h->prev;
    put((char *)p + h->n - room(h->n), h->n, who);
    unlock();
}

static void *more(void *p, size_t n, void *who) { /* always moves: old pointers are noticed */
    char *q = (char *)get(n, who, p ? AS_IS : DIRT);
    if (!p || !q) return q;
    const size_t had = head(p, who)->n;
    memcpy(q, p, had < n ? had : n);
    if (n > had) memset(q + had, DIRT, n - had);
    drop(p, who);
    return q;
}

#define WHO __builtin_return_address(0)
#define APART __attribute__((noinline)) /* else WHO is the caller of the caller */
APART void *guard_malloc(size_t n) { return get(n, WHO, DIRT); }
APART void *guard_calloc(size_t k, size_t n) { return get(n && k > SIZE_MAX / n ? SIZE_MAX : k * n, WHO, 0); }
APART void *guard_realloc(void *p, size_t n) { return more(p, n, WHO); }
APART void guard_free(void *p) { drop(p, WHO); }
APART char *guard_strndup(const char *s, size_t n) {
    const size_t l = strnlen(s, n);
    char *p = (char *)get(l + 1, WHO, 0);
    return p ? (char *)memcpy(p, s, l) : NULL;
}
APART char *guard_strdup(const char *s) {
    char *p = (char *)get(strlen(s) + 1, WHO, AS_IS);
    return p ? strcpy(p, s) : NULL;
}
APART int guard_scandir(const char *dir, struct dirent ***to, int (*want)(const struct dirent *),
                        int (*order)(const struct dirent **, const struct dirent **)) {
    struct dirent **e;
    const int k = scandir(dir, &e, want, order);
    if (k < 0) return k;
    *to = (struct dirent **)get((size_t)k * sizeof(**to), WHO, 0);
    for (int i = 0; i < k; i++) {
        const size_t n = offsetof(struct dirent, d_name) + strlen(e[i]->d_name) + 1;
        void *p = get(n, WHO, AS_IS);
        if (!*to || !p) _exit(98);
        (*to)[i] = (struct dirent *)memcpy(p, e[i], n);
        free(e[i]);
    }
    free(e);
    return k;
}

static void caught(int sig, siginfo_t *si, void *ctx) {
    static volatile sig_atomic_t again;
    char *a = (char *)si->si_addr;
    (void)ctx;
    if (again++) _exit(99);
    if (sig != SIGSEGV && sig != SIGBUS) stop("a trap: array end, overflow or the like", 0, a + 1);
    for (size_t k = 0; k <= SMALL; k++)
        for (size_t i = 0; i < KEEP; i++) {
            const size_t n = g_old[k][i].n;
            const char *b = g_old[k][i].p;
            if (b && a >= b && a < b + room(n)) stop("used or freed again after it was freed here", n, g_old[k][i].who);
        }
    for (Head *h = g_all; h; h = h->next) {
        char *end = (char *)h + sizeof(Head) + h->n;
        if (a >= end && a < end + g_page) stop("used beyond its end", h->n, h->who);
    }
    stop("no memory there", 0, a);
}

/* The variables of the program, from the linker. */
#ifdef __CYGWIN__
extern char __data_start__[], __bss_end__[];
#define VARS __data_start__, __bss_end__
#elif defined(__linux__)
extern char __data_start[], _end[];
#define VARS __data_start, _end
#else
#define VARS NULL, NULL /* there everything left counts as lost */
#endif

/* Something between a and e points to them: not lost, nor what they point to. */
static void reach(const char *a, const char *e) {
    for (; a && a + sizeof(char *) <= e; a += sizeof(char *)) {
        const char *to;
        memcpy(&to, a, sizeof(to));
        for (Head *h = to ? g_all : NULL; h; h = h->next) {
            const char *b = (const char *)h + sizeof(Head);
            if (h->magic != MAGIC || to < b || to > b + h->n) continue;
            h->magic = 0;
            reach(b, b + h->n);
        }
    }
}

/* What is left, before the program ends: not in atexit(), a crash there passes
 * for success on Cygwin. */
int guard_lost(void) {
    sqlite3_shutdown(); /* what it keeps for itself; what is still open stays counted */
    const sqlite3_int64 db = sqlite3_memory_used();
    if (db) say("a database, a statement or a message of SQLite is still open", (size_t)db, NULL);
    unsigned k = db != 0;
    reach(VARS);
    for (const Head *h = g_all; h && k < 20; h = h->next)
        if (h->magic) { say("lost: never freed, and nothing points to it", h->n, h->who); k++; }
    return k ? 97 : 0;
}

/* Each mistake in a process of its own. */
static int mistake(int k) {
    static const unsigned char T[15] = { 1 };
    static volatile int zero, big = 0x7fffffff;
    char *volatile hide = (char *)guard_malloc(13); /* else the compiler's own traps see it first */
    char *p = hide;
    volatile char sink = 0;
    if (!p) return 0;
    switch (k) {
    case 0: sink = p[13 + zero]; break;
    case 1: p[13 + zero] = 1; break;
    case 2: p[zero - 1] = 1; guard_free(p); break;
    case 3: guard_free(p); sink = p[zero]; break; /* NOLINT: that is the test */
    case 4: guard_free(p); guard_free(p + zero); break;
    case 5: sink = (char)T[15 + zero]; break;
    case 6: big = big + 1; break;
    case 7: { char *q = (char *)guard_realloc(p, 20); p[zero] = 1; guard_free(q); break; }
    case 8: guard_free((char *)sqlite3_mprintf("%d", 1) + 1); break;
    case 9: hide = p = NULL; break;
    case 10: guard_free(p); hide = (char *)sqlite3_malloc(9); break;
    default: guard_free(p); /* nothing wrong */
    }
    (void)sink;
    return guard_lost();
}

static int test_guard(void) {
    static const char *const NAME[] = { "a read beyond a block", "a write beyond a block", "a write before a block",
        "use after free", "freed twice", "a read beyond an array", "an overflow", "an old pointer after realloc",
        "a pointer that is no block", "a leak", "something of SQLite left open", "and nothing where all is well" };
    int bad = 0;
    for (int k = 0; k < 12; k++) {
        int st = 0;
        fflush(stdout);
        const pid_t p = fork();
        if (p == 0) {
            if (chdir("/") != 0 || !freopen("/dev/null", "w", stderr)) _exit(1); /* no report of these */
            _exit(mistake(k));
        }
        waitpid(p, &st, 0);
        const bool ok = (st == 0) == (k == 11);
        printf("%s %s\n", ok ? "  ok  " : "  FAIL", NAME[k]);
        bad += !ok;
    }
    return bad != 0;
}

/* Its log is written back after 100 pages, not 1000: the tests stay small. */
int guard_sqlite3_open_v2(const char *path, sqlite3 **db, int flags, const char *vfs) {
    const int rc = sqlite3_open_v2(path, db, flags, vfs);
    if (rc == SQLITE_OK) sqlite3_wal_autocheckpoint(*db, 100);
    return rc;
}

static int run(const char *name, int argc, char **argv) {
#define PART(n, call) if (strncmp(name, #n, sizeof(#n) - 1) == 0) return call
    PART(agent, test_agent());
    PART(ascii, test_ascii());
    PART(chat, test_chat());
    PART(clinical, test_clinical());
    PART(domain, test_domain());
    PART(guard, test_guard());
    PART(host, test_host());
    PART(lan, test_lan(argc, argv));
    PART(safety, test_safety());
    PART(send, test_send());
    PART(tui, test_tui(argc, argv));
    PART(vault, test_vault());
    PART(work, test_work());
    PART(fd_host, fd_host_main(argc, argv));
    PART(fd_server, fd_server_main(argc, argv));
    fprintf(stderr, "fd_test agent|ascii|chat|clinical|domain|guard|host|lan|safety|tui|work\n");
    return 2;
}

int main(int argc, char **argv) {
    const char *name = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
    struct sigaction sa = { 0 };
#ifndef __CYGWIN__
    g_page = (size_t)sysconf(_SC_PAGESIZE);
#endif
    const ssize_t l = readlink("/proc/self/exe", g_self, sizeof(g_self) - 1);
    snprintf(g_self + (l > 0 ? l : 0), sizeof(g_self) - (size_t)(l > 0 ? l : 0), "%s", l > 0 ? "" : argv[0]);
    sa.sa_sigaction = caught;
    sa.sa_flags = SA_SIGINFO;
    const int S[] = { SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGFPE };
    for (size_t i = 0; i < sizeof(S) / sizeof(S[0]); i++) sigaction(S[i], &sa, NULL);
    pthread_atfork(lock, unlock, unlock);
    setvbuf(stdout, NULL, _IOLBF, 0); /* what was said before a stop is worth the most */
    if (strncmp(name, "fd_test", 7) == 0 && argc > 1) { argc--; argv++; name = argv[0]; }
    /* A crash inside a function of the system can pass by caught() and, on Cygwin, for
     * success. This file tells: only a part that comes to its end takes it away. */
    char open_[100] = "";
    if (argv[0] == name) snprintf(open_, sizeof(open_), "build/run/%.40s.unfinished", name);
    if (open_[0]) close(open(open_, O_WRONLY | O_CREAT, 0600));
    const int rc = run(name, argc, argv), left = guard_lost();
    if (open_[0]) unlink(open_);
    return rc ? rc : left;
}
