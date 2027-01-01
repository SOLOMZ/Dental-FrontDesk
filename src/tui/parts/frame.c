/* The lock screen, and one whole frame from all that is above.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- the lock screen ---- */
static void dialog_close(TuiApp *app);

/* A PIN half typed, the recovery code, the key for a phone: not for whoever signs in next. */
static bool form_secret(const TuiForm *m) {
    static const char SHOWN[] = "!phone !written !packkey !nuke !import ";
    bool yes = m->op[0] == '!' && strstr(SHOWN, m->op);
    for (int i = 0; i < m->n; i++) yes = yes || m->f[i].type == 's';
    return yes;
}

static void lock_screen(TuiApp *app) {
    if (app->active_modal == MODAL_LOCK_SCREEN) return;
    voice_cancel();
    if (app->active_modal == MODAL_FORM && form_secret(&g_form)) dialog_close(app);
    g_locked_over = app->active_modal; /* an unfinished form is kept */
    app->active_modal = MODAL_LOCK_SCREEN;
    form_spec(&g_sign, "!sign", "", "initials pin digits");
    g_sign.n = 2; /* the third only once the PIN is right, and only for who has a phone */
    app->renderer.full_redraw = true;
    app->dirty = true;
}

static void draw_lock(TuiApp *app, TuiRenderer *r) {
    int y = r->rows / 2 - 3;
    draw_centered(r, y, "◆ FrontDesk", COL_ACCENT, ATTR_BOLD);
    draw_centered(r, y + 1, "Locked, patient data hidden", COL_DIM_FG, 0);
    if (app->staff == 0) {
        draw_centered(r, y + 3, "Press any key to continue", COL_TEXT_FG, 0);
        return;
    }
    const int x = r->cols / 2 - 14;
    for (int i = 0; i < g_sign.n; i++) {
        const FormField *f = &g_sign.f[i];
        char b[64];
        size_t n = 0;
        for (b[0] = '\0'; i == 1 && n / 3 < strlen(f->val) &&
             fd_chat_sbadd(b, sizeof(b), &n, "•");) {}
        const uint32_t bg = draw_row_bg(r, y + 3 + i, x, 28, i == g_sign.cur);
        draw_text(r, y + 3 + i, x + 1, f->label, COL_DIM_FG, bg, 0, 10);
        snprintf(b + n, sizeof(b) - n, "%.8s%s", i == 1 ? "" : f->val, i == g_sign.cur ? "▏" : "");
        draw_text(r, y + 3 + i, x + 12, b, COL_TEXT_FG, bg, ATTR_BOLD, 15);
    }
    draw_centered(r, y + 6, g_sign.msg, COL_WARN_FG, 0);
}

static bool table_shown(const TuiApp *app) {
    return app->active_modal == MODAL_TABLE || g_under == MODAL_TABLE;
}

static void tui_layout_and_draw(TuiApp *app) {
    TuiRenderer *r = &app->renderer;
    draw_fill(r, 0, 0, r->cols, r->rows, BG_DEFAULT);
    if (app->active_modal == MODAL_LOCK_SCREEN) {
        draw_lock(app, r);
        return;
    }
    if (g_first) { /* nothing of the clinic behind it yet */
        draw_centered(r, 2, "◆ FrontDesk", COL_ACCENT, ATTR_BOLD);
        draw_menu(r);
        return;
    }
    if (r->rows < MIN_ROWS || r->cols < MIN_COLS) {
        draw_centered(r, r->rows / 2, "Please make this window larger", COL_WARN_FG, ATTR_BOLD);
        draw_centered(r, r->rows / 2 + 1, T("(80 x 24 or more)"), COL_DIM_FG, 0);
        return;
    }
    static const char *const TITLE[VIEW_COUNT] = { "", "Needs attention", "",
        "Referrals", "Outbox: to be sent or checked by you", "X-ray findings", "Agent",
        "Companion", "Periodontal chart", "Stock", "Settings" };
    const TuiView v = app->active_view;
    /* The side panel is only there where it has something to say and fits. */
    int side = 0;
    if (r->cols >= 100) {
        if (v == VIEW_CHAT) side = !g_buddy_chat ? 0 : r->cols >= 130 ? 50 : 38;
        else if (on_visits(app) || v == VIEW_DIAGNOSIS) side = r->cols >= 140 ? 42 : 36;
        else if (v == VIEW_PERIO && r->cols >= 108) side = 36;
    }
    int y = 2, h = r->rows - 3;
    draw_header(app, r);
    draw_tabs(app, r);
    if (v == VIEW_TODAY_BOARD && r->rows >= 28) {
        draw_stats(app, r, y);
        y += 3;
        h -= 3;
    }
    char note[128] = "";
    if (v == VIEW_CHAT)
        snprintf(note, sizeof(note), "%s", g_chat_busy ? T("working...")
                 : g_agent.state == FD_AGENT_CONFIRM ? T("waiting for your OK") : T("ready"));
    else if (g_data.filter_on)
        snprintf(note, sizeof(note), T("only \"%.40s\", Esc shows all"), g_data.filter_buf);
    else if (v == VIEW_CALENDAR)
        snprintf(note, sizeof(note), "%s", g_data.cal_rooms ? T("← → day   Esc month")
                                           : T("PgUp PgDn month   Home today"));
    else if (on_visits(app)) snprintf(note, sizeof(note), "%s", T("← → day   Home today"));
    char title[120], day[64];
    snprintf(title, sizeof(title), "%s%s", g_data.day_off == 0 ? T("Today, ")
             : g_data.day_off == 1 ? T("Tomorrow, ") : g_data.day_off == -1 ? T("Yesterday, ") : "",
             fd_local_fmt(g_data.day0 + 43200, "%a %d %b %Y", day, sizeof(day)));
    if (v == VIEW_CALENDAR && !g_data.cal_rooms)
        fd_local_fmt(g_data.day0 + 43200, "%B %Y", title, sizeof(title));
    const int pw = r->cols - side;
    const char *const she = g_buddy_name[0] ? g_buddy_name : "Companion";
    draw_panel(r, 0, y, pw, h, v == VIEW_ASCII_COMPANION ? she : TITLE[v][0] ? TITLE[v] : title, note, COL_LINE);
    const int x = 1, w = pw - 2, iy = y + 1, ih = h - 2;
    switch (v) {
        case VIEW_TODAY_BOARD:        draw_main_board(r, app, x, w, iy, ih); break;
        case VIEW_MORNING_EXCEPTIONS: draw_main_exceptions(r, app, x, w, iy, ih); break;
        case VIEW_CALENDAR:
            if (g_data.cal_rooms) draw_main_grid(r, app, x, w, iy, ih);
            else draw_calendar(r, x, w, iy, ih);
            break;
        case VIEW_REFERRALS:          draw_main_referrals(r, app, x, w, iy, ih); break;
        case VIEW_OUTBOX_WORKERS:     draw_main_outbox(r, app, x, w, iy, ih); break;
        case VIEW_DIAGNOSIS:          draw_diag_view(r, app, x, w, iy, ih); break;
        case VIEW_CHAT:               draw_chat_view(r, x, w, iy, ih); break;
        case VIEW_ASCII_COMPANION:    draw_ascii_view(r, x, w, iy, ih); break;
        case VIEW_PERIO:              draw_perio_view(r, x, w, iy, ih); break;
        case VIEW_STOCK:              draw_stock_view(r, app, x, w, iy, ih); break;
        case VIEW_SETTINGS:           draw_rows(r, 0, x, w, iy, ih); break;
        case VIEW_COUNT:              break;
    }
    if (side) {
        draw_panel(r, pw, y, side, h, v == VIEW_CHAT ? she
                   : v == VIEW_PERIO ? "Summary" : v == VIEW_DIAGNOSIS ? "Finding" : "Visit", NULL, COL_LINE);
        draw_inspector(app, r, pw + 1, side - 2, iy, ih);
    }
    draw_footer(app, r);

    if (app->active_modal == MODAL_LLM_CONFIG) draw_config_modal(r);
    if (app->active_modal == MODAL_LLM_OPTS) draw_opts_modal(r);
    if (app->active_modal == MODAL_OMNI_SEARCH) {
        int fx, fy;
        char b[80];
        draw_dialog(r, 58, 3, v == VIEW_STOCK ? "Search the stock"
                    : "Search this day: patient or procedure", &fx, &fy);
        snprintf(b, sizeof(b), "%s▏", g_data.filter_buf);
        draw_raw(r, fy, fx + 2, b, COL_TEXT_FG, BG_DEFAULT, ATTR_BOLD, 54);
        draw_text(r, fy + 2, fx + 2, "Enter keep   Esc show everything", COL_DIM_FG, BG_DEFAULT, 0, 54);
    }
    if (table_shown(app)) draw_table(r);
    if (app->active_modal == MODAL_FORM) draw_form(r, &g_form);
    if (app->active_modal == MODAL_MENU) draw_menu(r);
    draw_toast(app, r);
    if (g_voice.state) draw_voice(r);
}

/* One frame, now. */
static bool paint(TuiApp *app) {
    tui_layout_and_draw(app);
    app->dirty = false;
    return renderer_flush(&app->renderer);
}

static void select_move(TuiApp *app, int delta) {
    const int64_t n = (int64_t)view_row_count(app), dir = delta < 0 ? -1 : 1;
    if (n == 0) return;
    app->dirty = true;
    if (app->active_view == VIEW_CHAT) {
        /* arrows scroll the transcript (up = older); draw clamps to max */
        const int64_t to = (int64_t)g_data.chat_scroll - delta;
        g_data.chat_scroll = (size_t)(to < 0 ? 0 : to > 100000 ? 100000 : to);
        return;
    }
    if (on_visits(app)) { /* from the chosen visit, past those the filter hides */
        int64_t cur = 0, left = delta * dir;
        for (int64_t i = 0; i < n; i++)
            if (g_data.appts[i].appt_id == app->selected_appt_id) cur = i;
        for (int64_t i = cur + dir; left > 0 && i >= 0 && i < n; i += dir) {
            if (!appt_shown(&g_data.appts[i])) continue;
            app->selected_appt_id = g_data.appts[i].appt_id;
            left--;
        }
        return;
    }
    size_t *at = app->active_view == VIEW_DIAGNOSIS ? &g_data.diag_sel : &app->scroll_offset;
    const int64_t to = (int64_t)*at + delta;
    *at = (size_t)(to < 0 ? 0 : to >= n ? n - 1 : to);
    if (app->active_view == VIEW_STOCK)
        snprintf(g_data.stock_sel, sizeof(g_data.stock_sel), "%s", g_data.stock[*at].item);
}
