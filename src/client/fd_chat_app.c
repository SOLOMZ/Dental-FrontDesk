/* fd_chat_app.c - fd_chat CLI: the clinic agent (fd_agent.c) in a plain
 * terminal, one-shot --run for schedulers, and --ops batch files.
 */
#define _POSIX_C_SOURCE 200809L
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fd_agent.h"
#include "fd_domain.h"
#include "fd_llm.h"
#include "fd_net.h"
#include "fd_store.h"
#include "fd_types.h"
#include "fd_vault.h"

static bool chat_confirm(const char *prompt) {
    char ans[16];
    fputs(prompt, stdout);
    fflush(stdout);
    if (!fgets(ans, sizeof(ans), stdin)) {
        clearerr(stdin); /* ^C: no, but the next question may be answered */
        return false;
    }
    /* the rest of a long answer is not the answer to the next question */
    for (int c = strchr(ans, '\n') ? '\n' : 0; c != '\n' && c != EOF;) c = getchar();
    return (ans[0] == 'y' || ans[0] == 'Y');
}

/* The clinic's password, for a backup that the agent wants. */
static bool chat_pass(FdAgent *a) {
    char pw[300] = "";
    bool ok = false;
    while (!ok && fd_vault_secret("The clinic's password makes the backup, Esc does not: ", pw, sizeof(pw)))
        if (!(ok = fd_agent_pass(a, pw))) fputs("That is not the password.\n", stderr);
    fd_wipe(pw, sizeof(pw));
    return ok;
}

/* Try, show the plan, confirm and apply a file of operations. */
static bool chat_run_ops(FdStore *store, const char *json, bool assume_yes) {
    static char out[FCHAT_REPLY_CAP];
    if (!fd_desk_ops(store, json, false, out, sizeof(out))) {
        printf("[ops] %s\n", out);
        return false;
    }
    printf("\nPLAN (tested, not yet applied):\n%s", out);
    if (!assume_yes && !chat_confirm("Apply these changes? [y/N] ")) {
        printf("[ops] cancelled - nothing applied\n");
        return true;
    }
    bool ok = fd_desk_ops(store, json, true, out, sizeof(out));
    printf("%s%s\n", ok ? "" : "[ops] ", out);
    return ok;
}

/* The same from a file. */
static bool ops_from(FdStore *store, const char *path, bool assume_yes) {
    static char text[FCHAT_REPLY_CAP];
    FILE *f = fopen(path, "rb");
    if (!f) { printf("[ops] cannot read '%s'\n", path); return false; }
    text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
    fclose(f);
    return chat_run_ops(store, text, assume_yes);
}

static volatile sig_atomic_t s_stop;
static void on_int(int sig) { (void)sig; s_stop = 1; }

/* Thoughts in grey on stderr, so that --run's stdout holds only the answer. */
typedef struct { FdTokKind last; bool tty, wrote; } Live;

static bool live_on(void *ud, FdTokKind k, const char *text) {
    Live *l = (Live *)ud;
    if (k == FD_TOK_WAIT || !l->tty) return !s_stop;
    int page = 0, all = 0;
    if (k == FD_TOK_TOOL && sscanf(text, "see %d %d", &page, &all) == 2 && page <= all)
        fprintf(stderr, all ? "\r\x1b[90mreading a scan: %d of %d pages\x1b[0m%s" : "\x1b[90mreading a picture\x1b[0m\n", page, all,
                page == all ? "\n" : "");
    if (k == FD_TOK_TOOL) return !s_stop; /* named with its result, below */
    if (k != l->last && l->last != FD_TOK_WAIT) fputs("\x1b[0m\n", stderr);
    if (k != l->last && k == FD_TOK_THINK) fputs("\x1b[90mthinking... ", stderr);
    l->last = k;
    char *b = strdup(text);
    if (!b) return false;
    fd_scrub(b);
    fputs(b, stderr);
    free(b);
    if (k == FD_TOK_TEXT) l->wrote = true;
    fflush(stderr);
    return !s_stop;
}

/* "/folder" and what follows: the folders and files the agent may use. */
static void folder_cmd(FdAgent *a, FdStore *store, const char *arg) {
    FdPlace *const p = a->cfg.place;
    char err[300];
    int n = 0;
    while (*arg == ' ') arg++;
    if (sscanf(arg, "close %d", &n) == 1) {
        if (n < 1 || n > FD_PLACES || !p[n - 1].path[0]) { printf("[folder] there is no number %d\n", n); return; }
        p[n - 1].path[0] = '\0';
        fd_agent_places_save(store, &a->cfg);
    } else if (*arg) {
        const bool ro = strncmp(arg, "ro ", 3) == 0;
        if (!fd_work_add(p, arg + (ro ? 3 : 0), !ro, err, sizeof(err))) {
            printf("[folder] %s\n", err);
            return;
        }
        fd_agent_places_save(store, &a->cfg);
    }
    for (int i = n = 0; i < FD_PLACES; i++)
        if (p[i].path[0]) n += printf("  %d  %s (%s)\n", i + 1, p[i].path, p[i].save ? "read and save" : "read only");
    if (!n) printf("no folder is open to the agent. /folder PATH opens one, /folder ro PATH only to read\n");
}

/* One user turn: loops until the agent is done. The plan prompt reads
 * stdin, so with no terminal behind it (cron) it declines. ^C stops it. */
static bool run_turn(FdAgent *a, const char *text) {
    static char resp[FCHAT_REPLY_CAP];
    char err[512];
    Live l = { FD_TOK_WAIT, isatty(STDERR_FILENO) && isatty(STDOUT_FILENO), false };
    s_stop = 0;
    struct sigaction sa = { .sa_handler = on_int }; /* interrupts a prompt too */
    sigaction(SIGINT, &sa, NULL);
    fd_agent_user(a, text);
    while (a->state != FD_AGENT_IDLE) {
        if (a->state == FD_AGENT_CONFIRM) {
            printf("\nPLAN (tested, not yet applied):\n%s", a->plan);
            fd_agent_confirm(a, a->pass ? chat_pass(a) : chat_confirm("Apply these changes? [y/N] "));
            continue;
        }
        if (a->state == FD_AGENT_SPLIT) {
            if (l.tty && a->n_tasks) fprintf(stderr, "\x1b[90m%d helpers look it up, %d at a time\x1b[0m\n",
                               a->n_tasks, fd_agent_lanes(a));
            fd_agent_split(a, live_on, &l);
            fd_agent_joined(a);
            continue;
        }
        const char *req = fd_agent_request(a);
        if (!req) break;
        if (l.tty && a->fold) fputs("\x1b[90msumming up the conversation to make room\x1b[0m\n", stderr);
        l.wrote = false;
        if (l.tty && fd_llm_is(&a->cfg.llm) && fd_llm_state(NULL, 0) != FD_LLM_READY)
            fputs("\x1b[90mloading the model ...\x1b[0m\n", stderr);
        if (!fd_agent_cached(a, resp, sizeof(resp)) &&
            fd_chat_llm_complete(&a->cfg.llm, req, live_on, &l, resp,
                                 sizeof(resp), err, sizeof(err)) != FD_OK) {
            fd_agent_fail(a, err);
        } else {
            fd_agent_feed(a, resp);
        }
        if (l.last != FD_TOK_WAIT) fputs("\x1b[0m\n", stderr);
        l.last = FD_TOK_WAIT;
        if (l.tty) fprintf(stderr, "\x1b[36m%s\x1b[0m", a->did);
        a->did[0] = '\0';
    }
    if (l.tty && a->did[0]) fprintf(stderr, "\x1b[36m%s\x1b[0m", a->did);
    signal(SIGINT, SIG_DFL);
    if (a->failed || !l.wrote) printf("%s%s\n", a->failed ? "[error] " : "", a->reply);
    fflush(stdout);
    return !a->failed;
}

static const char *where(const FdChatLlm *l) {
    return fd_llm_is(l) ? "built-in" : l->url;
}

static void print_usage(const FdAgent *a) {
    fprintf(stderr, "[tokens] in %lld  cached %lld  cache-write %lld  out %lld"
            "  replayed %d  $%.4f\n", a->tok_in, a->tok_cached, a->tok_written,
            a->tok_out, a->replays, a->usd);
}

static const char HELP[] =
    "fd_chat - the clinic agent in a terminal\n"
    "  --db PATH        clinic database (default frontdesk.db)\n"
    "  --model SPEC     built-in (FrontDesk runs the model itself), built-in:FILE.gguf,\n"
    "                   lmstudio|ollama|llama.cpp|vllm|openai|claude, \"preset:model\", or raw URL;\n"
    "                   host:CODE or host:CODE@ADDRESS = the models of another computer that runs fd_host\n"
    "  --key KEY        API key; other users of this computer can see it, so prefer the environment:\n"
    "                   ANTHROPIC_API_KEY, OPENAI_API_KEY or FD_CHAT_KEY\n"
    "  --run TASK       do one task and exit, e.g. --run /morning (for cron or Task Scheduler)\n"
    "  --auto           autopilot: apply routine changes unasked; money, deletes and\n"
    "                   attestations still ask, and are declined when nobody can answer\n"
    "  --ops FILE       apply ops JSON from a file (dry-run plan -> confirm)\n"
    "  --yes            apply every change without asking, money and deletes too\n"
    "  --timeout N      give up after N seconds of silence (default 300; env FD_CHAT_TIMEOUT);\n"
    "                   raise it if a local model is still loading\n"
    "Interactive commands: /help lists them\n";

static const char COMMANDS[] =
    "ask for anything in plain words, or:\n"
    "  /auto              ask before every change / only money and deletes / never\n"
    "  /think             thoughts on/off\n"
    "  @PATH              in a message: lets the agent read and change this file or folder until /reset\n"
    "  /folder PATH       opens a folder or file to it for good (/folder ro PATH: only to read;\n"
    "                     /folder: which are open; /folder close 1)\n"
    "  /reset             new conversation\n"
    "  /compact           make the conversation shorter\n"
    "  /history           earlier conversations; /history delete 12, /history delete all\n"
    "  /resume            go on with the last one, /resume 12 with number 12\n"
    "  /memory            what it remembers for good (say: remember that ...); /forget 3\n"
    "  /cost              tokens and dollars so far\n"
    "  /offline, /online  disconnect: nothing leaves this computer, in any FrontDesk program; and back\n"
    "  /outside           what an AI elsewhere gets: names and visit times only / all it asks for\n"
    "  /tls               connections: quantum-safe only / ordinary ones too\n"
    "  /models            list provider presets\n"
    "  /model SPEC        switch provider (default built-in)\n"
    "  /key KEY           set session API key (empty clears)\n"
    "  /db                show current data snapshot\n"
    "  /ops FILE          apply an ops JSON file (plan -> confirm)\n"
    "  /quit              exit\n";

/* What follows a command, "" = nothing; NULL: the line is not that command. */
static const char *after(const char *line, const char *cmd) {
    const size_t n = strlen(cmd);
    return strncmp(line, cmd, n) != 0 || (line[n] && line[n] != ' ') ? NULL : line + n + strspn(line + n, " ");
}

static void model_cmd(FdAgent *a, FdStore *store, const char *spec) {
    FdAgentCfg to = a->cfg;
    FdChatLlm *llm = &to.llm, next;
    if (!*spec) {
        printf("current: %s (%s, model %s)\n", where(llm), llm->anthropic ? "anthropic" : "openai-shape", llm->model);
        return;
    }
    if (fd_chat_llm_resolve(spec, &next) != FD_OK) { printf("[model] bad spec '%s'\n", spec); return; }
    next.timeout_s = llm->timeout_s; /* resolve() zeroed these */
    next.ctx = llm->ctx;
    next.cpu = llm->cpu;
    if (!next.file[0] && strchr(spec, ':') == NULL) {
        snprintf(next.file, sizeof(next.file), "%s", llm->file);
        if (fd_llm_is(&next)) fd_llm_name(&next);
    }
    if (!fd_llm_is(&next)) fd_llm_stop();
    if (strcmp(next.url, llm->url) == 0) snprintf(next.api_key, sizeof(next.api_key), "%s", llm->api_key);
    else { /* another place: another key, and no rights taken along */
        fd_chat_env_key(&next);
        to.outside_all = false;
    }
    *llm = next;
    const int not = fd_agent_switch(a, &to);
    fd_agent_cfg_save(store, &a->cfg);
    printf("[model] now: %s (%s), saved; %s\n", where(llm), llm->model, a->msgs.n ? "the conversation goes on" : "a new conversation");
    if (not) printf("%d earlier questions are not for this AI: it is not told of them\n", not);
}

static void key_cmd(FdChatLlm *llm, const char *key) {
    bool bad = strlen(key) >= sizeof(llm->api_key);
    for (const char *p = key; *p; p++) bad = bad || (unsigned char)*p < 0x20u;
    if (bad) { printf("[key] invalid (no control chars, <=255)\n"); return; }
    snprintf(llm->api_key, sizeof(llm->api_key), "%s", key);
    printf(*key ? "[key] set for this session (not saved)\n" : "[key] cleared\n");
}

/* A line that begins with /: true if it was one of our commands and is done. */
static bool command(FdAgent *a, FdStore *store, const char *line) {
    const char *arg;
    FdAgentCfg *c = &a->cfg;
    #define IS(cmd) ((arg = after(line, cmd)) != NULL)
    if (IS("/help")) {
        const char *d, *name;
        for (size_t i = 0; (name = fd_agent_routine(store, i, &d)) != NULL; i++) printf("  %-18s %s\n", name, d);
        fputs(COMMANDS, stdout);
    } else if (IS("/auto")) {
        c->autopilot = (c->autopilot + 1) % 3;
        printf("[auto] %s\n", c->autopilot == FD_AUTO_ALL ? "NEVER asks: money and deletes are applied at once too"
               : c->autopilot ? "asks only for money, deletes, attestations" : "asks before every change");
    } else if (IS("/think")) {
        c->think = fd_agent_thinks(c) ? FD_THINK_OFF : FD_THINK_ON;
        printf("[think] %s\n", c->think ? "shown" : "off (local models answer at once)");
    } else if (IS("/offline") || IS("/online")) {
        const bool off = line[2] == 'f', ok = fd_offline_set(off);
        (void)fd_audit_append(store, "DESK", off ? "NET_DISCONNECTED" : "NET_CONNECTED", "");
        printf("[net] %s%s\n", fd_offline() ? "disconnected: nothing leaves this computer" : "connected",
               ok ? "" : off ? ", but only here: the file for the others could not be written"
                             : ": the file that says so could not be deleted");
    } else if (IS("/tls")) {
        c->any_tls = !c->any_tls;
        fd_agent_cfg_save(store, c);
        printf("[tls] %s\n", c->any_tls ? "ordinary connections will do as well" : "only quantum-safe connections");
    } else if (IS("/outside")) {
        if (fd_chat_llm_is_local(&c->llm)) { printf("[outside] this model is the clinic's own: nothing goes out\n"); return true; }
        FdAgentCfg to = *c;
        to.outside_all = !to.outside_all;
        const int not = fd_agent_switch(a, &to); /* what was said under the other rule may not be for this one */
        fd_agent_cfg_save(store, c);
        if (not) printf("%d earlier questions are not for this AI: it is not told of them\n", not);
        printf("[outside] %s\n", c->outside_all ? "it gets ALL it asks for: only with a signed HIPAA agreement (BAA)"
               : "it gets only names and visit times, and what you type");
    } else if (IS("/reset")) fd_agent_reset(a);
    else if (IS("/cost")) print_usage(a);
    else if (IS("/folder")) folder_cmd(a, store, arg);
    else if (IS("/models")) {
        char list[256];
        fd_chat_preset_list(list, sizeof(list));
        printf("presets: %s\n", list);
    } else if (IS("/model")) model_cmd(a, store, arg);
    else if (IS("/key")) key_cmd(&c->llm, arg);
    else if (IS("/db")) {
        static char snap[FCHAT_SNAP_CAP + 8192];
        if (fd_chat_build_snapshot(store, snap, sizeof(snap)) == FD_OK) fputs(snap, stdout);
    } else if (IS("/ops")) {
        if (*arg) (void)ops_from(store, arg, false);
        else printf("[ops] usage: /ops FILE.json\n");
    } else return false;
    #undef IS
    return true;
}

static void talk(FdAgent *a, FdStore *store) {
    static char line[FCHAT_MSG_CAP];
    setvbuf(stdin, NULL, _IONBF, 0); /* else a second line is where poll() does not see it */
    for (;;) {
        fputs("> ", stdout);
        fflush(stdout);
        /* not in fgets: it holds a lock that lets no other thread start a program (Cygwin) */
        (void)poll(&(struct pollfd){ STDIN_FILENO, POLLIN, 0 }, 1, -1);
        if (!fgets(line, sizeof(line), stdin)) return;
        line[strcspn(line, "\r\n")] = '\0';
        if (strcmp(line, "/quit") == 0 || strcmp(line, "/exit") == 0 || strcmp(line, "/q") == 0) return;
        if (!line[0] || command(a, store, line)) continue;
        const bool ok = run_turn(a, line);
        fd_agent_keep(a);
        if (ok && fd_llm_is(&a->cfg.llm)) fd_llm_ahead(fd_agent_warm(a));
    }
}

/* With the clinic open: a file of operations, one task, or a talk. Returns the exit code. */
static int run(FdStore *store, const char *db, const char *model, const char *key, const char *ops, const char *task,
               bool autopilot, bool yes, long timeout_s) {
    FdAgentCfg cfg;
    FdChatLlm probe;
    if (model && fd_chat_llm_resolve(model, &probe) != FD_OK) {
        fprintf(stderr, "fd_chat: bad model spec '%s' (try /models for presets)\n", model);
        return 2;
    }
    if (ops) { /* no model has a part in it */
        if (access(ops, R_OK) == 0) return ops_from(store, ops, yes) ? 0 : 1;
        fprintf(stderr, "fd_chat: cannot read '%s'\n", ops);
        return 2;
    }
    fd_agent_cfg_load(store, model, &cfg);
    if (cfg.share) { /* the front desk serves that model to others; here it is only ours */
        snprintf(cfg.llm.url, sizeof(cfg.llm.url), "%s", FD_LLM_URL);
        fd_llm_name(&cfg.llm);
        cfg.share = 0;
    }
    if (key) snprintf(cfg.llm.api_key, sizeof(cfg.llm.api_key), "%s", key);
    if (timeout_s > 0) cfg.llm.timeout_s = timeout_s;
    if (task) cfg.autopilot = FD_AUTO_OFF; /* unattended: only when asked for */
    if (autopilot) cfg.autopilot = FD_AUTO_ROUTINE;
    if (yes) cfg.autopilot = FD_AUTO_ALL;

    signal(SIGPIPE, SIG_IGN); /* dead curl child surfaces as EPIPE */
    static FdAgent agent;
    fd_agent_init(&agent, store, &cfg);
    const FdChatLlm *llm = &agent.cfg.llm;
    if (!fd_chat_llm_is_local(llm) && !llm->api_key[0]) {
        fprintf(stderr, "[fd_chat] %.60s needs an API key: set %s\n", llm->url,
                llm->anthropic ? "ANTHROPIC_API_KEY" : "OPENAI_API_KEY");
        if (task) return 2;
    }
    if (fd_llm_is(llm)) fd_llm_start(llm, fd_agent_warm(&agent)); /* while the question is typed */
    bool ok = true;
    if (task) ok = run_turn(&agent, task);
    else {
        printf("[fd_chat] db=%s  model=%s (%s)%s\n[fd_chat] /help for commands and routines.\n", db, where(llm), llm->model,
               llm->api_key[0] ? "  [key set]" : "  [no key]");
        talk(&agent, store);
    }
    fd_llm_stop();
    print_usage(&agent);
    fd_agent_free(&agent);
    if (!task) printf("bye\n");
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    const char *db = "frontdesk.db", *model = NULL, *key = NULL, *ops = NULL, *task = NULL, *wait = NULL;
    bool yes = false, autopilot = false;
    const struct { const char *name, **value; } WITH[] = { { "--db", &db }, { "--model", &model }, { "--key", &key },
        { "--ops", &ops }, { "--run", &task }, { "--timeout", &wait } };
    for (int i = 1; i < argc; i++) {
        size_t k = 0;
        while (k < sizeof(WITH) / sizeof(WITH[0]) && strcmp(argv[i], WITH[k].name) != 0) k++;
        if (k < sizeof(WITH) / sizeof(WITH[0]) && i + 1 < argc) *WITH[k].value = argv[++i];
        else if (strcmp(argv[i], "--auto") == 0) autopilot = true;
        else if (strcmp(argv[i], "--yes") == 0) yes = true;
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) { fputs(HELP, stdout); return 0; }
        else {
            fprintf(stderr, "fd_chat: unknown argument '%s'\n", argv[i]);
            return 2;
        }
    }
    FdStore *store = fd_store_sqlite_open(db);
    if (!store) {
        fprintf(stderr, "fd_chat: cannot open store '%s'\n", db);
        return 2;
    }
    fd_offline_at(db);
    const int rc = run(store, db, model, key, ops, task, autopilot, yes, wait ? strtol(wait, NULL, 10) : 0);
    fd_store_close(store);
    return rc;
}
