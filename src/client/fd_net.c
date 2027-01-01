/* fd_net.c - curl child process and event streams. See fd_net.h. */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#include <windows.h>
#include <sys/cygwin.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "fd_net.h"
#include "fd_voice.h"

#if defined(_WIN32) || defined(__CYGWIN__)
/* "C:\dir\file.exe" -> "/c/dir/file.exe" (cygwin exec wants posix paths). */
static void win_to_cyg(char *out, size_t cap, const char *win) {
    if (cap < 4 || win[1] != ':') {
        snprintf(out, cap, "%s", win);
        return;
    }
    size_t o = 0;
    out[o++] = (char)(win[0] | 0x20); /* 'C' -> 'c' */
    out[o++] = ':';                    /* drive colon is REQUIRED: cygwin
                                       * only treats "c:/..." as a drive path */
    out[o++] = '/';
    const char *p = win + 2;
    if (*p == '\\' || *p == '/') p++; /* skip drive separator (no 'c://Users') */
    for (; *p != '\0' && o + 1 < cap; p++) out[o++] = (*p == '\\') ? '/' : *p;
    out[o] = '\0';
}
#endif

void fd_exe_dir(char *out, size_t cap) {
    out[0] = '\0';
#if defined(_WIN32) || defined(__CYGWIN__)
    char win[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, win, (DWORD)sizeof(win));
    if (n > 0 && n < sizeof(win)) {
        win[n] = '\0';
        win_to_cyg(out, cap, win);
    }
#elif defined(__APPLE__)
    uint32_t n = (uint32_t)cap;
    if (_NSGetExecutablePath(out, &n) != 0) out[0] = '\0';
#else
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    out[n > 0 ? n : 0] = '\0';
#endif
    char *slash = strrchr(out, '/');
    if (slash) *slash = '\0';
    else out[0] = '\0';
}

void fd_os_path(const char *p, char *out, size_t cap) {
#ifdef __CYGWIN__
    wchar_t w[600];
    if (cygwin_conv_path(CCP_POSIX_TO_WIN_W | CCP_ABSOLUTE, p, w, sizeof(w)) == 0 &&
        WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0) {
        for (char *c = out; *c; c++) if (*c == '\\') *c = '/';
        return;
    }
#else
    char real[4096];
    if (realpath(p, real) && strlen(real) < cap) { strcpy(out, real); return; }
#endif
    snprintf(out, cap, "%s", p);
}

size_t fd_model_dirs(char dir[FD_MODEL_DIRS][640]) {
    static const char *const SUB[] = { "models", ".lmstudio/models" };
    char exe[600];
    const char *base[] = { exe, "D:", getenv("USERPROFILE"), getenv("HOME") };
    struct stat st[FD_MODEL_DIRS];
    size_t n = 0;
    fd_exe_dir(exe, sizeof(exe));
#ifndef __CYGWIN__
    base[1] = base[2] = NULL;
#endif
    for (size_t s = 0; s < 2; s++)
        for (size_t i = s * 2; i < 4 && n < FD_MODEL_DIRS; i++) {
            if (!base[i] || !base[i][0]) continue;
            snprintf(dir[n], sizeof(dir[n]), "%.600s/%s", base[i], i == 1 ? "MODELS" : SUB[s]);
            for (char *c = dir[n]; *c; c++) if (*c == '\\') *c = '/';
            if (stat(dir[n], &st[n]) != 0 || !S_ISDIR(st[n].st_mode)) continue;
            bool twice = false; /* HOME is often the same folder */
            for (size_t k = 0; k < n; k++)
                twice = twice || (st[k].st_ino == st[n].st_ino && st[k].st_dev == st[n].st_dev);
            if (!twice) n++;
        }
    return n;
}

/* ---------------------------- what may leave ---------------------------- */

static char g_off[1200];     /* the file that means: disconnected */
static atomic_bool g_cut;    /* the same, where no file can say it */
static atomic_bool g_any;    /* ordinary TLS will do as well */

void fd_offline_at(const char *db) {
    char os[1100] = "";
    if (db) fd_os_path(db, os, sizeof(os));
    snprintf(g_off, sizeof(g_off), os[0] ? "%s.offline" : "%s", os);
    if (os[0]) (void)setenv("FD_OFFLINE", g_off, 1); /* fd_voice and fd_host ask there */
}

bool fd_offline(void) {
    const char *const f = g_off[0] ? g_off : getenv("FD_OFFLINE");
    struct stat sb;
    if (atomic_load(&g_cut)) return true;
    /* a file that cannot be asked for counts as there */
    return f && f[0] && (stat(f, &sb) == 0 || (errno != ENOENT && errno != ENOTDIR));
}

bool fd_offline_set(bool on) {
    bool ok = false;
    if (on) {
        FILE *f = g_off[0] ? fopen(g_off, "wb") : NULL;
        ok = f && fputs("FrontDesk is disconnected: nothing leaves this computer. Ctrl+X in FrontDesk "
                        "connects it again.\n", f) >= 0;
        if (f && fclose(f) != 0) ok = false;
        atomic_store(&g_cut, !ok); /* then it holds for this program alone */
    } else {
        ok = !g_off[0] || unlink(g_off) == 0 || errno == ENOENT;
        if (ok) atomic_store(&g_cut, false);
    }
    return ok;
}

void fd_net_any(bool any) { atomic_store(&g_any, any); }

bool fd_url_here(const char *url) {
    static const char *const ME[] = { "127.0.0.1", "localhost", "[::1]" };
    const char *p = strncmp(url, "http://", 7) == 0 ? url + 7 : strncmp(url, "https://", 8) == 0 ? url + 8 : "";
    for (size_t i = 0; i < 3; i++) {
        const size_t n = strlen(ME[i]);
        if (strncmp(p, ME[i], n) != 0) continue;
        p += n;
        if (*p == ':') p += 1 + strspn(p + 1, "0123456789");
        return *p == '\0' || *p == '/'; /* not 127.0.0.1.example.com, not 127.0.0.1:1@example.com */
    }
    return false;
}

/* -------------------------------- curl --------------------------------- */

void fd_curl_opt(FdStr *cfg, const char *name, const char *val) {
    str_add(cfg, name);
    str_add(cfg, " = \"");
    /* One option per line, so line breaks are escaped: replayed model turns
     * keep the server's own pretty-printing. */
    while (*val) {
        const size_t n = strcspn(val, "\"\\\n\r");
        str_addn(cfg, val, n);
        val += n;
        if (!*val) break;
        str_add(cfg, *val == '"' ? "\\\"" : *val == '\\' ? "\\\\" : *val == '\n' ? "\\n" : "\\r");
        val++;
    }
    str_add(cfg, "\"\n");
}

void fd_curl_pin(FdStr *cfg, const char *pin) {
    if (!pin[0]) return;
    fd_curl_opt(cfg, "pinnedpubkey", pin);
    /* no authority is asked, the key itself is compared; no proxy in between */
    str_add(cfg, "insecure\nnoproxy = \"*\"\n");
    /* it may have to load a model first */
    str_add(cfg, "speed-time = 300\nmax-time = 1800\n");
}

void fd_curl_direct(FdStr *cfg, const char *url) {
    if (fd_url_here(url)) str_add(cfg, "noproxy = \"*\"\n");
}

#ifdef __CYGWIN__
/* Before main(), in each of our programs: Windows does not look for a DLL in the folder that we are started
 * from, neither for us nor for what we start: a graphics driver that is missing here could lie there, planted.
 * It looks into the folder that is named here instead: our own, where it looks first anyway. ("" would do for us
 * alone.) Above 1: one is set already, by fd_launcher.c. */
__attribute__((constructor)) static void dll_no_cwd(void) {
    char own[1024];
    const DWORD n = GetDllDirectoryA(0, NULL) > 1 ? 0 : GetModuleFileNameA(NULL, own, sizeof(own));
    char *const end = n && n < sizeof(own) ? strrchr(own, '\\') : NULL;
    if (end) *end = '\0', SetDllDirectoryA(own);
}

void fd_win(const char *dll, const char *name, void *fn) {
    const HMODULE lib = LoadLibraryExA(dll, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32); /* never one that lies beside us */
    const FARPROC f = lib ? GetProcAddress(lib, name) : NULL;
    memcpy(fn, &f, sizeof(f));
}
#endif

bool fd_console(void) {
#ifdef __CYGWIN__ /* mintty has a pty, Windows Terminal another kind of window */
    WCHAR cls[32] = L"";
    __typeof__(GetClassNameW) *class_name;
    const char *tty = ttyname(STDOUT_FILENO);
    if (!tty || strncmp(tty, "/dev/cons", 9) != 0) return false;
    fd_win("user32.dll", "GetClassNameW", &class_name);
    return class_name && class_name(GetConsoleWindow(), cls, 32) > 0 && wcscmp(cls, L"ConsoleWindowClass") == 0;
#else
    return false;
#endif
}

void fd_console_font(bool ours) {
#ifdef __CYGWIN__
    static CONSOLE_FONT_INFOEX was;
    static WCHAR file[MAX_PATH];
    static bool on;
    char dir[MAX_PATH];
    if (on == ours) return;
    on = ours; /* also when it fails: once is enough */
    if (!fd_console()) return;
    const HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (con == INVALID_HANDLE_VALUE) return; /* no console */
    __typeof__(AddFontResourceExW) *add_font;
    __typeof__(RemoveFontResourceExW) *remove_font;
    fd_win("gdi32.dll", "AddFontResourceExW", &add_font);
    fd_win("gdi32.dll", "RemoveFontResourceExW", &remove_font);
    if (ours) {
        fd_exe_dir(dir, sizeof(dir) - 32);
        strcat(dir, "/fonts/DejaVuSansMono.ttf");
        was.cbSize = sizeof(was);
        if (cygwin_conv_path(CCP_POSIX_TO_WIN_W, dir, file, sizeof(file)) != 0 ||
            !GetCurrentConsoleFontEx(con, FALSE, &was) ||
            !add_font || add_font(file, 0, NULL) == 0) { /* for this session, needs no rights */
            file[0] = 0;
        } else {
            CONSOLE_FONT_INFOEX f = was;
            f.dwFontSize.X = 0; /* as wide as it is at this height */
            f.FontFamily = FF_MODERN | TMPF_VECTOR | TMPF_TRUETYPE;
            wcscpy(f.FaceName, L"DejaVu Sans Mono");
            (void)SetCurrentConsoleFontEx(con, FALSE, &f);
        }
    } else if (file[0]) {
        (void)SetCurrentConsoleFontEx(con, FALSE, &was);
        if (remove_font) (void)remove_font(file, 0, NULL);
    }
    CloseHandle(con);
#else
    (void)ours;
#endif
}

bool fd_pipe(int p[2]) {
#ifdef __APPLE__ /* it has no pipe2 */
    if (pipe(p) != 0) return false;
    for (int i = 0; i < 2; i++) (void)fcntl(p[i], F_SETFD, FD_CLOEXEC);
    return true;
#else
    return pipe2(p, O_CLOEXEC) == 0;
#endif
}

int fd_temp(char *path) {
    int fd = mkstemp(path); /* mode 0600 */
#ifdef __CYGWIN__
    char os[900];
    fd_os_path(path, os, sizeof(os));
    if (fd >= 0 && SetFileAttributesA(os, FILE_ATTRIBUTE_TEMPORARY)) { /* counts from the next open on */
        close(fd);
        fd = open(path, O_WRONLY | O_CLOEXEC);
    }
#endif
    return fd;
}

static void exec_curl(const char *const *args) {
    char own[640];
    const char *av[48];
    size_t n = 0;
    av[n++] = "curl";
    av[n++] = "-q"; /* has to come first: no .curlrc, which could switch the checks off or send a second copy elsewhere */
    while (*args && n + 1 < sizeof(av) / sizeof(av[0])) av[n++] = *args++;
    av[n] = NULL;
    fd_exe_dir(own, sizeof(own) - 8);
    if (own[0]) {
        strcat(own, "/curl");
        execv(own, (char *const *)av);
    }
    execvp("curl", (char *const *)av);
#ifdef __CYGWIN__ /* started with a PATH that lacks System32 */
    execv("C:/Windows/System32/curl.exe", (char *const *)av);
#endif
}

static void pipe_close(int p[2]) {
    for (int i = 0; i < 2; i++)
        if (p[i] >= 0) close(p[i]);
}

int64_t fd_now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

pid_t fd_helper(const char *const *av, int *to, int *from) {
    int in[2], out[2];
    char exe[700];
    fd_exe_dir(exe, 640);
    snprintf(exe + strlen(exe), 40, "/%s", av[0]);
    if (!fd_pipe(in)) return 0;
    if (!fd_pipe(out)) { pipe_close(in); return 0; }
    const pid_t pid = fork();
    if (pid == 0) { /* nothing here that is unsafe after a fork among threads */
        const int nul = open("/dev/null", O_RDWR);
        dup2(in[0], STDIN_FILENO);
        dup2(out[1], STDOUT_FILENO);
        if (nul >= 0) dup2(nul, STDERR_FILENO); /* graphics drivers chatter */
        for (int i = 3; i < 256; i++) close(i);
        execv(exe, (char *const *)av);
        strcat(exe, "_static"); /* a Linux without glibc: this fd_voice knows only the services */
        execv(exe, (char *const *)av);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) { close(in[1]); close(out[0]); return 0; }
    *to = in[1];
    *from = out[0];
    return pid;
}

void fd_kill(pid_t pid) {
    for (pid_t r = 0; pid > 0 && (r == 0 || (r < 0 && errno == EINTR)); r = waitpid(pid, NULL, WNOHANG)) {
        (void)kill(-pid, SIGKILL);
        (void)kill(pid, SIGKILL); /* until it works: Cygwin loses one that comes during an exec */
        (void)poll(NULL, 0, 2);
    }
}

static int run_curl(const char *const *args, FdStr *cfg, bool leaves, FdNetOn on, void *ud,
                    char *err, size_t errcap) {
    int p[3][2] = { { -1, -1 }, { -1, -1 }, { -1, -1 } }; /* in, out, err */
    int rc = -1;
    err[0] = '\0';
    if (cfg->oom) {
        snprintf(err, errcap, "out of memory");
        goto out;
    }
    for (int i = 0; i < 3; i++) {
        if (!fd_pipe(p[i])) {
            snprintf(err, errcap, "pipe() failed: %s", strerror(errno));
            goto out;
        }
    }
    const pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, errcap, "fork() failed: %s", strerror(errno));
        goto out;
    }
    if (pid == 0) {
        dup2(p[0][0], STDIN_FILENO);
        dup2(p[1][1], STDOUT_FILENO);
        dup2(p[2][1], STDERR_FILENO);
        exec_curl(args);
        _exit(127);
    }
    close(p[0][0]);
    close(p[1][1]);
    close(p[2][1]);
    p[0][0] = p[1][1] = p[2][1] = -1;

    /* curl reads its whole config before it writes anything. A child that died
     * shows up as EPIPE here and by its exit code below. */
    for (size_t off = 0; off < cfg->n;) {
        const ssize_t w = write(p[0][1], cfg->p + off, cfg->n - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        off += (size_t)w;
    }
    close(p[0][1]);
    p[0][1] = -1;

    size_t en = 0;
    bool stopped = false, cut = false;
    struct timespec t;
    time_t asked = 0;
    struct pollfd pf[2] = { { .fd = p[1][0], .events = POLLIN },
                            { .fd = p[2][0], .events = POLLIN } };
    while (pf[0].fd >= 0 || pf[1].fd >= 0) {
        char b[4096];
        const int k = poll(pf, 2, 200);
        if (k < 0 && errno != EINTR) break;
        if (leaves && clock_gettime(CLOCK_MONOTONIC, &t) == 0 && (k <= 0 || t.tv_sec != asked)) {
            asked = t.tv_sec;
            if ((cut = fd_offline())) { stopped = true; break; }
        }
        if (k <= 0) {
            if (on(ud, NULL, 0)) continue;
            stopped = true;
            break;
        }
        if (pf[0].revents) {
            const ssize_t r = read(p[1][0], b, sizeof(b));
            if (r > 0) {
                if (!on(ud, b, (size_t)r)) { stopped = true; break; }
            } else if (r == 0 || errno != EINTR) {
                pf[0].fd = -1;
            }
        }
        if (pf[1].revents) {
            const ssize_t r = read(p[2][0], b, sizeof(b));
            if (r > 0) {
                size_t take = errcap - 1 - en;
                if (take > (size_t)r) take = (size_t)r;
                memcpy(err + en, b, take);
                en += take;
                err[en] = '\0';
            } else if (r == 0 || errno != EINTR) {
                pf[1].fd = -1;
            }
        }
    }
    int st = 0;
    if (stopped) fd_kill(pid);
    else while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (stopped) snprintf(err, errcap, "%s", cut ? FD_OFF_TEXT : "stopped");
    else rc = WIFEXITED(st) ? WEXITSTATUS(st) : 126;
out:
    for (int i = 0; i < 3; i++) pipe_close(p[i]);
    fd_wipe(cfg->p, cfg->cap); /* held the key */
    free(cfg->p);
    memset(cfg, 0, sizeof(*cfg));
    return rc;
}

typedef struct { char p[400]; size_t n; } Said;
static bool said_on(void *ud, const char *p, size_t n) {
    Said *s = (Said *)ud;
    for (size_t i = 0; i < n && s->n + 1 < sizeof(s->p); i++) s->p[s->n++] = p[i];
    return true;
}

/* Can this curl be told which key exchange to use? Windows' own one takes the
 * option, says nothing, and connects as it likes. */
static bool curl_picks(void) {
    static atomic_int known; /* 1 no, 2 yes */
    static const char *const AV[] = { "--version", NULL };
    static const char *const LIB[] = { " OpenSSL/", " LibreSSL/", " BoringSSL", " AWS-LC", " quictls/" };
    if (!atomic_load(&known)) {
        Said s = { "", 0 };
        FdStr none = { 0 };
        char err[80];
        int is = 1;
        if (run_curl(AV, &none, false, said_on, &s, err, sizeof(err)) != 0) return true; /* no curl: said later */
        s.p[strcspn(s.p, "\r\n")] = '\0';
        for (size_t i = 0; i < sizeof(LIB) / sizeof(LIB[0]); i++) if (strstr(s.p, LIB[i])) is = 2;
        atomic_store(&known, is);
    }
    return atomic_load(&known) == 2;
}

int fd_curl(const char *const *args, FdStr *cfg, FdNetOn on, void *ud, char *err, size_t errcap) {
    static const char KEY[] = "url = \"";
    char url[600] = "";
    for (size_t i = 0; args[i]; i++)
        if (strncmp(args[i], "http://", 7) == 0 || strncmp(args[i], "https://", 8) == 0)
            snprintf(url, sizeof(url), "%s", args[i]);
    /* one option a line, and line breaks inside a value are escaped */
    for (const char *p = cfg->p; p && !url[0]; p = (p = strchr(p, '\n')) ? p + 1 : NULL)
        if (strncmp(p, KEY, sizeof(KEY) - 1) == 0)
            snprintf(url, sizeof(url), "%.*s", (int)strcspn(p + sizeof(KEY) - 1, "\""), p + sizeof(KEY) - 1);
    const bool leaves = !fd_url_here(url), safe = leaves && !atomic_load(&g_any);
    const char *no = NULL;
    if (leaves && fd_offline()) no = FD_OFF_TEXT;
    else if (safe && strncmp(url, "https://", 8) != 0)
        no = "nothing was sent: this address is not encrypted (http). Use https, or allow it in the settings (O)";
    else if (safe && !curl_picks())
        no = "nothing was sent: this computer's curl cannot promise a quantum-safe connection. Put the curl of "
             "the FrontDesk package beside this program, or allow ordinary encryption in the settings (O)";
    if (safe && !no) str_add(cfg, "tlsv1.3\ncurves = \"" FD_PQ_GROUP "\"\n");
    if (!no) return run_curl(args, cfg, leaves, on, ud, err, errcap);
    snprintf(err, errcap, "%s", no);
    fd_wipe(cfg->p, cfg->cap);
    free(cfg->p);
    memset(cfg, 0, sizeof(*cfg));
    return -1;
}

void fd_curl_why(int rc, const char *url, long timeout_s, const char *detail, char *err, size_t errcap) {
    char first[300];
    snprintf(first, sizeof(first), "%.299s", detail);
    first[strcspn(first, "\r\n")] = '\0';
    switch (rc) {
        case -1:
            snprintf(err, errcap, "%s", first);
            break;
        case 127:
            snprintf(err, errcap, "this computer has no curl program, which "
#if defined(_WIN32) || defined(__CYGWIN__)
                     "Windows 10 and later keep in System32"
#elif defined(__APPLE__)
                     "macOS keeps in /usr/bin"
#else
                     "FrontDesk needs to reach a model. Put the \"curl\" file "
                     "from the FrontDesk package beside this program, or "
                     "install it: apt, dnf, apk or opkg install curl"
#endif
                     );
            break;
        case 6:
            snprintf(err, errcap, "cannot find %.80s - is this computer online?", url);
            break;
        case 7:
            snprintf(err, errcap, "cannot connect to %s - is the local model "
                     "server running? (settings or /model switch provider)", url);
            break;
        case 28:
            snprintf(err, errcap, "nothing came from the server for %ld s - "
                     "the model may still be loading, or be too large for this "
                     "computer; try again, a smaller model, or a longer wait "
                     "(FD_CHAT_TIMEOUT / --timeout)", timeout_s);
            break;
        case 35: case 59:
            if (atomic_load(&g_any)) snprintf(err, errcap, "no encrypted connection to %.80s: %s", url, first);
            else snprintf(err, errcap, "no quantum-safe connection to %.80s, so nothing was sent. If only "
                          "ordinary encryption is to be had there, the settings (O) can allow it", url);
            break;
        case 90:
            snprintf(err, errcap, "another computer answers at %.80s than the one that was "
                     "paired: nothing was sent to it. Type the code anew in the settings (O)", url);
            break;
        case 60: case 77:
            snprintf(err, errcap, "cannot check the server's certificate (%s). "
                     "Is the clock right? On Linux, install ca-certificates", first);
            break;
        default:
            snprintf(err, errcap, "curl failed (exit %d): %s", rc, first[0] ? first : "no detail");
    }
}

/* ------------------------------- streams ------------------------------- */

#define MAX_CALLS 32

typedef struct { FdStr id, name, args, extra; } Call;

struct FdStream {
    FdWire  wire;
    FdTokOn on;
    void   *ud;
    FdStr   line;       /* the unfinished input line                       */
    FdStr   plain;      /* a body that is not an event stream              */
    FdStr   out;        /* finished content blocks (Anthropic)             */
    FdStr   text;       /* answer text (OpenAI, speech)                    */
    FdStr   sig, args;  /* of the open block                               */
    FdStr   stop, usage, error; /* raw JSON                                */
    Call    call[MAX_CALLS];
    size_t  calls;
    char    open;       /* open block: 't' text, 'k' thinking, 'c' tool    */
    bool    events, done, go;
    bool    torn;       /* a piece could not be read: words would be missing */
    int     http;
    double  tok[5];     /* TOK[]                                           */
    int     think;      /* inline <think>: 0 unknown, 1 inside, 2 past it  */
    size_t  seen, body; /* text shown so far; where the answer starts      */
};

static const char *const TOK[5] = {
    "input_tokens", "cache_read_input_tokens", "cache_creation_input_tokens",
    "output_tokens", "ephemeral_1h_input_tokens"
};

FdStream *fd_stream_new(FdWire wire, FdTokOn on, void *ud) {
    FdStream *s = (FdStream *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->wire = wire;
    s->on = on;
    s->ud = ud;
    s->go = true;
    return s;
}

void fd_stream_free(FdStream *s) {
    if (!s) return;
    for (size_t i = 0; i < MAX_CALLS; i++) {
        free(s->call[i].id.p);
        free(s->call[i].name.p);
        free(s->call[i].args.p);
        free(s->call[i].extra.p);
    }
    FdStr *const all[] = { &s->line, &s->plain, &s->out, &s->text, &s->sig,
                           &s->args, &s->stop, &s->usage, &s->error };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) free(all[i]->p);
    free(s);
}

int fd_stream_http(const FdStream *s) { return s->http; }

static void show(FdStream *s, FdTokKind k, const char *text) {
    if (s->on && !s->on(s->ud, k, text)) s->go = false;
}

static const char *str_of(const JNode *o, const char *k) {
    const JNode *n = jd_get(o, k);
    return jd_is_str(n) ? n->s : NULL;
}

/* The inside of a JSON string exactly as it was sent. */
static void add_raw_str(FdStr *to, const JNode *n) {
    if (jd_is_str(n) && n->raw_len >= 2) str_addn(to, n->raw + 1, n->raw_len - 2);
}

static void set_raw(FdStr *to, const JNode *n) {
    if (!n || n->type == JJ_NULL) return;
    to->n = 0;
    str_addn(to, n->raw, n->raw_len);
}

static void take_usage(FdStream *s, const JNode *u) {
    const JNode *h = jd_get(u, "cache_creation");
    for (int i = 0; i < 5; i++) {
        const JNode *n = jd_get(i == 4 ? h : u, TOK[i]);
        if (jd_is_num(n)) s->tok[i] = n->num;
    }
}

/* Anthropic Messages events. Blocks come one after another, so they are
 * written straight out; every field is kept, because the turn goes back to the
 * server unchanged. */
static void on_anthropic(FdStream *s, const JNode *e) {
    const char *t = str_of(e, "type");
    if (!t) return;
    if (strcmp(t, "message_start") == 0) {
        take_usage(s, jd_get(jd_get(e, "message"), "usage"));
    } else if (strcmp(t, "content_block_start") == 0) {
        const JNode *b = jd_get(e, "content_block");
        const char *bt = str_of(b, "type");
        if (s->open) s->torn = true; /* the end of the one before is missing */
        if (!bt) return;
        s->open = strcmp(bt, "text") == 0 ? 't' : strcmp(bt, "thinking") == 0 ? 'k'
                  : strcmp(bt, "tool_use") == 0 ? 'c' : 0;
        if (s->out.n) str_add(&s->out, ",");
        if (!s->open) { str_addn(&s->out, b->raw, b->raw_len); return; }
        str_add(&s->out, "{");
        const char *const late = s->open == 't' ? "text" : s->open == 'k' ? "thinking" : "input";
        for (size_t i = 0; i < b->n_keys; i++) {
            if (strcmp(b->keys[i], late) == 0 || strcmp(b->keys[i], "signature") == 0) continue;
            str_json(&s->out, b->keys[i]);
            str_add(&s->out, ":");
            str_addn(&s->out, b->vals[i]->raw, b->vals[i]->raw_len);
            str_add(&s->out, ",");
        }
        str_json(&s->out, late);
        str_add(&s->out, s->open == 'c' ? ":" : ":\"");
        s->sig.n = s->args.n = 0;
        if (s->open != 'c') {
            const JNode *n = jd_get(b, late);
            add_raw_str(&s->out, n);
            add_raw_str(&s->sig, jd_get(b, "signature"));
            show(s, s->open == 't' ? FD_TOK_TEXT : FD_TOK_THINK, jd_is_str(n) ? n->s : "");
        } else {
            const char *name = str_of(b, "name");
            show(s, FD_TOK_TOOL, name ? name : "");
        }
    } else if (strcmp(t, "content_block_delta") == 0) {
        const JNode *d = jd_get(e, "delta"), *n;
        if (s->open == 't' && jd_is_str(n = jd_get(d, "text"))) {
            add_raw_str(&s->out, n);
            show(s, FD_TOK_TEXT, n->s);
        } else if (s->open == 'k' && jd_is_str(n = jd_get(d, "thinking"))) {
            add_raw_str(&s->out, n);
            show(s, FD_TOK_THINK, n->s);
        } else if (s->open == 'k') {
            add_raw_str(&s->sig, jd_get(d, "signature"));
        } else if (s->open == 'c' && jd_is_str(n = jd_get(d, "partial_json"))) {
            str_add(&s->args, n->s);
        }
    } else if (strcmp(t, "content_block_stop") == 0) {
        if (s->open == 't') str_add(&s->out, "\"}");
        if (s->open == 'k') {
            str_add(&s->out, "\",\"signature\":\"");
            str_addn(&s->out, s->sig.p ? s->sig.p : "", s->sig.n);
            str_add(&s->out, "\"}");
        }
        if (s->open == 'c') { /* cut-off arguments must not spoil the message */
            size_t at = 0;
            JNode *a = s->args.n ? json_parse_at(s->args.p, &at) : NULL;
            const bool whole = a && s->args.p[at + strspn(s->args.p + at, " \r\n\t")] == '\0';
            str_add(&s->out, whole ? s->args.p : "{}");
            str_add(&s->out, "}");
            jnode_free(a);
        }
        s->open = 0;
    } else if (strcmp(t, "message_delta") == 0) {
        set_raw(&s->stop, jd_get(jd_get(e, "delta"), "stop_reason"));
        take_usage(s, jd_get(e, "usage"));
    } else if (strcmp(t, "message_stop") == 0) {
        s->done = true;
    }
}

/* Shows the text that is certain by now. Some local servers put the thoughts
 * into the answer as <think>..</think>. */
static void show_text(FdStream *s, bool last) {
    static const char T[] = "<think>", E[] = "</think>";
    char *p = s->text.p;
    if (!p) return;
    if (s->think == 0) {
        const size_t ws = strspn(p, " \r\n\t"), have = s->text.n - ws;
        if (have < 7 && !last && strncmp(p + ws, T, have) == 0) return;
        s->think = strncmp(p + ws, T, 7) == 0 ? 1 : 2;
        s->seen = s->think == 1 ? ws + 7 : 0;
    }
    if (s->think == 1) {
        char *e = strstr(p + s->seen, E);
        size_t to = e ? (size_t)(e - p) : s->text.n;
        const char *lt = e || last ? NULL : strrchr(p + s->seen, '<');
        if (lt && strncmp(lt, E, strlen(lt)) == 0) to = (size_t)(lt - p);
        if (to > s->seen) {
            const char keep = p[to];
            p[to] = '\0';
            show(s, FD_TOK_THINK, p + s->seen);
            p[to] = keep;
            s->seen = to;
        }
        if (!e) return;
        s->think = 2;
        s->seen += 8;
        s->seen += strspn(p + s->seen, "\r\n");
        s->body = s->seen;
    }
    if (s->seen < s->text.n) show(s, FD_TOK_TEXT, p + s->seen);
    s->seen = s->text.n;
}

static void on_openai(FdStream *s, const JNode *e) {
    set_raw(&s->usage, jd_get(e, "usage"));
    const JNode *cs = jd_get(e, "choices");
    if (!cs || cs->type != JJ_ARR || cs->n_items == 0) return;
    const JNode *c = cs->items[0], *d = jd_get(c, "delta");
    if (!d) d = jd_get(c, "message");
    const char *k = str_of(d, "reasoning_content"), *t = str_of(d, "content");
    if (!k) k = str_of(d, "reasoning");
    if (k && k[0]) show(s, FD_TOK_THINK, k);
    if (t && t[0]) {
        str_add(&s->text, t);
        show_text(s, false);
    }
    const JNode *tc = jd_get(d, "tool_calls");
    for (size_t i = 0; tc && i < tc->n_items; i++) {
        const JNode *x = tc->items[i], *fn = jd_get(x, "function"), *ix = jd_get(x, "index");
        const JNode *id = jd_get(x, "id"), *name = jd_get(fn, "name");
        /* without an index, a new id or name begins a new call */
        size_t at = jd_is_num(ix) && ix->num >= 0 && ix->num < MAX_CALLS ? (size_t)ix->num
                    : jd_is_str(id) || jd_is_str(name) || !s->calls ? s->calls : s->calls - 1;
        if (at >= MAX_CALLS) continue;
        if (at >= s->calls) s->calls = at + 1;
        Call *q = &s->call[at];
        if (!q->id.n) add_raw_str(&q->id, id);
        if (!q->name.n && jd_is_str(name) && name->s[0]) {
            add_raw_str(&q->name, name);
            show(s, FD_TOK_TOOL, name->s);
        }
        const JNode *a = jd_get(fn, "arguments");
        if (jd_is_str(a)) str_add(&q->args, a->s);
        else if (a && a->type == JJ_OBJ) str_addn(&q->args, a->raw, a->raw_len);
        for (size_t j = 0; j < x->n_keys; j++) { /* e.g. Gemini's thought signature */
            const char *key = x->keys[j];
            if (strcmp(key, "index") == 0 || strcmp(key, "id") == 0 || strcmp(key, "type") == 0 ||
                strcmp(key, "function") == 0) continue;
            str_add(&q->extra, ",");
            str_json(&q->extra, key);
            str_add(&q->extra, ":");
            str_addn(&q->extra, x->vals[j]->raw, x->vals[j]->raw_len);
        }
    }
    set_raw(&s->stop, jd_get(c, "finish_reason"));
    if (s->stop.n) s->done = true;
}

/* OpenAI "transcript.text.delta" {delta} / "..done" {text}; Mistral
 * "transcription.text.delta" {text} / "transcription.done" {text}. */
static void on_speech(FdStream *s, const JNode *e) {
    const char *t = str_of(e, "type"), *v = str_of(e, "delta");
    if (!t || strncmp(t, "transcri", 8) != 0) return;
    if (!v) v = str_of(e, "text");
    if (!v) return;
    const size_t n = strlen(t);
    if (n > 6 && strcmp(t + n - 6, ".delta") == 0) {
        str_add(&s->text, v);
        show(s, FD_TOK_TEXT, v);
    } else if (n > 5 && strcmp(t + n - 5, ".done") == 0) {
        s->text.n = 0;
        str_add(&s->text, v);
        s->done = true;
    }
}

static void on_line(FdStream *s, char *l) {
    static const char MARK[] = "--FDHTTP:";
    if (strncmp(l, MARK, sizeof(MARK) - 1) == 0) {
        s->http = atoi(l + sizeof(MARK) - 1);
        return;
    }
    if (strncmp(l, "data:", 5) != 0) {
        if (strncmp(l, "event:", 6) == 0 || strncmp(l, "id:", 3) == 0 ||
            strncmp(l, "retry:", 6) == 0 || l[0] == ':') return;
        str_add(&s->plain, l);
        str_add(&s->plain, "\n");
        return;
    }
    l += 5 + (l[5] == ' ');
    s->events = true;
    if (strcmp(l, "[DONE]") == 0) { s->done = true; return; }
    size_t at = 0;
    JNode *e = json_parse_at(l, &at);
    if (!e) { s->torn = s->torn || l[0] == '{'; return; }
    const JNode *bad = jd_get(e, "error");
    if (bad && bad->type != JJ_NULL) {
        set_raw(&s->error, e);
        s->done = true;
    } else if (s->wire == FD_WIRE_ANTHROPIC) {
        on_anthropic(s, e);
    } else if (s->wire == FD_WIRE_OPENAI) {
        on_openai(s, e);
    } else {
        on_speech(s, e);
    }
    jnode_free(e);
}

bool fd_stream_feed(FdStream *s, const char *p, size_t n) {
    if (!p) show(s, FD_TOK_WAIT, "");
    while (p && n && s->go) {
        const char *nl = (const char *)memchr(p, '\n', n);
        const size_t k = nl ? (size_t)(nl - p) : n;
        str_addn(&s->line, p, k);
        if (s->line.oom || s->line.n > (4u << 20) || s->plain.n > (4u << 20)) return false;
        if (!nl) break;
        if (s->line.n && s->line.p[s->line.n - 1] == '\r') s->line.p[--s->line.n] = '\0';
        if (s->line.n) on_line(s, s->line.p);
        s->line.n = 0;
        p += k + 1;
        n -= k + 1;
    }
    return s->go;
}

bool fd_stream_end(FdStream *s, char *out, size_t cap, char *err, size_t errcap) {
    FdStr o = { 0 };
    if (s->line.n) on_line(s, s->line.p);
    s->line.n = 0;
    if (s->error.n) {
        str_addn(&o, s->error.p, s->error.n);
    } else if (!s->events) {
        str_addn(&o, s->plain.p ? s->plain.p : "", s->plain.n);
        while (o.n && strchr(" \r\n\t", o.p[o.n - 1])) o.p[--o.n] = '\0';
    } else if (!s->done || s->open || s->torn) { /* never act on half an answer */
        snprintf(err, errcap, "the connection broke off before the answer was complete - ask again");
        return false;
    } else if (s->wire == FD_WIRE_ANTHROPIC) {
        char u[256];
        str_add(&o, "{\"content\":[");
        str_addn(&o, s->out.p ? s->out.p : "", s->out.n);
        str_add(&o, "],\"stop_reason\":");
        str_add(&o, s->stop.n ? s->stop.p : "null");
        snprintf(u, sizeof(u), ",\"usage\":{\"%s\":%.0f,\"%s\":%.0f,\"%s\":%.0f,\"%s\":%.0f,"
                 "\"cache_creation\":{\"%s\":%.0f}}}", TOK[0], s->tok[0], TOK[1], s->tok[1],
                 TOK[2], s->tok[2], TOK[3], s->tok[3], TOK[4], s->tok[4]);
        str_add(&o, u);
    } else {
        show_text(s, true);
        /* thoughts whose <think> was part of the prompt */
        char *e = s->text.p ? strstr(s->text.p + s->body, "</think>") : NULL;
        if (e) s->body = (size_t)(e - s->text.p) + 8 + strspn(e + 8, "\r\n");
        const char *t = s->text.p && s->text.n ? s->text.p + s->body : "";
        if (s->wire == FD_WIRE_SPEECH) {
            str_add(&o, "{\"text\":");
            str_json(&o, t);
            str_add(&o, "}");
        } else {
            str_add(&o, "{\"choices\":[{\"message\":{\"content\":");
            if (t[0] || !s->calls) str_json(&o, t);
            else str_add(&o, "null");
            for (size_t i = 0; i < s->calls; i++) {
                Call *q = &s->call[i];
                str_add(&o, i ? ",{\"id\":\"" : ",\"tool_calls\":[{\"id\":\"");
                str_add(&o, q->id.p ? q->id.p : "");
                str_add(&o, "\",\"type\":\"function\",\"function\":{\"name\":\"");
                str_add(&o, q->name.p ? q->name.p : "");
                str_add(&o, "\",\"arguments\":");
                str_json(&o, q->args.p ? q->args.p : "");
                str_add(&o, "}");
                str_add(&o, q->extra.p ? q->extra.p : "");
                str_add(&o, "}");
            }
            if (s->calls) str_add(&o, "]");
            str_add(&o, "},\"finish_reason\":");
            str_add(&o, s->stop.n ? s->stop.p : "null");
            str_add(&o, "}],\"usage\":");
            str_add(&o, s->usage.n ? s->usage.p : "null");
            str_add(&o, "}");
        }
    }
    const bool ok = !o.oom && !s->out.oom && !s->text.oom && !s->plain.oom && o.n < cap;
    if (ok) memcpy(out, o.p ? o.p : "", o.n + 1);
    else snprintf(err, errcap, "the answer is longer than %zu KB", cap / 1024);
    free(o.p);
    return ok;
}

void fd_net_error_text(const char *body, char *out, size_t cap) {
    size_t at = 0;
    JNode *r = json_parse_at(body, &at);
    const JNode *e = jd_get(r, "error");
    const char *m = str_of(e, "message");
    if (!m && jd_is_str(e)) m = e->s;
    if (!m) m = str_of(r, "message");
    snprintf(out, cap, "%s", m ? m : body[0] ? body : "(empty body)");
    jnode_free(r);
}

/* ----------------------------- speech services ------------------------ */

static const struct { const char *host, *path, *model, *env; } VOICE[] = {
    { "https://api.openai.com/", "v1/audio/transcriptions", "gpt-transcribe",
      "OPENAI_API_KEY" },
    { "https://api.mistral.ai/", "v1/audio/transcriptions", "voxtral-mini-transcribe-3",
      "MISTRAL_API_KEY" },
};

const char *fd_voice_engine_name(int e) {
    return e == FD_VOICE_LOCAL ? "local" : e == FD_VOICE_PROVIDER ? "provider" : "auto";
}

void fd_voice_service(FdVoiceCfg *v, int i) {
    snprintf(v->url, sizeof(v->url), "%s%s", VOICE[i & 1].host, VOICE[i & 1].path);
    snprintf(v->model, sizeof(v->model), "%s", VOICE[i & 1].model);
}

int fd_voice_service_of(const FdVoiceCfg *v) {
    for (int i = 0; i < 2; i++)
        if (strncmp(v->url, VOICE[i].host, strlen(VOICE[i].host)) == 0) return i;
    return -1;
}

void fd_voice_env_key(FdVoiceCfg *v) {
    const int i = fd_voice_service_of(v);
    const char *k = i >= 0 ? getenv(VOICE[i].env) : NULL;
    if (!k || !k[0]) k = getenv("FD_VOICE_KEY");
    snprintf(v->key, sizeof(v->key), "%s", k ? k : "");
}
