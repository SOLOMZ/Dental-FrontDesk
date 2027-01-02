/* The agent's tab (F7): the talk, answers that stream in, the approval of a change.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ----------------------- LLM agent tab (F7) --------------------------
 * Chat front end of fd_agent: reads run at once, writes show up as a plan
 * to accept or deny (which changes ask is a setting). */

/* The end of a text, in at most n bytes and from the start of a character. */
static const char *text_tail(const char *t, size_t n) {
    const size_t len = strlen(t);
    if (len <= n) return t;
    for (t += len - n; ((unsigned char)*t & 0xC0) == 0x80;) t++;
    return t;
}

/* The newest n bytes or fewer, from the start of a line where there is one. */
static const char *text_newest(const char *t, size_t n) {
    const char *s = text_tail(t, n), *nl = s > t ? strchr(s, '\n') : NULL;
    return nl && nl[1] ? nl + 1 : s;
}

static void chat_clear(void) {
    while (g_data.msg_count) free(g_data.msgs[--g_data.msg_count].content);
}

/* who: \1 the person, \2 the agent, \3 its thoughts and lookups. */
static void chat_push_msg(char who, const char *text) {
    char *own = strdup(text_newest(text, LIVE_MAX));
    if (!own) return;
    if (g_data.msg_count >= CHAT_MAX_MSGS) {
        free(g_data.msgs[0].content);
        memmove(&g_data.msgs[0], &g_data.msgs[1], (CHAT_MAX_MSGS - 1) * sizeof(g_data.msgs[0]));
        g_data.msg_count = CHAT_MAX_MSGS - 1;
    }
    g_data.msgs[g_data.msg_count].who = who;
    g_data.msgs[g_data.msg_count++].content = own;
    if (who == '\1') g_data.chat_scroll = 0; /* the latest; else what is being read stays */
}

static void set_mood(FdAsciiMood m, int64_t ms) {
    g_mood = m;
    g_mood_until = ms ? fd_now_ms() + ms : 0;
}

static void live_wake(void) {
    const char b = 1;
    if (g_wake[1] >= 0 && write(g_wake[1], &b, 1) < 0) {} /* full: it is awake */
}

static int64_t g_plan_ms; /* since when the plan is on the screen */
static char    g_next[FCHAT_MSG_CAP]; /* written while the agent works: see chat_send */

/* On the worker thread, for every word. */
static bool chat_on(void *ud, FdTokKind k, const char *t) {
    static int64_t woke;
    static bool news;
    const int64_t now = fd_now_ms();
    (void)ud;
    if (k != FD_TOK_WAIT) {
        pthread_mutex_lock(&g_live_mx);
        FdStr *to = k == FD_TOK_THINK ? &g_live_think : &g_live_text;
        if (k == FD_TOK_TOOL) snprintf(g_live_tool, sizeof(g_live_tool), "%s", t);
        else {
            if (to->n > LIVE_MAX) { /* the newest half stays */
                const char *tail = text_newest(to->p, LIVE_MAX / 2);
                to->n = strlen(tail);
                memmove(to->p, tail, to->n + 1);
            }
            str_add(to, t);
        }
        if (k != FD_TOK_THINK && !g_think_ms) g_think_ms = now - g_chat_t0;
        pthread_mutex_unlock(&g_live_mx);
        news = true;
    }
    if (news && now - woke >= 33) {
        news = false;
        woke = now;
        live_wake();
    }
    return !atomic_load(&g_chat_stop);
}

/* Moves what was written live, and what the tools then did, to the trace. */
static void trace_step(void) {
    char b[64];
    if (g_live_think.n) {
        const int64_t ms = g_think_ms ? g_think_ms : fd_now_ms() - g_chat_t0;
        snprintf(b, sizeof(b), T("Thought for %lld s\n"), (long long)((ms + 500) / 1000));
        str_add(&g_trace, b);
        str_addn(&g_trace, g_live_think.p, g_live_think.n);
        str_add(&g_trace, "\n");
    }
    if (g_live_text.n && (g_agent.state != FD_AGENT_IDLE || g_agent.failed)) {
        str_addn(&g_trace, g_live_text.p, g_live_text.n);
        str_add(&g_trace, "\n");
    }
    for (char *p = g_agent.did; *p;) {
        const size_t n = strcspn(p, "\n");
        str_add(&g_trace, "● ");
        str_addn(&g_trace, p, n);
        str_add(&g_trace, "\n");
        p += n + (p[n] == '\n');
    }
    g_agent.did[0] = g_live_tool[0] = '\0';
    g_live_think.n = g_live_text.n = 0;
    g_think_ms = 0;
}

static void *chat_thread_fn(void *arg) {
    (void)arg;
    g_chat_err[0] = '\0';
    if (g_agent.state == FD_AGENT_SPLIT) {
        fd_agent_split(&g_agent, chat_on, NULL);
    } else if (fd_chat_llm_complete(&g_agent.cfg.llm, g_agent.body.p, chat_on, NULL, g_chat_resp,
                                    sizeof(g_chat_resp), g_chat_err, sizeof(g_chat_err)) != FD_OK &&
        g_chat_err[0] == '\0') {
        snprintf(g_chat_err, sizeof(g_chat_err), "model request failed");
    }
    atomic_store(&g_chat_done, true);
    live_wake();
    return NULL;
}

/* The line is open for writing: what is typed there is text, never a shortcut.
 * Only a plan closes it, for its Y and N, unless something is written there. */
static void chat_open(void) {
    g_data.chat_edit = g_agent.state != FD_AGENT_CONFIRM || g_data.chat_input[0];
    g_plan_ms = fd_now_ms();
}

static void chat_submit(TuiApp *app, const char *text);

static struct {         /* the automated task under way, see auto.c */
    FdAuto    t;        /* auto_id 0 = none */
    int64_t   until;    /* when its time is over, 0 = it waits for a person */
    bool      late;     /* and was */
    bool      second;   /* the model of the settings did not answer: this is another one, */
    FdChatLlm was;      /* and that was the first */
} g_auto;
static bool auto_over(TuiApp *app, bool stopped);

/* Drive the agent until it needs the network, a person, or is done. */
static void chat_pump(TuiApp *app) {
    if (g_next[0] && fd_agent_add(&g_agent, g_next)) {
        chat_push_msg('\1', g_next);
        g_next[0] = '\0';
    }
    while (g_agent.state == FD_AGENT_NEED_LLM || g_agent.state == FD_AGENT_SPLIT) {
        const bool ask = g_agent.state == FD_AGENT_NEED_LLM;
        if (ask && !fd_agent_request(&g_agent)) break;
        if (ask && fd_agent_cached(&g_agent, g_chat_resp, sizeof(g_chat_resp))) {
            fd_agent_feed(&g_agent, g_chat_resp);
            trace_step();
            continue;
        }
        atomic_store(&g_chat_done, false);
        atomic_store(&g_chat_stop, false);
        g_chat_t0 = fd_now_ms();
        if (pthread_create(&g_chat_thread, NULL, chat_thread_fn, NULL) != 0) {
            fd_agent_fail(&g_agent, "cannot start the network thread");
            break;
        }
        pthread_detach(g_chat_thread);
        g_chat_busy = true;
        set_mood(g_agent.steps > 1 ? FD_MOOD_WORK : FD_MOOD_THINK, 0);
        break;
    }
    chat_open();
    if (g_agent.state == FD_AGENT_CONFIRM) {
        set_mood(FD_MOOD_ALERT, 0);
        g_data.chat_scroll = 0;
        if (app->active_view != VIEW_CHAT) toast(app, "The agent asks for your OK: press C");
    } else if (g_agent.state == FD_AGENT_IDLE) {
        static char m[sizeof(g_agent.reply) + 100];
        char b[1024];
        snprintf(m, sizeof(m), "%s%s", g_agent.failed ? T("[error] ") : "",
                 !g_agent.reply[0] ? T("(done)") : g_agent.failed
                 ? fd_say(g_agent.reply, b, sizeof(b)) : g_agent.reply);
        if (g_trace.n) chat_push_msg('\3', g_trace.p);
        g_trace.n = 0;
        const bool stopped = g_agent.failed && atomic_load(&g_chat_stop);
        chat_push_msg('\2', stopped ? T("Stopped.") : m);
        atomic_store(&g_chat_stop, false);
        set_mood(g_agent.failed ? FD_MOOD_ALERT : g_agent.wrote ? FD_MOOD_HAPPY : FD_MOOD_TALK, 5000);
        if (!auto_over(app, stopped)) fd_agent_keep(&g_agent); /* /resume goes back to what a person talked about */
        if (fd_llm_is(&g_agent.cfg.llm) && !g_agent.failed && !g_next[0]) fd_llm_ahead(fd_agent_warm(&g_agent));
    }
    if (g_agent.wrote) tui_refresh(app);
    app->dirty = true;
    if (g_next[0] && g_agent.state == FD_AGENT_IDLE) { /* now it is the next question */
        char next[sizeof(g_next)];
        memcpy(next, g_next, sizeof(next));
        g_next[0] = '\0';
        if (!g_agent.failed) chat_submit(app, next);
        else if (!g_data.chat_input[0]) snprintf(g_data.chat_input, sizeof(g_data.chat_input), "%s", next);
    }
}

static void voice_say(const char *cmd, const char *val);

/* ---- the built-in model, see fd_llm.h ----
 * A graphics card of the usual size holds the model for speech or the one for
 * the agent, not both. So a dictation takes the agent's out, and as soon as the
 * words are in the agent's line they change places again: it loads, and reads
 * its instructions, while the person still looks over what was understood.
 * After words for a form speech stays: the next field may be spoken too. */

/* Do both fit side by side? Known after the first dictation. */
static bool both_fit(void) {
    const long need = fd_llm_need();
    return need && g_voice.room && (g_voice.room >= need || (g_voice.card && g_agent.cfg.llm.cpu));
}

/* ---- another computer's models, or ours for others too: fd_host.h ---- */

static struct {             /* our own fd_host, a child */
    pid_t  pid;             /* 0 = not running */
    int    to, from;
    char   line[700];
    size_t n;
    char   code[40], at[64], outside[80];
} g_share = { .to = -1, .from = -1 };

static atomic_int g_warming;    /* requests under way that only prepare a model */
static atomic_bool g_quit;
static bool g_warmed;           /* that computer has read our instructions */

typedef struct { FdChatLlm l; char *body; } Warm;

static bool warm_on(void *ud, FdTokKind k, const char *t) {
    (void)ud; (void)k; (void)t;
    return !atomic_load(&g_quit);
}

/* Finds the other computer; it loads its model and reads our instructions. */
static void *warm_thread(void *arg) {
    Warm *w = (Warm *)arg;
    char *out = (char *)malloc(1u << 16), err[400];
    if (out) (void)fd_chat_llm_complete(&w->l, w->body, warm_on, NULL, out, 1u << 16, err, sizeof(err));
    free(out);
    free(w->body);
    free(w);
    atomic_fetch_sub(&g_warming, 1);
    live_wake();
    return NULL;
}

static void host_warm(void) {
    if (g_warmed || g_chat_busy || atomic_load(&g_warming)) return;
    Warm *w = (Warm *)malloc(sizeof(*w));
    pthread_t t;
    if (!w) return;
    w->l = g_agent.cfg.llm;
    w->body = fd_agent_warm(&g_agent);
    atomic_fetch_add(&g_warming, 1);
    if (w->body && pthread_create(&t, NULL, warm_thread, w) == 0) {
        pthread_detach(t);
        g_warmed = true;
        return;
    }
    atomic_fetch_sub(&g_warming, 1);
    free(w->body);
    free(w);
}

static void share_line(const char *l) {
    const char *v = strchr(l, ' ');
    const size_t n = v ? (size_t)(v - l) : strlen(l);
    v = v ? v + 1 : "";
    if (n == 4 && strncmp(l, "code", 4) == 0) snprintf(g_share.code, sizeof(g_share.code), "%.39s", v);
    else if (n == 2 && strncmp(l, "at", 2) == 0) snprintf(g_share.at, sizeof(g_share.at), "%.63s", v);
    else if (n == 7 && strncmp(l, "outside", 7) == 0)
        snprintf(g_share.outside, sizeof(g_share.outside), "%.79s", v);
    else if ((n == 4 && strncmp(l, "note", 4) == 0) || (n == 3 && strncmp(l, "err", 3) == 0))
        toast(&g_app, v);
    g_app.dirty = true;
}

/* What it says; waits ms for the first words. False when it has ended. */
static bool share_read(int ms) {
    while (g_share.from >= 0) {
        struct pollfd p = { g_share.from, POLLIN, 0 };
        if (poll(&p, 1, ms) <= 0) return true;
        const size_t n = g_share.n < sizeof(g_share.line) - 1 ? g_share.n : 0;
        const ssize_t r = read(g_share.from, g_share.line + n, sizeof(g_share.line) - 1 - n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        g_share.n = n + (size_t)r;
        for (char *nl; (nl = memchr(g_share.line, '\n', g_share.n)) != NULL;) {
            const size_t used = (size_t)(nl - g_share.line) + 1;
            *nl = '\0';
            share_line(g_share.line);
            memmove(g_share.line, g_share.line + used, g_share.n -= used);
        }
        if (g_share.code[0]) ms = 0;
    }
    return false;
}

static void share_stop(void) {
    if (g_share.to >= 0) close(g_share.to); /* it ends when its input does */
    if (g_share.from >= 0) close(g_share.from);
    g_share.to = g_share.from = -1;
    for (int i = 0; g_share.pid > 0 && waitpid(g_share.pid, NULL, WNOHANG) == 0; i++) {
        if (i >= 150) kill(g_share.pid, SIGKILL); /* its port has to be free again */
        usleep(20000);
    }
    g_share.pid = 0;
    g_share.n = 0;
}

/* Starts fd_host with the settings; the agent becomes its first client. */
static void share_start(void) {
    const FdAgentCfg *c = &g_agent.cfg;
    const char *port = getenv("FD_HOST_PORT"); /* for the tests */
    char ctx[16];
    share_stop();
    g_share.code[0] = g_share.at[0] = g_share.outside[0] = '\0';
    if (!port || !atoi(port)) port = "8788";
    snprintf(ctx, sizeof(ctx), "%d", c->llm.ctx);
    const char *av[24] = { "fd_host", "--child", "--port", port, "--ctx", ctx };
    size_t n = 6;
    if (c->llm.file[0]) { av[n++] = "--model"; av[n++] = c->llm.file; }
    if (c->voice.file[0]) { av[n++] = "--voice"; av[n++] = c->voice.file; }
    if (c->llm.opt[FD_OPT_GPU][0]) { av[n++] = "--gpu-layers"; av[n++] = c->llm.opt[FD_OPT_GPU]; }
    if (c->llm.opt[FD_OPT_THREADS][0]) { av[n++] = "--threads"; av[n++] = c->llm.opt[FD_OPT_THREADS]; }
    if (c->llm.cpu) av[n++] = "--cpu";
    if (c->share == 2) av[n++] = "--internet";
    g_share.pid = fd_helper(av, &g_share.to, &g_share.from);
    if (!g_share.pid) return;
    /* It knows its code at once. When it ends right after that, another one
     * runs already, with the same code. A new program is first scanned by
     * Windows, for seconds: hence the long wait, which the code cuts short. */
    if (!share_read(20000)) share_stop();
    if (g_share.code[0]) snprintf(g_agent.cfg.llm.host, sizeof(g_agent.cfg.llm.host),
                                  "%s@127.0.0.1:%s", g_share.code, port);
    else if (fd_now_ms() > g_app.toast_expires_ms)
        toast(&g_app, "Sharing needs the program fd_host beside this one");
}

/* Loads the agent's model if it is not there, once speech has made room. */
static void llm_preload(void) {
    if (g_preload && fd_host_is(&g_agent.cfg.llm)) host_warm();
    if (!g_preload || !fd_llm_is(&g_agent.cfg.llm)) return;
    if (g_voice.pid && !both_fit()) {
        if (g_voice.state == V_OFF && g_voice.to >= 0) { /* it ends; voice_pump goes on */
            close(g_voice.to);
            g_voice.to = -1;
        }
        return;
    }
    const FdLlmState s = fd_llm_state(NULL, 0);
    fd_llm_start(&g_agent.cfg.llm, g_chat_busy || s == FD_LLM_READY ? NULL : fd_agent_warm(&g_agent));
}

/* Every tick: what has changed with it. */
static void llm_tick(TuiApp *app) {
    static FdLlmState was;
    char why[300];
    const FdLlmState s = fd_llm_state(why, sizeof(why));
    if (g_voice.held && s != FD_LLM_STOPPING) {
        voice_say("go", "");
        g_voice.held = false;
    }
    if (g_share.pid && !share_read(0)) {
        share_stop();
        toast(app, "Sharing has stopped: open the settings (O) and save them again");
    }
    static FdHostState hwas;
    FdHost h;
    const FdHostState hs = fd_host_state(&h, why, sizeof(why));
    if (hs != hwas) {
        hwas = hs;
        app->dirty = true;
        if (hs == FD_HOST_LOST) g_warmed = false; /* the next time the tab is opened */
        if (hs == FD_HOST_LOST && !g_chat_busy) toast(app, why);
        if (hs == FD_HOST_FOUND && !g_agent.cfg.share) {
            char b[200];
            snprintf(b, sizeof(b), T("Connected to %.60s"), h.name);
            toast(app, b);
        }
    }
    if (s == was) return;
    was = s;
    app->dirty = true;
    if (s == FD_LLM_FAILED && !g_chat_busy) toast(app, fd_llm_state(why, sizeof(why)) == s ? why : "");
}

static const char *llm_state_text(void) {
    switch (fd_llm_state(NULL, 0)) {
        case FD_LLM_LOADING:  return T("loading ...");
        case FD_LLM_READY:    return T("loaded");
        case FD_LLM_STOPPING: return T("making room for speech");
        case FD_LLM_FAILED:   return T("could not be loaded");
        case FD_LLM_OFF:
        default:              return T("not loaded");
    }
}

static const char *host_state_text(void) {
    static char b[200];
    FdHost h;
    switch (fd_host_state(&h, NULL, 0)) {
        case FD_HOST_LOOKING: return T("looking for it ...");
        case FD_HOST_FOUND:
            snprintf(b, sizeof(b), "%.40s: %.50s", h.name, h.model);
            return b;
        case FD_HOST_LOST:    return T("it does not answer");
        case FD_HOST_OFF:
        default:              return T("not connected yet");
    }
}

static void chat_config_open(TuiApp *app) {
    if (g_chat_busy || g_auto.second) { toast(app, "agent is working - try again shortly"); return; }
    g_cf = g_agent.cfg;
    if (g_cf.share && /* there it is our own: show the one of the other computer */
        !fd_setting_get(g_data.store, "llm_host", g_cf.llm.host, sizeof(g_cf.llm.host)))
        g_cf.llm.host[0] = '\0';
    g_cf_field = 0;
    g_cf_fresh = true;
    g_cf_models = -1;
    app->active_modal = MODAL_LLM_CONFIG;
    app->dirty = true;
}

static void chat_fresh(void) {
    fd_agent_reset(&g_agent);
    chat_clear();
    g_trace.n = 0;
    g_next[0] = '\0';
    set_mood(FD_MOOD_IDLE, 0);
    chat_open();
}

static void chat_submit(TuiApp *app, const char *text) {
    if (g_chat_busy) { toast(app, "agent is still working"); return; }
    if (text[0] == '\0') return;
    if (strcmp(text, "/config") == 0) { chat_config_open(app); return; }
    if (strcmp(text, "/reset") == 0) {
        chat_fresh();
        toast(app, "new conversation");
        return;
    }
    if (!fd_chat_llm_is_local(&g_agent.cfg.llm) && !g_agent.cfg.llm.api_key[0]) {
        chat_config_open(app);
        g_cf_field = CF_KEY;
        toast(app, "this provider needs an API key");
        return;
    }
    chat_push_msg('\1', text);
    fd_agent_user(&g_agent, text);
    if (strncmp(text, "/resume", 7) == 0 && !g_agent.failed && g_agent.state == FD_AGENT_IDLE && g_agent.talk.n) { /* all of it back on the screen */
        chat_clear();
        fd_agent_tell(&g_agent, chat_push_msg);
        if (g_agent.did[0]) toast(app, g_agent.did);
        chat_open();
        app->dirty = true;
        return;
    }
    chat_pump(app);
}

static void chat_send(TuiApp *app) {
    if (g_chat_busy) { /* it goes along with the next step, or follows the answer */
        size_t n = strlen(g_next);
        if (!g_data.chat_input[0]) return;
        if (!fd_chat_sbadd(g_next, sizeof(g_next), &n, "%s%s", n ? "\n" : "", g_data.chat_input)) {
            toast(app, "agent is still working");
            return;
        }
        g_data.chat_input[0] = '\0';
        return;
    }
    char user[sizeof(g_data.chat_input)];
    snprintf(user, sizeof(user), "%s", g_data.chat_input);
    g_data.chat_input[0] = '\0';
    const char *task = user[0] == '/' && user[1] >= '1' && user[1] <= '9' && !user[2]
                       ? fd_agent_routine(g_data.store, (size_t)(user[1] - '1'), NULL) : NULL;
    chat_submit(app, task ? task : user);
}

/* Called every poll tick: harvest a finished request. Never blocks. */
static void tui_poll_chat(TuiApp *app) {
    if (g_mood_until && fd_now_ms() > g_mood_until) set_mood(FD_MOOD_IDLE, 0);
    if (!g_chat_busy || !atomic_load(&g_chat_done)) return;
    g_chat_busy = false;
    if (g_agent.state == FD_AGENT_SPLIT) {
        fd_agent_joined(&g_agent);
        if (atomic_load(&g_chat_stop)) {
            fd_agent_confirm(&g_agent, false);
            fd_agent_fail(&g_agent, "stopped");
        }
    } else if (g_chat_err[0]) fd_agent_fail(&g_agent, g_chat_err);
    else fd_agent_feed(&g_agent, g_chat_resp);
    trace_step();
    chat_pump(app);
}

static void backup_box(TuiApp *app);

static void chat_decide(TuiApp *app, bool yes) {
    if (g_agent.state != FD_AGENT_CONFIRM) return;
    if (yes && g_agent.pass) { backup_box(app); return; } /* Y alone does not do */
    str_add(&g_trace, yes ? T("You accepted this:\n") : T("You denied this:\n"));
    str_add(&g_trace, g_agent.plan);
    fd_agent_confirm(&g_agent, yes);
    trace_step();
    chat_pump(app);
}
