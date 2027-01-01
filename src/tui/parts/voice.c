/* Speaking instead of typing (Ctrl+R): the program fd_voice, and where its words go.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- dictation ---- */
static void voice_say(const char *cmd, const char *val) {
    char b[400];
    const int n = snprintf(b, sizeof(b), "%s%s%s\n", cmd, val[0] ? " " : "", val);
    if (n > 0 && n < (int)sizeof(b) && write(g_voice.to, b, (size_t)n) < 0) {} /* gone: read says so */
    memset(b, 0, sizeof(b)); /* may have been a key */
}

static void voice_gone(bool ended) {
    if (g_voice.to >= 0) close(g_voice.to);
    if (g_voice.from >= 0) close(g_voice.from);
    if (g_voice.pid > 0) waitpid(g_voice.pid, NULL, ended ? 0 : WNOHANG);
    g_voice.to = g_voice.from = -1;
    g_voice.pid = 0;
    g_voice.state = V_OFF;
    g_voice.skip = 0;
    g_voice.n = 0;
    g_voice.held = false;
}

static bool voice_spawn(void) {
    if (g_voice.pid && g_voice.to < 0) voice_gone(true); /* it is just ending */
    if (g_voice.pid) return true;
    g_voice.pid = fd_helper((const char *const[]){ "fd_voice", NULL }, &g_voice.to, &g_voice.from);
    if (g_voice.pid) (void)fcntl(g_voice.from, F_SETFL, O_NONBLOCK);
    return g_voice.pid != 0;
}

static void voice_start(TuiApp *app) {
    const FdVoiceCfg *v = &g_agent.cfg.voice;
    const FdChatLlm *l = &g_agent.cfg.llm;
    const size_t host = strncmp(v->url, "https://", 8) == 0 ? strcspn(v->url + 8, "/") + 9 : 0;
    if (!voice_spawn()) { toast(app, "The speech program could not be started"); return; }
    /* an AI that gets only names and times has no use for the whole recording */
    voice_say("engine", fd_voice_engine_name(g_agent.cfg.share ? FD_VOICE_PROVIDER : fd_agent_outside(&g_agent.cfg)
                                             ? FD_VOICE_LOCAL : v->engine));
    voice_say("tls", g_agent.cfg.any_tls ? "any" : "safe");
    voice_say("host", fd_host_is(l) ? l->host : "");
    voice_say("lang", fd_arabic ? "ar" : "en");
    voice_say("file", v->file);
    voice_say("url", v->url);
    voice_say("model", v->model);
    /* the chat's key serves when both go to the same place */
    voice_say("key", v->key[0] ? v->key : host && strncmp(v->url, l->url, host) == 0 ? l->api_key : "");
    /* The agent's model leaves while the person already speaks. */
    const FdLlmState s = fd_llm_state(NULL, 0);
    g_voice.held = v->engine != FD_VOICE_PROVIDER && !g_chat_busy && !both_fit() &&
                   s != FD_LLM_OFF && s != FD_LLM_FAILED;
    if (g_voice.held) fd_llm_stop();
    voice_say(g_voice.held ? "hold" : "go", "");
    voice_say("start", "");
    g_voice.state = V_START;
    g_voice.t0 = fd_now_ms();
    g_voice.level = 0;
    g_voice.part[0] = '\0';
    app->dirty = true;
}

static void voice_cancel(void) {
    if (g_voice.state == V_OFF) return;
    voice_say("cancel", "");
    g_voice.state = V_OFF;
    g_voice.skip++;
    if (g_app.active_view == VIEW_CHAT) llm_preload();
}

static void draw_voice(TuiRenderer *r) {
    static const char *const BAR[] = { "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█" };
    char b[160];
    const int w = r->cols > 84 ? 80 : r->cols - 4;
    const int x = (r->cols - w) / 2, y = r->rows - 6;
    const bool rec = g_voice.state == V_REC;
    const long long s = (fd_now_ms() - g_voice.t0) / 1000;
    draw_panel(r, x, y, w, 4, rec ? "Listening" : g_voice.state == V_START ? "Getting ready"
               : "Writing it down", rec ? "Ctrl+R done   Esc cancel" : "Esc cancel", COL_ACCENT);
    snprintf(b, sizeof(b), "● %lld:%02lld", s / 60, s % 60);
    draw_text(r, y + 1, x + 2, b, rec ? COL_DANGER_FG : COL_DIM_FG, BG_DEFAULT, ATTR_BOLD, 10);
    for (int i = 0; rec && i < 9; i++)
        draw_text(r, y + 1, x + 9 + i, i < g_voice.level ? BAR[i < 8 ? i : 7]
                  : "·", i < g_voice.level ? COL_OK_FG : COL_LINE, BG_DEFAULT, 0, 1);
    char ub[300];
    draw_text(r, y + 1, x + 20, fd_say(g_voice_using, ub, sizeof(ub)), COL_DIM_FG, BG_DEFAULT, 0, w - 22);
    draw_text(r, y + 2, x + 2, g_voice.part[0]
              ? text_tail(g_voice.part, (size_t)(w - 5)) : rec ? "Speak now." : "", g_voice.part[0]
              ? COL_TEXT_FG : COL_DIM_FG, BG_DEFAULT, 0, w - 4);
}

static const char *mood_text(void) {
    switch (g_mood) {
        case FD_MOOD_THINK: return T("Thinking...");
        case FD_MOOD_WORK:  return T("Working on it...");
        case FD_MOOD_TALK:  return T("Here you go.");
        case FD_MOOD_HAPPY: return T("Done!");
        case FD_MOOD_ALERT:
            return g_agent.state == FD_AGENT_CONFIRM ? T("I need your OK (y/n)") : T("Something went wrong");
        case FD_MOOD_NONE:
        case FD_MOOD_IDLE:
        default:            return T("Ready.");
    }
}

static void draw_companion(TuiRenderer *r, int x0, int w, int y0, int h, bool close_up);

static void draw_chat_inspector(TuiRenderer *r, int x0, int w, int y0, int h) {
    const int stats = 6;
    if (h < stats + 9) return;
    char buf[200];
    snprintf(buf, sizeof(buf), " %s", mood_text());
    draw_text(r, y0, x0, buf, g_mood == FD_MOOD_ALERT ? COL_WARN_FG : COL_OK_FG, BG_DEFAULT, ATTR_BOLD, w);
    draw_companion(r, x0, w, y0 + 1, h - stats - 1, true);
    int y = y0 + h - stats;
    const FdAgentCfg *c = &g_agent.cfg;
    snprintf(buf, sizeof(buf), " %.31s", c->llm.model);
    draw_text(r, y++, x0, buf, COL_TEXT_FG, BG_DEFAULT, ATTR_BOLD, w);
    if (fd_llm_is(&c->llm)) snprintf(buf, sizeof(buf), T(" built-in, %s"), llm_state_text());
    else if (fd_host_is(&c->llm)) snprintf(buf, sizeof(buf), " %s", host_state_text());
    else if (fd_chat_llm_is_local(&c->llm)) snprintf(buf, sizeof(buf), "%s", T(" local"));
    else if (fd_agent_outside(c)) snprintf(buf, sizeof(buf), "%s", T(" cloud: names, times only"));
    else snprintf(buf, sizeof(buf), T(" cloud: all data, effort %s"), T(fd_agent_effort_name(c->effort)));
    draw_text(r, y++, x0, buf, COL_DIM_FG, BG_DEFAULT, 0, w);
    draw_text(r, y++, x0, c->autopilot == FD_AUTO_ALL ? " asks before nothing" : c->autopilot
              ? " asks before money, deletes" : " asks before every change",
              c->autopilot ? COL_WARN_FG : COL_DIM_FG, BG_DEFAULT, 0, w);
    snprintf(buf, sizeof(buf), T(" in %lld  out %lld"), g_agent.tok_in +
             g_agent.tok_written, g_agent.tok_out);
    draw_text(r, y++, x0, buf, COL_DIM_FG, BG_DEFAULT, 0, w);
    snprintf(buf, sizeof(buf), T(" cached %lld  replayed %d"), g_agent.tok_cached, g_agent.replays);
    draw_text(r, y++, x0, buf, COL_OK_FG, BG_DEFAULT, 0, w);
    double a1, a2, a3;
    if (fd_agent_price(&c->llm, &a1, &a2, &a3))
        snprintf(buf, sizeof(buf), T(" session $%.4f"), g_agent.usd);
    else
        snprintf(buf, sizeof(buf), "%s", T(" session cost unknown"));
    draw_text(r, y, x0, buf, COL_TEXT_FG, BG_DEFAULT, 0, w);
}

/* Blit the companion's cells. */
static void draw_companion(TuiRenderer *r, int x0, int w, int y0, int h, bool close_up) {
    if (w < 12 || h < 8) return; /* the engine clamps smaller frames */
    if (w > FD_ASCII_MAX_COLS) w = FD_ASCII_MAX_COLS;
    if (h > FD_ASCII_MAX_ROWS) h = FD_ASCII_MAX_ROWS;
    if (!g_ascii) g_ascii = fd_ascii_new(w, h);
    if (!g_ascii || !fd_ascii_resize(g_ascii, w, h)) {
        draw_text(r, y0, x0, " Not enough memory for the companion", COL_DANGER_FG, BG_DEFAULT, 0, w);
        return;
    }
    const uint32_t *const c = g_pal[1].now;
    fd_ascii_set_look(g_ascii, &(FdAsciiLook){ c[B_HAIR], c[B_TOP], c[B_TROUSERS], c[B_SKIN], c[B_BAND], g_pal[0].now[C_BG] });
    fd_ascii_set_mood(g_ascii, g_mood);
    fd_ascii_set_closeup(g_ascii, close_up);
    fd_ascii_render(g_ascii);
    const FdAsciiCell *f = fd_ascii_frame(g_ascii);
    for (int y = 0; y < h && y0 + y < r->rows; y++)
        for (int x = 0; x < w && x0 + x < r->cols; x++, f++)
            *cell_at(r, y0 + y, x0 + x) = cell_of(f->cp, 0xFF000000u | f->fg, 0xFF000000u | f->bg, 0);
    unturn(r, x0, w, y0, h);
}

static void draw_rows(TuiRenderer *r, int b, int x0, int w, int y0, int h);

/* F8: full-size companion with the agent's last words. */
static void draw_ascii_view(TuiRenderer *r, int x0, int w, int y0, int h) {
    if (g_custom) { /* she shows at once what is chosen */
        const int pw = 44;
        w = w - pw;
        draw_panel(r, x0 + w, y0, pw, h, "How she looks", NULL, COL_ACCENT);
        draw_rows(r, 1, x0 + w + 1, pw - 2, y0 + 1, h - 2);
    }
    draw_companion(r, x0, w, y0, h, false);
    const char *say = g_agent.state == FD_AGENT_IDLE && g_mood != FD_MOOD_IDLE ? g_agent.reply : "";
    const int bw = w / 3 > 24 ? w / 3 : 24;
    int n = draw_lines(r, 0, 0, bw - 4, 0, 0, say, 0, 0); /* only counted */
    if (n + 4 > h) n = h > 4 ? h - 4 : 0;
    if (n) draw_panel(r, x0, y0, bw, n + 2, mood_text(), NULL, COL_ACCENT);
    else draw_text(r, y0, x0 + 1, mood_text(), COL_ACCENT, BG_DEFAULT, ATTR_BOLD, bw);
    draw_lines(r, y0 + 1, x0 + 2, bw - 4, 0, n, say, COL_TEXT_FG, 0);
}
