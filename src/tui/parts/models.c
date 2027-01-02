/* Which model the agent uses: its settings, the options of a model, models shared with other computers.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- settings form ---- */
static const char *const CF_PRESET[] = { "built-in", "shared", "host", "claude", "openai",
                                         "lmstudio", "ollama", "llama.cpp", "vllm" };
enum { CF_SHARED = 1, CF_HOST = 2, CF_NPRESET = 9 };

static int cf_preset(void) {
    if (g_cf.share) return CF_SHARED;
    for (int i = 0; i < CF_NPRESET; i++) {
        FdChatLlm l;
        if (fd_chat_llm_resolve(CF_PRESET[i], &l) == FD_OK && strcmp(l.url, g_cf.llm.url) == 0) return i;
    }
    return -1;
}

/* With the built-in model, the three lines under the provider are its file, its
 * context and what it runs on, or when it is shared, with whom. */
static bool cf_own(void) { return fd_llm_is(&g_cf.llm) || g_cf.share; }
static bool cf_far(void) { return fd_host_is(&g_cf.llm) && !g_cf.share; }

static char *cf_text(size_t *cap) {
#define CF_T(f) *cap = sizeof(f); return f
    if (cf_own() && g_cf_field == CF_URL) { CF_T(g_cf.llm.file); }
    if (cf_far() && g_cf_field == CF_URL) { CF_T(g_cf.llm.host); }
    if ((cf_own() || cf_far()) && (g_cf_field == CF_MODEL || g_cf_field == CF_KEY)) return NULL;
    switch (g_cf_field) {
        case CF_URL:    CF_T(g_cf.llm.url);
        case CF_MODEL:  CF_T(g_cf.llm.model);
        case CF_KEY:    CF_T(g_cf.llm.api_key);
        case CF_VFILE:  CF_T(g_cf.voice.file);
        case CF_VURL:   CF_T(g_cf.voice.url);
        case CF_VMODEL: CF_T(g_cf.voice.model);
        case CF_VKEY:   CF_T(g_cf.voice.key);
        default: return NULL;
    }
#undef CF_T
}

/* The next file; before the first one is "", the automatic choice. */
static void cf_cycle_file(int by) {
    if (g_cf_models < 0) g_cf_models = (int)fd_llm_models(g_cf_model, 64);
    int i = 0;
    while (i < g_cf_models && strcmp(g_cf_model[i], g_cf.llm.file) != 0) i++;
    const int n = g_cf_models + 1;
    i = ((i == g_cf_models ? 0 : i + 1) + by + n) % n;
    snprintf(g_cf.llm.file, sizeof(g_cf.llm.file), "%s", i ? g_cf_model[i - 1] : "");
}

static void cf_cycle(int by) {
    static const char *const CLAUDE[] = { "claude-opus-5-6", "claude-sonnet-5-6",
                                          "claude-haiku-5-5" };
    switch (g_cf_field) {
        case CF_PROVIDER: {
            const FdChatLlm was = g_cf.llm;
            int p = cf_preset();
            p = (p < 0 ? 0 : p + by + CF_NPRESET) % CF_NPRESET;
            fd_chat_llm_resolve(CF_PRESET[p == CF_SHARED ? CF_HOST : p], &g_cf.llm);
            g_cf.share = p == CF_SHARED;
            g_cf.llm.timeout_s = was.timeout_s;
            memcpy(g_cf.llm.file, was.file, sizeof(was.file));
            memcpy(g_cf.llm.host, was.host, sizeof(was.host));
            memcpy(g_cf.llm.opt, was.opt, sizeof(was.opt));
            g_cf.llm.ctx = was.ctx;
            g_cf.llm.cpu = was.cpu;
            fd_chat_env_key(&g_cf.llm);
            g_cf.outside_all = false; /* it was said for the other one */
            break;
        }
        case CF_URL: if (cf_own()) cf_cycle_file(by); break;
        case CF_KEY:
            if (g_cf.share) g_cf.share = 3 - g_cf.share;
            else if (cf_own()) g_cf.llm.cpu = !g_cf.llm.cpu;
            break;
        case CF_OPTS:
            g_opt = 0;
            g_cf_fresh = true;
            g_app.active_modal = MODAL_LLM_OPTS;
            g_app.renderer.full_redraw = true;
            break;
        case CF_MODEL:
            if (cf_own()) {
                static const int CTX[] = { 8192, 16384, 32768, 65536, 131072 };
                int i = 0;
                while (i < 4 && CTX[i] < g_cf.llm.ctx) i++;
                g_cf.llm.ctx = CTX[(i + by + 5) % 5];
            } else if (g_cf.llm.anthropic) {
                int i = 0;
                while (i < 3 && strcmp(g_cf.llm.model, CLAUDE[i]) != 0) i++;
                snprintf(g_cf.llm.model, sizeof(g_cf.llm.model), "%s", CLAUDE[i == 3 ? 0 : (i + by + 3) % 3]);
            }
            break;
        case CF_THINK:   g_cf.think = (g_cf.think + by + 3) % 3; break;
        case CF_EFFORT:  g_cf.effort = (g_cf.effort + by + 3) % 3; break;
        case CF_ASK:     g_cf.autopilot = (g_cf.autopilot + by + 3) % 3; break;
        case CF_CONTACT: { /* names and times, all but contact info, everything */
            const int lo = fd_chat_llm_is_local(&g_cf.llm);
            const int is = !lo && !g_cf.outside_all ? 0 : g_cf.contact ? 2 : 1, n = 3 - lo;
            const int to = lo + (is - lo + by + n) % n;
            g_cf.outside_all = !lo && to > 0;
            g_cf.contact = to == 2;
            break;
        }
        case CF_NET:     g_cf.any_tls = !g_cf.any_tls; break;
        case CF_CACHE:   g_cf.cache = !g_cf.cache; break;
        case CF_VOICE:   g_cf.voice.engine = (g_cf.voice.engine + by + 3) % 3; break;
        case CF_VURL:
            fd_voice_service(&g_cf.voice, fd_voice_service_of(&g_cf.voice) == 0);
            fd_voice_env_key(&g_cf.voice);
            break;
        default: break;
    }
}

static bool text_key(char *s, size_t cap, int k);

static void cf_save(TuiApp *app) {
    FdChatLlm l;
    if (g_chat_busy) { toast(app, "agent is still working"); return; } /* it reads them */
    if (cf_own()) {
        if (g_cf.llm.file[0] && access(g_cf.llm.file, R_OK) != 0) {
            toast(app, "there is no such model file");
            g_cf_field = CF_URL;
            g_cf_fresh = true;
            return;
        }
        fd_llm_name(&g_cf.llm);
    }
    if (cf_far() && !fd_host_code_ok(g_cf.llm.host)) {
        toast(app, "the code has 25 letters and digits, as fd_host shows it");
        g_cf_field = CF_URL;
        g_cf_fresh = true;
        return;
    }
    if (fd_chat_llm_resolve(g_cf.llm.url, &l) != FD_OK || !g_cf.llm.model[0]) {
        toast(app, "need a full http(s) URL and a model name");
        g_cf_field = g_cf.llm.model[0] ? CF_URL : CF_MODEL;
        return;
    }
    if (strncmp(g_cf.voice.url, "https://", 8) != 0 && strncmp(g_cf.voice.url, "http://", 7) != 0) {
        toast(app, "the speech service needs a full http(s) URL");
        g_cf_field = CF_VURL;
        return;
    }
    g_cf.llm.anthropic = l.anthropic;
    const FdChatLlm *o = &g_agent.cfg.llm;
    /* Another model, account or privacy level: it is told the conversation so far, as far as it may hear of it. */
    const bool other = strcmp(o->url, g_cf.llm.url) || strcmp(o->model, g_cf.llm.model) ||
        strcmp(o->api_key, g_cf.llm.api_key) || strcmp(o->file, g_cf.llm.file) ||
        !g_agent.cfg.share != !g_cf.share || (!g_cf.share && strcmp(o->host, g_cf.llm.host)) ||
        g_agent.cfg.contact != g_cf.contact || fd_agent_outside(&g_agent.cfg) != fd_agent_outside(&g_cf);
    if (strcmp(g_agent.cfg.voice.file, g_cf.voice.file) ||
        g_agent.cfg.voice.engine != g_cf.voice.engine) g_voice.room = 0;
    const bool begins = g_cf.share && !g_agent.cfg.share;
    const int not = other ? fd_agent_switch(&g_agent, &g_cf) : 0;
    if (other) set_mood(FD_MOOD_IDLE, 0);
    g_agent.cfg = g_cf;
    fd_agent_cfg_save((FdStore *)app->store, &g_cf);
    app->active_modal = MODAL_NONE;
    app->renderer.full_redraw = true;
    toast(app, "Settings saved (API keys: this session only)");
    if (not) {
        char b[160];
        snprintf(b, sizeof(b), T("%d earlier questions are not for this AI: it is not told of them"), not);
        toast(app, b);
    }
    if (!g_preload) return;
    if (!fd_llm_is(&g_agent.cfg.llm)) fd_llm_stop();
    g_warmed = false;
    if (g_cf.share) share_start();
    else share_stop();
    llm_preload();
    if (begins && g_share.code[0]) { /* the code is needed now */
        app->active_modal = MODAL_LLM_CONFIG;
        g_cf_field = CF_PROVIDER;
    }
}

/* ---- the model's options ---- */

static bool opt_for(int i) { /* does the provider know it? */
    const char w = fd_llm_opt[i].where;
    return !g_cf.llm.anthropic && (w != 's' || cf_own()) && (w != 'l' || fd_chat_llm_is_local(&g_cf.llm));
}

static void opt_key(TuiApp *app, int c) {
    const FdLlmOpt *o = &fd_llm_opt[g_opt];
    char *v = g_cf.llm.opt[g_opt];
    app->dirty = true;
    if (c == K_LEFT || c == K_RIGHT) {
        double d = o->first;
        if (v[0]) d = strtod(v, NULL) + (c == K_LEFT ? -o->step : o->step);
        g_cf_fresh = true;
        if (d > o->hi + o->step / 2) d = o->hi;
        if (d < o->lo - o->step / 2) v[0] = '\0'; /* past the lowest: the usual one */
        else {
            if (d > -o->step / 2 && d < o->step / 2) d = 0; /* no "-0" */
            snprintf(v, sizeof(g_cf.llm.opt[0]), "%.*f", o->step >= 1 ? 0 : 2, d);
            for (size_t n = strlen(v); strchr(v, '.') && (v[n - 1] == '0' || v[n - 1] == '.');) {
                const bool dot = v[n - 1] == '.';
                v[--n] = '\0';
                if (dot) break;
            }
        }
        return;
    }
    if (c == 127 || c == 8 || (c >= '0' && c <= '9') || c == '.' || c == '-') {
        if (g_cf_fresh) v[0] = '\0';
        g_cf_fresh = false;
        if (c >= ' ' && c < 127) (void)text_key(v, sizeof(g_cf.llm.opt[0]), c);
        else if (v[0]) (void)text_key(v, sizeof(g_cf.llm.opt[0]), c);
        return;
    }
    const bool leave = c == 27 || c == '\r' || c == '\n';
    if (!leave && c != 9 && c != K_DOWN && c != K_BTAB && c != K_UP) return;
    if (!fd_llm_opt_ok(g_opt, v)) {
        char b[160];
        snprintf(b, sizeof(b), T("%s: a number from %g to %g"), T(o->label), o->lo, o->hi);
        toast(app, b);
        g_cf_fresh = true;
        return;
    }
    g_cf_fresh = true;
    if (leave) {
        app->active_modal = MODAL_LLM_CONFIG; /* Enter there saves */
        app->renderer.full_redraw = true;
    } else g_opt = (g_opt + (c == 9 || c == K_DOWN ? 1 : FD_OPTS - 1)) % FD_OPTS;
}

static void draw_opts_modal(TuiRenderer *r) {
    int fx, fy;
    draw_dialog(r, 76, FD_OPTS + 6, "Model options", &fx, &fy);
    for (int i = 0; i < FD_OPTS; i++) {
        const FdLlmOpt *o = &fd_llm_opt[i];
        const char *v = g_cf.llm.opt[i];
        const bool cur = i == g_opt;
        const int y = fy + i;
        const uint32_t bg = draw_row_bg(r, y, fx, 76, cur);
        char b[160];
        if (!opt_for(i)) snprintf(b, sizeof(b), "%s", T("(not for this provider)"));
        else if (v[0]) snprintf(b, sizeof(b), "%s%s", v, cur ? "▏" : "");
        else {
            const char *u = fd_llm_usual(&g_cf.llm, i); /* others get no temperature from us */
            snprintf(b, sizeof(b), T("(usual: %s)"), u[0] && strcmp(u, "0") != 0 ? u :
                     T(i || u[0] ? o->usual : fd_llm_opt[1].usual));
        }
        draw_text(r, y, fx + 2, o->label, cur ? COL_TEXT_FG : COL_DIM_FG, bg, 0, 18);
        draw_text(r, y, fx + 21, b, v[0] && opt_for(i) ? COL_TEXT_FG : COL_DIM_FG, bg,
                  cur ? ATTR_BOLD : 0, 54);
    }
    draw_lines(r, fy + FD_OPTS + 1, fx + 2, 72, 0, 3, T(fd_llm_opt[g_opt].hint), COL_DIM_FG, 0);
    draw_text(r, fy + FD_OPTS + 5, fx + 2, "↑ ↓ move   ← → change   "
              "Backspace: the usual   Enter back", COL_TEXT_FG, BG_DEFAULT, 0, 73);
}

/* Those that were changed, in one line. */
static const char *opts_text(void) {
    static char b[200];
    size_t n = 0;
    b[0] = '\0';
    for (int i = 0; i < FD_OPTS && n < sizeof(b); i++)
        if (g_cf.llm.opt[i][0] && opt_for(i))
            n += (size_t)snprintf(b + n, sizeof(b) - n, "%s%s %s", n ? ", " : "",
                                  T(fd_llm_opt[i].label), g_cf.llm.opt[i]);
    return g_cf.llm.anthropic ? T("(not for Claude)") : n ? b : T("the usual ones");
}

static void cf_key(TuiApp *app, int c) {
    size_t cap = 0;
    char *f = cf_text(&cap);
    const bool path = g_cf_field == CF_VFILE || (f && f == g_cf.llm.file); /* may hold blanks */
    app->dirty = true;
    if (c == 27) {
        app->active_modal = MODAL_NONE;
        app->renderer.full_redraw = true;
    } else if (c == '\r' || c == '\n') {
        cf_save(app);
    } else if (c == 9 || c == K_DOWN || c == K_BTAB || c == K_UP) {
        g_cf_field = (g_cf_field + (c == 9 || c == K_DOWN ? 1 : CF_FIELDS - 1)) % CF_FIELDS;
        g_cf_fresh = true;
        return;
    } else if ((c == ' ' && !path) || c == K_LEFT || c == K_RIGHT) {
        cf_cycle(c == K_LEFT ? -1 : 1);
    } else if (f && (c == 127 || c == 8 || (c > 32 && c < 127) || (path && c >= 32 && c < 256))) {
        const bool back = c == 127 || c == 8;
        if (g_cf_fresh && (!back || g_cf_field == CF_KEY || g_cf_field == CF_VKEY)) f[0] = '\0';
        g_cf_fresh = false;
        (void)text_key(f, cap, c);
    } else {
        return;
    }
    /* A key must not follow an edited URL to another host. */
    if (f == g_cf.llm.url) { fd_chat_env_key(&g_cf.llm); g_cf.outside_all = false; }
    if (f == g_cf.voice.url) fd_voice_env_key(&g_cf.voice);
}

/* The end of a long value: that is where the names differ. */
static const char *cf_tail(const char *s) { return text_tail(s, 56); }

/* What the chosen line means; returns the colour to say it in. */
static uint32_t config_help(char *h, size_t cap) {
    const bool own = cf_own(), far = cf_far(), share = g_cf.share != 0, local = fd_chat_llm_is_local(&g_cf.llm);
    double in, hit, out;
    uint32_t fg = COL_DIM_FG;
    #define H_IS(t) snprintf(h, cap, "%s", T(t))
    if (g_cf_field == CF_OPTS) {
        H_IS("Temperature, top-p, penalties, the longest answer, layers on the graphics card "
             "and more. → opens them.");
    } else if (share && (g_cf_field == CF_PROVIDER || g_cf_field == CF_KEY)) {
        if (g_share.code[0]) {
            snprintf(h, cap, T("Code for the other computers: %s\nThere choose the provider "
                     "\"another computer\" and type it."), g_share.code);
            const size_t n = strlen(h);
            if (g_share.outside[0]) snprintf(h + n, cap - n, T(" From another network add the "
                                             "address: %s@%s"), T("CODE"), g_share.outside);
            else if (g_share.at[0]) snprintf(h + n, cap - n, T(" This computer is %s."), g_share.at);
        } else H_IS("Language and speech models of this computer also serve the others, encrypted "
                    "and only with a code. Save, and the code stands here. For the internet the "
                    "router is asked to open a port.");
    } else if (far && g_cf_field <= CF_KEY) {
        H_IS("Start fd_host there, or choose \"built-in, and it serves\" in its settings, and type "
             "the code it shows. It finds that computer on this network; from another network type "
             "CODE@ADDRESS. Names and clinical data go there, encrypted.");
    } else if (own && g_cf_field <= CF_KEY) {
        static const char *const H[] = {
            "Free, nothing leaves this computer, and no other program is needed. Speech and "
            "the agent take turns in memory when they do not both fit.",
            "← → goes through the language models (.gguf) found in the folder models, "
            "D:\\MODELS and LM Studio's; or type a path.",
            "How much of a conversation the model can hold. More takes more memory.",
            "Without the graphics card answers are slower, but it stays free for speech." };
        snprintf(h, cap, T("%s Now: %s."), T(H[g_cf_field]), share ? host_state_text() : llm_state_text());
    } else switch (g_cf_field) {
        case CF_PROVIDER: case CF_URL: case CF_MODEL:
            if (local) H_IS("Local model: free, and nothing leaves this computer.");
            else {
                if (fd_agent_price(&g_cf.llm, &in, &hit, &out))
                    snprintf(h, cap, T("$%.2f in, $%.2f cached in, $%.2f out per million "
                             "tokens.\n"), in, hit, out);
                const size_t n = strlen(h);
                snprintf(h + n, cap - n, "%s", fd_agent_outside(&g_cf)
                         ? T("Cloud: it gets what you type, and names and visit times, nothing else. Even "
                             "those are patient data: real ones need a signed HIPAA agreement (BAA) first.")
                         : T("Cloud: names and clinical data are sent to "
                             "this provider. Real patients need a signed HIPAA agreement (BAA) first."));
                fg = COL_WARN_FG;
            }
            break;
        case CF_KEY:
            H_IS("Kept for this session only. To keep it, set "
                 "ANTHROPIC_API_KEY, OPENAI_API_KEY or FD_CHAT_KEY in the environment.");
            break;
        case CF_THINK:
            H_IS("Automatic: the model thinks before each step, a local one only briefly, so that it "
                 "does not go round in circles. On: as long as it likes. Off: quicker, more mistakes.");
            break;
        case CF_EFFORT:
            H_IS("How long the model may think. Higher is slower and dearer.");
            break;
        case CF_ASK:
            snprintf(h, cap, "%s%s", T("Before it saves anything, the agent shows what would "
                     "change, old -> new, and you accept or deny it. This says for which changes."),
                     g_cf.autopilot == FD_AUTO_ALL ? T(" NOW: FOR NONE.") : "");
            if (g_cf.autopilot == FD_AUTO_ALL) fg = COL_WARN_FG;
            break;
        case CF_VOICE: {
            char ub[300];
            snprintf(h, cap, T("Ctrl+R speaks into any text line. Last used: %s."),
                     g_voice_using[0] ? fd_say(g_voice_using, ub, sizeof(ub)) : T("nothing yet"));
            break;
        }
        case CF_VFILE:
            H_IS("A speech model for transcribe.cpp (.gguf). Left empty, the best one for the "
                 "language of the program is taken from D:\\MODELS, ~/models or the program's own folder.");
            break;
        case CF_VURL: case CF_VMODEL:
            H_IS("← → changes between OpenAI and Mistral; any service of the same "
                 "shape can be typed. Recordings sent there may name patients: real ones need "
                 "a signed HIPAA agreement (BAA) first.");
            fg = COL_WARN_FG;
            break;
        case CF_VKEY:
            H_IS("Kept for this session only. To keep it, set OPENAI_API_KEY, "
                 "MISTRAL_API_KEY or FD_VOICE_KEY in the environment. With the same provider "
                 "above, that key is used.");
            break;
        case CF_CONTACT:
            if (fd_agent_outside(&g_cf))
                H_IS("The AI can look up names and visit times and book, move or cancel visits. Long "
                     "numbers and birth dates that you type are taken out; an illness that you write "
                     "about is not. Dictation stays on this computer.");
            else if (!local) {
                H_IS("Sent to this provider when the AI asks for it: only with a signed "
                     "HIPAA agreement (BAA). ← goes back to names and visit times.");
                fg = COL_WARN_FG;
            } else H_IS("Phone numbers, birth dates, allergies and insurance numbers.");
            break;
        case CF_NET:
            H_IS("What is recorded today could be read once there are quantum computers. Quantum-safe "
                 "means TLS 1.3 with ML-KEM; what cannot do it gets nothing. Ordinary ones, http too, "
                 "only for a service that you trust. Ctrl+X disconnects from everything.");
            if (g_cf.any_tls) fg = COL_WARN_FG;
            break;
        default:
            H_IS("The same question about unchanged data is answered from the clinic's file.");
    }
    #undef H_IS
    return fg;
}

static void draw_config_modal(TuiRenderer *r) {
    const bool own = cf_own(), far = cf_far(), share = g_cf.share != 0;
    const char *const L[CF_FIELDS] = {
        "AI provider", own ? "Model file" : far ? "Code" : "Endpoint",
        own ? "Context" : far ? "Computer" : "Model",
        share ? "Serves" : own ? "Runs on" : "API key", "Model options", "Thinking", "Effort", "Ask before",
        "AI may see", "Connections", "Answer cache", "Voice", "Speech file", "Speech service",
        "Speech model", "Speech key" };
    static const char *const ASK[] = { "every change (safest)",
        "money, deletes and sign-offs only", "never: changes are saved without asking" };
    static const char *const VOICE[] = {
        "automatic: this computer if it has a GPU, else provider",
        "this computer: the recording never leaves it", "provider: sent to the speech service" };
    const bool local = fd_chat_llm_is_local(&g_cf.llm);
    int fx, fy;
    draw_dialog(r, 76, 22, "Settings", &fx, &fy);
    const int p = cf_preset();
    char ctx[64];
    snprintf(ctx, sizeof(ctx), T("%d tokens%s"), g_cf.llm.ctx,
             g_cf.llm.ctx == FD_LLM_CTX ? T(" (usual)") : "");
    const char *v[CF_FIELDS] = {
        [CF_PROVIDER] = share ? "built-in, and it serves the clinic's other computers"
                        : far ? "another computer of the clinic"
                        : own ? "built-in: FrontDesk runs the model itself"
                        : p >= 0 ? CF_PRESET[p] : "custom",
        [CF_OPTS] = opts_text(),
        [CF_URL] = far ? g_cf.llm.host[0] ? cf_tail(g_cf.llm.host) : "(as fd_host shows it there)"
                   : !own ? cf_tail(g_cf.llm.url) : g_cf.llm.file[0] ? cf_tail(g_cf.llm.file)
                   : "(the largest one that suits this computer)",
        [CF_MODEL] = own ? ctx : far ? host_state_text() : g_cf.llm.model,
        [CF_KEY] = share ? g_cf.share == 2 ? "this network, and the internet"
                           : "this network" : own ? g_cf.llm.cpu ? "the processor only" : "the graphics card, as far as it fits"
                   : g_cf.llm.api_key[0] ? "******** (set)" : local ? "(not needed)" : "(missing)",
        [CF_THINK] = g_cf.think == FD_THINK_AUTO ? "automatic: as it suits the model"
                     : g_cf.think ? "on: the thoughts are shown as they come" : "off: quicker answers",
        [CF_EFFORT] = local ? "(only for Claude and OpenAI)" : fd_agent_effort_name(g_cf.effort),
        [CF_ASK] = ASK[g_cf.autopilot % 3],
        [CF_CONTACT] = fd_agent_outside(&g_cf) ? "only names and visit times"
                       : g_cf.contact ? "everything, also phone, birth date and allergies"
                                      : "all but phone, birth date, allergies and ids",
        [CF_NET] = g_cf.any_tls ? "ordinary ones will do as well" : "only quantum-safe ones",
        [CF_CACHE] = g_cf.cache ? "on: a repeated question is free for 24 hours" : "off",
        [CF_VOICE] = share || fd_agent_outside(&g_cf) ? VOICE[1] : far && g_cf.voice.engine == FD_VOICE_AUTO
                     ? "automatic: this computer if it has a GPU, else the other one"
                     : far && g_cf.voice.engine == FD_VOICE_PROVIDER ? "the other computer"
                     : VOICE[g_cf.voice.engine % 3],
        [CF_VFILE] = g_cf.voice.file[0] ? cf_tail(g_cf.voice.file) : "(looks for one by itself)",
        [CF_VURL] = far || share ? "(not needed)" : cf_tail(g_cf.voice.url),
        [CF_VMODEL] = far || share ? "(not needed)" : g_cf.voice.model,
        [CF_VKEY] = far || share ? "(not needed)" : g_cf.voice.key[0] ? "******** (set)" : "(none)",
    };
    for (int i = 0; i < CF_FIELDS; i++) {
        size_t cap;
        const bool cur = i == g_cf_field;
        const int y = fy + i;
        const uint32_t bg = draw_row_bg(r, y, fx, 76, cur);
        char b[300];
        snprintf(b, sizeof(b), "%s%s", T(v[i]), cur && cf_text(&cap) ? "▏" : "");
        draw_text(r, y, fx + 2, L[i], cur ? COL_TEXT_FG : COL_DIM_FG, bg, 0, 15);
        draw_text(r, y, fx + 18, b, i == CF_ASK && g_cf.autopilot == FD_AUTO_ALL
                  ? COL_WARN_FG : COL_TEXT_FG, bg, cur ? ATTR_BOLD : 0, 57);
    }

    char help[800] = "";
    const uint32_t fg = config_help(help, sizeof(help));
    draw_lines(r, fy + 16, fx + 2, 72, 0, 4, help, fg, 0);
    draw_text(r, fy + 21, fx + 2, "↑ ↓ move   ← → change   type to edit   "
              "Enter save   Esc cancel", COL_TEXT_FG, BG_DEFAULT, 0, 73);
}
