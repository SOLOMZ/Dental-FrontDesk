/* One's own PIN again, the list of everything that can be done (A), language, colours, folders of the agent.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- what whoever finds this screen open must not do ---- */
static void say_wait(char *out, size_t cap) {
    const long long left = fd_staff_wait(g_data.store);
    snprintf(out, cap, T("Too many wrong tries: wait %lld s"), left ? left : 1);
}

/* One try: after that they have to sign in. */
static void denied(TuiApp *app) {
    lock_screen(app);
    snprintf(g_sign.msg, sizeof(g_sign.msg), "That was not your PIN: sign in again");
}

/* The fields of form_own: true if this is the person who is signed in, or, where nobody has a
 * sign-in yet, somebody who knows the password of the clinic. */
static bool own_ok(TuiApp *app, const TuiForm *m, char *res, size_t cap) {
    FdStore *s = g_data.store;
    if (fd_staff_count(s) == 0) {
        if (!fd_vault_on() || fd_vault_right(fd_store_file(s), form_val(m, "old"))) return true;
        snprintf(res, cap, "That is not the password");
        return false;
    }
    const FdPin r = fd_staff_sign(s, s->user, form_val(m, "own"), form_val(m, "digits"));
    if (r == FD_PIN_OK) return true;
    if (r == FD_PIN_WAIT) say_wait(res, cap);
    else if (r == FD_PIN_WRONG || fd_staff_wait(s)) denied(app);
    else snprintf(res, cap, "Wrong or used already: wait for the next six digits");
    return false;
}

/* What changes the whole file does not go together with these. */
static bool busy(char *res, size_t cap);

/* ---- the second step of a sign-in ---- */
static bool phone_must(void) { /* everybody here needs one, and this person has none yet */
    char v[8];
    return g_data.store->user[0] && fd_setting_get(g_data.store, "code_all", v, sizeof(v)) && strcmp(v, "yes") == 0 &&
           !fd_staff_second(g_data.store, g_data.store->user);
}

static void phone_form(TuiApp *app) {
    if (!g_data.store->user[0]) { toast(app, "Sign in with initials and a PIN first"); return; }
    if (fd_staff_second(g_data.store, g_data.store->user)) {
        form_own(app, "!nophone", "Sign in without the phone, or with another one", "");
        snprintf(g_form.msg, sizeof(g_form.msg), "Enter ends the second step for you. For another phone set it up "
                 "again afterwards.");
        return;
    }
    if (!fd_totp_key(g_data.store, g_phone_key)) return;
    form_own(app, "!phone", "Second step: your phone", "digits"); /* or a passer-by locks them out with another phone */
}

/* ---- the list of everything that can be done ---- */
/* on: what it needs. v the chosen visit, P a patient, I the chosen supply;
 * p, i the same but only as a start. An op with > opens something else. */
static const struct { const char *label, *op, *spec; char on; } ACT[] = {
    { "Book a visit", ">book", "", 0 },
    { "Move or change the visit", ">visit", "", 'v' },
    { "Visit status: arrived, no-show, cancel ...", ">status", "", 'v' },
    { "Insurance check of the visit", ">ins", "", 'v' },
    { "Pre-authorization of the visit", "set_preauth",
      "required=no/yes approved=no/yes waiver_signed=no/yes", 'v' },
    { "Text message about the visit", ">text", "", 'v' },
    { "New patient", "add_patient", "name phone? dob? allergies?", 0 },
    { "Change patient details", "update_patient", "name phone? dob? allergies?", 'P' },
    { "Insurance policy of a patient", "set_coverage",
      "payer member_id? group_id? plan_year? active=yes/no in_network=yes/no "
      "remaining_max_dollars? remaining_deductible_dollars? waiting_days? ref_code? verified=no/yes", 'P' },
    { "Treatment planned", "add_treatment",
      "patient_id code descr? tooth? surfaces? fee_dollars? phase?", 'p' },
    { "Clinical note", "add_note", "patient_id author body", 'p' },
    { "Charge, payment or adjustment", "post_ledger",
      "patient_id kind=payment/charge/insurance/adjustment amount_dollars memo?", 'p' },
    { "Insurance claim", "add_claim", "patient_id payer amount_dollars codes? note?", 'p' },
    { "Recall", "add_recall", "patient_id due_date kind?", 'p' },
    { "Referral", "add_referral", "patient_id specialty notes? urgent=no/yes", 'p' },
    { "Task", "add_task", "title due_date? patient_id?", 0 },
    { "New stock item", "set_stock", "item qty unit category? reorder_at? target? expires? "
      "supplier? cost_dollars?", 0 },
    { "Stock: a delivery", "receive_stock", "item qty expires?", 'i' },
    { "Stock: used or thrown away", "use_stock", "item qty", 'i' },
    { "Stock: change the item, count", "set_stock", "qty unit category? reorder_at? target? "
      "expires? supplier? cost_dollars?", 'I' },
    { "Stock: rename the item", "rename_stock", "new_name", 'I' },
    { "Stock: what a visit uses up", "set_kit", "code item qty", 'i' },
    { "Stock: remove from what a visit uses", "delete_kit", "code item", 'i' },
    { "Stock: delete the item", "delete_stock", "", 'I' },
    { "Delete the visit", "delete_appointment", "", 'v' },
    { "Files of the patient: X-rays, images, documents", ">files", "", 'P' },
    { "Delete a patient", "delete_patient", "", 'P' },
    { "Provider: add or rename", "set_provider",
      "provider_id name role=dentist/hygienist/assistant/specialist/desk", 0 },
    { "Lists: patients, tasks, recalls, claims, money ...", ">lists", "", 0 },
    { "Ready-made tasks for the agent", ">task", "", 0 },
    { "Automated tasks: the agent works at a set time", ">auto", "", 0 },
    { "Folders and files the agent may use", ">folders", "", 0 },
    { "Sign-in: add a person or reset a PIN", "!staff", "initials pin pin2", 0 },
    { "Sign-in: remove a person", "!unstaff", "initials", 0 },
    { "Sign-in: a second step with your phone", ">phone", "", 0 },
    { "Text messages: the service that sends them", "!sms", "sms_sid? sms_key? sms_from? sms_cc sms_url?", 0 },
    { "Insurance checks: the service that asks", "!ins", "ins_kind=off/USA/FHIR npi? ins_key? ins_url?", 0 },
    { "Rooms, lock, second backup, phone for all", "!settings", "rooms lock_min copy_to? code_all=no/yes", 0 },
    { "Language / اللغة", ">lang", "", 0 },
    { "The agent: model, approval, thinking", ">agent", "", 0 },
    { "Back up now", ">backup", "", 0 },
    { "Packed copy to take along: small, encrypted", "!pack", "pack_to pack_key? pack_key2?", 0 },
    { "Bring in a packed copy", "!unpack", "file open_key", 0 },
    { "Check that the audit log is intact", ">audit", "", 0 },
    { "Disconnect: nothing leaves this computer; or connect again", ">net", "", 0 },
    { "Encryption: a password for the patients' data on this disk", ">vault", "", 0 },
    { "Lock now", ">lock", "", 0 },
};
enum { ACT_COUNT = sizeof(ACT) / sizeof(ACT[0]) };

static void list_pick(TuiApp *app, int list) { table_open(app, list, 0); }

/* What comes before the clinic's data is shown, once the language is known. */
static void first_steps(TuiApp *app) {
    char v[24];
    g_first = false;
    if (app->staff != 0) { lock_screen(app); return; }
    if (fd_setting_get(g_data.store, "nopin", v, sizeof(v))) return;
    act_op(app, "!staff", 0); /* offered once: without it anyone can look */
    snprintf(g_form.msg, sizeof(g_form.msg), "Welcome. Your initials and a PIN keep "
             "patient data from passers-by. Esc skips this; A sets it up later.");
}

/* ---- the language ---- */
/* False when nobody has chosen one yet. FD_LANG=ar or en goes before what was
 * chosen, for a look at the other one. */
static bool lang_load(FdStore *store) {
    char v[24] = "";
    const char *env = getenv("FD_LANG");
    const bool set = fd_setting_get(store, "lang", v, sizeof(v));
    fd_arabic = strcmp(env && *env ? env : v, "ar") == 0;
    g_term_bidi = fd_setting_get(store, "term_bidi", v, sizeof(v)) && v[0] == '1' && !fd_console();
    return set || (env && *env);
}

static void order_pick(TuiApp *app, int backwards) {
    g_term_bidi = backwards ? !g_term_bidi : g_term_bidi;
    fd_setting_set(g_data.store, "term_bidi", g_term_bidi ? "1" : "0");
    app->renderer.full_redraw = true;
    if (g_first) first_steps(app);
}

/* The agent is told with its next request; what was said so far stays. */
static void lang_set(TuiApp *app, bool arabic, bool ask) {
    char v[8];
    fd_arabic = arabic;
    fd_setting_set(g_data.store, "lang", arabic ? "ar" : "en");
    app->renderer.full_redraw = true;
    if (app->active_modal == MODAL_MENU && !g_first) dialog_close(app);
    if (app->active_modal != MODAL_NONE) return; /* it goes on in the other language */
    if (arabic && !fd_console() && (ask || !fd_setting_get(g_data.store, "term_bidi", v, sizeof(v)))) {
        /* most draw letter by letter, some order the line again */
        menu_open(app, 0, order_pick, "هل تقرأ هذا السطر صحيحًا؟ / Does this read well?");
        menu_add(0, "نعم / Yes");
        menu_add(1, "لا، إنه معكوس / No, it is backwards");
    } else if (g_first) first_steps(app);
}

static void lang_pick(TuiApp *app, int arabic) { lang_set(app, arabic != 0, true); }

/* ---- the colours ---- */
static double light(uint32_t c) { /* relative luminance, as WCAG has it */
    static const double K[3] = { 0.0722, 0.7152, 0.2126 };
    double s = 0.05;
    for (int i = 0; i < 3; i++) {
        const double v = (c >> 8 * i & 255) / 255.0;
        s += K[i] * (v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4));
    }
    return s;
}

/* Can all kinds of text be read on all grounds? Else nobody could find the way back. */
static bool pal_ok(const uint32_t *c) {
    for (int t = C_TEXT; t <= C_OK; t++)
        for (int g = C_BG; g <= C_SEL; g++) {
            const double a = light(c[t]), b = light(c[g]);
            if ((a > b ? a / b : b / a) < 4.5) return false;
        }
    return true;
}

static bool hex6(const char *s, uint32_t *c) {
    *c = (uint32_t)strtoul(s, NULL, 16);
    return strspn(s, "0123456789abcdefABCDEF") == 6;
}

/* Which of the presets it is; PRESETS = somebody's own. */
static int pal_which(int b) {
    int k = 0;
    while (k < PRESETS && memcmp(g_pal[b].now, g_pal[b].set[k], (size_t)g_pal[b].n * 4) != 0) k++;
    if (k == PRESETS) memcpy(g_pal[b].set[k], g_pal[b].now, sizeof(g_pal[b].now)), g_pal[b].own = true;
    return k;
}

static void pal_load(FdStore *store, int b) {
    char v[120] = "";
    uint32_t c[C_COUNT] = { 0 };
    const int n = g_pal[b].n;
    bool ok = fd_setting_get(store, g_pal[b].key, v, sizeof(v)) && strlen(v) == (size_t)n * 7 - 1;
    for (int i = 0; ok && i < n; i++) ok = hex6(v + i * 7, &c[i]) && (i == n - 1 || v[i * 7 + 6] == ' ');
    memcpy(g_pal[b].now, ok && (b || pal_ok(c)) ? c : g_pal[b].set[0], sizeof(c));
    (void)pal_which(b);
}

static void pal_save(TuiApp *app, int b) {
    char v[120];
    size_t n = 0;
    for (int i = 0; i < g_pal[b].n; i++) fd_chat_sbadd(v, sizeof(v), &n, "%s%06X", i ? " " : "", (unsigned)g_pal[b].now[i]);
    (void)pal_which(b);
    fd_setting_set(g_data.store, g_pal[b].key, v);
    app->renderer.full_redraw = true;
}

/* False, and nothing changed: that could not be read. i: palette * 16 + colour. */
static bool pal_set(TuiApp *app, int i, uint32_t c) {
    uint32_t *const at = &g_pal[i / 16].now[i % 16], was = *at;
    *at = c;
    if (i < 16 && !pal_ok(g_pal[0].now)) { *at = was; return false; }
    pal_save(app, i / 16);
    return true;
}

static void look_load(FdStore *store) {
    char v[8];
    pal_load(store, 0);
    pal_load(store, 1);
    if (!fd_setting_get(store, "buddy_name", g_buddy_name, sizeof(g_buddy_name))) g_buddy_name[0] = '\0';
    g_buddy_chat = !fd_setting_get(store, "buddy_chat", v, sizeof(v)) || strcmp(v, "no") != 0;
    g_buddy_moves = !fd_setting_get(store, "buddy_moves", v, sizeof(v)) || strcmp(v, "no") != 0;
}

static void lang_menu(TuiApp *app) {
    menu_open(app, 0, lang_pick, "Language / اللغة");
    menu_add(0, "English");
    menu_add(1, "العربية");
    g_menu.sel = fd_arabic;
}

/* ---- what of this computer the agent may use: see fd_work.h ---- */
static void folder_set(TuiApp *app, int how) { /* 0 read, 1 save too, 2 close */
    FdPlace *p = &g_agent.cfg.place[g_menu.id];
    char b[200];
    if (g_chat_busy) { toast(app, "agent is still working"); return; } /* it reads them */
    if (how == 2) p->path[0] = '\0';
    else p->save = how;
    fd_agent_places_save(g_data.store, &g_agent.cfg);
    if (how < 2) snprintf(b, sizeof(b), how ? T("It may read and change: %.100s") : T("It may only read: %.100s"),
                          text_tail(p->path, 100));
    toast(app, how == 2 ? "Closed to the agent" : b);
}

static void folder_pick(TuiApp *app, int i) {
    char dir[1200];
    if (i == -1) {
        form_open(app, "!folder", "Open a folder or file to the agent", "path may_change=yes/no");
    } else if (i == -2) {
        toast(app, fd_agent_own(g_data.store, dir, sizeof(dir)) && fd_files_open(dir)
                   ? "Opened: the file how-to.txt there explains it" : "The folder could not be opened");
    } else {
        menu_open(app, i, folder_set, "%s", text_tail(g_agent.cfg.place[i].path, 56));
        menu_add(1, "It may read and change files there");
        menu_add(0, "It may only read there");
        menu_add(2, "Close it to the agent");
        g_menu.sel = g_agent.cfg.place[i].save ? 0 : 1;
    }
}

static void folders_menu(TuiApp *app) {
    char b[120];
    int n = 0;
    menu_open(app, 0, folder_pick, "Folders and files the agent may use");
    for (int i = 0; i < FD_PLACES; i++) {
        const FdPlace *p = &g_agent.cfg.place[i];
        if (!p->path[0]) continue;
        n++;
        snprintf(b, sizeof(b), p->save ? "%s" : T("%s (only to read)"), text_tail(p->path, 40));
        menu_add(i, b);
    }
    if (n < FD_PLACES) menu_add(-1, "Open a folder or file to the agent");
    if (fd_store_file(g_data.store)) menu_add(-2, "Your own tasks and rules for the agent");
}

static void task_pick(TuiApp *app, int i) {
    tui_set_view(app, VIEW_CHAT);
    chat_submit(app, fd_agent_routine(g_data.store, (size_t)i, NULL));
}

static void task_menu(TuiApp *app) {
    const char *d;
    menu_open(app, 0, task_pick, "Ready-made tasks for the agent");
    for (int i = 0; fd_agent_routine(g_data.store, (size_t)i, &d); i++) menu_add(i, d);
}

static void lists_menu(TuiApp *app) {
    menu_open(app, 0, list_pick, "Lists");
    for (int i = 0; i < L_COUNT; i++) menu_add(i, LISTS[i].title);
}

static void vault_menu(TuiApp *app);
static void auto_menu(TuiApp *app);
static void copy_start(bool say);

/* What the open form of an action begins with: the values there are, and what to know first. */
static bool act_fill(const char *op, char on, const Appointment *a, fd_id_t pid, const FdStockItem *s, const char *who) {
    char v[256];
    if (strcmp(op, "delete_appointment") == 0) {
        form_about(a->appt_id, who);
        snprintf(g_form.msg, sizeof(g_form.msg), "This removes the visit for good. To "
                 "cancel it, use X instead. Remove it?");
    } else if (strcmp(op, "delete_patient") == 0) {
        form_about(pid, who);
        snprintf(g_form.msg, sizeof(g_form.msg), "This removes the patient for good, with "
                 "all visits, insurance, referrals, recalls and tasks. It is refused while there are "
                 "bills, notes, treatments or charts. Remove the patient?");
    } else if (strcmp(op, "delete_stock") == 0) {
        snprintf(g_form.msg, sizeof(g_form.msg), "This removes the item and its history for "
                 "good. Remove it?");
    } else if (strcmp(op, "update_patient") == 0) {
        const Patient *p = patient_rec(pid);
        if (!p) return false;
        g_form.edit = true;
        form_about(pid, p->name);
        form_set("name", "%s", p->name);
        form_set("phone", "%s", p->phone);
        form_set("dob", "%s", p->dob);
        form_set("allergies", "%s", p->allergies);
    } else if (strcmp(op, "set_preauth") == 0) {
        g_form.edit = true;
        form_about(a->appt_id, NULL);
        form_yes("required", a->preauth_required);
        form_yes("approved", a->preauth_approved);
        form_yes("waiver_signed", a->financial_waiver_signed);
    } else if (strcmp(op, "set_coverage") == 0) {
        Coverage c;
        size_t n = 0;
        fd_chat_sbadd(g_form.fixed, sizeof(g_form.fixed), &n, ",\"patient_id\":%lld", (long long)pid);
        if (fd_cov_get(g_data.store, pid, &c) == FD_OK) {
            g_form.edit = true;
            form_set("payer", "%s", c.payer_name);
            form_set("member_id", "%s", c.member_id);
            form_set("group_id", "%s", c.group_id);
            if (c.plan_year) form_set("plan_year", "%d", c.plan_year);
            form_yes("active", c.active);
            form_yes("in_network", c.in_network);
            form_money("remaining_max_dollars", c.remaining_max_cents);
            form_money("remaining_deductible_dollars", c.remaining_deductible_cents);
            form_set("waiting_days", "%d", c.waiting_period_days);
            form_set("ref_code", "%s", c.ref_code);
        }
    } else if (strcmp(op, "set_stock") == 0 && s && on == 'I') {
        g_form.edit = true;
        form_set("qty", "%lld", (long long)s->qty);
        form_set("unit", "%s", s->unit);
        form_set("category", "%s", s->category);
        form_set("reorder_at", "%lld", (long long)s->reorder_at);
        form_set("target", "%lld", (long long)s->target);
        form_set("expires", "%s", s->expires);
        form_set("supplier", "%s", s->supplier);
        form_money("cost_dollars", s->cost_cents);
    } else if (strcmp(op, "!pack") == 0) {
        if (fd_setting_get(g_data.store, "copy_to", v, sizeof(v))) form_set("pack_to", "%s", v); /* most likely another disk */
    } else if (strcmp(op, "!settings") == 0) {
        form_set("rooms", "%d", fd_room_count(g_data.store));
        form_set("lock_min", "%lld", (long long)(g_data.lock_ms / 60000));
        if (fd_setting_get(g_data.store, "copy_to", v, sizeof(v))) form_set("copy_to", "%s", v);
        if (fd_setting_get(g_data.store, "code_all", v, sizeof(v))) form_set("code_all", "%s", v);
    } else if (strcmp(op, "!sms") == 0 || strcmp(op, "!ins") == 0) {
        for (int k = 0; k < g_form.n; k++)
            if (fd_setting_get(g_data.store, g_form.f[k].key, v, sizeof(v)) && v[0]) form_set(g_form.f[k].key, "%s", v);
        memset(v, 0, sizeof(v));
        snprintf(g_form.msg, sizeof(g_form.msg), op[1] == 's'
                 ? "Before patients' names go there, sign the privacy agreement (in the USA: a BAA) with them."
                 : "They get name, birth date and member number. Sign their privacy agreement (in the USA: a BAA) first.");
    }
    return true;
}

static void act_run(TuiApp *app, int i) {
    const char *op = ACT[i].op;
    const Appointment *a = visit_here(app);
    const FdStockItem *s = stock_here(app);
    const fd_id_t pid = patient_here(app);
    char b[160];
    if (ACT[i].on == 'v' && !a) { toast(app, "Choose a visit on the board first"); return; }
    if (ACT[i].on == 'I' && !s) { toast(app, "Choose the item on the Stock tab first"); return; }
    if (ACT[i].on == 'P' && !pid) {
        table_open(app, L_PATIENTS, 0);
        toast(app, "Open the patient first, then press A again");
        return;
    }
    if (strcmp(op, ">book") == 0) { book_form(app, a ? 0 : pid, NULL); return; } /* on the board mostly for a caller */
    if (strcmp(op, ">visit") == 0) { visit_form(app, a, "date"); return; }
    if (strcmp(op, ">status") == 0) { status_menu(app, a); return; }
    if (strcmp(op, ">ins") == 0) { ins_menu(app, a); return; }
    if (strcmp(op, ">text") == 0) { message_form(app, a); return; }
    if (strcmp(op, ">files") == 0) { files_menu(app, pid); return; }
    static const struct { const char *op; void (*open)(TuiApp *app); } OPEN[] = {
        { ">lists", lists_menu }, { ">task", task_menu }, { ">folders", folders_menu }, { ">lock", lock_screen },
        { ">phone", phone_form }, { ">net", net_switch }, { ">vault", vault_menu }, { ">lang", lang_menu },
        { ">agent", chat_config_open }, { ">auto", auto_menu } };
    for (size_t k = 0; k < sizeof(OPEN) / sizeof(OPEN[0]); k++)
        if (strcmp(op, OPEN[k].op) == 0) { OPEN[k].open(app); return; }
    if (strcmp(op, ">backup") == 0) {
        char where[1024] = "";
        const bool ok = fd_store_daily_backup(g_data.store, true, where, sizeof(where)) == FD_OK;
        snprintf(b, sizeof(b), ok ? T("Saved: %.140s") : T("NOT SAVED: %.140s"), where);
        toast(app, b);
        if (ok) copy_start(true);
        return;
    }
    if (strcmp(op, ">audit") == 0) {
        bool ok = false;
        const FdStatus st = fd_audit_verify_chain(g_data.store, &ok);
        toast(app, st != FD_OK ? "The audit log could not be read" : ok
                   ? "The audit log is intact" : "THE AUDIT LOG HAS BEEN ALTERED");
        return;
    }
    const char *who = ACT[i].on == 'v' ? patient_name(a->patient_id)
                      : ACT[i].on == 'P' ? patient_name(pid) : ACT[i].on == 'I' ? s->item : "";
    snprintf(b, sizeof(b), "%.90s%s%.60s", T(ACT[i].label), who[0] ? ": " : "", who);
    static const char OWN[] = "!staff !unstaff !pack !settings !sms !ins ";
    if (op[0] == '!' && strstr(OWN, op)) form_own(app, op, ACT[i].label, ACT[i].spec);
    else form_open(app, op, who[0] ? b : ACT[i].label, ACT[i].spec);
    if (ACT[i].on == 'p' && pid)
        form_set("patient_id", "%s #%lld", patient_name(pid), (long long)pid);
    if (ACT[i].on == 'i' && s) form_set("item", "%s", s->item);
    if (ACT[i].on == 'I') form_fix("item", s->item);
    if (!act_fill(op, ACT[i].on, a, pid, s, who)) { dialog_close(app); return; }
    form_set("author", "%s", g_data.store->user);
    form_at(s && ACT[i].on == 'i' ? "qty" : pid && ACT[i].on == 'p' && g_form.n > 1 ? g_form.f[1].key : "");
}

/* The entry for an operation, for the single-key shortcuts. */
static void act_op(TuiApp *app, const char *op, char on) {
    for (int i = 0; i < ACT_COUNT; i++)
        if (strcmp(ACT[i].op, op) == 0 && ACT[i].on == on) { act_run(app, i); return; }
}

static void acts_menu(TuiApp *app) {
    const bool visit = visit_here(app), stock = stock_here(app), who = patient_here(app);
    menu_open(app, 0, act_run, "What would you like to do?");
    for (int pass = 0; pass < 2; pass++) /* what fits the screen comes first */
        for (int i = 0; i < ACT_COUNT; i++) {
            const char on = ACT[i].on;
            const bool fits = (visit && on == 'v') || (who && (on == 'P' || on == 'p')) ||
                              (stock && (on == 'I' || on == 'i'));
            if (fits == (pass == 0)) menu_add(i, ACT[i].label);
        }
}
