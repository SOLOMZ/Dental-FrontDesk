/* Ready-made tasks (/1 to /6), settings of the agent, what a service costs.
 *
 * A part of fd_agent.c, which includes it: not compiled by itself. */

/* ------------------------------ routines ------------------------------- */

static const struct { const char *name, *desc, *task; } k_routines[] = {
    { "/morning", "work the exception queue and brief the day",
      "Run the morning routine. Read the morning, day and stock reports. "
      "For each problem you can act on, act: queue an edi eligibility check for "
      "unverified insurance (skip appointments that already have one waiting), "
      "add a task for each pre-auth or referral needing a call unless an open "
      "one exists. Then brief me: today's visits, what you did, what needs a "
      "person, what to order." },
    { "/confirm", "queue reminders for the next clinic day",
      "Queue an sms reminder for every BOOKED appointment in the next 48 hours "
      "that has no sms job waiting. Texts carry only the clinic visit's date "
      "and time, no names or treatment. Report the count and anyone without a "
      "phone on file." },
    { "/recall", "find overdue hygiene and book it",
      "Find recalls that are due and patients with a completed visit over six "
      "months ago with neither a recall nor a future appointment. Add missing "
      "recalls and a call task for each overdue patient, then list them with "
      "open hygiene slots this week." },
    { "/billing", "charges, claims and balances",
      "Review billing. Post charges for completed treatments that have no "
      "ledger charge, draft claims for those with active coverage and no claim, "
      "and list balances over 30 days old and claims denied or submitted more "
      "than 30 days ago." },
    { "/close", "end-of-day checkout and handover",
      "Close the day. List today's visits not COMPLETED, NO_SHOW or CANCELED "
      "and ask me about them, give today's ledger totals by kind, run the audit "
      "check, list open tasks and what the stock report says to order, and "
      "preview tomorrow." },
    { "/stock", "what to order, expired supplies",
      "Check the supplies. Read the stock report and list what is out, short, "
      "low, expired or expiring with the quantity to order, grouped by supplier, "
      "and the total cost where prices are known. Add one task 'Order supplies' "
      "due today unless an open one exists. Change no quantities." },
};

enum { ROUTINES = sizeof(k_routines) / sizeof(k_routines[0]), OWN_MOST = 16000 };

static bool own_path(FdStore *store, const char *name, char *out, size_t cap) {
    char in[300];
    snprintf(in, sizeof(in), "agent%s%.280s", name[0] ? "/" : "", name);
    return fd_store_beside(store, in, out, cap);
}

/* What the clinic's people wrote into agent/NAME; free out->p. */
static bool own_text(FdStore *store, const char *name, FdStr *out) {
    char path[1200];
    struct stat sb;
    if (!own_path(store, name, path, sizeof(path)) || stat(path, &sb) != 0 || !S_ISREG(sb.st_mode) ||
        sb.st_size > OWN_MOST || !fd_work_text(path, out)) return false;
    if (out->p[strspn(out->p, " \r\n\t")]) return true;
    free(out->p);
    return false;
}

static int is_task(const struct dirent *e) {
    const size_t n = strlen(e->d_name);
    return e->d_name[0] != '.' && n > 3 && n < 70 && strcasecmp(e->d_name + n - 3, ".md") == 0 &&
           strcasecmp(e->d_name, "instructions.md") != 0;
}

const char *fd_agent_routine(FdStore *store, size_t i, const char **desc) {
    static char name[80], what[160], dir[1200];
    struct dirent **e = NULL;
    FdStr t = { 0 };
    if (i < ROUTINES) {
        if (desc) *desc = k_routines[i].desc;
        return k_routines[i].name;
    }
    const int n = own_path(store, "", dir, sizeof(dir)) ? scandir(dir, &e, is_task, alphasort) : 0;
    name[0] = '\0';
    for (int k = 0; k < n; k++) {
        if ((size_t)k == i - ROUTINES) snprintf(name, sizeof(name), "/%.78s", e[k]->d_name);
        free(e[k]);
    }
    free(e);
    if (!name[0]) return NULL;
    if (desc && own_text(store, name + 1, &t)) { /* its first line says what it is */
        const char *p = t.p + strspn(t.p, "# \n\t");
        snprintf(what, sizeof(what), "%.*s", (int)strcspn(p, "\n"), p);
        fd_scrub(what);
        free(t.p);
    } else snprintf(what, sizeof(what), "%s", name + 1);
    if (desc) *desc = what;
    name[strlen(name) - 3] = '\0';
    return name;
}

bool fd_agent_own(FdStore *store, char *dir, size_t cap) {
    char path[1200];
    struct stat sb;
    if (!own_path(store, "", dir, cap)) return false;
    (void)mkdir(dir, 0700);
    if (own_path(store, "how-to.txt", path, sizeof(path)) && stat(path, &sb) != 0) {
        FILE *f = fopen(path, "wb");
        if (f) {
            fputs(T("What you write into this folder tells the agent how your clinic works.\n\n"
                    "instructions.md   is told to the agent every time. For example:\n"
                    "                  Dr. Kim does no extractions. New patients get 60 minutes.\n"
                    "ANYTHING.md       is a task of your own. The agent's tab lists it, and\n"
                    "                  /ANYTHING starts it. The first line says what it is for.\n"
                    "                  $ARGUMENTS in it stands for what is typed behind the name.\n\n"
                    "Notepad will do: save as .md instead of .txt. The agent cannot change these\n"
                    "files, and whatever they say, it still asks before it changes anything.\n"), f);
            fclose(f);
        }
    }
    return stat(dir, &sb) == 0 && S_ISDIR(sb.st_mode);
}

/* "/recall only children": the task itself, with what was typed behind it. */
static const char *task_text(FdStore *store, const char *text, FdStr *t) {
    const char *name;
    for (size_t i = 0; text[0] == '/' && (name = fd_agent_routine(store, i, NULL)) != NULL; i++) {
        const size_t n = strlen(name);
        if (strncasecmp(text, name, n) != 0 || (text[n] && text[n] != ' ')) continue;
        const char *rest = text + n + strspn(text + n, " ");
        char file[84];
        FdStr own = { 0 };
        snprintf(file, sizeof(file), "%s.md", name + 1);
        if (i >= ROUTINES && !own_text(store, file, &own)) return text;
        const char *const task = own.p ? own.p : k_routines[i].task, *const at = strstr(task, "$ARGUMENTS");
        str_addn(t, task, at ? (size_t)(at - task) : strlen(task));
        if (!at && rest[0]) str_add(t, "\n");
        str_add(t, rest);
        if (at) str_add(t, at + 10);
        free(own.p);
        return t->p ? t->p : text;
    }
    return text;
}

/* --------------------------- settings, price --------------------------- */

const char *fd_agent_effort_name(int i) {
    static const char *const E[] = { "low", "medium", "high" };
    return E[((i % 3) + 3) % 3];
}

bool fd_agent_price(const FdChatLlm *llm, double *in, double *cached, double *out) {
    static const struct { const char *m; double in, cached, out; } P[] = {
        { "claude-opus-5-6", 4.0, 0.20, 20.0 }, /* platform.claude.com pricing, */
        { "claude-sonnet-5-6", 2.0, 0.10, 10.0 },            /* Dec 2026 */
        { "claude-haiku-5-5", 0.10, 0.01, 0.50 },
    };
    *in = *cached = *out = 0;
    if (fd_chat_llm_is_local(llm)) return true;
    for (size_t i = 0; i < sizeof(P) / sizeof(P[0]); i++) {
        if (strcmp(llm->model, P[i].m) != 0) continue;
        *in = P[i].in; *cached = P[i].cached; *out = P[i].out;
        return true;
    }
    return false;
}

static const char *used_name(const FdChatLlm *l, char *b, size_t cap) { /* an address has no blanks */
    snprintf(b, cap, "%s %s", l->url, fd_llm_is(l) ? l->file : l->model);
    return b;
}

bool fd_agent_second(FdStore *store, const FdChatLlm *first, FdChatLlm *out) {
    char was[700], name[700];
    (void)used_name(first, was, sizeof(was));
    for (int i = 0; fd_used_most(store, i, name, sizeof(name)); i++) {
        char *const rest = strchr(name, ' ');
        struct stat sb;
        FdChatLlm l;
        if (!rest || strcmp(name, was) == 0) continue;
        *rest = '\0';
        if (fd_chat_llm_resolve(name, &l) != FD_OK) continue;
        *out = *first; /* how long it may take, and what the clinic's other computer is called */
        out->anthropic = l.anthropic;
        out->pin[0] = '\0';
        snprintf(out->url, sizeof(out->url), "%s", l.url);
        if (fd_llm_is(out)) {
            snprintf(out->file, sizeof(out->file), "%.*s", (int)sizeof(out->file) - 1, rest + 1);
            fd_llm_name(out);
        } else snprintf(out->model, sizeof(out->model), "%.*s", (int)sizeof(out->model) - 1, rest + 1);
        fd_chat_env_key(out);
        if (fd_chat_llm_is_local(out) && (!fd_llm_is(out) || !out->file[0] || stat(out->file, &sb) == 0)) return true;
    }
    return false;
}

void fd_agent_cfg_load(FdStore *store, const char *spec, FdAgentCfg *c) {
    char v[256];
    memset(c, 0, sizeof(*c));
    c->cache = true;
    c->think = FD_THINK_AUTO;
    /* explicit spec > saved setting > environment > local default */
    bool ok = spec && fd_chat_llm_resolve(spec, &c->llm) == FD_OK;
    if (!ok && fd_setting_get(store, "llm_url", v, sizeof(v)) && fd_chat_llm_resolve(v, &c->llm) == FD_OK) {
        ok = true;
        if (fd_setting_get(store, "llm_model", v, sizeof(c->llm.model)))
            snprintf(c->llm.model, sizeof(c->llm.model), "%.63s", v);
    }
    if (!ok && fd_chat_llm_resolve(getenv("FD_CHAT_MODEL"), &c->llm) != FD_OK)
        fd_chat_llm_resolve(NULL, &c->llm);
    if (fd_setting_get(store, "llm_effort", v, sizeof(v)))
        for (int i = 0; i < 3; i++)
            if (strcmp(v, fd_agent_effort_name(i)) == 0) c->effort = i;
    if (fd_setting_get(store, "autopilot", v, sizeof(v)))
        c->autopilot = v[0] == '1' ? FD_AUTO_ROUTINE : v[0] == '2' ? FD_AUTO_ALL : FD_AUTO_OFF;
    if (fd_setting_get(store, "llm_think", v, sizeof(v))) c->think = v[0] == '0' ? FD_THINK_OFF : v[0] == '2' ? FD_THINK_ON
                                                                            : FD_THINK_AUTO;
    if (fd_setting_get(store, "llm_contact", v, sizeof(v))) c->contact = v[0] == '1';
    if (fd_setting_get(store, "llm_cache", v, sizeof(v))) c->cache = v[0] != '0';
    /* the provider's own address: what was allowed to one holds for no other */
    c->outside_all = fd_setting_get(store, "llm_outside", v, sizeof(v)) && strcmp(v, c->llm.url) == 0;
    c->any_tls = fd_setting_get(store, "llm_net", v, sizeof(v)) && strcmp(v, "any") == 0;
    fd_net_any(c->any_tls);
    const char *t = getenv("FD_CHAT_TIMEOUT");
    c->llm.timeout_s = t ? strtol(t, NULL, 10) : 0;
    if (c->llm.timeout_s <= 0) c->llm.timeout_s = 300;
    fd_chat_env_key(&c->llm);
    /* kept whoever is the provider, for when the built-in one is chosen again */
    if (!c->llm.file[0]) (void)fd_setting_get(store, "llm_file", c->llm.file, sizeof(c->llm.file));
    if (!c->llm.host[0])
        (void)fd_setting_get(store, "llm_host", c->llm.host, sizeof(c->llm.host));
    if (fd_host_is(&c->llm) && !spec && fd_setting_get(store, "llm_share", v, sizeof(v)))
        c->share = v[0] == '1' ? 1 : v[0] == '2' ? 2 : 0;
    if (fd_setting_get(store, "llm_ctx", v, sizeof(v))) c->llm.ctx = atoi(v);
    if (c->llm.ctx < 4096 || c->llm.ctx > 1 << 20) c->llm.ctx = FD_LLM_CTX;
    if (fd_setting_get(store, "llm_cpu", v, sizeof(v))) c->llm.cpu = v[0] == '1';
    for (int i = 0; i < FD_OPTS; i++) {
        char k[48];
        snprintf(k, sizeof(k), "llm_opt_%s", fd_llm_opt[i].name);
        if (fd_setting_get(store, k, v, sizeof(c->llm.opt[i])) && fd_llm_opt_ok(i, v))
            snprintf(c->llm.opt[i], sizeof(c->llm.opt[i]), "%.11s", v);
    }
    if (fd_llm_is(&c->llm)) fd_llm_name(&c->llm);
    for (int i = 0; i < FD_PLACES; i++) { /* "w C:/Letters", "r ..." = only to read */
        char k[16], p[sizeof(c->place[0].path) + 2];
        snprintf(k, sizeof(k), "folder_%d", i);
        if (!fd_setting_get(store, k, p, sizeof(p)) || strlen(p) < 3) continue;
        snprintf(c->place[i].path, sizeof(c->place[i].path), "%s", p + 2);
        c->place[i].save = p[0] == 'w';
    }

    FdVoiceCfg *o = &c->voice;
    fd_voice_service(o, 0);
    if (fd_setting_get(store, "voice_engine", v, sizeof(v)))
        for (int i = 0; i < 3; i++)
            if (strcmp(v, fd_voice_engine_name(i)) == 0) o->engine = i;
    if (!fd_setting_get(store, "voice_file", o->file, sizeof(o->file)) || !o->file[0]) {
        const char *f = getenv("FD_VOICE_MODEL");
        snprintf(o->file, sizeof(o->file), "%s", f ? f : "");
    }
    if (fd_setting_get(store, "voice_url", v, sizeof(v)) && v[0]) {
        snprintf(o->url, sizeof(o->url), "%s", v);
        if (!fd_setting_get(store, "voice_model", o->model, sizeof(o->model))) o->model[0] = '\0';
    }
    fd_voice_env_key(o);
}

void fd_agent_places_save(FdStore *store, const FdAgentCfg *c) {
    for (int i = 0; i < FD_PLACES; i++) {
        char k[16], p[sizeof(c->place[0].path) + 2];
        snprintf(k, sizeof(k), "folder_%d", i);
        snprintf(p, sizeof(p), "%s%s", !c->place[i].path[0] ? "" : c->place[i].save ? "w " : "r ", c->place[i].path);
        fd_setting_set(store, k, p);
    }
}

void fd_agent_cfg_save(FdStore *store, const FdAgentCfg *c) {
    char n[16];
    const bool one = fd_txn_begin(store) == FD_OK; /* one trip to the disk, not forty */
    fd_setting_set(store, "llm_url", c->llm.url);
    fd_setting_set(store, "llm_model", c->llm.model);
    fd_setting_set(store, "llm_file", c->llm.file);
    /* a key, but one to the clinic's own computer; the model cannot read it */
    if (!c->share) fd_setting_set(store, "llm_host", c->llm.host);
    snprintf(n, sizeof(n), "%d", c->share);
    fd_setting_set(store, "llm_share", n);
    snprintf(n, sizeof(n), "%d", c->llm.ctx);
    fd_setting_set(store, "llm_ctx", n);
    fd_setting_set(store, "llm_cpu", c->llm.cpu ? "1" : "0");
    for (int i = 0; i < FD_OPTS; i++) {
        char k[48];
        snprintf(k, sizeof(k), "llm_opt_%s", fd_llm_opt[i].name);
        fd_setting_set(store, k, c->llm.opt[i]);
    }
    fd_agent_places_save(store, c);
    fd_setting_set(store, "llm_effort", fd_agent_effort_name(c->effort));
    fd_setting_set(store, "autopilot", c->autopilot == FD_AUTO_ALL ? "2" : c->autopilot ? "1" : "0");
    fd_setting_set(store, "llm_think", c->think == FD_THINK_ON ? "2" : c->think ? "1" : "0");
    fd_setting_set(store, "llm_contact", c->contact ? "1" : "0");
    fd_setting_set(store, "llm_cache", c->cache ? "1" : "0");
    fd_setting_set(store, "llm_outside", c->outside_all ? c->llm.url : "");
    fd_setting_set(store, "llm_net", c->any_tls ? "any" : "");
    fd_net_any(c->any_tls);
    fd_setting_set(store, "voice_engine", fd_voice_engine_name(c->voice.engine));
    fd_setting_set(store, "voice_file", c->voice.file);
    fd_setting_set(store, "voice_url", c->voice.url);
    fd_setting_set(store, "voice_model", c->voice.model);
    if (one) (void)fd_txn_commit(store);
}
