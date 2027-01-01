/* fd_pair.c - finds a computer that runs fd_host. See fd_host.h. */
#define _GNU_SOURCE

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "fd_host.h"
#include "fd_json.h"
#include "fd_net.h"

/* Crockford's letters: none can be taken for another. */
static const char ABC[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

void fd_host_letters(const uint8_t *data, size_t n, char *out) {
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        for (size_t b = i * 5; b < i * 5 + 5; b++) v = v << 1 | (data[b / 8] >> (7 - b % 8) & 1u);
        out[i] = ABC[v];
    }
    out[n] = '\0';
}

void fd_host_pretty(const char *code, char out[FD_CODE + 5]) {
    size_t n = 0;
    for (size_t i = 0; i < FD_CODE && code[i]; i++) {
        if (i && i % 5 == 0) out[n++] = '-';
        out[n++] = code[i];
    }
    out[n] = '\0';
}

void fd_host_pin(const uint8_t h[32], char out[64]) {
    static const char B[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = (size_t)snprintf(out, 64, "sha256//");
    for (size_t i = 0; i < 33; i += 3) {
        const unsigned v = (unsigned)h[i] << 16 | (unsigned)h[i + 1] << 8 | (i + 2 < 32 ? h[i + 2] : 0u);
        for (int k = 3; k >= 0; k--) out[n++] = B[v >> 6 * k & 63u];
    }
    out[n - 1] = '='; /* 32 bytes leave one letter over */
    out[n] = '\0';
}

/* What was typed: the code's letters into code, the rest is the address. */
static bool code_read(const char *s, char code[FD_CODE + 1], char *addr, size_t cap) {
    size_t n = 0;
    addr[0] = '\0';
    for (; *s && *s != '@'; s++) {
        int c = toupper((unsigned char)*s);
        if (c == ' ' || c == '-') continue;
        c = c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c;
        if (!strchr(ABC, c) || n == FD_CODE) return false;
        code[n++] = (char)c;
    }
    code[n] = '\0';
    if (*s == '@') {
        for (s++; *s == ' '; s++) {}
        if (strncmp(s, "https://", 8) == 0) s += 8;
        const size_t l = strcspn(s, "/ ");
        if (l == 0 || l >= cap) return false;
        for (size_t i = 0; i < l; i++)
            if (!isalnum((unsigned char)s[i]) && !strchr(".-:[]%_", s[i])) return false;
        snprintf(addr, cap, "%.*s", (int)l, s);
    }
    return n == FD_CODE;
}

bool fd_host_code_ok(const char *typed) {
    char code[FD_CODE + 1], addr[128];
    return code_read(typed, code, addr, sizeof(addr));
}

static bool hash_read(const char *hex, uint8_t h[32]) {
    for (size_t i = 0; i < 32; i++) {
        unsigned v;
        if (!isxdigit((unsigned char)hex[2 * i]) || !isxdigit((unsigned char)hex[2 * i + 1]) ||
            sscanf(hex + 2 * i, "%2x", &v) != 1) return false;
        h[i] = (uint8_t)v;
    }
    return true;
}

static bool hash_fits(const uint8_t h[32], const char *code) {
    char l[FD_CODE_PIN + 1];
    fd_host_letters(h, FD_CODE_PIN, l);
    return memcmp(l, code, FD_CODE_PIN) == 0;
}

/* Asks every network this computer is on, three times within two seconds. */
static bool look_around(const char *code, FdHost *h) {
    char ask[FD_HOST_ASK_LEN] = FD_HOST_ASK;
    const int s = socket(AF_INET, SOCK_DGRAM, 0), on = 1;
    if (s < 0) return false;
    (void)setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    const char *own = getenv("FD_HOST_PORT"); /* for the tests */
    const uint16_t port = htons((uint16_t)(own && atoi(own) ? atoi(own) : FD_HOST_PORT));
    struct ifaddrs *ifs = NULL;
    (void)getifaddrs(&ifs);
    bool found = false;
    for (int round = 0; round < 3 && !found; round++) {
        struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = port };
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* perhaps it is this one */
        (void)sendto(s, ask, sizeof(ask), 0, (struct sockaddr *)&to, sizeof(to));
        to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        (void)sendto(s, ask, sizeof(ask), 0, (struct sockaddr *)&to, sizeof(to));
        for (const struct ifaddrs *i = ifs; i; i = i->ifa_next) {
            struct sockaddr_in a, m;
            if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family != AF_INET ||
                !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
            memcpy(&a, i->ifa_addr, sizeof(a));
            memcpy(&m, i->ifa_netmask, sizeof(m));
            to.sin_addr.s_addr = a.sin_addr.s_addr | ~m.sin_addr.s_addr;
            (void)sendto(s, ask, sizeof(ask), 0, (struct sockaddr *)&to, sizeof(to));
        }
        for (const int64_t end = fd_now_ms() + 700; !found && fd_now_ms() < end;) {
            struct pollfd p = { s, POLLIN, 0 };
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            char b[256], hex[65], ip[INET_ADDRSTRLEN];
            uint8_t hash[32];
            unsigned at;
            int used = 0;
            if (poll(&p, 1, 100) <= 0) continue;
            const ssize_t n = recvfrom(s, b, sizeof(b) - 1, 0, (struct sockaddr *)&from, &fl);
            if (n <= 0) continue;
            b[n] = '\0';
            if (strncmp(b, FD_HOST_HERE, sizeof(FD_HOST_HERE) - 1) != 0 ||
                sscanf(b + sizeof(FD_HOST_HERE) - 1, "%u %64s %n", &at, hex, &used) != 2 ||
                strlen(hex) != 64 || !hash_read(hex, hash) || !hash_fits(hash, code)) continue;
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
            snprintf(h->base, sizeof(h->base), "https://%s:%u", ip, at & 0xFFFFu);
            fd_host_pin(hash, h->pin);
            found = true;
        }
    }
    if (ifs) freeifaddrs(ifs);
    close(s);
    return found;
}

typedef struct { char *p; size_t n, cap; } Into;
static bool into(void *ud, const char *p, size_t n) {
    Into *o = (Into *)ud;
    if (n >= o->cap - o->n) return false;
    if (n) memcpy(o->p + o->n, p, n);
    o->p[o->n += n] = '\0';
    return true;
}

/* A small answer of the host. Without a pin anybody may answer: only for the
 * hash, which is then compared. Returns curl's code; the HTTP status in *http. */
static int get(const FdHost *h, const char *path, char *out, size_t cap, int *http,
               char *why, size_t whycap) {
    static const char *const AV[] = { "-s", "-S", "--proto", "=https", "--noproxy", "*",
        "--connect-timeout", "8", "-w", FD_NET_STATUS, "--config", "-", "--max-time", "15", NULL };
    char b[256];
    FdStr cfg = { 0 };
    Into o = { out, 0, cap };
    out[0] = '\0';
    snprintf(b, sizeof(b), "%s%s", h->base, path);
    fd_curl_opt(&cfg, "url", b);
    if (h->pin[0]) {
        fd_curl_pin(&cfg, h->pin);
        snprintf(b, sizeof(b), "Authorization: Bearer %s", h->key);
        fd_curl_opt(&cfg, "header", b);
    } else str_add(&cfg, "insecure\n");
    const int rc = fd_curl(AV, &cfg, into, &o, why, whycap);
    const char *st = strstr(out, "\n--FDHTTP:");
    *http = st ? atoi(st + 10) : 0;
    return rc;
}

bool fd_host_join(const char *typed, FdHost *h, char *err, size_t errcap) {
    static char body[4096]; /* one at a time joins */
    char addr[128], why[300];
    uint8_t hash[32];
    int http = 0;
    memset(h, 0, sizeof(*h));
    if (!code_read(typed, h->code, addr, sizeof(addr))) {
        snprintf(err, errcap, "the code has 25 letters and digits, as fd_host shows it");
        return false;
    }
    memcpy(h->key, h->code + FD_CODE_PIN, sizeof(h->key));
    if (fd_offline()) { /* it would ask the whole network */
        snprintf(err, errcap, FD_OFF_TEXT);
        return false;
    }
    if (!addr[0]) {
        if (!look_around(h->code, h)) {
            snprintf(err, errcap, "no computer with this code answers on this network. Is fd_host "
                     "running there, and allowed in its firewall? From another network, type CODE@ADDRESS");
            return false;
        }
    } else {
        const char *last = strrchr(addr, ':'), *v6 = strrchr(addr, ']');
        const bool many = last && strchr(addr, ':') != last && addr[0] != '['; /* bare IPv6 */
        char port[8] = "";
        if (!last || many || (v6 && last < v6)) snprintf(port, sizeof(port), ":%d", FD_HOST_PORT);
        snprintf(h->base, sizeof(h->base), many ? "https://[%s]%s" : "https://%s%s", addr, port);
        const int rc = get(h, "/hello", body, sizeof(body), &http, why, sizeof(why));
        if (rc != 0) { fd_curl_why(rc, h->base, 15, why, err, errcap); return false; }
        size_t at = 0;
        JNode *j = json_parse_at(body, &at);
        const JNode *p = jd_get(j, "hash");
        const bool ok = jd_is_str(p) && strlen(p->s) == 64 && hash_read(p->s, hash);
        jnode_free(j);
        if (!ok) {
            snprintf(err, errcap, "%s is not an fd_host", h->base);
            return false;
        }
        if (!hash_fits(hash, h->code)) {
            snprintf(err, errcap, "%s is another computer than the one with this code", h->base);
            return false;
        }
        fd_host_pin(hash, h->pin);
    }
    const int rc = get(h, "/v1/models", body, sizeof(body), &http, why, sizeof(why));
    if (rc != 0) { fd_curl_why(rc, h->base, 15, why, err, errcap); return false; }
    if (http != 200) {
        snprintf(err, errcap, http == 401 ? "the last ten letters of the code are wrong"
                 : "the other computer answered with HTTP %d", http);
        return false;
    }
    size_t at = 0;
    JNode *j = json_parse_at(body, &at);
    const JNode *name = jd_get(j, "host"), *list = jd_get(j, "data");
    const JNode *id = list && list->type == JJ_ARR && list->n_items ? jd_get(list->items[0], "id") : NULL;
    snprintf(h->name, sizeof(h->name), "%.63s", jd_is_str(name) ? name->s : "");
    snprintf(h->model, sizeof(h->model), "%.63s", jd_is_str(id) && id->s[0] ? id->s : "automatic");
    jnode_free(j);
    return true;
}

static struct {
    pthread_mutex_t join, mx; /* one search at a time; everything below */
    FdHostState state;
    char typed[192], why[300];
    FdHost h;
} P = { .join = PTHREAD_MUTEX_INITIALIZER, .mx = PTHREAD_MUTEX_INITIALIZER };

bool fd_host_ready(const char *typed, bool again, FdHost *h, char *err, size_t errcap) {
    err[0] = '\0';
    pthread_mutex_lock(&P.join);
    pthread_mutex_lock(&P.mx);
    bool ok = !again && P.state == FD_HOST_FOUND && strcmp(P.typed, typed) == 0;
    if (ok) *h = P.h;
    else P.state = FD_HOST_LOOKING;
    pthread_mutex_unlock(&P.mx);
    if (!ok) {
        ok = fd_host_join(typed, h, err, errcap);
        pthread_mutex_lock(&P.mx);
        P.state = ok ? FD_HOST_FOUND : FD_HOST_LOST;
        P.h = *h;
        snprintf(P.typed, sizeof(P.typed), "%s", typed);
        snprintf(P.why, sizeof(P.why), "%s", err);
        pthread_mutex_unlock(&P.mx);
    }
    pthread_mutex_unlock(&P.join);
    return ok;
}

FdHostState fd_host_state(FdHost *h, char *why, size_t cap) {
    pthread_mutex_lock(&P.mx);
    const FdHostState s = P.state;
    if (h) *h = P.h;
    if (why) snprintf(why, cap, "%s", s == FD_HOST_LOST ? P.why : "");
    pthread_mutex_unlock(&P.mx);
    return s;
}
