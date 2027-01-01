/* test_host.c - fd_host as another computer sees it: a copy of it runs in
 * build/run/host with a llama-server and an fd_voice that only pretend. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>

#define FAKE_LLM "build/run/llm_host"
#include "fake_server.h"
#include "fd_host.h"
#include "fd_json.h"
#include "fd_net.h"

static int fails;
#define CHECK(c, name) do { const bool ok_ = (c); \
    printf("%s %s\n", ok_ ? "ok  " : "FAIL", name); \
    if (!ok_) { fails++; printf("     line %d: %s\n", __LINE__, err); } } while (0)
#define SSE(s) "data: " s "\n\ndata: [DONE]\n\n"
#define PORT "18788"
#define DIR "build/run/host"
#ifdef __CYGWIN__ /* a folder of the project shows no rights there */
#define OTHERS 0
#else
#define OTHERS 077
#endif

static char err[600], out[1 << 16];

static bool has(const char *s, const char *t) { return strstr(s, t) != NULL; }

typedef struct { pid_t pid; int to, from; char said[4096]; size_t n; } Child;

static Child start(const char *port, const char *more) {
    Child c = { 0 };
    int in[2], from[2];
    if (pipe(in) != 0 || pipe(from) != 0) exit(2);
    for (int i = 0; i < 2; i++) {
        (void)fcntl(in[i], F_SETFD, FD_CLOEXEC);
        (void)fcntl(from[i], F_SETFD, FD_CLOEXEC);
    }
    fflush(stdout);
    if ((c.pid = fork()) == 0) {
        dup2(in[0], 0);
        dup2(from[1], 1);
        execl(DIR "/fd_host", "fd_host", "--child", "--port", port, "--model",
              DIR "/chat.gguf", more, (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(from[1]);
    c.to = in[1];
    c.from = from[0];
    return c;
}

/* Reads until it has said that, or 10 s; NULL waits for its end. */
static bool says(Child *c, const char *what) {
    for (int i = 0; i < 500; i++) {
        struct pollfd p = { c->from, POLLIN, 0 };
        if (what && has(c->said, what)) return true;
        if (poll(&p, 1, 20) <= 0) continue;
        const ssize_t r = read(c->from, c->said + c->n, sizeof(c->said) - 1 - c->n);
        if (r <= 0) return !what;
        c->said[c->n += (size_t)r] = '\0';
    }
    return false;
}

/* Runs the system's curl against it; the answer and " STATUS" in out. */
static const char *ask(const char *args) {
    char cmd[1200];
    out[0] = '\0';
    snprintf(cmd, sizeof(cmd), "curl -sSk --noproxy '*' --max-time 20 -w ' %%{http_code}' %s 2>&1", args);
    FILE *f = popen(cmd, "r");
    const size_t n = f ? fread(out, 1, sizeof(out) - 1, f) : 0;
    out[n] = '\0';
    if (f) pclose(f);
    snprintf(err, sizeof(err), "%.500s", out);
    return out;
}

static int logged(void) { /* how often the llama-server was started */
    char b[32] = "";
    FILE *f = popen("grep -c '^pid' " FAKE_LLM "/log", "r");
    if (f) { if (!fgets(b, sizeof(b), f)) b[0] = '\0'; pclose(f); }
    return atoi(b);
}

static bool never(void *ud, FdTokKind k, const char *t) { (void)ud; (void)k; (void)t; return true; }

static void test_code(void) {
    char l[30], pretty[FD_CODE + 5], pin[64];
    uint8_t h[32];
    for (size_t i = 0; i < 32; i++) h[i] = (uint8_t)(i * 7 + 1);
    fd_host_letters((const uint8_t *)"\xFF\x00\xFF\x00\xFF", 8, l);
    CHECK(strcmp(l, "ZW0FY07Z") == 0, "five bits a letter");
    fd_host_pretty("ABCDEFGHJKMNPQRSTVWXYZ012", pretty);
    CHECK(strcmp(pretty, "ABCDE-FGHJK-MNPQR-STVWX-YZ012") == 0, "in groups of five");
    fd_host_pin(h, pin);
    CHECK(strcmp(pin, "sha256//AQgPFh0kKzI5QEdOVVxjanF4f4aNlJuiqbC3vsXM09o=") == 0, "the hash as curl wants it");
    CHECK(fd_host_code_ok("abcde-fghjk mnpqr-stvwx-yz0o1@host.local:99") &&
          fd_host_code_ok(" ABCDEFGHJKMNPQRSTVWXYZ012") && !fd_host_code_ok("ABCDE") &&
          !fd_host_code_ok("") && !fd_host_code_ok("ABCDE-FGHJK-MNPQR-STVWX-YZ0123") &&
          !fd_host_code_ok("ABCDE-FGHJK-MNPQR-STVWX-YZ012@") &&
          !fd_host_code_ok("ABCDE-FGHJK-MNPQR-STVWX-YZ012@a\"b") &&
          !fd_host_code_ok("ABCDE-FGHJK-MNPQR-STVWX-YZ01U"), "what may be typed");
}

static void test_serve(void) {
    static const char *const SAID[] = {
        SSE("{\"choices\":[{\"delta\":{\"content\":\"hello from there\"},\"finish_reason\":\"stop\"}]}"),
        SSE("{\"choices\":[{\"delta\":{\"content\":\"and again\"},\"finish_reason\":\"stop\"}]}") };
    char url[128], typed[128], bad[160], auth[200], cmd[900], code[40] = "";
    int st;
    FdHost h;
    const pid_t p = serve(SAID, 2, false, DIR "/request", url, sizeof(url));
    fake_llm(url);
    Child c = start(PORT, NULL);
    CHECK(says(&c, "code ") && says(&c, "ready chat.gguf"), "it starts, and loads the model at once");
    const char *at = strstr(c.said, "code ");
    if (at) snprintf(code, sizeof(code), "%.*s", (int)strcspn(at + 5, "\n"), at + 5);
    CHECK(strlen(code) == 29 && fd_host_code_ok(code), "it says its code");
    struct stat s;
    CHECK(stat(DIR "/state/host.key", &s) == 0 && s.st_size == 39 && (s.st_mode & OTHERS) == 0,
          "the key is for this user only");

    snprintf(typed, sizeof(typed), "%s@127.0.0.1:" PORT, code);
    CHECK(fd_host_join(typed, &h, err, sizeof(err)) && has(h.base, "127.0.0.1:" PORT) &&
          strcmp(h.model, "chat.gguf") == 0 && h.name[0], "paired by code and address");
    setenv("FD_HOST_PORT", PORT, 1);
    CHECK(fd_host_join(code, &h, err, sizeof(err)) && has(h.base, ":" PORT), "and by the code alone");
    static const struct { const char *curves, *got, *name; } G[] = {
        { "X25519MLKEM768", "X25519MLKEM768", "a quantum-safe connection (another program's ML-KEM agrees with ours)" },
        { "X25519MLKEM768:X25519", "X25519MLKEM768", "chosen before the ordinary one" },
        { "P-384:X25519MLKEM768", "X25519MLKEM768", "or asked for, where only something else came at first" },
        { "X25519", "x25519", "the ordinary one, for those who allow it" } };
    for (size_t i = 0; i < sizeof(G) / sizeof(G[0]); i++) {
        snprintf(cmd, sizeof(cmd), "-v --tlsv1.3 --curves %s https://127.0.0.1:" PORT "/hello", G[i].curves);
        (void)ask(cmd);
        const char *u = strstr(out, "connection using ");
        snprintf(cmd, sizeof(cmd), "/ %s /", G[i].got);
        CHECK(u && has(u, cmd) && has(out, " 200"), G[i].name);
        if (!u || !has(u, cmd)) printf("       %s\n", out);
    }
    CHECK(!has(ask("--tlsv1.3 --curves P-384 https://127.0.0.1:" PORT "/hello"), " 200"), "a group it has not is refused");
    snprintf(bad, sizeof(bad), "%s", typed);
    bad[28] = bad[28] == '7' ? '8' : '7';
    CHECK(!fd_host_join(bad, &h, err, sizeof(err)) && has(err, "last ten letters"), "a wrong key is refused");
    snprintf(bad, sizeof(bad), "%s", typed);
    bad[3] = bad[3] == '7' ? '8' : '7';
    CHECK(!fd_host_join(bad, &h, err, sizeof(err)) && has(err, "another computer"), "another computer is noticed");
    CHECK(!fd_host_join("ABCDE-FGHJK-MNPQR-STVWX-YZ012", &h, err, sizeof(err)) && has(err, "on this network"),
          "nobody has this code");

    /* the way the agent goes */
    FdChatLlm l;
    snprintf(bad, sizeof(bad), "host:%s", typed);
    CHECK(fd_chat_llm_resolve(bad, &l) == FD_OK && fd_host_is(&l) && fd_chat_llm_is_local(&l), "as a provider");
    CHECK(fd_chat_llm_complete(&l, "{\"messages\":[]}", never, NULL, out, sizeof(out), err, sizeof(err)) == FD_OK &&
          has(out, "hello from there"), "a question is answered");
    CHECK(system("grep -aq '^POST /v1/chat/completions' " DIR "/request && "
                 "grep -aEq 'Bearer [0-9a-f]{32}' " DIR "/request") == 0, "by its own server, with that one's key");
    CHECK(fd_host_state(&h, NULL, 0) == FD_HOST_FOUND, "and it is remembered");
    FdChatLlm other = l;
    snprintf(other.url, sizeof(other.url), "%s" FD_HOST_CHAT, h.base);
    snprintf(other.api_key, sizeof(other.api_key), "secret");
    snprintf(other.pin, sizeof(other.pin), "sha256//AQgPFh0kKzI5QEdOVVxjanF4f4aNlJuiqbC3vsXM09o=");
    CHECK(fd_chat_llm_complete(&other, "{}", never, NULL, out, sizeof(out), err, sizeof(err)) != FD_OK &&
          has(err, "nothing was sent"), "a computer with another key gets nothing");

    /* the way others go, and those who should not */
    #define AT "https://127.0.0.1:" PORT
    snprintf(auth, sizeof(auth), "-H 'Authorization: Bearer %s'", code);
    CHECK(has(ask(AT "/hello"), " 200") && !has(out, code + 18), "anybody may ask for the hash");
    CHECK(has(ask(AT "/v1/models"), " 401"), "without a key nothing else");
    CHECK(has(ask("-H 'Authorization: Bearer AAAAAAAAAA' -d '{}' " AT FD_HOST_CHAT), " 401"), "nor with a wrong one");
    snprintf(cmd, sizeof(cmd), "%s " AT "/etc/passwd", auth);
    CHECK(has(ask(cmd), " 404"), "nothing else is there");
    snprintf(cmd, sizeof(cmd), "%s -H 'Transfer-Encoding: chunked' -d '{}' " AT FD_HOST_CHAT, auth);
    CHECK(has(ask(cmd), " 411"), "a length is needed");
    CHECK(close(open(DIR "/big", O_WRONLY | O_CREAT, 0600)) == 0 && truncate(DIR "/big", 9000000) == 0, "a big file, all hole");
    snprintf(cmd, sizeof(cmd), "%s --data-binary @" DIR "/big " AT FD_HOST_CHAT, auth);
    CHECK(has(ask(cmd), " 413") && unlink(DIR "/big") == 0, "eight megabytes are enough"); /* not every disk has holes */
    snprintf(cmd, sizeof(cmd), "%s -d 'file=x' " AT FD_HOST_SPEECH, auth);
    CHECK(has(ask(cmd), " 400"), "speech without a recording");
    CHECK(system("curl -s --max-time 2 http://127.0.0.1:" PORT "/hello > /dev/null") != 0, "nothing without encryption");

    /* a dictation: the language model makes room, and comes back */
    CHECK(logged() == 1, "one server until now");
    snprintf(cmd, sizeof(cmd), "%s -F 'file=@" DIR "/speech.wav;type=audio/wav' -F model=x -F language=ar "
             AT FD_HOST_SPEECH, auth);
    CHECK(has(ask(cmd), "{\"text\":\"heard 6044 bytes, ar local \\\"quoted\\\"\"} 200"), "a recording is written down");
    CHECK(system("ls " DIR "/state | grep -q speech") != 0, "and not kept");
    CHECK(fd_chat_llm_complete(&l, "{\"messages\":[]}", never, NULL, out, sizeof(out), err, sizeof(err)) == FD_OK &&
          has(out, "and again") && logged() == 2, "the next question brings the language model back");
    CHECK(served(p), "everything was asked");
    snprintf(cmd, sizeof(cmd), "for i in $(seq 40); do curl -sk --max-time 20 -o /dev/null -w '%%{http_code}\\n' "
             AT "/hello & done | grep -c 200");
    FILE *f = popen(cmd, "r");
    char b[32] = "";
    if (f) { if (!fgets(b, sizeof(b), f)) b[0] = '\0'; pclose(f); }
    CHECK(atoi(b) >= 12, "many at once");
    CHECK(has(ask(AT "/hello"), " 200"), "and it still answers");

    Child two = start(PORT, NULL);
    CHECK(says(&two, "busy ") && has(two.said, code), "a second one says the same code, and that it is not needed");
    close(two.to);
    waitpid(two.pid, &st, 0);
    close(two.from);
    close(c.to);
    CHECK(says(&c, NULL) && waitpid(c.pid, &st, 0) == c.pid && WIFEXITED(st) && WEXITSTATUS(st) == 0,
          "it ends with the program that started it");
    close(c.from);
    CHECK(system("for p in $(sed 's/pid \\([0-9]*\\).*/\\1/' " FAKE_LLM "/log); do kill -0 $p 2>/dev/null && exit 1; done; true") == 0,
          "and so does its server");

    c = start(PORT, NULL);
    CHECK(says(&c, "code ") && has(c.said, code), "the code stays the same");
    close(c.to);
    waitpid(c.pid, &st, 0);
    close(c.from);
}

/* A router as they are at home: it is found by UDP, described by a page, and
 * told what to do by posts. This one knows no mapping that ends. */
static void router(int udp, int tcp, int port) {
    char b[8192], a[1024];
    for (;;) {
        struct pollfd p[2] = { { udp, POLLIN, 0 }, { tcp, POLLIN, 0 } };
        if (poll(p, 2, 30000) <= 0) _exit(0);
        if (p[0].revents) {
            struct sockaddr_in from;
            socklen_t l = sizeof(from);
            if (recvfrom(udp, b, sizeof(b), 0, (struct sockaddr *)&from, &l) > 0) {
                const int n = snprintf(a, sizeof(a), "HTTP/1.1 200 OK\r\nST: x\r\nLocation: "
                                       "http://127.0.0.1:%d/desc.xml\r\n\r\n", port);
                (void)sendto(udp, a, (size_t)n, 0, (struct sockaddr *)&from, l);
            }
            continue;
        }
        const int s = accept(tcp, NULL, NULL);
        size_t n = 0;
        for (ssize_t r; s >= 0 && (r = recv(s, b + n, sizeof(b) - 1 - n, 0)) > 0;) {
            b[n += (size_t)r] = '\0';
            if (strncmp(b, "GET", 3) == 0 ? has(b, "\r\n\r\n") : has(b, "</s:Envelope>")) break;
        }
        const bool no = has(b, "AddPortMapping") && !has(b, "<NewLeaseDuration>0<");
        FILE *f = fopen(DIR "/router", "a");
        if (f) { fprintf(f, "%s\n", b); fclose(f); }
        const char *say = strncmp(b, "GET", 3) == 0
            ? "<root><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>"
              "<controlURL>/ctl</controlURL></service></root>"
            : has(b, "GetExternalIPAddress") ? "<NewExternalIPAddress>203.0.113.7</NewExternalIPAddress>" : "<ok/>";
        const int k = snprintf(a, sizeof(a), "HTTP/1.1 %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                               no ? "500 Error" : "200 OK", strlen(say), say);
        (void)send(s, a, (size_t)k, 0);
        close(s);
    }
}

static void test_internet(void) {
    struct sockaddr_in a = { .sin_family = AF_INET }, t = a;
    socklen_t l = sizeof(a);
    char at[40];
    a.sin_addr.s_addr = t.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int udp = socket(AF_INET, SOCK_DGRAM, 0), tcp = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(udp, (struct sockaddr *)&a, l) != 0 || bind(tcp, (struct sockaddr *)&t, l) != 0 ||
        listen(tcp, 4) != 0 || getsockname(udp, (struct sockaddr *)&a, &l) != 0 ||
        getsockname(tcp, (struct sockaddr *)&t, &l) != 0) exit(2);
    fflush(stdout);
    const pid_t p = fork();
    if (p == 0) router(udp, tcp, ntohs(t.sin_port));
    close(udp);
    close(tcp);
    snprintf(at, sizeof(at), "127.0.0.1:%d", ntohs(a.sin_port));
    setenv("FD_HOST_ROUTER", at, 1);
    Child c = start(PORT, "--internet");
    snprintf(err, sizeof(err), "%d %.500s", says(&c, "outside "), c.said);
    CHECK(has(c.said, "outside 203.0.113.7:" PORT), "the router opens the port, and the address is said");
    close(c.to);
    waitpid(c.pid, NULL, 0);
    close(c.from);
    CHECK(system("grep -aq '<NewExternalPort>" PORT "<.*<NewLeaseDuration>3600<' " DIR "/router && "
                 "grep -aq '<NewLeaseDuration>0<' " DIR "/router && "
                 "grep -aq '^SOAPAction: .*WANIPConnection:1#DeletePortMapping' " DIR "/router") == 0,
          "for an hour if it can, and at the end it is closed again");
    kill(p, SIGKILL);
    waitpid(p, NULL, 0);
}

/* Ctrl+X in FrontDesk: the models still serve this computer, and nobody else */
static void test_alone(void) {
    static const char AT1[] = "https://127.0.0.1:" PORT "/hello", AT2[] = "https://127.0.0.2:" PORT "/hello";
    setenv("FD_OFFLINE", DIR "/off", 1);
    Child c = start(PORT, NULL);
    CHECK(says(&c, "code ") && has(ask(AT1), " 200"), "connected: it serves");
#ifndef __APPLE__ /* there 127.0.0.2 is nobody */
    CHECK(has(ask(AT2), " 200"), "on every address");
#endif
    CHECK(system("touch " DIR "/off") == 0 && says(&c, NULL), "disconnected: it ends, to begin anew");
    waitpid(c.pid, NULL, 0);
    c = start(PORT, NULL);
    CHECK(says(&c, "code ") && has(ask(AT1), " 200") && !has(ask(AT2), " 200"), "and then serves only this computer");
    CHECK(unlink(DIR "/off") == 0 && says(&c, NULL), "until it is connected again");
    waitpid(c.pid, NULL, 0);
    unsetenv("FD_OFFLINE");
}

int test_host(void);
int test_host(void) {
    signal(SIGPIPE, SIG_IGN);
    setenv("FD_HOST_DIR", DIR "/state", 1);
    setenv("FD_CHAT_TIMEOUT", "20", 1);
    /* the real one lies beside the test, those that pretend beside the copy */
    if (system("rm -rf " DIR " && mkdir -p " DIR " && "
               "for f in fd_test*; do ln \"$f\" " DIR "/fd_host\"${f#fd_test}\"; done && "
               "cat > " DIR "/fd_voice <<'E'\n"
               "#!/bin/sh\n"
               "while read -r a b; do case $a in\n"
               "  lang) l=$b;; engine) e=$b;; wav) w=$b;;\n"
               "  start) echo \"using a test\"; echo \"room 100 1\"\n"
               "    echo \"text heard $(($(wc -c < \"$w\"))) bytes, $l $e \\\"quoted\\\"\";;\n"
               "esac; done\n"
               "E\nchmod +x " DIR "/fd_voice; { printf RIFF; head -c 6040 /dev/zero; } > " DIR "/speech.wav") != 0) return 2;
    fake_gguf(DIR "/chat.gguf", true, 0);
    setvbuf(stdout, NULL, _IOLBF, 0);
    test_code();
    test_serve();
    test_internet();
    test_alone();
    printf(fails ? "%d FAILURES\n" : "ALL PASS\n", fails);
    return fails != 0;
}
