/* fd_voice.c - records speech and turns it into text, on this computer with
 * transcribe.cpp or at a provider. See fd_voice.h for how it is talked to.
 *
 *   fd_voice --check    what this computer would use, and why
 *
 * Three threads: one reads the commands, one records, and main() transcribes,
 * so that a slow model never loses a word and a cancel is heard at once. */
#define _GNU_SOURCE

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __CYGWIN__
#include <windows.h>
#include <mmsystem.h>
#include <sys/cygwin.h>
#endif

#include "fd_host.h"
#include "fd_net.h"
#include "fd_voice.h"

#define RATE      16000
#define MAX_PCM   ((size_t)RATE * FD_VOICE_MAX_S)
#define IDLE_MS   180000   /* then the program ends and the model's memory is free */
#define TAIL_MS   250      /* people press the key on their last syllable */
#define QUIET     100      /* a peak below this (of 32768) is no microphone, -50 dB */

typedef enum { ST_IDLE = 0, ST_REC, ST_FINISH, ST_CANCEL } State;
static atomic_int  g_state;
static atomic_bool g_rec_done = true, g_again;
static atomic_bool g_hold;          /* record, but load no model yet */

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER; /* all below, and stdout */
static pthread_cond_t  g_cv = PTHREAD_COND_INITIALIZER;
static FdVoiceCfg g_cfg;
static bool       g_cfg_new = true;
static int16_t   *g_pcm;
static size_t     g_pcm_n, g_pcm_cap;
static int        g_peak;
static char       g_rec_err[256];
static char       g_wav[512];       /* removed even when we are told to quit */
static char       g_wav_in[512];    /* a file instead of the microphone, once */

static void nap(int ms) {
    const struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
}

/* One line to the front desk; line breaks in the text become blanks. */
static void say(const char *kind, const char *text) {
    char b[FD_VOICE_LINE];
    int n = snprintf(b, sizeof(b) - 1, "%s %s", kind, text);
    if (n < 0) return;
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    fd_scrub(b);
    for (int i = 0; i < n; i++) if (b[i] == '\n') b[i] = ' ';
    b[n++] = '\n';
    pthread_mutex_lock(&g_mx);
    for (int off = 0; off < n;) {
        const ssize_t w = write(STDOUT_FILENO, b + off, (size_t)(n - off));
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        off += (int)w;
    }
    pthread_mutex_unlock(&g_mx);
}

static void quit(int code) {
    if (g_wav[0]) unlink(g_wav);
    _exit(code);
}

/* ------------------------------ recording ------------------------------ */

static void add_pcm(const int16_t *s, size_t n) {
    static int64_t told;
    static int loud;
    pthread_mutex_lock(&g_mx);
    if (g_pcm_n + n > MAX_PCM) n = MAX_PCM - g_pcm_n;
    if (g_pcm_n + n > g_pcm_cap) {
        const size_t cap = g_pcm_cap ? g_pcm_cap * 2 : RATE * 8;
        const size_t want = cap > g_pcm_n + n ? cap : g_pcm_n + n;
        int16_t *p = (int16_t *)realloc(g_pcm, want * sizeof(*p));
        if (p) { g_pcm = p; g_pcm_cap = want; }
        else n = 0;
    }
    if (n) memcpy(g_pcm + g_pcm_n, s, n * sizeof(*s));
    g_pcm_n += n;
    for (size_t i = 0; i < n; i++) {
        const int v = s[i] < 0 ? -s[i] : s[i];
        if (v > loud) loud = v;
        if (v > g_peak) g_peak = v;
    }
    const bool full = g_pcm_n >= MAX_PCM;
    pthread_mutex_unlock(&g_mx);
    int st = ST_REC;
    if (full) atomic_compare_exchange_strong(&g_state, &st, ST_FINISH);
    if (fd_now_ms() - told >= 200) { /* 0-9, by doubling: that is how loudness is heard */
        char b[4];
        int lv = 0;
        for (int v = loud / 64; v && lv < 9; v >>= 1) lv++;
        snprintf(b, sizeof(b), "%d", lv);
        say("level", b);
        told = fd_now_ms();
        loud = 0;
    }
}

/* True until the person has finished, and for the end of the last word. */
static int64_t g_end;
static bool recording(void) {
    const int s = atomic_load(&g_state);
    if (s == ST_REC) return true;
    if (s != ST_FINISH) return false;
    if (!g_end) g_end = fd_now_ms() + TAIL_MS;
    return fd_now_ms() < g_end;
}

/* A program that writes 16 kHz mono 16-bit samples to its output. False when
 * it gave none. */
static bool rec_program(const char *const *av) {
    int p[2];
    if (!fd_pipe(p)) return false;
    const pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); return false; }
    if (pid == 0) {
        const int nul = open("/dev/null", O_RDWR);
        setpgid(0, 0);
        if (nul >= 0) dup2(nul, STDIN_FILENO);
        dup2(p[1], STDOUT_FILENO);
        if (nul >= 0) dup2(nul, STDERR_FILENO);
        for (int i = 3; i < 64; i++) close(i);
        execvp(av[0], (char *const *)av);
        _exit(127);
    }
    close(p[1]);
    bool any = false, eof = false;
    unsigned char b[3200];
    size_t have = 0;
    int64_t killed = 0;
    while (!eof) {
        if (!killed && !recording()) {
            kill(-pid, SIGTERM);
            killed = fd_now_ms();
        }
        if (killed && fd_now_ms() - killed > 400) break;
        struct pollfd f = { p[0], POLLIN, 0 };
        if (poll(&f, 1, 50) <= 0) continue;
        const ssize_t r = read(p[0], b + have, sizeof(b) - have);
        if (r <= 0) { eof = r == 0 || errno != EINTR; continue; }
        have += (size_t)r;
        int16_t s[sizeof(b) / 2];
        for (size_t i = 0; i < have / 2; i++)
            s[i] = (int16_t)(uint16_t)(b[2 * i] | (unsigned)b[2 * i + 1] << 8);
        add_pcm(s, have / 2);
        any = true;
        if (have & 1) b[0] = b[have - 1];
        have &= 1;
    }
    close(p[0]);
    kill(-pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    while (any && recording()) nap(20); /* it ended early: keep what there is */
    return any;
}

#ifdef __CYGWIN__
static void rec_windows(void) {
    enum { N = 8, LEN = RATE / 10 };
    static int16_t buf[N][LEN];
    WAVEHDR h[N];
    HWAVEIN in;
    WAVEFORMATEX f;
    memset(&f, 0, sizeof(f));
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 1;
    f.nSamplesPerSec = RATE;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 2;
    f.nAvgBytesPerSec = RATE * 2;
    const MMRESULT e = waveInOpen(&in, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (e != MMSYSERR_NOERROR) {
        char why[128] = "";
        waveInGetErrorTextA(e, why, sizeof(why));
        snprintf(g_rec_err, sizeof(g_rec_err), waveInGetNumDevs() == 0
                 ? "this computer has no microphone" : "the microphone cannot be used: %s "
                 "(Windows Settings, Privacy, Microphone must allow desktop apps)", why);
        return;
    }
    memset(h, 0, sizeof(h));
    for (int i = 0; i < N; i++) {
        h[i].lpData = (LPSTR)buf[i];
        h[i].dwBufferLength = sizeof(buf[i]);
        waveInPrepareHeader(in, &h[i], sizeof(h[i]));
        waveInAddBuffer(in, &h[i], sizeof(h[i]));
    }
    waveInStart(in);
    int at = 0;
    for (bool on = true; on;) {
        on = recording();
        if (!on) waveInReset(in); /* gives back the part-filled one as well */
        for (; h[at].dwFlags & WHDR_DONE; at = (at + 1) % N) {
            add_pcm(buf[at], h[at].dwBytesRecorded / 2);
            h[at].dwFlags &= ~(DWORD)WHDR_DONE;
            h[at].dwBytesRecorded = 0;
            if (on) waveInAddBuffer(in, &h[at], sizeof(h[at]));
        }
        if (on) nap(30);
    }
    for (int i = 0; i < N; i++) waveInUnprepareHeader(in, &h[i], sizeof(h[i]));
    waveInClose(in);
}
#endif

static void *rec_thread(void *arg) {
    (void)arg;
    g_end = 0;
    const char *own = getenv("FD_VOICE_RECORD");
    if (own && own[0]) {
        const char *av[] = { "sh", "-c", own, NULL };
        if (!rec_program(av))
            snprintf(g_rec_err, sizeof(g_rec_err), "FD_VOICE_RECORD gave no sound: %.150s", own);
    } else {
#ifdef __CYGWIN__
        rec_windows();
#else
#ifdef __APPLE__
        static const char *const AV[][20] = {
            { "rec", "-q", "-t", "raw", "-b", "16", "-e", "signed-integer", "-L", "-r",
              "16000", "-c", "1", "-", NULL },
            { "ffmpeg", "-loglevel", "error", "-f", "avfoundation", "-i", ":default", "-ac",
              "1", "-ar", "16000", "-f", "s16le", "-", NULL } };
#else
        /* parec follows the microphone chosen on a desktop; arecord is what a
         * small device has */
        static const char *const AV[][20] = {
            { "parec", "--format=s16le", "--rate=16000", "--channels=1", "--latency-msec=50",
              NULL },
            { "arecord", "-q", "-t", "raw", "-f", "S16_LE", "-r", "16000", "-c", "1", NULL },
            { "ffmpeg", "-loglevel", "error", "-f", "alsa", "-i", "default", "-ac", "1",
              "-ar", "16000", "-f", "s16le", "-", NULL } };
#endif
        bool ok = false;
        for (size_t i = 0; i < sizeof(AV) / sizeof(AV[0]) && !ok && recording(); i++)
            ok = rec_program(AV[i]);
        if (!ok && recording())
#ifdef __APPLE__
            snprintf(g_rec_err, sizeof(g_rec_err), "no recorder: install sox (brew install "
                     "sox), and allow the microphone for this terminal in System Settings");
#else
            snprintf(g_rec_err, sizeof(g_rec_err), "no sound could be recorded: install "
                     "arecord (package alsa-utils), or set FD_VOICE_RECORD to a command that "
                     "writes 16 kHz mono 16-bit samples");
#endif
#endif
    }
    if (g_rec_err[0] && atomic_load(&g_state) != ST_CANCEL) {
        say("err", g_rec_err); /* now, not when a model has finished loading */
        quit(0);
    }
    atomic_store(&g_rec_done, true);
    return NULL;
}

/* ----------------------------- transcribe.cpp ---------------------------
 * Loaded while running: nobody needs it to run FrontDesk. Its structs start
 * with their size and are filled in by the library, so a longer one of a later
 * version still fits; `room` is that spare space. */
#define TC_STRUCT(name, ...) \
    typedef union { struct { uint64_t size; __VA_ARGS__ } s; char room[1024]; } name
TC_STRUCT(TcLoad, int32_t backend; void *device; bool no_mmap; bool header_only;);
TC_STRUCT(TcDev, const char *name; const char *descr; const char *kind; const char *id;
          uint64_t total; uint64_t free; int32_t type; const char *uuid;);
TC_STRUCT(TcCaps, int32_t rate; int32_t n_lang; const char *const *lang; int32_t stamps;
          bool detect; bool translate; bool streaming;);
TC_STRUCT(TcRun, int32_t task; int32_t stamps; int32_t pnc; int32_t itn; int32_t diarize; const char *lang;);
TC_STRUCT(TcText, const char *full; uint64_t full_n; const char *sure; uint64_t sure_n;
          const char *maybe; uint64_t maybe_n; uint64_t maybe_at;);

#define TC_FUNCS(F) \
    F(const char *, transcribe_status_string, (int)) \
    F(void, transcribe_log_set, (void (*)(int, const char *, void *), void *)) \
    F(int, transcribe_init_backends, (const char *)) \
    F(int, transcribe_device_count, (void)) \
    F(void *, transcribe_device_get, (int)) \
    F(void, transcribe_device_info_init, (TcDev *)) \
    F(int, transcribe_device_get_info, (void *, TcDev *)) \
    F(void *, transcribe_model_device, (const void *)) \
    F(void, transcribe_model_load_params_init, (TcLoad *)) \
    F(int, transcribe_model_load_file, (const char *, const TcLoad *, void **)) \
    F(void, transcribe_model_free, (void *)) \
    F(uint32_t, transcribe_model_roles, (const void *)) \
    F(void, transcribe_capabilities_init, (TcCaps *)) \
    F(int, transcribe_model_get_capabilities, (const void *, TcCaps *)) \
    F(int, transcribe_session_init, (void *, const void *, void **)) \
    F(void, transcribe_session_free, (void *)) \
    F(void, transcribe_set_abort_callback, (void *, bool (*)(void *), void *)) \
    F(void, transcribe_run_params_init, (TcRun *)) \
    F(int, transcribe_run, (void *, const float *, int, const void *)) \
    F(const char *, transcribe_full_text, (const void *)) \
    F(int, transcribe_stream_begin, (void *, const void *, const void *)) \
    F(int, transcribe_stream_feed, (void *, const float *, int, void *)) \
    F(int, transcribe_stream_finalize, (void *, void *)) \
    F(void, transcribe_stream_reset, (void *)) \
    F(void, transcribe_stream_text_init, (TcText *)) \
    F(int, transcribe_stream_get_text, (const void *, TcText *))
enum { TC_OOM = 7, TC_BACKEND = 8 }; /* transcribe_status */
#define TC_DECL(ret, name, args) static ret (*name) args;
TC_FUNCS(TC_DECL)

static bool  g_lib;                /* it is loaded */
static char  g_lib_why[256];       /* or why not */
static char  g_gpu[96];            /* the dedicated graphics card, if any */
static void *g_model, *g_session;
static char  g_loaded[1024];
static bool  g_streams;
static int   g_step;               /* the way of step_at that works here */
static void *g_on;                 /* the device the model is on */
static atomic_bool g_preview;      /* the run is only for the screen */

static bool aborted(void *ud) {
    (void)ud;
    const int s = atomic_load(&g_state);
    return s == ST_CANCEL || (atomic_load(&g_preview) && s == ST_FINISH);
}

/* The i-th device to try: dedicated GPUs, integrated ones, the processor. */
static void *dev_at(int i, TcDev *d) {
    static const int ORDER[] = { 1, 2, 0 };
    for (int o = 0; o < 3; o++)
        for (int k = 0; k < transcribe_device_count(); k++) {
            void *h = transcribe_device_get(k);
            transcribe_device_info_init(d);
            if (transcribe_device_get_info(h, d) == 0 && d->s.type == ORDER[o] && i-- == 0) return h;
        }
    return NULL;
}

/* The i-th way to run a model, best first: word by word on a GPU, then the
 * whole recording at once, which needs less memory, there or on the processor. */
static bool step_at(int i, bool streams, void **dev, TcDev *d, bool *stream) {
    int gpus = 0;
    while (dev_at(gpus, d) && d->s.type != 0) gpus++;
    const int n = !streams ? 0 : gpus ? gpus : 1;
    *stream = i < n;
    *dev = dev_at(i < n ? i : i - n, d);
    return *dev != NULL;
}

static bool lib_load(void) {
    static bool tried;
    if (tried) return g_lib;
    tried = true;
    char dir[600], path[700], os[1024];
    const char *own = getenv("FD_VOICE_LIB");
    if (own && own[0]) snprintf(dir, sizeof(dir), "%s", own);
    else {
        fd_exe_dir(dir, sizeof(dir) - 8);
        strcat(dir, "/voice");
    }
#if defined(__CYGWIN__)
    snprintf(path, sizeof(path), "%s/transcribe.dll", dir);
#elif defined(__APPLE__)
    snprintf(path, sizeof(path), "%s/libtranscribe.dylib", dir);
#else
    snprintf(path, sizeof(path), "%s/libtranscribe.so", dir);
#endif
    if (access(path, R_OK) != 0) {
        snprintf(g_lib_why, sizeof(g_lib_why), "the speech library is not installed (%.150s): "
                 "get_voice.sh fetches it", path);
        return false;
    }
#ifdef __CYGWIN__
    wchar_t w[1024];
    cygwin_conv_path(CCP_POSIX_TO_WIN_W | CCP_ABSOLUTE, path, w, sizeof(w));
    HMODULE h = LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) snprintf(g_lib_why, sizeof(g_lib_why), "transcribe.dll does not load (error %lu)",
                     (unsigned long)GetLastError());
#define TC_SYM(ret, name, args) \
    if (h) { const FARPROC p_ = GetProcAddress(h, #name); memcpy(&name, &p_, sizeof(p_)); } \
    if (h && !name) { snprintf(g_lib_why, sizeof(g_lib_why), "no " #name " in it"); return false; }
#else
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) snprintf(g_lib_why, sizeof(g_lib_why), "transcribe.cpp does not load: %.180s", dlerror());
#define TC_SYM(ret, name, args) \
    if (h) { void *p_ = dlsym(h, #name); memcpy(&name, &p_, sizeof(p_)); } \
    if (h && !name) { snprintf(g_lib_why, sizeof(g_lib_why), "no " #name " in it"); return false; }
#endif
    TC_FUNCS(TC_SYM)
    if (!h) return false;
    if (!getenv("FD_VOICE_LOG")) transcribe_log_set(NULL, NULL);
    fd_os_path(dir, os, sizeof(os));
    const int e = transcribe_init_backends(os);
    if (e != 0) {
        snprintf(g_lib_why, sizeof(g_lib_why), "transcribe.cpp: %.150s", transcribe_status_string(e));
        return false;
    }
    TcDev d;
    if (dev_at(0, &d) && d.s.type == 1)
        snprintf(g_gpu, sizeof(g_gpu), "%s", d.s.descr ? d.s.descr : "GPU");
    g_lib = true;
    return true;
}

/* Is this file a model that transcribes? Reads its header only. */
static bool is_speech(const char *path) {
    TcLoad p;
    void *m = NULL;
    char os[1024];
    fd_os_path(path, os, sizeof(os));
    transcribe_model_load_params_init(&p);
    p.s.header_only = true;
    if (transcribe_model_load_file(os, &p, &m) != 0 || !m) return false;
    const bool ok = (transcribe_model_roles(m) & 1u) != 0;
    transcribe_model_free(m);
    return ok;
}

/* Can a model of this size keep up with someone speaking? Large ones only on a
 * graphics card of their own with room for them and the screen. Measured with
 * Voxtral (2.7 GB) on a small card: seconds late, where Cohere's Arabic model,
 * which knows English as well, takes 0.3 s. */
static bool keeps_up(uint64_t size) {
    TcDev d;
    return size < (uint64_t)1 << 30 ||
           (dev_at(0, &d) && d.s.type == 1 && d.s.total / 4 * 3 >= size + size / 3);
}

/* The chosen file, or a speech model in the usual places: for Arabic one made
 * for Arabic; for English another one if it is quick enough here, else that. */
static bool find_model(const char *want, char *out, size_t cap) {
    const bool arabic = strcmp(g_cfg.lang, "ar") == 0;
    char dir[FD_MODEL_DIRS][640];
    size_t n = 1;
    struct stat st;
    if (want[0]) {
        snprintf(out, cap, "%s", want);
        if (stat(want, &st) != 0) return false;
        if (!S_ISDIR(st.st_mode)) return true;
        snprintf(dir[0], sizeof(dir[0]), "%s", want);
    } else {
        n = fd_model_dirs(dir);
    }
    for (size_t i = 0; i < 3 * n; i++) { /* all folders for the best kind, then the next */
        DIR *d = opendir(dir[i % n]);
        for (const struct dirent *e; d && (e = readdir(d)) != NULL;) {
            const size_t l = strlen(e->d_name);
            if (l < 6 || strcasecmp(e->d_name + l - 5, ".gguf") != 0) continue;
            if (snprintf(out, cap, "%s/%s", dir[i % n], e->d_name) >= (int)cap) continue;
            const size_t kind = strcasestr(e->d_name, "arabic") ? !arabic : arabic ? 1 :
                stat(out, &st) == 0 && keeps_up((uint64_t)st.st_size) ? 0 : 2;
            if (i / n != kind) continue;
            if (is_speech(out)) { closedir(d); return true; }
        }
        if (d) closedir(d);
    }
    out[0] = '\0';
    return false;
}

static const char *base(const char *p) {
    const char *s = strrchr(p, '/'), *b = strrchr(p, '\\');
    return b > s ? b + 1 : s ? s + 1 : p;
}

static void model_drop(void) {
    if (g_session) transcribe_session_free(g_session);
    if (g_model) transcribe_model_free(g_model);
    g_session = g_model = g_on = NULL;
    g_loaded[0] = '\0';
}

/* Has it ready to run in the first way from g_step on that works. */
static bool model_load(const char *path, char *err, size_t errcap) {
    if (g_session && strcmp(g_loaded, path) == 0) return true;
    if (strcmp(g_loaded, path) != 0) {
        model_drop();
        g_step = 0;
    }
    char os[1024], b[200];
    TcLoad p;
    TcCaps c;
    TcDev d;
    struct stat st;
    void *dev, *head = NULL;
    fd_os_path(path, os, sizeof(os));
    transcribe_model_load_params_init(&p);
    p.s.header_only = true;
    transcribe_capabilities_init(&c);
    int e = transcribe_model_load_file(os, &p, &head);
    if (e == 0) e = transcribe_model_get_capabilities(head, &c);
    if (head) transcribe_model_free(head);
    const uint64_t size = stat(path, &st) == 0 ? (uint64_t)st.st_size : 0;
    for (int tried = e; tried == 0; g_step++) {
        if (!step_at(g_step, c.s.streaming, &dev, &d, &g_streams)) break;
        /* ponytail: streaming takes about a third more memory than the file;
         * a wrong guess costs one failed load, then the next way is used */
        if (g_streams && d.s.type != 0 && d.s.free && d.s.free < size + size / 3) {
            e = TC_OOM;
            continue;
        }
        if (dev != g_on) {
            model_drop();
            snprintf(b, sizeof(b), "this computer, %.80s on %.80s", base(path), d.s.descr);
            say("using", b);
            transcribe_model_load_params_init(&p);
            p.s.device = dev;
            e = transcribe_model_load_file(os, &p, &g_model);
            if (e != 0) continue;
            g_on = dev;
            snprintf(g_loaded, sizeof(g_loaded), "%s", path);
        }
        e = transcribe_session_init(g_model, NULL, &g_session);
        if (e != 0) continue;
        transcribe_set_abort_callback(g_session, aborted, NULL);
        transcribe_device_info_init(&d);
        if (transcribe_device_get_info(dev, &d) != 0) d.s.free = 0;
        unsigned long long room = (unsigned long long)d.s.free;
#ifdef _SC_AVPHYS_PAGES /* what is no card's own is everybody's */
        const unsigned long long ram = (unsigned long long)sysconf(_SC_AVPHYS_PAGES) *
                                       (unsigned long long)sysconf(_SC_PAGESIZE);
        if (d.s.type != 1 && ram < room) room = ram;
#endif
        snprintf(b, sizeof(b), "%llu %d", room >> 20, d.s.type == 1);
        say("room", b);
        return true;
    }
    model_drop();
    g_step = 0;
    snprintf(err, errcap, "%.80s cannot be used: %.120s", base(path), transcribe_status_string(e));
    return false;
}

/* Tells the model the language of the program if it knows that one. With
 * English one that finds the language by itself is left to do so. */
static const TcRun *run_opt(void) {
    static TcRun p;
    static char lang[sizeof(g_cfg.lang)];
    TcCaps c;
    pthread_mutex_lock(&g_mx);
    memcpy(lang, g_cfg.lang, sizeof(lang));
    pthread_mutex_unlock(&g_mx);
    transcribe_run_params_init(&p);
    transcribe_capabilities_init(&c);
    if (!lang[0] || transcribe_model_get_capabilities(g_model, &c) != 0) return &p;
    if (c.s.detect && strcmp(lang, "en") == 0) return &p;
    for (int i = 0; i < c.s.n_lang; i++)
        if (strcmp(c.s.lang[i], lang) == 0) p.s.lang = lang;
    return &p;
}

static void trimmed(const char *t, size_t n, char *out, size_t cap) {
    while (n && strchr(" \r\n\t", *t)) t++, n--;
    while (n && strchr(" \r\n\t", t[n - 1])) n--;
    snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), t);
}

/* Samples from `at` on, as floats; waits for some. 0 = there are no more. */
static size_t take(size_t at, float *f, size_t max) {
    for (;;) {
        const bool done = atomic_load(&g_rec_done);
        pthread_mutex_lock(&g_mx);
        size_t n = g_pcm_n > at ? g_pcm_n - at : 0;
        if (n > max) n = max;
        if (n >= RATE / 10 || done)
            for (size_t i = 0; i < n; i++) f[i] = (float)g_pcm[at + i] / 32768.0f;
        else n = 0;
        pthread_mutex_unlock(&g_mx);
        if (n || done || atomic_load(&g_state) == ST_CANCEL) return n;
        nap(20);
    }
}

/* As the words are spoken. */
static int run_stream(char *out, size_t cap) {
    static float f[RATE / 2];
    static char was[FD_VOICE_LINE];
    size_t at = 0, n;
    was[0] = '\0';
    transcribe_stream_reset(g_session);
    int e = transcribe_stream_begin(g_session, run_opt(), NULL);
    while (e == 0 && (n = take(at, f, RATE / 2)) > 0) {
        TcText t;
        at += n;
        e = transcribe_stream_feed(g_session, f, (int)n, NULL);
        transcribe_stream_text_init(&t);
        if (e != 0 || transcribe_stream_get_text(g_session, &t) != 0 || !t.s.full) continue;
        trimmed(t.s.full, (size_t)t.s.full_n, out, cap);
        if (strcmp(out, was) != 0) say("part", out);
        snprintf(was, sizeof(was), "%s", out);
    }
    return e == 0 ? transcribe_stream_finalize(g_session, NULL) : e;
}

/* All of it at once, which needs less memory. While the person speaks, what
 * there is so far is run for the screen, if that is quick enough. */
static int run_whole(char *out, size_t cap) {
    int e = 0;
    float *f = (float *)malloc(MAX_PCM * sizeof(*f));
    if (!f) return TC_OOM;
    int64_t cost = 0;
    for (size_t at = 0, shown = 0;;) {
        const size_t n = take(at, f + at, MAX_PCM - at);
        at += n;
        const bool last = n == 0;
        if (atomic_load(&g_state) == ST_CANCEL) break;
        if (!last && (at < shown + RATE * 3 / 2 || cost > 1500 || atomic_load(&g_rec_done))) continue;
        if (at == 0) break;
        const int64_t t0 = fd_now_ms();
        atomic_store(&g_preview, !last);
        e = transcribe_run(g_session, f, (int)at, run_opt());
        atomic_store(&g_preview, false);
        cost = fd_now_ms() - t0;
        shown = at;
        if (last) break;
        const char *t = transcribe_full_text(g_session);
        trimmed(t ? t : "", t ? strlen(t) : 0, out, cap);
        if (e == 0 && out[0]) say("part", out);
        if (e == TC_OOM || e == TC_BACKEND) break;
    }
    free(f);
    return e;
}

static bool local_run(const char *model, char *out, size_t cap, char *err, size_t errcap) {
    int e;
    for (;;) { /* what was said is kept, so a smaller way can start from the top */
        if (!model_load(model, err, errcap)) return false;
        e = g_streams ? run_stream(out, cap) : run_whole(out, cap);
        if (e == 0 || atomic_load(&g_state) == ST_CANCEL) break;
        transcribe_session_free(g_session); /* a failed one may abort the program */
        g_session = NULL;
        g_step++;
    }
    const char *t = transcribe_full_text(g_session);
    trimmed(t ? t : "", t ? strlen(t) : 0, out, cap);
    return e == 0;
}

/* ------------------------------ provider ------------------------------- */

/* The recording as a file that only this user can read, in memory where the system lets us. */
static bool wav_write(char *err, size_t errcap) {
    const char *const DIRS[] = {
#ifdef __linux__
        "/dev/shm",
#endif
        getenv("TMPDIR"), getenv("TEMP"), "/tmp" };
    int fd = -1;
    for (size_t i = 0; i < sizeof(DIRS) / sizeof(DIRS[0]) && fd < 0; i++) {
        if (!DIRS[i] || !DIRS[i][0]) continue;
        snprintf(g_wav, sizeof(g_wav), "%s/fdvoiceXXXXXX", DIRS[i]);
        fd = fd_temp(g_wav);
    }
    if (fd < 0) {
        g_wav[0] = '\0';
        snprintf(err, errcap, "the recording cannot be written: %s", strerror(errno));
        return false;
    }
    const uint32_t data = (uint32_t)(g_pcm_n * 2);
    unsigned char h[44] = "RIFF\0\0\0\0WAVEfmt \20\0\0\0\1\0\1\0";
    const struct { int at; uint32_t v; } F[] = { { 4, data + 36 }, { 24, RATE },
        { 28, RATE * 2 }, { 32, 2 | 16u << 16 }, { 40, data } };
    memcpy(h + 36, "data", 4);
    for (size_t i = 0; i < sizeof(F) / sizeof(F[0]); i++)
        for (int k = 0; k < 4; k++) h[F[i].at + k] = (unsigned char)(F[i].v >> 8 * k);
    FILE *o = fdopen(fd, "wb");
    /* every computer this runs on is little-endian, as WAV is */
    bool ok = o && fwrite(h, 1, 44, o) == 44 && fwrite(g_pcm, 2, g_pcm_n, o) == g_pcm_n;
    if (o) ok = fclose(o) == 0 && ok;
    else close(fd);
    if (!ok) snprintf(err, errcap, "the recording cannot be written: %s", strerror(errno));
    return ok;
}

typedef struct { FdStream *s; char part[FD_VOICE_LINE]; } Up;

static bool up_tok(void *ud, FdTokKind k, const char *t) {
    Up *u = (Up *)ud;
    if (k == FD_TOK_TEXT) {
        const size_t n = strlen(u->part);
        snprintf(u->part + n, sizeof(u->part) - n, "%s", t);
        say("part", u->part);
    }
    return atomic_load(&g_state) != ST_CANCEL;
}

static bool up_on(void *ud, const char *p, size_t n) {
    return fd_stream_feed(((Up *)ud)->s, p, n);
}

static bool provider_run(char *out, size_t cap, char *err, size_t errcap) {
    static const char *const AV[] = { "-s", "-S", "-N", "--connect-timeout", "8",
        "--speed-limit", "1", "--speed-time", "60", "--max-time", "180", "-w", FD_NET_STATUS,
        "--config", "-", NULL };
    static bool failed; /* then look for that computer anew */
    char os[600], b[1100], url[sizeof(g_cfg.url)], key[sizeof(g_cfg.key)], pin[64] = "";
    snprintf(url, sizeof(url), "%s", g_cfg.url);
    snprintf(key, sizeof(key), "%s", g_cfg.key);
    if (g_cfg.host[0]) { /* found while the person speaks */
        FdHost h;
        if (!fd_host_ready(g_cfg.host, failed, &h, err, errcap)) return false;
        snprintf(url, sizeof(url), "%s" FD_HOST_SPEECH, h.base);
        snprintf(key, sizeof(key), "%s", h.key);
        snprintf(pin, sizeof(pin), "%s", h.pin);
        snprintf(b, sizeof(b), "the models of %s", h.name);
        say("using", b);
    }
    while (!atomic_load(&g_rec_done)) nap(20);
    if (!wav_write(err, errcap)) { unlink(g_wav); g_wav[0] = '\0'; return false; }
    fd_os_path(g_wav, os, sizeof(os));
    FdStr cfg = { 0 };
    fd_curl_opt(&cfg, "url", url);
    fd_curl_pin(&cfg, pin);
    fd_curl_direct(&cfg, url);
    if (key[0]) {
        snprintf(b, sizeof(b), "Authorization: Bearer %s", key);
        fd_curl_opt(&cfg, "header", b);
    }
    snprintf(b, sizeof(b), "model=%s", g_cfg.model);
    fd_curl_opt(&cfg, "form-string", b);
    if (strcmp(g_cfg.lang, "ar") == 0) fd_curl_opt(&cfg, "form-string", "language=ar");
    fd_curl_opt(&cfg, "form-string", "stream=true");
    fd_curl_opt(&cfg, "form-string", "response_format=json");
    snprintf(b, sizeof(b), "file=@\"%s\";filename=speech.wav;type=audio/wav", os);
    fd_curl_opt(&cfg, "form", b);

    Up u = { 0 };
    u.s = fd_stream_new(FD_WIRE_SPEECH, up_tok, &u);
    char detail[512] = "out of memory", *body = (char *)malloc(1u << 16);
    bool ok = false;
    const int rc = u.s && body ? fd_curl(AV, &cfg, up_on, &u, detail, sizeof(detail)) : -1;
    unlink(g_wav);
    g_wav[0] = '\0';
    failed = rc != 0;
    if (rc != 0) {
        fd_curl_why(rc, url, 60, detail, err, errcap);
    } else if (fd_stream_end(u.s, body, 1u << 16, err, errcap)) {
        size_t at = 0;
        JNode *j = json_parse_at(body, &at);
        const JNode *t = jd_get(j, "text");
        ok = fd_stream_http(u.s) < 400 && jd_is_str(t);
        if (ok) trimmed(t->s, strlen(t->s), out, cap);
        else {
            fd_net_error_text(body, detail, sizeof(detail));
            snprintf(err, errcap, "the speech service said (HTTP %d): %.300s", fd_stream_http(u.s), detail);
        }
        jnode_free(j);
    }
    fd_stream_free(u.s);
    free(body);
    return ok;
}

/* ------------------------------- choice -------------------------------- */

static bool g_local;

/* Decides who transcribes. False with the reason when nobody can. */
static bool choose(char *model, size_t cap, char *err, size_t errcap) {
    const FdVoiceCfg *c = &g_cfg;
    const bool cloud = c->host[0] || c->key[0] || fd_url_here(c->url);
    char b[400];
    const bool look = c->engine != FD_VOICE_PROVIDER;
    const bool lib = look && lib_load(), have = lib && find_model(c->file, model, cap);
    g_local = c->engine == FD_VOICE_LOCAL || (look && have && (g_gpu[0] || !cloud));
    if (g_local && !have) {
        if (!lib) snprintf(err, errcap, "%s", g_lib_why);
        else snprintf(err, errcap, c->file[0] ? "there is no speech model at %.200s"
                      : "no speech model (.gguf) was found: name one in the settings", c->file);
        return false;
    }
    if (!g_local && !cloud) {
        snprintf(err, errcap, "speech needs %s a key for %.60s: agent settings (O), Speech key",
                 c->engine == FD_VOICE_AUTO ? "a speech model on this computer, or" : "", c->url);
        return false;
    }
    if (!g_local && c->host[0]) { /* provider_run says which computer it is */
        say("room", "999999 0");
        return true;
    }
    if (!g_local && c->key[0] && strncmp(c->url, "https://", 8) != 0 && !fd_url_here(c->url)) {
        snprintf(err, errcap, "refusing to send a key and speech over plain http - use https");
        return false;
    }
    if (g_local) return true; /* model_load says on what */
    snprintf(b, sizeof(b), "provider, %.60s at %.*s", c->model, (int)(strcspn(c->url + 8, "/") + 8), c->url);
    say("using", b);
    say("room", "999999 0");
    return true;
}

/* ------------------------------- commands ------------------------------ */

static void command(char *l) {
    char *v = strchr(l, ' ');
    if (v) *v++ = '\0';
    else v = l + strlen(l);
    int st = ST_REC;
    if (strcmp(l, "stop") == 0) {
        atomic_compare_exchange_strong(&g_state, &st, ST_FINISH);
    } else if (strcmp(l, "cancel") == 0) {
        if (atomic_load(&g_state) != ST_IDLE) atomic_store(&g_state, ST_CANCEL);
    } else if (strcmp(l, "hold") == 0 || strcmp(l, "go") == 0) {
        atomic_store(&g_hold, l[0] == 'h');
    } else {
        pthread_mutex_lock(&g_mx);
        FdVoiceCfg was = g_cfg;
        if (strcmp(l, "engine") == 0) {
            for (int i = 0; i < 3; i++)
                if (strcmp(v, fd_voice_engine_name(i)) == 0) g_cfg.engine = i;
        } else if (strcmp(l, "file") == 0) snprintf(g_cfg.file, sizeof(g_cfg.file), "%s", v);
        else if (strcmp(l, "url") == 0) snprintf(g_cfg.url, sizeof(g_cfg.url), "%s", v);
        else if (strcmp(l, "model") == 0) snprintf(g_cfg.model, sizeof(g_cfg.model), "%s", v);
        else if (strcmp(l, "key") == 0) snprintf(g_cfg.key, sizeof(g_cfg.key), "%s", v);
        else if (strcmp(l, "host") == 0) snprintf(g_cfg.host, sizeof(g_cfg.host), "%s", v);
        else if (strcmp(l, "lang") == 0) snprintf(g_cfg.lang, sizeof(g_cfg.lang), "%s", v);
        else if (strcmp(l, "tls") == 0) fd_net_any(strcmp(v, "any") == 0);
        else if (strcmp(l, "wav") == 0) snprintf(g_wav_in, sizeof(g_wav_in), "%s", v);
        g_cfg_new = g_cfg_new || memcmp(&was, &g_cfg, sizeof(was)) != 0;
        if (strcmp(l, "start") == 0) {
            st = ST_IDLE;
            if (atomic_compare_exchange_strong(&g_state, &st, ST_REC)) pthread_cond_signal(&g_cv);
            else atomic_store(&g_again, true); /* the cancelled one is still ending */
        }
        pthread_mutex_unlock(&g_mx);
    }
}

/* The recording from a WAV file: 16 bits, any rate, one or more channels. */
static bool wav_read(const char *path, char *err, size_t errcap) {
    FILE *f = fopen(path, "rb");
    unsigned char h[24];
    uint32_t rate = 0, ch = 0, bits = 0, kind = 0, left = 0;
    bool ok = f && fread(h, 1, 12, f) == 12 && memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "WAVE", 4) == 0;
    while (ok && !left) { /* chunks: name, length, content */
        if (fread(h, 1, 8, f) != 8) break;
        const uint32_t n = h[4] | (uint32_t)h[5] << 8 | (uint32_t)h[6] << 16 | (uint32_t)h[7] << 24;
        if (memcmp(h, "data", 4) == 0) { left = n; break; }
        const bool fmt = memcmp(h, "fmt ", 4) == 0 && n >= 16;
        if (fmt && fread(h, 1, 16, f) != 16) break;
        if (fmt) {
            kind = h[0] | (uint32_t)h[1] << 8;
            ch = h[2] | (uint32_t)h[3] << 8;
            rate = h[4] | (uint32_t)h[5] << 8 | (uint32_t)h[6] << 16 | (uint32_t)h[7] << 24;
            bits = h[14] | (uint32_t)h[15] << 8;
        }
        if (n > 1u << 24 || fseek(f, (long)(n - (fmt ? 16 : 0) + (n & 1)), SEEK_CUR) != 0) break;
    }
    ok = ok && left && (kind == 1 || kind == 0xFFFE) && bits == 16 && ch >= 1 && ch <= 8 &&
         rate >= 4000 && rate <= 192000;
    int16_t s[8], out[1024];
    size_t n = 0;
    double at = 0; /* the next sample wanted, counted in frames of the file */
    int was = 0;
    if (ok && left / (2 * ch) / rate > FD_VOICE_MAX_S) {
        snprintf(err, errcap, "the recording is longer than %d seconds", FD_VOICE_MAX_S);
        ok = false;
    }
    for (uint64_t i = 0; ok && i < left / (2 * ch) && fread(s, 2, ch, f) == ch; i++) {
        int v = 0;
        for (uint32_t k = 0; k < ch; k++) v += s[k];
        v /= (int)ch;
        for (; at <= (double)i; at += (double)rate / RATE) { /* on the line between two */
            const double part = i ? at - (double)(i - 1) : 1;
            out[n++] = (int16_t)(was + (int)((v - was) * part));
        }
        was = v;
        if (n > 1000) add_pcm(out, n), n = 0; /* a frame gives at most 5 */
    }
    if (ok) add_pcm(out, n);
    if (f) fclose(f);
    if (!ok && !err[0]) snprintf(err, errcap, "this is no recording that can be read: WAV, 16 bits");
    return ok;
}

static void *cmd_thread(void *arg) {
    char b[1024];
    size_t n = 0;
    (void)arg;
    for (int64_t busy = fd_now_ms();;) {
        struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
        const int k = poll(&p, 1, 5000);
        if (atomic_load(&g_state) != ST_IDLE) busy = fd_now_ms();
        if (k == 0 && fd_now_ms() - busy > IDLE_MS) quit(0);
        if (k <= 0) continue;
        const ssize_t r = read(STDIN_FILENO, b + n, sizeof(b) - n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) quit(0); /* the front desk has closed */
        busy = fd_now_ms();
        n += (size_t)r;
        for (char *nl; (nl = memchr(b, '\n', n)) != NULL;) {
            *nl = '\0';
            command(b);
            const size_t used = (size_t)(nl - b) + 1;
            memmove(b, b + used, n -= used);
        }
        if (n == sizeof(b)) n = 0; /* no command is that long */
    }
    return NULL;
}

static void dictate(void) {
    static char text[FD_VOICE_LINE];
    static char model[1024];
    static bool ready;
    char err[400] = "";
    pthread_t t;
    pthread_mutex_lock(&g_mx);
    g_pcm_n = 0;
    g_peak = 0;
    g_rec_err[0] = '\0';
    ready = ready && !g_cfg_new;
    g_cfg_new = false;
    pthread_mutex_unlock(&g_mx);
    text[0] = '\0';
    /* Listen first: whatever loads, loads while the person speaks. */
    atomic_store(&g_rec_done, false);
    const bool file = g_wav_in[0] != '\0';
    const bool on = !file && pthread_create(&t, NULL, rec_thread, NULL) == 0;
    bool have = on;
    if (file) have = wav_read(g_wav_in, err, sizeof(err));
    g_wav_in[0] = '\0';
    if (!on) atomic_store(&g_rec_done, true);
    else say("rec", "");
    while (atomic_load(&g_hold) && atomic_load(&g_state) != ST_CANCEL) nap(10);
    bool ok = have && atomic_load(&g_state) != ST_CANCEL &&
              (ready || (ready = choose(model, sizeof(model), err, sizeof(err))));
    if (ok) ok = g_local ? local_run(model, text, sizeof(text), err, sizeof(err))
                         : provider_run(text, sizeof(text), err, sizeof(err));
    int st = ST_REC; /* nobody waits for the end of a dictation that failed */
    if (!ok) atomic_compare_exchange_strong(&g_state, &st, ST_CANCEL);
    if (on) pthread_join(t, NULL);
    if (atomic_load(&g_state) == ST_CANCEL && !err[0]) say("err", "");
    else if (!ok) say("err", err[0] ? err : "out of memory");
    else if (g_peak < QUIET) say("err", "nothing was heard: is the microphone on, and not muted?");
    else say("text", text);
    if (g_pcm) memset(g_pcm, 0, g_pcm_n * sizeof(*g_pcm));
    atomic_store(&g_state, atomic_exchange(&g_again, false) ? ST_REC : ST_IDLE);
}

static int check(void) {
    char model[1024] = "", err[400] = "";
    fd_voice_service(&g_cfg, 0);
    fd_voice_env_key(&g_cfg);
    const char *f = getenv("FD_VOICE_MODEL");
    snprintf(g_cfg.file, sizeof(g_cfg.file), "%s", f ? f : "");
    if (lib_load())
        for (int i = 0; i < transcribe_device_count(); i++) {
            TcDev d;
            transcribe_device_info_init(&d);
            if (transcribe_device_get_info(transcribe_device_get(i), &d) != 0) continue;
            printf("device  %s (%s%s), %llu of %llu MB free\n", d.s.descr, d.s.kind,
                   d.s.type == 1 ? ", dedicated" : "", (unsigned long long)d.s.free >> 20,
                   (unsigned long long)d.s.total >> 20);
        }
    else printf("local   %s\n", g_lib_why);
    if (g_lib && find_model(g_cfg.file, model, sizeof(model))) printf("model   %s\n", model);
    fflush(stdout);
    const bool ok = choose(model, sizeof(model), err, sizeof(err));
    if (!ok) printf("nobody  %s\n", err);
    else if (g_local) printf("using this computer\n");
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc > 1) {
        if (strcmp(argv[1], "--check") == 0) return check();
        fprintf(stderr, "fd_voice turns speech into text for fd_tui (Ctrl+R there).\n"
                        "fd_voice --check    what this computer would use\n");
        return strcmp(argv[1], "--help") == 0 ? 0 : 2;
    }
    pthread_t t;
    if (pthread_create(&t, NULL, cmd_thread, NULL) != 0) return 1;
    for (;;) {
        pthread_mutex_lock(&g_mx);
        while (atomic_load(&g_state) == ST_IDLE) pthread_cond_wait(&g_cv, &g_mx);
        pthread_mutex_unlock(&g_mx);
        dictate();
    }
}
