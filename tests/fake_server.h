/* fake_server.h - a model server for the tests: answers one request after the
 * other on a free port, in slices, the way words arrive. */
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef FAKE_LLM
int guard_lost(void); /* guard.c: 0 = nothing; for processes that end by _exit() */

static inline bool served(pid_t p) { /* has it answered everything? Waits 10 s at most. */
    int st;
    for (int i = 0; i < 500; i++) {
        if (waitpid(p, &st, WNOHANG) == p) return true;
        nanosleep(&(struct timespec){ 0, 20000000 }, NULL);
    }
    kill(p, SIGKILL);
    waitpid(p, &st, 0);
    return false;
}

/* A llama-server for fd_llm.c in the folder FAKE_LLM: says where the server of
 * serve() listens, and notes its start in the file log there. A model named
 * "bad" fails. */
static inline void fake_llm(const char *url) {
    char port[16] = "0";
    if (url) snprintf(port, sizeof(port), "%.*s", (int)strcspn(url + 17, "/"), url + 17);
    setenv("FAKE_PORT", port, 1);
    setenv("FD_LLM_DIR", FAKE_LLM, 1);
    if (system("mkdir -p " FAKE_LLM " && : > " FAKE_LLM "/log && cat > " FAKE_LLM "/llama-server <<'E'\n"
               "#!/bin/sh\n"
               "echo \"pid $$ key ${#LLAMA_API_KEY} args $*\" >> " FAKE_LLM "/log\n"
               "case \"$*\" in *bad.gguf*) echo '0.1 I x: fine'; echo '0.2 E load: no such tensor'\n"
               "  echo '0.3 E srv: failed to load model'; exit 1;; esac\n"
               "case $2 in *lib*) echo './llama-server: error while loading shared libraries: libgomp.so.1: no'\n"
               "  exit 127;; esac\n"
               "sleep 0.2\n"
               "echo \"0.4 I srv: listening on http://127.0.0.1:$FAKE_PORT\"\n"
               "exec sleep 60\n"
               "E\nchmod +x " FAKE_LLM "/llama-server") != 0) printf("no fake llama-server\n");
}
#endif

/* A model file as far as the search looks at it. */
static inline void fake_gguf(const char *path, bool chat, long hole) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fputs("GGUF", f);
    fseek(f, hole, SEEK_CUR); /* takes no room on the disk */
    fputs(chat ? "tokenizer.chat_template" : "tokenizer.ggml.model", f);
    fclose(f);
}

/* A body that begins with HTTP/ is the whole response, status and all.
 * hold = after the last answer the line stays open without a word. save = a
 * file for the last request, or NULL. Returns the server's pid. */
static inline pid_t serve(const char *const *body, int n_body, bool hold, const char *save,
                   char *url, size_t cap) {
    struct sockaddr_in a = { .sin_family = AF_INET };
    socklen_t al = sizeof(a);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int l = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(l, (struct sockaddr *)&a, al) != 0 || listen(l, 4) != 0 ||
        getsockname(l, (struct sockaddr *)&a, &al) != 0) return -1;
    snprintf(url, cap, "http://127.0.0.1:%d/v1/messages", ntohs(a.sin_port));
    fflush(stdout);
    const pid_t p = fork();
    if (p != 0) {
        close(l);
        return p;
    }
    for (int k = 0; k < n_body; k++) {
        const size_t max = 8u << 20;
        char *b = (char *)malloc(max);
        size_t n = 0, want = 0;
        const int c = accept(l, NULL, NULL);
        while (b && n < max - 1 && (!want || n < want)) {
            const ssize_t r = read(c, b + n, max - 1 - n);
            if (r <= 0) break;
            b[n += (size_t)r] = '\0';
            const char *end = want ? NULL : strstr(b, "\r\n\r\n");
            for (const char *h = b; end && h < end; h = strstr(h, "\r\n") + 2)
                if (strncasecmp(h, "content-length:", 15) == 0)
                    want = (size_t)(end - b) + 4 + strtoul(h + 15, NULL, 10);
        }
        FILE *f = save ? fopen(save, "wb") : NULL;
        if (f) { fwrite(b, 1, n, f); fclose(f); }
        free(b);
        static const char H[] = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                                "Connection: close\r\n\r\n";
        if (strncmp(body[k], "HTTP/", 5) != 0 && write(c, H, sizeof(H) - 1) < 0) _exit(1);
        for (size_t i = 0, len = strlen(body[k]); i < len; i += 200) {
            if (write(c, body[k] + i, len - i < 200 ? len - i : 200) < 0) _exit(1);
            nanosleep(&(struct timespec){ 0, 20000000 }, NULL);
        }
        if (hold && k == n_body - 1) sleep(30);
        close(c);
    }
    _exit(0);
}
