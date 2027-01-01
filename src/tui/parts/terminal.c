/* The terminal: raw mode and putting it back, signals, the thread that reads keys, how long a frame took.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* --------------------------- signal pipe ------------------------------ */
static void sig_handler(int sig) {
    if (g_sig_pipe_wr >= 0) {
        /* Carry the signal number so the pump can tell a resize (SIGWINCH)
         * from a shutdown request (SIGTERM/SIGINT). The pipe is written
         * non-blocking: a dropped wake-up is covered by the 500 ms size
         * resync in the main loop. */
        char b = (char)sig;
        ssize_t rc = write(g_sig_pipe_wr, &b, 1);
        (void)rc;
    }
}

/* -------------------------- terminal backend -------------------------- */
static bool term_enter_raw(void) {
    if (tcgetattr(STDIN_FILENO, &g_saved_termios) != 0) return false;
    struct termios raw = g_saved_termios;
    raw.c_iflag &= ~(unsigned)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    raw.c_oflag &= (tcflag_t)~OPOST;
    raw.c_lflag &= ~(unsigned)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) return false;
    g_raw_active = true;
    /* Alternate screen, hide the cursor (the line being written in draws its
     * own; the terminal's stays wherever the last change was painted and
     * blinks there), xterm focus reporting (so refocus can
     * trigger an instant resync), bracketed paste off. Mouse tracking is
     * deliberately NOT enabled: the TUI has no mouse bindings and mouse
     * event bursts are a source of input noise/unreliability. The last one
     * asks terminals that order Arabic themselves (GNOME's) not to: BDSM. */
    const char *seq = "\x1b[?1049h\x1b[?25l\x1b[?1004h\x1b[?2004l\x1b[8l";
    ssize_t rc = write(STDOUT_FILENO, seq, strlen(seq));
    return rc == (ssize_t)strlen(seq);
}

static void term_exit_raw(void) {
    if (!g_raw_active) return;
    /* Restore: exit alt screen, unhide cursor, focus reporting off, paste off. */
    const char *seq = "\x1b[8h\x1b[?2004l\x1b[?1004l\x1b[?25h\x1b[?1049l";
    ssize_t rc = write(STDOUT_FILENO, seq, strlen(seq));
    (void)rc;
    fd_console_font(false);
    tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_termios);
    g_raw_active = false;
}

static bool term_size(int *rows, int *cols) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0) return false;
    *rows = ws.ws_row ? ws.ws_row : MIN_ROWS; /* 0 = size unknown */
    *cols = ws.ws_col ? ws.ws_col : MIN_COLS;
    return true;
}

static int64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

/* --------------------- latency & memory accounting --------------------- */

/* Frame sink: STDOUT for interactive use, /dev/null for --bench so the
 * report stays readable while the full render+write path is still timed. */
static int g_out_fd = STDOUT_FILENO;

typedef struct {
    bool    enabled;
    size_t  count, cap;
    int64_t *s;          /* nanosecond samples */
    int64_t min_ns, max_ns, sum_ns;
} LatStats;

static void lat_record(LatStats *l, int64_t ns) {
    if (l->count == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 1024;
        int64_t *p = (int64_t *)realloc(l->s, nc * sizeof(*p));
        if (!p) return;
        l->s = p;
        l->cap = nc;
    }
    l->s[l->count++] = ns;
    if (l->count == 1 || ns < l->min_ns) l->min_ns = ns;
    if (ns > l->max_ns) l->max_ns = ns;
    l->sum_ns += ns;
}

static int cmp_i64(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) ? 1 : ((x < y) ? -1 : 0);
}

static int64_t lat_pct(const LatStats *l, int pct) {
    if (l->count == 0) return 0;
    int64_t *copy = (int64_t *)malloc(l->count * sizeof(int64_t));
    if (!copy) return 0;
    memcpy(copy, l->s, l->count * sizeof(int64_t));
    qsort(copy, l->count, sizeof(int64_t), cmp_i64);
    size_t idx = (l->count - 1) * (size_t)pct / 100u;
    int64_t v = copy[idx];
    free(copy);
    return v;
}

static void lat_report(FILE *out, const char *label, const LatStats *l) {
    if (l->count == 0) {
        fprintf(out, "[lat] %s: no samples\n", label);
        return;
    }
    const double us = 1e-3; /* ns -> us */
    fprintf(out, "[lat] %-18s n=%zu min=%.1fus avg=%.1fus p50=%.1fus p95=%.1fus p99=%.1fus max=%.1fus\n",
            label, l->count, (double)l->min_ns * us, (double)l->sum_ns / (double)l->count * us,
            (double)lat_pct(l, 50) * us, (double)lat_pct(l, 95) * us,
            (double)lat_pct(l, 99) * us, (double)l->max_ns * us);
}

static void mem_report(FILE *out) {
    struct rusage ru;
    long rss_kb = 0;
    if (getrusage(RUSAGE_SELF, &ru) == 0) rss_kb = ru.ru_maxrss;
#ifdef __APPLE__
    rss_kb /= 1024; /* bytes there */
#endif
    const TuiRenderer *const r = &g_app.renderer;
    fprintf(out, "[mem] peak RSS=%.2f MB | renderer=%.1f KB (%dx%d cells x %zu B x2) | TuiData=%.1f KB\n",
            (double)rss_kb / 1024.0, (double)(r->rows * r->cols) * sizeof(TuiCell) * 2.0 / 1024.0,
            r->rows, r->cols, sizeof(TuiCell), (double)sizeof(TuiData) / 1024.0);
}

/* ------------------------- input reader thread ------------------------- */
/* A dedicated thread blocks on stdin and forwards bytes into a self-pipe,
 * so the main loop's poll() wakes the instant a key arrives. This removes
 * any dependence on console poll() quirks (a known source of "input dead
 * after refocus" on Windows consoles) and keeps input->frame latency at
 * the render path's cost, not the tick period. */
static int  g_in_pipe[2] = { -1, -1 };
static bool g_thread_started = false;

static void *input_thread_main(void *arg) {
    (void)arg;
    char buf[512];
    const bool dbg = getenv("FD_TUI_DEBUG") != NULL;
    for (;;) {
        ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            if (dbg) fprintf(stderr, "[dbg] reader thread: read error %d, exiting\n", errno);
            break; /* stdin gone */
        }
        if (n == 0) break; /* EOF */
        if (dbg) fprintf(stderr, "[dbg] reader thread: %zd bytes\n", n);
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(g_in_pipe[1], buf + off, (size_t)(n - off));
            if (w <= 0) break;
            off += w;
        }
    }
    close(g_in_pipe[1]); /* let the main loop see POLLHUP and stop */
    return NULL;
}

static bool input_thread_start(void) {
    if (pipe(g_in_pipe) != 0) return false;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    bool ok = (pthread_create(&th, &attr, input_thread_main, NULL) == 0);
    pthread_attr_destroy(&attr);
    if (!ok) {
        close(g_in_pipe[0]);
        close(g_in_pipe[1]);
        g_in_pipe[0] = g_in_pipe[1] = -1;
    }
    return ok;
}
