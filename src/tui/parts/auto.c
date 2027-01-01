/* Automated tasks: what the agent does at a set time, without anybody at the keyboard.
 *
 * It is as if somebody typed it at that moment: the same model, the same questions before a change, the same
 * audit log. A plan waits for a person, however long that takes; only the work of the model has an end.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

static const struct { const char *name; int days; } EVERY[] = { { N_("once"), 0 }, { N_("daily"), 1 }, { N_("weekly"), 7 } };

static const char *every_say(const FdAuto *t) { return T(EVERY[t->every == 7 ? 2 : t->every].name); }

static const char *state_say(const FdAuto *t) {
    static const char *const S[][2] = { { "started", N_("begun") }, { "asks", N_("waits for your OK") }, { "done", N_("done") },
        { "stopped", N_("stopped") }, { "time up", N_("its time was over") }, { "failed", N_("not done") }, { "missed", N_("never begun") } };
    for (size_t i = 0; i < sizeof(S) / sizeof(S[0]); i++) if (strcmp(S[i][0], t->state) == 0) return T(S[i][1]);
    return "";
}

/* ---- running one ---- */
static void auto_ask(TuiApp *app) {
    const FdChatLlm *const l = &g_agent.cfg.llm;
    llm_preload();
    fd_agent_user(&g_agent, g_auto.t.what);
    if (g_agent.state == FD_AGENT_NEED_LLM && !fd_chat_llm_is_local(l) && !l->api_key[0])
        fd_agent_fail(&g_agent, "this provider needs an API key");
    chat_pump(app);
}

/* See chat_pump: an answer is complete. False: it was no automated task's. */
static bool auto_over(TuiApp *app, bool stopped) {
    const bool failed = g_agent.failed;
    char b[300];
    FdChatLlm other;
    if (!g_auto.t.auto_id) return false;
    if (failed && !stopped && !g_auto.second && !g_agent.wrote && fd_agent_second(g_data.store, &g_agent.cfg.llm, &other)) {
        g_auto.second = true;
        g_auto.was = g_agent.cfg.llm;
        snprintf(b, sizeof(b), T("Asked instead: %.60s"), other.model);
        chat_push_msg('\3', b);
        fd_agent_reset(&g_agent); /* they do not write a conversation down in the same way */
        g_agent.cfg.llm = other;
        auto_ask(app);
        return true;
    }
    const char *const state = !failed && !stopped ? "done" : g_auto.late ? "time up" : stopped ? "stopped" : "failed";
    fd_auto_end(g_data.store, g_auto.t.auto_id, state, stopped ? "" : g_agent.reply);
    if (g_auto.second) {
        if (g_preload && fd_llm_is(&g_agent.cfg.llm) && !fd_llm_is(&g_auto.was)) fd_llm_stop();
        fd_agent_reset(&g_agent);
        g_agent.cfg.llm = g_auto.was;
    }
    memset(&g_auto, 0, sizeof(g_auto));
    toast(app, strcmp(state, "done") == 0 ? "The automated task is done: C shows it"
                                          : "The automated task was not finished: C shows why");
    tui_refresh(app);
    return true;
}

static void auto_begin(TuiApp *app, const FdAuto *t) {
    char b[400];
    const int64_t left = t->due_utc + t->minutes * 60 - (int64_t)time(NULL);
    g_auto.t = *t;
    g_auto.until = fd_now_ms() + left * 1000;
    fd_agent_reset(&g_agent); /* a talk of its own; the one before comes back with /resume */
    snprintf(b, sizeof(b), T("Automated task: %s"), t->what);
    chat_push_msg('\1', b);
    toast(app, "An automated task has begun"); /* which one is nobody's business while the screen is locked */
    auto_ask(app);
}

/* Every tick: is one due, and may it begin? Is its time over? */
static void auto_tick(TuiApp *app) {
    static int64_t looked;
    const int64_t now = fd_now_ms();
    if (g_auto.t.auto_id) {
        if (g_agent.state == FD_AGENT_CONFIRM && g_auto.until) {
            g_auto.until = 0;
            fd_auto_end(g_data.store, g_auto.t.auto_id, "asks", "");
            tui_refresh(app);
        } else if (g_chat_busy && g_auto.until && now >= g_auto.until) {
            g_auto.late = true;
            atomic_store(&g_chat_stop, true);
        } else if (!g_chat_busy && g_agent.state == FD_AGENT_IDLE) {
            (void)auto_over(app, true); /* its conversation was thrown away while it waited */
        }
        return;
    }
    if (now - looked < 1000) return;
    looked = now;
    FdAuto t;
    const bool there = app->active_view == VIEW_CHAT && app->active_modal != MODAL_LOCK_SCREEN &&
                       now - app->last_input_ms < (g_data.chat_input[0] ? 60000 : 10000);
    if (there || g_chat_busy || g_agent.state != FD_AGENT_IDLE || g_voice.state || app->active_modal == MODAL_LLM_CONFIG ||
        app->active_modal == MODAL_LLM_OPTS || !fd_auto_take(g_data.store, time(NULL), &t)) return;
    auto_begin(app, &t);
}

/* ---- setting them ---- */
static bool auto_find(fd_id_t id, FdAuto *t) {
    static FdAuto all[64];
    size_t n = 0;
    (void)fd_auto_list(g_data.store, all, 64, &n);
    for (size_t i = 0; i < n; i++) if (all[i].auto_id == id) { *t = all[i]; return true; }
    return false;
}

static const char *auto_value(char *v, size_t cap) { /* for the Settings tab: the next one */
    FdAuto t;
    size_t n = 0;
    if (fd_auto_list(g_data.store, &t, 1, &n) != FD_OK || !n || !t.due_utc) return "-";
    return fd_local_fmt(t.due_utc, "%Y-%m-%d %H:%M", v, cap);
}

static void auto_form(TuiApp *app, const FdAuto *t) { /* NULL: a new one */
    char day[16], hm[8];
    const fd_utc_t at = t && t->due_utc ? t->due_utc : (time(NULL) / 3600 + 1) * 3600;
    form_open(app, "!auto", t ? "Change the automated task" : "New automated task", "what date time minutes repeat=once/daily/weekly");
    form_set("date", "%s", fd_local_fmt(at, "%Y-%m-%d", day, sizeof(day)));
    form_set("time", "%s", fd_local_fmt(at, "%H:%M", hm, sizeof(hm)));
    form_set("minutes", "%d", t ? t->minutes : 30);
    if (t) {
        form_set("what", "%s", t->what);
        form_set("repeat", "%s", EVERY[t->every == 7 ? 2 : t->every].name);
        g_form.id = t->auto_id;
    }
    const int n = snprintf(g_form.msg, sizeof(g_form.msg), T("%.60s does it then, if FrontDesk is open; the screen may be locked."),
                           g_agent.cfg.llm.model);
    snprintf(g_form.msg + n, sizeof(g_form.msg) - (size_t)n, " %s", g_agent.cfg.autopilot == FD_AUTO_OFF
             ? T("Changes wait for your OK.") : T("Autopilot is on: it makes changes without asking!"));
}

static bool auto_save(const TuiForm *m, char *res, size_t cap) {
    FdAuto t = { .auto_id = m->id, .minutes = atoi(form_val(m, "minutes")) };
    const fd_utc_t now = time(NULL);
    const char *name = NULL;
    snprintf(t.what, sizeof(t.what), "%s", form_val(m, "what"));
    for (int i = 0; i < 3; i++) if (strcmp(form_val(m, "repeat"), EVERY[i].name) == 0) t.every = EVERY[i].days;
    const size_t l = strcspn(t.what, " ");
    for (size_t i = 0; t.what[0] == '/' && (name = fd_agent_routine(g_data.store, i, NULL)) != NULL; i++)
        if (strlen(name) == l && strncasecmp(name, t.what, l) == 0) break;
    if (t.what[0] == '/' && !name) { snprintf(res, cap, "There is no ready-made task of that name"); return false; }
    if (t.minutes < 1 || t.minutes > 720) { snprintf(res, cap, "1 to 720 minutes"); return false; }
    t.due_utc = fd_local_utc(form_val(m, "date"), form_val(m, "time"));
    if (t.due_utc == -1) { snprintf(res, cap, "There is no such time on that day"); return false; }
    if (t.due_utc <= now) t.due_utc = fd_auto_next(t.due_utc, t.every, now);
    if (!t.due_utc) { snprintf(res, cap, "That time has already passed."); return false; }
    const FdStatus st = fd_auto_save(g_data.store, &t);
    snprintf(res, cap, "%s", st == FD_OK ? "Saved" : fd_status_str(st));
    return st == FD_OK;
}

static void auto_do(TuiApp *app, int how) {
    static char said[sizeof(g_agent.reply) + 400];
    char at[24];
    FdAuto t;
    if (!auto_find(g_menu.id, &t)) return;
    if (how == 0) { auto_form(app, &t); return; }
    if (how == 2) { toast(app, fd_auto_delete(g_data.store, t.auto_id) == FD_OK ? "Deleted" : "It could not be deleted"); return; }
    const int n = snprintf(said, sizeof(said), "%s\n%s: %s\n\n", t.what, fd_local_fmt(t.ran_utc, "%Y-%m-%d %H:%M", at, sizeof(at)),
                           state_say(&t));
    fd_auto_said(g_data.store, t.auto_id, said + n, sizeof(said) - (size_t)n);
    text_open(app, "What came of it", said);
}

static void auto_pick(TuiApp *app, int id) {
    FdAuto t;
    if (id == -1) { auto_form(app, NULL); return; }
    if (!auto_find(id, &t)) return;
    menu_open(app, id, auto_do, "%s", text_tail(t.what, 56));
    menu_add(0, "Change it");
    if (t.ran_utc) menu_add(1, "What came of it");
    menu_add(2, "Delete it");
}

static void auto_menu(TuiApp *app) {
    static FdAuto all[64];
    char b[400], at[24];
    size_t n = 0;
    menu_open(app, 0, auto_pick, "Automated tasks");
    menu_add(-1, "New automated task");
    (void)fd_auto_list(g_data.store, all, 64, &n);
    for (size_t i = 0; i < n; i++) {
        const FdAuto *t = &all[i];
        snprintf(b, sizeof(b), "%s %s%s%s  %.255s", t->due_utc ? fd_local_fmt(t->due_utc, "%Y-%m-%d %H:%M", at, sizeof(at)) : "-",
                 every_say(t), t->state[0] ? ", " : "", state_say(t), t->what);
        menu_add((int)t->auto_id, b);
    }
}
