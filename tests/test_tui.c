/* test_tui.c - uses the interface the way a person does: keys in, then a look
 * at the screen and at the database.
 *
 * test_tui DB ROWS COLS KEYS   prints the screen after those keys instead. */
#define main fd_tui_main
#include "../src/tui/fd_tui.c"
#undef main
#define FAKE_LLM "build/run/llm_tui"
#include "fake_server.h"

static int g_fail;
#define CHECK(c, name) do { const bool ok_ = (c); g_fail += !ok_; \
    printf("%s %s\n", ok_ ? "ok  " : "FAIL", name); } while (0)

/* "book<tab>12<enter>": plain characters and <named> keys. */
static void keys(const char *k) {
    static const struct { const char *name, *seq; } N[] = {
        { "up", "\x1b[A" }, { "down", "\x1b[B" }, { "right", "\x1b[C" },
        { "left", "\x1b[D" }, { "home", "\x1b[H" }, { "end", "\x1b[F" },
        { "pgup", "\x1b[5~" }, { "pgdn", "\x1b[6~" }, { "esc", "\x1b" },
        { "enter", "\r" }, { "tab", "\t" }, { "btab", "\x1b[Z" }, { "bs", "\x7f" },
        { "^c", "\x03" }, { "^r", "\x12" }, { "^k", "\x0b" }, { "^l", "\x0c" }, { "^s", "\x13" }, { "^x", "\x18" },
        { "^u", "\x15" }, { "f1", "\x1bOP" }, { "f2", "\x1b[12~" }, { "f3", "\x1bOR" },
        { "f4", "\x1b[14~" }, { "f5", "\x1b[15~" }, { "f6", "\x1b[17~" },
        { "f7", "\x1b[18~" }, { "f8", "\x1b[19~" }, { "f9", "\x1b[20~" },
        { "f10", "\x1b[21~" }, { "f11", "\x1b[23~" }, { "f12", "\x1b[24~" } };
    while (*k) {
        size_t i = 0, l = strcspn(k, ">");
        for (; *k == '<' && i < sizeof(N) / sizeof(N[0]); i++)
            if (strlen(N[i].name) == l - 1 && strncmp(k + 1, N[i].name, l - 1) == 0) break;
        if (*k == '<' && i < sizeof(N) / sizeof(N[0])) {
            tui_feed_bytes(&g_app, N[i].seq, (ssize_t)strlen(N[i].seq));
            k += l + 1;
        } else {
            tui_feed_bytes(&g_app, k++, 1);
        }
    }
}

static const char *screen(void) { /* the frame as text */
    static char s[200 * 400 * 4];
    const TuiRenderer *r = &g_app.renderer;
    size_t n = 0;
    tui_layout_and_draw(&g_app);
    for (size_t i = 0; i < (size_t)r->rows * r->cols; i++) {
        if (r->back[i].codepoint != FD_HALF) n += fd_utf8_put(r->back[i].codepoint, s + n);
        if (i % r->cols == r->cols - 1u) s[n++] = '\n';
    }
    s[n] = '\0';
    return s;
}

static bool sees(const char *t) { return strstr(screen(), t) != NULL; }

static const char *db(const char *sql) { /* the first value of a query */
    static char b[4096];
    bool cut;
    if (fd_store_rows(g_data.store, sql, NULL, b, sizeof(b), &cut) != FD_OK) return b;
    const char *v = strchr(b, '\n');
    return v ? v + 1 : "(none)";
}

static bool is(const char *sql, const char *want) {
    const char *got = db(sql);
    if (strcmp(got, want) != 0) printf("     got \"%s\", wanted \"%s\"\n", got, want);
    return strcmp(got, want) == 0;
}

__attribute__((format(printf, 1, 2)))
static bool act(const char *fmt, ...) { /* straight into the store, to set a scene */
    char res[512], json[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(json, sizeof(json), fmt, a);
    va_end(a);
    const bool ok = fd_desk_act(g_data.store, json, res, sizeof(res));
    if (!ok) printf("     %s\n", res);
    return ok;
}

static bool start(const char *path, int rows, int cols) {
    FdAgentCfg cfg;
    memset(&g_app, 0, sizeof(g_app));
    memset(&g_data, 0, sizeof(g_data));
    g_data.store = fd_store_sqlite_open(path);
    if (!g_data.store) return false;
    g_app.store = g_data.store;
    g_app.running = true;
    g_app.selected_appt_id = -1;
    g_app.last_input_ms = fd_now_ms();
    g_app.staff = fd_staff_count(g_data.store);
    g_data.lock_ms = lock_setting();
    look_load(g_data.store);
    fd_agent_cfg_load(g_data.store, NULL, &cfg);
    fd_agent_init(&g_agent, g_data.store, &cfg);
    tui_refresh(&g_app);
    return renderer_alloc(&g_app.renderer, rows, cols);
}

static char g_day[16]; /* tomorrow */

static void test_patients(void) {
    keys("n<enter>");
    CHECK(sees("New patient"), "N opens the form");
    keys("<^s>");
    CHECK(sees("Name is needed"), "an empty name is refused");
    keys("Doe, Jane<tab>12<tab><^s>");
    CHECK(g_app.active_modal == MODAL_FORM && is("SELECT count(*) FROM patients", "0"),
          "a two-digit phone number is refused, nothing is stored");
    keys("<up><^u>+20 100 555 0199<tab>1990-02-30<^s>");
    CHECK(sees("Birth date must be a date like"), "30 February is refused");
    keys("<^u>1990-02-28<tab>penicillin<enter>");
    CHECK(g_app.active_modal == MODAL_NONE &&
              is("SELECT name||phone||dob||allergies FROM patients",
                 "Doe, Jane+20 100 555 01991990-02-28penicillin"), "saved on the last line");
    keys("nDoe, Jane<^s>");
    CHECK(sees("already on file") && is("SELECT count(*) FROM patients", "1"),
          "a second patient of the same name is questioned");
    keys("<enter>");
    CHECK(is("SELECT count(*) FROM patients", "2"), "and saved when confirmed");
    keys("nJos\xC3\xA9 Ñu\xC3\xB1\xC3\xBA<bs><bs>ez<^s>");
    CHECK(is("SELECT name FROM patients WHERE patient_id=(SELECT max(patient_id) FROM "
             "patients)", "Jos\xC3\xA9 Ñuez"), "accents typed, and deleted whole");
    keys("nNobody<esc>");
    CHECK(is("SELECT count(*) FROM patients", "3"), "Esc saves nothing");
}

static void test_booking(void) {
    char k[300], sql[200];
    keys("bDoe, J<tab>");
    CHECK(sees("Doe, Jane #1001; Doe, Jane #1002") || (keys("<up>"), sees("#1001; Doe")),
          "two patients match: both are named");
    snprintf(k, sizeof(k), "<^u>#1001<tab><^u>%s<tab><^u>09:00<tab><^u>2<^s>", g_day);
    keys(k);
    snprintf(sql, sizeof(sql), "SELECT strftime('%%Y-%%m-%%d %%H:%%M',start_utc,'unixepoch',"
             "'localtime')||' '||operatory_id||' '||patient_id FROM appointments");
    snprintf(k, sizeof(k), "%s 09:00 2 1001", g_day);
    CHECK(is(sql, k), "booked at that clinic time, in that room, for #1001");
    CHECK(g_data.day_off == 1 && sees("Tomorrow") && sees("09:00") && sees("Doe, Jane"),
          "the board jumps to that day");
    snprintf(k, sizeof(k), "b<^u>#1002<tab><^u>%s<tab><^u>09:15<tab><^u>2<^s>", g_day);
    keys(k);
    CHECK(sees("operatory 2 is taken then") && sees("09:15") &&
              is("SELECT count(*) FROM appointments", "1"),
          "a taken room is refused, the form stays as typed");
    keys("<^u>3<tab><^u>9<^s>");
    CHECK(is("SELECT count(*) FROM appointments", "2"), "another room and provider is fine");
    keys("<home><right>");
    CHECK(g_data.appt_count == 2 && g_data.day_off == 1, "Home is today, right is tomorrow");
    keys("/D01<enter>");
    CHECK(g_data.filter_on && sees("only \"D01\""), "/ narrows the board");
    keys("<esc>");
    CHECK(!g_data.filter_on, "Esc shows everything again");
    keys("bdoe<tab><^u>2020-01-01<^s>");
    CHECK(sees("Several patients match"), "an unclear name is not guessed");
    keys("<^u>#1002<^s>");
    CHECK(sees("already passed") && is("SELECT count(*) FROM appointments", "2"),
          "a time in the past is questioned");
    keys("<esc>");
}

/* Runs what the main loop does until the model or the dictation rests. */
static bool settle(const char *until) {
    bool seen = false;
    for (int i = 0; i < 600 && (g_chat_busy || g_voice.state); i++) {
        usleep(20000);
        tui_poll_chat(&g_app);
        voice_pump(&g_app);
        if (until && !seen) seen = sees(until);
    }
    return until ? seen : !g_chat_busy && !g_voice.state;
}

#define SSE(json) "data: " json "\n\n"
#define ACT_SSE(phone) \
    SSE("{\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":9}}}") \
    SSE("{\"type\":\"content_block_start\",\"content_block\":{\"type\":\"thinking\"," \
        "\"thinking\":\"\"}}") \
    SSE("{\"type\":\"content_block_delta\",\"delta\":{\"thinking\":\"She has a new \"}}") \
    SSE("{\"type\":\"content_block_delta\",\"delta\":{\"thinking\":\"number.\"}}") \
    SSE("{\"type\":\"content_block_stop\"}") \
    SSE("{\"type\":\"content_block_start\",\"content_block\":{\"type\":\"text\",\"text\":\"\"}}") \
    SSE("{\"type\":\"content_block_delta\",\"delta\":{\"text\":\"I will change it.\"}}") \
    SSE("{\"type\":\"content_block_stop\"}") \
    SSE("{\"type\":\"content_block_start\",\"content_block\":{\"type\":\"tool_use\",\"id\":\"a\"," \
        "\"name\":\"act\",\"input\":{}}}") \
    SSE("{\"type\":\"content_block_delta\",\"delta\":{\"partial_json\":\"{\\\"ops\\\":[{\\\"op\\\":" \
        "\\\"update_patient\\\",\\\"id\\\":1001,\\\"expect\\\":{\\\"name\\\":\\\"Doe, Jane\\\"},\\\"set\\\":{\\\"phone\\\":\\\"" phone "\\\"}}]}\"}}") \
    SSE("{\"type\":\"content_block_stop\"}") \
    SSE("{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}") \
    SSE("{\"type\":\"message_stop\"}")
#define SAY_SSE(text) \
    SSE("{\"type\":\"content_block_start\",\"content_block\":{\"type\":\"text\",\"text\":\"\"}}") \
    SSE("{\"type\":\"content_block_delta\",\"delta\":{\"text\":\"" text "\"}}") \
    SSE("{\"type\":\"content_block_stop\"}") \
    SSE("{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}") \
    SSE("{\"type\":\"message_stop\"}")

#define TOOL_SSE(name, json) \
    SSE("{\"type\":\"content_block_start\",\"content_block\":{\"type\":\"tool_use\",\"id\":\"a\"," \
        "\"name\":\"" name "\",\"input\":{}}}") \
    SSE("{\"type\":\"content_block_delta\",\"delta\":{\"partial_json\":\"" json "\"}}") \
    SSE("{\"type\":\"content_block_stop\"}") \
    SSE("{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}") \
    SSE("{\"type\":\"message_stop\"}")

static void test_agent_tab(void) {
    static const char *const YES[] = { ACT_SSE("+20 100 555 7777"), SAY_SSE("It is changed.") };
    static const char *const NO[] = { ACT_SSE("+20 100 555 8888"), SAY_SSE("I left it.") };
    static const char PHONE[] = "SELECT phone FROM patients WHERE patient_id=1001";
    FdChatLlm *l = &g_agent.cfg.llm, was = *l;
    l->anthropic = true;
    l->timeout_s = 20;
    g_agent.cfg.cache = false;
    int st;
    snprintf(l->url, sizeof(l->url), "http://127.0.0.1:9/v1/messages"); /* nobody there */
    keys("<f7>1<enter>");
    CHECK(!g_chat_busy || strcmp(g_data.msgs[0].content, "1") == 0, "a digit there is text, not a task");
    for (int i = 0; i < 50 && g_chat_busy; i++) { keys("<esc>"); settle(NULL); }
    keys("/reset<enter>");
    pid_t p = serve(YES, 2, false, NULL, l->url, sizeof(l->url));
    keys("<f1><f7>her number is new<enter>");
    CHECK(g_chat_busy && sees("Esc stops") && sees("her number is new"), "a request is on its way");
    CHECK(settle("She has a new"), "the thoughts show while they come");
    CHECK(g_agent.state == FD_AGENT_CONFIRM && sees("nothing is saved yet") &&
          sees("update patient: id 1001, phone \"+20 100 555 7777\"") && sees("I will change it.") &&
          sees("phone +20 100 555 0199 -> +20 100 555 7777") && sees("[Y] accept") &&
          is(PHONE, "+20 100 555 0199"), "it shows old -> new and waits");
    renderer_free(&g_app.renderer);
    (void)renderer_alloc(&g_app.renderer, 24, 80);
    CHECK(sees("nothing is saved yet") && sees("[1] update") && sees("[Y] accept"), "whole at 80x24 too");
    renderer_free(&g_app.renderer);
    (void)renderer_alloc(&g_app.renderer, 40, 120);
    CHECK(!g_data.chat_edit, "the line makes way for Y and N");
    keys("y");
    CHECK(g_agent.state == FD_AGENT_CONFIRM, "a Y that was on its way before the plan does not count");
    g_plan_ms = 0;
    keys("y");
    CHECK(settle(NULL) && is(PHONE, "+20 100 555 7777") && sees("It is changed.") &&
          sees("Thought for") && sees("number.") && sees("You accepted this"),
          "Y saves it; thoughts and changes stay in the conversation");
    CHECK(g_data.chat_edit, "and the line is open again");
    keys("<esc>t");
    CHECK(!sees("Thought for") && sees("It is changed."), "T hides the thoughts");
    keys("t");
    waitpid(p, &st, 0);
    p = serve(NO, 2, false, NULL, l->url, sizeof(l->url));
    keys("i");
    CHECK(!g_data.chat_input[0], "I only opens the line");
    keys("once more<enter>");
    settle(NULL);
    keys("n");
    CHECK(settle(NULL) && is(PHONE, "+20 100 555 7777") && sees("I left it.") &&
          sees("You denied this"), "N saves nothing");
    waitpid(p, &st, 0);
    static const char *const HALF[] = { SSE("{\"type\":\"content_block_start\",\"content_block\":{"
        "\"type\":\"text\",\"text\":\"\"}}") SSE("{\"type\":\"content_block_delta\",\"delta\":{"
        "\"text\":\"Well, let me\"}}") };
    p = serve(HALF, 1, true, NULL, l->url, sizeof(l->url));
    keys("tell me a lot<enter>");
    for (int i = 0; i < 200 && !sees("Well, let me"); i++) usleep(20000);
    CHECK(sees("Well, let me") && g_chat_busy, "words show before the answer is complete");
    const int64_t t0 = fd_now_ms();
    keys("<esc>");
    CHECK(settle(NULL) && fd_now_ms() - t0 < 2000 && sees("Stopped."), "Esc stops it");
    const size_t said = g_data.msg_count;
    keys("<esc>1");
    CHECK(!g_chat_busy && g_data.msg_count == said && g_app.active_view == VIEW_TODAY_BOARD,
          "with the line closed a digit is a tab, as everywhere");
    keys("<f7><esc>6<f7><esc>/<bs>");
    CHECK(!g_chat_busy && g_data.msg_count == said && !g_data.chat_input[0], "no single key starts a task");
    keys("/1<enter>");
    CHECK(g_chat_busy && strcmp(g_data.msgs[g_data.msg_count - 1].content, "/morning") == 0,
          "/1 and Enter does");
    keys("<esc>");
    settle(NULL);
    kill(p, SIGKILL);
    waitpid(p, &st, 0);
    fd_agent_reset(&g_agent);
    *l = was;
    keys("<f1>");
}

static void auto_wait(void) { /* as the main loop does, which looks once a second */
    for (int i = 0; i < 150 && !g_auto.t.auto_id; i++, usleep(10000)) auto_tick(&g_app);
}

static const char *auto_state(void) {
    static FdAuto t[8];
    size_t n = 0;
    return fd_auto_list(g_data.store, t, 8, &n) == FD_OK && n ? t[n - 1].state : "";
}

static void test_auto(void) {
    static const char *const CALL[] = { ACT_SSE("+20 100 555 9999"), SAY_SSE("It is changed.") }, *const WORD[] = { SAY_SSE("All is well.") };
    static const char PHONE[] = "SELECT phone FROM patients WHERE patient_id=1001";
    static const char *const HALF[] = { SSE("{\"type\":\"content_block_start\",\"content_block\":{\"type\":\"text\",\"text\":\"\"}}")
        SSE("{\"type\":\"content_block_delta\",\"delta\":{\"text\":\"Well, let me\"}}") };
    FdChatLlm *l = &g_agent.cfg.llm, was = *l;
    char k[200], used[400], talk[400] = "", now[400] = "";
    int st;
    l->anthropic = true;
    l->timeout_s = 20;
    keys("<f1>aAutomated<enter>");
    CHECK(sees("New automated task"), "A, Automated tasks");
    keys("<enter>/nothing<^s>");
    CHECK(g_app.active_modal == MODAL_FORM && sees("no ready-made task of that name"), "a task that there is not");
    keys("<^u>call the lab<tab><^u>2020-01-01<^s>");
    CHECK(g_app.active_modal == MODAL_FORM && sees("already passed"), "once, in the past, is never");
    snprintf(k, sizeof(k), "<^u>%s<tab><^u>08:15<tab><^u>20<tab><right><^s>", g_day);
    keys(k);
    keys("aAutomated<enter>");
    snprintf(k, sizeof(k), "%s 08:15 daily  call the lab", g_day);
    CHECK(sees(k), "set for tomorrow, and every day after");
    keys("2");
    CHECK(sees("Change it") && !sees("What came of it"), "what can be done with it");
    keys("1");
    CHECK(sees("call the lab") && sees("08:15") && sees("20") && sees("daily"), "as it was set");
    keys("<esc>aAutomated<enter>22");
    CHECK(strcmp(auto_state(), "") == 0 && !sees("call the lab"), "deleted");

    FdAuto t = { .what = "her number is new", .due_utc = time(NULL) - 5, .minutes = 10 };
    pid_t p = serve(CALL, 2, false, NULL, l->url, sizeof(l->url));
    CHECK(fd_talk_list(g_data.store, talk, sizeof(talk)), "a person has talked to it");
    CHECK(fd_auto_save(g_data.store, &t) == FD_OK, "one is due");
    keys("<f7>she has a");
    auto_wait();
    CHECK(!g_auto.t.auto_id, "but not while somebody writes to the agent");
    keys("<^u><f1><^l>");
    auto_wait();
    CHECK(g_chat_busy && g_app.active_modal == MODAL_LOCK_SCREEN && !sees("her number"), "it begins behind the locked screen, which does not say what");
    CHECK(settle(NULL) && g_agent.state == FD_AGENT_CONFIRM && is(PHONE, "+20 100 555 7777"), "a change waits for a person");
    g_auto.until = fd_now_ms() - 1;
    auto_tick(&g_app);
    auto_tick(&g_app);
    CHECK(strcmp(auto_state(), "asks") == 0 && g_agent.state == FD_AGENT_CONFIRM, "however long that takes");
    unlock(&g_app);
    keys("<f2>");
    CHECK(sees("the agent waits for your OK: her number is new"), "the alerts say so");
    keys("<enter>");
    CHECK(g_app.active_view == VIEW_CHAT && sees("-> +20 100 555 9999"), "Enter there leads to the plan");
    g_plan_ms = 0;
    keys("y");
    CHECK(settle(NULL) && is(PHONE, "+20 100 555 9999") && strcmp(auto_state(), "done") == 0 && !g_auto.t.auto_id, "Y saves it, and it is done");
    (void)fd_talk_list(g_data.store, now, sizeof(now));
    CHECK(strcmp(now, talk) == 0, "/resume still means what a person talked about");
    CHECK(served(p), "two questions");
    keys("<f1>aAutomated<enter>22");
    CHECK(sees("her number is new") && sees("done") && sees("It is changed."), "what came of it can be read later");
    keys("<esc>aAutomated<enter>23");

    p = serve(WORD, 1, false, NULL, l->url, sizeof(l->url)); /* this one people used; the one of the settings is not there */
    snprintf(used, sizeof(used), "%s other-model", l->url);
    for (int i = 0; i < 9; i++) fd_used_add(g_data.store, used);
    snprintf(l->url, sizeof(l->url), "http://127.0.0.1:9/v1/messages");
    t.due_utc = time(NULL) - 5;
    CHECK(fd_auto_save(g_data.store, &t) == FD_OK, "another one");
    auto_wait();
    CHECK(settle(NULL) && strcmp(auto_state(), "done") == 0 && strcmp(l->url, "http://127.0.0.1:9/v1/messages") == 0,
          "the model used most does it when the chosen one does not answer, and that stays the chosen one");
    keys("<f7>");
    CHECK(sees("Asked instead: other-model") && sees("All is well."), "and it is said which");
    CHECK(served(p), "one question");
    act("{\"op\":\"update_patient\",\"id\":1001,\"set\":{\"phone\":\"+20 100 555 7777\"}}");
    keys("<f1>aAutomated<enter>23");

    p = serve(HALF, 1, true, NULL, l->url, sizeof(l->url));
    t.due_utc = time(NULL) - 5;
    CHECK(fd_auto_save(g_data.store, &t) == FD_OK, "a last one");
    auto_wait();
    for (int i = 0; i < 300 && !g_live_text.n; i++) usleep(10000);
    auto_tick(&g_app);
    CHECK(g_chat_busy, "there is time left");
    g_auto.until = fd_now_ms() - 1;
    auto_tick(&g_app);
    CHECK(settle(NULL) && strcmp(auto_state(), "time up") == 0, "when its time is over the model is stopped");
    kill(p, SIGKILL);
    waitpid(p, &st, 0);
    keys("<f1>aAutomated<enter>23");
    fd_agent_reset(&g_agent);
    chat_clear();
    *l = was;
    keys("<f1>");
}

/* The lists are read again while a menu is open: what is picked is for the visit it named. */
static void test_menu_visit(void) {
    CHECK(act("{\"op\":\"add_patient\",\"name\":\"Menu, One\"}") && act("{\"op\":\"add_patient\",\"name\":\"Menu, Two\"}"), "two more");
    char js[300];
    for (int i = 0; i < 2; i++) {
        snprintf(js, sizeof(js), "{\"op\":\"add_appointment\",\"patient_name\":\"Menu, %s\",\"date\":\"%s\",\"time\":\"%s\",\"operatory\":4,\"provider\":9}",
                 i ? "Two" : "One", g_day, i ? "17:00" : "16:00");
        CHECK(act("%s", js), "a visit each");
    }
    const fd_id_t two = strtoll(db("SELECT max(appt_id) FROM appointments"), NULL, 10), one = two - 1;
    char gone[160], state[200], back[160];
    snprintf(gone, sizeof(gone), "UPDATE appointments SET start_utc=start_utc-864000,end_utc=end_utc-864000 WHERE appt_id=%lld", (long long)two);
    snprintf(back, sizeof(back), "DELETE FROM appointments WHERE appt_id>=%lld", (long long)one);
    snprintf(state, sizeof(state), "SELECT (SELECT count(*) FROM appointments WHERE visit_state=7)||' '||(SELECT count(*) FROM appointments WHERE ins_state=2)");
    static char was[64];
    for (int i = 0; i < 2; i++) {
        tui_refresh(&g_app);
        g_app.selected_appt_id = two;
        snprintf(was, sizeof(was), "%s", db(state));
        keys(i ? "v" : "x");
        CHECK(sees("Menu, Two"), "the menu names its visit");
        fd_store_exec(g_data.store, gone, NULL, 0, NULL, NULL, 0); /* another desk moves it */
        tui_refresh(&g_app);
        keys(i ? "verified<enter>" : "cancel<enter>");
        CHECK(is(state, was) && strstr(g_app.toast_msg, "changed elsewhere"), "no other visit gets what was picked for it");
        gone[strcspn(gone, "-")] = '+', *strrchr(gone, '-') = '+'; /* and back */
        fd_store_exec(g_data.store, gone, NULL, 0, NULL, NULL, 0);
        *strchr(gone, '+') = '-', *strchr(gone, '+') = '-';
    }
    fd_store_exec(g_data.store, back, NULL, 0, NULL, NULL, 0);
    fd_store_exec(g_data.store, "DELETE FROM patients WHERE name LIKE 'Menu, %'", NULL, 0, NULL, NULL, 0);
    tui_refresh(&g_app);
}

static void test_visit(void) {
    CHECK(act("{\"op\":\"set_stock\",\"item\":\"Gloves M\",\"qty\":3,\"unit\":\"box\","
              "\"reorder_at\":2,\"target\":10}") &&
              act("{\"op\":\"set_kit\",\"code\":\"D6010\",\"item\":\"Gloves M\",\"qty\":1}"),
          "stock and kit set up");
    g_app.selected_appt_id = 1;
    keys("t<^u>D6010<^s>");
    CHECK(is("SELECT procedure_code||preauth_required FROM appointments WHERE appt_id=1",
             "D60101"), "T changes the procedure, a major one needs approval");
    keys("<enter><enter>");
    CHECK(is("SELECT visit_state FROM appointments WHERE appt_id=1", "2"), "two steps on");
    keys("<enter>");
    CHECK(sees("Not approved yet") &&
              is("SELECT visit_state FROM appointments WHERE appt_id=1", "2"),
          "no seat without approval or waiver");
    keys("1");
    CHECK(is("SELECT financial_waiver_signed FROM appointments WHERE appt_id=1", "1"),
          "1 signs the waiver");
    keys("<enter><enter><enter>");
    CHECK(is("SELECT visit_state FROM appointments WHERE appt_id=1", "5") &&
              is("SELECT qty FROM inventory", "2"), "completed, the gloves came off the shelf");
    CHECK(g_app.stock_alert_cnt == 1 && strstr(g_app.toast_msg, "Gloves M"),
          "and running low is announced");
    keys("xcheck<enter>");
    CHECK(is("SELECT visit_state FROM appointments WHERE appt_id=1", "5"),
          "a menu entry that is not there does nothing");
    keys("<esc><esc>");
    g_app.selected_appt_id = 2;
    keys("xno<enter>");
    CHECK(is("SELECT visit_state FROM appointments WHERE appt_id=2", "6"),
          "X, typed to No-show");
    keys("m<^s>");
    CHECK(sees("no phone number"), "a text without a number is questioned");
    keys("<enter><f5><enter>");
    CHECK(sees("I have sent it myself") && sees("Connect a service") && !sees("Look at it and send it"), "no service: only by hand");
    keys("<enter><enter>");
    CHECK(is("SELECT done FROM outbox_jobs", "1") && g_data.job_count == 0,
          "queued, then ticked off in the outbox");
}

static void answered(pid_t p) { /* what the thread brings, as in the main loop */
    CHECK(served(p), "asked as often as expected");
    for (int i = 0; i < 500 && atomic_load(&g_send.state) == 1; i++) usleep(10000);
    send_tick(&g_app);
    send_tick(&g_app);
}

static void test_sending(void) {
    #define HTTP(code, body) "HTTP/1.1 " code " X\r\nConnection: close\r\n\r\n" body
    char url[100], b[300];
    static const char *const TEXTS[] = { HTTP("500", "{}"), HTTP("201", "{\"sid\":\"SM1\"}") };
    static const char *const EDI[] = { HTTP("200", "{\"x12\":\"ISA*00*          *00*          *ZZ*STEDI          *ZZ*CLINIC         "
        "*261229*1200*^*00501*000000001*0*P*:~EB*1*IND*35~EB*F*IND*35***29*1250*****Y~\"}") };
    keys("<esc><f1>");
    CHECK(act("{\"op\":\"add_patient\",\"name\":\"Sent, Sam\",\"phone\":\"0100 555 0199\",\"dob\":\"1985-06-07\"}") &&
          act("{\"op\":\"add_appointment\",\"patient_id\":%s,\"date\":\"%s\",\"time\":\"20:00\",\"operatory\":2,\"provider\":1,"
              "\"duration_min\":30,\"procedure\":\"Check\"}", db("SELECT max(patient_id) FROM patients"), g_day), "a visit");
    const long long v = atoll(db("SELECT max(appt_id) FROM appointments"));
    CHECK(act("{\"op\":\"queue_message\",\"id\":%lld,\"kind\":\"sms\",\"text\":\"See you\"}", v), "a text on the list");
    pid_t p = serve(TEXTS, 2, false, "build/run/tui-send.txt", url, sizeof(url));
    url[strcspn(url + 8, "/") + 8] = '\0';
    keys("aText messages: the<enter>");
    CHECK(sees("BAA"), "first the agreement");
    keys("AC1<enter>secret-token<enter>+14155550100<enter><^u>20<enter>");
    CHECK(sees("+14155550100") && !sees("secret-token"), "the account; its key is not shown");
    snprintf(b, sizeof(b), "%s<enter>", url);
    keys(b);
    CHECK(g_app.active_modal == MODAL_NONE && fd_setting_get(g_data.store, "sms_key", b, sizeof(b)) && strcmp(b, "secret-token") == 0, "set up");
    keys("<f5><enter>");
    CHECK(sees("Look at it and send it") && !sees("Connect a service"), "now it can be sent");
    keys("<enter>");
    CHECK(sees("Text message to Sent, Sam") && sees("0100 555 0199") && sees("See you"), "all that goes out is there to read");
    keys("<^s>");
    CHECK(sees("has not agreed") && !atomic_load(&g_send.state) && is("SELECT max(attempts) FROM outbox_jobs WHERE done=0", "0"), "not without a yes");
    keys("<tab><right><^s>");
    CHECK(sees("It goes to +201005550199") && !atomic_load(&g_send.state), "the number as it will be dialled, before it goes");
    keys("<enter>");
    CHECK(atomic_load(&g_send.state) == 1 && is("SELECT max(attempts) FROM outbox_jobs WHERE done=0", "1"), "the mark is made before it is sent");
    for (int i = 0; i < 500 && atomic_load(&g_send.state) == 1; i++) usleep(10000);
    send_tick(&g_app);
    CHECK(strstr(g_app.toast_msg, "NOT SURE") && g_data.job_count == 1 && sees("may have been sent") &&
          is("SELECT max(attempts) FROM outbox_jobs WHERE done=0", "1"), "unclear: it stays, with a warning, and is not sent again");
    keys("<enter><enter>");
    CHECK(sees("may have arrived") && is("SELECT text_ok FROM patients ORDER BY patient_id DESC LIMIT 1", "1"), "that is said again; the yes is remembered");
    keys("<^s><enter>");
    answered(p);
    CHECK(strstr(g_app.toast_msg, "on its way") && g_data.job_count == 0 &&
          is("SELECT detail FROM audit_log WHERE action='TEXT_SENT'", "job=2 SM1"), "sent, off the list, in the log without a name");

    CHECK(act("{\"op\":\"queue_message\",\"id\":%lld,\"kind\":\"edi\",\"text\":\"Eligibility check\"}", v), "a question on the list");
    keys("aInsurance checks<enter><right><enter>1999999985<enter>k9<enter><^s>");
    CHECK(sees("That is no NPI"), "a wrong NPI is noticed");
    p = serve(EDI, 1, false, "build/run/tui-send.txt", url, sizeof(url));
    snprintf(b, sizeof(b), "<up><up><bs>4<tab><tab>%s<^s>", url);
    keys(b);
    keys("<enter><enter>");
    CHECK(strstr(g_app.toast_msg, "Enter the policy"), "no policy, nothing to ask");
    CHECK(act("{\"op\":\"set_coverage\",\"patient_id\":%lld,\"payer\":\"Ameritas\",\"member_id\":\"M7\",\"remaining_max_dollars\":10,"
              "\"remaining_deductible_dollars\":20,\"active\":1,\"in_network\":1}", atoll(db("SELECT max(patient_id) FROM patients"))), "a policy");
    keys("<enter><enter>");
    CHECK(sees("Ask Ameritas about Sent, Sam") && sees("Sam") && sees("1985-06-07"), "what the insurer gets");
    keys("AMTAS00425<^s>");
    answered(p);
    CHECK(sees("They say: active.") && sees("1250.00") && sees("20.00") && sees("Not every amount") &&
          is("SELECT remaining_max_cents FROM coverage ORDER BY patient_id DESC LIMIT 1", "1000"), "the answer is shown first");
    keys("<^s>");
    CHECK(is("SELECT remaining_max_cents||' '||remaining_deductible_cents FROM coverage ORDER BY patient_id DESC LIMIT 1", "125000 2000") &&
          is("SELECT ins_state FROM appointments ORDER BY appt_id DESC LIMIT 1", "2") && g_data.job_count == 0 &&
          fd_setting_get(g_data.store, "payer:ameritas", b, sizeof(b)) && strcmp(b, "AMTAS00425") == 0, "then saved: policy, visit, list");
    keys("<esc><f1>");
}

static void test_second_step(void) { /* the phone after the PIN */
    char key[FD_TOTP_KEY], b[80], now[7], next[7];
    fd_setting_set(g_data.store, "code_all", "yes");
    g_must = true;
    keys("<esc><esc><f1>");
    must_tick(&g_app);
    CHECK(sees("Second step: your phone") && sees("authenticator app"), "where everyone needs it, it is asked for");
    snprintf(key, sizeof(key), "%s", g_phone_key);
    snprintf(b, sizeof(b), "%.4s %.4s %.4s %.4s", key, key + 4, key + 8, key + 12);
    CHECK(sees(b) && sees("\xE2\x96\x80\xE2\x96\x80\xE2\x96\x80"), "the key in letters and as a picture");
    keys("<esc>");
    CHECK(sees("This has to be done") && g_app.active_modal == MODAL_FORM, "no way round it");
    keys("12<enter>1234<enter>"); /* and their own PIN: a passer-by would lock them out with another phone */
    CHECK(sees("not the digits") && !fd_staff_second(g_data.store, "JD"), "not without the digits");
    CHECK(fd_totp(key, time(NULL) / 30, now) && fd_totp(key, time(NULL) / 30 + 1, next), "what the phone would show");
    snprintf(b, sizeof(b), "<up><^u>%s<enter><enter>", now);
    keys(b);
    CHECK(g_app.active_modal == MODAL_NONE && fd_staff_second(g_data.store, "JD") && !g_phone_key[0], "set up");
    must_tick(&g_app);
    CHECK(g_app.active_modal == MODAL_NONE && !g_must, "and that was all");
    keys("<^l>jd<enter>1234<enter>");
    CHECK(g_app.active_modal == MODAL_LOCK_SCREEN && sees("Six digits"), "after the right PIN the phone is asked");
    snprintf(b, sizeof(b), "%s<enter>", now);
    keys(b);
    CHECK(g_app.active_modal == MODAL_LOCK_SCREEN && sees("used already"), "used digits do not open it");
    snprintf(b, sizeof(b), "%s<enter>", next);
    keys(b);
    CHECK(g_app.active_modal == MODAL_NONE, "the next ones do");
    keys("aSign-in: a second<enter>");
    CHECK(sees("Sign in without the phone"), "it can be ended, with the phone in hand");
    keys("1234<enter>000000<enter>");
    CHECK(sees("used already") && fd_staff_second(g_data.store, "JD"), "only so");
    keys("111111<enter>");
    keys("222222<enter>");
    CHECK(g_app.active_modal == MODAL_LOCK_SCREEN && fd_staff_second(g_data.store, "JD"), "the digits cannot be tried one after the other");
    fd_setting_set(g_data.store, "pin_tries", "0 0");
    CHECK(fd_staff_phone(g_data.store, "JD", "", "", b, sizeof(b)) == FD_OK, "off");
    fd_setting_set(g_data.store, "code_all", "no");
    keys("jd<enter>1234<enter>");
    CHECK(g_app.active_modal == MODAL_NONE, "and in again");
    /* where the texts and their key go: not for whoever finds the screen open */
    char was[200] = "", v[200] = "";
    (void)fd_setting_get(g_data.store, "sms_url", was, sizeof(was));
    keys("aText messages: the<enter>");
    form_set("sms_url", "%s", "https://example.com/theirs");
    CHECK(sees("Your own PIN"), "the PIN is asked for");
    form_set("own", "%s", "9999");
    keys("<^s>");
    CHECK(g_app.active_modal == MODAL_LOCK_SCREEN && (!fd_setting_get(g_data.store, "sms_url", v, sizeof(v)) || strcmp(v, was) == 0), "nothing changed without it");
    fd_setting_set(g_data.store, "pin_tries", "0 0");
    keys("jd<enter>1234<enter><esc><esc>aText messages: the<enter>");
    form_set("sms_url", "%s", "https://example.com/theirs");
    form_set("own", "%s", "1234");
    keys("<^s>");
    CHECK(g_app.active_modal == MODAL_NONE && fd_setting_get(g_data.store, "sms_url", v, sizeof(v)) && strcmp(v, "https://example.com/theirs") == 0 &&
          !fd_setting_get(g_data.store, "own", v, sizeof(v)), "with it; and the PIN is not kept");
    fd_setting_set(g_data.store, "sms_url", was);
}

static void test_stock(void) {
    keys("s");
    CHECK(sees("Gloves M") && sees("LOW"), "the shelf");
    keys("+12<enter><enter>");
    CHECK(is("SELECT qty FROM inventory WHERE item='Gloves M'", "14") &&
              g_app.stock_alert_cnt == 0, "a delivery, and the warning is gone");
    keys("-20<^s>");
    CHECK(g_app.active_modal == MODAL_FORM &&
              is("SELECT qty FROM inventory WHERE item='Gloves M'", "14"),
          "more than there is cannot be used");
    keys("<esc>nComposite A2<tab>4<tab>syringe<tab>filling<tab>1<tab>8<^s>");
    CHECK(is("SELECT qty||unit||category||reorder_at||target FROM inventory WHERE "
             "item='Composite A2'", "4syringefilling18") &&
              strcmp(g_data.stock_sel, "Composite A2") == 0, "a new item, chosen at once");
    keys("nGloves M<tab>1<tab>box<^s>");
    CHECK(sees("Already on the list") &&
              is("SELECT qty FROM inventory WHERE item='Gloves M'", "14"),
          "adding an item twice is questioned");
    keys("<esc>");
    act("{\"op\":\"set_stock\",\"item\":\"Bur\",\"qty\":9,\"expires\":\"2020-01-01\"}");
    act("{\"op\":\"set_stock\",\"item\":\"Tray\",\"qty\":1,\"reorder_at\":5}");
    tui_refresh(&g_app);
    CHECK(strcmp(g_data.stock[0].item, "Bur") == 0 && sees("EXPIRED"),
          "expired comes before low");
    act("{\"op\":\"delete_stock\",\"item\":\"Bur\"}");
    act("{\"op\":\"delete_stock\",\"item\":\"Tray\"}");
    keys("<f1><f10>rComposite B1<enter>");
    CHECK(sees("Composite B1") && !sees("Composite A2"), "renamed");
    keys("/glov<enter>");
    g_app.toast_msg[0] = '\0';
    CHECK(g_data.stock_count == 1 && !sees("Composite"), "searched");
    keys("<esc>");
    CHECK(g_data.stock_count == 2, "and shown again");
}

/* Seven patients, each a case of its own. */
static void test_new_lists(void) {
    static const char *const SCENE[] = {
        "INSERT INTO patients(patient_id,name) VALUES(8001,'Lost, Al'),(8002,'Again, Bo'),(8003,'Earlier, Cy'),"
        "(8004,'Gone, Di'),(8005,'Called, Ed'),(8006,'Aged, Flo'),(8007,'Even, Gus')",
        "INSERT INTO appointments(patient_id,operatory_id,provider_id,start_utc,end_utc,visit_state) "
        "SELECT p,9,9,unixepoch()+d*86400,unixepoch()+d*86400+1800,s FROM (SELECT 8001 p,-10 d,6 s UNION ALL "
        "SELECT 8001,-30,5 UNION ALL SELECT 8002,-10,7 UNION ALL SELECT 8002,-3,5 UNION ALL " /* came later */
        "SELECT 8003,20,7 UNION ALL SELECT 8003,15,0 UNION ALL " /* moved to an earlier day */
        "SELECT 8004,-200,5 UNION ALL SELECT 8005,-200,5)",
        "INSERT INTO recalls(patient_id,due_date) VALUES(8005,'2030-01-01')",
        "INSERT INTO ledger(patient_id,kind,amount_cents,ts_utc) SELECT p,iif(c>0,'charge','payment'),c,"
        "unixepoch()-86400*d FROM (SELECT 8006 p,10000 c,100 d UNION ALL SELECT 8006,5000,70 UNION ALL "
        "SELECT 8006,3000,40 UNION ALL SELECT 8006,2000,1 UNION ALL SELECT 8006,-12000,0 UNION ALL "
        "SELECT 8007,10000,100 UNION ALL SELECT 8007,-10000,99)" };
    for (int i = 0; i < 4; i++)
        CHECK(fd_store_exec(g_data.store, SCENE[i], NULL, 0, NULL, NULL, 0) == FD_OK, "a scene");
    table_open(&g_app, L_LOST, 0);
    CHECK(sees("Lost, Al") && !sees("Again, Bo") && !sees("Earlier, Cy") && !sees("Gone, Di"), "missed and not booked again");
    table_open(&g_app, L_GONE, 0);
    CHECK(sees("Gone, Di") && !sees("Called, Ed") && !sees("Lost, Al"), "half a year away, and nobody was to call");
    table_open(&g_app, L_AGE, 0);
    CHECK(strstr(g_tab.buf, "Aged, Flo\x1f\x1f$80.00\x1f$20.00\x1f$30.00\x1f$30.00\x1f$0.00") && !sees("Even, Gus"),
          "a payment goes to the oldest charge");
    g_under = g_app.active_modal = MODAL_NONE;
}

static void test_lists(void) {
    act("{\"op\":\"add_treatment\",\"patient_id\":1001,\"code\":\"D2392\",\"descr\":\"filling\","
        "\"tooth\":30,\"fee_dollars\":180.5}");
    act("{\"op\":\"post_ledger\",\"patient_id\":1001,\"kind\":\"charge\",\"amount_dollars\":180.5,"
        "\"memo\":\"filling\"}");
    act("{\"op\":\"add_note\",\"patient_id\":1001,\"author\":\"JD\",\"body\":\"Line one.\"}");
    act("{\"op\":\"add_claim\",\"patient_id\":1001,\"payer\":\"Acme\",\"amount_dollars\":180.5}");
    act("{\"op\":\"add_recall\",\"patient_id\":1001,\"due_date\":\"2030-01-01\"}");
    act("{\"op\":\"add_task\",\"title\":\"Call the lab\",\"patient_id\":1001}");
    act("{\"op\":\"add_referral\",\"patient_id\":1001,\"specialty\":\"endodontics\"}");
    act("{\"op\":\"set_provider\",\"provider_id\":7,\"name\":\"Dr. Kim\",\"role\":\"dentist\"}");
    act("{\"op\":\"perio\",\"patient_id\":1001,\"tooth\":3,\"ppd\":[3,2,3,4,3,5]}");
    test_new_lists();
    keys("<f1>");
    for (int i = 0; i < L_COUNT; i++) {
        table_open(&g_app, i, 0);
        const bool ok = g_tab.n > 0 && strncmp(g_tab.buf, "SQL error", 9) != 0;
        if (!ok) printf("     %s: %.200s\n", LISTS[i].title, g_tab.buf);
        CHECK(ok, LISTS[i].title);
        screen();
        keys("<enter><esc><esc><esc><esc>");
        g_under = g_app.active_modal = MODAL_NONE;
    }
    keys("fjane<down><up><enter>");
    CHECK(g_tab.list == T_CARD && g_tab.patient == 1001 && sees("Allergies: penicillin") &&
              sees("owes $180.50") && sees("filling") && sees("Perio exam") &&
              sees("Call the lab"), "the patient page shows everything on file");
    keys("acharge, pay<enter><tab>80.5<^s>");
    CHECK(sees("Saved, $80.50") && sees("owes $100.00"), "a payment, said back as a sum");
    keys("e<tab>+1 415 555 0100<^s>");
    CHECK(g_app.active_modal == MODAL_FORM, "digits added to the number make it too long");
    keys("<^u>+1 415 555 0100<^s>");
    CHECK(g_app.active_modal == MODAL_TABLE && sees("+1 415 555 0100"),
          "changed, and back on the page");
    keys("<esc>");
    CHECK(g_tab.list == L_PATIENTS && strcmp(g_tab.find, "jane") == 0 && g_tab.n == 2,
          "Esc goes back to the search");
    keys("<esc><esc>");
    CHECK(g_app.active_modal == MODAL_NONE && g_under == MODAL_NONE, "and out");
}

/* Every operation the interface offers, with every field filled in, is one
 * the agent's checks accept. */
static void test_every_action(void) {
    char name[120];
    for (int i = 0; i < ACT_COUNT; i++) {
        const char *op = ACT[i].op;
        if (op[0] == '>' || op[0] == '!' || strncmp(op, "delete_", 7) == 0) continue;
        g_app.active_modal = g_under = MODAL_NONE;
        act("{\"op\":\"set_stock\",\"item\":\"Gloves M\",\"qty\":30}"); /* one renames it */
        keys(ACT[i].on == 'I' || ACT[i].on == 'i' ? "<f10>" : "<f1>");
        if (ACT[i].on == 'v' || ACT[i].on == 'P' || ACT[i].on == 'p') go_visit(&g_app, 1);
        act_run(&g_app, i);
        for (int k = 0; k < g_form.n; k++) {
            FormField *f = &g_form.f[k];
            const char *v = strcmp(f->key, "item") == 0 && strcmp(op, "set_stock") == 0 ? "Bur"
                : strcmp(f->key, "item") == 0 ? "Gloves M" : strcmp(f->key, "code") == 0
                ? "D2740" : f->type == 'd' ? "2031-05-06" : f->type == 'p' ? "#1001"
                : f->type == 'n' ? "3" : f->type == '$' ? "12.5" : "abc";
            if (strcmp(f->key, "phone") == 0) v = "555 0100 22";
            if (strcmp(f->key, "dob") == 0) v = "1980-01-02";
            if (strcmp(f->key, "plan_year") == 0) v = "2026";
            if (f->type != 'c') snprintf(f->val, sizeof(f->val), "%s", v);
            else field_step(f, 1);
        }
        form_save(&g_app);
        if (g_form.warned) form_save(&g_app);
        snprintf(name, sizeof(name), "%s (%s)", ACT[i].label, op);
        if (g_app.active_modal == MODAL_FORM) printf("     %s\n", g_form.msg);
        CHECK(g_app.active_modal != MODAL_FORM, name);
    }
    keys("<f1>");
}

static void test_keys(void) {
    tui_feed_bytes(&g_app, "\x1b", 1); /* alone: the Esc key */
    CHECK(g_ks == KS_NORMAL, "a lone Esc is over at once");
    keys("<f1>");
    tui_feed_bytes(&g_app, "\x1b[2", 3);
    tui_feed_bytes(&g_app, "1~", 2);
    CHECK(g_app.active_view == VIEW_STOCK, "F10 in two pieces");
    tui_feed_bytes(&g_app, "\x1b[[B", 4);
    CHECK(g_app.active_view == VIEW_MORNING_EXCEPTIONS, "F2 of a Linux console");
    tui_feed_bytes(&g_app, "\x1bOQ", 3);
    CHECK(g_app.running && g_app.active_view == VIEW_MORNING_EXCEPTIONS,
          "F2 the other way does not quit");
    tui_feed_bytes(&g_app, "\x1b[99;99Rs", 9);
    CHECK(g_app.active_view == VIEW_STOCK, "an unknown sequence is skipped whole");
    tui_feed_bytes(&g_app, "\x1b[\x1b[A\x1b[1\x1b[5~", 12);
    CHECK(g_app.active_view == VIEW_STOCK && g_app.active_modal == MODAL_NONE,
          "one that breaks off for the next leaves no letters behind");
    keys("n");
    tui_feed_bytes(&g_app, "\x1b" "g", 2);
    CHECK(g_app.active_modal == MODAL_NONE && g_app.active_view == VIEW_ASCII_COMPANION,
          "Esc and a key in one read are two keys");
    keys("<f1>?");
    CHECK(sees("EVERYWHERE"), "? shows the keys");
    keys("<esc>q");
    CHECK(!g_app.running, "Q quits");
    g_app.running = true;
}

static void test_lock(void) {
    CHECK(is("SELECT count(*) FROM audit_log a JOIN patients p ON instr(a.detail, p.name) WHERE p.name<>'abc'", "0") && /* abc: test_every_action writes it everywhere */
          is("SELECT count(*)>10 FROM audit_log", "1"), "the log, which is never deleted, names no patient");
    keys("a<end>");
    keys("<esc>a" "sign<enter>jd<tab>1234<tab>1235<^s>");
    CHECK(sees("not the same") && fd_staff_count(g_data.store) == 0, "PINs must match");
    CHECK(!sees("1234"), "a PIN is never shown");
    keys("<^u>1234<^s>");
    CHECK(g_app.staff == 1 && strcmp(g_data.store->user, "JD") == 0, "the first sign-in");
    keys("nHalf a pat<^l>");
    CHECK(sees("Initials") && !sees("Half") && !sees("Doe"), "locked, nothing to read");
    keys("<esc>q<f1>");
    CHECK(g_app.running && g_app.active_modal == MODAL_LOCK_SCREEN, "no way round it");
    memset(&g_sign, 0, sizeof(g_sign));
    form_spec(&g_sign, "!sign", "", "initials pin");
    keys("jd<enter>9999<enter>");
    CHECK(g_app.active_modal == MODAL_LOCK_SCREEN && sees("do not match"), "wrong PIN");
    keys("1234<enter>");
    CHECK(g_app.active_modal == MODAL_FORM && sees("Half a pat"),
          "right PIN, and the half-filled form is still there");
    keys("<esc>");
    CHECK(is("SELECT group_concat(action) FROM (SELECT action FROM audit_log ORDER BY "
             "entry_id DESC LIMIT 2)", "SIGN_IN,SIGN_IN_FAILED"), "both are in the log");
    keys("nTracked, T<^s>");
    CHECK(is("SELECT actor FROM audit_log ORDER BY entry_id DESC LIMIT 1", "DESK/JD"),
          "what is done now carries the initials");
}

/* Nonsense from the keyboard, at every size, must never crash or hang it. */
static void test_colors(void) {
    CHECK(to_256(0) == 16 && to_256(0xFFFFFF) == 231 && to_256(0xFF0000) == 196 &&
              to_256(0x808080) == 244 && to_256(FD_ASCII_BG) == 233,
          "256 colours: black, white, red, grey, our background");
}

static const char *day_shown(void) {
    static char b[16];
    return fd_local_fmt(g_data.day0 + 43200, "%Y-%m-%d", b, sizeof(b));
}

static void test_calendar(void) {
    char month[32], want[16];
    keys("<f1><home><f3>");
    fd_local_fmt(g_data.now_utc, "%B %Y", month, sizeof(month));
    CHECK(sees(month) && sees("Sat") && g_data.day_off == 0, "F3 is the month, on today");
    keys("<right>");
    snprintf(want, sizeof(want), "%d", (int)g_data.cal[g_data.cal_sel].visits);
    CHECK(strcmp(day_shown(), g_day) == 0 && want[0] != '0' &&
          is("SELECT count(*) FROM appointments WHERE visit_state<>7 AND "
             "date(start_utc,'unixepoch','localtime')=date('now','localtime','+1 day')", want),
          "a day shows how many visits it has");
    keys("<down><up><enter>");
    CHECK(strcmp(day_shown(), g_day) == 0 && sees("Room 1") && sees("Room 2"),
          "Enter shows that day room by room");
    keys("<esc>");
    CHECK(sees("PgUp PgDn month"), "Esc goes back to the month");
    /* the last day of a long month has no equal in the next */
    const fd_utc_t jan = fd_local_utc("2028-01-31", "12:00"), noon = fd_local_day(g_data.now_utc, 0) + 43200;
    go_day(&g_app, (int)((jan - noon + (jan < noon ? -43200 : 43200)) / 86400));
    CHECK(strcmp(day_shown(), "2028-01-31") == 0 && g_data.cal[g_data.cal_sel].dom == 31 &&
          g_data.cal[g_data.cal_sel].in, "a far day");
    keys("<pgdn>");
    CHECK(strcmp(day_shown(), "2028-02-29") == 0, "a month on from 31 January is 29 February");
    keys("<pgup>");
    CHECK(strcmp(day_shown(), "2028-01-29") == 0, "and back");
    bool same = true;
    for (int i = 0; i < 40; i++) { /* over 3 years, the grid always holds the day */
        keys("<pgdn>");
        char dom[4];
        same = same && g_data.cal[g_data.cal_sel].in && g_data.cal_sel < 42 &&
               atoi(fd_local_fmt(g_data.day0 + 43200, "%d", dom, sizeof(dom))) ==
               g_data.cal[g_data.cal_sel].dom;
    }
    CHECK(same && strcmp(day_shown(), "2031-05-28") == 0, "forty months on, every one right");
    keys("b");
    CHECK(sees("2031-05-28") && g_app.active_modal == MODAL_FORM, "B books on the chosen day");
    keys("<esc>w");
    CHECK(g_data.cal_rooms, "its key once more is the day");
    keys("<home><f1><tab>");
    CHECK(g_app.active_view == VIEW_MORNING_EXCEPTIONS && g_data.day_off == 0, "Tab walks over the tabs");
    keys("<btab>3");
    CHECK(g_app.active_view == VIEW_CALENDAR, "a digit opens a tab");
    keys("<f1>");
}

/* Ctrl+X, wherever one is, and what an AI elsewhere may see */
static void test_net(void) {
    const char *const mark = "build/run/tui_net.db.offline";
#ifdef __CYGWIN__
    void *(*load)(const char *) = NULL;
    unsigned long (*error)(void) = NULL;
    fd_win("kernel32.dll", "LoadLibraryA", &load);
    fd_win("kernel32.dll", "GetLastError", &error);
    CHECK(load && error && chdir("build/run") == 0 && system("echo planted > fd-planted.dll") == 0 && !load("fd-planted.dll") &&
          error() == 126, "a DLL in the folder that we are started from is not looked at"); /* 193 = it was, and is none */
    unlink("fd-planted.dll");
    CHECK(chdir("../..") == 0, "back again");
#endif
    fd_offline_at("build/run/tui_net.db");
    (void)fd_offline_set(false);
    keys("<f1>");
    CHECK(sees("Ctrl+X disconnect") && !sees("DISCONNECTED"), "the switch is on every screen");
    keys("<f7><esc>o<^x>");
    CHECK(fd_offline() && sees("DISCONNECTED") && sees("AI provider") && access(mark, F_OK) == 0,
          "it works in the middle of a dialog, and other programs are told");
    char err[300];
    static const char *const args[] = { "https://127.0.0.2:1/", NULL };
    CHECK(fd_curl(args, &(FdStr){ 0 }, NULL, NULL, err, sizeof(err)) < 0 && strstr(err, "disconnected"), "nothing goes out");
    keys("<esc><^l><^x>");
    CHECK(fd_offline() && g_app.active_modal == MODAL_LOCK_SCREEN && sees("Sign in first"),
          "who has not signed in cannot connect again");
    unlock(&g_app);
    keys("<^x><^l><^x>");
    CHECK(fd_offline(), "but can disconnect");
    unlock(&g_app);
    keys("<^x>");
    CHECK(!fd_offline() && access(mark, F_OK) != 0, "connected again");
    close(open(mark, O_WRONLY | O_CREAT, 0600));
    net_tick(&g_app);
    CHECK(sees("DISCONNECTED"), "a switch in another program counts here too");
    (void)unlink(mark);
    net_tick(&g_app);
    keys("<f7><esc>o");
    for (int i = 0; i < 40 && !sees("api.anthropic.com"); i++) keys("<right>");
    keys("<down><down><down><down><down><down><down><down>");
    CHECK(sees("only names and visit times") && sees("names and visit times and book"), "an AI elsewhere gets names and visit times only");
    keys("<right>");
    CHECK(sees("all but phone, birth date") && sees("Sent to this provider when the AI asks"), "all the rest is a choice, with a warning");
    keys("<right>");
    CHECK(sees("everything, also phone"), "contact info another one");
    keys("<right>");
    CHECK(sees("only names and visit times"), "and round again");
    keys("<esc>");
    fd_offline_at(NULL);
    unsetenv("FD_OFFLINE");
}

static void test_second_copy(void) {
    #define USB "build/run/tui_usb"
    (void)!system("rm -rf " USB);
    keys("arooms<enter><tab><tab>" USB "<^s>");
    CHECK(sees("no such folder") && g_app.active_modal == MODAL_FORM, "a disk that is not there is noticed at once");
    mkdir(USB, 0700);
    keys("<^s>");
    CHECK(g_app.active_modal == MODAL_NONE && sees("same disk"), "one that helps little is said to");
    for (int i = 0; i < 500 && atomic_load(&g_copy.state) == 1; i++) usleep(10000);
    copy_tick(&g_app);
    CHECK(sees("The second copy is in " USB) && access(USB "/frontdesk-copy", F_OK) == 0, "made while the program goes on");
    keys("arooms<enter>");
    CHECK(sees(USB), "the form shows it again");
    keys("<tab><tab><^u><^s>");
    char v[256];
    CHECK(fd_setting_get(g_data.store, "copy_to", v, sizeof(v)) && !v[0], "none any more");
    copy_start(true);
    CHECK(!atomic_load(&g_copy.state), "so none is made");
    (void)!system("rm -rf " USB);
}

static void test_settings(void) {
    keys("<f7><esc>o<right><right><right><right><right><down><down><down>SECRET-KEY<down><down><down><down>");
    CHECK(sees("every change (safest)"), "asking before every change is the default");
    keys("<left>");
    CHECK(sees("saved without asking"), "it can be switched off");
    keys("<right><right><down>");
    CHECK(sees("all but phone, birth date") && sees("only quantum-safe ones"), "a model on this computer sees all but contact info");
    keys("<down><down><down>");
    CHECK(sees("automatic: this computer if it has a GPU") && sees("Ctrl+R speaks"), "the voice entry");
    keys("<right><down>/my models/v.gguf<down><right>");
    CHECK(sees("api.mistral.ai") && sees("voxtral-mini"), "another speech service");
    keys("<enter>");
    FdAgentCfg c;
    unsetenv("FD_CHAT_KEY");
    fd_agent_cfg_load(g_data.store, NULL, &c);
    CHECK(g_app.active_modal == MODAL_NONE && c.autopilot == FD_AUTO_ROUTINE &&
          c.voice.engine == FD_VOICE_LOCAL && strcmp(c.voice.file, "/my models/v.gguf") == 0,
          "saved, blanks in the file name too");
    CHECK(strcmp(g_agent.cfg.llm.api_key, "SECRET-KEY") == 0 && !c.llm.api_key[0],
          "keys are for this session only");
    keys("<esc>o<down><down><down><down><down><down><down><left><enter><f1>");
    CHECK(g_agent.cfg.autopilot == FD_AUTO_OFF, "and back to asking");
}

/* F11, the colours, and what the companion wears. */
static void test_look(void) {
    char v[120];
    #define NOW(b, k) (memcmp(g_pal[b].now, g_pal[b].set[k], (size_t)g_pal[b].n * 4) == 0)
    #define BG0 (screen(), g_app.renderer.back[0].bg_rgb)
    bool ok = true;
    for (int k = 0; k < PRESETS; k++) ok = ok && pal_ok(g_pal[0].set[k]);
    CHECK(ok && NOW(0, 0) && NOW(1, 0), "every theme can be read; the first ones count until somebody chooses");
    const uint32_t dark = BG0;
    keys("<f11>");
    CHECK(g_app.active_view == VIEW_SETTINGS && sees("The clinic") && sees("Colours of the screen") && sees("second step with your phone"), "F11 shows what can be set");
    keys("<home><up>");
    CHECK(g_row[0] == 1, "a heading cannot be chosen");
    keys("<enter>");
    CHECK(strcmp(g_form.op, "!settings") == 0 && g_form.cur == 0, "Enter opens the form there");
    keys("<esc><down><down><enter>");
    CHECK(strcmp(g_form.f[g_form.cur].key, "copy_to") == 0, "at the line that was chosen");
    keys("<esc><home><down><down><down><down><down><down><down><right>");
    CHECK(NOW(0, 1) && sees("Light") && BG0 == 0xFFFAFBFC && fd_setting_get(g_data.store, "ui_colors", v, sizeof(v)) &&
          strncmp(v, "FAFBFC E9EEF3 ", 14) == 0, "another theme, at once and for good");
    keys("<down><enter><^u>12345<enter>");
    CHECK(sees("Six digits 0-9") && NOW(0, 1), "half a colour is none");
    keys("<^u>#101010<enter>");
    CHECK(sees("Too little contrast") && NOW(0, 1), "nobody can make the text vanish");
    keys("<^u>#ffffff<enter>");
    CHECK(g_app.active_modal == MODAL_NONE && BG0 == 0xFFFFFFFF && sees("My own"), "a colour of one's own");
    keys("<up><right>");
    CHECK(NOW(0, 0) && BG0 == dark, "after it comes the first theme again");
    keys("<left>");
    CHECK(BG0 == 0xFFFFFFFF, "and the own one is not lost by looking round");
    look_load(g_data.store);
    CHECK(BG0 == 0xFFFFFFFF, "it is there after a new start");
    for (int i = 0; i < 40; i++) keys("<down><left><left><left><left><left><left><left><left>");
    CHECK(pal_ok(g_pal[0].now), "whatever the arrows do, it can be read");
    static const char *const BAD[] = { "", "x", "000000 000000 000000 000000 000000 000000 000000 000000 000000 000000",
        "11161C 1C2530 1F3B55 E6EDF3 A9B5C1 6CC4F5 F2B65C FF8A80 74D494", "11161C 1C2530 1F3B55 E6EDF3 A9B5C1 6CC4F5 F2B65C FF8A80 74D494 44526G",
        "11161C 1C2530 1F3B55 E6EDF3 A9B5C1 6CC4F5 F2B65C FF8A80 74D494 445261 445261", "0x161C 1C2530 1F3B55 E6EDF3 A9B5C1 6CC4F5 F2B65C FF8A80 74D494 445261" };
    ok = true;
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        memset(g_pal[0].now, 1, sizeof(g_pal[0].now));
        fd_setting_set(g_data.store, "ui_colors", BAD[i]);
        look_load(g_data.store);
        ok = ok && NOW(0, 0);
    }
    CHECK(ok, "a setting that somebody has spoilt gives the first theme");

    keys("<f8>e");
    CHECK(sees("How she looks") && sees("Clothes") && sees("Original"), "E in her tab");
    keys("<enter>Mina<enter><down><right>");
    CHECK(NOW(1, 1) && sees("Teal scrubs") && sees(" Mina "), "a name, and other clothes");
    size_t teal = 0;
    for (size_t i = 0; i < (size_t)g_app.renderer.rows * g_app.renderer.cols; i++) teal += (g_app.renderer.back[i].bg_rgb & 0xFFFFFF) == 0x1F6F6B;
    CHECK(teal > 50, "she wears them");
    keys("<down><enter><^u>AA3300<enter><end><up><enter>");
    CHECK(g_pal[1].now[B_HAIR] == 0xAA3300 && !g_buddy_chat && sees("My own"), "red hair, and not beside the agent");
    keys("<f7><esc>");
    CHECK(!sees(" Mina "), "there she is gone");
    g_buddy_name[0] = '\0';
    g_buddy_chat = true;
    look_load(g_data.store);
    CHECK(strcmp(g_buddy_name, "Mina") == 0 && !g_buddy_chat && g_pal[1].now[B_HAIR] == 0xAA3300, "all kept");
    keys("<f8><end><up><enter><home><down><right><esc>");
    CHECK(g_buddy_chat && NOW(1, 0) && !g_custom && !sees("How she looks"), "back to the first, and Esc closes it");
    keys("<f1>");
    #undef NOW
    #undef BG0
}

static bool left_behind(const char *dir) { /* a recording */
    char cmd[200];
    snprintf(cmd, sizeof(cmd), "ls %s 2>/dev/null | grep -q fdvoice", dir);
    return system(cmd) == 0;
}

static void voice_hears(void) { /* a recorder needs a moment before its first sound */
    for (int i = 0; i < 300 && (g_voice.state == V_START || (g_voice.state == V_REC && !g_voice.level)); i++) {
        usleep(20000);
        voice_pump(&g_app);
    }
}

static void test_voice(void) {
    static const char *const SAID[] = {
        SSE("{\"type\":\"transcript.text.delta\",\"delta\":\"Call Mrs\"}")
        SSE("{\"type\":\"transcript.text.done\",\"text\":\"Call Mrs. Dalí back.\"}"),
        SSE("{\"type\":\"transcript.text.done\",\"text\":\"Order\\u0003gloves.\"}"),
        SSE("{\"type\":\"transcript.text.done\",\"text\":\"Doe.\"}") };
    FdVoiceCfg *v = &g_agent.cfg.voice;
    int st;
    setenv("FD_VOICE_RECORD", "head -c 64000 /dev/urandom", 1);
    setenv("TMPDIR", "build", 1);
    v->engine = FD_VOICE_PROVIDER;
    snprintf(v->model, sizeof(v->model), "test-model");
    snprintf(v->key, sizeof(v->key), "k123");
    pid_t p = serve(SAID, 3, false, "build/run/voice_request", v->url, sizeof(v->url));
    keys("<f1><^r>");
    for (int i = 0; i < 300 && g_voice.state == V_START; i++) { usleep(20000); voice_pump(&g_app); }
    CHECK(g_voice.state == V_REC && sees("Listening") && sees("Ctrl+R done"), "Ctrl+R listens");
    for (int i = 0; i < 100 && !g_voice.level; i++) { usleep(20000); voice_pump(&g_app); }
    CHECK(g_voice.level > 5, "and shows that it hears");
    keys("<^r>");
    CHECK(settle(NULL) && g_app.active_view == VIEW_CHAT && g_data.chat_edit &&
          strcmp(g_data.chat_input, "Call Mrs. Dal\xC3\xAD back.") == 0, "the words are in the agent's line");
    CHECK(system("grep -aq 'Bearer k123' build/run/voice_request && grep -aq test-model "
                 "build/run/voice_request && grep -aq 'RIFF' build/run/voice_request") == 0 &&
          !left_behind("build") && !left_behind("/dev/shm"), "sent as a WAV, and no recording is left");
    keys("<^u><esc><f1>a");
    keys("Clinical note<enter>");
    keys("#1001<tab><tab>Now: <^r>");
    voice_hears();
    keys("<enter>");
    CHECK(settle(NULL) && g_app.active_modal == MODAL_FORM &&
          strcmp(g_form.f[g_form.cur].val, "Now: Order gloves.") == 0, "into the line of a form as well");
    keys("<esc>f<^r>");
    voice_hears();
    keys("<^r>");
    CHECK(settle(NULL) && strcmp(g_tab.find, "Doe") == 0, "a search loses the full stop");
    waitpid(p, &st, 0);
    keys("<esc><esc><^r>");
    CHECK(g_voice.state == V_START, "again");
    keys("<esc>");
    CHECK(g_voice.state == V_OFF && g_app.active_view == VIEW_TODAY_BOARD, "Esc drops it");
    voice_gone(false); /* a new one reads the environment afresh */
    setenv("FD_VOICE_RECORD", "head -c 64000 /dev/urandom", 1);
    keys("<^r>");
    voice_hears();
    keys("<^r>");
    CHECK(settle(NULL) && sees("cannot connect"), "no service: it says so");
    voice_gone(false);
    v->key[0] = '\0';
    snprintf(v->url, sizeof(v->url), "https://speech.invalid/v1");
    keys("<^r>");
    CHECK(settle(NULL) && sees("a key for https://speech"), "no key: it says so");
    voice_gone(false);
    keys("<f1>nx<tab><tab><^r>");
    CHECK(g_voice.state == V_OFF && sees("has to be typed"), "a date is typed");
    keys("<esc><f1>");
}

static bool llm_becomes(FdLlmState s) { /* with the ticks of the main loop */
    for (int i = 0; i < 250 && (g_voice.state || g_voice.held || fd_llm_state(NULL, 0) != s); i++) {
        usleep(20000);
        llm_tick(&g_app);
        voice_pump(&g_app);
    }
    tui_layout_and_draw(&g_app);
    return fd_llm_state(NULL, 0) == s;
}

static void test_llm(void) {
    static const char *const SAID[] = { SSE("{\"choices\":[]}"), SSE("{\"choices\":[]}") };
    char url[128], url2[128];
    int st;
    /* both now: a child from later on would keep the model's server alive */
    const pid_t p = serve(SAID, 1, false, "build/run/llm_warm", url, sizeof(url));
    const pid_t p2 = serve(SAID, 2, false, NULL, url2, sizeof(url2));
    fake_llm(url);
    fake_gguf("build/run/chat model.gguf", true, 0);
    keys("<f7><esc>o<home><left><left><left><left><left>");
    CHECK(sees("FrontDesk runs the model itself") && sees("(the largest one that suits") &&
          sees("16384 tokens (usual)") && sees("the graphics card, as far"), "the built-in model's settings");
    keys("<down>nothing here.gguf<enter>");
    CHECK(g_app.active_modal == MODAL_LLM_CONFIG && sees("no such model file"), "a wrong file is noticed");
    keys("build/run/chat model.gguf<down><left>");
    CHECK(sees("8192 tokens"), "less context");
    keys("<down><right>");
    CHECK(sees("the processor only"), "without the graphics card");
    keys("<right><enter>");
    CHECK(strcmp(g_agent.cfg.llm.file, "build/run/chat model.gguf") == 0 && g_agent.cfg.llm.ctx == 8192 &&
          !g_agent.cfg.llm.cpu && strcmp(g_agent.cfg.llm.model, "chat model.gguf") == 0, "saved");
    CHECK(fd_llm_state(NULL, 0) == FD_LLM_OFF, "nothing is loaded for --smoke");

    g_preload = true;
    keys("<f1><f7>");
    CHECK(fd_llm_state(NULL, 0) == FD_LLM_LOADING && sees("built-in, loading"), "the agent's tab loads it");
    CHECK(llm_becomes(FD_LLM_READY) && sees("built-in, loaded"), "and says when it is there");
    CHECK(served(p) && system("grep -aq '.max_tokens.:1,' build/run/llm_warm") == 0, "it reads its instructions ahead");

    /* no speech model at this place: an error ends the dictation as words would */
    FdVoiceCfg *v = &g_agent.cfg.voice;
    v->engine = FD_VOICE_LOCAL;
    g_voice.room = 0;
    snprintf(v->file, sizeof(v->file), "build/run/none.gguf");
    setenv("FD_VOICE_RECORD", "head -c 64000 /dev/urandom", 1);
    fake_llm(url2);
    keys("<f1>/<^r>");
    CHECK(g_voice.held && fd_llm_state(NULL, 0) != FD_LLM_READY, "a dictation takes its place");
    CHECK(llm_becomes(FD_LLM_OFF) && g_voice.pid, "after words for a search speech stays");
    keys("<esc><f7>");
    CHECK(llm_becomes(FD_LLM_READY) && !g_voice.pid, "until the agent is opened");
    keys("<^r>");
    CHECK(g_voice.held, "there they change places");
    CHECK(llm_becomes(FD_LLM_READY) && !g_voice.pid &&
          system("[ $(wc -l < build/run/llm_tui/log) = 2 ]") == 0, "and back as soon as the words are there");
    g_voice.room = 1 << 20;
    keys("<^r>");
    CHECK(!g_voice.held && fd_llm_state(NULL, 0) == FD_LLM_READY, "both stay where there is room");
    keys("<esc>");
    voice_gone(false);
    g_voice.room = 0;
    kill(p2, SIGKILL);
    waitpid(p2, &st, 0);
    fd_llm_stop();
    CHECK(llm_becomes(FD_LLM_OFF), "off");
    g_preload = false;
    v->engine = FD_VOICE_AUTO;
    keys("<esc><f1>");
}

/* Temperature and the like: a dialog of its own. */
static void test_options(void) {
    keys("<f7><esc>o<down><down><down><down>");
    CHECK(sees("the usual ones") && sees("Temperature, top-p"), "the model options have a line");
    keys("<right>");
    CHECK(g_app.active_modal == MODAL_LLM_OPTS && sees("(usual: 0: always the likeliest") &&
          sees("GPU layers") && sees("Longest answer"), "and a dialog");
    keys("<right><right>");
    CHECK(strcmp(g_cf.llm.opt[FD_OPT_TEMP], "0.4") == 0, "an arrow changes the number");
    keys("<left><left><left><left>");
    CHECK(strcmp(g_cf.llm.opt[FD_OPT_TEMP], "0") == 0, "down to the lowest");
    keys("<left>");
    CHECK(g_cf.llm.opt[FD_OPT_TEMP][0] == '\0', "below that, the usual one");
    keys("0.75<down>3<down>");
    CHECK(g_opt == FD_OPT_TOP_P && sees("a number from 0 to 1"), "a wrong number is noticed");
    keys("0.9<up><up><up>4<enter>");
    CHECK(g_app.active_modal == MODAL_LLM_CONFIG && sees("Temperature 0.75, Top-p 0.9"), "back, with what was set");
    keys("<enter>");
    FdAgentCfg c;
    fd_agent_cfg_load(g_data.store, NULL, &c);
    CHECK(strcmp(c.llm.opt[FD_OPT_TEMP], "0.75") == 0 && strcmp(c.llm.opt[FD_OPT_TOP_P], "0.9") == 0, "saved");
    keys("<esc>o<down><down><down><down><right><bs><down><bs><up><up><up><bs><enter><enter>");
    fd_agent_cfg_load(g_data.store, NULL, &c);
    CHECK(!c.llm.opt[FD_OPT_TEMP][0] && !c.llm.opt[FD_OPT_TOP_P][0] && !c.llm.opt[FD_OPT_GPU][0], "and undone");
}

static bool host_becomes(FdHostState s) {
    for (int i = 0; i < 400 && (fd_host_state(NULL, NULL, 0) != s || atomic_load(&g_warming)); i++) {
        usleep(20000);
        llm_tick(&g_app);
    }
    tui_layout_and_draw(&g_app);
    return fd_host_state(NULL, NULL, 0) == s;
}

/* The models for other computers, by the real fd_host; and those of another. */
static void test_share(void) {
#define MORNING SSE("{\"choices\":[{\"delta\":{\"content\":\"Good morning.\"},\"finish_reason\":\"stop\"}]}")
    static const char *const SAID[] = { MORNING, MORNING }; /* the warming up and the question, in any order */
    char url[128];
    const pid_t p = serve(SAID, 2, false, "build/run/llm_share", url, sizeof(url));
    fake_llm(url);
    setenv("FD_HOST_PORT", "18790", 1);
    setenv("FD_HOST_DIR", "build/run/host_tui", 1);
    g_preload = true;
    keys("<f7><esc>o<right>");
    CHECK(sees("serves the clinic's other computers") && sees("chat model.gguf") && sees("this network"),
          "sharing the built-in model");
    keys("<down><down><down><right>");
    CHECK(sees("this network, and the internet"), "with other networks too");
    keys("<left><enter>");
    CHECK(g_share.pid && g_app.active_modal == MODAL_LLM_CONFIG && sees("Code for the other") &&
          sees(g_share.code) && strlen(g_share.code) == 29, "the code is shown at once");
    keys("<esc>");
    CHECK(host_becomes(FD_HOST_FOUND) && sees("chat model.gguf"), "we are its first client");
    keys("igood morning<enter>"); /* the settings left the line closed */
    for (int i = 0; i < 400 && g_chat_busy; i++) { usleep(20000); tui_poll_chat(&g_app); }
    CHECK(sees("Good morning.") && served(p), "and it answers");
    CHECK(system("grep -aq 'good morning' build/run/llm_share") == 0, "through the shared model");
    FdAgentCfg c;
    fd_agent_cfg_load(g_data.store, NULL, &c);
    CHECK(c.share == 1 && fd_host_is(&c.llm), "the next start shares again");
    keys("<esc>o<right>");
    CHECK(sees("another computer of the clinic") && sees("(as fd_host shows it there)") && !sees("Model file"),
          "the models of another one");
    keys("<down>ABCDE<enter>");
    CHECK(g_app.active_modal == MODAL_LLM_CONFIG && sees("25 letters"), "half a code is noticed");
    keys("ABCDE-FGHJK-MNPQR-STVWX-YZ012@127.0.0.1:18791<enter>");
    CHECK(!g_share.pid && g_app.active_modal == MODAL_NONE, "then we share no more");
    CHECK(host_becomes(FD_HOST_LOST) && sees("cannot connect"), "nobody there: it says so");
    fd_agent_cfg_load(g_data.store, NULL, &c);
    CHECK(strncmp(c.llm.host, "ABCDE-", 6) == 0 && !c.share, "the code is kept");
    keys("o<left><left><enter>");
    fd_llm_stop();
    CHECK(llm_becomes(FD_LLM_OFF) && fd_llm_is(&g_agent.cfg.llm), "back to our own");
    g_preload = false;
    keys("<esc><f1>");
}

static bool sh(const char *cmd) { return system(cmd) == 0; }

/* The patients' folders, beside a database that is a file. */
static void test_files(void) {
    char b[1500];
    CHECK(sh("rm -rf build/run/files && mkdir -p build/run/files/in && cd build/run/files && "
             "printf '#!/bin/sh\\necho \"$1\" >> build/run/files/opened\\n' > opener && chmod +x opener && "
             "head -c 131072 /dev/urandom > 'in/left x.raw' && echo one > in/letter.txt && : > opened"), "a scene");
    setenv("FD_OPENER", "build/run/files/opener", 1);
    fd_setting_set(g_data.store, "nopin", "1");
    renderer_free(&g_app.renderer);
    fd_agent_free(&g_agent);
    fd_store_close(g_data.store);
    CHECK(start("build/run/files/clinic.db", 40, 120), "a database on the disk");
    #define P "build/run/files/patients/"
    CHECK(act("{\"op\":\"add_patient\",\"name\":\"Doe, Jane\",\"allergies\":\"latex\"}") &&
          act("{\"op\":\"add_patient\",\"name\":\"محمد/علي: \\\"<x>..\"}") &&
          act("{\"op\":\"add_note\",\"patient_id\":1001,\"author\":\"JD\",\"body\":\"tooth 14 sore\"}"), "two patients");
    tui_refresh(&g_app);
    CHECK(sh("ls " P " | grep -q '^1001 Doe, Jane$' && ls " P " | grep -q '^1002 '"),
          "each has a folder before anybody looks");
    keys("<f1>fDoe<enter>");
    CHECK(sees("F files, X-rays") && sh("[ -d '" P "1001 Doe, Jane/xrays' ] && [ -d '" P "1001 Doe, Jane/images' ] && "
          "[ -d '" P "1001 Doe, Jane/documents' ]"), "the patient's page has a folder with three in it");
    keys("f");
    CHECK(sees("Files of Doe, Jane") && sees("Open the folder"), "F lists what is in it");
    CHECK(sh("grep -q 'Allergies: latex' '" P "1001 Doe, Jane/summary.txt' && "
             "grep -q 'Note: JD: tooth 14 sore' '" P "1001 Doe, Jane/summary.txt'"), "a summary that people can read");
    keys("2\"build/run/files/in/left x.raw\"<enter><enter>");
    CHECK(sh("cmp 'build/run/files/in/left x.raw' '" P "1001 Doe, Jane/xrays/left x.raw'") &&
          is("SELECT detail FROM audit_log ORDER BY entry_id DESC LIMIT 1", "patient=1001 file=xrays/left x.raw"),
          "a file dragged in, quotes and all, is copied and noted");
    char name[256];
    CHECK(fd_files_add(g_files_dir, "xrays", "build/run/files/in/left x.raw", name, sizeof(name)) &&
          strcmp(name, "xrays/left x.raw") == 0, "the same one again: nothing new");
    (void)sh("head -c 131072 /dev/zero > 'build/run/files/in/left x.raw'");
    CHECK(fd_files_add(g_files_dir, "xrays", "build/run/files/in/left x.raw", name, sizeof(name)) &&
          strcmp(name, "xrays/left x (2).raw") == 0, "another one of that name is kept beside it");
    snprintf(b, sizeof(b), "%s/%s", g_files_dir, name);
    CHECK(fd_files_add(g_files_dir, "images", b, name, sizeof(name)) && strcmp(name, "xrays/left x (2).raw") == 0,
          "what is there already stays where it is");
    CHECK(!fd_files_add(g_files_dir, "images", "build/run/files/in", name, sizeof(name)) &&
          !fd_files_add(g_files_dir, "images", "build/run/files/none.png", name, sizeof(name)), "a folder or nothing is no file");
    (void)sh("rm '" P "1001 Doe, Jane/xrays/left x (2).raw'; echo x > '" P "1001 Doe, Jane/images/tool.exe'; "
             "touch -d '2020-01-02' '" P "1001 Doe, Jane/images/tool.exe'");
    keys("f<down><down>");
    CHECK(sees("xrays/left x.raw") && sees("2020-01-02  images/tool.exe"), "both show, the newest first");
    keys("left<enter>");
    for (int i = 0; i < 100 && !sh("[ -s build/run/files/opened ]"); i++) usleep(20000);
    CHECK(sees("Opened: xrays/left x.raw") && sh("grep -q 'left x.raw.bmp$' build/run/files/opened && "
          "[ $(wc -c < '" P "1001 Doe, Jane/xrays/left x.raw.bmp') = $((1078+65536)) ] && "
          "[ \"$(head -c 2 '" P "1001 Doe, Jane/xrays/left x.raw.bmp')\" = BM ]"), "an X-ray opens as a picture");
    (void)sh(": > build/run/files/opened");
    keys("ftool<enter>");
    for (int i = 0; i < 100 && !sh("[ -s build/run/files/opened ]"); i++) usleep(20000);
    CHECK(sh("grep -q '/images$' build/run/files/opened && ! grep -q exe build/run/files/opened"),
          "a program is not started, its folder opens");
    CHECK(act("{\"op\":\"update_patient\",\"id\":1001,\"expect\":{\"name\":\"Doe, Jane\"},\"set\":{\"name\":\"Roe, Jane\"}}"), "married");
    tui_refresh(&g_app);
    keys("<esc><esc><esc><esc>fRoe<enter>");
    CHECK(sh("[ -f '" P "1001 Roe, Jane/xrays/left x.raw' ] && [ ! -e '" P "1001 Doe, Jane' ]"), "the folder follows the name");
    keys("<esc><esc><esc><esc>f1002<enter>");
    CHECK(sh("[ -d '" P "1002 محمد_علي_ __x_' ] && [ $(ls " P " | wc -l) = 2 ]"), "a name that no file system would take");
    keys("<esc><esc><esc>");
    CHECK(act("{\"op\":\"delete_patient\",\"id\":1002,\"expect\":{\"name\":\"محمد/علي: \\\"<x>..\"}}") &&
          act("{\"op\":\"add_patient\",\"name\":\"New, Pat\"}") &&
          is("SELECT max(patient_id) FROM patients", "1003"), "a number is not given out twice, nor the folder with it");
    #undef P
    Patient cut = { .patient_id = 9 }; /* the 63 bytes of a long Arabic name end in half a letter */
    for (size_t i = 0; i < sizeof(cut.name) - 1; i++) cut.name[i] = "\xD9\x85"[i % 2];
    CHECK(fd_files_dir(g_data.store, &cut, b, sizeof(b)) && strcmp(b + strlen(b) - 3, "\x85\xD9\x85") == 0,
          "whole letters only");
    unsetenv("FD_OPENER");
#ifndef __CYGWIN__
    char drag[] = "/a\\ b\\'s.png ";
    fd_files_unquote(drag);
    CHECK(strcmp(drag, "/a b's.png") == 0, "a path dragged in on a Mac");
#endif
}

/* The encrypted clinic, on the database of test_files. */
static void test_sealed(void) {
    char code[FD_VAULT_CODE], b[1500], s[300];
    #define P "build/run/files/patients/"
    #define ENC "! grep -rlaq 'Roe, Jane\\|^one$\\|SQLite format 3' build/run/files/clinic.db* build/run/files/patients build/run/files/backups"
    setenv("FD_OPENER", "build/run/files/opener", 1);
    (void)sh("echo one > '" P "1001 Roe, Jane/documents/letter one.txt'; : > build/run/files/opened");
    keys("<f1>aEncryption<enter>");
    CHECK(sees("Encrypt the patients' data on this disk") && sees("asks for it at every start"), "a form for the password");
    keys("short<enter>short<enter>");
    CHECK(sees("10 characters or more") && !fd_vault_on(), "not a short one");
    CHECK(must_encrypt(), "nothing excuses this clinic from it");
    keys("<esc>");
    CHECK(sees("before anybody works") && g_app.active_modal == MODAL_FORM, "and Esc does not get past it");
    keys("<btab><^u>correct horse battery<enter><^u>correct horse<enter>");
    CHECK(sees("The two passwords are not the same"), "typed twice");
    keys(" battery<enter>");
    fd_vault_code(code);
    snprintf(s, sizeof(s), "%.34s", code);
    CHECK(fd_vault_on() && sees(s) && sees(code + 35) && sees("Write it down"), "encrypted, and the recovery code shows");
    keys("XXXX<enter>");
    CHECK(sees("look at your paper again"), "the paper is checked");
    snprintf(s, sizeof(s), "<^u>%s<enter>", code + strlen(code) - 4);
    keys(s);
    CHECK(g_app.active_modal == MODAL_NONE && is("SELECT action FROM audit_log ORDER BY entry_id DESC LIMIT 1", "ENCRYPTED"), "done and noted");
    g_app.last_input_ms -= 5000;
    for (int i = 0; i < 100 && g_seal; i++) vault_tick(&g_app);
    CHECK(sh(ENC), "neither name nor letter can be read in any file, copies and all");
    CHECK(sh("[ -f '" P "1001/documents/letter one.txt.fdx' ] && [ -f '" P "1001/xrays/left x.raw.fdx' ] && "
             "[ -z \"$(find " P " -name summary.txt -o -name '*Roe*' -o -name '*.part')\" ]"), "folders have numbers only");
    keys("<f1>fRoe<enter>f");
    CHECK(sees("documents/letter one.txt") && !sees(".fdx") && sees("xrays/left x.raw"), "the page lists them as ever");
    keys("<down><down>letter<enter>");
    for (int i = 0; i < 100 && !sh("[ -s build/run/files/opened ]"); i++) usleep(20000);
    CHECK(sh("grep -q 'patients/.open/1001-letter one.txt$' build/run/files/opened && "
             "[ \"$(cat '" P ".open/1001-letter one.txt')\" = one ]"), "it opens as it was");
    fd_files_tidy(g_data.store);
    CHECK(sh("[ ! -e " P ".open ]"), "and is gone at the end");
    (void)sh("echo 'Roe, Jane two' > build/run/files/in/two.txt; echo 'Roe, Jane three' > '" P "1001/images/three.txt'");
    char name[256];
    CHECK(fd_files_add(g_files_dir, "documents", "build/run/files/in/two.txt", name, sizeof(name)) && strcmp(name, "documents/two.txt") == 0 &&
          fd_files_add(g_files_dir, "documents", "build/run/files/in/two.txt", name, sizeof(name)) && strcmp(name, "documents/two.txt") == 0,
          "a new file, twice: there once");
    keys("<esc><esc><esc><esc>fRoe<enter>f");
    CHECK(sees("images/three.txt") && sees("documents/two.txt") && sh(ENC), "what somebody drops in is encrypted when the page opens");
    keys("<esc><esc><esc><esc>aEncryption<enter>");
    CHECK(sees("The clinic is encrypted (AES-256)"), "a menu now");
    keys("2wrong horse battery<enter>");
    CHECK(sees("That is not the password") && !sees(code + 35), "the code only for who knows the password");
    keys("<^u>correct horse battery<enter>");
    CHECK(sees(code + 35), "then it shows again");
    /* the agent wants a backup: a window for the password, whatever tab is open */
    static const char *const BACK[] = { TOOL_SSE("backup", "{}"), SAY_SSE("There is a copy now.") };
    #define COPY "ls build/run/files/backups | grep -qE '[0-9]-[0-9]{6}[.]db$'"
    FdChatLlm *l = &g_agent.cfg.llm, was = *l;
    const int auto_was = g_agent.cfg.autopilot;
    l->anthropic = true;
    l->timeout_s = 20;
    g_agent.cfg.cache = false;
    (void)sh("rm -f build/run/files/backups/*-[0-9][0-9][0-9][0-9][0-9][0-9].db");
    const pid_t p = serve(BACK, 2, false, "build/run/files/request", l->url, sizeof(l->url));
    keys("<esc><esc><f7>iback up the clinic<enter><f1>");
    CHECK(settle(NULL) && g_agent.pass, "the agent asks for a backup");
    keys("a");
    backup_tick(&g_app);
    CHECK(!sees("The agent wants to back up"), "not over what somebody is doing");
    keys("<esc>");
    backup_tick(&g_app);
    CHECK(g_app.active_modal == MODAL_FORM && sees("The agent wants to back up the clinic") && sees("does not get to see it"), "a window asks for the password");
    keys("wrong horse battery<enter>");
    CHECK(sees("That is not the password") && !sees("wrong horse") && g_agent.pass && !sh(COPY), "a wrong one makes no copy");
    keys("<esc>");
    backup_tick(&g_app);
    CHECK(g_app.active_modal == MODAL_NONE && g_agent.pass, "Esc closes it, and it does not come again by itself");
    keys("<f7>");
    g_plan_ms = 0;
    CHECK(sees("[1] back up the clinic now") && !sees("[A] accept"), "the plan waits in the agent's tab");
    keys("a");
    CHECK(g_agent.cfg.autopilot == auto_was && g_agent.pass, "A does not switch the asking off beside it");
    keys("<esc>y");
    CHECK(g_app.active_modal == MODAL_FORM && !sh(COPY), "Y alone does not make it");
    keys("correct horse battery<enter>");
    CHECK(sh(COPY) && sees("The clinic is backed up") && settle(NULL) && sees("There is a copy now.") && sees("backup (done)"), "the password does");
    CHECK(served(p) && sh("grep -q 'is backed up' build/run/files/request && ! grep -q 'horse battery' build/run/files/request"), "which the model never gets");
    fd_agent_reset(&g_agent);
    *l = was;
    keys("<esc><esc><f1>");
    #undef COPY
    /* nobody has a sign-in here: the first one is not for whoever comes along */
    keys("<esc><esc>asign<enter>zz<tab>1234<tab>1234<tab>wrong horse battery<^s>");
    CHECK(sees("That is not the password") && fd_staff_count(g_data.store) == 0, "the first sign-in only with the clinic's password");
    keys("<^u>correct horse battery<^s>");
    CHECK(fd_staff_count(g_data.store) == 1 && g_app.active_modal == MODAL_NONE, "with it, it works");
    fd_store_exec(g_data.store, "DELETE FROM staff", NULL, 0, NULL, NULL, 0);
    g_app.staff = 0;
    g_data.store->user[0] = '\0';
    keys("<esc>aEncryption<enter>1correct horse battery<enter>another long one<enter>another long one<enter>");
    snprintf(b, sizeof(b), "%s", fd_store_file(g_data.store));
    CHECK(sees("The new password counts from now on") && fd_vault_right(b, "another long one") && !fd_vault_right(b, "correct horse battery"),
          "another password");
    keys("aEncryption<enter>3another long one<enter>");
    CHECK(!fd_vault_on() && sees("without a password again") && sh("[ \"$(cat '" P "1001/documents/letter one.txt')\" = one ] && "
          "cmp 'build/run/files/in/two.txt' '" P "1001/documents/two.txt' && [ -z \"$(find " P " -name '*.fdx')\" ]"), "and back again");
    unsetenv("FD_OPENER");
    #undef P
    #undef ENC
}

/* Folders for the agent, a change to a file, and a word while it works. */
static void test_folders(void) {
    static const char *const SAID[] = { TOOL_SSE("read", "{\\\"path\\\":\\\"note.txt\\\"}"),
        TOOL_SSE("edit", "{\\\"path\\\":\\\"note.txt\\\",\\\"edits\\\":[{\\\"old_text\\\":\\\"one\\\",\\\"new_text\\\":\\\"two\\\"}]}"),
        SAY_SSE("The note is changed."), SAY_SSE("You are welcome."), SAY_SSE("One note was changed.") };
    char v[600], full[500];
    int st;
    CHECK(sh("mkdir -p 'build/run/files/My Papers' && printf 'first\\none\\nlast\\n' > 'build/run/files/My Papers/note.txt'"), "a scene");
    keys("<esc><esc><f7><esc>f");
    CHECK(sees("Folders and files the agent may use") && sees("Open a folder or file to the agent") &&
          sees("Your own tasks and rules"), "F in the agent's tab");
    keys("<enter>build/run/files/None<^s>");
    CHECK(g_app.active_modal == MODAL_FORM && sees("no such file or folder"), "a wrong path is noticed");
    keys("<^u>build/run/files/My Papers<^s>");
    CHECK(g_app.active_modal == MODAL_NONE && fd_setting_get(g_data.store, "folder_0", v, sizeof(v)) && v[0] == 'w' &&
          strstr(v, "/build/run/files/My Papers"), "a folder is opened and kept");
    keys("f");
    CHECK(sees("files/My Papers"), "it is listed");
    keys("Papers<enter>");
    CHECK(sees("It may read and change files there") && sees("It may only read there"), "what it may do there");
    keys("only<enter>");
    CHECK(!g_agent.cfg.place[0].save && fd_setting_get(g_data.store, "folder_0", v, sizeof(v)) && v[0] == 'r', "only read");
    keys("fPapers<enter>change<enter>");
    CHECK(g_agent.cfg.place[0].save, "and change again");

    FdChatLlm *l = &g_agent.cfg.llm, was = *l;
    l->anthropic = true;
    l->timeout_s = 20;
    g_agent.cfg.cache = false;
    const pid_t p = serve(SAID, 5, false, "build/run/files/request", l->url, sizeof(l->url));
    keys("iwrite two in the note<enter>");
    keys("thank you<enter>");
    CHECK(g_chat_busy && g_next[0] && !g_data.chat_input[0] && sees("(next: thank you)"), "writing goes on while it works");
    CHECK(settle(NULL) && g_agent.state == FD_AGENT_CONFIRM && !g_next[0] && sees("thank you"), "that goes along with the next step");
    CHECK(sees("[1] change file: ") && sees("    - one") && sees("    + two") && sees("[Y] accept"), "the change is shown line by line");
    CHECK(sh("grep -q one 'build/run/files/My Papers/note.txt'"), "and not made yet");
    g_plan_ms = 0;
    keys("y");
    CHECK(settle(NULL) && sees("The note is changed.") && sh("grep -q two 'build/run/files/My Papers/note.txt' && "
          "grep -q one build/run/files/old-files/*/note.txt"), "Y saves it, and the old one is kept");
    CHECK(sees("read note.txt (3 lines)") && sees("edit note.txt (done)"), "what it did is named");
    /* one that comes too late for the turn follows it */
    keys("a question<enter>and another<enter>");
    for (int i = 0; i < 400 && (g_chat_busy || g_next[0]); i++) { usleep(20000); tui_poll_chat(&g_app); }
    CHECK(sees("You are welcome.") && sees("and another") && sees("One note was changed."), "after the answer: the next question");
    CHECK(served(p), "all of it went to the model");
    const size_t said = g_data.msg_count;
    keys("/reset<enter>/resume<enter>");
    CHECK(said > 3 && g_agent.msgs.n && sees("One note was changed."), "/resume brings the last conversation back");
    keys("/history<enter>");
    CHECK(sees("a question") && sees("/resume 12"), "/history lists it");
    g_cf = g_agent.cfg;
    snprintf(g_cf.llm.model, sizeof(g_cf.llm.model), "another-model");
    cf_save(&g_app);
    CHECK(strcmp(g_agent.cfg.llm.model, "another-model") == 0 && g_agent.talk.n && strstr(g_agent.msgs.p, "You are welcome.") &&
          sees("One note was changed."), "another model in the settings: the conversation goes on, here and for the model");
    fd_os_path("build/run/files", full, sizeof(full));
    snprintf(v, sizeof(v), "look at @%s/My P<tab>", full);
    keys("/reset<enter>");
    keys(v);
    CHECK(g_app.active_view == VIEW_CHAT && strstr(g_data.chat_input, "/build/run/files/My Papers/"), "Tab completes a path");
    keys("<^u><esc>fPapers<enter>close<enter>");
    CHECK(!g_agent.cfg.place[0].path[0] && fd_setting_get(g_data.store, "folder_0", v, sizeof(v)) && !v[0], "closed again");
    waitpid(p, &st, WNOHANG);
    fd_agent_reset(&g_agent);
    *l = was;
    /* the clinic's own task */
    setenv("FD_OPENER", "build/run/files/opener", 1);
    keys("fown<enter>");
    CHECK(sh("[ -f build/run/files/agent/how-to.txt ]") && sees("how-to.txt"), "the folder for own tasks");
    CHECK(sh("printf '# Count the gloves\\nCount them.\\n' > build/run/files/agent/gloves.md"), "a task");
    keys("<esc>a");
    keys("ready<enter>");
    CHECK(sees("Count the gloves"), "stands among the ready-made ones");
    keys("<esc><esc>");
    unsetenv("FD_OPENER");
    /* a line of a file that is too long for the screen stays one line */
    static const char *const LINE[] = { "    + aaaa bbbb cccc dddd", "     [2] delete patient", "[1] x" };
    Wrap t = { "    + aaaa bbbb cccc dddd [2] delete patient\n[1] x", 0 };
    char line[WRAP_LINE];
    bool same = true;
    for (int i = 0; i < 3; i++) same = same && wrap_line(&t, 26, line) && strcmp(line, LINE[i]) == 0;
    CHECK(same && !wrap_line(&t, 26, line), "no part of it passes for another");
    keys("<f1>");
}

/* What a terminal makes of the bytes sent: emoji and Chinese take two cells there,
 * and to write over one half blanks the other. */
enum { TERM_ROWS = 50, TERM_COLS = 160 };
static char g_term[TERM_ROWS][TERM_COLS + 1][5];

static void term_put(int y, int x, const char *s) {
    if (y >= TERM_ROWS || x >= TERM_COLS) return;
    if (!g_term[y][x][0] && x) strcpy(g_term[y][x - 1], " ");
    if (!g_term[y][x + 1][0]) strcpy(g_term[y][x + 1], " ");
    strcpy(g_term[y][x], s);
}

static const char *term_row(int y) { /* the frame goes out; what the terminal then shows */
    static char out[TERM_COLS * 4 + 1], *b;
    static int row, col;
    const int was = g_out_fd;
    g_out_fd = open("build/run/term", O_RDWR | O_CREAT | O_TRUNC, 0600);
    (void)renderer_flush(&g_app.renderer);
    const off_t n = lseek(g_out_fd, 0, SEEK_END);
    b = (char *)calloc(1, (size_t)n + 1);
    if (pread(g_out_fd, b, (size_t)n, 0) != n) g_fail++;
    close(g_out_fd);
    g_out_fd = was;
    for (const char *p = b; *p;) {
        if (*p == '\x1b') {
            const char *e = p + 2 + strcspn(p + 2, "HJmhl");
            if (*e == 'H') { sscanf(p + 2, "%d;%d", &row, &col); row--; col--; }
            if (*e == 'J') for (int i = 0; i < TERM_ROWS * (TERM_COLS + 1); i++) strcpy(g_term[i / (TERM_COLS + 1)][i % (TERM_COLS + 1)], " ");
            p = e + 1;
            continue;
        }
        char c[5] = "";
        const char *q = p;
        const uint32_t cp = fd_utf8(&q);
        memcpy(c, p, (size_t)(q - p));
        p = q;
        term_put(row, col++, c);
        if (cp >= 0x1F300 || (cp >= 0x4E00 && cp < 0xA000) || cp == 0x2705) {
            term_put(row, col, " ");
            if (row < TERM_ROWS && col < TERM_COLS) g_term[row][col][0] = '\0';
            col++;
        }
    }
    free(b);
    out[0] = '\0';
    for (int x = 0; x < TERM_COLS; x++) strcat(out, g_term[y][x]);
    return out;
}

static void term_line(const char *s) {
    draw_fill(&g_app.renderer, 3, 0, TERM_COLS, 1, BG_DEFAULT);
    draw_raw(&g_app.renderer, 3, 2, s, FG_DEFAULT, BG_DEFAULT, 0, 60);
}

static bool term_has(const char *want) {
    const char *got = term_row(3);
    if (strncmp(got, want, strlen(want)) != 0) printf("     got \"%.60s\"\n", got);
    return strncmp(got, want, strlen(want)) == 0;
}

static int first_word(void) { /* the number of the first "w1234" on the screen */
    int n = 0;
    for (const char *p = screen(); (p = strchr(p, 'w')) != NULL; p++) if (sscanf(p, "w%4d", &n) == 1) return n;
    return 0;
}

/* The words of a model stay where they are: while it thinks, when it has thought,
 * and beside characters that take more or less than one cell. */
static uint32_t roll(size_t n) {
    static uint32_t seed = 7;
    seed = seed * 1103515245u + 12345u;
    return (seed >> 8) % (uint32_t)n;
}

/* Any text, cut into lines of any width: nothing of it is lost, nothing goes beside its place. */
static void test_cuts(void) {
    static const char *const BIT[] = { "a", "word", " ", "  ", "\n", "\xF0\x9F\xA6\xB7", "\xE7\x89\x99", "\xD8\xB3\xD9\x86",
        "\xD9\x84\xD8\xA7", "\xD9\x8E", "12", "(", ")", "/", "%", "-", "    ", "\xE2\x80\x8D", "\xEF\xB8\x8F", "a-very-long-word-without-any-end", "." };
    bool all = true, fits = true;
    for (int i = 0; i < 4000; i++) {
        char t[1200], out[1300], in[1200];
        size_t n = 0, a = 0, b = 0;
        for (uint32_t k = roll(60); k; k--) {
            const char *s = BIT[roll(sizeof(BIT) / sizeof(BIT[0]))];
            memcpy(t + n, s, strlen(s));
            n += strlen(s);
        }
        if (i % 5 == 0 && n) t[roll(n)] = (char)(128 + roll(128)); /* half a letter */
        t[n] = '\0';
        char *own = strdup(t); /* ends at a locked page */
        const int w = (int)(roll(4) ? 2 + roll(60) : roll(700));
        char line[WRAP_LINE];
        for (Wrap l = { own, 0 }; wrap_line(&l, w, line);) {
            const char *s = line;
            if (strlen(s) >= WRAP_LINE || (w > 1 && i % 5 && fd_cols(s) > (size_t)w)) fits = false;
            for (; *s; s++) if (*s != ' ') out[b++] = *s;
        }
        for (const char *s = own; *s; s++) if (*s != ' ' && *s != '\n') in[a++] = *s;
        if (a != b || memcmp(in, out, a) != 0) all = false;
        uint32_t *c = (uint32_t *)malloc(FD_CELLS * sizeof(*c));
        const size_t max = roll(2) ? roll(40) : roll(FD_CELLS + 9), got = fd_cells(own, c, max, i & 1);
        if (got > max || got > FD_CELLS) fits = false;
        for (size_t k = 0; i % 5 && k < got; k++) if (fd_width(c[k]) == 2 && (k + 1 >= got || c[k + 1] != FD_HALF)) fits = false;
        free(c);
        const size_t cap = 1 + roll(50);
        char *small = (char *)malloc(cap);
        text_copy(small, cap, own);
        if (strncmp(small, own, strlen(small)) != 0) all = false;
        free(small);
        free(own);
    }
    for (uint32_t c = 0; c < 0x110000u; c++) if (fd_width(c) != fd_width_of(c)) fits = false; /* the short way says the same */
    CHECK(all, "4000 texts cut into lines: not one letter is missing");
    CHECK(fits, "and none is wider than its place");
}

static void test_words(void) {
    TuiRenderer *const r = &g_app.renderer;
    char w[40];
    renderer_free(r);
    (void)renderer_alloc(r, TERM_ROWS, TERM_COLS);
    draw_fill(r, 0, 0, TERM_COLS, TERM_ROWS, BG_DEFAULT);
    term_line("tooth 14 hurts");
    CHECK(term_has("  tooth 14 hurts   "), "plain words arrive");
    term_line("ok \xE2\x9C\x85 tooth \xF0\x9F\xA6\xB7 hurts \xE7\x89\x99 much");
    CHECK(term_has("  ok \xE2\x9C\x85 tooth \xF0\x9F\xA6\xB7 hurts \xE7\x89\x99 much   "), "words after an emoji are whole");
    term_line("ok \xE2\x9C\x85 teeth \xF0\x9F\xA6\xB7 hurt \xE7\x89\x99 much");
    CHECK(term_has("  ok \xE2\x9C\x85 teeth \xF0\x9F\xA6\xB7 hurt \xE7\x89\x99 much   "), "also when only some of them change");
    term_line("ok  \xE2\x9A\xA0\xEF\xB8\x8F Jose\xCC\x81 waits");
    CHECK(term_has("  ok  \xE2\x9A\xA0 Jose waits   "), "signs without a width of their own shift nothing");
    fd_arabic = true;
    term_line("\xD8\xB3\xD9\x86 \xF0\x9F\xA6\xB7 14");
    CHECK(strstr(term_row(3), "   14 \xF0\x9F\xA6\xB7 \xEF\xBB\xA6\xEF\xBA\xB3  "), "in Arabic too");
    term_line("\xD8\xB3\xD9\x86 \xE7\x89\x99\xE7\x89\x99 14");
    CHECK(strstr(term_row(3), "  \xE7\x89\x99\xE7\x89\x99 14 "), "and two of them side by side");
    fd_arabic = false;
    r->full_redraw = true;

    /* a field full of wide characters shows its end */
    keys("<esc><esc><f1>n");
    for (int i = 0; i < 84; i++) keys("\xE7\x89\x99");
    keys("Z");
    CHECK(sees("\xE7\x89\x99\xE7\x89\x99\xE7\x89\x99\xE7\x89\x99\xE7\x89\x99Z\xE2\x96\x8F"), "a field longer than the form shows its end");
    keys("<esc><f7>");

    fd_agent_reset(&g_agent);
    chat_clear();
    g_trace.n = 0;
    tui_set_view(&g_app, VIEW_CHAT);
    g_chat_busy = true;
    g_chat_t0 = fd_now_ms();
    bool first = true;
    for (int i = 1; i <= 4000; i++) {
        snprintf(w, sizeof(w), "w%04d ", i);
        (void)chat_on(NULL, FD_TOK_THINK, w);
        if (i % 25 == 0 && i <= 500) first = first && sees("w0001 w0002 w0003");
    }
    CHECK(first, "its first thoughts stay on the screen while there is room");
    g_data.chat_scroll = 100000;
    CHECK(sees("w0001 w0002"), "and can be scrolled back to later");
    g_data.chat_scroll = 40;
    const int at = first_word();
    for (int i = 0; i < 400; i++) (void)chat_on(NULL, FD_TOK_THINK, "more words ");
    CHECK(at > 1000 && first_word() == at, "what is being read there does not move away");
    g_chat_busy = false;
    trace_step();
    size_t n = 0;
    for (int i = 1; i <= 1200; i++) n += (size_t)snprintf(g_agent.reply + n, sizeof(g_agent.reply) - n, "a%04d ", i);
    chat_pump(&g_app);
    g_data.chat_scroll = 0;
    CHECK(sees("a1200"), "the end of a long answer is there");
    g_data.chat_scroll = 100000;
    CHECK(sees("w0001 w0002"), "with all the thoughts before it");
    bool all = true;
    for (int i = 100; i <= 1200; i += 100) {
        snprintf(w, sizeof(w), "a%04d ", i);
        bool seen = false;
        for (size_t s = 0; s < 60 && !seen; s += 20) { g_data.chat_scroll = s; seen = sees(w); }
        all = all && seen;
    }
    CHECK(all, "and none of its words is missing");
    /* long thoughts must not push the end of the newest message out */
    g_chat_busy = true;
    for (int i = 0; i < 60000; i++) (void)chat_on(NULL, FD_TOK_THINK, "a\n");
    (void)chat_on(NULL, FD_TOK_TEXT, "the newest word");
    CHECK(sees("the newest word"), "the newest is shown however much there was before");
    g_chat_busy = false;
    trace_step();
    keys("/reset<enter>");
    keys("<f1>");
}

/* What nobody may do at a screen that somebody left open; the packed copy; everything deleted.
 * On the database of test_files. */
static void packed_now(void) {
    for (int i = 0; i < 3000 && atomic_load(&g_pack.state) == 1; i++) usleep(10000);
    pack_tick(&g_app);
}

static void test_safe(void) {
    #define HAS(patients, staff) (is("SELECT count(*) FROM patients", #patients) && fd_staff_count(g_data.store) == staff)
    #define LOCKED (g_app.active_modal == MODAL_LOCK_SCREEN && sees("That was not your PIN"))
    #define IN "jd<enter>1234<enter>"
    #define STICK "build/run/files/stick"
    char key[FD_PACK_KEY], b[200], code[FD_NUKE_CODE];
    bool search, ok = true;
    fd_setting_set(g_data.store, "demo", "1"); /* else the form to encrypt it comes up each time */
    keys("<esc><esc><esc><f11><end>");
    CHECK(sees("NUKE DATABASE") && sees("nothing is deleted before you have confirmed it"), "the last line of the settings");
    keys("<enter>");
    CHECK(g_app.active_modal == MODAL_NONE && sees("Sign in with initials"), "not where nobody signs in");
    keys("asign<enter>jd<tab>1234<tab>1234<^s><f11><end><enter>");
    CHECK(g_app.active_modal == MODAL_NONE && sees("less than a day old"), "nor for who has just given themselves a PIN");
    fd_store_exec(g_data.store, "DELETE FROM audit_log", NULL, 0, NULL, NULL, 0); /* as if it were a week old */

    keys("asign<enter>xx<tab>9999<tab>9999<tab>0000<^s>");
    CHECK(LOCKED && HAS(2, 1), "a PIN for somebody else only with one's own: else the screen locks");
    keys(IN);
    CHECK(g_app.active_modal == MODAL_NONE, "and the form is gone");
    keys("asign<enter>xx<tab>9999<^l>" IN);
    CHECK(g_app.active_modal == MODAL_NONE, "a form with a PIN in it is not kept for whoever comes next");
    keys("asign<enter>xx<tab>9999<tab>9999<tab>1234<^s>");
    CHECK(HAS(2, 2), "with it, it works");
    keys("aremove a person<enter>xx<tab>4321<^s>");
    CHECK(LOCKED && HAS(2, 2), "the same for taking one away");
    keys(IN "arooms<enter><tab><tab>build/run<tab><tab>4321<^s>");
    CHECK(LOCKED && (!fd_setting_get(g_data.store, "copy_to", b, sizeof(b)) || !b[0]), "and for a copy on a stick");
    keys(IN "aa second step<enter>000000<tab>4321<enter>");
    CHECK(LOCKED && !fd_staff_second(g_data.store, "JD"), "nobody locks them out with another phone");
    keys(IN "aEncryption<enter>correct horse battery<tab>correct horse battery<tab>4321<^s>");
    CHECK(LOCKED && !fd_vault_on(), "nor with a password of their own");
    keys(IN);

    (void)sh("mkdir -p " STICK);
    keys("aPacked copy<enter><^u>" STICK "<tab>short<tab>short<tab>1234<^s>");
    CHECK(sees("At least 10 characters"), "a short key is none");
    keys("<esc>aPacked copy<enter><^u>" STICK "<tab><tab><tab>4321<^s>");
    CHECK(LOCKED && !atomic_load(&g_pack.state), "nobody takes everything along without a PIN");
    keys(IN "aPacked copy<enter><^u>" STICK "<tab><tab><tab>1234<^s>");
    snprintf(key, sizeof(key), "%s", g_pack.key);
    CHECK(strlen(key) == FD_PACK_KEY - 1 && sees(key) && sh("[ -z \"$(ls " STICK ")\" ]"), "a key is made, and nothing packed before it is written down");
    keys("<esc>");
    CHECK(!atomic_load(&g_pack.state) && !g_pack.key[0], "Esc: no copy whose key nobody has");
    keys("aPacked copy<enter><^u>" STICK "<tab><tab><tab>1234<^s>XXXX<enter>");
    snprintf(key, sizeof(key), "%s", g_pack.key);
    CHECK(sees("look at your paper again"), "the paper is checked");
    snprintf(b, sizeof(b), "<^u>%s<enter>", key + strlen(key) - 4);
    keys(b);
    packed_now();
    CHECK(sees("The packed copy is there") && !g_pack.key[0] && sh("mv " STICK "/frontdesk-*.fdz " STICK "/c.fdz && ! grep -q 'Roe\\|SQLite' " STICK "/c.fdz"), "packed");

    keys("<f11><end><enter>");
    CHECK(sees("the six digits are") && strlen(g_data.store->nuke) == 6 && sees("folders stay") && !voice_line(&g_app, &search), "the digits are shown, and have to be typed");
    keys("<esc>");
    CHECK(!g_data.store->nuke[0], "with the window they are gone");
    uint32_t rnd = 7;
    for (int i = 0; i < 60; i++) { /* whoever holds a key down, pastes or guesses */
        rnd = rnd * 1664525u + 1013904223u;
        keys("<enter>");
        snprintf(code, sizeof(code), "%s", g_data.store->nuke);
        ok = ok && strlen(code) == 6;
        snprintf(b, sizeof(b), "%06u<tab>1234<enter><enter><enter>", (unsigned)(rnd >> 8) % 1000000u);
        if (strncmp(b, code, 6) == 0) b[0] = b[0] == '9' ? '0' : '9';
        keys(b);
        ok = ok && g_app.active_modal == MODAL_FORM && g_form.warned; /* too fast for an answer */
        g_ask_ms -= 1000;
        keys("<enter>");
        ok = ok && g_app.active_modal == MODAL_NONE;
    }
    CHECK(ok && HAS(2, 2) && sees("Those are not the digits"), "60 wrong tries: nothing");
    #define OPEN(rest) (keys("<enter>"), snprintf(b, sizeof(b), "%s" rest, g_data.store->nuke), keys(b))
    OPEN("<tab>1234<enter>");
    CHECK(sees("This deletes 2 patients and") && sees("Press Enter again") && HAS(2, 2), "it asks once more, with numbers");
    keys("5");
    g_ask_ms -= 1000;
    keys("<enter>");
    CHECK(g_form.warned && HAS(2, 2), "something changed: it asks again");
    keys("<^l>" IN);
    CHECK(g_app.active_modal == MODAL_NONE && !g_data.store->nuke[0], "the lock closes it");
    OPEN("<tab>4321<enter>");
    g_ask_ms -= 1000;
    keys("<enter>");
    CHECK(LOCKED && HAS(2, 2) && sh("! ls build/run/files/backups | grep -q nuke"), "a wrong PIN: locked, nothing even begun");
    keys(IN);
    g_chat_busy = true;
    keys("<enter>");
    CHECK(g_app.active_modal == MODAL_NONE && !g_data.store->nuke[0], "not while the agent works");
    g_chat_busy = false;
    keys("<f1>fRoe<enter><esc><esc><esc><esc><f9><f11><end>");
    OPEN("<tab>1234<enter>");
    g_ask_ms -= 1000;
    keys("<enter>");
    CHECK(sees("All records are deleted") && strstr(g_tab.buf, "before-nuke-") /* a long path goes on in the next line */ &&
          HAS(0, 2) && sh("ls build/run/files/backups | grep -q nuke"), "all is right: done, and it says where the copy is");
    keys("<esc>");
    static const char *const TAB[] = { "<f1>", "<f2>", "<f3>", "<f4>", "<f5>", "<f6>", "<f7><esc>", "<f8>", "<f9>", "<f10>", "<f11>", "l1<enter>" };
    for (size_t i = 0; i < sizeof(TAB) / sizeof(TAB[0]); i++) { keys(TAB[i]); if (sees("Roe") || sees("#1001")) ok = false, printf("     %s\n%s", TAB[i], screen()); }
    CHECK(ok, "no screen shows anybody who was there");

    keys("<esc><esc><esc>aBring in<enter>" STICK "/c.fdz<tab>not the right key<^s>");
    packed_now();
    CHECK(sees("NOT OPENED") && !g_pack.got && !g_pack.key[0], "a wrong key");
    snprintf(b, sizeof(b), "aBring in<enter>" STICK "/c.fdz<tab>%s<^s>", key);
    keys(b);
    packed_now();
    CHECK(sees("It holds 2 patients") && sees("Your own PIN"), "the right one: what is in it");
    keys("1234<enter>");
    CHECK(g_app.running && g_app.active_modal == MODAL_FORM, "an Enter that came too soon is no answer");
    keys("<^l>" IN);
    CHECK(g_app.active_modal == MODAL_NONE && !g_pack.got && !atomic_load(&g_pack.state), "the lock drops it");
    keys(b);
    packed_now();
    g_ask_ms -= 1000;
    keys("4321<enter>");
    CHECK(LOCKED && !g_import && !g_pack.got && g_app.running, "nobody replaces the clinic without a PIN");
    keys(IN);
    keys(b);
    packed_now();
    g_ask_ms -= 1000;
    keys("1234<enter>");
    long long in[2] = { 0, 0 };
    CHECK(!g_app.running && g_import && fd_store_fits(g_import, in, b, sizeof(b)) && in[0] == 2, "with it, the program ends and brings it in");
    sqlite3_close(g_import);
    g_import = NULL;
    g_app.running = true;
    #undef HAS
    #undef LOCKED
    #undef IN
    #undef STICK
    #undef OPEN
}

static void test_nonsense(void) {
    static const char *const K[] = { "\x1b[A", "\x1b[B", "\x1b[C", "\x1b[D", "\x1b", "\r",
        "\t", "\x7f", "\x1b[Z", "\x1b[5~", "\x1b[6~", "\x1b[H", "\x1b[F", "\x13", "\x15",
        "\xD8\xA7", "\xF0\x9F\xA6\xB7", "\xC3", "\x0b", "\x1b[1", "~", "\x1b[I" };
    static const uint16_t SZ[][2] = { { 24, 80 }, { 30, 100 }, { 50, 200 }, { 5, 20 },
                                      { 24, 400 }, { 120, 80 }, { 1, 1 } };
    for (int i = 0; i < 7 * VIEW_COUNT; i++) {
        renderer_free(&g_app.renderer);
        (void)renderer_alloc(&g_app.renderer, SZ[i % 7][0], SZ[i % 7][1]);
        tui_set_view(&g_app, (TuiView)(i / 7));
        tui_layout_and_draw(&g_app);
    }
    g_chat_busy = true; /* nothing may be sent to a language model */
    uint32_t rnd = 12345;
    for (int i = 0; i < 30000; i++) {
        rnd = rnd * 1664525u + 1013904223u;
        const uint32_t v = rnd >> 8;
        if (i % 500 == 0) {
            renderer_free(&g_app.renderer);
            (void)renderer_alloc(&g_app.renderer, SZ[v % 7][0], SZ[v % 7][1]);
            tui_set_view(&g_app, (TuiView)(v / 7 % VIEW_COUNT));
        }
        const char *k = K[v % (sizeof(K) / sizeof(K[0]))];
        char c = (char)(32 + v / 64 % 95);
        /* the views that start other programs */
        if (g_app.active_view == VIEW_CHAT || g_app.active_view == VIEW_DIAGNOSIS)
            tui_set_view(&g_app, VIEW_TODAY_BOARD);
        if (v % 3 || c == 'q' || c == 'Q') tui_feed_bytes(&g_app, k, (ssize_t)strlen(k));
        else tui_feed_bytes(&g_app, &c, 1);
        if (g_app.active_modal == MODAL_LOCK_SCREEN) unlock(&g_app);
        if (i % 3 == 0) tui_layout_and_draw(&g_app);
        g_app.running = true;
    }
    g_chat_busy = false;
    CHECK(is("SELECT count(*)>0 FROM patients", "1") && pal_ok(g_pal[0].now), "30000 random keys");
    bool ok = false;
    CHECK(fd_audit_verify_chain(g_data.store, &ok) == FD_OK && ok,
          "and the audit log is intact");
}

/* A text the way the Arabic screen holds it. */
static const char *ar(const char *s) {
    static char out[FD_CELLS * 4];
    uint32_t c[FD_CELLS];
    size_t n = 0;
    const size_t cells = fd_cells(s, c, FD_CELLS, true);
    for (size_t i = 0; i < cells; i++) n += fd_utf8_put(c[i], out + n);
    out[n] = '\0';
    return out;
}

static bool cells_are(const char *s, bool mirror, const uint32_t *want, size_t n) {
    uint32_t c[FD_CELLS];
    const size_t got = fd_cells(s, c, FD_CELLS, mirror);
    bool same = got == n;
    for (size_t i = 0; i < n && same; i++) same = c[i] == want[i];
    for (size_t i = 0; i < got && !same; i++) printf("     %zu: %04x\n", i, (unsigned)c[i]);
    return same;
}

static void test_arabic(void) {
    char b[300];
    static const uint32_t SALAM[] = { 0xFEB3, 0xFEFC, 0xFEE1 };
    static const uint32_t TURNED[] = { 0xFEE1, 0xFEFC, 0xFEB3 };
    static const uint32_t ROOM[] = { 0xFECD, ' ', '2', '1', ' ', '0', '2', '1', '0', 'D' };
    static const uint32_t MIXED[] = { 'I', 'D', ' ', '7', ' ', 0xFECD, '.' };
    CHECK(cells_are("سلام", true, SALAM, 3) && cells_are("سلام", false, TURNED, 3),
          "Arabic letters are joined, lam and alef become one");
    CHECK(cells_are("غ 12 D0120", true, ROOM, 10) && cells_are("ID 7 غ.", false, MIXED, 7),
          "numbers and Latin words keep their own direction");
    CHECK(strcmp(fd_say("Not saved", b, sizeof(b)), "Not saved") == 0, "English stays English");
    /* a long line that ends in blanks, in memory that ends where the cells do */
    uint32_t *const c = (uint32_t *)malloc(FD_CELLS * sizeof(*c));
    char *const s = (char *)calloc(1, 1000);
    memset(s, ' ', 999);
    memcpy(s, "Jane", 4);
    CHECK(c && s && fd_cells(s, c, 4, false) == 4 && c[3] == 'e', "blanks that are cut off are no loss");
    memcpy(s + 6, "x", 1);
    CHECK(c && s && fd_cells(s, c, 4, false) == 4 && c[3] == 0x2026, "words are");
    CHECK(c && fd_cells("a\xED\xA0\x80z", c, 9, false) == 3 && c[1] == '?', "half an emoji is no character");
    free(c);
    free(s);
    fmt_cents(-50, b, sizeof(b));
    CHECK(strcmp(b, "-$0.50") == 0, "a small credit keeps its sign");

    fd_setting_set(g_data.store, "nopin", "1");
    g_app.staff = 0;
    g_first = true;
    lang_menu(&g_app);
    CHECK(sees("English") && !sees("F1"), "the first start asks for the language, alone");
    keys("2");
    CHECK(fd_arabic && fd_setting_get(g_data.store, "lang", b, sizeof(b)) && strcmp(b, "ar") == 0 &&
              g_app.active_modal == MODAL_MENU, "Arabic, and then whether it reads well");
    keys("<esc>");
    CHECK(!g_first && !g_term_bidi && g_app.active_modal == MODAL_NONE, "then the program opens");
    CHECK(sees(ar("اللوحة")) && sees(ar("المفاتيح")) && !sees("Board"), "the screen is in Arabic");
    CHECK(strcmp(fd_say("patient #7 not found", b, sizeof(b)), "المريض #7 غير موجود") == 0,
          "a message with a number in it is translated");
    CHECK(strcmp(fd_say("Gloves: LOW, 3 box left, order 9; Masks OUT", b, sizeof(b)),
                 "Gloves: قليل، بقي 3 box، اطلب 9؛ Masks: نفد") == 0, "and so is a list of them");
    static const char TAKEN[] = "REFUSED: operatory 1 is taken then by appointment #4, next free that day: 12:00";
    CHECK(strcmp(fd_say(TAKEN + 9, b, sizeof(b)),
                 "الغرفة 1: الوقت محجوز للموعد #4، أول وقت متاح ذلك اليوم: 12:00") == 0 &&
              strcmp(fd_say(TAKEN, b, sizeof(b)),
                     "مرفوض: الغرفة 1: الوقت محجوز للموعد #4، أول وقت متاح ذلك اليوم: 12:00") == 0,
          "a refusal is translated with its tag, and as a form shows it, without");

    keys("ى"); /* the key N */
    CHECK(g_app.active_modal == MODAL_FORM && strcmp(g_form.op, "add_patient") == 0,
          "a shortcut works on an Arabic keyboard");
    keys("محمد، علي<tab>٠١٠٠٥٥٥٠١٩٩<tab><tab>لا<^s>");
    CHECK(is("SELECT phone||allergies FROM patients WHERE name='محمد، علي'", "01005550199لا"),
          "an Arabic name, and Arabic digits as a phone number");
    if (g_app.active_modal != MODAL_NONE) puts(screen());
    keys("<f1>");
    tui_feed_bytes(&g_app, "لا", 4); /* one key on Windows: B */
    CHECK(g_app.active_modal == MODAL_FORM && strcmp(g_form.op, "add_appointment") == 0,
          "the key B, which writes two letters");
    keys("محمد");
    CHECK(sees(ar("محمد، علي")), "a patient is found by an Arabic name");
    char k[200];
    snprintf(k, sizeof(k), "<^u>#1002<tab><^u>%s<tab><^u>09:15<tab><^u>2<^s>", g_day);
    keys(k);
    CHECK(sees(ar("الوقت محجوز للموعد")) && !sees("is taken"), "a taken room is refused in Arabic");
    keys("<esc><f3>");
    const fd_utc_t day = g_data.day0;
    keys("<left>");
    CHECK(g_data.day0 > day, "the left arrow goes forward on a page read from the right");
    keys("<right><f1>");
    static const struct { const char *q, *want; } K[] = {
        { "ش", "a" }, { "٣", "3" }, { "؟", "?" }, { "ﻻ", "b" }, { "ّ", "" } };
    for (size_t i = 0; i < sizeof(K) / sizeof(K[0]); i++) {
        const char *p = K[i].q;
        CHECK(fd_key_latin(fd_utf8(&p)) == K[i].want[0], "an Arabic key");
    }
    keys("nHalf a name");
    keys("<f12>");
    CHECK(!fd_arabic && sees("Half a name") && sees("New patient") && g_app.active_modal == MODAL_FORM,
          "F12 is English at once, and the form stays as it was");
    keys("<f12>");
    CHECK(fd_arabic && sees(ar("مريض جديد")) && sees(ar("English")), "and Arabic; the header names the other one");
    keys("<esc><f12><f12>");
    CHECK(fd_arabic && g_app.active_modal == MODAL_NONE, "nothing is asked again");
    lang_menu(&g_app);
    keys("1");
    CHECK(!fd_arabic && sees("Board") && fd_setting_get(g_data.store, "lang", b, sizeof(b)) &&
              strcmp(b, "en") == 0,
          "and back to English");
}

/* As main() ends: what is still there afterwards is a leak (guard.c). */
static int over(int rc) {
    fd_llm_stop();
    fd_agent_free(&g_agent);
    chat_clear();
    fd_ascii_free(g_ascii);
    fd_clinical_engine_free(g_eng);
    fd_clinical_know_close(g_know);
    renderer_free(&g_app.renderer);
    fd_store_close(g_data.store);
    return rc;
}

int test_tui(int argc, char **argv);
int test_tui(int argc, char **argv) {
    setenv("http_proxy", "http://127.0.0.1:9", 1); /* local models must not go through it */
    if (argc == 5) {
        if (!start(argv[1], atoi(argv[2]), atoi(argv[3]))) return 1;
        lang_load(g_data.store);
        keys(argv[4]);
        for (int i = 0; i < 200 && g_eng && fd_clinical_busy(g_eng); i++, usleep(100000)) tui_poll_engine(&g_app); /* an X-ray */
        tui_layout_and_draw(&g_app);
        g_app.renderer.full_redraw = true;
        return over(renderer_flush(&g_app.renderer) ? 0 : 1);
    }
    setenv("TZ", "EET-2", 1); /* not UTC: times must be the clinic's */
    tzset();
    /* What works on files has a database of its own: side by side with the rest.
     * "test_tui files" runs it alone. */
    static char out[1 << 16];
    const pid_t files = argc == 2 ? 0 : fork();
    if (files == 0) {
        setvbuf(stdout, out, _IOFBF, sizeof(out));
        if (!start(":memory:", 40, 120)) return 1;
        test_files();
        test_second_copy();
        test_sealed();
        test_folders();
        test_safe();
        return over(g_fail != 0);
    }
    if (!start(":memory:", 40, 120)) return 1;
    fd_local_fmt(fd_local_day(g_data.now_utc, 1) + 43200, "%Y-%m-%d", g_day, sizeof(g_day));
    test_patients();
    test_booking();
    test_agent_tab();
    test_auto();
    test_menu_visit();
    test_visit();
    test_stock();
    test_sending();
    test_lists();
    test_every_action();
    test_keys();
    test_lock();
    test_second_step();
    test_colors();
    test_calendar();
    test_net();
    test_settings();
    test_look();
    test_voice();
    test_llm();
    test_options();
    test_share();
    test_arabic();
    test_cuts();
    test_words();
    test_nonsense();
    fd_arabic = true;
    test_nonsense();
    fd_arabic = false;
    int st = 1;
    waitpid(files, &st, 0);
    g_fail += st != 0;
    printf(g_fail ? "\n%d FAILED\n" : "\nALL PASS\n", g_fail);
    return over(g_fail ? 1 : 0);
}
