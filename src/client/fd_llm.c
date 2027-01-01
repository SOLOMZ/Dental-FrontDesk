/* fd_llm.c - runs llama.cpp's llama-server as a child. See fd_llm.h. */
#define _GNU_SOURCE

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __CYGWIN__
#include <windows.h>
#elif defined(__linux__)
#include <sys/prctl.h>
#endif

#include "fd_lang.h"
#include "fd_host.h"
#include "fd_llm.h"
#include "fd_sha256.h"

#define IDLE_S "1800"   /* then the server lets go of the model by itself */

extern char **environ;
void (*fd_llm_changed)(void);

static struct {
    pthread_mutex_t mx; /* everything below */
    FdLlmState state;
    bool  thread, want;
    FdChatLlm cfg;      /* the one that is wanted */
    char *warm;
    int   hold;         /* open as long as the server may live, else -1 */
    int   port;
    int   lanes;
    long  need;
    char  key[33];
    char  file[256];    /* of the last one, without its folder */
    char  why[300];
    bool  warming;      /* it reads its instructions: a question waits for that */
    bool  ahead;        /* or the conversation, see fd_llm_ahead() */
    char  keep[512];    /* the folder for what it has read, "" = none */
    char  id[600];      /* what must be the same for a file there to fit */
    char  kept[40];     /* the one that belongs to the running model, "" = none */
    time_t asked;       /* the last question */
} g = { .mx = PTHREAD_MUTEX_INITIALIZER, .hold = -1 };

static void changed(void) { if (fd_llm_changed) fd_llm_changed(); }

static void drop(void) {
    if (g.hold >= 0) close(g.hold);
    g.hold = -1;
}

/* Is a, which runs, what b wants? One that can see also chats. */
static bool same(const FdChatLlm *a, const FdChatLlm *b) {
    return (a->eyes || !b->eyes) && strcmp(a->file, b->file) == 0 && a->ctx == b->ctx && a->cpu == b->cpu &&
           strcmp(a->opt[FD_OPT_GPU], b->opt[FD_OPT_GPU]) == 0 &&
           strcmp(a->opt[FD_OPT_THREADS], b->opt[FD_OPT_THREADS]) == 0;
}

/* -------------------------------- numbers ------------------------------ */

const FdLlmOpt fd_llm_opt[FD_OPTS] = {
    [FD_OPT_TEMP] = { "temperature", N_("Temperature"), N_("0: always the likeliest word"),
        N_("How freely it chooses its words. 0 is best for work with records; 0.7 to 1 writes "
           "more varied text and makes more mistakes."), 0, 2, 0.1, 0.3, 'a' },
    [FD_OPT_TOP_P] = { "top_p", N_("Top-p"), N_("the server's own"),
        N_("Chooses only among the likeliest words that together reach this share. 1 leaves "
           "all in. It matters only above temperature 0."), 0, 1, 0.05, 0.95, 'a' },
    [FD_OPT_TOP_K] = { "top_k", N_("Top-k"), N_("the server's own"),
        N_("Chooses only among this many words. 0 sets no limit. It matters only above "
           "temperature 0."), 0, 1000, 10, 40, 'l' },
    [FD_OPT_MIN_P] = { "min_p", N_("Min-p"), N_("the server's own"),
        N_("Leaves out words that are less likely than this share of the likeliest one. It "
           "matters only above temperature 0."), 0, 1, 0.01, 0.05, 'l' },
    [FD_OPT_REPEAT] = { "repeat_penalty", N_("Repeat penalty"), N_("the server's own"),
        N_("Above 1 it avoids words it has just written. More than 1.1 harms names, dates and "
           "tool calls, which have to be repeated exactly."), 0.5, 2, 0.05, 1.05, 'l' },
    [FD_OPT_FREQ] = { "frequency_penalty", N_("Frequency pen."), N_("the server's own"),
        N_("Above 0 a word becomes less likely each time it is used."), -2, 2, 0.1, 0.1, 'a' },
    [FD_OPT_PRESENCE] = { "presence_penalty", N_("Presence pen."), N_("the server's own"),
        N_("Above 0 a word that was used at all becomes less likely, so it turns to new "
           "subjects."), -2, 2, 0.1, 0.1, 'a' },
    [FD_OPT_SEED] = { "seed", N_("Seed"), N_("a new one each time"),
        N_("The same number gives the same answer to the same question, also above "
           "temperature 0."), 0, 2147483647, 1, 1, 'a' },
    [FD_OPT_MAX] = { "max_tokens", N_("Longest answer"), N_("no limit but the context"),
        N_("In tokens, about 3/4 of a word each. The thoughts count too: too small a number "
           "cuts the answer off."), 256, 131072, 256, 4096, 'a' },
    [FD_OPT_GPU] = { "--n-gpu-layers", N_("GPU layers"), N_("as many as fit"),
        N_("How many layers of the model go to the graphics card; the rest runs on the "
           "processor. 0 is none, 999 is all. Only for the built-in model."), 0, 999, 1, 999, 's' },
    [FD_OPT_THREADS] = { "--threads", N_("Threads"), N_("as the processor has cores"),
        N_("How much of the processor the model may use. Fewer leave more for other "
           "programs. Only for the built-in model."), 1, 256, 1, 4, 's' },
};

bool fd_llm_opt_ok(int i, const char *v) {
    const FdLlmOpt *o = &fd_llm_opt[i];
    if (!v[0]) return true;
    const size_t digits = strspn(v, "0123456789");
    /* it goes into JSON as it stands: 5, 0.5 or -0.5 */
    const char *p = v[0] == '-' ? v + 1 : v;
    const size_t a = strspn(p, "0123456789"), b = p[a] == '.' ? strspn(p + a + 1, "0123456789") : 0;
    if (!a || (a > 1 && p[0] == '0') || p[a + (b ? b + 1 : 0)]) return false;
    if (o->step >= 1 && v[digits]) return false;
    const double d = strtod(v, NULL);
    return d >= o->lo && d <= o->hi;
}

/* Recipes: what suits the models that were put to this program's own work, the
 * best first. docs/llm-chat.md has the jobs and the numbers. The first name that
 * is in the file's, or in the one the service gives, counts. */
static const struct {
    const char *name;
    int think;                 /* tokens it may think before each step */
    const char *spare;         /* MB of the card to leave empty; NULL = 1024 */
    const char *opt[FD_OPTS];
} k_recipe[] = {
    { "qwen3.5-9b", 160, "512", { [FD_OPT_MAX] = "2048" } }, /* our jobs took up to 800 */
    { "gemma-4-12b", 160, NULL, { [FD_OPT_MAX] = "2048" } }, /* once found no end */
    { "qwen3.5-2b", 256, NULL, { [FD_OPT_MAX] = "1024" } },
};
enum { RECIPES = sizeof(k_recipe) / sizeof(k_recipe[0]) };

static int recipe(const char *name) { /* RECIPES = none */
    int i = 0;
    while (i < RECIPES && !strcasestr(name, k_recipe[i].name)) i++;
    return i;
}

static bool pick(const char *want, char *out, char *why, size_t cap);

static int recipe_of(const FdChatLlm *l) {
    if (!fd_chat_llm_is_local(l)) return RECIPES;
    if (fd_host_is(l)) { /* ponytail: none before the other computer has answered once */
        FdHost h;
        return fd_host_state(&h, NULL, 0) == FD_HOST_FOUND ? recipe(h.model) : RECIPES;
    }
    if (!fd_llm_is(l) || l->file[0]) return recipe(l->model);
    static bool looked;     /* the first question is written before the model is loaded */
    static FdChatLlm first; /* both under g.mx */
    char why[300];
    pthread_mutex_lock(&g.mx);
    if (!g.file[0] && !looked) {
        looked = true;
        if (!pick("", first.file, why, sizeof(why))) first.file[0] = '\0';
        fd_llm_name(&first);
    }
    const int r = recipe(g.file[0] ? g.file : first.model);
    pthread_mutex_unlock(&g.mx);
    return r;
}

const char *fd_llm_usual(const FdChatLlm *l, int i) {
    const int r = recipe_of(l);
    if (r < RECIPES && k_recipe[r].opt[i]) return k_recipe[r].opt[i];
    return i == FD_OPT_TEMP && fd_chat_llm_is_local(l) ? "0" : "";
}

int fd_llm_think(const FdChatLlm *l) {
    const char *own = getenv("FD_THINK"); /* to measure others */
    const int r = recipe_of(l);
    return own ? atoi(own) : r < RECIPES ? k_recipe[r].think : 512;
}

void fd_llm_opt_json(const FdChatLlm *l, FdStr *b) {
    const bool local = fd_chat_llm_is_local(l);
    for (int i = 0; i < FD_OPTS; i++) {
        const FdLlmOpt *o = &fd_llm_opt[i];
        const char *v = l->opt[i][0] && fd_llm_opt_ok(i, l->opt[i]) ? l->opt[i] : fd_llm_usual(l, i);
        if (!v[0] || o->where == 's' || (o->where == 'l' && !local)) continue;
        str_add(b, ",\"");
        str_add(b, i == FD_OPT_MAX && strncmp(l->url, "https://api.openai.com/", 23) == 0
                   ? "max_completion_tokens" : o->name);
        str_add(b, "\":");
        str_add(b, v);
    }
}

bool fd_llm_is(const FdChatLlm *l) { return strcmp(l->url, FD_LLM_URL) == 0; }

void fd_llm_name(FdChatLlm *l) {
    const char *s = strrchr(l->file, '/'), *b = strrchr(l->file, '\\');
    s = b > s ? b + 1 : s ? s + 1 : l->file;
    snprintf(l->model, sizeof(l->model), "%.63s", s[0] ? s : "automatic");
}

/* ------------------------------ model files ---------------------------- */

static bool chats(const char *path);

/* chats(), read once per file: the settings and every start ask it of all of them,
 * and it takes up to 32 MB of each. */
static bool is_chat(const char *path) {
    static struct { char path[256]; off_t size; time_t when; bool chat; } seen[64];
    static size_t next;
    static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
    struct stat st;
    if (stat(path, &st) != 0) return false;
    pthread_mutex_lock(&mx);
    size_t i = 0;
    while (i < 64 && (strcmp(seen[i].path, path) != 0 || seen[i].size != st.st_size || seen[i].when != st.st_mtime)) i++;
    if (i == 64) {
        i = next++ % 64;
        snprintf(seen[i].path, sizeof(seen[i].path), "%s", path);
        seen[i].size = st.st_size;
        seen[i].when = st.st_mtime;
        seen[i].chat = chats(path);
    }
    const bool ok = seen[i].chat;
    pthread_mutex_unlock(&mx);
    return ok;
}

/* Only a model that chats has a chat template, not one for speech, pictures or
 * search. It stands in the header, after the vocabulary. */
static bool chats(const char *path) {
    static const char KEY[] = "tokenizer.chat_template";
    enum { STEP = 1 << 20, KEEP = sizeof(KEY) };
    FILE *f = fopen(path, "rb");
    char *b = (char *)malloc(STEP + KEEP);
    size_t have = 0, n;
    bool ok = false;
    for (int i = 0; f && b && !ok && i < 32; i++) { /* vocabularies take up to 16 MB */
        if ((n = fread(b + have, 1, STEP, f)) == 0) break;
        if (i == 0 && (n < 4 || memcmp(b, "GGUF", 4) != 0)) break;
        n += have;
        ok = memmem(b, n, KEY, sizeof(KEY) - 1) != NULL;
        have = n < KEEP ? n : KEEP;
        memmove(b, b + n - have, have);
    }
    free(b);
    if (f) fclose(f);
    return ok;
}

static void scan(const char *dir, int depth, char (*out)[256], size_t max, size_t *n) {
    DIR *d = opendir(dir);
    for (const struct dirent *e; d && *n < max && (e = readdir(d)) != NULL;) {
        char path[256];
        const size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' ||
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int)sizeof(path)) continue;
        if (l > 5 && strcasecmp(e->d_name + l - 5, ".gguf") == 0) {
            if (is_chat(path)) memcpy(out[(*n)++], path, sizeof(path));
        } else if (depth > 0) {
            scan(path, depth - 1, out, max, n); /* no folder: opendir says so */
        }
    }
    if (d) closedir(d);
}

size_t fd_llm_models(char (*out)[256], size_t max) {
    char dir[FD_MODEL_DIRS][640];
    size_t n = 0;
    const size_t nd = fd_model_dirs(dir);
    for (size_t i = 0; i < nd; i++) scan(dir[i], 2, out, max, &n); /* maker/model/file */
    return n;
}

static long file_mb(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) ? (long)(st.st_size >> 20) + 1 : 0;
}

static long phys_mb(void) {
    return (long)((double)sysconf(_SC_PHYS_PAGES) * (double)sysconf(_SC_PAGESIZE) / 1048576.0);
}

long fd_mem_free_mb(void) {
    long kb = 0;
    char l[128];
    const char *own = getenv("FD_FREE_MB"); /* for the tests, or to leave more to others */
    if (own && own[0]) return atol(own);
    FILE *f = fopen("/proc/meminfo", "r"); /* Cygwin has one too, with MemFree only */
    while (f && fgets(l, sizeof(l), f))
        if (sscanf(l, "MemAvailable: %ld", &kb) == 1) break;
        else if (strncmp(l, "MemFree:", 8) == 0) kb = atol(l + 8);
    if (f) fclose(f);
    return kb ? kb >> 10 : phys_mb() / 2; /* macOS does not say: half is a careful guess */
}

/* The chosen file, or the largest one of at most two fifths of the memory: it
 * needs more than its size, and so do the other programs. */
static bool pick(const char *want, char *out, char *why, size_t cap) {
    if (want[0]) {
        snprintf(out, 256, "%s", want);
        if (file_mb(want)) return true;
        snprintf(why, cap, "there is no language model at %.200s: settings (O), Model file", want);
        return false;
    }
    enum { MAX = 64 };
    char (*m)[256] = (char (*)[256])malloc(MAX * sizeof(*m));
    const size_t n = m ? fd_llm_models(m, MAX) : 0;
    const long most = phys_mb() / 5 * 2;
    long best = 0;
    for (size_t i = 0; i < n; i++) {
        /* ponytail: bigger is better: of 13 desk jobs the 2B did 8, the 9B 13 and the
         * 12B 12. A rank in k_recipe once a small one clearly beats a big one. */
        const long mb = file_mb(m[i]);
        if (best && (mb <= most ? best <= most && mb <= best : mb >= best)) continue;
        best = mb;
        memcpy(out, m[i], sizeof(m[i]));
    }
    free(m);
    if (!best) snprintf(why, cap, "no language model (.gguf) was found: put one into the folder "
                        "models, or name it in the settings (O), Model file");
    return best != 0;
}

/* The part of a model that sees is a file of its own in the same folder, mmproj-NAME.gguf.
 * With several there, the one whose name goes on like the model's. */
static bool eyes_of(const char *file, char out[256]) {
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", file);
    char *cut = strrchr(dir, '/'), *back = strrchr(dir, '\\');
    if (back && (!cut || back > cut)) cut = back;
    const char *const name = file + (cut ? cut - dir + 1 : 0);
    if (cut) *cut = '\0';
    size_t best = 0;
    int all = 0;
    out[0] = '\0';
    DIR *d = opendir(cut ? dir : ".");
    for (const struct dirent *e; d && (e = readdir(d)) != NULL;) {
        const size_t l = strlen(e->d_name);
        const char *const at = strcasestr(e->d_name, "mmproj");
        if (!at || l < 6 || strcasecmp(e->d_name + l - 5, ".gguf") != 0) continue;
        const char *own = at == e->d_name ? at + 6 : e->d_name;
        size_t k = 0;
        own += *own == '-' || *own == '.' || *own == '_';
        while (own[k] && tolower((unsigned char)own[k]) == tolower((unsigned char)name[k])) k++;
        if ((!all++ || k > best) && snprintf(out, 256, "%s/%s", cut ? dir : ".", e->d_name) < 256) best = k;
    }
    if (d) closedir(d);
    if (all > 1 && best < 5) out[0] = '\0';
    return out[0] != '\0';
}

/* --------------------------------- child ------------------------------- */

static bool find_server(char *exe, size_t cap, char *why, size_t whycap) {
    char dir[640];
    const char *own = getenv("FD_LLM_DIR");
    if (own && own[0]) snprintf(dir, sizeof(dir), "%s", own);
    else {
        fd_exe_dir(dir, sizeof(dir) - 8);
        strcat(dir, "/llm");
    }
    snprintf(exe, cap, "%s/llama-server", dir);
    if (access(exe, X_OK) == 0) return true;
#ifdef __CYGWIN__ /* fd_chat.exe beside the single file, which unpacks there */
    const char *app = getenv("LOCALAPPDATA");
    if (app && !(own && own[0])) {
        snprintf(exe, cap, "%s/fd-unified/llm/llama-server", app);
        if (access(exe, X_OK) == 0) return true;
    }
#endif
    snprintf(why, whycap, "choose another provider in the settings (O): this package has no "
             "program to run a model with (%.150s/llama-server)", dir);
    return false;
}

/* The child between us and the server: ends it when `hold` closes, which the
 * system does for us however we end, and only then lets the log close. Calls
 * nothing that is unsafe after a fork in a program with threads. */
static void keeper(int hold, int log, char *const *av, char *const *env) {
    setpgid(0, 0); /* ^C is not for them; setsid would open a window on Windows */
    signal(SIGINT, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    const int nul = open("/dev/null", O_RDWR);
    dup2(nul, STDIN_FILENO);
#ifdef __CYGWIN__ /* if this one is killed too: the system ends all in the job */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim;
    memset(&lim, 0, sizeof(lim));
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const HANDLE job = CreateJobObjectW(NULL, NULL);
    (void)SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
    (void)AssignProcessToJobObject(job, GetCurrentProcess());
#endif
    const pid_t p = fork();
    if (p == 0) {
#ifdef __linux__
        prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        dup2(log, STDOUT_FILENO);
        dup2(log, STDERR_FILENO);
        for (int i = 3; i < 256; i++) close(i);
        execve(av[0], av, env);
        static const char NO[] = " E exec: llama-server does not start on this system\n";
        if (write(STDERR_FILENO, NO, sizeof(NO) - 1) < 0) {}
        _exit(127);
    }
    dup2(nul, STDOUT_FILENO);
    dup2(nul, STDERR_FILENO);
    for (int i = 3; i < 256; i++) if (i != hold && i != log) close(i);
    signal(SIGTERM, SIG_IGN);
    for (bool end = false; p > 0;) {
        struct pollfd f = { hold, POLLIN, 0 };
        if (end) (void)poll(NULL, 0, 20);
        else end = poll(&f, 1, 500) > 0;
        if (end) kill(p, SIGKILL); /* until it works: Cygwin loses one during an exec */
        const pid_t r = waitpid(p, NULL, WNOHANG);
        if (r == p || (r < 0 && errno != EINTR)) break;
    }
    _exit(0);
}

/* Starts the server; g.mx is held. Returns its log, or -1. */
static int spawn(const char *exe, const char *file, const char *eyes, const FdChatLlm *l, pid_t *pid) {
    char os[1024], see[1024], keep[1024], ctx[16], lanes[8], cache[24], key[64] = "LLAMA_API_KEY=";
    unsigned char rnd[16];
    int hold[2], log[2];
    fd_os_path(file, os, sizeof(os));
    const int tokens = l->ctx > 0 ? l->ctx : FD_LLM_CTX;
    snprintf(ctx, sizeof(ctx), "%d", tokens);
    /* Several conversations at once share the one window, which is paid for
     * already; a helper needs about 5000 tokens of it. They cost some 100 MB
     * each beside that, so only where the model leaves 1 GB free.
     * ponytail: a card's own memory is not counted, so rather too few. */
    g.lanes = fd_mem_free_mb() < g.need + 1024 ? 1 : tokens / 5000 < 4 ? tokens / 5000 : 4;
    if (g.lanes < 1) g.lanes = 1;
    snprintf(lanes, sizeof(lanes), "%d", g.lanes);
    /* earlier conversations in memory: a sixteenth of it, 128 MB of 2 GB */
    snprintf(cache, sizeof(cache), "%ld", phys_mb() / 16 < 512 ? phys_mb() / 16 : 512L);
    char name[256]; /* the answers name the model: not where it lies */
    snprintf(name, sizeof(name), "%s", g.file);
    /* Our answers repeat what was read or written before: names, lists, tool calls, whole
     * files. After twelve words as there it guesses the next 12 to 32, and the model checks
     * them all at once, which takes hardly longer than to write one. Shorter matches are
     * wrong too often and cost more than they save: docs/performance.md. */
    const char *av[52] = { exe, "-m", os, "-c", ctx, "--host", "127.0.0.1", "--port", "0",
        "--parallel", lanes, "--kv-unified", "--cache-ram", cache, "--sleep-idle-seconds", IDLE_S,
        "--offline", "--no-ui", "--no-slots", "--alias", name,
        "--spec-type", "ngram-mod", "--spec-ngram-mod-n-match", "12",
        "--spec-ngram-mod-n-min", "12", "--spec-ngram-mod-n-max", "32" };
    size_t na = 0;
    while (av[na]) na++;
    if (g.keep[0] && (mkdir(g.keep, 0700) == 0 || errno == EEXIST)) {
        fd_os_path(g.keep, keep, sizeof(keep));
        av[na++] = "--slot-save-path";
        av[na++] = keep;
    }
    if (l->cpu) { av[na++] = "--device"; av[na++] = "none"; }
    if (eyes[0]) {
        fd_os_path(eyes, see, sizeof(see));
        av[na++] = "--mmproj";
        av[na++] = see;
        if (l->cpu) av[na++] = "--no-mmproj-offload";
    }
    const int r = recipe(g.file);
    if (r < RECIPES && k_recipe[r].spare) { av[na++] = "--fit-target"; av[na++] = k_recipe[r].spare; }
    for (int i = 0; i < FD_OPTS; i++) {
        if (fd_llm_opt[i].where != 's' || !l->opt[i][0] || !fd_llm_opt_ok(i, l->opt[i]) ||
            (i == FD_OPT_GPU && l->cpu)) continue;
        av[na++] = fd_llm_opt[i].name;
        av[na++] = l->opt[i];
    }

    /* A web page can reach a server on this computer too: only we get answers.
     * The environment, unlike the arguments, is not for others to read. */
    FILE *f = fopen("/dev/urandom", "rb");
    const bool ok = f && fread(rnd, 1, sizeof(rnd), f) == sizeof(rnd);
    if (f) fclose(f);
    if (!ok) return -1;
    for (size_t i = 0; i < sizeof(rnd); i++) snprintf(g.key + 2 * i, 3, "%02x", rnd[i]);
    strcat(key, g.key);
    size_t n = 0, k = 0;
    while (environ[n]) n++;
    char **env = (char **)malloc((n + 2) * sizeof(*env));
    if (!env) return -1;
    for (size_t i = 0; i < n; i++)
        if (strncmp(environ[i], "LLAMA_", 6) != 0) env[k++] = environ[i];
    env[k++] = key;
    env[k] = NULL;

    if (!fd_pipe(hold)) { free(env); return -1; }
    if (!fd_pipe(log)) { close(hold[0]); close(hold[1]); free(env); return -1; }
    *pid = fork();
    if (*pid == 0) {
        close(hold[1]);
        keeper(hold[0], log[1], (char *const *)av, env);
    }
    free(env);
    close(hold[0]);
    close(log[1]);
    if (*pid < 0) { close(hold[1]); close(log[0]); return -1; }
    g.hold = hold[1];
    return log[0];
}

/* -------------------------------- thread ------------------------------- */

typedef struct { char url[64], auth[64]; } Srv;

static Srv srv(void) { /* g.mx is held */
    Srv s;
    snprintf(s.url, sizeof(s.url), "http://127.0.0.1:%d", g.port);
    snprintf(s.auth, sizeof(s.auth), "Authorization: Bearer %s", g.key);
    return s;
}

static bool ask_on(void *ud, const char *p, size_t n) {
    (void)ud; (void)p; (void)n;
    pthread_mutex_lock(&g.mx);
    const bool go = g.hold >= 0;
    pthread_mutex_unlock(&g.mx);
    return go;
}

/* A request whose answer does not matter, only whether it is one. */
static bool ask(const Srv *s, const char *path, const char *body) {
    static const char *const AV[] = { "-s", "-S", "-f", "--max-time", "300", "-H",
        "Content-Type: application/json", "--config", "-", NULL };
    char url[128], err[128];
    FdStr cfg = { 0 };
    snprintf(url, sizeof(url), "%s%s", s->url, path);
    fd_curl_opt(&cfg, "url", url);
    fd_curl_direct(&cfg, url);
    fd_curl_opt(&cfg, "header", s->auth);
    fd_curl_opt(&cfg, "data-raw", body);
    return fd_curl(AV, &cfg, ask_on, NULL, err, sizeof(err)) == 0;
}

/* Every conversation begins with the same instructions and tools. To read them takes
 * seconds, without a graphics card minutes, and that again after each dictation for which
 * the model had to leave the memory. So what the model has made of them is kept in a
 * file, named after the model and the text. */

/* The warming request without the conversation: only this may go to the disk. */
static bool beginning(const char *warm, FdStr *out) {
    static const char AT[] = "\"messages\":[{\"role\":\"system\",\"content\":\"";
    const char *p = strstr(warm, AT); /* within a text the quotes would be escaped */
    if (!p) return false;
    for (p += sizeof(AT) - 1; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
    if (*p != '"' || p[1] != '}') return false;
    str_addn(out, warm, (size_t)(p + 2 - warm));
    str_add(out, ",{\"role\":\"user\",\"content\":\".\"}]}");
    return !out->oom;
}

/* What a server just started reads first goes to slot 0. */
static bool slot(const Srv *s, const char *action, const char *name) {
    char path[40], body[80];
    snprintf(path, sizeof(path), "/slots/0?action=%s", action);
    snprintf(body, sizeof(body), "{\"filename\":\"%s\"}", name);
    return ask(s, path, body);
}

/* The files used longest ago go, until `most` are left. */
static void prune(const char *dir, int most) {
    for (int n = most + 1; n > most;) {
        char old[800] = "", path[800];
        struct stat st;
        time_t t = 0;
        n = 0;
        DIR *d = opendir(dir);
        for (const struct dirent *e; d && (e = readdir(d)) != NULL;) {
            const size_t l = strlen(e->d_name);
            if (l < 4 || strcmp(e->d_name + l - 3, ".kv") != 0) continue;
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
            if (stat(path, &st) != 0) continue;
            if (!n++ || st.st_mtime < t) { t = st.st_mtime; memcpy(old, path, sizeof(old)); }
        }
        if (d) closedir(d);
        if (n > most && unlink(old) != 0) return;
    }
}

/* Reads what the warming request says, from the disk what is there. */
static void warm_up(const char *warm) {
    char dir[512], hash[65], name[40], file[600], part[600];
    FdStr first = { 0 }, key = { 0 };
    pthread_mutex_lock(&g.mx);
    const Srv s = srv();
    memcpy(dir, g.keep, sizeof(dir));
    str_add(&key, g.id);
    pthread_mutex_unlock(&g.mx);
    bool all = false; /* read, the conversation too */
    if (dir[0] && beginning(warm, &first)) {
        /* what it reads: not how freely it then chooses its words */
        const char *tools = strstr(first.p, ",\"tools\":"), *quiet = strstr(first.p, ",\"reasoning_effort\":");
        str_add(&key, quiet && tools && quiet < tools ? "quiet" : "");
        str_add(&key, tools ? tools : first.p);
        fd_sha256_hex(key.p ? key.p : "", key.n, hash);
        snprintf(name, sizeof(name), "%.32s.kv", hash);
        snprintf(file, sizeof(file), "%s/%s", dir, name);
        snprintf(part, sizeof(part), "%s/part", dir);
        all = strcmp(first.p, warm) == 0;
        bool have = !key.oom && access(file, R_OK) == 0 && slot(&s, "restore", name);
        if (have) (void)utimes(file, NULL);
        else {
            struct statvfs v;
            const int64_t t = fd_now_ms();
            /* up to 300 MB: only where it saves a wait, and not on a disk that is nearly full */
            if (ask(&s, "/v1/chat/completions", first.p) && !key.oom && fd_now_ms() - t > 1500 &&
                statvfs(dir, &v) == 0 && (double)v.f_bavail * (double)v.f_frsize > 2.5e9) {
                have = slot(&s, "save", "part") && rename(part, file) == 0;
                if (have) prune(dir, 1);
                else (void)unlink(part);
            }
        }
        pthread_mutex_lock(&g.mx);
        snprintf(g.kept, sizeof(g.kept), "%s", have ? name : "");
        pthread_mutex_unlock(&g.mx);
    }
    free(first.p);
    free(key.p);
    if (!all) (void)ask(&s, "/v1/chat/completions", warm); /* it only saves time */
}

static void *ahead(void *arg) {
    pthread_mutex_lock(&g.mx);
    const Srv s = srv();
    pthread_mutex_unlock(&g.mx);
    (void)ask(&s, "/v1/chat/completions", (const char *)arg);
    free(arg);
    pthread_mutex_lock(&g.mx);
    g.ahead = false;
    pthread_mutex_unlock(&g.mx);
    return NULL;
}

void fd_llm_ahead(char *warm) {
    pthread_t t;
    pthread_mutex_lock(&g.mx);
    if (warm && g.state == FD_LLM_READY && !g.warming && !g.ahead && pthread_create(&t, NULL, ahead, warm) == 0) {
        pthread_detach(t);
        g.ahead = true; /* it cannot end before: it needs the lock */
        warm = NULL;
    }
    pthread_mutex_unlock(&g.mx);
    free(warm);
}

/* One line of the server's log: "time LEVEL who: what". */
static void on_log(const char *l, char *warm) {
    static const char AT[] = "listening on http://127.0.0.1:";
    const char *p = strstr(l, AT), *e = strstr(l, " E ");
    if (strstr(l, "shared libraries") || strstr(l, "Library not loaded")) e = l; /* the system's words */
    pthread_mutex_lock(&g.mx);
    /* the first error says most; those that only pass it on are left out */
    if (e && g.state == FD_LLM_LOADING && !g.why[0] && !strstr(e, "failed to load model")) {
        const char *w = strstr(e, ": ");
        snprintf(g.why, sizeof(g.why), "the model cannot be used: %.250s", w ? w + 2 : e + 3);
    }
    const bool up = p && g.hold >= 0;
    if (up) {
        g.port = atoi(p + sizeof(AT) - 1);
        g.state = FD_LLM_READY;
        g.why[0] = '\0';
        g.warming = warm != NULL;
        g.asked = time(NULL);
    }
    pthread_mutex_unlock(&g.mx);
    if (!up) return;
    changed();
    if (!warm) return;
    warm_up(warm);
    pthread_mutex_lock(&g.mx);
    g.warming = false;
    pthread_mutex_unlock(&g.mx);
}

static void run_one(const FdChatLlm *l, char *warm) {
    char exe[700], file[256] = "", eyes[256] = "", why[300] = "", b[4096];
    const bool found = find_server(exe, sizeof(exe), why, sizeof(why)) &&
                       pick(l->file, file, why, sizeof(why));
    pid_t pid = -1;
    int log = -1;
    pthread_mutex_lock(&g.mx);
    if (!g.want || !same(&g.cfg, l)) { pthread_mutex_unlock(&g.mx); return; }
    g.why[0] = '\0';
    if (found) {
        if (l->eyes) (void)eyes_of(file, eyes);
        /* the server keeps 1 GB free itself */
        struct stat m = { 0 }, x = { 0 };
        (void)stat(file, &m);
        (void)stat(exe, &x);
        snprintf(g.id, sizeof(g.id), "1 %s %lld %lld %lld\n", file, (long long)m.st_size,
                 (long long)m.st_mtime, (long long)x.st_mtime);
        g.kept[0] = '\0';
        g.warming = false;
        g.need = file_mb(file) * 5 / 4 + 1024 + (eyes[0] ? file_mb(eyes) : 0);
        FdChatLlm n = *l;
        memcpy(n.file, file, sizeof(n.file));
        fd_llm_name(&n);
        snprintf(g.file, sizeof(g.file), "%s", n.model);
        log = spawn(exe, file, eyes, l, &pid);
        if (log < 0) snprintf(why, sizeof(why), "the model could not be started: %s", strerror(errno));
    }
    if (log < 0) {
        g.want = false;
        g.state = FD_LLM_FAILED;
        snprintf(g.why, sizeof(g.why), "%s", why);
    }
    pthread_mutex_unlock(&g.mx);
    if (log < 0) return;

    size_t n = 0;
    for (;;) {
        const ssize_t r = read(log, b + n, sizeof(b) - 1 - n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break; /* the server has ended, its memory is free */
        n += (size_t)r;
        for (char *nl; (nl = memchr(b, '\n', n)) != NULL;) {
            *nl = '\0';
            on_log(b, warm);
            const size_t used = (size_t)(nl - b) + 1;
            memmove(b, b + used, n -= used);
        }
        if (n == sizeof(b) - 1) n = 0;
    }
    close(log);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    pthread_mutex_lock(&g.mx);
    while (g.ahead) { /* it has noticed as well, or will at once */
        pthread_mutex_unlock(&g.mx);
        nanosleep(&(struct timespec){ 0, 10000000 }, NULL);
        pthread_mutex_lock(&g.mx);
    }
    if (g.hold >= 0) { /* nobody asked for that */
        drop();
        g.want = false;
        g.state = FD_LLM_FAILED;
        if (!g.why[0]) snprintf(g.why, sizeof(g.why), "the model stopped by itself: is it too "
                                "large for this computer? Choose a smaller one or less context");
    }
    pthread_mutex_unlock(&g.mx);
}

static void *run(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g.mx);
        if (!g.want) {
            g.thread = false;
            if (g.state != FD_LLM_FAILED) g.state = FD_LLM_OFF;
            pthread_mutex_unlock(&g.mx);
            changed();
            return NULL;
        }
        const FdChatLlm l = g.cfg;
        char *warm = g.warm;
        g.warm = NULL;
        pthread_mutex_unlock(&g.mx);
        run_one(&l, warm);
        free(warm);
    }
}

void fd_llm_keep(const char *dir) {
    pthread_mutex_lock(&g.mx);
    snprintf(g.keep, sizeof(g.keep), "%s", dir);
    pthread_mutex_unlock(&g.mx);
}

void fd_llm_start(const FdChatLlm *l, char *warm) {
    pthread_mutex_lock(&g.mx);
    if (!g.want || !same(&g.cfg, l)) {
        drop();
        g.cfg = *l;
        g.want = true;
        g.state = FD_LLM_LOADING;
        free(g.warm);
        g.warm = warm;
        warm = NULL;
        pthread_t t;
        if (!g.thread && pthread_create(&t, NULL, run, NULL) == 0) {
            pthread_detach(t);
            g.thread = true;
        }
        if (!g.thread) {
            g.want = false;
            g.state = FD_LLM_FAILED;
            snprintf(g.why, sizeof(g.why), "the model could not be started: out of memory");
        }
    }
    pthread_mutex_unlock(&g.mx);
    free(warm);
}

void fd_llm_stop(void) {
    pthread_mutex_lock(&g.mx);
    drop();
    g.want = false;
    if (g.state != FD_LLM_FAILED || g.thread) g.state = g.thread ? FD_LLM_STOPPING : FD_LLM_OFF;
    free(g.warm);
    g.warm = NULL;
    pthread_mutex_unlock(&g.mx);
}

FdLlmState fd_llm_state(char *why, size_t cap) {
    pthread_mutex_lock(&g.mx);
    const FdLlmState s = g.state;
    if (why) snprintf(why, cap, "%s", s == FD_LLM_FAILED ? g.why : "");
    pthread_mutex_unlock(&g.mx);
    return s;
}

void fd_llm_file(char *out, size_t cap) {
    pthread_mutex_lock(&g.mx);
    snprintf(out, cap, "%s", g.file);
    pthread_mutex_unlock(&g.mx);
}

int fd_llm_lanes(void) {
    pthread_mutex_lock(&g.mx);
    const int n = g.lanes ? g.lanes : 1;
    pthread_mutex_unlock(&g.mx);
    return n;
}

long fd_llm_need(void) {
    pthread_mutex_lock(&g.mx);
    const long n = g.need;
    pthread_mutex_unlock(&g.mx);
    return n;
}

bool fd_llm_ready(const FdChatLlm *l, FdChatLlm *to, FdTokOn on, void *ud, char *err, size_t errcap) {
    if (l->eyes) { /* before the one that chats is stopped for nothing */
        char file[256] = "", eyes[256];
        if (!pick(l->file, file, err, errcap)) return false;
        if (!eyes_of(file, eyes)) {
            const char *s = strrchr(file, '/'), *b = strrchr(file, '\\');
            s = b > s ? b + 1 : s ? s + 1 : file;
            snprintf(err, errcap, "the model %.100s cannot see: the file mmproj-....gguf that belongs to it is not beside it", s);
            return false;
        }
    }
    fd_llm_start(l, NULL);
    for (;;) {
        pthread_mutex_lock(&g.mx);
        const FdLlmState s = g.state;
        const bool wait = s == FD_LLM_LOADING || (s == FD_LLM_READY && (g.warming || g.ahead));
        const Srv at = srv();
        char kept[sizeof(g.kept)] = "";
        if (s == FD_LLM_READY && !wait) {
            *to = *l;
            snprintf(to->url, sizeof(to->url), "%s/v1/chat/completions", at.url);
            snprintf(to->api_key, sizeof(to->api_key), "%s", g.key);
            /* it has let go of the model, and with it of what it had read */
            if (time(NULL) - g.asked >= atoi(IDLE_S)) memcpy(kept, g.kept, sizeof(kept));
            g.asked = time(NULL);
        } else if (!wait) {
            snprintf(err, errcap, "%s", g.why[0] ? g.why : "the model was stopped");
        }
        pthread_mutex_unlock(&g.mx);
        if (kept[0]) (void)slot(&at, "restore", kept);
        if (!wait) return s == FD_LLM_READY;
        if (on && !on(ud, FD_TOK_WAIT, "")) {
            snprintf(err, errcap, "stopped");
            return false;
        }
        nanosleep(&(struct timespec){ 0, 50000000 }, NULL);
    }
}
