/* fd_clinical.c - clinical engine bridge (see fd_clinical.h).
 *
 * Spawns dentasm.exe (the merged clinical-AI harness) as a child process,
 * drains its TSV stdout through a non-blocking pipe, parses findings, and
 * maps them to front-desk actions. POSIX fork/exec/pipes, same discipline
 * as fd_llm.c: child stdin/stderr -> /dev/null, stdout -> pipe,
 * hard kill deadline, EINTR/EAGAIN handled, no blocking calls in poll().
 */
#define _POSIX_C_SOURCE 200809L

#include "fd_clinical.h"
#include "fd_store.h"
#include "fd_net.h"
#include "fd_dentcpu.h"
#include "sqlite3.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

struct FdClinicalEngine {
    pid_t   pid;           /* -1 = idle */
    int     rd;            /* its output, -1 = none */
    bool    done;          /* it has ended, the result is there */
    char   *buf;           /* what it wrote */
    size_t  len, cap;
    int64_t deadline_ms;
    bool    cpu;           /* the built-in engine is running */
    char    image[512];    /* kept for the second try, without a GPU */
    int     w, h;
    FdDiagnosis diag;
};

static void diag_reset(FdDiagnosis *d) {
    memset(d, 0, sizeof(*d));
    d->exit_status = -1;
}

/* ---- engine location ---- */

/* First existing candidate beside the program. Not in the working directory nor in the folder
 * above: an engine that somebody left in the downloads would be started. */
static bool find_file(const char *const *cand, size_t n, char *out, size_t cap) {
    char dir[512];
    fd_exe_dir(dir, sizeof(dir));
    for (size_t i = 0; dir[0] && i < n; i++) {
        struct stat st;
        const int len = snprintf(out, cap, "%s/%s", dir, cand[i]);
        if (len > 0 && (size_t)len < cap && stat(out, &st) == 0 && S_ISREG(st.st_mode)) return true;
    }
    return false;
}

static bool find_weights(char *out, size_t cap) {
    static const char *const cand[] = {
        "dentharness/dentnet_v1.dnet", "dentnet_v1.dnet"
    };
    return find_file(cand, sizeof(cand) / sizeof(cand[0]), out, cap);
}

FdStatus fd_clinical_find_engine(char *out, size_t cap) {
#if defined(_WIN32) || defined(__CYGWIN__)
    static const char *const cand[] = {
        "dentharness/build/dentasm.exe", "build/dentasm.exe", "dentasm.exe"
    };
#else
    static const char *const cand[] = {
        "dentharness/build/dentasm", "build/dentasm", "dentasm"
    };
#endif
    const char *want = getenv("FD_ENGINE");
    if (!(want && strcmp(want, FD_CLIN_CPU) == 0) &&
        find_file(cand, sizeof(cand) / sizeof(cand[0]), out, cap)) return FD_OK;
    char weights[768];
    if (!find_weights(weights, sizeof(weights))) return FD_ERR_NOT_FOUND;
    snprintf(out, cap, "%s", FD_CLIN_CPU);
    return FD_OK;
}

/* ---- TSV parsing (pure) ---- */

enum { FLD_MAX = 16 };

/* Cuts a line at its tabs; how many parts there are. */
static int fields(char *line, char *f[FLD_MAX]) {
    int n = 0;
    for (char *p = line; p && n < FLD_MAX;) {
        f[n++] = p;
        if ((p = strchr(p, '\t')) != NULL) *p++ = '\0';
    }
    return n;
}

static int int_of(const char *s, long lo, long hi, int otherwise) {
    char *end;
    const long v = strtol(s, &end, 10);
    return end == s || *end ? otherwise : (int)(v < lo ? lo : v > hi ? hi : v);
}

static double prob_of(const char *s) {
    const double v = strlen(s) > 24 ? 0.0 : strtod(s, NULL); /* so long: a damaged line */
    return v > 1.0 ? 1.0 : v >= 0.0 ? v : 0.0; /* nan, too */
}

FdStatus fd_clinical_parse_tsv(const char *text, size_t len, FdDiagnosis *out) {
    if (!text || !out) return FD_ERR_ARG;
    diag_reset(out);
    char line[4096], *f[FLD_MAX];
    for (size_t at = 0, n; at < len; at += n + 1) {
        const char *const p = text + at, *const nl = memchr(p, '\n', len - at);
        n = nl ? (size_t)(nl - p) : len - at;
        snprintf(line, sizeof(line), "%.*s", (int)(n && p[n - 1] == '\r' ? n - 1 : n), p);
        if (line[0] == '#') {
            if (strstr(line, "untrained")) out->untrained_weights = true;
            if (strncmp(line, "# modality\t", 11) != 0) continue;
            const int k = fields(line + 11, f);
            snprintf(out->modality, sizeof(out->modality), "%s", f[0]);
            if (k > 1) out->modality_p = prob_of(f[1]);
            continue;
        }
        /* roi x y w h quadrant fdi - code finding p. "-" as the code: looked at, nothing found */
        if (strncmp(line, "roi\t", 4) == 0 || fields(line, f) < 11 || strcmp(f[8], "-") == 0 ||
            out->n_findings == FD_CLIN_MAX_FINDINGS) continue;
        FdFinding *const d = &out->findings[out->n_findings++];
        *d = (FdFinding){ .roi = int_of(f[0], 0, 999, -1), .x = int_of(f[1], -100000, 100000, -1),
                          .y = int_of(f[2], -100000, 100000, -1), .w = int_of(f[3], 0, 100000, -1),
                          .h = int_of(f[4], 0, 100000, -1), .quadrant = int_of(f[5], 0, 8, 0),
                          .fdi = int_of(f[6], 0, 999, 0), .p = prob_of(f[10]) };
        snprintf(d->code, sizeof(d->code), "%s", f[8]);
        snprintf(d->finding, sizeof(d->finding), "%s", f[9]);
    }
    return FD_OK;
}

/* ---- finding -> operations action mapping (curated, demo-grade) ---- */

typedef struct {
    const char *code;        /* exact or prefix match                    */
    FdSuggestKind kind;
    const char *cdt;         /* SUGGEST_PROCEDURE                        */
    const char *specialty;   /* SUGGEST_REFERRAL                         */
    const char *why;
} ClinMap;

/* D7210/D7240 are CDT family 72 -> fd_is_major_procedure() == true, so a
 * drafted appointment hits the pre-auth gate and the 48h hard stop. That is
 * the intended clinical -> operations handoff demo. */
static const ClinMap CLIN_MAP[] = {
    { "K02.51", SUGGEST_PROCEDURE, "D1208", NULL,
      "caries limited to enamel - fluoride/prophylaxis track" },
    { "K02.52", SUGGEST_PROCEDURE, "D2391", NULL,
      "caries into dentin - composite restoration" },
    { "K02.62", SUGGEST_PROCEDURE, "D2391", NULL,
      "caries into dentin - composite restoration" },
    { "K02.63", SUGGEST_PROCEDURE, "D3330", NULL,
      "caries into pulp - root canal therapy (quadrant per FDI)" },
    { "K02.3",  SUGGEST_NONE,      NULL, NULL,
      "arrested caries - monitor, no action" },
    { "K03.0",  SUGGEST_NONE,      NULL, NULL,
      "attrition - monitor / occlusal review" },
    { "K03.4",  SUGGEST_NONE,      NULL, NULL,
      "hypercementosis - monitor" },
    { "K03.5",  SUGGEST_NONE,      NULL, NULL,
      "ankylosis - monitor, flag for surgical planning if extracted" },
    { "K04.3",  SUGGEST_NONE,      NULL, NULL,
      "abnormal hard tissue formation - clinician review" },
    { "K04.5",  SUGGEST_PROCEDURE, "D3330", NULL,
      "chronic apical periodontitis - root canal track" },
    { "K04.6",  SUGGEST_REFERRAL,  NULL, "ENDODONTIST",
      "periapical abscess with sinus - urgent endodontic referral" },
    { "K04.7",  SUGGEST_REFERRAL,  NULL, "ENDODONTIST",
      "periapical abscess - urgent endodontic referral" },
    { "K08.3",  SUGGEST_PROCEDURE, "D7240", NULL,
      "retained root - surgical extraction (PRE-AUTH required)" },
    { "K01.0",  SUGGEST_PROCEDURE, "D7240", NULL,
      "embedded tooth - surgical extraction (PRE-AUTH required)" },
    { "K01.1",  SUGGEST_PROCEDURE, "D7210", NULL,
      "impacted tooth - surgical extraction (PRE-AUTH required)" },
    { "K00.1",  SUGGEST_PROCEDURE, "D7210", NULL,
      "supernumerary tooth - extraction (PRE-AUTH required)" },
    { "K09.0",  SUGGEST_REFERRAL,  NULL, "ORAL_SURGEON",
      "developmental odontogenic cyst - oral surgery referral" },
    { "M27.40", SUGGEST_REFERRAL,  NULL, "ORAL_SURGEON",
      "cyst of jaw - oral surgery referral" },
    { "M27.52", SUGGEST_REFERRAL,  NULL, "ENDODONTIST",
      "endodontic overfill - revision referral" },
    { "M27.53", SUGGEST_REFERRAL,  NULL, "ENDODONTIST",
      "endodontic underfill - revision referral" },
    { "S02.5",  SUGGEST_REFERRAL,  NULL, "ENDODONTIST",
      "traumatic tooth fracture - urgent review" },
    { NULL, SUGGEST_NONE, NULL, NULL,
      "unmapped code - clinician review required" }
};

/* The bundled model on the 74 films of DENTEX that it never saw, as dentharness/tools/train_dentex.py
 * prints it: after a new training, these too. */
static const struct { const char *code; int found, had, said; } TESTED[] = {
    { "K01.1", 42, 58, 57 }, { "K02.52", 82, 201, 247 }, { "K04.5", 3, 11, 5 }, { "K02.53", 15, 51, 43 } };

static void suggest(const FdFinding *f, FdSuggestion *out) {
    for (const ClinMap *m = CLIN_MAP; m->code != NULL; m++) {
        const size_t n = strlen(m->code);
        if (strncmp(f->code, m->code, n) == 0 && (!f->code[n] || f->code[n] == '.' || isalnum((unsigned char)f->code[n]))) {
            /* exact match, or code continuation (S02.5 -> S02.5XXA) */
            out->kind = m->kind;
            if (m->cdt) snprintf(out->cdt, sizeof(out->cdt), "%s", m->cdt);
            if (m->specialty) snprintf(out->specialty, sizeof(out->specialty), "%s", m->specialty);
            snprintf(out->why, sizeof(out->why), "%s", m->why);
            return;
        }
    }
    out->kind = SUGGEST_NONE;
    snprintf(out->why, sizeof(out->why), "%s", "unmapped code - clinician review required");
}

void fd_clinical_suggest(const FdFinding *f, FdSuggestion *out) {
    if (!f || !out) return;
    memset(out, 0, sizeof(*out));
    suggest(f, out);
    for (size_t i = 0; i < sizeof(TESTED) / sizeof(TESTED[0]); i++) {
        if (strcmp(f->code, TESTED[i].code) != 0) continue;
        out->found = TESTED[i].found;
        out->had = TESTED[i].had;
        out->said = TESTED[i].said;
        if (out->found * 2 >= out->said && out->said >= 20) return; /* 5 cases prove nothing */
        out->kind = SUGGEST_NONE;
        out->cdt[0] = out->specialty[0] = '\0';
        snprintf(out->why, sizeof(out->why), "too often wrong about this: the dentist looks at the film first");
    }
}

/* ---- engine lifecycle ---- */

FdClinicalEngine *fd_clinical_engine_new(void) {
    FdClinicalEngine *e = calloc(1, sizeof(*e));
    if (!e) return NULL;
    e->pid = -1;
    e->rd = -1;
    e->cap = FD_CLIN_TSV_CAP;
    e->buf = malloc(e->cap);
    if (!e->buf) {
        free(e);
        return NULL;
    }
    return e;
}

/* Its pipe and its process are gone; what it found stays. */
static void ended(FdClinicalEngine *e) {
    if (e->rd >= 0) close(e->rd);
    e->rd = -1;
    e->pid = -1;
}

static void stop(FdClinicalEngine *e) {
    if (fd_clinical_busy(e)) {
        kill(e->pid, SIGKILL);
        waitpid(e->pid, NULL, 0);
    }
    ended(e);
}

void fd_clinical_engine_free(FdClinicalEngine *e) {
    if (!e) return;
    stop(e);
    free(e->buf);
    free(e);
}

bool fd_clinical_busy(const FdClinicalEngine *e) { return e && e->pid > 0 && !e->done; }

/* The side of a square 16-bit picture without a header; 0 = it is not one: the engine decides. */
static int square(const char *image) {
    struct stat st;
    if (stat(image, &st) != 0) return 0;
    const long long pixels = (long long)st.st_size / 2;
    long long side = (long long)__builtin_sqrt((double)pixels);
    while (side * side > pixels) side--;
    return side * side == pixels ? (int)side : 0;
}

static bool ascii(const char *s) {
    while (*s > 0) s++;
    return *s == '\0';
}

FdStatus fd_clinical_start(FdClinicalEngine *e, const char *exe, const char *image, int w, int h,
                           const char *weights) {
    if (!e || !exe || !image || !image[0]) return FD_ERR_ARG;
    if (fd_clinical_busy(e)) return FD_ERR_ARG;

    diag_reset(&e->diag);
    e->len = 0;
    e->done = false;

    /* dentasm cannot open file names beyond ASCII, the built-in engine can */
    e->cpu = strcmp(exe, FD_CLIN_CPU) == 0 || !ascii(exe) || !ascii(image);
    char found[768];
    if (!(weights && weights[0])) { /* dentasm itself looks elsewhere */
        if (find_weights(found, sizeof(found))) weights = found;
        else if (e->cpu) return FD_ERR_NOT_FOUND;
    }
    if (image != e->image) snprintf(e->image, sizeof(e->image), "%s", image);

    if (w == 0 && h == 0) w = h = square(image);
    e->w = w;
    e->h = h;

    int fds[2];
    if (!fd_pipe(fds)) {
        snprintf(e->diag.error, sizeof(e->diag.error), "pipe: %s", strerror(errno));
        return FD_ERR_STORAGE;
    }

    char wide[16], high[16];
    const char *av[10] = { exe };
    int n = 1;
    snprintf(wide, sizeof(wide), "%d", w);
    snprintf(high, sizeof(high), "%d", h);
    if (weights && weights[0]) { av[n++] = "-m"; av[n++] = weights; }
    if (w > 0) { av[n++] = "-W"; av[n++] = wide; }
    if (h > 0) { av[n++] = "-H"; av[n++] = high; }
    av[n] = image;

    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        snprintf(e->diag.error, sizeof(e->diag.error), "fork: %s", strerror(errno));
        return FD_ERR_STORAGE;
    }
    if (pid == 0) {
        /* its messages must not come onto our screen */
        const int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, STDIN_FILENO);
            dup2(nul, STDERR_FILENO);
        }
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]);
        close(fds[1]);
        if (e->cpu) {
            FILE *f = fdopen(STDOUT_FILENO, "w");
            _exit(f ? fd_dentcpu_run(image, w, h, weights, f) : 127);
        }
        execvp(exe, (char *const *)av);
        _exit(127);
    }

    close(fds[1]);
    (void)fcntl(fds[0], F_SETFL, O_NONBLOCK);
    e->pid = pid;
    e->rd = fds[0];
    e->deadline_ms = fd_now_ms() + FD_CLIN_TIMEOUT_S * 1000LL;
    return FD_OK;
}

#define WHY(...) snprintf(e->diag.error, sizeof(e->diag.error), __VA_ARGS__)

static void drain(FdClinicalEngine *e) {
    while (e->len < e->cap) {
        const ssize_t n = read(e->rd, e->buf + e->len, e->cap - e->len);
        if (n > 0) e->len += (size_t)n;
        else if (n == 0 || errno != EINTR) return; /* its end, or nothing yet */
    }
}

/* What came out of it. st: its exit code, -1 = it was killed or crashed. */
static void conclude(FdClinicalEngine *e, int st) {
    if (st == 0 && e->len < e->cap) {
        fd_clinical_parse_tsv(e->buf, e->len, &e->diag);
        e->diag.engine_ok = true;
    } else if (st == 0) { /* half a diagnosis must not pass for a whole one */
        WHY("TSV exceeded %u byte cap - truncated output rejected", FD_CLIN_TSV_CAP);
    } else if (st == 1) {
        e->diag.unreadable = true;
        WHY("not a whole-jaw X-ray, or too unclear: it reads nothing else");
    } else if (st == 2) {
        e->buf[e->len < e->cap ? e->len : e->cap - 1] = '\0';
        const char *const why = strstr(e->buf, "# ERR: ");
        WHY("%.*s", why ? (int)strcspn(why + 7, "\r\n") : 90, why ? why + 7 : "engine usage/input error (exit 2)");
    } else if (st == 0xE0 || st == 0xE1) WHY("weights problem (exit %#x)", st);
    else if (st < 0) WHY("engine killed by signal");
    else WHY("engine failed (exit %d)", st);
    e->diag.exit_status = st;
    e->diag.cpu = e->cpu;
    e->done = true;
}

bool fd_clinical_poll(FdClinicalEngine *e, FdDiagnosis *out) {
    if (!e) return false;
    if (fd_clinical_busy(e)) {
        int status = 0;
        drain(e);
        const pid_t gone = waitpid(e->pid, &status, WNOHANG);
        if (gone) {
            const int st = gone > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            /* no GPU, no driver, no AVX2, or it could not start or crashed: the same work on the CPU */
            const bool again = !e->cpu && (st < 0 || st == 126 || st == 127 || (st >= 0xE2 && st <= 0xE4));
            drain(e); /* what it wrote between our last look and its end */
            ended(e);
            if (!again || fd_clinical_start(e, FD_CLIN_CPU, e->image, e->w, e->h, NULL) != FD_OK) conclude(e, st);
        } else if (fd_now_ms() > e->deadline_ms) {
            stop(e);
            e->done = true;
            WHY("engine timeout after %d s", FD_CLIN_TIMEOUT_S);
        }
    }
    if (out) *out = e->diag;
    return e->done;
}

/* ---- DentBank knowledge references (read-only SQLite index) ---- */

FdStatus fd_clinical_know_open(const char *db_path, void **out_handle) {
    if (!db_path || !out_handle) return FD_ERR_ARG;
    *out_handle = NULL;
    /* Beside the program first, like the X-ray model. */
    char found[768];
    const char *path = db_path;
    if (path[0] != '/' && path[0] != '\\' && strchr(path, ':') == NULL &&
        find_file(&db_path, 1, found, sizeof(found))) path = found;
    char abs[768];
    path = fd_sql_path(path, abs);
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close_v2(db);
        return FD_ERR_NOT_FOUND; /* index not built - callers degrade */
    }
    *out_handle = db;
    return FD_OK;
}

void fd_clinical_know_close(void *handle) { sqlite3_close_v2((sqlite3 *)handle); }

bool fd_clinical_know_lookup(const void *handle, const char *code, FdKnowledgeRef *out) {
    static const char sql[] = "SELECT t.title, t.specialty, t.is_stub, t.n_sources"
        " FROM topic_codes c JOIN topics t ON t.topic_id=c.topic_id"
        " WHERE c.kind='icd10' AND (c.code=?1 OR (length(c.code)>=3 AND ?1 LIKE c.code||'%'))"
        " ORDER BY c.code=?1 DESC, t.is_stub, t.n_sources DESC LIMIT 1";
    sqlite3_stmt *st = NULL;
    if (!handle || !code || !out || !code[0]) return false;
    memset(out, 0, sizeof(*out));
    if (sqlite3_prepare_v2((sqlite3 *)(uintptr_t)handle, sql, -1, &st, NULL) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, code, -1, SQLITE_TRANSIENT);
    const bool found = sqlite3_step(st) == SQLITE_ROW;
    if (found) {
        const unsigned char *const title = sqlite3_column_text(st, 0), *const field = sqlite3_column_text(st, 1);
        snprintf(out->title, sizeof(out->title), "%s", title ? (const char *)title : "");
        snprintf(out->specialty, sizeof(out->specialty), "%s", field ? (const char *)field : "");
        out->stub = sqlite3_column_int(st, 2) != 0;
        out->n_sources = sqlite3_column_int(st, 3);
    }
    sqlite3_finalize(st);
    return found;
}
