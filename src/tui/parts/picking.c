/* Keys in menus and lists, and signing in.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- menus and tables ---- */
static void menu_key(TuiApp *app, int k) {
    int n = 0, at = -1;
    while (menu_at(n) >= 0) n++;
    if (k == K_ESC) {
        dialog_close(app);
        if (g_first) g_menu.pick(app, g_menu.pick == lang_pick && fd_arabic); /* as it stands */
        return;
    }
    if (k == K_UP && g_menu.sel > 0) g_menu.sel--;
    else if (k == K_DOWN && g_menu.sel + 1 < n) g_menu.sel++;
    else if (k == K_PGUP || k == K_HOME) g_menu.sel = k == K_HOME || g_menu.sel < 10 ? 0 : g_menu.sel - 10;
    else if (k == K_PGDN || k == K_END) g_menu.sel = k == K_END || g_menu.sel + 10 >= n
                                                         ? (n ? n - 1 : 0) : g_menu.sel + 10;
    else if (k == '\r' || k == '\n') at = menu_at(g_menu.sel);
    else if (!g_menu.find[0] && k >= '1' && k <= '9') at = menu_at(k - '1');
    else if (text_key(g_menu.find, sizeof(g_menu.find), k)) g_menu.sel = 0;
    if (at < 0) return;
    const int id = g_menu.it[at].id;
    dialog_close(app); /* first: what it picks may open the next dialog */
    g_menu.pick(app, id);
    if (app->active_modal == MODAL_TABLE) table_load(app);
}

static void perio_of(TuiApp *app, fd_id_t id) {
    dialog_close(app);
    tui_set_view(app, VIEW_PERIO);
    g_pc_pat = id;
    pc_load(app);
}

/* Enter on a row: open what it is about. */
static void table_pick(TuiApp *app) {
    char key[80], c2[80], c3[80], last[80], title[200];
    int cols = 1;
    if (!table_cell(0, key, sizeof(key))) return;
    while (table_cell(cols, last, sizeof(last))) cols++;
    table_cell(cols - 1, last, sizeof(last)); /* the status, where there is one */
    table_cell(2, c2, sizeof(c2));
    table_cell(3, c3, sizeof(c3));
    const fd_id_t id = strtoll(key + (key[0] != '\0'), NULL, 10);
    switch (key[0]) {
        case 'p': /* from the perio tab the list picks whose chart to show */
            if (app->active_view == VIEW_PERIO && g_tab.list == L_PATIENTS) perio_of(app, id);
            else card_open(app, id);
            break;
        case 'v': dialog_close(app); go_visit(app, id); break;
        case 'e': perio_of(app, g_tab.patient); break;
        case 'f': ref_menu(app, id); break;
        case 'n': {
            char sql[96];
            static char body[8192];
            bool cut;
            snprintf(sql, sizeof(sql), "SELECT body FROM clinical_notes WHERE note_id=%lld", (long long)id);
            if (fd_store_rows(g_data.store, sql, NULL, body, sizeof(body), &cut) != FD_OK) break;
            const char *nl = strchr(body, '\n');
            text_open(app, "Clinical note", nl ? nl + 1 : "");
            break;
        }
        case 't':
            snprintf(title, sizeof(title), "%.20s %.70s", c2, c3);
            form_open(app, "set_treatment", title, "status=planned/accepted/scheduled/completed/declined");
            form_about(id, NULL);
            form_set("status", "%s", last);
            break;
        case 'r':
            snprintf(title, sizeof(title), T("Recall: %.40s %.40s"), c2, c3);
            form_open(app, "set_recall", title, "status=due/contacted/booked/done/declined due_date");
            form_about(id, NULL);
            form_set("status", "%s", last);
            table_cell(1, c2, sizeof(c2));
            form_set("due_date", "%s", c2);
            break;
        case 'c':
            snprintf(title, sizeof(title), T("Claim: %.40s %.40s"), c2, c3);
            form_open(app, "set_claim", title, "status=draft/submitted/accepted/denied/paid note?");
            form_about(id, NULL);
            form_set("status", "%s", last);
            break;
        case 'k':
            snprintf(title, sizeof(title), T("Task: %.80s"), g_tab.list == T_CARD ? c3 : c2);
            form_open(app, "set_task", title, "done=yes/no");
            form_about(id, NULL);
            break;
        case 'd':
            form_open(app, "set_provider", "Provider",
                      "provider_id name role=dentist/hygienist/assistant/specialist/desk");
            form_set("provider_id", "%lld", (long long)id);
            form_set("name", "%s", c2);
            form_set("role", "%s", c3);
            form_at("name");
            break;
        case 'x':
            form_open(app, "set_kit", "What a visit uses up", "code item qty");
            form_set("code", "%s", key + 1);
            form_set("item", "%s", c2);
            form_set("qty", "%s", c3);
            form_at("qty");
            break;
        default: break;
    }
}

static void table_key(TuiApp *app, int k) {
    TuiTable *t = &g_tab;
    const size_t last = t->list == T_TEXT ? 400 : t->n ? t->n - 1 : 0;
    switch (k) {
        case K_ESC:
            if (t->list == T_TEXT && t->patient) { /* a note: back to its patient */
                t->list = T_CARD;
                t->sel = 0;
                table_load(app);
            } else if (t->list == T_CARD && t->from >= 0) {
                table_open(app, t->from, 0);
                memcpy(t->find, t->from_find, sizeof(t->find));
                table_load(app);
                t->sel = t->from_sel < t->n ? t->from_sel : 0;
            } else if (t->list >= 0 && t->find[0]) {
                t->find[0] = '\0';
                table_load(app);
            } else {
                dialog_close(app);
            }
            return;
        case K_UP:   if (t->sel) t->sel--; return;
        case K_DOWN: if (t->sel < last) t->sel++; return;
        case K_PGUP: t->sel = t->sel > 10 ? t->sel - 10 : 0; return;
        case K_PGDN: t->sel = t->sel + 10 < last ? t->sel + 10 : last; return;
        case K_HOME: t->sel = 0; return;
        case K_END:  t->sel = last; return;
        case '\r': case '\n': table_pick(app); return;
        default: break;
    }
    if (t->list >= 0) {
        if (text_key(t->find, sizeof(t->find), k)) { t->sel = 0; table_load(app); }
    } else if (t->list == T_CARD) {
        const fd_id_t id = t->patient;
        if (k == 'e' || k == 'E') act_op(app, "update_patient", 'P');
        else if (k == 'b' || k == 'B') book_form(app, id, NULL);
        else if (k == 'f' || k == 'F') files_menu(app, id);
        else if (k == 'a' || k == 'A') acts_menu(app);
        else if (k == 'p' || k == 'P') perio_of(app, id);
    } else if (k == 'q' || k == ' ') dialog_close(app);
}

/* ---- signing in ---- */
static void must_tick(TuiApp *app) {
    if (!g_must || g_first || app->active_modal != MODAL_NONE) return;
    if (must_encrypt()) vault_menu(app);
    else if (phone_must()) phone_form(app);
    else g_must = false;
}

static void unlock(TuiApp *app) {
    g_must = true;
    app->active_modal = g_locked_over;
    g_locked_over = MODAL_NONE;
    memset(&g_sign, 0, sizeof(g_sign));
    app->last_input_ms = fd_now_ms();
    app->renderer.full_redraw = true;
    tui_refresh(app);
    must_tick(app); /* at once: keys typed ahead must not get past it */
}

static void sign_key(TuiApp *app, int k) {
    TuiForm *m = &g_sign;
    if (k == 3) { app->running = false; return; }
    if (k == 9 || k == K_DOWN) { m->cur = (m->cur + 1) % m->n; return; }
    if (k == K_UP || k == K_BTAB) { m->cur = (m->cur + m->n - 1) % m->n; return; }
    if (k != '\r' && k != '\n') {
        FormField *f = &m->f[m->cur];
        if (text_key(f->val, m->cur == 1 ? sizeof(f->val) : m->cur ? 7 : 5, k)) m->msg[0] = '\0';
        for (char *p = f->val; !m->cur && *p; p++) *p = (char)toupper((unsigned char)*p);
        return;
    }
    if (m->cur < m->n - 1) { m->cur++; return; }
    char who[8];
    snprintf(who, sizeof(who), "%.4s", m->f[0].val);
    const FdPin r = fd_staff_sign(g_data.store, who, m->f[1].val, m->n > 2 ? m->f[2].val : "");
    const bool second = r == FD_PIN_DIGITS;
    if (r == FD_PIN_WAIT) { say_wait(m->msg, sizeof(m->msg)); return; }
    if (second && m->n == 2) {
        m->n = 3;
        m->cur = 2;
        m->msg[0] = '\0';
        return;
    }
    if (r == FD_PIN_OK) {
        snprintf(g_data.store->user, sizeof(g_data.store->user), "%s", who);
        fd_audit_append(g_data.store, "DESK", "SIGN_IN", "");
        unlock(app);
        return;
    }
    m->f[second ? 2 : 1].val[0] = '\0';
    if (!second) m->n = 2, m->cur = 1, m->f[2].val[0] = '\0';
    snprintf(m->msg, sizeof(m->msg), second ? "Wrong or used already: wait for the next six digits"
                                            : "Those initials and that PIN do not match");
}

/* [S] in the X-ray view: turn the selected finding into a form to check and
 * save, a visit for a procedure or a referral. */
static void action_schedule_draft(TuiApp *app) {
    if (!g_data.diag_valid || g_data.diag.n_findings == 0) {
        toast(app, "no findings to draft from");
        return;
    }
    size_t n = (size_t)g_data.diag.n_findings;
    size_t i = g_data.diag_sel < n ? g_data.diag_sel : 0;
    const FdFinding *f = &g_data.diag.findings[i];
    FdSuggestion s;
    fd_clinical_suggest(f, &s);
    if (s.kind == SUGGEST_NONE) {
        FdKnowledgeRef kr;
        char msg[200] = "review-only finding, nothing to draft";
        if (tui_know_lookup(f->code, &kr))
            snprintf(msg, sizeof(msg), T("review only, see: %.90s"), kr.title);
        toast(app, msg);
        return;
    }
    const fd_id_t pid = g_data.diag_patient;
    if (s.kind == SUGGEST_PROCEDURE) {
        book_form(app, pid, s.cdt);
        return;
    }
    act_op(app, "add_referral", 'p');
    form_set("specialty", "%s", s.specialty);
    form_set("notes", "X-ray finding %s: %s", f->code, s.why);
    form_yes("urgent", true);
}
