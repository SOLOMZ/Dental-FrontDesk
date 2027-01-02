/* How the agent's tab looks: what was said, the answer as it comes, the companion beside it.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* A control byte in a text must not pass for a speaker mark. */
static void chat_add(FdStr *t, char who, const char *text, const char *more) {
    const char head[] = { who, '\n', '\0' };
    str_add(t, head);
    const size_t at = t->n;
    str_add(t, text);
    str_add(t, more);
    str_add(t, "\n\n");
    if (!t->oom) fd_scrub(t->p + at);
}

static const char *str_of(const FdStr *s) { return s->n ? s->p : ""; }

/* The turn as it unfolds: thoughts, lookups, and the answer word by word. All of
 * it: a text that lost its beginning would run across the screen with each word. */
static void chat_add_live(FdStr *to) {
    char t[1400];
    size_t k = 0;
    const long long s = (fd_now_ms() - g_chat_t0) / 1000;
    pthread_mutex_lock(&g_live_mx);
    const bool thinking = g_live_text.n == 0 && g_live_tool[0] == '\0';
    if (g_thoughts && g_trace.n + g_live_think.n) chat_add(to, '\3', str_of(&g_trace), str_of(&g_live_think));
    t[0] = '\0';
    if (g_next[0]) fd_chat_sbadd(t, sizeof(t), &k, T("(next: %s)\n"), text_tail(g_next, 300));
    int jobs, lanes;
    char crew[80];
    const bool split = sscanf(g_live_tool, "split %d %d", &jobs, &lanes) == 2;
    int page, pages;
    const bool see = !split && sscanf(g_live_tool, "see %d %d", &page, &pages) == 2;
    if (split) snprintf(crew, sizeof(crew), T("%d helpers look it up, %d at a time"), jobs, lanes);
    if (see) snprintf(crew, sizeof(crew), pages ? T("Reading a scan, %d of %d pages") : T("Reading a picture"), page, pages);
    fd_chat_sbadd(t, sizeof(t), &k, T("%c %s  %lld s   Esc stops"), "|/-\\"[fd_now_ms() / 250 % 4],
                  split || see ? crew : thinking && fd_llm_is(&g_agent.cfg.llm) && fd_llm_state(NULL, 0) == FD_LLM_LOADING
                  ? T("Loading the model") : g_agent.fold ? T("Summing up the conversation to make room")
                  : thinking ? T("Thinking") : strcmp(g_live_tool, "act") == 0 ||
                    strcmp(g_live_tool, "edit") == 0 || strcmp(g_live_tool, "write") == 0 ? T("Preparing the changes")
                  : g_live_tool[0] ? T("Preparing a lookup") : T("Writing"), s);
    FdStr say = { 0 };
    if (g_live_text.n && !g_agent.fold) { str_add(&say, g_live_text.p); str_add(&say, "\n"); }
    pthread_mutex_unlock(&g_live_mx);
    chat_add(to, '\2', str_of(&say), t);
    free(say.p);
}

static bool toast_on(const TuiApp *app) {
    return fd_now_ms() < app->toast_expires_ms && app->toast_msg[0];
}

static void draw_chat_view(TuiRenderer *r, int x0, int w, int y0, int h) {
    if (h < 5 || w < 12) return;
    const bool await = g_agent.state == FD_AGENT_CONFIRM;
    const int width = w - 4;

    /* The most recent messages, each of them whole. A line holding only \1, \2, \3
     * or \4 starts a message by the person, by the agent, its thoughts, or a plan. */
    static FdStr all;
    static struct { size_t lines; int width; bool thoughts; } was;
    char line[WRAP_LINE];
    size_t nlines, start = g_data.msg_count;
    const size_t avail = rows_left(h - 3); /* the input box takes three rows */
    for (size_t n = 0; start > 0 && n < 128u * 1024u;) n += strlen(g_data.msgs[--start].content);
    /* A plan (\4) must be seen whole: what was said before it shows only when
     * there is room for both, so the second round leaves that out. */
    for (bool talk = true;; talk = false) {
        all.n = 0;
        all.oom = false;
        for (size_t i = start; talk && i < g_data.msg_count; i++)
            if (g_data.msgs[i].who != '\3' || g_thoughts) chat_add(&all, g_data.msgs[i].who, g_data.msgs[i].content, "");
        if (g_chat_busy) chat_add_live(&all);
        if (await && talk && g_thoughts && g_trace.n) chat_add(&all, '\3', g_trace.p, "");
        if (await) {
            static char plan[sizeof(g_agent.plan) + 1000];
            snprintf(plan, sizeof(plan),
                          T("\4\nThe agent wants to make these changes. They were tried out and "
                            "undone again: nothing is saved yet.\n\n%s\n"
                            "[Y] accept   [N] deny%s   or write what to do instead"),
                          g_agent.plan, !g_agent.pass && g_agent.cfg.autopilot == FD_AUTO_OFF
                          ? T("   [A] accept, and stop asking about routine changes") : "");
            str_add(&all, plan);
        }
        if (all.n == 0) {
            const char *d, *nm;
            str_add(&all, T(
                "Ask for anything the front office does: booking, insurance, "
                "treatment plans, perio charts, billing, claims, recalls, stock.\n\n"
                "Every change is tried out first and shown to you as old -> new; you accept "
                "or deny it. The settings (O) say when to ask.\n\n"
                "Write @ and a path to let it read and change a file or folder of this computer: "
                "@C:/Letters. Tab completes it; F opens folders for good.\n\n"
                "Ctrl+R lets you speak instead of typing.\n\nReady-made tasks (type it, then Enter):\n"));
            static char tasks[4096]; /* the clinic's own are files: not for every picture */
            static int64_t when;
            static bool ar;
            size_t k = 0;
            if (!tasks[0] || ar != fd_arabic || fd_now_ms() - when > 2000) {
                for (size_t i = 0; (nm = fd_agent_routine(g_data.store, i, &d)) != NULL; i++)
                    fd_chat_sbadd(tasks, sizeof(tasks), &k, " %c%c  %-10s %s\n", i < 9 ? '/' : ' ',
                                  i < 9 ? (int)('1' + i) : ' ', nm, T(d));
                when = fd_now_ms();
                ar = fd_arabic;
            }
            str_add(&all, tasks);
            str_add(&all, T("\n/reset new conversation   /resume the last one   /history all   /memory what it remembers   /config settings\n"));
        }
        size_t at = 0;
        nlines = 0;
        for (Wrap t = { str_of(&all), 0 }; wrap_line(&t, width, line); nlines++) if (line[0] == '\4') at = nlines;
        if (!await || !talk || nlines - at <= avail) break;
    }

    /* scrolled up: what comes below leaves the lines being read where they are */
    if (g_data.chat_scroll && nlines > was.lines && was.width == width && was.thoughts == g_thoughts)
        g_data.chat_scroll += nlines - was.lines;
    was.lines = nlines;
    was.width = width;
    was.thoughts = g_thoughts;
    size_t maxscroll = nlines > avail ? nlines - avail : 0;
    if (g_data.chat_scroll > maxscroll) g_data.chat_scroll = maxscroll;
    const size_t end = nlines - g_data.chat_scroll;
    const size_t top = end > avail ? end - avail : 0;
    static const char *const WHO[] = { "", "You", "Agent", "Thoughts", "Your decision" };
    /* plan: '[' an operation, 'x' a delete, '>' what changes, '=' what stays.
     * Of a file "- " goes and "+ " comes; five blanks go on with the line above. */
    char who = 0, plan = 0;
    Wrap t = { str_of(&all), 0 };
    for (size_t li = 0; li < end && wrap_line(&t, width, line); li++) {
        const char *l = line;
        const char c = l[0];
        if (c >= '\1' && c <= '\4') who = c;
        if (who == '\4') plan = c == '[' ? '[' : c == '\0' ? 0 : strncmp(l, "    ", 4) != 0 ? plan
                          : l[4] == ' ' ? l[5] == ' ' ? '=' : plan : strncmp(l + 4, "- ", 2) == 0 ||
                            strncmp(l + 4, T("deletes "), strlen(T("deletes "))) == 0 ? 'x' : '>';
        if (li < top) continue;
        const int y = y0 + (int)(li - top);
        const uint32_t tint = who == '\1' || who == '\4' ? COL_WARN_FG : who == '\3' ? COL_LINE : COL_ACCENT;
        if (c >= '\1' && c <= '\4') {
            draw_text(r, y, x0 + 1, WHO[(int)c], who == '\3' ? COL_DIM_FG : tint,
                      BG_DEFAULT, ATTR_BOLD, width);
            continue;
        }
        if (who && c) draw_text(r, y, x0 + 1, "▎", tint, BG_DEFAULT, 0, 1);
        const bool tool = who == '\3' && strncmp(l, "●", 3) == 0;
        draw_raw(r, y, x0 + 3, l,
                 tool ? COL_ACCENT : who == '\3' || plan == '=' ? COL_DIM_FG : plan == 'x' ? COL_DANGER_FG
                  : plan == '>' ? COL_OK_FG : COL_TEXT_FG, BG_DEFAULT, plan == '[' ? ATTR_BOLD : 0, width);
    }

    char note[80] = "";
    if (g_data.chat_scroll) snprintf(note, sizeof(note), T("more lines: ↑ %zu   ↓ %zu"), top, g_data.chat_scroll);
    else if (top) snprintf(note, sizeof(note), T("↑ %zu more lines"), top);
    const int iy = y0 + h - 3;
    /* a notice goes into the border: over neither the answer nor the line below */
    draw_panel(r, x0, iy, w, 3, toast_on(&g_app) ? g_app.toast_msg : "", note,
               g_data.chat_edit ? COL_ACCENT : COL_LINE);
    char inbuf[2100];
    /* a long message shows its end, where the typing happens */
    const size_t il = strlen(g_data.chat_input), room = rows_left(w - 6);
    const char *shown = text_tail(g_data.chat_input, 2000);
    for (size_t cols = fd_cols(shown); cols > room;) cols -= (size_t)fd_width(fd_utf8(&shown));
    snprintf(inbuf, sizeof(inbuf), "%s%s", shown,
             g_data.chat_edit ? "▏" : il ? "" : await ? T("Y accept, N deny, or I to write "
             "what to do instead") : T("Press I to write, Ctrl+R to speak"));
    draw_raw(r, iy + 1, x0 + 2, inbuf,
              g_data.chat_edit || il ? COL_TEXT_FG : COL_DIM_FG, BG_DEFAULT, 0, w - 4);
    if (g_data.chat_edit && !il)
        draw_text(r, iy + 1, x0 + 4, "Write here, then Enter. Ctrl+R to speak",
                  COL_DIM_FG, BG_DEFAULT, 0, w - 6);
}
