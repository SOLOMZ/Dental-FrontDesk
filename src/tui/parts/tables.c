/* Menus and lists: finding a patient, the patient's page, tasks, recalls, claims.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- menus ---- */
static void menu_open(TuiApp *app, fd_id_t id, void (*pick)(TuiApp *, int), const char *fmt, ...) {
    va_list ap;
    memset(&g_menu, 0, sizeof(g_menu));
    va_start(ap, fmt);
    vsnprintf(g_menu.title, sizeof(g_menu.title), T(fmt), ap);
    va_end(ap);
    g_menu.id = id;
    g_menu.pick = pick;
    dialog_open(app, MODAL_MENU);
}

static void menu_add(int id, const char *label) {
    if (g_menu.n == (int)(sizeof(g_menu.it) / sizeof(g_menu.it[0]))) return;
    snprintf(g_menu.it[g_menu.n].label, sizeof(g_menu.it[0].label), "%s", T(label));
    g_menu.it[g_menu.n++].id = id;
}

/* Index of the k-th entry that find leaves, -1 past the end. */
static int menu_at(int k) {
    for (int i = 0; i < g_menu.n; i++)
        if (fd_has(g_menu.it[i].label, g_menu.find) && k-- == 0) return i;
    return -1;
}

static void draw_menu(TuiRenderer *r) {
    const int w = 62;
    int n = 0;
    while (menu_at(n) >= 0) n++;
    int vis = g_menu.n + 2 < r->rows - 8 ? g_menu.n : r->rows - 10;
    const bool find = g_menu.n > 9;
    int fx, fy;
    char b[200];
    draw_dialog(r, w, vis + (find ? 4 : 3), g_menu.title, &fx, &fy);
    if (find) {
        snprintf(b, sizeof(b), "%s▏%s", g_menu.find, g_menu.find[0] ? "" : T(" type to narrow"));
        draw_text(r, fy++, fx + 2, b, COL_ACCENT, BG_DEFAULT, 0, w - 4);
    }
    if (n == 0) draw_text(r, fy + 1, fx + 2, "Nothing matches.", COL_DIM_FG, BG_DEFAULT, 0, w);
    const size_t top = list_start((size_t)n, (size_t)g_menu.sel, rows_left(vis));
    for (int row = 0; row < vis && (int)top + row < n; row++) {
        const int k = (int)top + row;
        const int y = fy + 1 + row;
        const bool sel = k == g_menu.sel;
        const uint32_t bg = draw_row_bg(r, y, fx, w, sel);
        snprintf(b, sizeof(b), "%c  %s", k < 9 && !g_menu.find[0] ? '1' + k : ' ',
                 g_menu.it[menu_at(k)].label);
        draw_text(r, y, fx + 2, b, sel ? COL_TEXT_FG : COL_DIM_FG, bg, sel ? ATTR_BOLD : 0, w - 3);
    }
    draw_text(r, fy + vis + 2, fx + 2,
              "↑ ↓ or a number, Enter choose   Esc back", COL_DIM_FG, BG_DEFAULT, 0, w - 3);
}

/* ---- tables ---- */
#define SQL_DAY(c) "strftime('%Y-%m-%d'," c ",'unixepoch','localtime')"
#define SQL_WHEN(c) "strftime('%Y-%m-%d %H:%M'," c ",'unixepoch','localtime')"
#define SQL_USD(c) "iif(" c "<0,'-','')||printf('$%.2f',abs(" c ")/100.0)"
#define SQL_VISIT "CASE visit_state WHEN 0 THEN 'Booked' WHEN 1 THEN 'Arrived' WHEN 2 " \
    "THEN 'Ready' WHEN 3 THEN 'In room' WHEN 4 THEN 'Checkout' WHEN 5 THEN 'Completed' " \
    "WHEN 6 THEN 'No-show' ELSE 'Canceled' END"
#define SQL_REF "CASE state WHEN 0 THEN 'Draft' WHEN 1 THEN 'Sent' WHEN 2 THEN " \
    "'Contacted' WHEN 3 THEN 'Booked' WHEN 4 THEN 'Returned' ELSE 'At risk' END"

/* The first column is not shown: a letter for what the row is, then its id. */
enum { L_PATIENTS, L_VISITS, L_TASKS, L_RECALLS, L_LOST, L_GONE, L_TREAT, L_CLAIMS, L_OWED, L_AGE,
       L_LEDGER, L_TOTALS, L_PROVIDERS, L_KITS, L_MOVES, L_AUDIT, L_COUNT };
#define SQL_AGO(days) "unixepoch()-86400*" #days
/* What was charged in the last so many days, and what of the balance b that leaves open:
 * payments go to the oldest charges, so the newest ones make up the balance. */
#define SQL_NEW(days) "sum(iif(amount_cents>0 AND ts_utc>" SQL_AGO(days) ",amount_cents,0))"
#define SQL_KEPT "(SELECT patient_id, max(start_utc) AS kept FROM appointments WHERE visit_state<6 GROUP BY 1)"
static const struct { const char *title, *sql; } LISTS[L_COUNT] = {
    [L_PATIENTS] = { "Patients",
        "SELECT 'p'||p.patient_id, p.patient_id AS 'No.', name AS Name, phone AS Phone, "
        "dob AS Born, " SQL_WHEN("n") " AS 'Next visit', allergies AS Allergies "
        "FROM patients p LEFT JOIN (SELECT patient_id, min(start_utc) AS n FROM "
        "appointments WHERE start_utc>unixepoch() AND visit_state<5 GROUP BY 1) v "
        "ON v.patient_id=p.patient_id ORDER BY name, p.patient_id" },
    [L_VISITS] = { "All visits, latest first",
        "SELECT 'v'||appt_id, " SQL_WHEN("start_utc") " AS 'When', name AS Patient, "
        "procedure_code AS Procedure, operatory_id AS Room, provider_id AS Provider, "
        SQL_VISIT " AS Status FROM appointments LEFT JOIN patients USING(patient_id) "
        "ORDER BY start_utc DESC" },
    [L_TASKS] = { "Open tasks",
        "SELECT 'k'||task_id, due_date AS Due, title AS Task, name AS Patient FROM tasks "
        "LEFT JOIN patients USING(patient_id) WHERE done=0 ORDER BY due_date IS NULL, due_date, task_id" },
    [L_RECALLS] = { "Recalls to call",
        "SELECT 'r'||recall_id, due_date AS Due, name AS Patient, phone AS Phone, kind AS "
        "Kind, status AS Status FROM recalls JOIN patients USING(patient_id) WHERE status "
        "IN('due','contacted') ORDER BY due_date" },
    [L_LOST] = { "Missed or canceled, not booked again", /* one line a patient, the last year */
        "SELECT 'p'||patient_id, " SQL_WHEN("lost") " AS 'When', name AS Patient, phone AS Phone, "
        "procedure_code AS Procedure, " SQL_VISIT " AS Status FROM (SELECT patient_id, "
        "max(start_utc) AS lost, procedure_code, visit_state FROM appointments WHERE "
        "visit_state>5 AND start_utc>" SQL_AGO(365) " GROUP BY 1) JOIN patients USING(patient_id) "
        "LEFT JOIN " SQL_KEPT " USING(patient_id) WHERE kept IS NULL OR "
        "(kept<lost AND kept<unixepoch()) ORDER BY lost DESC" },
    [L_GONE] = { "Not seen for 6 months, nothing booked",
        "SELECT 'p'||patient_id, " SQL_DAY("kept") " AS 'Last visit', name AS Patient, phone AS "
        "Phone FROM " SQL_KEPT " JOIN patients USING(patient_id) WHERE kept<" SQL_AGO(182)
        " AND patient_id NOT IN(SELECT patient_id FROM recalls WHERE status IN('due',"
        "'contacted','booked')) ORDER BY kept DESC" },
    [L_TREAT] = { "Treatment plans, not finished",
        "SELECT 't'||treatment_id, name AS Patient, code AS Procedure, descr AS "
        "Description, tooth AS Tooth, " SQL_USD("fee_cents") " AS Fee, phase AS Phase, "
        "status AS Status FROM treatments JOIN patients USING(patient_id) WHERE status "
        "NOT IN('completed','declined') ORDER BY name, phase, treatment_id" },
    [L_CLAIMS] = { "Claims, not paid",
        "SELECT 'c'||claim_id, " SQL_DAY("updated_utc") " AS Changed, name AS Patient, "
        "payer AS Insurer, codes AS Procedures, " SQL_USD("amount_cents") " AS Amount, "
        "note AS Note, status AS Status FROM claims JOIN patients USING(patient_id) "
        "WHERE status<>'paid' ORDER BY updated_utc" },
    [L_OWED] = { "Balances",
        "SELECT 'p'||patient_id, balances.name AS Patient, phone AS Phone, " SQL_USD("balance_cents")
        " AS Owes, " SQL_DAY("last_utc") " AS 'Last entry' FROM balances JOIN patients "
        "USING(patient_id) WHERE balance_cents<>0 ORDER BY balance_cents DESC" },
    [L_AGE] = { "Balances by age",
        "SELECT 'p'||patient_id, name AS Patient, phone AS Phone, " SQL_USD("b") " AS Owes, "
        SQL_USD("min(b,d30)") " AS '0-30 days', " SQL_USD("min(b,d60)-min(b,d30)") " AS '31-60 days', "
        SQL_USD("min(b,d90)-min(b,d60)") " AS '61-90 days', " SQL_USD("b-min(b,d90)")
        " AS 'Over 90 days' FROM (SELECT patient_id, sum(amount_cents) AS b, " SQL_NEW(30) " AS d30, "
        SQL_NEW(60) " AS d60, " SQL_NEW(90) " AS d90 FROM ledger GROUP BY 1) JOIN patients "
        "USING(patient_id) WHERE b>0 ORDER BY b-min(b,d90) DESC, b DESC" },
    [L_LEDGER] = { "Charges and payments, latest first",
        "SELECT 'p'||patient_id, " SQL_WHEN("ts_utc") " AS 'When', name AS Patient, kind AS "
        "Kind, " SQL_USD("amount_cents") " AS Amount, memo AS Memo FROM ledger JOIN "
        "patients USING(patient_id) ORDER BY entry_id DESC" },
    [L_TOTALS] = { "Money by day",
        "SELECT '', " SQL_DAY("ts_utc") " AS Day, kind AS Kind, count(*) AS Entries, "
        SQL_USD("sum(amount_cents)") " AS Total FROM ledger GROUP BY 2,3 ORDER BY 2 DESC,3" },
    [L_PROVIDERS] = { "Providers",
        "SELECT 'd'||provider_id, provider_id AS 'No.', name AS Name, role AS Role FROM "
        "providers ORDER BY provider_id" },
    [L_KITS] = { "What a visit uses up",
        "SELECT 'x'||k.code, k.code AS Procedure, k.item AS Item, k.qty AS 'Per visit', "
        "i.qty AS 'On hand' FROM stock_kits k JOIN inventory i ON i.item=k.item ORDER BY k.code, k.item" },
    [L_MOVES] = { "Stock movements, latest first",
        "SELECT '', " SQL_WHEN("ts_utc") " AS 'When', item AS Item, printf('%+d',delta) AS "
        "Change, qty_after AS 'Then left' FROM stock_moves ORDER BY move_id DESC" },
    [L_AUDIT] = { "Audit log, latest first",
        "SELECT '', " SQL_WHEN("ts_utc") " AS 'When', actor AS Who, action AS What, detail "
        "AS Details FROM audit_log ORDER BY entry_id DESC" },
};

/* Everything on file about one patient, newest first; me(p) is put in front. */
static const char CARD_SQL[] =
    "SELECT k, d AS 'Date', w AS What, t AS Details, s AS Status FROM ("
    "SELECT 'v'||appt_id AS k, start_utc AS o, " SQL_WHEN("start_utc") " AS d, 'Visit' AS "
    "w, procedure_code||', room '||operatory_id AS t, " SQL_VISIT " AS s FROM "
    "appointments, me WHERE patient_id=p UNION ALL "
    "SELECT 't'||treatment_id, created_utc, " SQL_DAY("created_utc") ", 'Treatment', "
    "code||' '||descr||coalesce(', tooth '||tooth,'')||', '||" SQL_USD("fee_cents")
    ", status FROM treatments, me WHERE patient_id=p UNION ALL "
    "SELECT 'r'||recall_id, unixepoch(due_date), due_date, 'Recall', kind, status FROM "
    "recalls, me WHERE patient_id=p UNION ALL "
    "SELECT 'c'||claim_id, updated_utc, " SQL_DAY("updated_utc") ", 'Claim', payer||' '||"
    "codes||', '||" SQL_USD("amount_cents") ", status FROM claims, me WHERE patient_id=p "
    "UNION ALL SELECT '', ts_utc, " SQL_DAY("ts_utc") ", 'Billing', kind||' '||memo, "
    SQL_USD("amount_cents") " FROM ledger, me WHERE patient_id=p UNION ALL "
    "SELECT 'n'||note_id, ts_utc, " SQL_DAY("ts_utc") ", 'Note', author||': '||body, '' "
    "FROM clinical_notes, me WHERE patient_id=p UNION ALL "
    "SELECT 'f'||referral_id, coalesce(nullif(sent_utc,0),unixepoch()), "
    "coalesce(" SQL_DAY("nullif(sent_utc,0)") ",'not sent'), 'Referral', specialty||' '||"
    "notes, " SQL_REF " FROM referrals, me WHERE patient_id=p UNION ALL "
    "SELECT 'k'||task_id, unixepoch(coalesce(due_date,'now')), due_date, 'Task', title, "
    "CASE done WHEN 1 THEN 'done' ELSE 'not done' END FROM tasks, me WHERE patient_id=p "
    "UNION ALL SELECT 'e'||exam_id, unixepoch(exam_date), exam_date, 'Perio exam', "
    "'deepest '||coalesce(max_ppd,0)||' mm, bleeding '||coalesce(bop_pct,0)||'%', '' "
    "FROM perio_summary, me WHERE patient_id=p) ORDER BY o DESC";

/* Column c of the chosen row. */
static bool table_cell(int c, char *out, size_t cap) {
    const char *p = g_tab.buf;
    out[0] = '\0';
    for (size_t i = 0; p && i <= g_tab.sel; i++) p = strchr(i ? p + 1 : p, '\n');
    if (!p || g_tab.sel >= g_tab.n) return false;
    p++;
    while (c-- > 0) {
        p += strcspn(p, "\x1f\n");
        if (*p++ != '\x1f') return false;
    }
    snprintf(out, cap, "%.*s", (int)strcspn(p, "\x1f\n"), p);
    return true;
}

/* The lines above the patient page's list. */
static void card_head(void) {
    char d[24] = "", m[24], sql[96], bal[256];
    Patient p;
    Coverage c;
    bool cut;
    for (int i = 0; i < 3; i++) g_tab.head[i][0] = '\0';
    if (fd_patient_get(g_data.store, g_tab.patient, &p) != FD_OK) {
        snprintf(g_tab.title, sizeof(g_tab.title), T("Patient %lld is not on file"),
                 (long long)g_tab.patient);
        return;
    }
    snprintf(g_tab.title, sizeof(g_tab.title), "%s", p.name);
    size_t n = 0;
    char *h = g_tab.head[0];
    const size_t cap = sizeof(g_tab.head[0]);
    fd_chat_sbadd(h, cap, &n, T("No. %lld   born %s"), (long long)p.patient_id, p.dob[0] ? p.dob : "?");
    if (fd_local_utc(p.dob, "12:00") != -1) { /* birthday reached this year? */
        fd_local_fmt(g_data.now_utc, "%Y-%m-%d", d, sizeof(d));
        fd_chat_sbadd(h, cap, &n, T(" (%d years)"), atoi(d) - atoi(p.dob) - (strcmp(d + 5, p.dob + 5) < 0));
    }
    fd_chat_sbadd(h, cap, &n, T("   phone %s"), p.phone[0] ? p.phone : "?");
    snprintf(sql, sizeof(sql), "SELECT balance_cents FROM balances WHERE patient_id=%lld",
             (long long)g_tab.patient);
    if (fd_store_rows(g_data.store, sql, NULL, bal, sizeof(bal), &cut) == FD_OK) {
        const char *v = strchr(bal, '\n');
        fmt_cents(v ? strtoll(v + 1, NULL, 10) : 0, m, sizeof(m));
        fd_chat_sbadd(h, cap, &n, T("   owes %s"), m);
    }
    g_tab.allergic = p.allergies[0] != '\0';
    snprintf(g_tab.head[1], cap, T("Allergies: %s"), g_tab.allergic ? p.allergies : T("none recorded"));
    if (fd_cov_get(g_data.store, g_tab.patient, &c) != FD_OK) {
        snprintf(g_tab.head[2], cap, "%s", T("Insurance: none on file"));
        return;
    }
    fmt_cents(c.remaining_max_cents, m, sizeof(m));
    snprintf(g_tab.head[2], cap, T("Insurance: %s%s %s, %s left, checked %s"),
             c.active ? "" : T("INACTIVE, "), c.payer_name, c.member_id, m, c.last_verified_utc
             ? fd_local_fmt(c.last_verified_utc, "%Y-%m-%d", d, sizeof(d)) : T("never"));
}

static void table_load(TuiApp *app) {
    char sql[8192];
    TuiTable *t = &g_tab;
    app->dirty = true;
    if (t->list == T_TEXT) return;
    if (t->list == T_CARD) card_head();
    snprintf(sql, sizeof(sql), "WITH me(p) AS (VALUES(%lld)) %s", (long long)t->patient,
             t->list == T_CARD ? CARD_SQL : LISTS[t->list].sql);
    const bool ok = fd_store_rows(g_data.store, sql, t->find[0] ? t->find : NULL, t->buf,
                                  sizeof(t->buf), &t->cut) == FD_OK;
    t->n = 0;
    for (const char *p = t->buf; ok && (p = strchr(p, '\n')); p++) t->n++;
    if (t->sel >= t->n) t->sel = t->n ? t->n - 1 : 0;
    if (!ok) toast(app, t->buf);
}

static void table_open(TuiApp *app, int list, fd_id_t patient) {
    g_tab.list = list;
    g_tab.from = -1;
    g_tab.patient = patient;
    g_tab.find[0] = '\0';
    g_tab.sel = 0;
    if (list >= 0) snprintf(g_tab.title, sizeof(g_tab.title), "%s", T(LISTS[list].title));
    dialog_open(app, MODAL_TABLE);
    table_load(app);
}

static void text_open(TuiApp *app, const char *title, const char *text) {
    if (app->active_modal != MODAL_TABLE) g_tab.patient = 0;
    g_tab.list = T_TEXT;
    g_tab.sel = 0;
    snprintf(g_tab.buf, sizeof(g_tab.buf), "%s", text);
    snprintf(g_tab.title, sizeof(g_tab.title), "%s", title);
    dialog_open(app, MODAL_TABLE);
}

/* What a cell of a list says: headings and states are the program's words, and
 * on the patient page so are the details of visits, treatments and exams. */
static const char *cell_say(const char *row, const char *p, size_t l, char *b, size_t cap) {
    char raw[256];
    snprintf(raw, sizeof(raw), "%.*s", (int)(l < sizeof(raw) ? l : sizeof(raw) - 1), p);
    if (fd_arabic && g_tab.list == T_CARD && row[0] && strchr("vtef", row[0]))
        text_copy(b, cap, fd_say(raw, g_say, sizeof(g_say)));
    else text_copy(b, cap, T(raw));
    return b;
}

static void draw_table(TuiRenderer *r) {
    enum { COLS = 9 };
    const TuiTable *t = &g_tab;
    const int w = r->cols > 156 ? 150 : r->cols - 6;
    const int h = r->rows - 6;
    int fx, fy;
    char b[256];
    draw_dialog(r, w, h, t->title, &fx, &fy);
    const int x0 = fx + 1, tw = w - 2;
    const int foot = fy + h - 1;
    int y = fy;
    if (t->list == T_TEXT) {
        const int vis = h - 2, n = draw_lines(r, y, x0, tw, 0, 0, t->buf, 0, 0); /* only counted */
        const int top = n <= vis ? 0 : t->sel > (size_t)(n - vis) ? n - vis : (int)t->sel;
        draw_lines(r, y, x0, tw, top, vis, t->buf, COL_TEXT_FG, 0);
        draw_text(r, foot, x0, n > vis ? "↑ ↓ scroll   Esc close" : "Esc close",
                  COL_DIM_FG, BG_DEFAULT, 0, tw);
        return;
    }
    if (t->list == T_CARD) {
        draw_text(r, y++, x0, t->head[0], COL_TEXT_FG, BG_DEFAULT, 0, tw);
        draw_text(r, y++, x0, t->head[1], t->allergic ? COL_DANGER_FG : COL_DIM_FG,
                  BG_DEFAULT, t->allergic ? ATTR_BOLD : 0, tw);
        draw_text(r, y++, x0, t->head[2], COL_TEXT_FG, BG_DEFAULT, 0, tw);
    } else {
        snprintf(b, sizeof(b), "%.47s▏%s", t->find, t->find[0] ? "" : T(" type to search"));
        draw_text(r, y, x0, b, COL_ACCENT, BG_DEFAULT, 0, tw);
        snprintf(b, sizeof(b), t->cut ? T("first %zu, type to narrow") : "%zu", t->n);
        draw_text(r, y++, x0 + tw - text_w(b), b, COL_DIM_FG, BG_DEFAULT, 0, tw);
    }
    y++;
    /* as wide as the longest cell; the widest column gives way first */
    int wid[COLS] = { 0 }, total = -2;
    for (const char *p = t->buf; *p; p += *p != '\0') {
        const char *key = p;
        for (int c = 0;; c++, p++) {
            const char *q = p;
            p += strcspn(p, "\x1f\n");
            const int cw = c > 0 && c < COLS && p > q
                ? (int)fd_cols(cell_say(key, q, (size_t)(p - q), b, sizeof(b))) : 0;
            if (cw && cw > wid[c]) wid[c] = cw;
            if (*p != '\x1f') break;
        }
    }
    for (int c = 1; c < COLS; c++) total += wid[c] ? wid[c] + 2 : 0;
    for (; total > tw; total--) {
        int big = 1;
        for (int c = 2; c < COLS; c++) if (wid[c] > wid[big]) big = c;
        wid[big]--;
    }
    if (t->n == 0)
        draw_text(r, y + 2, x0, t->find[0] ? "Nothing matches." : "Nothing here yet.",
                  COL_DIM_FG, BG_DEFAULT, 0, tw);
    const size_t vis = rows_left(foot - y - 2);
    const size_t top = list_start(t->n, t->sel, vis);
    size_t row = 0; /* 0 = the headings */
    for (const char *p = t->buf; *p; row++) {
        const bool head = row == 0, sel = row == t->sel + 1;
        const bool show = head || (row > top && row <= top + vis);
        const int ry = y + (head ? 0 : (int)(row - top));
        const uint32_t bg = show && sel && t->n ? draw_row_bg(r, ry, fx, w, true) : BG_DEFAULT;
        int x = x0;
        const char *key = p;
        for (int c = 0;; c++, p++) {
            const size_t l = strcspn(p, "\x1f\n");
            if (show && c > 0 && c < COLS && wid[c]) {
                const uint32_t fg = head || (c == 1 && !sel) ? COL_DIM_FG : COL_TEXT_FG;
                draw_raw(r, ry, x, cell_say(key, p, l, b, sizeof(b)), fg, bg, sel ? ATTR_BOLD : 0, wid[c]);
                x += wid[c] + 2;
            }
            p += l;
            if (*p != '\x1f') break;
        }
        if (*p) p++;
    }
    draw_text(r, foot, x0, t->list == T_CARD
              ? "Enter open   F files, X-rays   E edit   B book   A all actions   P perio chart   Esc back"
              : "↑ ↓ move   Enter open   Esc back", COL_DIM_FG, BG_DEFAULT, 0, tw);
}
