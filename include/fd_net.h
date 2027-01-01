/* fd_net.h - the one place that talks to the internet: a curl child process,
 * and the event streams that model servers answer with.
 *
 * curl is looked for beside the program first (the Linux packages carry a
 * static one), then on PATH. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "fd_json.h"

/* Folder of the running program, "" when unknown. */
void fd_exe_dir(char *out, size_t cap);

/* Milliseconds of a clock that never jumps. */
int64_t fd_now_ms(void);

/* Starts a program of ours that stands beside this one, av[0], with a pipe to its input and one from
 * its output; what it writes to stderr goes nowhere. 0 = it could not be started. */
pid_t fd_helper(const char *const *av, int *to, int *from);

/* Ends a child of ours, with the group that it leads if it does, and waits until it is gone. */
void fd_kill(pid_t pid);

/* The classic Windows console draws a box for every letter its font lacks, and
 * its usual fonts have no joined Arabic letters: this gives the window the font
 * in fonts/, false gives it back its own. Other terminals are left as they are. */
void fd_console_font(bool ours);

#ifdef __CYGWIN__
/* fn = a function of a library of Windows, NULL if there is none. Loaded only here, when it is needed:
 * USER32, GDI32 and SHELL32 would take 2 MB of memory in each program from its start on. */
void fd_win(const char *dll, const char *name, void *fn);
#endif

/* This is that console: it draws every cell where it is told to and never orders
 * Arabic itself, so nobody needs to be asked. */
bool fd_console(void);

/* A path as the system's own programs want it: absolute, UTF-8. */
void fd_os_path(const char *p, char *out, size_t cap);

/* Where people keep model files (.gguf); those that exist. */
#define FD_MODEL_DIRS 6
size_t fd_model_dirs(char dir[FD_MODEL_DIRS][640]);

/* A pipe that no other child gets, not even one that another thread starts at
 * this moment: it would keep the pipe open and its reader waiting. */
bool fd_pipe(int p[2]);
/* mkstemp, for what is deleted right away: Windows leaves it in memory if it can. */
int fd_temp(char *path);

/* ---- what may leave this computer ----
 * Two rules, kept in fd_curl, which every request goes through.
 *
 * The kill switch. Disconnected is a file beside the clinic's database, so it
 * holds for every FrontDesk program on it, also after a restart, and stops the
 * requests that are under way. What stays on this computer goes on.
 *
 * The connection. Unless ordinary TLS was allowed, only TLS 1.3 with the hybrid
 * key exchange X25519MLKEM768 (RFC 10024, ML-KEM is FIPS 203) will do: what
 * somebody records today stays closed to the quantum computers of tomorrow. */
#define FD_PQ_GROUP "X25519MLKEM768"
#define FD_OFF_TEXT "FrontDesk is disconnected, so nothing leaves this computer. Ctrl+X connects it again"
void fd_offline_at(const char *db);  /* once, before any thread: DB.offline is the file */
bool fd_offline(void);
bool fd_offline_set(bool on);        /* false: the file could not be written or deleted */
void fd_net_any(bool any);           /* ordinary TLS and plain http too */
bool fd_url_here(const char *url);   /* this very computer */

/* For keys and passwords: a memset() right before free() may be left out by the compiler. */
static inline void fd_wipe(void *p, size_t n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    while (b && n--) *b++ = 0;
}

/* Appends  name = "val"  to a curl config, with val escaped. */
void fd_curl_opt(FdStr *cfg, const char *name, const char *val);

/* For our own servers, whose certificate nobody signs: accepts only the one
 * whose public key has this hash, "sha256//...". "" changes nothing. */
void fd_curl_pin(FdStr *cfg, const char *pin);
/* What goes to this computer itself must not leave it by way of a web proxy. */
void fd_curl_direct(FdStr *cfg, const char *url);

/* A piece of curl's output, or (NULL, 0) at least every 200 ms while there is
 * none. false stops curl. */
typedef bool (*FdNetOn)(void *ud, const char *p, size_t n);

/* Runs curl (argv array, no shell). cfg is its config file, sent over stdin so
 * that neither a key nor patient data is in the process list; it is wiped and
 * freed here. Returns curl's exit code with its message in err, or -1 when it
 * was stopped or could not start; 127 = there is no curl. */
int fd_curl(const char *const *args, FdStr *cfg, FdNetOn on, void *ud,
            char *err, size_t errcap);

/* err for a code that fd_curl returned; detail is what curl said. */
void fd_curl_why(int rc, const char *url, long timeout_s, const char *detail,
                 char *err, size_t errcap);

/* The message inside {"error":{"message":..}} and its common variants, else
 * the text itself. */
void fd_net_error_text(const char *body, char *out, size_t cap);

/* What a stream carries for the screen. text is only valid during the call. */
typedef enum {
    FD_TOK_WAIT = 0, /* nothing new; a chance to stop                      */
    FD_TOK_THINK,    /* a piece of the thought process; "" = still at it   */
    FD_TOK_TEXT,     /* a piece of the answer                              */
    FD_TOK_TOOL      /* a tool call begins: its name                       */
} FdTokKind;
typedef bool (*FdTokOn)(void *ud, FdTokKind kind, const char *text);

typedef struct FdStream FdStream;
typedef enum { FD_WIRE_OPENAI, FD_WIRE_ANTHROPIC, FD_WIRE_SPEECH } FdWire;

/* Puts the server-sent events of an answer back together as the JSON that the
 * same request returns without streaming. */
FdStream *fd_stream_new(FdWire wire, FdTokOn on, void *ud);
bool      fd_stream_feed(FdStream *s, const char *p, size_t n); /* false = stop */
int       fd_stream_http(const FdStream *s);  /* status from curl's -w, or 0 */
/* false = the answer is not complete; err says why. */
bool      fd_stream_end(FdStream *s, char *out, size_t cap, char *err,
                        size_t errcap);
void      fd_stream_free(FdStream *s);

/* curl's -w for fd_stream_http. */
#define FD_NET_STATUS "\n--FDHTTP:%{http_code}--"
