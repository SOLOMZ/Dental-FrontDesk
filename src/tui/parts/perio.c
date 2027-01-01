/* The periodontal chart (F9).
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ------------------------- F9 periodontal chart ----------------------- */
/* Shown as the clinician faces the patient: 1-16 above, 32-17 below, and
 * each tooth's sites left to right as they sit in the mouth. */

static bool pc_right(int tooth) { return tooth <= 8 || tooth >= 25; }

static int pc_site(int tooth, int col, bool lingual) {
    return (pc_right(tooth) ? 2 - col : col) + (lingual ? 3 : 0);
}

static int pc_at(int arch, int i) { return arch == 0 ? i + 1 : 32 - i; }

static void pc_load(TuiApp *app) {
    memset(&g_pc, 0, sizeof(g_pc));
    fd_perio_load(g_data.store, g_pc_pat, &g_pc);
    app->dirty = true;
}

/* Whose chart: the chosen visit's patient, else the last one, else the first. */
static void pc_open(TuiApp *app) {
    const Appointment *a = visit_sel(app);
    if (a && on_visits(app)) g_pc_pat = a->patient_id;
    if (!patient_rec(g_pc_pat)) g_pc_pat = fd_patient_step(g_data.store, 0, 1);
    pc_load(app);
}

/* dx: one site left/right in the arch. dy: one row (facial/lingual/arch). */
static void pc_move(TuiApp *app, int dx, int dy) {
    int arch = g_pc_tooth > 16;
    int pos = (arch ? 32 - g_pc_tooth : g_pc_tooth - 1) * 3 + g_pc_col + dx;
    int row = arch * 2 + (g_pc_lingual ? 1 : 0) + dy;
    if (pos < 0) pos = 0;
    if (pos > 47) pos = 47;
    if (row < 0) row = 0;
    if (row > 3) row = 3;
    g_pc_tooth = pc_at(row / 2, pos / 3);
    g_pc_col = pos % 3;
    g_pc_lingual = row & 1;
    app->dirty = true;
}

static void pc_patient(TuiApp *app, int d) {
    g_pc_pat = fd_patient_step(g_data.store, g_pc_pat, d);
    pc_load(app);
}

/* Returns false when c is not a charting key. */
static bool pc_key(TuiApp *app, int c) {
    if (!g_pc_pat) return false;
    FdStore *store = g_data.store;
    char today[16], err[160] = "";
    fd_local_fmt((fd_utc_t)time(NULL), "%Y-%m-%d", today, sizeof(today));
    if (c < 256) c = tolower(c);
    /* Entries always go to today's exam, so toggles start from it too: an
     * older exam is on screen for reference and never changes. */
    const bool fresh = strcmp(g_pc.exam_date, today) != 0;
    static const FdPerioTooth BLANK = { 0, FD_PERIO_NR, FD_PERIO_NR,
        { FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR,
          FD_PERIO_NR }, { FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR,
          FD_PERIO_NR, FD_PERIO_NR }, { FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR,
          FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR }, { FD_PERIO_NR, FD_PERIO_NR,
          FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR, FD_PERIO_NR } };
    const FdPerioTooth *t = fresh ? &BLANK : &g_pc.tooth[g_pc_tooth - 1];
    int site = pc_site(g_pc_tooth, g_pc_col, g_pc_lingual), v;
    const char *f;
    bool step = false;
    #define CYCLE(x, max) ((x) == FD_PERIO_NR ? 0 : (x) >= (max) ? FD_PERIO_NR \
                                                                 : (x) + 1)
    if (c >= '0' && c <= '9') { f = "ppd"; v = c - '0'; step = true; }
    else if (c == 127 || c == 8) { f = "ppd"; v = FD_PERIO_NR; }
    else if (c == '+') { f = "ppd"; v = t->ppd[site] < 0 ? 10 : t->ppd[site] + 1; }
    else if (c == ']') { f = "gm"; v = t->gm[site] == FD_PERIO_NR ? 0 : t->gm[site] + 1; }
    else if (c == '[') { f = "gm"; v = t->gm[site] == FD_PERIO_NR ? 0 : t->gm[site] - 1; }
    else if (c == 'b') { f = "bop"; v = t->bop[site] == 1 ? 0 : 1; }
    else if (c == 's') { f = "supp"; v = t->supp[site] == 1 ? 0 : 1; }
    else if (c == 'm') { f = "mobility"; v = CYCLE(t->mobility, 3); site = -1; }
    else if (c == 'f') { f = "furcation"; v = CYCLE(t->furcation, 3); site = -1; }
    else if (c == 'x') { f = "status"; v = (t->status + 1) % 5; site = -1; }
    else if (c == ' ') { pc_move(app, 1, 0); return true; }
    else return false;
    #undef CYCLE
    FdStatus st = fd_txn_begin(store);
    if (st == FD_OK) {
        st = fd_perio_set(store, g_pc_pat, today, g_pc_tooth, site, f, v, err, sizeof(err));
        if (st != FD_OK) fd_txn_rollback(store);
        else st = !fresh ? fd_txn_commit(store) : fd_txn_end(store, st, "DESK", "PERIO_EXAM", "patient=%lld exam=%s",
                                                             (long long)g_pc_pat, today);
    }
    if (st != FD_OK) {
        toast(app, strstr(err, "CHECK") ? "out of range for this tooth" : err[0] ? err : fd_status_str(st));
        return true;
    }
    if (fresh) toast(app, "new exam started for today");
    pc_load(app);
    if (step) pc_move(app, 1, 0);
    return true;
}

static char pc_digit(int v) {
    return v == FD_PERIO_NR ? '.' : v < 0 ? '-' : v > 9 ? '+' : (char)('0' + v);
}

static void draw_perio_view(TuiRenderer *r, int x0, int w, int y0, int h) {
    static const char *const ROW[] = { "PPD", "CAL", "BOP" };
    char buf[200];
    snprintf(buf, sizeof(buf), " %.80s  %s", g_pc_pat ? patient_name(g_pc_pat) : T("No patients yet"),
             g_pc.exam_id ? g_pc.exam_date : g_pc_pat ? T("no exam yet") : "");
    draw_text(r, y0, x0, buf, COL_TEXT_FG, BG_DEFAULT, ATTR_BOLD, w);
    g_ltr = true; /* a tooth chart looks the same in every language */
    /* 16 teeth need 69 columns; below that, the half the cursor is in. */
    int cur = g_pc_tooth > 16 ? 32 - g_pc_tooth : g_pc_tooth - 1;
    int n = w >= 69 ? 16 : 8, first = n == 16 ? 0 : cur / 8 * 8;
    int y = y0 + 2;
    const bool both = h >= 22; /* else only the arch the cursor is in */
    for (int arch = 0; arch < 2; arch++) {
        if (!both && arch != (g_pc_tooth > 16)) continue;
        draw_text(r, y, x0, arch ? "Low" : "Upp", COL_DIM_FG, BG_DEFAULT, ATTR_BOLD, 4);
        for (int i = 0; i < n; i++) {
            int tooth = pc_at(arch, first + i);
            const FdPerioTooth *t = &g_pc.tooth[tooth - 1];
            int x = x0 + 5 + i * 4;
            static const char ST[] = { ' ', 'X', 'U', 'E', 'I' };
            char mob = g_pc.exam_id ? pc_digit(t->mobility) : '.';
            char fur = g_pc.exam_id ? pc_digit(t->furcation) : '.';
            snprintf(buf, sizeof(buf), "%2d%c", tooth, ST[t->status % 5]);
            draw_text(r, y, x, buf, tooth == g_pc_tooth ? COL_OK_FG : COL_DIM_FG, BG_DEFAULT, ATTR_BOLD, 3);
            snprintf(buf, sizeof(buf), "%c %c", mob, fd_tooth_is_molar(tooth) ? fur : ' ');
            draw_text(r, y + 8, x, buf, COL_DIM_FG, BG_DEFAULT, 0, 3);
            for (int side = 0; side < 2; side++) {
                for (int k = 0; k < 3; k++) {
                    for (int col = 0; col < 3; col++) {
                        int s = pc_site(tooth, col, side);
                        int p = g_pc.exam_id ? t->ppd[s] : FD_PERIO_NR;
                        int g = g_pc.exam_id ? t->gm[s] : FD_PERIO_NR;
                        int v = k == 0 ? p : p == FD_PERIO_NR || g == FD_PERIO_NR ? FD_PERIO_NR : p + g;
                        char ch = pc_digit(v);
                        if (k == 2) {
                            bool su = g_pc.exam_id && t->supp[s] == 1;
                            v = g_pc.exam_id ? t->bop[s] : FD_PERIO_NR;
                            ch = su ? 's' : v == 1 ? 'b' : v == 0 ? '-' : '.';
                            v = su || v == 1 ? 4 : 0;
                        }
                        if (t->status >= 1 && t->status <= 3) ch = ' ';
                        bool here = tooth == g_pc_tooth && col == g_pc_col && side == (int)g_pc_lingual;
                        uint32_t fg = ch == '.' ? COL_DIM_FG : v >= 6 ? COL_DANGER_FG
                                      : v >= 4 ? COL_WARN_FG : COL_TEXT_FG;
                        *cell_at(r, y + 1 + side * 4 + k, x + col) = cell_of((unsigned char)ch, fg,
                            here ? COL_SEL_BG : BG_DEFAULT, v >= 4 || here ? ATTR_BOLD : 0);
                    }
                }
            }
        }
        for (int side = 0; side < 2; side++)
            for (int k = 0; k < 3; k++) {
                snprintf(buf, sizeof(buf), "%c%s", side ? 'L' : 'F', ROW[k]);
                draw_text(r, y + 1 + side * 4 + k, x0, buf, COL_DIM_FG, BG_DEFAULT, 0, 4);
            }
        draw_text(r, y + 8, x0, "Mb F", COL_DIM_FG, BG_DEFAULT, 0, 4);
        y = y + 11;
    }
    g_ltr = false;
    unturn(r, x0, w, y0 + 2, y - y0 - 2);
    /* exact values: the grid shows 10+ as '+' and below zero as '-' */
    const FdPerioTooth *t = &g_pc.tooth[g_pc_tooth - 1];
    static const char *const SN[] = { "MB", "B", "DB", "ML", "L", "DL" };
    static const char *const STN[] = { "present", "missing", "unerupted",
                                       "excluded", "implant" };
    int s = pc_site(g_pc_tooth, g_pc_col, g_pc_lingual);
    size_t bn = 0;
    fd_chat_sbadd(buf, sizeof(buf), &bn, " #%d (FDI %d) %s %s", g_pc_tooth,
                  fd_tooth_fdi(g_pc_tooth), SN[s], T(STN[t->status % 5]));
    if (g_pc.exam_id && t->ppd[s] != FD_PERIO_NR)
        fd_chat_sbadd(buf, sizeof(buf), &bn, "  PPD %d", t->ppd[s]);
    if (g_pc.exam_id && t->gm[s] != FD_PERIO_NR)
        fd_chat_sbadd(buf, sizeof(buf), &bn, "  GM %d", t->gm[s]);
    if (g_pc.exam_id && t->ppd[s] != FD_PERIO_NR && t->gm[s] != FD_PERIO_NR)
        fd_chat_sbadd(buf, sizeof(buf), &bn, "  CAL %d", t->ppd[s] + t->gm[s]);
    draw_text(r, y0 + 1, x0, buf, COL_OK_FG, BG_DEFAULT, 0, w);
}

static void draw_perio_inspector(TuiRenderer *r, int x0, int w, int y0, int h) {
    char b[4][64];
    snprintf(b[0], sizeof(b[0]), T(" sites recorded  %d"), g_pc.sites);
    snprintf(b[1], sizeof(b[1]), T(" deepest pocket  %d mm"), g_pc.max_ppd);
    snprintf(b[2], sizeof(b[2]), T(" sites 4 mm+     %d"), g_pc.sites_ge4);
    snprintf(b[3], sizeof(b[3]), T(" bleeding        %d%%"), g_pc.bop_pct);
    const char *const T[] = {
        b[0], b[1], b[2], b[3], "", " Keys",
        " arrows     move", " /          choose the patient",
        " 0-9        pocket depth, next",
        " +          10 mm and deeper", " [ ]        gingival margin",
        " b s        bleeding, pus", " m f        mobility, furcation",
        " x          tooth status", " backspace  clear depth", "",
        " GM + = recession", " CAL = PPD + GM", " . = not recorded", "",
        " Entries go to today's exam;", " earlier exams never change.",
    };
    for (int i = 0; i < (int)(sizeof(T) / sizeof(T[0])) && i < h; i++) {
        bool head = i == 5;
        draw_text(r, y0 + i, x0, T[i], head ? COL_TEXT_FG : COL_DIM_FG, BG_DEFAULT, head ? ATTR_BOLD : 0, w);
    }
}

static void draw_inspector(TuiApp *app, TuiRenderer *r, int x0, int w, int y0, int h) {
    if (app->active_view == VIEW_PERIO) {
        draw_perio_inspector(r, x0, w, y0, h);
        return;
    }
    if (app->active_view == VIEW_DIAGNOSIS) {
        draw_diag_inspector(app, r, x0, w, y0, h);
        return;
    }
    if (app->active_view == VIEW_CHAT) {
        draw_chat_inspector(r, x0, w, y0, h);
        return;
    }
    const Appointment *a = visit_sel(app);
    if (!a) {
        draw_text(r, y0, x0, " No visit chosen.", COL_DIM_FG, BG_DEFAULT, 0, w);
        return;
    }
    const int x = x0 + 1, tw = w - 2;
    int y = y0;
    char buf[160], t0[32], t1[16];
    y += draw_wrap(r, y, x, tw, 2, patient_name(a->patient_id), COL_TEXT_FG, ATTR_BOLD);
    fmt_time(a->start_utc, t0, sizeof(t0));
    fmt_time(a->end_utc, t1, sizeof(t1));
    snprintf(buf, sizeof(buf), T("%s-%s, room %u, %s"), t0, t1, a->operatory_id, a->procedure_code);
    draw_text(r, y++, x, buf, COL_DIM_FG, BG_DEFAULT, 0, tw);
    const char *dr = provider_name(a->provider_id);
    if (dr[0]) snprintf(buf, sizeof(buf), T("With %s"), dr);
    else snprintf(buf, sizeof(buf), T("Provider %u"), a->provider_id);
    draw_text(r, y++, x, buf, COL_DIM_FG, BG_DEFAULT, 0, tw);
    draw_text(r, y, x, visit_label(a->visit_state), visit_color(a->visit_state), BG_DEFAULT, ATTR_BOLD, tw);
    y = y + 2;

    #define HEAD(t) draw_text(r, y++, x, t, COL_DIM_FG, BG_DEFAULT, 0, tw)
    #define BODY(t, c) y = (y + draw_wrap(r, y, x, tw, 2, t, c, 0) + 1)
    const char *al = patient_allergies(a->patient_id);
    HEAD("Allergies");
    BODY(!al ? "Could not be read" : al[0] ? al : "None recorded: ask the patient",
         !al || al[0] ? COL_DANGER_FG : COL_WARN_FG);
    Coverage cov;
    HEAD("Insurance");
    if (fd_cov_get(g_data.store, a->patient_id, &cov) == FD_OK) {
        fmt_cents(cov.remaining_max_cents, t0, sizeof(t0));
        snprintf(buf, sizeof(buf), T("%s, %s, %s left"), cov.payer_name,
                 cov.active ? T("active") : T("INACTIVE"), t0);
        BODY(buf, cov.active ? COL_TEXT_FG : COL_DANGER_FG);
    } else {
        BODY("None on file", COL_WARN_FG);
    }
    const bool stop = a->preauth_required && !a->preauth_approved && !a->financial_waiver_signed;
    HEAD("Pre-authorization");
    BODY(!a->preauth_required ? "Not required" : a->preauth_approved ? "Approved"
         : a->financial_waiver_signed ? "Waiver signed" : "Pending: cannot be seated yet",
         stop ? COL_DANGER_FG : COL_OK_FG);
    if (y + 3 > y0 + h) return;
    HEAD("Next");
    BODY(stop ? "Chase the payer, or offer a waiver"
         : a->ins_state != INS_VERIFIED ? "Ask for a photo of the card, call in 2 days"
                                        : "Proceed as scheduled",
         stop || a->ins_state != INS_VERIFIED ? COL_WARN_FG : COL_OK_FG);
    #undef HEAD
    #undef BODY
}

static void draw_footer(TuiApp *app, TuiRenderer *r) {
    static const char *const KEYS[VIEW_COUNT] = {
        [VIEW_TODAY_BOARD] = "Enter\tnext step|A\tall actions|B\tbook|X\tstatus|R\tmove|"
            "/\tsearch|V\tinsurance|M\ttext|N\tnew patient|?\tkeys|Q\tquit",
        [VIEW_CALENDAR] = "Enter\tnext step|A\tall actions|B\tbook|X\tstatus|"
            "R\tmove|V\tinsurance|M\ttext|N\tnew patient|?\tkeys|Q\tquit",
        [VIEW_MORNING_EXCEPTIONS] = "Enter\topen|A\tall actions|B\tbook|L\tlists|"
            "F\tfind patient|C\tagent|?\tkeys|Q\tquit",
        [VIEW_REFERRALS] = "Enter\twhat happened|A\tall actions|I\tpatient|L\tlists|"
            "F\tfind patient|?\tkeys|Q\tquit",
        [VIEW_OUTBOX_WORKERS] = "Enter\tsend, done|A\tall actions|L\tlists|F\tfind patient|"
            "C\tagent|?\tkeys|Q\tquit",
        [VIEW_DIAGNOSIS] = "I\timage|Enter\tread X-ray|S\tbook or refer|A\tall actions|?\tkeys|Q\tquit",
        [VIEW_CHAT] = "I\twrite|^R\tspeak|/\tready tasks|F\tfolders|O\tsettings|T\tthoughts|"
            "↑↓\tscroll|A\tall actions|?\tkeys|Q\tquit",
        [VIEW_ASCII_COMPANION] = "I\ttalk|E\thow she looks|←→↑↓\tturn|Z X\tzoom|P\tcloth|space\tpause|"
            "R\treset|?\tkeys|Q\tquit",
        [VIEW_PERIO] = "0-9\tdepth|/\tpatient|[ ]\tmargin|B\tbleeding|X\tstatus|"
            "M F\tmobility, furcation|?\tkeys|Q\tquit",
        [VIEW_STOCK] = "+\tdelivery|-\tused|Enter\tchange|N\tnew|/\tsearch|"
            "A\tall actions|K\tuse per visit|?\tkeys|Q\tquit",
        [VIEW_SETTINGS] = "↑↓\tchoose|←→\tchange|Enter\topen|A\tall actions|?\tkeys|Q\tquit",
    };
    draw_keys(r, r->rows - 1, app->active_view == VIEW_CHAT && g_agent.state == FD_AGENT_CONFIRM
                  && !g_data.chat_edit ? "Y\taccept|N\tdeny|I\tsay what instead|↑↓\tscroll|?\tkeys|Q\tquit"
              : app->active_view == VIEW_CHAT && g_data.chat_edit
                  ? "Enter\tsend|^R\tspeak|/\tready tasks|↑↓\tscroll|Esc\tshortcuts, settings|F1-F11\ttabs"
              : app->active_view == VIEW_ASCII_COMPANION && g_custom
                  ? "↑↓\tchoose|←→\tchange|Enter\topen|Esc\tdone|?\tkeys|Q\tquit"
              : app->active_view == VIEW_CALENDAR && !g_data.cal_rooms
                  ? "Enter\topen|←→↑↓\tday|PgUp PgDn\tmonth|B\tbook|A\tall actions|?\tkeys|Q\tquit"
                  : KEYS[app->active_view]);
}

static void draw_toast(TuiApp *app, TuiRenderer *r) {
    if (!toast_on(app)) return;
    if (app->active_view == VIEW_CHAT && app->active_modal == MODAL_NONE) return; /* see there */
    int w = text_w(app->toast_msg) + 4;
    if (w > r->cols - 2) w = r->cols - 2;
    const int x = r->cols - w - 1, y = r->rows - 4;
    draw_panel(r, x, y, w, 3, "", NULL, COL_WARN_FG);
    draw_text(r, y + 1, x + 2, app->toast_msg, COL_TEXT_FG, BG_DEFAULT, ATTR_BOLD, w - 4);
}

static void draw_centered(TuiRenderer *r, int y, const char *s, uint32_t fg, unsigned attrs) {
    const int w = text_w(s);
    draw_text(r, y, w < r->cols ? (r->cols - w) / 2 : 0, s, fg, BG_DEFAULT, attrs, r->cols);
}
