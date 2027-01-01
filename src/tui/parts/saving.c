/* What happens when a form is saved.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- saving a form ---- */
/* Operations that are the program's own, not the clinic's. */
static bool form_local(TuiApp *app, TuiForm *m, char *res, size_t cap) {
    static const char VAULT[] = "!encrypt !password !code !decrypt !written";
    if (strstr(VAULT, m->op)) return vault_form(app, m, res, cap);
    if (strcmp(m->op, "!text") == 0 || strcmp(m->op, "!check") == 0) return res[0] = '\0', send_go(m, res, cap);
    if (strcmp(m->op, "!answer") == 0) return answer_save(m, res, cap);
    if (strcmp(m->op, "!auto") == 0) return auto_save(m, res, cap);
    if (strcmp(m->op, "!nuke") == 0) return nuke_go(app, m, res, cap);
    if (strcmp(m->op, "!backup") == 0) return backup_go(app, m, res, cap);
    if (strcmp(m->op, "!pack") == 0 || strcmp(m->op, "!packkey") == 0 || strcmp(m->op, "!unpack") == 0 ||
        strcmp(m->op, "!import") == 0) return pack_form(app, m, res, cap);
    FdStore *store = g_data.store;
    const char *v[3] = { "", "", "" };
    char who[8] = "";
    for (int i = 0; i < 3 && i < m->n; i++) v[i] = m->f[i].val;
    for (size_t i = 0; v[0][i] && i < sizeof(who) - 1; i++)
        who[i] = (char)toupper((unsigned char)v[0][i]);
    FdStatus st = FD_ERR_ARG;
    res[0] = '\0';
    if (strcmp(m->op, "!staff") == 0) {
        if (strcmp(v[1], v[2]) != 0) {
            snprintf(res, cap, "The two PINs are not the same");
            return false;
        }
        if (!own_ok(app, m, res, cap)) return false; /* a new PIN for somebody else is a way in */
        st = strlen(v[0]) > 4 ? FD_ERR_ARG : fd_staff_set(store, who, v[1], res, cap);
        if (st == FD_ERR_ARG && !res[0]) snprintf(res, cap, "Initials are 2 to 4 letters");
        if (st == FD_OK && !store->user[0]) snprintf(store->user, sizeof(store->user), "%s", who);
        if (st == FD_OK) snprintf(res, cap, "%s can sign in now", who);
        g_must = true; /* a new PIN takes the phone off */
    } else if (strcmp(m->op, "!unstaff") == 0) {
        if (!own_ok(app, m, res, cap)) return false;
        st = fd_staff_remove(store, who, res, cap);
        if (st == FD_ERR_NOT_FOUND)
            snprintf(res, cap, "Nobody has those initials, or it is the last sign-in");
        if (st == FD_OK) snprintf(res, cap, "%s can no longer sign in", who);
    } else if (strcmp(m->op, "!settings") == 0) {
        const long rooms = atol(v[0]), lock = atol(v[1]);
        if (rooms < 1 || rooms > 8 || lock < 1 || lock > 60) {
            snprintf(res, cap, "1 to 8 rooms, 1 to 60 minutes");
            return false;
        }
        struct stat to, here;
        const char *file = fd_store_file(store);
        fd_files_unquote(m->f[2].val);
        if (v[2][0] && (stat(v[2], &to) != 0 || !S_ISDIR(to.st_mode))) {
            snprintf(res, cap, "There is no such folder for the second copy");
            return false;
        }
        if (!own_ok(app, m, res, cap)) return false; /* a copy on somebody's own stick */
        fd_setting_set(store, "rooms", v[0]);
        fd_setting_set(store, "lock_min", v[1]);
        fd_setting_set(store, "copy_to", v[2]);
        fd_setting_set(store, "code_all", form_val(m, "code_all"));
        g_must = true;
        g_data.lock_ms = lock * 60000;
        st = fd_audit_append(store, "DESK", "SETTINGS", strcmp(form_val(m, "code_all"), "yes") == 0
                             ? "rooms, lock_min, copy_to, phone for everyone" : "rooms, lock_min, copy_to");
        snprintf(res, cap, !v[2][0] ? "Saved" : file && stat(file, &here) == 0 && here.st_dev == to.st_dev
                     ? "Saved, but that folder is on the same disk as the clinic"
                 : fd_vault_on() ? "Saved. The second copy is made now"
                                 : "Saved. Whoever finds that disk can read it: the clinic is not encrypted");
        copy_start(true);
    } else if (strcmp(m->op, "!folder") == 0) {
        if (g_chat_busy) {
            snprintf(res, cap, "agent is still working");
            return false;
        }
        const FdPlace *p = fd_work_add(g_agent.cfg.place, v[0], strcmp(v[1], "yes") == 0, res, cap);
        if (!p) return false;
        fd_agent_places_save(store, &g_agent.cfg);
        st = fd_audit_append(store, "DESK", "FOLDER_OPEN", p->path);
        snprintf(res, cap, "Open to the agent from now on");
    } else if (strcmp(m->op, "!file") == 0) {
        char name[256], det[340];
        if (!fd_files_add(g_files_dir, v[1], v[0], name, sizeof(name))) {
            snprintf(res, cap, "There is no such file, or it could not be copied");
            return false;
        }
        snprintf(det, sizeof(det), "patient=%lld file=%s", (long long)m->id, name);
        st = fd_audit_append(store, "DESK", "FILE_ADD", det);
        snprintf(res, cap, "Copied to the patient's folder");
    } else if (strcmp(m->op, "!phone") == 0 || strcmp(m->op, "!nophone") == 0) {
        const bool on = m->op[1] == 'p';
        if (!own_ok(app, m, res, cap)) return false; /* the digits alone could be tried one after the other */
        st = fd_staff_phone(store, store->user, on ? g_phone_key : "", v[0], res, cap);
        if (st == FD_OK) memset(g_phone_key, 0, sizeof(g_phone_key));
        if (st == FD_OK) snprintf(res, cap, on ? "From now on your PIN and your phone open FrontDesk" : "Your PIN alone is enough again");
    } else if (strcmp(m->op, "!color") == 0) {
        uint32_t c;
        if (!hex6(v[0] + (v[0][0] == '#'), &c)) snprintf(res, cap, "Six digits 0-9 A-F, like 1E90FF");
        else if (!pal_set(app, (int)m->id, c)) snprintf(res, cap, "Too little contrast: text could not be read any more");
        else st = FD_OK, snprintf(res, cap, "Saved");
    } else if (strcmp(m->op, "!name") == 0) {
        if (strlen(v[0]) >= sizeof(g_buddy_name)) { snprintf(res, cap, "That text is too long"); return false; }
        snprintf(g_buddy_name, sizeof(g_buddy_name), "%s", v[0]);
        fd_setting_set(store, "buddy_name", v[0]);
        st = FD_OK;
        snprintf(res, cap, "Saved");
    } else if (strcmp(m->op, "!sms") == 0 || strcmp(m->op, "!ins") == 0) {
        const char *url = form_val(m, "sms_url")[0] ? form_val(m, "sms_url") : form_val(m, "ins_url");
        const char *kind = form_val(m, "ins_kind"), *npi = form_val(m, "npi");
        if (url[0] && strncmp(url, "https://", 8) != 0 && !fd_url_here(url)) {
            snprintf(res, cap, "The address must begin with https://");
            return false;
        }
        if (strcmp(kind, "USA") == 0 && !fd_npi_ok(npi)) { snprintf(res, cap, "That is no NPI: its last digit does not fit"); return false; }
        if (strcmp(kind, "FHIR") == 0 && (!url[0] || !npi[0])) { snprintf(res, cap, "FHIR needs the clinic's number and the address"); return false; }
        if (!own_ok(app, m, res, cap)) return false; /* the key and the patients would go to a passer-by's address */
        for (int i = 0; i < m->n; i++)
            if (strncmp(m->f[i].key, "sms_", 4) == 0 || strncmp(m->f[i].key, "ins_", 4) == 0 || strcmp(m->f[i].key, "npi") == 0)
                fd_setting_set(store, m->f[i].key, m->f[i].val); /* not the PIN */
        st = fd_audit_append(store, "DESK", "SETTINGS", m->op[1] == 's' ? "text messages" : "insurance checks");
        snprintf(res, cap, "Saved");
    } else if (strcmp(m->op, "!sent") == 0 || strcmp(m->op, "!drop") == 0) {
        st = fd_txn_begin(store);
        if (st == FD_OK) st = fd_txn_end(store, fd_outbox_complete(store, m->id, true), "DESK",
                                         m->op[1] == 's' ? "OUTBOX_DONE" : "OUTBOX_DROPPED", "job=%lld", (long long)m->id);
        snprintf(res, cap, m->op[1] == 's' ? "Marked as done" : "Taken off the list");
    }
    app->staff = fd_staff_count(store);
    if (st != FD_OK && !res[0]) snprintf(res, cap, "%s", fd_status_str(st));
    return st == FD_OK;
}

/* Worth a second look before it is saved, though nothing forbids it. */
static bool form_warn(TuiForm *m) {
    const char *date = "", *hm = "", *name = "", *was = "";
    for (int i = 0; i < m->n; i++) {
        const FormField *f = &m->f[i];
        if (strcmp(f->key, "date") == 0) date = f->val, was = f->was;
        if (strcmp(f->key, "time") == 0) hm = f->val;
        if (strcmp(f->key, "name") == 0) name = f->val;
    }
    Patient p;
    size_t n = 0;
    if (date[0] && strcmp(m->op, "!auto") != 0 && !(m->edit && strcmp(date, was) == 0) && fd_local_utc(date, hm) < g_data.now_utc)
        snprintf(m->msg, sizeof(m->msg), "%s", T("That time has already passed."));
    else if (strcmp(m->op, "add_patient") == 0 &&
             fd_patient_find(g_data.store, name, true, &p, 1, &n) == FD_OK && n)
        snprintf(m->msg, sizeof(m->msg), T("%s is already on file (#%lld, born %s)."), p.name,
                 (long long)p.patient_id, p.dob[0] ? p.dob : "?");
    else if (strcmp(m->op, "set_stock") == 0 && !m->edit) {
        char b[256];
        if (fd_stock_line(g_data.store, m->f[0].val, b, sizeof(b)))
            snprintf(m->msg, sizeof(m->msg), T("Already on the list (%.80s). This replaces its numbers."), b);
    } else if (strcmp(m->op, "queue_message") == 0) {
        Appointment a;
        if (fd_appt_get(g_data.store, m->id, &a) == FD_OK) {
            const Patient *who = patient_rec(a.patient_id);
            if (who && !who->phone[0])
                snprintf(m->msg, sizeof(m->msg), "%s", T("There is no phone number on file."));
        }
        for (size_t i = 0; i < g_data.job_count; i++)
            if (g_data.jobs[i].appt_id == m->id && g_data.jobs[i].kind == 2)
                snprintf(m->msg, sizeof(m->msg), "%s", T("A message about this visit is already waiting."));
    }
    if (strcmp(m->op, "!nuke") == 0) {
        char rows[200];
        bool cut;
        long long who = -1, when = -1;
        if (fd_store_rows(g_data.store, "SELECT (SELECT count(*) FROM patients)||' '||(SELECT count(*) FROM appointments)", NULL,
                          rows, sizeof(rows), &cut) == FD_OK && strchr(rows, '\n'))
            (void)sscanf(strchr(rows, '\n'), " %lld %lld", &who, &when);
        snprintf(m->msg, sizeof(m->msg), T("This deletes %lld patients and %lld visits, for everybody."), who, when);
        g_ask_ms = fd_now_ms();
    }
    if (strcmp(m->op, "!text") == 0) {
        FdSms s;
        char to[20];
        const OutboxJob *j = job_of(m->id);
        Appointment a;
        fd_sms_load(g_data.store, &s);
        fd_wipe(s.key, sizeof(s.key));
        if (strcmp(form_val(m, "agreed"), "yes") != 0 || !fd_phone(form_val(m, "to"), s.cc, to)) return false; /* refused anyway */
        const bool over = j && fd_appt_get(g_data.store, j->appt_id, &a) == FD_OK && a.start_utc < g_data.now_utc;
        snprintf(m->msg, sizeof(m->msg), T("It goes to %s."), to);
        const size_t l = strlen(m->msg);
        if (over) snprintf(m->msg + l, sizeof(m->msg) - l, " %s", T("That time has already passed."));
        else if (j && j->attempts) snprintf(m->msg + l, sizeof(m->msg) - l, " %s", T("It was tried before and may have arrived."));
    }
    if (!m->msg[0]) return false;
    const size_t used = strlen(m->msg);
    text_copy(m->msg + used, sizeof(m->msg) - used, T(" Press Enter again to go ahead."));
    return true;
}

static void form_save(TuiApp *app) {
    static char js[16384];
    char res[512], msg[200];
    TuiForm *m = &g_form;
    const bool again = m->warned || m->n == 0;
    /* an Enter that was on its way when the last question came up is no answer to it */
    if ((strcmp(m->op, "!import") == 0 || (m->warned && strcmp(m->op, "!nuke") == 0)) &&
        fd_now_ms() - g_ask_ms < 800) return;
    m->msg[0] = '\0';
    m->warned = false;
    m->bad = true;
    if (!form_json(m, js, sizeof(js))) return;
    if (!again && form_warn(m)) {
        m->warned = true;
        m->bad = false;
        return;
    }
    if (!(m->op[0] == '!' ? form_local(app, m, res, sizeof(res))
                          : fd_desk_act(g_data.store, js, res, sizeof(res)))) {
        if (app->active_modal != MODAL_FORM) return; /* it is closed or locked already */
        snprintf(m->msg, sizeof(m->msg), "%.255s", strncmp(res, "REFUSED: ", 9) == 0 ? res + 9
                 : strstr(res, "expect.") ? "This was just changed elsewhere: press Esc and "
                                            "open it again" : res);
        return;
    }
    const bool gone = strncmp(m->op, "delete_", 7) == 0;
    const char *item = m->n && strcmp(m->f[0].key, "item") == 0 ? m->f[0].val : NULL;
    if (item) snprintf(g_data.stock_sel, sizeof(g_data.stock_sel), "%.63s", item);
    if (strcmp(m->op, "rename_stock") == 0)
        snprintf(g_data.stock_sel, sizeof(g_data.stock_sel), "%.63s", m->f[0].val);
    const bool num = strncmp(res, "ok, id ", 7) == 0; /* means nothing here */
    const bool code = strcmp(m->op, "!encrypt") == 0 || strcmp(m->op, "!code") == 0;
    const bool nuke = strcmp(m->op, "!nuke") == 0, pack = strcmp(m->op, "!pack") == 0 && atomic_load(&g_pack.state) == 3;
    const char *sum = num ? strchr(res, '$') : NULL;
    char say[512];
    if (num || strcmp(res, "ok") == 0)
        snprintf(msg, sizeof(msg), "%s%s%.100s", T("Saved"), sum ? ", " : "", sum ? sum : "");
    else text_copy(msg, sizeof(msg), fd_say(strncmp(res, "ok, ", 4) == 0 ? res + 4 : res, say, sizeof(say)));
    if (gone && g_under == MODAL_TABLE && strcmp(m->op, "delete_patient") == 0)
        g_under = MODAL_NONE; /* the page of a patient who is no longer there */
    dialog_close(app);
    msg[0] = (char)toupper((unsigned char)msg[0]);
    if (!nuke) toast(app, msg);
    if (code) { code_form(app); return; }
    if (pack) { pack_key_form(app); return; }
    if (nuke) { tui_refresh(app); text_open(app, "Everything is deleted", res); return; }
    long long id;
    if (!gone && app->active_modal == MODAL_NONE &&
        sscanf(res, "appointment #%lld", &id) == 1) go_visit(app, id);
    else tui_refresh(app);
}

static void form_key(TuiApp *app, int k) {
    TuiForm *m = &g_form;
    FormField *f = m->n ? &m->f[m->cur] : NULL;
    if (k == K_ESC) {
        /* the offer to set a PIN is made once */
        if (strcmp(m->op, "!staff") == 0 && app->staff == 0)
            fd_setting_set(g_data.store, "nopin", "1");
        if ((strcmp(m->op, "!encrypt") == 0 && g_must && must_encrypt()) ||
            (strcmp(m->op, "!phone") == 0 && phone_must())) {
            m->bad = true;
            snprintf(m->msg, sizeof(m->msg), "This has to be done before anybody works here. Ctrl+C closes the program.");
            return;
        }
        dialog_close(app);
    } else if (k == 19 || ((k == '\r' || k == '\n') && (m->cur >= m->n - 1 || m->warned))) {
        form_save(app);
    } else if (!f) {
        return;
    } else if (k == '\r' || k == '\n' || k == 9 || k == K_DOWN) {
        m->cur = (m->cur + 1) % m->n;
    } else if (k == K_UP || k == K_BTAB) {
        m->cur = (m->cur + m->n - 1) % m->n;
    } else {
        if (k == K_LEFT || k == K_RIGHT) field_step(f, k == K_LEFT ? -1 : 1);
        else if (f->type == 'c') field_step(f, k == ' ' ? 1 : 0);
        else if (!text_key(f->val, sizeof(f->val), k)) return;
        m->msg[0] = '\0'; /* a warning was about what stood there before */
        m->warned = false;
    }
}
