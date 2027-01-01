/* What is done with X-rays, a patient's folder, visits, referrals and messages: menus and forms for it.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* --------------------- clinical engine actions ------------------------ */
static char g_engine_path[512];
static bool g_engine_found = false;

static void action_run_diagnosis(TuiApp *app) {
    if (!g_eng) g_eng = fd_clinical_engine_new();
    if (!g_eng) { toast(app, "engine alloc failed"); return; }
    if (fd_clinical_busy(g_eng)) {
        toast(app, "already reading an X-ray");
        return;
    }
    if (!g_data.img_path[0]) {
        g_data.img_edit = true;
        toast(app, "type an image path (.dcm / .raw), Enter runs");
        app->dirty = true;
        return;
    }
    if (!g_engine_found) {
        g_engine_found = fd_clinical_find_engine(g_engine_path, sizeof(g_engine_path)) == FD_OK;
    }
    if (!g_engine_found) {
        toast(app, "X-ray model file not found (see README)");
        return;
    }
    const Appointment *a = visit_sel(app); /* it belongs to the chosen visit */
    g_data.diag_patient = a ? a->patient_id : 0;
    fd_files_unquote(g_data.img_path);
    if (!fd_files_plain(g_data.img_path, g_data.diag_path, sizeof(g_data.diag_path)))
        snprintf(g_data.diag_path, sizeof(g_data.diag_path), "%s", g_data.img_path);
    FdStatus st = fd_clinical_start(g_eng, g_engine_path, g_data.diag_path, 0, 0, NULL);
    if (st == FD_OK) {
        g_data.diag_running = true;
        toast(app, "reading the X-ray...");
    } else {
        toast(app, "engine start failed");
    }
    app->dirty = true;
}

/* Drain the engine pipe every UI tick; finalize when the child exits. */
static void tui_poll_engine(TuiApp *app) {
    if (!g_eng || !fd_clinical_busy(g_eng)) return;
    FdDiagnosis d;
    if (!fd_clinical_poll(g_eng, &d)) return; /* still running */
    g_data.diag = d;
    g_data.diag_valid = true;
    g_data.diag_running = false;
    g_data.diag_sel = 0;
    if (d.engine_ok) {
        char msg[200];
        snprintf(msg, sizeof(msg), T("X-ray: %d findings, %s %.2f%s"), d.n_findings, d.modality, d.modality_p,
                 d.untrained_weights ? T(" (untrained)") : "");
        toast(app, msg);
        char detail[512], dir[1200], filed[256] = "";
        const char *base = g_data.diag_path + strlen(g_data.diag_path);
        while (base > g_data.diag_path && base[-1] != '/' && base[-1] != '\\') base--;
        const Patient *p = g_data.diag_patient ? patient_rec(g_data.diag_patient) : NULL;
        if (p && fd_store_file(g_data.store) && !strstr(g_data.diag_path, "patients/.open/") &&
            (!fd_files_dir(g_data.store, p, dir, sizeof(dir)) ||
             !fd_files_add(dir, "xrays", g_data.diag_path, filed, sizeof(filed)))) {
            filed[0] = '\0';
            toast(app, "The X-ray could not be copied to the patient's folder");
        }
        snprintf(detail, sizeof(detail),
                 "image=%.200s patient=%lld findings=%d modality=%s p=%.3f filed=%.200s",
                 base, (long long)g_data.diag_patient,
                 d.n_findings, d.modality, d.modality_p, filed[0] ? filed : "no");
        fd_audit_append(g_data.store, "DESK", "DIAGNOSIS", detail);
    } else {
        char msg[200];
        snprintf(msg, sizeof(msg), T("engine: %s"), d.error[0] != '\0' ? d.error : T("run failed"));
        toast(app, msg);
    }
    app->renderer.full_redraw = true;
    app->dirty = true;
}

/* ------------------------------ actions ------------------------------- */
static void tui_set_view(TuiApp *app, TuiView v);

/* Whom, which visit and which item an action is about: what is on screen. */
static const Appointment *visit_here(const TuiApp *app) {
    return on_visits(app) && !table_shown(app) ? visit_sel(app) : NULL;
}

static const FdStockItem *stock_here(const TuiApp *app) {
    return app->active_view == VIEW_STOCK && app->scroll_offset < g_data.stock_count
               ? &g_data.stock[app->scroll_offset] : NULL;
}

static fd_id_t patient_here(const TuiApp *app) {
    const Appointment *a = visit_here(app);
    if (table_shown(app)) return g_tab.list == T_CARD ? g_tab.patient : 0;
    if (app->active_view == VIEW_PERIO) return g_pc_pat;
    if (app->active_view == VIEW_DIAGNOSIS) return g_data.diag_patient;
    if (app->active_view == VIEW_REFERRALS && app->scroll_offset < g_data.ref_count)
        return g_data.refs[app->scroll_offset].patient_id;
    return a ? a->patient_id : 0;
}

static void pack_drop(void);

static void dialog_close(TuiApp *app) {
    fd_nuke_disarm(g_data.store); /* its digits go with their window */
    if (strcmp(g_form.op, "!import") == 0 || strcmp(g_form.op, "!packkey") == 0) pack_drop();
    fd_wipe(&g_form, sizeof(g_form)); /* it may have held a PIN */
    app->active_modal = g_under;
    g_under = MODAL_NONE;
    if (app->active_modal == MODAL_TABLE) table_load(app);
    app->dirty = true;
}

/* Shows a visit on the board, whatever day it is on. */
static void go_visit(TuiApp *app, fd_id_t id) {
    Appointment a;
    if (fd_appt_get(g_data.store, id, &a) != FD_OK) {
        toast(app, "that visit is no longer on file");
        return;
    }
    const fd_utc_t diff = fd_local_day(a.start_utc, 0) - fd_local_day(g_data.now_utc, 0);
    g_data.day_off = (int)((diff + (diff < 0 ? -43200 : 43200)) / 86400);
    app->selected_appt_id = id;
    if (!on_visits(app)) tui_set_view(app, VIEW_TODAY_BOARD);
    g_data.filter_on = false;
    tui_refresh(app);
}

/* ---- a patient's folder ---- */
static FdFile g_files[64];
static char   g_files_dir[1200];

/* The patient's page as a text that any program reads. */
static void files_summary(fd_id_t id) {
    static TuiTable page; /* a list may be open behind the menu */
    static char keep[sizeof(TuiTable)];
    char path[1300], sql[8192];
    if (fd_vault_on()) return;
    snprintf(path, sizeof(path), "%s/summary.txt", g_files_dir);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    memcpy(keep, &g_tab, sizeof(g_tab));
    g_tab.patient = id;
    card_head();
    fprintf(f, "%s\n%s\n%s\n%s\n\n", g_tab.title, g_tab.head[0], g_tab.head[1], g_tab.head[2]);
    memcpy(&g_tab, keep, sizeof(g_tab));
    snprintf(sql, sizeof(sql), "WITH me(p) AS (VALUES(%lld)) %s", (long long)id, CARD_SQL);
    if (fd_store_rows(g_data.store, sql, NULL, page.buf, sizeof(page.buf), &page.cut) == FD_OK) {
        char *line = strchr(page.buf, '\n'); /* after the headings: key, date, what, details, status */
        while (line && *++line) {
            char *end = line + strcspn(line, "\n"), *c[5];
            const bool more = *end != '\0';
            *end = '\0';
            c[0] = line;
            for (int i = 1; i < 5; i++) {
                c[i] = strchr(c[i - 1], '\x1f');
                if (c[i]) *c[i]++ = '\0';
                else c[i] = c[i - 1] + strlen(c[i - 1]);
            }
            fprintf(f, "%s  %s: %s%s%s%s\n", c[1], T(c[2]), c[3], c[4][0] ? " (" : "", T(c[4]),
                    c[4][0] ? ")" : "");
            line = more ? end : NULL;
        }
        if (page.cut) fputs("...\n", f);
    }
    fclose(f);
}

static void files_pick(TuiApp *app, int i) {
    char path[1500], b[200];
    if (i == -2) {
        const fd_id_t id = g_menu.id;
        form_open(app, "!file", "Add a file: X-ray, image or document", "file folder=xrays/images/documents");
        g_form.id = id;
        return;
    }
    snprintf(path, sizeof(path), "%s%s%s", g_files_dir, i < 0 ? "" : "/", i < 0 ? "" : g_files[i].name);
    const bool ok = fd_files_open(path);
    snprintf(b, sizeof(b), ok ? T("Opened: %.150s") : T("This computer has nothing to show it with: %.100s"),
             i < 0 ? text_tail(g_files_dir, 100) : g_files[i].name);
    toast(app, b);
}

static void files_menu(TuiApp *app, fd_id_t id) {
    const Patient *p = patient_rec(id);
    char b[300], day[24];
    if (!p || !fd_files_dir(g_data.store, p, g_files_dir, sizeof(g_files_dir))) {
        toast(app, "The patient's folder could not be made");
        return;
    }
    files_summary(id);
    fd_files_seal(g_files_dir); /* what somebody has put there */
    const int n = fd_files_list(g_files_dir, g_files, 64);
    menu_open(app, id, files_pick, "Files of %.80s", p->name);
    menu_add(-1, "Open the folder");
    menu_add(-2, "Add a file: X-ray, image or document");
    for (int i = 0; i < n; i++) {
        snprintf(b, sizeof(b), "%s  %.140s", fd_local_fmt(g_files[i].when, "%Y-%m-%d", day, sizeof(day)),
                 g_files[i].name);
        menu_add(i, b);
    }
}

static void card_open(TuiApp *app, fd_id_t id) {
    const Patient *p = patient_rec(id);
    char dir[1200];
    if (p) (void)fd_files_dir(g_data.store, p, dir, sizeof(dir)); /* each patient has one */
    /* Esc goes back to the same row of the same search */
    const int from = app->active_modal == MODAL_TABLE ? g_tab.list : -1;
    g_tab.from_sel = g_tab.sel;
    snprintf(g_tab.from_find, sizeof(g_tab.from_find), "%s", g_tab.find);
    table_open(app, T_CARD, id);
    g_tab.from = from;
}

/* ---- visits ---- */
static void visit_form(TuiApp *app, const Appointment *a, const char *at);

/* The visit a menu was opened for. The lists are read again meanwhile: when it has
 * moved to another day or is gone, another patient's is the chosen one by now. */
static const Appointment *visit_asked(TuiApp *app) {
    const Appointment *a = visit_sel(app);
    if (a && a->appt_id == g_menu.id) return a;
    toast(app, "This visit was just changed elsewhere, look again");
    return NULL;
}

static void preauth_pick(TuiApp *app, int id) {
    char js[120], res[256];
    if (id == 3) {
        const Appointment *a = visit_asked(app);
        if (a) visit_form(app, a, "date");
        return;
    }
    snprintf(js, sizeof(js), "{\"op\":\"set_preauth\",\"id\":%lld,\"%s\":1}",
             (long long)g_menu.id, id == 1 ? "waiver_signed" : "approved");
    toast(app, !fd_desk_act(g_data.store, js, res, sizeof(res)) ? res
               : id == 1 ? "Waiver signed. Enter seats the patient"
                         : "Approval recorded. Enter seats the patient");
    tui_refresh(app);
}

static void visit_to(TuiApp *app, int to) {
    const Appointment *a = visit_sel(app);
    if (!a) return;
    const fd_id_t id = a->appt_id;
    char msg[256];
    const FdStatus st = fd_visit_transition(g_data.store, id, a->row_version, (VisitState)to, "DESK");
    switch (st) {
        case FD_OK:
            snprintf(msg, sizeof(msg), "%.60s: %s", patient_name(a->patient_id), visit_label((VisitState)to));
            break;
        case FD_ERR_PREAUTH_REQUIRED:
            menu_open(app, id, preauth_pick, "Not approved yet: %.60s", patient_name(a->patient_id));
            menu_add(1, "Sign a financial waiver");
            menu_add(3, "Move the visit");
            menu_add(2, "The insurer has approved it");
            return;
        case FD_ERR_CHAIR_CONFLICT:
        case FD_ERR_PROVIDER_OVERLAP:
            snprintf(msg, sizeof(msg), "That time now belongs to another visit: R moves this one");
            break;
        case FD_ERR_STALE_VERSION:
            snprintf(msg, sizeof(msg), "This visit was just changed elsewhere, look again");
            break;
        default:
            snprintf(msg, sizeof(msg), T("Not possible from here (%s)"), T(fd_status_str(st)));
    }
    toast(app, msg);
    tui_refresh(app); /* last, so running low on stock is what stays on screen */
}

static void action_advance(TuiApp *app) {
    const Appointment *a = visit_sel(app);
    if (!a) return;
    if (a->visit_state < VISIT_COMPLETED) visit_to(app, (int)a->visit_state + 1);
    else toast(app, a->visit_state == VISIT_COMPLETED ? "This visit is completed"
                                                      : "X books this visit again");
}

static void status_pick(TuiApp *app, int to) { if (visit_asked(app)) visit_to(app, to); }

static void status_menu(TuiApp *app, const Appointment *a) {
    menu_open(app, a->appt_id, status_pick, "%.60s is %s. Change to",
              patient_name(a->patient_id), visit_label(a->visit_state));
    for (int s = 0; s < VISIT_STATE_COUNT; s++)
        if (fd_visit_can(a->visit_state, (VisitState)s))
            menu_add(s, s == VISIT_BOOKED ? "Booked again" : visit_label((VisitState)s));
}

static void ins_pick(TuiApp *app, int to) {
    char js[160], res[256] = "Insurance status saved";
    if (to < INS_STATE_COUNT) {
        const Appointment *a = visit_asked(app);
        if (!a) return;
        const FdStatus st = fd_ins_transition(g_data.store, a->appt_id, a->row_version,
                                              (InsuranceState)to, "DESK");
        if (st != FD_OK) snprintf(res, sizeof(res), T("Not changed (%s)"), T(fd_status_str(st)));
    } else {
        snprintf(js, sizeof(js), "{\"op\":\"queue_message\",\"id\":%lld,\"kind\":\"edi\","
                 "\"text\":\"Eligibility check\"}", (long long)g_menu.id);
        if (fd_desk_act(g_data.store, js, res, sizeof(res)))
            snprintf(res, sizeof(res), "On the list to check (Outbox)");
    }
    toast(app, res);
    tui_refresh(app);
}

static void ins_menu(TuiApp *app, const Appointment *a) {
    static const struct { InsuranceState to; const char *label; } L[] = {
        { INS_VERIFIED, "Verified with the insurer" },
        { INS_TENTATIVE_PENDING_CARD, "Card or details missing" },
        { INS_INACTIVE_OR_MAXED, "Inactive, or nothing left" },
        { INS_UNVERIFIED, "Not checked" } };
    menu_open(app, a->appt_id, ins_pick, "Insurance of %.60s: %s",
              patient_name(a->patient_id), ins_label(a->ins_state));
    for (size_t i = 0; i < sizeof(L) / sizeof(L[0]); i++)
        if (fd_ins_can(a->ins_state, L[i].to)) menu_add((int)L[i].to, L[i].label);
    menu_add(INS_STATE_COUNT, "Put on the list to check later");
}

static void message_form(TuiApp *app, const Appointment *a) {
    char when[64], title[200];
    snprintf(title, sizeof(title), T("Text message to %.60s"), patient_name(a->patient_id));
    form_open(app, "queue_message", title, "text");
    form_about(a->appt_id, NULL);
    form_fix("kind", "sms");
    form_set("text", T("Reminder: your dental visit is on %s."),
             fd_local_fmt(a->start_utc, T("%a %d %b at %H:%M"), when, sizeof(when)));
}

/* What was changed about a visit; at: where the cursor starts. */
static void visit_form(TuiApp *app, const Appointment *a, const char *at) {
    char title[200], b[24];
    snprintf(title, sizeof(title), T("Visit of %.70s"), patient_name(a->patient_id));
    form_open(app, "update_appointment", title,
              "date time operatory provider duration_min procedure est_dollars");
    form_about(a->appt_id, patient_name(a->patient_id));
    g_form.edit = true;
    form_set("date", "%s", fd_local_fmt(a->start_utc, "%Y-%m-%d", b, sizeof(b)));
    form_set("time", "%s", fd_local_fmt(a->start_utc, "%H:%M", b, sizeof(b)));
    form_set("operatory", "%u", a->operatory_id);
    form_set("provider", "%u", a->provider_id);
    form_set("duration_min", "%d", (int)((a->end_utc - a->start_utc) / 60));
    form_set("procedure", "%s", a->procedure_code);
    form_set("est_dollars", "%lld", (long long)(a->est_patient_cents / 100));
    form_at(at);
}

static void book_form(TuiApp *app, fd_id_t patient, const char *code) {
    char b[24];
    const fd_utc_t soon = (g_data.now_utc / 900 + 1) * 900;
    form_open(app, "add_appointment", "Book a visit",
              "patient_id date time operatory provider duration_min procedure est_dollars?");
    if (patient) form_set("patient_id", "%s #%lld", patient_name(patient), (long long)patient);
    form_set("date", "%s", fd_local_fmt((g_data.day_off > 0 ? g_data.day0 + 43200 : soon),
                                        "%Y-%m-%d", b, sizeof(b)));
    form_set("time", "%s", g_data.day_off > 0 ? "09:00" : fd_local_fmt(soon, "%H:%M", b, sizeof(b)));
    form_set("operatory", "1");
    form_set("provider", "%d", fd_default_provider(g_data.store));
    form_set("duration_min", "30");
    form_set("procedure", "%s", code && code[0] ? code : "D0120");
    if (patient) form_at("date");
}

/* ---- referrals, outbox ---- */
static void ref_pick(TuiApp *app, int to) {
    Referral rf;
    FdStatus st = fd_ref_get(g_data.store, g_menu.id, &rf);
    if (st == FD_OK) st = fd_referral_transition(g_data.store, rf.referral_id, rf.row_version,
                                                 (ReferralState)to, "DESK");
    toast(app, st == FD_OK ? "Referral updated" : fd_status_str(st));
    tui_refresh(app);
}

static void ref_menu(TuiApp *app, fd_id_t id) {
    static const char *const L[REF_STATE_COUNT] = { "Draft", "Sent to the specialist",
        "Patient contacted", "Specialist visit booked", "Report came back",
        "At risk: tell the referring dentist" };
    Referral rf;
    if (fd_ref_get(g_data.store, id, &rf) != FD_OK) return;
    menu_open(app, id, ref_pick, "%.40s, %.30s", patient_name(rf.patient_id), rf.specialty);
    for (int s = 0; s < REF_STATE_COUNT; s++)
        if (fd_referral_can(rf.state, (ReferralState)s)) menu_add(s, L[s]);
    if (g_menu.n == 0) {
        dialog_close(app);
        toast(app, "This referral is finished");
    }
}

/* What goes out goes on a thread of its own, one at a time, and only because
 * somebody has just pressed Enter on it: see fd_send.h. */
static struct {
    int        kind;            /* 1 insurance, 2 text message, as in the outbox */
    fd_id_t    job, appt, patient;
    char       to[20], text[256], res[300], name[128];
    FdSms      sms;
    FdIns      ins;
    FdAsk      ask;
    FdCover    cover;
    FdSent     how;
    atomic_int state;           /* 1 = under way, 2 = done, 3 = the answer waits to be shown */
} g_send;

static void *send_thread(void *arg) {
    (void)arg;
    g_send.how = g_send.kind == 2 ? fd_sms_send(&g_send.sms, g_send.to, g_send.text, g_send.res, sizeof(g_send.res))
                                  : fd_ins_ask(&g_send.ins, &g_send.ask, &g_send.cover, g_send.res, sizeof(g_send.res));
    memset(g_send.sms.key, 0, sizeof(g_send.sms.key));
    memset(g_send.ins.key, 0, sizeof(g_send.ins.key));
    atomic_store(&g_send.state, 2);
    live_wake();
    return NULL;
}

static const OutboxJob *job_of(fd_id_t id) {
    for (size_t i = 0; i < g_data.job_count; i++)
        if (g_data.jobs[i].job_id == id) return &g_data.jobs[i];
    return NULL;
}

static bool sms_ready(void) { FdSms s; const bool ok = fd_sms_load(g_data.store, &s); fd_wipe(s.key, sizeof(s.key)); return ok; }
static bool ins_ready(void) { FdIns i; const bool ok = fd_ins_load(g_data.store, &i); fd_wipe(i.key, sizeof(i.key)); return ok; }

/* How the insurer of a patient is called over there; typed once for each. */
static void payer_key(const char *payer, char out[100]) {
    snprintf(out, 100, "payer:%.90s", payer);
    for (char *p = out; *p; p++) *p = (char)tolower((unsigned char)*p);
}

static void act_op(TuiApp *app, const char *op, char on);

static void send_form(TuiApp *app, const OutboxJob *j) {
    Appointment a;
    Coverage c;
    char title[200], v[100];
    const Patient *p = fd_appt_get(g_data.store, j->appt_id, &a) == FD_OK ? patient_rec(a.patient_id) : NULL;
    if (!p) { toast(app, "That visit is no longer there"); return; }
    if (j->kind == 2) {
        snprintf(title, sizeof(title), T("Text message to %.60s"), p->name);
        form_open(app, "!text", title, "to text agreed=no/yes");
        form_set("to", "%s", p->phone);
        form_set("text", "%s", j->payload);
        form_yes("agreed", fd_text_ok(g_data.store, p->patient_id));
        form_at("text");
        if (j->attempts) snprintf(g_form.msg, sizeof(g_form.msg), "It was tried before and may have arrived: "
                                  "look at the service's own list first.");
    } else {
        FdAsk ask;
        if (fd_cov_get(g_data.store, p->patient_id, &c) != FD_OK || !c.member_id[0]) {
            toast(app, "Enter the policy with its member number first (A, Insurance policy)");
            return;
        }
        fd_ask_name(p->name, &ask);
        snprintf(title, sizeof(title), T("Ask %.40s about %.60s"), c.payer_name, p->name);
        form_open(app, "!check", title, "payer_id member_id given family dob?");
        payer_key(c.payer_name, v);
        form_fix("payer", c.payer_name);
        if (fd_setting_get(g_data.store, v, v, sizeof(v))) form_set("payer_id", "%s", v);
        form_set("member_id", "%s", c.member_id);
        form_set("given", "%s", ask.first);
        form_set("family", "%s", ask.last);
        form_set("dob", "%s", p->dob);
        snprintf(g_form.msg, sizeof(g_form.msg), "Only what stands here is sent, to the insurer and nobody else.");
    }
    g_form.id = j->job_id;
}

/* What the insurer said, to be looked at before it is saved. */
static void answer_form(TuiApp *app) {
    char title[200];
    const FdCover *c = &g_send.cover;
    snprintf(title, sizeof(title), T("The insurer about %.60s"), g_send.name);
    form_open(app, "!answer", title, "active=yes/no in_network=yes/no remaining_max_dollars? "
              "remaining_deductible_dollars? ref_code?");
    g_form.id = g_send.job;
    Coverage now;
    if (fd_cov_get(g_data.store, g_send.patient, &now) == FD_OK) {
        form_yes("in_network", now.in_network);
        form_money("remaining_max_dollars", c->left_max >= 0 ? c->left_max : now.remaining_max_cents);
        form_money("remaining_deductible_dollars", c->left_ded >= 0 ? c->left_ded : now.remaining_deductible_cents);
        form_set("ref_code", "%s", now.ref_code);
    }
    form_yes("active", c->active == 1);
    snprintf(g_form.msg, sizeof(g_form.msg), "%s%s", T(c->active == 1 ? "They say: active." : "They say: NOT active."),
             T(c->left_max < 0 || c->left_ded < 0 ? " Not every amount was in the answer: the old one stands there." : ""));
}

static void send_tick(TuiApp *app) {
    const int state = atomic_load(&g_send.state);
    char det[200], b[400], err[128], sb[400];
    if (state == 3 && app->active_modal == MODAL_NONE) {
        atomic_store(&g_send.state, 0);
        answer_form(app);
        return;
    }
    if (state != 2) return;
    FdStore *store = g_data.store;
    const bool text = g_send.kind == 2, sent = g_send.how == FD_SENT;
    /* no more than that in the log: a refusal may name the number */
    snprintf(det, sizeof(det), "job=%lld%s%.60s", (long long)g_send.job, sent && text ? " " : "", sent && text ? g_send.res : "");
    if (sent && text) {
        FdStatus st = fd_txn_begin(store);
        if (st == FD_OK) st = fd_txn_end(store, fd_outbox_complete(store, g_send.job, true), "DESK", "TEXT_SENT", "%s", det);
        snprintf(b, sizeof(b), "%s", st == FD_OK ? T("Handed over: the text message is on its way") : T(fd_status_str(st)));
    } else {
        (void)fd_audit_append(store, "DESK", !text ? sent ? "INSURER_ANSWERED" : "INSURER_NOT_REACHED"
                              : g_send.how == FD_MAYBE ? "TEXT_UNSURE" : "TEXT_NOT_SENT", det);
        /* only what may have gone out keeps its mark */
        const FdBind id = { "j", 'i', g_send.job, 0, NULL };
        if (!text || g_send.how != FD_MAYBE)
            (void)fd_store_exec(store, "UPDATE outbox_jobs SET attempts=0 WHERE job_id=:j", &id, 1, NULL, err, sizeof(err));
        if (text && fd_sms_stopped(g_send.res)) (void)fd_text_ok_set(store, g_send.patient, false);
        snprintf(b, sizeof(b), text && g_send.how == FD_MAYBE ? T("NOT SURE whether it was sent, look there before you try again: %.200s")
                               : text ? T("NOT SENT: %.200s") : T("The insurer gave no answer: %.200s"),
                 fd_say(g_send.res, sb, sizeof(sb)));
    }
    atomic_store(&g_send.state, sent && !text ? 3 : 0);
    if (!sent || text) toast(app, b);
    tui_refresh(app);
}

static bool send_start(void) {
    pthread_t t;
    /* first the mark, then the message: a power cut in between must not hide it */
    if (fd_outbox_complete(g_data.store, g_send.job, false) != FD_OK) return false;
    atomic_store(&g_send.state, 1);
    if (pthread_create(&t, NULL, send_thread, NULL) == 0) pthread_detach(t);
    else {
        g_send.how = FD_NOT_SENT;
        snprintf(g_send.res, sizeof(g_send.res), "out of memory");
        atomic_store(&g_send.state, 2);
    }
    return true;
}

static const char *form_val(const TuiForm *m, const char *key) {
    for (int i = 0; i < m->n; i++) if (strcmp(m->f[i].key, key) == 0) return m->f[i].val;
    return "";
}

/* !text and !check: false with why in res. */
static bool send_go(TuiForm *m, char *res, size_t cap) {
    FdStore *store = g_data.store;
    const OutboxJob *j = job_of(m->id);
    const Patient *p;
    Appointment a;
    char v[100];
    if (atomic_load(&g_send.state)) { snprintf(res, cap, "One is still under way: a moment, please"); return false; }
    if (fd_offline()) { snprintf(res, cap, FD_OFF_TEXT); return false; }
    if (!j || fd_appt_get(store, j->appt_id, &a) != FD_OK || !(p = patient_rec(a.patient_id))) {
        snprintf(res, cap, "That visit is no longer there");
        return false;
    }
    memset(&g_send, 0, sizeof(g_send));
    g_send.kind = j->kind;
    g_send.job = j->job_id;
    g_send.appt = a.appt_id;
    g_send.patient = a.patient_id;
    snprintf(g_send.name, sizeof(g_send.name), "%s", p->name);
    if (j->kind == 2) {
        const bool yes = strcmp(form_val(m, "agreed"), "yes") == 0;
        if (!fd_sms_load(store, &g_send.sms)) { snprintf(res, cap, "Set up the service first (A, Text messages)"); return false; }
        if (yes != fd_text_ok(store, a.patient_id) && fd_text_ok_set(store, a.patient_id, yes) != FD_OK) return false;
        if (!yes) { snprintf(res, cap, "Nobody gets text messages who has not agreed: ask the patient first"); return false; }
        if (!fd_phone(form_val(m, "to"), g_send.sms.cc, g_send.to)) {
            snprintf(res, cap, "That is no mobile number: write it with + and the country code");
            return false;
        }
        snprintf(g_send.text, sizeof(g_send.text), "%s", form_val(m, "text"));
        snprintf(res, cap, "The text message is being sent");
    } else {
        if (!fd_ins_load(store, &g_send.ins)) { snprintf(res, cap, "Set up the service first (A, Insurance checks)"); return false; }
        Coverage c;
        if (fd_cov_get(store, a.patient_id, &c) != FD_OK) return false;
        snprintf(g_send.ask.payer, sizeof(g_send.ask.payer), "%.63s", form_val(m, "payer_id"));
        snprintf(g_send.ask.member, sizeof(g_send.ask.member), "%.63s", form_val(m, "member_id"));
        snprintf(g_send.ask.first, sizeof(g_send.ask.first), "%.79s", form_val(m, "given"));
        snprintf(g_send.ask.last, sizeof(g_send.ask.last), "%.79s", form_val(m, "family"));
        snprintf(g_send.ask.dob, sizeof(g_send.ask.dob), "%.11s", form_val(m, "dob"));
        payer_key(c.payer_name, v);
        fd_setting_set(store, v, g_send.ask.payer);
        snprintf(res, cap, "The insurer is being asked");
    }
    if (send_start()) return true;
    snprintf(res, cap, "%s", fd_status_str(FD_ERR_STORAGE)); /* without the mark it could go out twice */
    return false;
}

/* The answer, once somebody has looked at it: policy, visit and list in one go. */
static bool answer_save(TuiForm *m, char *res, size_t cap) {
    FdStore *store = g_data.store;
    Coverage c;
    Appointment a;
    const bool active = strcmp(form_val(m, "active"), "yes") == 0;
    FdStatus st = fd_cov_get(store, g_send.patient, &c);
    if (st == FD_OK) {
        c.active = active;
        c.in_network = strcmp(form_val(m, "in_network"), "yes") == 0;
        c.remaining_max_cents = (fd_cents_t)llround(strtod(form_val(m, "remaining_max_dollars"), NULL) * 100);
        c.remaining_deductible_cents = (fd_cents_t)llround(strtod(form_val(m, "remaining_deductible_dollars"), NULL) * 100);
        snprintf(c.ref_code, sizeof(c.ref_code), "%.*s", (int)sizeof(c.ref_code) - 1, form_val(m, "ref_code"));
        c.last_verified_utc = (fd_utc_t)time(NULL);
        st = fd_coverage_update(store, &c, c.row_version, "DESK");
    }
    const InsuranceState to = active && c.remaining_max_cents > 0 ? INS_VERIFIED : INS_INACTIVE_OR_MAXED;
    if (st == FD_OK && fd_appt_get(store, g_send.appt, &a) == FD_OK && fd_ins_can(a.ins_state, to))
        st = fd_ins_transition(store, a.appt_id, a.row_version, to, "DESK");
    if (st == FD_OK) st = fd_outbox_complete(store, m->id, true);
    snprintf(res, cap, "%s", st == FD_OK ? "Insurance status saved" : fd_status_str(st));
    return st == FD_OK;
}

static void outbox_pick(TuiApp *app, int i) {
    const OutboxJob *j = job_of(g_menu.id);
    if (!j) return;
    if (i == 0) { send_form(app, j); return; }
    if (i == 3) { act_op(app, j->kind == 1 ? "!ins" : "!sms", 0); return; }
    form_open(app, i == 1 ? "!sent" : "!drop", i == 2 ? "Take it off the list?" : j->kind == 1 ? "Insurance checked?"
              : "Message sent?", "");
    g_form.id = j->job_id;
    snprintf(g_form.msg, sizeof(g_form.msg), "%s", i == 2 ? T("Nothing is sent or checked. The log keeps that it was taken off.")
             : j->kind == 1 ? T("Press Enter once you have checked it yourself, and it leaves the list.")
                            : T("Press Enter once you have sent it yourself, and it leaves the list."));
}

static void outbox_menu(TuiApp *app) {
    if (app->scroll_offset >= g_data.job_count) return;
    const OutboxJob *j = &g_data.jobs[app->scroll_offset];
    const bool ins = j->kind == 1, ready = ins ? ins_ready() : sms_ready();
    menu_open(app, j->job_id, outbox_pick, ins ? "Insurance check" : "Text message");
    if (ready) menu_add(0, ins ? "Ask the insurer now" : "Look at it and send it");
    menu_add(1, ins ? "I have checked it myself" : "I have sent it myself");
    menu_add(2, "Take it off the list");
    if (!ready) menu_add(3, ins ? "Connect a service that asks the insurers" : "Connect a service that sends text messages");
}
