/* fd_host.c - serves this computer's models to the clinic's other computers.
 *
 * Usage: fd_host [--model FILE.gguf] [--ctx N] [--cpu] [--gpu-layers N]
 *                [--threads N] [--voice FILE.gguf] [--port 8788] [--internet]
 *        fd_host --show-code | --new-code
 *
 * HTTPS on every network interface, in OpenAI's shape:
 *   GET  /hello                    the hash of our key, for anybody
 *   GET  /v1/models                these three only with the access key
 *   POST /v1/chat/completions      by our own llama-server, fd_llm.h
 *   POST /v1/audio/transcriptions  by our own fd_voice, fd_voice.h
 *
 * Who may connect: fd_host.h. The two models take turns in memory when they do
 * not both fit, and the language model comes back before it is asked for.
 *
 * One thread per connection, one request per connection. */
#define _GNU_SOURCE

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "fd_host.h"
#include "fd_json.h"
#include "fd_llm.h"
#include "fd_net.h"
#include "fd_sha256.h"
#include "fd_voice.h"

#define MAX_CONN 32
#define MAX_EACH 12              /* of one address, so that it cannot take all */
#define MAX_HEAD 16384
#define MAX_CHAT (8u << 20)
#define MAX_WAV (32u << 20)      /* three minutes of 48 kHz stereo */
#define BACK_MS 15000            /* no more dictations: the language model returns */

static volatile sig_atomic_t g_end;
static bool g_child;             /* a program reads what we print */
static char g_dir[600], g_name[64], g_code[FD_CODE + 1], g_hex[65];
static uint16_t g_port = FD_HOST_PORT;
static bool g_alone;             /* disconnected (fd_net.h): only this computer is served */
static FdChatLlm g_llm;
static char g_speech_model[256];

static void nap(int ms) { nanosleep(&(struct timespec){ ms / 1000, ms % 1000 * 1000000L }, NULL); }

/* For a person, or as "word value" for the program that started us. */
static void tell(const char *word, const char *human, const char *fmt, ...) {
    va_list ap;
    char b[600];
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    printf("%s %s\n", g_child ? word : human, b);
    fflush(stdout);
}

/* ------------------------------ identity ------------------------------- */

static mbedtls_ssl_config g_tls;
static mbedtls_x509_crt g_crt;
static mbedtls_pk_context g_pk;

static bool state_dir(void) {
    const char *own = getenv("FD_HOST_DIR"), *app = getenv("LOCALAPPDATA"),
               *xdg = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    if (own && own[0]) snprintf(g_dir, sizeof(g_dir), "%.500s", own);
    else if (app && app[0]) snprintf(g_dir, sizeof(g_dir), "%.500s/fd-unified/host", app);
    else if (xdg && xdg[0]) snprintf(g_dir, sizeof(g_dir), "%.500s/frontdesk", xdg);
    else if (home && home[0]) snprintf(g_dir, sizeof(g_dir), "%.500s/.local/state/frontdesk", home);
    else return false;
    for (char *c = g_dir; *c; c++) if (*c == '\\') *c = '/';
    for (char *c = g_dir + 1; (c = strchr(c, '/')) != NULL; *c++ = '/') {
        if (c[-1] == ':') continue; /* a drive is no folder */
        *c = '\0';
        (void)mkdir(g_dir, 0700);
    }
    (void)mkdir(g_dir, 0700);
    return access(g_dir, W_OK) == 0;
}

/* Our key and the access key: made once, kept for this user only. */
enum { ID_KEY = 7, ID_LEN = ID_KEY + 32 };

static bool id_make(const char *path, uint8_t id[ID_LEN]) {
    char tmp[700];
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t k = 0;
    size_t n = 0;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_EXPORT);
    bool ok = psa_generate_random(id, ID_KEY) == PSA_SUCCESS && psa_generate_key(&a, &k) == PSA_SUCCESS &&
              psa_export_key(k, id + ID_KEY, 32, &n) == PSA_SUCCESS && n == 32;
    (void)psa_destroy_key(k);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    (void)unlink(tmp);
    const int fd = ok ? open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600) : -1;
    ok = fd >= 0 && write(fd, id, ID_LEN) == ID_LEN && fsync(fd) == 0;
    if (fd >= 0) ok = close(fd) == 0 && ok;
    return ok && rename(tmp, path) == 0;
}

static bool identity(bool fresh) {
    char path[640];
    uint8_t id[ID_LEN], pub[256], der[1024], hash[32];
    snprintf(path, sizeof(path), "%s/host.key", g_dir);
    const int fd = fresh ? -1 : open(path, O_RDONLY);
    const bool have = fd >= 0 && read(fd, id, ID_LEN) == ID_LEN;
    if (fd >= 0) close(fd);
    if (!have && !id_make(path, id)) return false;

    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t k = 0;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    mbedtls_pk_init(&g_pk);
    if (psa_import_key(&a, id + ID_KEY, 32, &k) != PSA_SUCCESS ||
        mbedtls_pk_wrap_psa(&g_pk, k) != 0) return false;
    int n = mbedtls_pk_write_pubkey_der(&g_pk, pub, sizeof(pub)); /* at the end of pub */
    if (n <= 0) return false;
    FdSha256 h;
    fd_sha256_init(&h);
    fd_sha256_update(&h, pub + sizeof(pub) - n, (size_t)n);
    fd_sha256_final(&h, hash);
    for (int i = 0; i < 32; i++) snprintf(g_hex + 2 * i, 3, "%02x", hash[i]);
    fd_host_letters(hash, FD_CODE_PIN, g_code);
    fd_host_letters(id, FD_CODE_KEY, g_code + FD_CODE_PIN);
    fd_wipe(id, sizeof(id));

    /* The certificate only carries the key: nobody reads the rest. */
    mbedtls_x509write_cert w;
    mbedtls_x509write_crt_init(&w);
    mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&w, &g_pk);
    mbedtls_x509write_crt_set_issuer_key(&w, &g_pk);
    unsigned char one[] = { 1 };
    n = mbedtls_x509write_crt_set_subject_name(&w, "CN=FrontDesk") ||
        mbedtls_x509write_crt_set_issuer_name(&w, "CN=FrontDesk") ||
        mbedtls_x509write_crt_set_serial_raw(&w, one, 1) ||
        mbedtls_x509write_crt_set_validity(&w, "20250101000000", "20491231235959")
        ? -1 : mbedtls_x509write_crt_der(&w, der, sizeof(der));
    mbedtls_x509write_crt_free(&w);
    mbedtls_x509_crt_init(&g_crt);
    mbedtls_ssl_config_init(&g_tls);
    return n > 0 && mbedtls_x509_crt_parse_der(&g_crt, der + sizeof(der) - n, (size_t)n) == 0 &&
           mbedtls_ssl_config_defaults(&g_tls, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT) == 0 &&
           mbedtls_ssl_conf_own_cert(&g_tls, &g_crt, &g_pk) == 0;
}

/* ----------------------------- connections ----------------------------- */

typedef struct {
    int fd;
    struct in6_addr from;
    int64_t until;               /* nothing waits longer than this */
    mbedtls_ssl_context ssl;
} Conn;

static pthread_mutex_t g_conn_mx = PTHREAD_MUTEX_INITIALIZER;
static Conn *g_conn[MAX_CONN];

static int bio_out(void *ud, const unsigned char *b, size_t n) {
    const ssize_t r = send(((Conn *)ud)->fd, b, n, 0);
    return r >= 0 ? (int)r : errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR
                              ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_CONN_EOF;
}

static int bio_in(void *ud, unsigned char *b, size_t n) {
    const ssize_t r = recv(((Conn *)ud)->fd, b, n, 0);
    return r > 0 ? (int)r : r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                             ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_CONN_EOF;
}

/* r is what mbedTLS returned: waits if that is all it needs. */
static bool again(Conn *c, int r) {
    if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) return false;
    struct pollfd p = { c->fd, r == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT, 0 };
    while (!g_end) {
        const int64_t left = c->until - fd_now_ms();
        if (left <= 0) return false;
        const int k = poll(&p, 1, left > 500 ? 500 : (int)left);
        if (k > 0) return true;
        if (k < 0 && errno != EINTR) return false;
    }
    return false;
}

static int tls_in(Conn *c, void *b, size_t n) {
    int r;
    while ((r = mbedtls_ssl_read(&c->ssl, (unsigned char *)b, n)) < 0 && again(c, r)) {}
    return r;
}

static bool tls_out(Conn *c, const void *b, size_t n) {
    const unsigned char *p = (const unsigned char *)b;
    while (n) {
        const int r = mbedtls_ssl_write(&c->ssl, p, n);
        if (r > 0) { p += r; n -= (size_t)r; }
        else if (!again(c, r)) return false;
    }
    return true;
}

/* Has the other side hung up? Whoever asks is not waiting for input. */
static bool gone(Conn *c) {
    unsigned char b[64];
    const int r = mbedtls_ssl_read(&c->ssl, b, sizeof(b));
    return g_end || (r <= 0 && r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE);
}

static bool still_there(void *ud, FdTokKind k, const char *t) {
    (void)k; (void)t;
    return !gone((Conn *)ud);
}

static void answer(Conn *c, int status, const char *json) {
    static const struct { int s; const char *t; } S[] = { { 200, "OK" }, { 400, "Bad Request" },
        { 401, "Unauthorized" }, { 404, "Not Found" }, { 411, "Length Required" },
        { 413, "Content Too Large" }, { 503, "Service Unavailable" } };
    char h[256];
    const char *t = "Error";
    for (size_t i = 0; i < sizeof(S) / sizeof(S[0]); i++) if (S[i].s == status) t = S[i].t;
    const int n = snprintf(h, sizeof(h), "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\n"
                           "Content-Length: %zu\r\nConnection: close\r\n\r\n", status, t, strlen(json));
    c->until = fd_now_ms() + 20000;
    (void)(tls_out(c, h, (size_t)n) && tls_out(c, json, strlen(json)));
}

static void refuse(Conn *c, int status, const char *why) {
    FdStr s = { 0 };
    str_add(&s, "{\"error\":{\"message\":");
    str_json(&s, why);
    str_add(&s, "}}");
    answer(c, status, s.oom ? "{}" : s.p);
    free(s.p);
}

/* -------------------------------- turns -------------------------------- */

static struct {
    pthread_mutex_t mx;          /* everything below */
    pthread_cond_t cv;
    int  chats;                  /* being answered now */
    bool speaking, alone;        /* a dictation; one that needs the memory */
    int64_t back_at;             /* then the language model returns; 0 = never */
    char *warm;                  /* the last request that only prepared it */
    /* fd_voice; only the thread that is `speaking` talks to it */
    pid_t pid;
    int  to, from;
    long room;                   /* see "room" in fd_voice.h; 0 = not known yet */
    bool card;
} T = { .mx = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .to = -1, .from = -1 };

static void turn_wait(void) { /* mx is held */
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += 200000000;
    if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
    (void)pthread_cond_timedwait(&T.cv, &T.mx, &t);
}

static bool both_fit(void) {
    const long need = fd_llm_need();
    return need && T.room && (T.room >= need || (T.card && g_llm.cpu));
}

/* Ends fd_voice and with it its model; mx is held or it is ours. */
static void voice_end(void) {
    if (T.to >= 0) close(T.to);
    if (T.from >= 0) close(T.from);
    T.to = T.from = -1;
    for (int i = 0; T.pid > 0; i++) {
        const pid_t r = waitpid(T.pid, NULL, WNOHANG);
        if (r == T.pid || (r < 0 && errno != EINTR)) T.pid = 0;
        else if (i == 300) kill(T.pid, SIGKILL); /* three seconds are enough */
        else nap(10);
    }
    T.pid = 0;
}

static bool voice_begin(void) {
    if (T.pid > 0 && waitpid(T.pid, NULL, WNOHANG) == T.pid) T.pid = 0; /* idle too long */
    if (T.pid > 0) return true;
    voice_end();
    return (T.pid = fd_helper((const char *const[]){ "fd_voice", NULL }, &T.to, &T.from)) > 0;
}

/* The language model comes (back) into memory; mx is held. */
static void llm_back(void) {
    T.back_at = 0;
    if (T.pid && !both_fit()) voice_end();
    fd_llm_start(&g_llm, T.warm ? strdup(T.warm) : NULL);
}

static bool chat_in(Conn *c) {
    pthread_mutex_lock(&T.mx);
    bool ok = true;
    while (T.alone && (ok = !gone(c))) turn_wait();
    if (ok) {
        if (!T.speaking && T.pid && !both_fit()) voice_end();
        T.back_at = 0;
        T.chats++;
    }
    pthread_mutex_unlock(&T.mx);
    return ok;
}

static void chat_out(void) {
    pthread_mutex_lock(&T.mx);
    T.chats--;
    pthread_cond_broadcast(&T.cv);
    pthread_mutex_unlock(&T.mx);
}

/* One dictation at a time. When it needs the memory of the language model, it
 * lets the answers finish that are being written, and new ones wait. */
static bool speech_in(Conn *c) {
    bool ok = true;
    pthread_mutex_lock(&T.mx);
    while (T.speaking && (ok = !gone(c))) turn_wait();
    if (ok) {
        T.speaking = true;
        T.back_at = 0;
        T.alone = !both_fit();
        while (T.alone && T.chats && (ok = !gone(c))) turn_wait();
        if (!ok) {
            T.speaking = T.alone = false;
            pthread_cond_broadcast(&T.cv);
        }
    }
    const bool alone = T.alone;
    pthread_mutex_unlock(&T.mx);
    if (ok && alone) {
        fd_llm_stop();
        while (fd_llm_state(NULL, 0) == FD_LLM_STOPPING) nap(20);
    }
    return ok;
}

static void speech_out(void) {
    pthread_mutex_lock(&T.mx);
    if (T.alone) T.back_at = fd_now_ms() + BACK_MS; /* perhaps they go on speaking */
    T.speaking = T.alone = false;
    pthread_cond_broadcast(&T.cv);
    pthread_mutex_unlock(&T.mx);
}

/* ------------------------------- requests ------------------------------ */

typedef struct {
    char method[8], path[128], type[256], key[64];
    size_t len;
    bool has_len, chunked, ask; /* ask: it waits for "100 Continue" */
} Head;

static bool head_read(char *h, Head *r) {
    memset(r, 0, sizeof(*r));
    char *l = strsep(&h, "\n");
    if (!l || sscanf(l, "%7s %127s HTTP/1.", r->method, r->path) != 2) return false;
    r->path[strcspn(r->path, "?")] = '\0';
    while ((l = strsep(&h, "\n")) != NULL) {
        l[strcspn(l, "\r")] = '\0';
        char *v = strchr(l, ':');
        if (!v) continue;
        *v++ = '\0';
        v += strspn(v, " \t");
        if (strcasecmp(l, "Content-Length") == 0) {
            const size_t n = strspn(v, "0123456789");
            if (r->has_len || n == 0 || n > 12 || v[n + strspn(v + n, " \t")]) return false;
            r->len = (size_t)strtoull(v, NULL, 10);
            r->has_len = true;
        } else if (strcasecmp(l, "Transfer-Encoding") == 0) r->chunked = true;
        else if (strcasecmp(l, "Expect") == 0) r->ask = true;
        else if (strcasecmp(l, "Content-Type") == 0) snprintf(r->type, sizeof(r->type), "%s", v);
        else if (strcasecmp(l, "Authorization") == 0 && strncasecmp(v, "Bearer ", 7) == 0)
            snprintf(r->key, sizeof(r->key), "%s", v + 7);
    }
    return true;
}

/* The access key, or the whole code, however it was typed. */
static bool may(const char *key) {
    char k[FD_CODE + 1] = "";
    size_t n = 0;
    for (; *key; key++) {
        if (*key == '-' || *key == ' ') continue;
        if (n == FD_CODE) return false;
        k[n++] = (char)toupper((unsigned char)*key);
    }
    const char *have = n == FD_CODE ? k + FD_CODE_PIN : k;
    if (n != FD_CODE && n != FD_CODE_KEY) return false;
    unsigned bad = 0; /* takes the same time for every key */
    for (size_t i = 0; i < FD_CODE_KEY; i++)
        bad |= (unsigned)(have[i] ^ g_code[FD_CODE_PIN + i]);
    return bad == 0;
}

static void do_models(Conn *c) {
    FdStr s = { 0 };
    char file[256];
    fd_llm_file(file, sizeof(file));
    str_add(&s, "{\"object\":\"list\",\"host\":");
    str_json(&s, g_name);
    str_add(&s, ",\"data\":[{\"object\":\"model\",\"owned_by\":\"fd_host\",\"id\":");
    str_json(&s, file[0] ? file : g_llm.model);
    str_add(&s, "}]}");
    answer(c, 200, s.oom ? "{}" : s.p);
    free(s.p);
}

/* Hands the request to our llama-server and its answer back, byte by byte. */
static void relay(Conn *c, const FdChatLlm *to, const char *body, size_t n) {
    char h[600];
    struct sockaddr_in a = { .sin_family = AF_INET };
    const char *port = strrchr(to->url, ':');
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)(port ? atoi(port + 1) : 0));
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s >= 0) (void)fcntl(s, F_SETFD, FD_CLOEXEC);
    const int hn = snprintf(h, sizeof(h), "POST " FD_HOST_CHAT " HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                            "Authorization: Bearer %s\r\nContent-Type: application/json\r\n"
                            "Content-Length: %zu\r\nConnection: close\r\n\r\n", to->api_key, n);
    bool ok = s >= 0 && connect(s, (struct sockaddr *)&a, sizeof(a)) == 0 && send(s, h, (size_t)hn, 0) == hn;
    for (size_t at = 0; ok && at < n;) {
        const ssize_t w = send(s, body + at, n - at, 0);
        if (w > 0) at += (size_t)w;
        else if (errno != EINTR) ok = false;
    }
    bool any = false;
    while (ok) {
        struct pollfd p = { s, POLLIN, 0 };
        const int k = poll(&p, 1, 300);
        if (gone(c)) break; /* closing the socket stops the model */
        if (k <= 0) continue;
        char b[8192];
        const ssize_t r = recv(s, b, sizeof(b), 0);
        if (r <= 0) break;
        any = true;
        c->until = fd_now_ms() + 30000;
        ok = tls_out(c, b, (size_t)r);
    }
    if (s >= 0) close(s);
    if (!any && !gone(c)) refuse(c, 503, "the language model stopped: ask again");
}

static void do_chat(Conn *c, const char *body, size_t n) {
    FdChatLlm to;
    char err[400] = "";
    if (strncmp(body, FD_WARM, sizeof(FD_WARM) - 1) == 0) {
        char *w = strdup(body);
        pthread_mutex_lock(&T.mx);
        if (w) { free(T.warm); T.warm = w; }
        pthread_mutex_unlock(&T.mx);
    }
    if (!chat_in(c)) return;
    FdChatLlm want = g_llm;
    want.eyes = strstr(body, "\"image_url\"") != NULL;
    if (fd_llm_ready(&want, &to, still_there, c, err, sizeof(err))) relay(c, &to, body, n);
    else refuse(c, 503, err);
    chat_out();
}

/* One field of a form: *v within b. */
static bool form_field(const char *b, size_t n, const char *type, const char *name,
                       const char **v, size_t *vn) {
    char mark[160], want[64];
    const char *p = strcasestr(type, "boundary=");
    if (!p) return false;
    p += 9;
    const bool quoted = *p == '"';
    p += quoted;
    const int l = (int)strcspn(p, quoted ? "\"" : "; ");
    if (l < 1 || l > 100) return false;
    const size_t m = (size_t)snprintf(mark, sizeof(mark), "\r\n--%.*s", l, p);
    const size_t w = (size_t)snprintf(want, sizeof(want), "; name=\"%s\"", name);
    const char *const end = b + n;
    const char *at = n >= m - 2 && memcmp(b, mark + 2, m - 2) == 0 ? b + m - 2 : NULL;
    while (at) {
        const char *next = memmem(at, (size_t)(end - at), mark, m);
        const char *data = next ? memmem(at, (size_t)(next - at), "\r\n\r\n", 4) : NULL;
        if (!data) return false;
        if (memmem(at, (size_t)(data - at), want, w)) {
            *v = data + 4;
            *vn = next > *v ? (size_t)(next - *v) : 0;
            return true;
        }
        at = next + m;
    }
    return false;
}

static void voice_say(const char *cmd, const char *val) {
    char b[800];
    const int n = snprintf(b, sizeof(b), "%s%s%s\n", cmd, val[0] ? " " : "", val);
    if (n > 0 && n < (int)sizeof(b) && write(T.to, b, (size_t)n) < 0) {} /* read says so */
}

/* Lets fd_voice read the recording; `speaking` is ours. */
static bool transcribe(Conn *c, const char *wav, const char *lang, char *out, size_t cap) {
    static char line[FD_VOICE_LINE];
    size_t n = 0;
    snprintf(out, cap, "the speech program could not be started");
    pthread_mutex_lock(&T.mx);
    const bool up = voice_begin();
    pthread_mutex_unlock(&T.mx);
    if (!up) return false;
    voice_say("engine", "local");
    voice_say("lang", lang);
    voice_say("file", g_speech_model);
    voice_say("wav", wav);
    voice_say("start", "");
    snprintf(out, cap, "the speech program stopped");
    for (const int64_t t0 = fd_now_ms(); fd_now_ms() - t0 < 300000;) {
        struct pollfd p = { T.from, POLLIN, 0 };
        const int k = poll(&p, 1, 300);
        if (gone(c)) break;
        if (k <= 0) continue;
        const ssize_t r = read(T.from, line + n, sizeof(line) - n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        n += (size_t)r;
        for (char *nl; (nl = memchr(line, '\n', n)) != NULL;) {
            *nl = '\0';
            char *v = strchr(line, ' ');
            if (v) *v++ = '\0';
            else v = nl;
            const bool text = strcmp(line, "text") == 0;
            if (text || strcmp(line, "err") == 0) {
                snprintf(out, cap, "%s", v);
                return text;
            }
            const FdLlmState s = fd_llm_state(NULL, 0);
            if (strcmp(line, "room") == 0 && (s == FD_LLM_OFF || s == FD_LLM_FAILED)) {
                pthread_mutex_lock(&T.mx);
                T.room = atol(v);
                T.card = strchr(v, ' ') && strchr(v, ' ')[1] == '1';
                pthread_mutex_unlock(&T.mx);
            }
            const size_t used = (size_t)(nl - line) + 1;
            memmove(line, line + used, n -= used);
        }
        if (n == sizeof(line)) n = 0;
    }
    pthread_mutex_lock(&T.mx);
    voice_end(); /* whatever it is still doing, nobody waits for it */
    pthread_mutex_unlock(&T.mx);
    return false;
}

/* Where a recording waits to be heard: in memory if there is such a place. */
static const char *speech_dir(void) {
#ifdef __linux__
    if (access("/dev/shm", W_OK) == 0) return "/dev/shm";
#endif
    return g_dir;
}

static void do_speech(Conn *c, const char *body, size_t n, const char *type) {
    const char *wav, *v;
    size_t wn, vn;
    char path[660], os[700], text[FD_VOICE_LINE];
    if (!form_field(body, n, type, "file", &wav, &wn) || wn < 44) {
        refuse(c, 400, "a form with a WAV recording in the field \"file\" is expected");
        return;
    }
    const bool arabic = form_field(body, n, type, "language", &v, &vn) && vn == 2 && memcmp(v, "ar", 2) == 0;
    /* read only by this user, and gone as soon as it was heard */
    snprintf(path, sizeof(path), "%s/fdspeech-XXXXXX", speech_dir());
    const int fd = fd_temp(path);
    bool ok = fd >= 0;
    for (size_t at = 0; ok && at < wn;) {
        const ssize_t w = write(fd, wav + at, wn - at);
        if (w > 0) at += (size_t)w;
        else ok = false;
    }
    if (fd >= 0) ok = close(fd) == 0 && ok;
    if (!ok) refuse(c, 503, "the recording cannot be kept: is the disk full?");
    else if (speech_in(c)) {
        fd_os_path(path, os, sizeof(os));
        ok = transcribe(c, os, arabic ? "ar" : "en", text, sizeof(text));
        speech_out();
        if (ok) {
            FdStr s = { 0 };
            str_add(&s, "{\"text\":");
            str_json(&s, text);
            str_add(&s, "}");
            answer(c, 200, s.oom ? "{}" : s.p);
            free(s.p);
        } else refuse(c, 503, text);
    }
    if (fd >= 0) unlink(path);
}

static void serve(Conn *c) {
    char h[MAX_HEAD + 1], b[160];
    size_t n = 0;
    char *end = NULL;
    Head r;
    c->until = fd_now_ms() + 10000; /* who says nothing does not stay */
    while (!end) {
        const int k = tls_in(c, h + n, MAX_HEAD - n);
        if (k <= 0) return;
        n += (size_t)k;
        h[n] = '\0';
        end = strstr(h, "\r\n\r\n");
        if (!end && n == MAX_HEAD) return;
    }
    *end = '\0';
    end += 4;
    size_t have = n - (size_t)(end - h);
    if (!head_read(h, &r)) { refuse(c, 400, "this is no HTTP request"); return; }
    if (strcmp(r.path, "/hello") == 0) {
        snprintf(b, sizeof(b), "{\"fd_host\":1,\"hash\":\"%s\"}", g_hex);
        answer(c, 200, b);
        return;
    }
    if (!may(r.key)) {
        nap(1000); /* 2^50 keys, 32 at a time: guessing takes a million years */
        refuse(c, 401, "the access key is wrong: it is the last ten letters of the code");
        return;
    }
    const bool chat = strcmp(r.path, FD_HOST_CHAT) == 0, speech = strcmp(r.path, FD_HOST_SPEECH) == 0;
    if (strcmp(r.path, "/v1/models") == 0) { do_models(c); return; }
    if ((!chat && !speech) || strcmp(r.method, "POST") != 0) {
        refuse(c, 404, "there is only POST " FD_HOST_CHAT ", POST " FD_HOST_SPEECH " and GET /v1/models");
        return;
    }
    if (!r.has_len || r.chunked) { refuse(c, 411, "the request needs a Content-Length"); return; }
    if (r.len > (chat ? MAX_CHAT : MAX_WAV)) { refuse(c, 413, "the request is too large"); return; }
    char *body = (char *)malloc(r.len + 1);
    if (!body) { refuse(c, 503, "out of memory"); return; }
    if (have > r.len) have = r.len;
    memcpy(body, end, have);
    if (r.ask && !tls_out(c, "HTTP/1.1 100 Continue\r\n\r\n", 25)) have = r.len + 1;
    while (have < r.len) {
        c->until = fd_now_ms() + 20000;
        const int k = tls_in(c, body + have, r.len - have);
        if (k <= 0) break;
        have += (size_t)k;
    }
    body[r.len] = '\0';
    if (have == r.len) {
        if (chat) do_chat(c, body, r.len);
        else do_speech(c, body, r.len, r.type);
    }
    fd_wipe(body, r.len);
    free(body);
}

static void *conn_thread(void *arg) {
    Conn *c = (Conn *)arg;
    mbedtls_ssl_init(&c->ssl);
    if (mbedtls_ssl_setup(&c->ssl, &g_tls) == 0) {
        int r;
        mbedtls_ssl_set_bio(&c->ssl, c, bio_out, bio_in, NULL);
        c->until = fd_now_ms() + 10000;
        while ((r = mbedtls_ssl_handshake(&c->ssl)) != 0 && again(c, r)) {}
        if (r == 0) {
            serve(c);
            c->until = fd_now_ms() + 2000;
            while ((r = mbedtls_ssl_close_notify(&c->ssl)) != 0 && again(c, r)) {}
            /* what is still coming would make the system drop our last words */
            (void)shutdown(c->fd, SHUT_WR);
            char b[1024];
            while (tls_in(c, b, sizeof(b)) > 0) {}
        }
    }
    mbedtls_ssl_free(&c->ssl);
    pthread_mutex_lock(&g_conn_mx);
    for (int i = 0; i < MAX_CONN; i++) if (g_conn[i] == c) g_conn[i] = NULL;
    pthread_mutex_unlock(&g_conn_mx);
    close(c->fd);
    free(c);
    return NULL;
}

static void accept_one(int l) {
    struct sockaddr_storage a;
    socklen_t al = sizeof(a);
    const int fd = accept(l, (struct sockaddr *)&a, &al), on = 1;
    if (fd < 0) return;
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    (void)fcntl(fd, F_SETFL, O_NONBLOCK);
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on)); /* word by word */
    (void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    Conn *c = (Conn *)calloc(1, sizeof(*c));
    int place = -1, same = 0;
    if (c) {
        c->fd = fd;
        if (a.ss_family == AF_INET6) memcpy(&c->from, &((struct sockaddr_in6 *)&a)->sin6_addr, 8);
        else memcpy(&c->from, &((struct sockaddr_in *)&a)->sin_addr, 4);
        pthread_mutex_lock(&g_conn_mx);
        for (int i = 0; i < MAX_CONN; i++) {
            if (!g_conn[i]) place = i;
            else same += memcmp(&g_conn[i]->from, &c->from, sizeof(c->from)) == 0;
        }
        if (place >= 0 && same < MAX_EACH) g_conn[place] = c;
        else place = -1;
        pthread_mutex_unlock(&g_conn_mx);
    }
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 1u << 20); /* musl's own is 128 KB */
    if (place < 0 || pthread_create(&t, &at, conn_thread, c) != 0) {
        pthread_mutex_lock(&g_conn_mx);
        if (place >= 0) g_conn[place] = NULL;
        pthread_mutex_unlock(&g_conn_mx);
        close(fd);
        free(c);
    }
    pthread_attr_destroy(&at);
}

/* ------------------------------- network ------------------------------- */

/* A socket on every interface, or on none that leads out; -1 with errno. */
static int open_all(int family, int kind) {
    const int s = socket(family, kind, 0), on = 1;
    struct sockaddr_in6 six = { .sin6_family = AF_INET6, .sin6_port = htons(g_port) };
    struct sockaddr_in four = { .sin_family = AF_INET, .sin_port = htons(g_port) };
    if (s < 0) return -1;
    if (g_alone) {
        six.sin6_addr = in6addr_loopback;
        four.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    (void)fcntl(s, F_SETFD, FD_CLOEXEC);
    (void)fcntl(s, F_SETFL, O_NONBLOCK);
#ifndef __CYGWIN__ /* there it lets two programs have the same port */
    if (kind == SOCK_STREAM) (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
    if (family == AF_INET6) (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on));
    if ((family == AF_INET6 ? bind(s, (struct sockaddr *)&six, sizeof(six))
                            : bind(s, (struct sockaddr *)&four, sizeof(four))) == 0 &&
        (kind == SOCK_DGRAM || listen(s, 16) == 0)) return s;
    const int e = errno;
    close(s);
    errno = e;
    return -1;
}

/* Our address towards the internet; sends nothing. */
static bool own_address(char *ip, size_t cap) {
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53) };
    socklen_t l = sizeof(a);
    a.sin_addr.s_addr = htonl(0x08080808);
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    const bool ok = s >= 0 && connect(s, (struct sockaddr *)&a, sizeof(a)) == 0 &&
                    getsockname(s, (struct sockaddr *)&a, &l) == 0 && a.sin_addr.s_addr &&
                    inet_ntop(AF_INET, &a.sin_addr, ip, (socklen_t)cap) != NULL;
    if (s >= 0) close(s);
    return ok;
}

static void say_here(int s) {
    char b[256], out[128];
    struct sockaddr_in a;
    socklen_t l = sizeof(a);
    const ssize_t n = recvfrom(s, b, sizeof(b), 0, (struct sockaddr *)&a, &l);
    if (n < FD_HOST_ASK_LEN || memcmp(b, FD_HOST_ASK, sizeof(FD_HOST_ASK)) != 0) return;
    const int k = snprintf(out, sizeof(out), FD_HOST_HERE "%u %s", (unsigned)g_port, g_hex);
    (void)sendto(s, out, (size_t)k, 0, (struct sockaddr *)&a, l);
}

/* ---- the way in from the internet: asks the router for it (UPnP) ---- */

typedef struct { char *p; size_t n, cap; bool last; } Into;

static bool into(void *ud, const char *p, size_t n) {
    Into *o = (Into *)ud;
    if ((g_end && !o->last) || n >= o->cap - o->n) return false;
    if (n) memcpy(o->p + o->n, p, n);
    o->p[o->n += n] = '\0';
    return true;
}

static struct { char url[300], type[80], ip[INET_ADDRSTRLEN]; } R; /* the router */

/* The text between <tag> and </tag>. */
static bool xml(const char *x, const char *tag, char *out, size_t cap) {
    char open[64];
    snprintf(open, sizeof(open), "<%s>", tag);
    const char *p = strstr(x, open);
    if (!p) return false;
    p += strlen(open);
    const size_t n = strcspn(p, "<");
    if (n >= cap) return false;
    snprintf(out, cap, "%.*s", (int)n, p);
    return true;
}

static bool router_do(const char *what, const char *args, char *out, size_t cap) {
    static const char *const AV[] = { "-s", "-S", "-f", "--proto", "=http", "--noproxy", "*",
                                      "--max-time", "8", "--config", "-", NULL };
    char b[1600], err[200];
    FdStr cfg = { 0 };
    Into o = { out, 0, cap, what && strcmp(what, "DeletePortMapping") == 0 };
    out[0] = '\0';
    fd_curl_opt(&cfg, "url", R.url);
    if (what) {
        snprintf(b, sizeof(b), "SOAPAction: \"%s#%s\"", R.type, what);
        fd_curl_opt(&cfg, "header", b);
        fd_curl_opt(&cfg, "header", "Content-Type: text/xml; charset=\"utf-8\"");
        snprintf(b, sizeof(b), "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas."
                 "xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/"
                 "encoding/\"><s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>",
                 what, R.type, args, what);
        fd_curl_opt(&cfg, "data-raw", b);
    }
    return fd_curl(AV, &cfg, into, &o, err, sizeof(err)) == 0;
}

static bool router_find(void) {
    static char x[65536];
    static const char ASK[] = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
        "MAN: \"ssdp:discover\"\r\nMX: 2\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(1900) };
    struct in_addr me;
    const char *test = getenv("FD_HOST_ROUTER"); /* host:port, for the tests */
    to.sin_addr.s_addr = htonl(0xEFFFFFFA);
    inet_pton(AF_INET, R.ip, &me);
    R.url[0] = '\0';
    if (test) {
        char ip[64];
        snprintf(ip, sizeof(ip), "%.*s", (int)strcspn(test, ":"), test);
        inet_pton(AF_INET, ip, &to.sin_addr);
        to.sin_port = htons((uint16_t)atoi(strchr(test, ':') ? strchr(test, ':') + 1 : "0"));
    }
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
    (void)setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, &me, sizeof(me));
    for (int i = 0; i < 6 && !R.url[0] && !g_end; i++) {
        struct pollfd p = { s, POLLIN, 0 };
        if (i % 2 == 0) (void)sendto(s, ASK, sizeof(ASK) - 1, 0, (struct sockaddr *)&to, sizeof(to));
        while (!R.url[0] && poll(&p, 1, 1000) > 0) {
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            char ip[INET_ADDRSTRLEN], want[40];
            const ssize_t n = recvfrom(s, x, sizeof(x) - 1, 0, (struct sockaddr *)&from, &fl);
            if (n <= 0) break;
            x[n] = '\0';
            const char *l = strcasestr(x, "\nLOCATION:");
            if (!l) continue;
            l += 10 + strspn(l + 10, " ");
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
            snprintf(want, sizeof(want), "http://%s", ip); /* it may only speak of itself */
            const size_t w = strlen(want), ln = strcspn(l, "\r\n ");
            if (strncmp(l, want, w) == 0 && (l[w] == ':' || l[w] == '/') && ln < sizeof(R.url) - 1)
                snprintf(R.url, sizeof(R.url), "%.*s", (int)ln, l);
        }
    }
    close(s);
    if (!R.url[0] || !router_do(NULL, "", x, sizeof(x))) return false;
    static const char *const TYPE[] = { "WANIPConnection:1", "WANIPConnection:2", "WANPPPConnection:1" };
    for (size_t i = 0; i < 3; i++) {
        char ctl[200];
        snprintf(R.type, sizeof(R.type), "urn:schemas-upnp-org:service:%s", TYPE[i]);
        const char *at = strstr(x, R.type);
        if (!at || !xml(at, "controlURL", ctl, sizeof(ctl)) || strchr(ctl, ':')) continue;
        R.url[7 + strcspn(R.url + 7, "/")] = '\0';
        const size_t n = strlen(R.url);
        snprintf(R.url + n, sizeof(R.url) - n, "%s%s", ctl[0] == '/' ? "" : "/", ctl);
        return true;
    }
    return false;
}

static bool router_map(int seconds) {
    char a[600], out[4096];
    snprintf(a, sizeof(a), "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort>"
             "<NewProtocol>TCP</NewProtocol><NewInternalPort>%u</NewInternalPort><NewInternalClient>"
             "%s</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>FrontDesk"
             "</NewPortMappingDescription><NewLeaseDuration>%d</NewLeaseDuration>",
             (unsigned)g_port, (unsigned)g_port, R.ip, seconds);
    return router_do("AddPortMapping", a, out, sizeof(out));
}

/* Not reachable from outside: the provider keeps the real address to itself. */
static bool shared_address(const char *ip) {
    struct in_addr a;
    if (inet_pton(AF_INET, ip, &a) != 1) return true;
    const uint32_t v = ntohl(a.s_addr);
    return v >> 24 == 10 || v >> 20 == 0xAC1 || v >> 16 == 0xC0A8 || v >> 22 == 0x191 || v == 0;
}

static void *router_thread(void *arg) {
    char out[4096], ip[64] = "";
    (void)arg;
    static const char ELSE[] = "Open TCP port %u to this computer in the router's settings, or join "
                               "both computers by a VPN such as Tailscale or WireGuard, and type "
                               "CODE@ADDRESS there";
    char how[300];
    snprintf(how, sizeof(how), ELSE, (unsigned)g_port);
    bool mapped = false, lasting = false;
    if ((own_address(R.ip, sizeof(R.ip)) || getenv("FD_HOST_ROUTER")) && router_find()) {
        mapped = router_map(3600);
        if (!mapped) mapped = lasting = router_map(0); /* some know no end */
    }
    if (!mapped) {
        tell("note", "  Internet:", "the router does not open a port by itself. %s", how);
        return NULL;
    }
    (void)router_do("GetExternalIPAddress", "", out, sizeof(out));
    if (!xml(out, "NewExternalIPAddress", ip, sizeof(ip)) || shared_address(ip))
        tell("note", "  Internet:", "the internet provider gives this router no address of its own. "
             "Join both computers by a VPN such as Tailscale or WireGuard, and type CODE@ADDRESS there");
    else tell("outside", "  From another network, add the address:", g_child ? "%s:%u" : "CODE@%s:%u",
              ip, (unsigned)g_port);
    for (int s = 0; !g_end; s++) {
        nap(1000);
        if (!lasting && s % 1500 == 1499) (void)router_map(3600);
    }
    snprintf(how, sizeof(how), "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort>"
             "<NewProtocol>TCP</NewProtocol>", (unsigned)g_port);
    (void)router_do("DeletePortMapping", how, out, sizeof(out));
    return NULL;
}

/* --------------------------------- main -------------------------------- */

static void on_signal(int s) { (void)s; g_end = 1; }

static int usage(int rc) {
    fprintf(rc ? stderr : stdout,
        "fd_host lets other computers use the language and speech models of this one.\n\n"
        "  fd_host                    share them on this network\n"
        "  --internet                 and with other networks: asks the router to open the port\n"
        "  --model FILE.gguf          the language model (else the largest that suits)\n"
        "  --voice FILE.gguf          the speech model (else the best for the language)\n"
        "  --ctx N  --cpu  --gpu-layers N  --threads N\n"
        "  --port N                   instead of %d\n"
        "  --show-code | --new-code   the code for the other computers; a new one shuts all out\n\n"
        "There: FrontDesk, F7, O, AI provider \"another computer\", and type the code.\n"
        "Other programs: https://THIS-COMPUTER:%d/v1 in OpenAI's shape, with the last ten letters\n"
        "of the code as the key; the certificate is our own.\n", FD_HOST_PORT, FD_HOST_PORT);
    return rc;
}

static void sweep(void) { /* recordings that a crash left behind */
    const char *const DIRS[] = { g_dir, speech_dir() };
    char p[900];
    for (int i = 0; i < 2; i++) {
        DIR *d = opendir(DIRS[i]);
        for (const struct dirent *e; d && (e = readdir(d)) != NULL;)
            if (strncmp(e->d_name, "fdspeech-", 9) == 0 || (i == 0 && strncmp(e->d_name, "speech-", 7) == 0)) {
                snprintf(p, sizeof(p), "%s/%s", DIRS[i], e->d_name);
                (void)unlink(p);
            }
        if (d) closedir(d);
    }
}

int main(int argc, char **argv) {
    bool fresh = false, show = false, internet = false;
    fd_chat_llm_resolve("built-in", &g_llm);
    g_llm.ctx = FD_LLM_CTX;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        char *num = NULL, *to = NULL;
        size_t cap = 0;
        int opt = -1;
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) return usage(0);
        if (strcmp(a, "--show-code") == 0) { show = true; continue; }
        if (strcmp(a, "--new-code") == 0) { show = fresh = true; continue; }
        if (strcmp(a, "--internet") == 0) { internet = true; continue; }
        if (strcmp(a, "--child") == 0) { g_child = true; setpgid(0, 0); continue; } /* ^C is for the front desk */
        if (strcmp(a, "--cpu") == 0) { g_llm.cpu = true; continue; }
        if (!v) return usage(2);
        i++;
        const long n = strtol(v, &num, 10);
        if (strcmp(a, "--model") == 0) { to = g_llm.file; cap = sizeof(g_llm.file); }
        else if (strcmp(a, "--voice") == 0) { to = g_speech_model; cap = sizeof(g_speech_model); }
        else if (strcmp(a, "--gpu-layers") == 0) opt = FD_OPT_GPU;
        else if (strcmp(a, "--threads") == 0) opt = FD_OPT_THREADS;
        else if (strcmp(a, "--ctx") == 0 && !*num && n >= 4096 && n <= 1 << 20) g_llm.ctx = (int)n;
        else if (strcmp(a, "--port") == 0 && !*num && n > 0 && n < 65536) g_port = (uint16_t)n;
        else return usage(2);
        if (opt >= 0 && !fd_llm_opt_ok(opt, v)) return usage(2);
        if (opt >= 0) { to = g_llm.opt[opt]; cap = sizeof(g_llm.opt[opt]); }
        if (to && strlen(v) >= cap) return usage(2);
        if (to) memcpy(to, v, strlen(v) + 1);
    }
    fd_llm_name(&g_llm);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    if (gethostname(g_name, sizeof(g_name) - 1) != 0) g_name[0] = '\0';
    if (!state_dir() || psa_crypto_init() != PSA_SUCCESS || !identity(fresh)) {
        tell("err", "fd_host:", "the key cannot be kept in %s", g_dir[0] ? g_dir : "(no home folder)");
        return 1;
    }
    char code[FD_CODE + 5], ip[64] = "", keep[640];
    snprintf(keep, sizeof(keep), "%s/model-cache", g_dir);
    fd_llm_keep(keep);
    fd_host_pretty(g_code, code);
    if (show) {
        printf("%s\n", code);
        if (fresh) fprintf(stderr, "Start fd_host again if it is running.\n");
        return 0;
    }
    g_alone = fd_offline(); /* from FD_OFFLINE, which FrontDesk sets */
    fd_net_any(true);       /* the only thing we ask is the router, and that knows no TLS */
    const int four = open_all(AF_INET, SOCK_STREAM);
    if (four < 0) {
        if (g_child) tell("code", "", "%s", code); /* the one that runs has the same */
        if (errno == EADDRINUSE || errno == EACCES)
            tell("busy", "fd_host:", "port %u is taken: is fd_host running already? Else choose "
                 "another with --port", (unsigned)g_port);
        else tell("err", "fd_host:", "the network cannot be opened: %s", strerror(errno));
        return 1;
    }
    const int six = open_all(AF_INET6, SOCK_STREAM), ask = g_alone ? -1 : open_all(AF_INET, SOCK_DGRAM);
    sweep();
    if (!g_alone) (void)own_address(ip, sizeof(ip));
    if (!g_child) printf("The models of %s are there for the clinic's other computers.\n\n", g_name);
    tell("code", "  Code:    ", "%s", code);
    if (ip[0]) tell("at", "  Address: ", "%s:%u", ip, (unsigned)g_port);
    if (!g_child)
        printf("\nThere: FrontDesk, F7, O, AI provider \"another computer\", and type the code.\n"
               "If it finds nothing, let TCP and UDP port %u through this computer's firewall.\n"
               "Ctrl+C ends it.\n\n", (unsigned)g_port);
    fflush(stdout);
    pthread_t rt;
    const bool router = internet && !g_alone && pthread_create(&rt, NULL, router_thread, NULL) == 0;

    pthread_mutex_lock(&T.mx);
    llm_back();
    pthread_mutex_unlock(&T.mx);
    FdLlmState was = FD_LLM_OFF;
    while (!g_end && fd_offline() == g_alone) { /* else FrontDesk starts us anew */
        struct pollfd p[4] = { { four, POLLIN, 0 }, { six, POLLIN, 0 }, { ask, POLLIN, 0 },
                               { g_child ? STDIN_FILENO : -1, POLLIN, 0 } };
        const int k = poll(p, 4, 500);
        if (k > 0) {
            char b[64];
            if (p[0].revents) accept_one(four);
            if (p[1].revents) accept_one(six);
            if (p[2].revents) say_here(ask);
            if (p[3].revents && read(STDIN_FILENO, b, sizeof(b)) <= 0) break; /* its end is ours */
        }
        pthread_mutex_lock(&T.mx);
        if (T.back_at && fd_now_ms() > T.back_at && !T.speaking) llm_back();
        pthread_mutex_unlock(&T.mx);
        char why[300], file[256];
        const FdLlmState s = fd_llm_state(why, sizeof(why));
        if (s != was) {
            fd_llm_file(file, sizeof(file));
            if (s == FD_LLM_LOADING) tell("state", "  loading  ", "%s", file[0] ? file : "the language model");
            if (s == FD_LLM_READY) tell("ready", "  ready    ", "%s", file);
            if (s == FD_LLM_FAILED) tell("note", "  no language model:", "%s", why);
            was = s;
        }
    }
    g_end = 1;
    close(four); /* the next one may start already */
    if (six >= 0) close(six);
    if (ask >= 0) close(ask);
    fd_llm_stop();
    pthread_mutex_lock(&T.mx);
    voice_end();
    pthread_mutex_unlock(&T.mx);
    if (router) pthread_join(rt, NULL);
    for (int i = 0; i < 100 && fd_llm_state(NULL, 0) == FD_LLM_STOPPING; i++) nap(20);
    sweep();
    return 0;
}
