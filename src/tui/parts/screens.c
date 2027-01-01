/* What is drawn: header and tabs, board (F1), alerts (F2), calendar (F3), referrals (F4), outbox (F5),
 * X-ray (F6), stock (F10).
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ------------------------------ layout -------------------------------- */
static int text_w(const char *s) { return (int)fd_cols(T(s)); } /* columns */
static size_t rows_left(int h) { return h > 0 ? (size_t)h : 0; }

/* Rounded frame with a title and an optional right-aligned note. */
static void draw_panel(TuiRenderer *r, int x, int y, int w,
                       int h, const char *title, const char *note, uint32_t line) {
    if (w < 4 || h < 2) return;
    draw_fill(r, y, x, w, h, BG_DEFAULT);
    const int x1 = x + w - 1, y1 = y + h - 1;
    for (int i = x + 1; i < x1; i++) {
        draw_text(r, y, i, "─", line, BG_DEFAULT, 0, 1);
        draw_text(r, y1, i, "─", line, BG_DEFAULT, 0, 1);
    }
    for (int i = y + 1; i < y1; i++) {
        draw_text(r, i, x, "│", line, BG_DEFAULT, 0, 1);
        draw_text(r, i, x1, "│", line, BG_DEFAULT, 0, 1);
    }
    draw_text(r, y, x, "╭", line, BG_DEFAULT, 0, 1);
    draw_text(r, y, x1, "╮", line, BG_DEFAULT, 0, 1);
    draw_text(r, y1, x, "╰", line, BG_DEFAULT, 0, 1);
    draw_text(r, y1, x1, "╯", line, BG_DEFAULT, 0, 1);
    char t[200];
    snprintf(t, sizeof(t), " %s ", T(title));
    const int tw = text_w(t);
    if (*title) draw_text(r, y, x + 2, t, COL_ACCENT, BG_DEFAULT, ATTR_BOLD, w - 3);
    if (!note || !*note) return;
    snprintf(t, sizeof(t), " %s ", T(note));
    const int nw = text_w(t);
    if (tw + nw + 5 <= w)
        draw_text(r, y, x1 - 1 - nw, t, COL_DIM_FG, BG_DEFAULT, 0, nw);
}

/* "key\tlabel|key\tlabel": key caps from the left, the last two (help and quit)
 * at the right edge; whatever does not fit between is left out. */
static void draw_keys(TuiRenderer *r, int y, const char *keys) {
    draw_fill(r, y, 0, r->cols, 1, BG_DEFAULT);
    int limit = r->cols - 1, x = 1;
    for (const char *p = strstr(keys, "|?"); p && *p; p += strcspn(p, "|")) { /* the last ones */
        char lab[40];
        p++;
        const size_t k = strcspn(p, "\t") + 1;
        snprintf(lab, sizeof(lab), "%.*s", (int)strcspn(p + k, "|"), p + k);
        limit = limit - 6 - text_w(lab);
    }
    for (const char *p = keys; p; p = strchr(p, '|') ? strchr(p, '|') + 1 : NULL) {
        const size_t n = strcspn(p, "|"), k = strcspn(p, "\t");
        char cap[24], lab[40];
        snprintf(lab, sizeof(lab), "%.*s", (int)k, p);
        snprintf(cap, sizeof(cap), " %.21s ", T(lab));
        snprintf(lab, sizeof(lab), "%.*s", (int)(n - k - 1), p + k + 1);
        const int cw = text_w(cap), lw = text_w(lab);
        if (*p == '?') x = limit;
        else if (*p != 'Q' && x + cw + lw + 3 > limit) continue;
        draw_text(r, y, x, cap, COL_ACCENT, COL_HEADER_BG, ATTR_BOLD, cw);
        draw_text(r, y, x + cw + 1, lab, COL_DIM_FG, BG_DEFAULT, 0, lw);
        x = x + cw + lw + 3;
    }
}

static bool g_net_off; /* as the screen shows it; the truth is fd_offline() */

static void draw_header(TuiApp *app, TuiRenderer *r) {
    char when[64], chip[6][64];
    uint32_t fg[6];
    int n = 0;
    const char *user = g_data.store ? g_data.store->user : "";
    draw_fill(r, 0, 0, r->cols, 1, BG_DEFAULT);
    draw_text(r, 0, 1, "◆ FrontDesk", COL_ACCENT, BG_DEFAULT, ATTR_BOLD, 12);
    draw_text(r, 0, 15, fd_local_fmt(g_data.now_utc, "%a %d %b  %H:%M", when,
                                     sizeof(when)), COL_TEXT_FG, BG_DEFAULT, 0, 24);
    draw_text(r, 0, 17 + text_w(when), user, COL_OK_FG, BG_DEFAULT, ATTR_BOLD, 4);

    /* status chips, right to left, as many as fit */
    int64_t left = (g_data.lock_ms - (fd_now_ms() - app->last_input_ms) + 999) / 1000;
    if (left < 0) left = 0;
    #define CHIP(col, ...) (fg[n] = (col), \
                            (void)snprintf(chip[n++], sizeof(chip[0]), __VA_ARGS__))
    if (g_net_off) CHIP(COL_DANGER_FG, "%s", T(" DISCONNECTED  Ctrl+X "));
    else CHIP(COL_DIM_FG, "%s", T(" Ctrl+X disconnect "));
    CHIP(COL_ACCENT, " F12 %s ", fd_arabic ? "English" : "العربية");
    if (left > 60) CHIP(COL_DIM_FG, T(" locks in %lld min "), (long long)((left + 59) / 60));
    else CHIP(left <= 20 ? COL_WARN_FG : COL_DIM_FG, T(" locks in %lld s "), (long long)left);
    if (g_data.read_failed) CHIP(COL_DANGER_FG, "%s", T(" DATABASE ERROR "));
    if (app->staff == 0) CHIP(COL_WARN_FG, "%s", T(" no PIN set "));
    if (g_data.diag_running) CHIP(COL_WARN_FG, "%s", T(" X-ray: running "));
    else if (g_data.diag_valid)
        CHIP(g_data.diag.engine_ok ? COL_DIM_FG : COL_DANGER_FG, "%s",
             g_data.diag.engine_ok ? T(" X-ray: done ") : T(" X-ray: error "));
    #undef CHIP
    int x = r->cols;
    for (int i = 0; i < n; i++) {
        const int cw = text_w(chip[i]);
        if (x < cw + 24 + text_w(when)) break;
        x = x - cw - 1;
        draw_text(r, 0, x, chip[i], fg[i], COL_HEADER_BG, 0, cw);
    }
}

/* Centred dialog; returns where its w x h content starts. */
static void draw_dialog(TuiRenderer *r, int w, int h, const char *title, int *fx, int *fy) {
    *fx = (r->cols - w) / 2;
    *fy = (r->rows - h) / 2;
    draw_panel(r, *fx - 1, *fy - 1, w + 2, h + 2, title, NULL, COL_ACCENT);
}

static void draw_tabs(TuiApp *app, TuiRenderer *r) {
    static const char *const FULL[VIEW_COUNT] = { "Board", "Alerts", "Calendar",
        "Referrals", "Outbox", "X-ray", "Agent", "Companion", "Perio", "Stock", "Settings" };
    static const char *const SHORT[VIEW_COUNT] = { "Board", "Alerts", "Month", "Refs",
        "Outbox", "Xray", "Agent", "Buddy", "Perio", "Stock", "Setup" }; /* 80 columns */
    const size_t n[VIEW_COUNT] = { g_data.appt_count, g_data.exc_count, 0,
        g_data.ref_count, g_data.job_count,
        g_data.diag_valid ? (size_t)g_data.diag.n_findings : 0, 0, 0, 0,
        app->stock_alert_cnt, 0 };
    char key[VIEW_COUNT][24], name[VIEW_COUNT][40];
    for (int wide = 3; wide >= 0; wide--) { /* narrower and narrower, until it fits */
        int total = 0;
        for (int i = 0; i < VIEW_COUNT; i++) {
            const bool alert = (i == VIEW_MORNING_EXCEPTIONS || i == VIEW_STOCK) && n[i];
            if (wide == 3) snprintf(key[i], sizeof(key[i]), " F%d ", i + 1);
            else snprintf(key[i], sizeof(key[i]), "%c%s", "1234567890O"[i], alert ? "!" : wide ? " " : "");
            if (wide == 3 && n[i]) snprintf(name[i], sizeof(name[i]), "%s %zu ", T(FULL[i]), n[i]);
            else snprintf(name[i], sizeof(name[i]), "%s ", T(wide >= 2 ? FULL[i] : SHORT[i]));
            total += text_w(key[i]) + text_w(name[i]);
        }
        if (total <= r->cols) break;
    }
    draw_fill(r, 1, 0, r->cols, 1, COL_HEADER_BG);
    int x = 0;
    for (int i = 0; i < VIEW_COUNT; i++) {
        const bool on = app->active_view == (TuiView)i;
        const bool alert = (i == VIEW_MORNING_EXCEPTIONS || i == VIEW_STOCK) && n[i];
        const int kw = text_w(key[i]), nw = text_w(name[i]);
        const uint32_t bg = on ? COL_ACCENT : COL_HEADER_BG;
        const uint32_t dark = BG_DEFAULT;
        draw_text(r, 1, x, key[i], on ? dark : alert ? COL_WARN_FG : COL_ACCENT, bg, 0, kw);
        draw_text(r, 1, x + kw, name[i], on ? dark : alert ? COL_WARN_FG : COL_TEXT_FG, bg,
                  on ? ATTR_BOLD : 0, nw);
        x = x + kw + nw;
    }
}

/* View row counts per active view. */
static size_t view_row_count(const TuiApp *app) {
    switch (app->active_view) {
        case VIEW_TODAY_BOARD:       return g_data.appt_count;
        case VIEW_MORNING_EXCEPTIONS:return g_data.exc_count;
        case VIEW_CALENDAR:    return g_data.appt_count;
        case VIEW_REFERRALS:         return g_data.ref_count;
        case VIEW_OUTBOX_WORKERS:    return g_data.job_count;
        case VIEW_DIAGNOSIS:         return g_data.diag_valid ? (size_t)g_data.diag.n_findings : 0;
        case VIEW_CHAT:              return g_data.msg_count;
        case VIEW_STOCK:             return g_data.stock_count;
        case VIEW_ASCII_COMPANION:
        case VIEW_PERIO:
        case VIEW_SETTINGS:
        case VIEW_COUNT:             return 0;
    }
    return 0;
}

/* Display labels; the audit log keeps the full state names. */
static const char *ins_label(InsuranceState s) {
    switch (s) {
        case INS_UNVERIFIED:             return T("Unverified");
        case INS_TENTATIVE_PENDING_CARD: return T("Tentative");
        case INS_VERIFIED:               return T("Verified");
        case INS_INACTIVE_OR_MAXED:      return T("Inactive");
        default:                         return "?";
    }
}

static const char *visit_label(VisitState s) {
    static const char *const L[VISIT_STATE_COUNT] = { "Booked", "Arrived", "Ready",
        "In room", "Checkout", "Completed", "No-show", "Canceled" };
    return s >= 0 && s < VISIT_STATE_COUNT ? T(L[s]) : "?";
}

static uint32_t visit_color(VisitState s) {
    switch (s) {
        case VISIT_ARRIVED: case VISIT_INTAKE_READY: return COL_ACCENT;
        case VISIT_IN_CHAIR: case VISIT_CHECKOUT:    return COL_OK_FG;
        case VISIT_NO_SHOW:                          return COL_DANGER_FG;
        case VISIT_COMPLETED: case VISIT_CANCELED:   return COL_DIM_FG;
        default:                                     return COL_TEXT_FG;
    }
}

/* First row to show so that `sel` stays on screen. */
static size_t list_start(size_t n, size_t sel, size_t vis) {
    if (n <= vis || vis == 0) return 0;
    size_t start = sel > vis / 2 ? sel - vis / 2 : 0;
    return start + vis > n ? n - vis : start;
}

/* Selection bar; returns the row's background. */
static uint32_t draw_row_bg(TuiRenderer *r, int y, int x0, int w, bool sel) {
    if (!sel) return BG_DEFAULT;
    draw_fill(r, y, x0, w, 1, COL_SEL_BG);
    draw_text(r, y, x0, "▌", COL_ACCENT, COL_SEL_BG, 0, 1);
    return COL_SEL_BG;
}

static bool appt_shown(const Appointment *a) {
    return !g_data.filter_on || fd_has(patient_name(a->patient_id), g_data.filter_buf) ||
           fd_has(a->procedure_code, g_data.filter_buf);
}

static void draw_stats(TuiApp *app, TuiRenderer *r, int y) {
    size_t in = 0, done = 0;
    for (size_t i = 0; i < g_data.appt_count; i++) {
        VisitState v = g_data.appts[i].visit_state;
        if (v >= VISIT_ARRIVED && v <= VISIT_CHECKOUT) in++;
        if (v == VISIT_COMPLETED) done++;
    }
    const struct { const char *t; size_t v; uint32_t c; } K[] = {
        { "Visits", g_data.appt_count, COL_TEXT_FG },
        { "In clinic", in, COL_ACCENT },
        { "Insurance", app->unverified_cnt, COL_WARN_FG },
        { "Pre-auth", app->preauth_cnt, COL_DANGER_FG },
        { "Referrals", app->referral_alert_cnt, COL_WARN_FG },
        { "Stock", app->stock_alert_cnt, COL_WARN_FG },
        { "Completed", done, COL_OK_FG }, /* last: left out when narrow */
    };
    const int n = r->cols >= 98 ? 7 : 6;
    for (int i = 0; i < n; i++) {
        int x = i * r->cols / n, x2 = (i + 1) * r->cols / n;
        char b[24];
        draw_panel(r, x, y, x2 - x, 3, K[i].t, NULL, COL_LINE);
        snprintf(b, sizeof(b), "%zu", K[i].v);
        draw_text(r, y + 1, x + 3, b, K[i].v ? K[i].c : COL_DIM_FG, BG_DEFAULT, ATTR_BOLD, 10);
    }
}

static void draw_main_board(TuiRenderer *r, TuiApp *app, int x0, int w, int y0, int h) {
    /* the name takes what the fixed columns leave */
    const bool est = w >= 76, full = w >= 92;
    const int rest = 8 + 5 + 11 + 12 + (est ? 10 : 0) + (full ? 17 : 6);
    const int nw = w - rest < 12 ? 12 : w - rest > 30 ? 30 : w - rest;
    const int c_room = x0 + 8 + nw, c_state = c_room + 5,
                   c_ins = c_state + 11, c_est = c_ins + 12,
                   c_flag = c_est + (est ? 10 : 0);
    const struct { int x; const char *t; } H[] = {
        { (x0 + 2), "Time" }, { (x0 + 8), "Patient" },
        { c_room, "Rm" }, { c_state, "Status" }, { c_ins, "Insurance" },
        { c_flag, full ? "Watch for" : "Watch" }, { c_est, "Patient $" } };
    for (size_t i = 0; i < (est ? 7u : 6u); i++)
        draw_text(r, y0, H[i].x, H[i].t, COL_DIM_FG, BG_DEFAULT, 0, 10);

    size_t idx[MAX_APPTS], n = 0, cur = 0;
    for (size_t i = 0; i < g_data.appt_count; i++) {
        if (!appt_shown(&g_data.appts[i])) continue;
        if (g_data.appts[i].appt_id == app->selected_appt_id) cur = n;
        idx[n++] = i;
    }
    if (n == 0) {
        draw_text(r, y0 + 2, x0 + 2,
                  g_data.filter_on ? "Nothing on this day matches. F searches all patients."
                  : "No visits on this day. Press B to book one.", COL_DIM_FG, BG_DEFAULT, 0, w);
    }
    const size_t vis = rows_left(h - 1);
    for (size_t k = list_start(n, cur, vis), row = 0; k < n && row < vis; k++, row++) {
        const Appointment *a = &g_data.appts[idx[k]];
        const int y = y0 + 1 + (int)row;
        const bool sel = app->selected_appt_id == a->appt_id;
        const uint32_t bg = draw_row_bg(r, y, x0, w, sel);
        const unsigned at = sel ? ATTR_BOLD : 0;
        char b[32];
        fmt_time(a->start_utc, b, sizeof(b));
        draw_text(r, y, x0 + 2, b, COL_DIM_FG, bg, 0, 5);
        draw_text(r, y, x0 + 8, patient_name(a->patient_id), COL_TEXT_FG, bg, at, nw - 1);
        snprintf(b, sizeof(b), "%u", a->operatory_id);
        draw_text(r, y, c_room, b, COL_TEXT_FG, bg, 0, 4);
        draw_text(r, y, c_state, visit_label(a->visit_state), visit_color(a->visit_state), bg, at, 10);
        draw_text(r, y, c_ins, ins_label(a->ins_state),
                  a->ins_state == INS_VERIFIED ? COL_OK_FG : COL_WARN_FG, bg, 0, 11);
        if (est) {
            fmt_cents(a->est_patient_cents, b, sizeof(b));
            draw_text(r, y, c_est, b, COL_TEXT_FG, bg, 0, 9);
        }
        int fx = c_flag;
        if (a->preauth_required && !a->preauth_approved) {
            draw_text(r, y, fx, full ? "Pre-auth" : "PA", COL_DANGER_FG, bg, ATTR_BOLD, 8);
            fx = fx + (full ? 9 : 3);
        }
        const char *al = patient_allergies(a->patient_id);
        if (!al || al[0])
            draw_text(r, y, fx, !al ? "?" : full ? "Allergy" : "AL", COL_DANGER_FG, bg, 0, 7);
    }
}

static const char *touch_label(const char *action) {
    return strcmp(action, "SMS") == 0 ? T("text the patient")
           : strcmp(action, "CALL") == 0 ? T("call the patient")
           : strcmp(action, "AT_RISK") == 0 ? T("at risk: escalate") : T(action);
}

static void draw_main_exceptions(TuiRenderer *r, TuiApp *app, int x0, int w, int y0, int h) {
    static const char *const KIND[EXC_KIND_COUNT] = { "Insurance", "Re-verify",
        "Pre-auth", "Referral", "Stock", "Backup", "Agent" };
    if (g_data.exc_count == 0)
        draw_text(r, y0 + 1, x0 + 2, "All clear: nothing needs attention.", COL_OK_FG, BG_DEFAULT, 0, w);
    for (size_t i = list_start(g_data.exc_count, app->scroll_offset, rows_left(h)), row = 0;
         i < g_data.exc_count && row < rows_left(h); i++, row++) {
        const FdExceptionItem *e = &g_data.excs[i];
        const int y = y0 + (int)row;
        const bool sel = i == app->scroll_offset;
        const uint32_t bg = draw_row_bg(r, y, x0, w, sel);
        const unsigned at = sel ? ATTR_BOLD : 0;
        draw_text(r, y, x0 + 2, KIND[e->kind],
                  e->kind == EXC_PREAUTH_PENDING ? COL_DANGER_FG : COL_WARN_FG, bg, ATTR_BOLD, 10);
        if (e->kind == EXC_STOCK || e->kind == EXC_COPY || e->kind == EXC_AUTO) {
            char say[300];
            draw_text(r, y, x0 + 13, fd_say(e->label, say, sizeof(say)), COL_TEXT_FG, bg, at, w - 14);
            continue;
        }
        const char *who = "", *what = strstr(e->label, ": ");
        what = what ? what + 2 : e->label;
        char b[200], when[48], sb[200];
        what = fd_say(what, sb, sizeof(sb));
        Appointment a;
        if (e->kind == EXC_REFERRAL_STALLED) {
            for (size_t k = 0; k < g_data.ref_count; k++) {
                if (g_data.refs[k].referral_id != e->entity_id) continue;
                who = patient_name(g_data.refs[k].patient_id);
                snprintf(b, sizeof(b), T("%.40s, %s"), T(g_data.refs[k].specialty), touch_label(
                         fd_referral_next_touch(&g_data.refs[k], g_data.now_utc).action));
                what = b;
            }
            snprintf(when, sizeof(when), T("%d d ago"), -e->days_out);
        } else {
            if (visit_rec(e->entity_id, &a)) {
                who = patient_name(a.patient_id);
                if (e->kind == EXC_INS_UNVERIFIED || e->kind == EXC_PREAUTH_PENDING) {
                    snprintf(b, sizeof(b), T("%.40s, %s"), e->kind == EXC_PREAUTH_PENDING
                             ? T("not approved yet") : ins_label(a.ins_state), a.procedure_code);
                    what = b;
                }
            }
            if (e->days_out == 0) snprintf(when, sizeof(when), "%s", T("today"));
            else snprintf(when, sizeof(when), e->days_out > 0 ? T("in %d d") : T("%d d ago"),
                          e->days_out > 0 ? e->days_out : -e->days_out);
        }
        draw_text(r, y, x0 + 13, when, COL_DIM_FG, bg, 0, 8);
        draw_text(r, y, x0 + 22, who, COL_TEXT_FG, bg, at, 22);
        draw_text(r, y, x0 + 45, what, COL_DIM_FG, bg, 0, w - 46);
    }
}

/* Minutes since midnight of the day on the board, by the clock on the wall. */
static int day_minute(fd_utc_t t) {
    char hm[8];
    fd_local_fmt(t, "%H%M", hm, sizeof(hm));
    const int v = atoi(hm);
    return v / 100 * 60 + v % 100 - (t < g_data.day0 ? 1440 : 0);
}

/* The month, and beside it the visits of the chosen day. */
static void draw_calendar(TuiRenderer *r, int x0, int w, int y0, int h) {
    static const char *const DAY[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    int cw = w * 3 / 5 / 7, ch = (h - 1) / 6;
    if (cw < 6) cw = 6;
    if (cw > 14) cw = 14;
    if (ch > 4) ch = 4;
    const int today = g_data.cal_sel - g_data.day_off;
    const uint32_t rooms = (uint32_t)fd_room_count(g_data.store);
    char b[128];
    for (int i = 0; i < 7; i++)
        draw_text(r, y0, x0 + 1 + i * cw, DAY[i], COL_DIM_FG, BG_DEFAULT, 0, cw - 1);
    for (int i = 0; i < 42; i++) {
        const int x = x0 + i % 7 * cw, y = y0 + 1 + i / 7 * ch;
        const bool sel = i == g_data.cal_sel;
        const uint32_t bg = sel ? COL_SEL_BG : BG_DEFAULT;
        const unsigned n = g_data.cal[i].visits;
        if (sel) draw_fill(r, y, x, cw - 1, ch > 3 ? 3 : ch, bg);
        snprintf(b, sizeof(b), "%2u%s", (unsigned)g_data.cal[i].dom,
                 i == today ? cw >= 10 ? T(" today") : "\xC2\xB7" : "");
        draw_text(r, y, x + 1, b, i == today ? COL_ACCENT : g_data.cal[i].in
                  ? COL_TEXT_FG : COL_LINE, bg, sel || i == today ? ATTR_BOLD : 0, cw);
        if (!n || ch < 2) continue;
        /* ponytail: a full day is ten hours in every room, like the board's 8 to 18 */
        int full = (int)(g_data.cal[i].minutes * 100u / (rooms * 600u));
        const uint32_t fg = !g_data.cal[i].in ? COL_LINE : full >= 85 ? COL_WARN_FG : COL_OK_FG;
        snprintf(b, sizeof(b), n == 1 ? T("%u visit") : T("%u visits"), n);
        if ((int)fd_cols(b) + 2 > cw) snprintf(b, sizeof(b), "%u", n); /* never the word without it */
        draw_text(r, y + 1, x + 1, b, g_data.cal[i].in ? COL_DIM_FG : COL_LINE, bg, 0, cw - 2);
        if (full > 100) full = 100;
        const int bar = cw - 3, on = (full * bar + 99) / 100;
        for (int k = 0; k < bar && ch >= 3; k++)
            draw_text(r, y + 2, x + 1 + k, k < on ? "▬" : "·", k < on ? fg : COL_LINE, bg, 0, 1);
    }

    const int ax = x0 + 7 * cw + 1, aw = w - 7 * cw - 2;
    unsigned min = 0, n = 0;
    for (size_t i = 0; i < g_data.appt_count; i++) {
        if (g_data.appts[i].visit_state == VISIT_CANCELED) continue;
        min += (unsigned)((g_data.appts[i].end_utc - g_data.appts[i].start_utc) / 60);
        n++;
    }
    for (int i = 0; i < h; i++)
        draw_text(r, y0 + i, ax - 1, "│", COL_LINE, BG_DEFAULT, 0, 1);
    char day[64];
    snprintf(b, sizeof(b), n == 1 ? T("%s, %u visit, %u h %02u") : T("%s, %u visits, %u h %02u"),
             fd_local_fmt(g_data.day0 + 43200, "%a %d %b", day, sizeof(day)), n, min / 60, min % 60);
    draw_text(r, y0, ax + 1, b, COL_ACCENT, BG_DEFAULT, ATTR_BOLD, aw);
    if (g_data.appt_count == 0)
        draw_text(r, y0 + 2, ax + 1, "Nothing booked. B books a visit.", COL_DIM_FG, BG_DEFAULT, 0, aw);
    const size_t vis = rows_left(h - 3);
    for (size_t i = 0; i < g_data.appt_count && i < vis; i++) {
        const Appointment *a = &g_data.appts[i];
        const int y = y0 + 2 + (int)i;
        if (i + 1 == vis && g_data.appt_count > vis) {
            snprintf(b, sizeof(b), T("%zu more: Enter shows the day"), g_data.appt_count - i);
            draw_text(r, y, ax + 1, b, COL_DIM_FG, BG_DEFAULT, 0, aw);
            break;
        }
        const uint32_t c = visit_color(a->visit_state);
        draw_text(r, y, ax + 1, fd_local_fmt(a->start_utc, "%H:%M", b, sizeof(b)), c, BG_DEFAULT, 0, 5);
        const int nw = aw > 46 ? 22 : (aw > 24 ? aw - 15 : 9);
        draw_text(r, y, ax + 7, patient_name(a->patient_id),
                  a->visit_state == VISIT_CANCELED ? COL_DIM_FG : COL_TEXT_FG, BG_DEFAULT, 0, nw);
        snprintf(b, sizeof(b), aw > nw + 22 ? "%s  %s" : "%s", a->procedure_code,
                 visit_label(a->visit_state));
        draw_text(r, y, ax + 8 + nw, b, COL_DIM_FG, BG_DEFAULT, 0, aw > nw + 8 ? aw - nw - 8 : 0);
    }
}

/* One day, one column per room; blocks are as tall as the visit is long. */
static void draw_main_grid(TuiRenderer *r, TuiApp *app, int x0, int w, int y0, int h) {
    const Appointment *chosen = visit_sel(app);
    const int sel_min = chosen ? day_minute(chosen->start_utc) : -1;
    int first = 8 * 60, last = 18 * 60;
    int rooms = (int)fd_room_count(g_data.store);
    for (size_t i = 0; i < g_data.appt_count; i++) {
        const Appointment *a = &g_data.appts[i];
        if (a->visit_state == VISIT_CANCELED) continue;
        int m0 = day_minute(a->start_utc);
        int m1 = m0 + (int)((a->end_utc - a->start_utc) / 60);
        if (m0 < first) first = m0 < 0 ? 0 : m0 / 60 * 60;
        if (m1 > last) last = m1 >= 1440 ? 1440 : (m1 + 59) / 60 * 60;
        if ((int)a->operatory_id > rooms) rooms = a->operatory_id < 8 ? (int)a->operatory_id : 8;
    }
    const int vis = h - 1, step = (last - first) / 30 <= vis ? 30 : 60;
    if ((last - first) / step > vis) { /* scroll to the selected visit */
        int top = sel_min >= 0 ? (sel_min / 60 - vis / 2) * 60 : first;
        if (top > last - vis * step) top = last - vis * step;
        if (top > first) first = top;
    }
    const int cw = (w - 8) / rooms;
    char b[96];
    fd_local_fmt(g_data.day0, "%d %b", b, sizeof(b));
    draw_text(r, y0, x0 + 1, b, COL_ACCENT, BG_DEFAULT, ATTR_BOLD, 6);
    for (int c = 0; c < rooms; c++) {
        snprintf(b, sizeof(b), T("Room %u"), (unsigned)c + 1);
        draw_text(r, y0, x0 + 8 + c * cw, b, COL_DIM_FG, BG_DEFAULT, 0, cw);
    }
    int rows = (last - first) / step;
    if (rows > vis) rows = vis;
    for (int i = 0; i < rows; i++) {
        const int y = y0 + 1 + i;
        const int m = first + i * step;
        snprintf(b, sizeof(b), "%02d:00", m / 60);
        if (m % 60 == 0)
            draw_text(r, y, x0 + 1, b, COL_DIM_FG, BG_DEFAULT, 0, 5);
        for (int c = 0; c < rooms; c++)
            draw_text(r, y, x0 + 8 + c * cw, m % 60 ? "·" : "┄", COL_LINE, BG_DEFAULT, 0, 1);
    }
    int used[8] = { 0 };
    for (size_t i = 0; i < g_data.appt_count; i++) { /* ordered by start */
        const Appointment *a = &g_data.appts[i];
        if (a->visit_state == VISIT_CANCELED || a->operatory_id < 1 || (int)a->operatory_id > rooms) continue;
        const int c = (int)a->operatory_id - 1;
        const int m0 = day_minute(a->start_utc) - first;
        const int m1 = m0 + (int)((a->end_utc - a->start_utc) / 60);
        if (m1 <= 0) continue;
        int r0 = m0 < 0 ? 0 : m0 / step, r1 = (m1 + step - 1) / step;
        const int x = x0 + 8 + c * cw;
        if (r1 <= r0) r1 = r0 + 1;
        if (r1 > rows) r1 = rows;
        if (r1 <= used[c] && used[c] > 0) { /* shares a line with the one before */
            draw_text(r, y0 + used[c], x + cw - 2, "+", COL_WARN_FG, COL_HEADER_BG, ATTR_BOLD, 1);
            continue;
        }
        if (r0 < used[c]) r0 = used[c];
        if (r0 >= rows) continue;
        used[c] = r1;
        const bool sel = a->appt_id == app->selected_appt_id;
        const uint32_t bg = sel ? COL_SEL_BG : COL_HEADER_BG;
        draw_fill(r, y0 + 1 + r0, x, cw - 1, r1 - r0, bg);
        for (int k = r0; k < r1; k++)
            draw_text(r, y0 + 1 + k, x, "▌", visit_color(a->visit_state), bg, 0, 1);
        draw_text(r, y0 + 1 + r0, x + 1,
                  patient_name(a->patient_id), COL_TEXT_FG, bg, sel ? ATTR_BOLD : 0, cw - 3);
        if (r1 - r0 < 2) continue;
        snprintf(b, sizeof(b), "%s %s", a->procedure_code, visit_label(a->visit_state));
        draw_text(r, y0 + 2 + r0, x + 1, b, COL_DIM_FG, bg, 0, cw - 3);
    }
}

typedef struct { int x; const char *t; } Head;

/* The four headings of a list, or what stands there when it is empty. */
static void draw_heads(TuiRenderer *r, int x0, int y0, int w, const Head h[4], size_t rows,
                       const char *none, uint32_t none_fg) {
    for (size_t i = 0; i < 4; i++)
        draw_text(r, y0, x0 + h[i].x, h[i].t, COL_DIM_FG, BG_DEFAULT, 0, 12);
    if (!rows) draw_text(r, y0 + 2, x0 + 2, none, none_fg, BG_DEFAULT, 0, w);
}

static void draw_main_referrals(TuiRenderer *r, TuiApp *app, int x0, int w, int y0, int h) {
    static const char *const ST[REF_STATE_COUNT] = { "Draft", "Sent", "Contacted",
        "Booked", "Returned", "At risk" };
    static const Head H[] = { { 2, "Patient" }, { 23, "Specialty" }, { 38, "Status" }, { 49, "Next step" } };
    draw_heads(r, x0, y0, w, H, g_data.ref_count, "No referrals.", COL_DIM_FG);
    const size_t vis = rows_left(h - 1);
    for (size_t i = list_start(g_data.ref_count, app->scroll_offset, vis), row = 0;
         i < g_data.ref_count && row < vis; i++, row++) {
        const Referral *rf = &g_data.refs[i];
        const int y = y0 + 1 + (int)row;
        const ReferralTouch touch = fd_referral_next_touch(rf, g_data.now_utc);
        const uint32_t bg = draw_row_bg(r, y, x0, w, i == app->scroll_offset);
        char b[160];
        draw_text(r, y, x0 + 2, patient_name(rf->patient_id), COL_TEXT_FG, bg, 0, 20);
        draw_text(r, y, x0 + 23, rf->specialty, COL_TEXT_FG, bg, 0, 14);
        draw_text(r, y, x0 + 38, rf->state >= 0 && rf->state < REF_STATE_COUNT ? ST[rf->state] : "?",
                  rf->state == REF_AT_RISK ? COL_DANGER_FG : COL_ACCENT, bg, 0, 10);
        snprintf(b, sizeof(b), "%s%s", rf->urgent ? T("URGENT: ") : "", touch_label(touch.action));
        draw_text(r, y, x0 + 49, b, rf->urgent ? COL_DANGER_FG : touch.touch_day ? COL_WARN_FG : COL_DIM_FG,
                  bg, 0, w - 50);
    }
}

static void draw_main_outbox(TuiRenderer *r, TuiApp *app, int x0, int w, int y0, int h) {
    static const Head H[] = { { 2, "Kind" }, { 13, "Patient" }, { 34, "Phone" }, { 51, "Message" } };
    draw_heads(r, x0, y0, w, H, g_data.job_count, "Nothing is waiting to be sent.", COL_OK_FG);
    const size_t vis = rows_left(h - 1);
    for (size_t i = list_start(g_data.job_count, app->scroll_offset, vis), row = 0;
         i < g_data.job_count && row < vis; i++, row++) {
        const OutboxJob *j = &g_data.jobs[i];
        const int y = y0 + 1 + (int)row;
        const uint32_t bg = draw_row_bg(r, y, x0, w, i == app->scroll_offset);
        Appointment a;
        const Patient *p = visit_rec(j->appt_id, &a) ? patient_rec(a.patient_id) : NULL;
        draw_text(r, y, x0 + 2, j->kind == 1 ? "Insurance" : "Text", COL_ACCENT, bg, 0, 10);
        draw_text(r, y, x0 + 13, p ? p->name : "visit deleted", COL_TEXT_FG, bg, 0, 20);
        draw_text(r, y, x0 + 34, p && p->phone[0] ? p->phone : "-", COL_TEXT_FG, bg, 0, 16);
        if (j->attempts && j->kind == 2) draw_text(r, y, x0 + 51, "may have been sent", COL_WARN_FG, bg, 0, w - 52);
        else draw_raw(r, y, x0 + 51, j->payload, COL_DIM_FG, bg, 0, w - 52);
    }
}

/* ---- stock (F10) ---- */
static uint32_t stock_color(const FdStockItem *s) {
    return strcmp(s->level, "OUT") == 0 || strstr(s->note, "EXPIRED") ? COL_DANGER_FG
           : s->note[0] ? COL_WARN_FG : COL_OK_FG;
}

static void draw_stock_view(TuiRenderer *r, TuiApp *app, int x0, int w, int y0, int h) {
    /* the name, then the supplier, take what the fixed columns leave */
    const bool wide = w >= 96;
    const int rest = 2 + 12 + 9 + 7 + 8 + 12 + 9 + (wide ? 20 : 0);
    const int nw = w - rest > 40 ? 40 : w - rest;
    const struct { int w; const char *t; } H[] = { { nw, "Item" }, { 12, "On hand" },
        { 9, "Min" }, { 7, "Order" }, { 8, "Lasts" }, { 12, "Expires" }, { 9, "State" },
        { 20, "Supplier" } };
    const int nc = wide ? 8 : 7;
    for (int c = 0, x = x0 + 2; c < nc; x += H[c++].w)
        draw_text(r, y0, x, H[c].t, COL_DIM_FG, BG_DEFAULT, 0, 12);
    const size_t n = g_data.stock_count, vis = rows_left(h - 3);
    if (n == 0)
        draw_text(r, y0 + 2, x0 + 2, g_data.filter_on ? "No item matches the search."
                  : "No supplies yet. Press N to add the first one, or ask the agent.",
                  COL_DIM_FG, BG_DEFAULT, 0, w);
    for (size_t i = list_start(n, app->scroll_offset, vis), row = 0; i < n && row < vis; i++, row++) {
        const FdStockItem *s = &g_data.stock[i];
        const int y = y0 + 1 + (int)row;
        const bool sel = i == app->scroll_offset;
        const uint32_t bg = draw_row_bg(r, y, x0, w, sel);
        char v[8][64];
        snprintf(v[0], sizeof(v[0]), "%s", s->item);
        snprintf(v[1], sizeof(v[1]), "%lld %.20s", (long long)s->qty, s->unit);
        snprintf(v[2], sizeof(v[2]), "%lld", (long long)s->reorder_at);
        if (s->order_qty) snprintf(v[3], sizeof(v[3]), "%lld", (long long)s->order_qty);
        else v[3][0] = '\0';
        if (s->days_left >= 0) snprintf(v[4], sizeof(v[4]), T("%lld d"), (long long)s->days_left);
        else snprintf(v[4], sizeof(v[4]), "-");
        snprintf(v[5], sizeof(v[5]), "%s", s->expires[0] ? s->expires : "-");
        snprintf(v[6], sizeof(v[6]), "%s", strstr(s->note, "EXPIRED") ? "EXPIRED"
                 : strcmp(s->level, "OK") == 0 && s->note[0] ? "expiring" : s->level);
        snprintf(v[7], sizeof(v[7]), "%s", s->supplier);
        for (int c = 0, x = x0 + 2; c < nc; x += H[c++].w)
            draw_text(r, y, x, v[c], c == 6 ? stock_color(s)
                      : c == 0 ? COL_TEXT_FG : c == 3 ? COL_WARN_FG : COL_DIM_FG, bg,
                      sel && c == 0 ? ATTR_BOLD : 0, H[c].w - 1);
    }
    if (app->scroll_offset >= n || h < 4) return;
    const FdStockItem *s = &g_data.stock[app->scroll_offset];
    char b[500], nb[200];
    snprintf(b, sizeof(b), T("%s: %s%s%lld used in 30 days, %lld needed for visits in 14 days"),
             s->item, fd_say(s->note, nb, sizeof(nb)), s->note[0] ? ". " : "",
             (long long)s->used_30d, (long long)s->booked_14d);
    draw_text(r, y0 + h - 1, x0 + 2, b, stock_color(s), BG_DEFAULT, 0, w - 3);
}

/* Word-wrap (honouring \n), line by line: of at most width columns, never inside a
 * character. in: the rest of an indented line stands under it, so that no part of
 * it looks like a line of its own. False at the end of the text. */
#define WRAP_LINE 400 /* bytes: an Arabic letter takes two */
typedef struct { const char *p; size_t in; } Wrap;

static bool wrap_line(Wrap *t, int width, char out[WRAP_LINE]) {
    const char *p = t->p;
    const size_t in = t->in;
    size_t i = 0, brk = 0, col = in; /* bytes taken, and up to the last space */
    if (!*p) return false;
    if (width < 1) width = 1;
    const bool deep = in || (width > 20 && strncmp(p, "    ", 4) == 0);
    while (p[i] && p[i] != '\n') {
        const char *q = p + i;
        size_t l = 1;
        while (l < 4 && ((unsigned char)p[i + l] & 0xC0) == 0x80) l++;
        const size_t cw = l == 1 ? 1 : (size_t)fd_width(fd_utf8(&q));
        if (i && (col + cw > (size_t)width || in + i + l >= WRAP_LINE)) break;
        i += l;
        col += cw;
        if (p[i - 1] == ' ') brk = i;
    }
    const bool full = p[i] && p[i] != '\n';
    if (full && p[i] != ' ' && brk) i = brk;
    size_t n = i;
    while (n && p[n - 1] == ' ') n--;
    memset(out, ' ', in);
    memcpy(out + in, p, n);
    out[in + n] = '\0';
    p += i;
    while (full && *p == ' ') p++;
    t->in = full && deep && *p && *p != '\n' ? 5 : 0;
    t->p = p + (*p == '\n');
    return true;
}

/* A long text: its lines from `top` on, `most` at most. Returns how many it has in all. */
static int draw_lines(TuiRenderer *r, int y, int x, int w, int top, int most, const char *text,
                      uint32_t fg, unsigned attrs) {
    char line[WRAP_LINE];
    int n = 0;
    for (Wrap t = { text, 0 }; wrap_line(&t, w, line); n++)
        if (n >= top && n - top < most) draw_raw(r, y + n - top, x, line, fg, BG_DEFAULT, attrs, w);
    return n;
}

/* A message of the program in at most `most` rows; returns the rows used. */
static int draw_wrap(TuiRenderer *r, int y, int x, int w, int most, const char *text, uint32_t fg, unsigned attrs) {
    char b[1024];
    const int n = draw_lines(r, y, x, w, 0, most, fd_say(text, b, sizeof(b)), fg, attrs);
    return n < most ? n : most;
}

/* F6 workspace: radiograph findings (dentasm on a GPU, else the CPU engine). */
static void draw_diag_view(TuiRenderer *r, TuiApp *app, int x0, int w, int y0, int h) {
    char line[300];
    snprintf(line, sizeof(line), T(" Image  %s%s"), g_data.img_path, g_data.img_edit ? "|" : "");
    draw_text(r, y0, x0, line, g_data.img_edit ? COL_TEXT_FG : COL_DIM_FG, BG_DEFAULT,
              g_data.img_edit ? ATTR_BOLD : 0, w);

    const char *status;
    uint32_t sfg = COL_DIM_FG;
    if (g_data.diag_running) {
        status = " Reading the radiograph...";
        sfg = COL_WARN_FG;
    } else if (!g_data.diag_valid) {
        status = " Press I for the image path (.dcm or raw), then Enter.";
    } else if (!g_data.diag.engine_ok) {
        status = " engine error";
        sfg = COL_DANGER_FG;
        if (g_data.diag.error[0] != '\0') {
            snprintf(line, sizeof(line), T(" ERROR: %s"), g_data.diag.error);
            status = line;
        }
    } else {
        snprintf(line, sizeof(line), T(" %s %.2f, %d findings, %s"),
                 g_data.diag.modality, g_data.diag.modality_p, g_data.diag.n_findings,
                 g_data.diag_patient ? patient_name(g_data.diag_patient) : T("no patient selected"));
        status = line;
        sfg = COL_OK_FG;
    }
    draw_text(r, y0 + 1, x0, status, sfg, BG_DEFAULT, 0, w);
    if (!g_data.diag_running && !g_data.diag_valid) {
        const Appointment *a = visit_sel(app);
        snprintf(line, sizeof(line), T(" It will be filed under: %s"), a
                 ? patient_name(a->patient_id) : T("nobody, choose a visit on the board first"));
        draw_text(r, y0 + 2, x0, line, COL_DIM_FG, BG_DEFAULT, 0, w);
    }

    if (g_data.diag_valid && g_data.diag.engine_ok)
        draw_text(r, y0 + 2, x0, g_data.diag.untrained_weights
                      ? " Demo only: the model is untrained, so findings mean nothing. "
                      : " A hint, no diagnosis: it misses findings and sees some that are not there. ",
                  COL_WARN_FG, COL_HEADER_BG, ATTR_BOLD, w);

    int ty = y0 + 3;
    const int fw = w > 45 ? w - 29 : 16;
    char row[224];
    const struct { int x; const char *t; } H[] = { { 1, "ROI" }, { 6, "Q" }, { 9, "FDI" },
        { 14, "Code" }, { 23, "Finding" }, { 24 + fw, "P" } };
    for (size_t i = 0; i < 6; i++)
        draw_text(r, ty, x0 + H[i].x, H[i].t, COL_DIM_FG, BG_DEFAULT, 0, 12);
    size_t n = g_data.diag_valid ? (size_t)g_data.diag.n_findings : 0;
    const size_t vis = rows_left(h - 4);
    const size_t start = list_start(n, g_data.diag_sel, vis);
    for (size_t i = start; i < n && i - start < vis; i++) {
        const FdFinding *f = &g_data.diag.findings[i];
        const int y = ty + 1 + (int)(i - start);
        const bool sel = i == g_data.diag_sel;
        const uint32_t bg = draw_row_bg(r, y, x0, w, sel);
        const uint32_t fg = sel ? COL_TEXT_FG : COL_DIM_FG;
        const unsigned at = sel ? ATTR_BOLD : 0;
        #define COL(c, width, ...) (snprintf(row, sizeof(row), __VA_ARGS__), \
            draw_text(r, y, x0 + H[c].x, row, fg, bg, at, width))
        COL(0, 4, "%3d", f->roi);
        COL(1, 2, "%d", f->quadrant);
        COL(2, 4, "%3d", f->fdi);
        COL(3, 8, "%s", f->code);
        COL(4, fw, "%s", T(f->finding));
        COL(5, 4, "%4.2f", f->p);
        #undef COL
    }
    if (n == 0 && vis > 0 && g_data.diag_valid && g_data.diag.engine_ok) {
        draw_text(r, ty + 1, x0,
                  " It found nothing. That does not mean that there is nothing.", COL_WARN_FG, BG_DEFAULT, 0,
                  w);
    }
}

/* Lazily open the DentBank knowledge index, beside the program or in the
 * working directory. */
static void *g_know = NULL;
static bool g_know_tried = false;

static bool tui_know_lookup(const char *code, FdKnowledgeRef *out) {
    if (!g_know_tried) {
        g_know_tried = true;
        (void)fd_clinical_know_open("knowledge/knowledge.db", &g_know);
    }
    return g_know != NULL && fd_clinical_know_lookup(g_know, code, out);
}

static void draw_diag_inspector(TuiApp *app, TuiRenderer *r, int x0, int w, int y0, int h) {
    (void)app;
    size_t n = g_data.diag_valid ? (size_t)g_data.diag.n_findings : 0;
    int y = y0;
    char buf[160];
    if (n == 0) {
        draw_text(r, y, x0, g_data.diag_running ? " Reading..." : " No findings yet.",
                  COL_DIM_FG, BG_DEFAULT, 0, w);
        return;
    }
    size_t i = g_data.diag_sel < n ? g_data.diag_sel : 0;
    const FdFinding *f = &g_data.diag.findings[i];
    snprintf(buf, sizeof(buf), " %zu/%zu  ROI %d", i + 1, n, f->roi);
    draw_text(r, y++, x0, buf, COL_TEXT_FG, BG_DEFAULT, ATTR_BOLD, w);
    snprintf(buf, sizeof(buf), T(" box %d,%d %dx%d"), f->x, f->y, f->w, f->h);
    draw_text(r, y++, x0, buf, COL_DIM_FG, BG_DEFAULT, 0, w);
    snprintf(buf, sizeof(buf), T(" quadrant %d  FDI tooth %d"), f->quadrant, f->fdi);
    draw_text(r, y++, x0, buf, COL_DIM_FG, BG_DEFAULT, 0, w);
    snprintf(buf, sizeof(buf), T(" code  %s"), f->code);
    draw_text(r, y++, x0, buf, COL_TEXT_FG, BG_DEFAULT, ATTR_BOLD, w);
    FdSuggestion s;
    fd_clinical_suggest(f, &s);
    if (s.had) snprintf(buf, sizeof(buf), T("In tests it found %d of 100, and was right %d times out of 100."),
                        (s.found * 200 / s.had + 1) / 2, (s.found * 200 / s.said + 1) / 2);
    else snprintf(buf, sizeof(buf), " p     %.2f", f->p);
    draw_wrap(r, y, x0 + 1, w - 1, 2, buf, COL_WARN_FG, 0);
    y += 3;
    draw_text(r, y++, x0, " Finding", COL_DIM_FG, BG_DEFAULT, ATTR_BOLD, w);
    draw_wrap(r, y, x0 + 1, w - 1, 3, f->finding, COL_TEXT_FG, 0);
    y += 3;
    y++;
    draw_text(r, y++, x0, " Suggestion", COL_DIM_FG, BG_DEFAULT, ATTR_BOLD, w);
    uint32_t kfg = (s.kind == SUGGEST_NONE) ? COL_DIM_FG
                   : ((s.kind == SUGGEST_REFERRAL) ? COL_WARN_FG : COL_OK_FG);
    if (s.kind == SUGGEST_PROCEDURE) {
        snprintf(buf, sizeof(buf), T(" PROCEDURE %s"), s.cdt);
    } else if (s.kind == SUGGEST_REFERRAL) {
        snprintf(buf, sizeof(buf), T(" REFERRAL %s"), T(s.specialty));
    } else {
        snprintf(buf, sizeof(buf), "%s", T(" REVIEW ONLY"));
    }
    draw_text(r, y++, x0, buf, kfg, BG_DEFAULT, ATTR_BOLD, w);
    draw_wrap(r, y, x0 + 1, w - 1, 2, s.why, COL_DIM_FG, 0);
    y += 2;
    /* DentBank knowledge reference for this code, when indexed */
    FdKnowledgeRef kr;
    if (y + 6 <= y0 + h - 1 && tui_know_lookup(f->code, &kr)) {
        draw_text(r, y++, x0, " Reference", COL_DIM_FG, BG_DEFAULT, ATTR_BOLD, w);
        draw_wrap(r, y, x0 + 1, w - 1, 2, kr.title, COL_TEXT_FG, 0);
        y += 2;
        snprintf(buf, sizeof(buf), " %s%s", kr.specialty, kr.stub ? T(" [STUB]")
                         : (kr.n_sources > 0 ? T(" [SOURCED]") : T(" [UNVERIFIED]")));
        draw_text(r, y++, x0, buf, kr.stub ? COL_WARN_FG : ((kr.n_sources > 0) ? COL_OK_FG : COL_DIM_FG),
                  BG_DEFAULT, 0, w);
    }
    draw_text(r, y0 + h - 1, x0, " Needs clinician review", COL_WARN_FG, BG_DEFAULT, 0, w);
}
