/* Encryption, the second copy, the packed copy, and deleting everything.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- the encrypted clinic: see fd_vault.h ---- */
static bool g_seal; /* the patients' files are being gone through */

static void code_form(TuiApp *app) {
    char code[FD_VAULT_CODE];
    fd_vault_code(code);
    form_open(app, "!written", "If the password is lost, only this code opens the clinic", "code code2 last");
    form_set("code", "%.34s", code);
    form_set("code2", "%s", code + 35);
    form_at("last");
    snprintf(g_form.msg, sizeof(g_form.msg), "Write it down and keep it away from this computer. "
             "Without both nobody can read the data again, we neither.");
}

static void vault_pick(TuiApp *app, int i) {
    if (i == 0) form_open(app, "!password", "Another password", "old password password2");
    if (i == 1) form_open(app, "!code", "Show the recovery code", "old");
    if (i == 2) form_open(app, "!decrypt", "No longer encrypted", "old");
}

static void vault_menu(TuiApp *app) {
    if (!fd_store_file(g_data.store)) { toast(app, "This clinic is not kept in a file"); return; }
    if (!fd_vault_on()) {
        form_own(app, "!encrypt", "Encrypt the patients' data on this disk", "password password2");
        snprintf(g_form.msg, sizeof(g_form.msg), "The program asks for it at every start. Database, "
                 "daily copies and patients' files: without it nobody can read them.");
        return;
    }
    menu_open(app, 0, vault_pick, "The clinic is encrypted (AES-256)");
    menu_add(0, "Another password");
    menu_add(1, "Show the recovery code");
    menu_add(2, "No longer encrypted");
}

static bool vault_form(TuiApp *app, TuiForm *m, char *res, size_t cap) {
    FdStore *store = g_data.store;
    const char *file = fd_store_file(store), *a = m->f[0].val, *did = NULL;
    const size_t l = strlen(a);
    char code[FD_VAULT_CODE];
    int bad = 0;
    res[0] = '\0';
    if (strcmp(m->op, "!written") == 0) {
        fd_vault_code(code);
        const bool ok = strcasecmp(m->f[2].val, code + strlen(code) - 4) == 0;
        snprintf(res, cap, ok ? "Keep that paper in a safe place" : "That is not how it ends: look at your paper again");
        return ok;
    }
    if (busy(res, cap)) return false;
    const int at = strcmp(m->op, "!password") == 0 ? 1 : 0; /* the new one */
    if (strcmp(m->op, "!encrypt") == 0 || at) {
        if (strcmp(m->f[at].val, m->f[at + 1].val) != 0) { snprintf(res, cap, "The two passwords are not the same"); return false; }
    }
    if (strcmp(m->op, "!encrypt") == 0) { /* a passer-by with a password of their own would lock everybody out */
        if (!own_ok(app, m, res, cap)) return false;
        if (fd_store_encrypt(store, a, res, cap) != FD_OK) return false;
        g_seal = true;
        did = "ENCRYPTED";
        char to[256], old[300];
        if (fd_setting_get(store, "copy_to", to, sizeof(to)) && to[0] &&
            snprintf(old, sizeof(old), "%s/frontdesk-copy", to) > 0 && access(old, F_OK) == 0)
            snprintf(res, cap, "Encrypted. But %.200s can still be read: delete that folder", old);
        if (!res[0]) snprintf(res, cap, "Encrypted. The patients' files follow by themselves");
    } else if (!l || !fd_vault_right(file, a)) {
        snprintf(res, cap, "That is not the password");
        return false;
    } else if (at) {
        if (!fd_vault_password(file, m->f[1].val, res, cap)) return false;
        did = "PASSWORD_CHANGED";
        snprintf(res, cap, "The new password counts from now on");
    } else if (strcmp(m->op, "!code") == 0) {
        did = "RECOVERY_CODE_SHOWN";
        snprintf(res, cap, "The recovery code");
    } else { /* the files first: their key is gone with it */
        fd_files_tidy(store);
        while (fd_files_turn(store, false, &bad)) {}
        while (fd_files_turn(store, false, &bad)) {} /* one pass may have begun in the middle */
        g_seal = bad > 0;
        if (bad) snprintf(res, cap, T("%d files could not be decrypted, so everything stays encrypted"), bad);
        if (bad || fd_store_decrypt(store, res, cap) != FD_OK) { g_seal = true; return false; }
        g_must = false; /* until the next start, which asks for it again */
        did = "DECRYPTED";
        snprintf(res, cap, "The data can be read without a password again");
    }
    (void)fd_audit_append(store, "DESK", did, "");
    return true;
}

/* A little whenever nobody types; once through is enough until the next start. */
static void vault_tick(TuiApp *app) {
    static int bad;
    char b[120];
    if (!g_seal || !fd_vault_on() || g_data.diag_running || fd_now_ms() - app->last_input_ms < 1000) return;
    if (fd_files_turn(g_data.store, true, &bad)) return;
    g_seal = false;
    snprintf(b, sizeof(b), T("%d files or folders of patients could not be encrypted: is one open elsewhere?"), bad);
    if (bad) toast(app, b);
    bad = 0;
}

/* ---- the second copy, on a thread of its own: see fd_files_second ---- */
static struct {
    char       db[1100], to[256];
    int        bad;
    bool       same;  /* that folder is on the clinic's own disk */
    bool       say;   /* somebody waits for it */
    atomic_int state; /* 1 = under way, 2 = done */
} g_copy;

static void *copy_thread(void *arg) {
    (void)arg;
    struct stat here, there;
    g_copy.bad = fd_files_second(g_copy.db, g_copy.to);
    g_copy.same = stat(g_copy.db, &here) == 0 && stat(g_copy.to, &there) == 0 && here.st_dev == there.st_dev;
    atomic_store(&g_copy.state, 2);
    live_wake();
    return NULL;
}

static void copy_start(bool say) {
    pthread_t t;
    const char *db = fd_store_file(g_data.store);
    if (atomic_load(&g_copy.state) || !db ||
        !fd_setting_get(g_data.store, "copy_to", g_copy.to, sizeof(g_copy.to)) || !g_copy.to[0]) return;
    snprintf(g_copy.db, sizeof(g_copy.db), "%s", db);
    g_copy.say = say;
    atomic_store(&g_copy.state, 1);
    if (pthread_create(&t, NULL, copy_thread, NULL) == 0) pthread_detach(t);
    else atomic_store(&g_copy.state, 0);
}

static void copy_tick(TuiApp *app) {
    char b[320]; /* a whole path */
    if (atomic_load(&g_copy.state) != 2) return;
    if (g_copy.bad < 0) snprintf(b, sizeof(b), T("NO SECOND COPY: %.120s is not there"), g_copy.to);
    else if (g_copy.bad) snprintf(b, sizeof(b), T("NO SECOND COPY of %d files: is that disk full?"), g_copy.bad);
    else snprintf(b, sizeof(b), T("The second copy is in %.120s"), g_copy.to);
    if (g_copy.bad || g_copy.say) toast(app, b);
    if (!g_copy.bad) { /* for the alert on F2 */
        snprintf(b, sizeof(b), "%lld %d %s", (long long)time(NULL), g_copy.same, g_copy.to);
        fd_setting_set(g_data.store, "copy_ok", b);
        tui_refresh(app);
    }
    atomic_store(&g_copy.state, 0);
}

/* ---- the agent wants a backup: the clinic's password is the yes to it, see fd_agent_pass ---- */
static void backup_box(TuiApp *app) {
    form_open(app, "!backup", "The agent wants to back up the clinic", "old");
    snprintf(g_form.msg, sizeof(g_form.msg), "The clinic's password makes the copy. The agent does not get to see it.");
}

/* Comes up by itself, once, as soon as nobody is in the middle of something. After Esc: Y or N in the agent's tab. */
static void backup_tick(TuiApp *app) {
    static bool up;
    if (g_agent.state != FD_AGENT_CONFIRM || !g_agent.pass) up = false;
    else if (!up && app->active_modal == MODAL_NONE) up = true, backup_box(app);
}

static bool backup_go(TuiApp *app, const TuiForm *m, char *res, size_t cap) {
    if (busy(res, cap)) return false;
    if (!fd_agent_pass(&g_agent, form_val(m, "old"))) {
        snprintf(res, cap, g_agent.pass ? "That is not the password" : "The agent does not wait for this any more");
        return false;
    }
    chat_decide(app, true);
    snprintf(res, cap, g_agent.backed ? "The clinic is backed up" : "NO BACKUP: the agent's tab says why");
    if (g_agent.backed) copy_start(true);
    return true;
}

/* ---- the packed copy, on a thread of its own: see fd_vault_pack ---- */
static struct {
    char            db[1100], path[700], key[256], err[400];
    struct sqlite3 *got;   /* what was in it */
    bool            in, ok;
    atomic_int      state; /* 1 = under way, 2 = done, 3 = a window about it is open */
} g_pack;
static struct sqlite3 *g_import; /* becomes the clinic once the program has let go of the file */
static int64_t g_ask_ms;         /* when the last question before the end came up */

static bool busy(char *res, size_t cap) {
    if (!g_chat_busy && !g_data.diag_running && !atomic_load(&g_copy.state) && !atomic_load(&g_send.state) &&
        !atomic_load(&g_pack.state)) return false;
    snprintf(res, cap, "The agent, a copy or a message is still under way: a moment, please");
    return true;
}

static void *pack_thread(void *arg) {
    (void)arg;
    if (g_pack.in) g_pack.ok = (g_pack.got = fd_vault_unpack(g_pack.path, g_pack.key, g_pack.err, sizeof(g_pack.err))) != NULL;
    else g_pack.ok = fd_vault_pack(g_pack.db, g_pack.path, g_pack.key, g_pack.err, sizeof(g_pack.err));
    fd_wipe(g_pack.key, sizeof(g_pack.key));
    atomic_store(&g_pack.state, 2);
    live_wake();
    return NULL;
}

static void pack_go(void) {
    pthread_t t;
    const char *const slash = strrchr(g_pack.path, '/');
    g_pack.ok = false;
    snprintf(g_pack.err, sizeof(g_pack.err), "out of memory");
    (void)fd_audit_append(g_data.store, "DESK", g_pack.in ? "UNPACK" : "PACK", slash ? slash + 1 : g_pack.path);
    atomic_store(&g_pack.state, 1);
    if (pthread_create(&t, NULL, pack_thread, NULL) == 0) pthread_detach(t);
    else atomic_store(&g_pack.state, 2);
}

/* The window about it was closed: no copy whose key nobody has, no clinic left in memory. */
static void pack_drop(void) {
    if (atomic_load(&g_pack.state) != 3) return;
    sqlite3_close(g_pack.got);
    g_pack.got = NULL;
    fd_wipe(g_pack.key, sizeof(g_pack.key));
    atomic_store(&g_pack.state, 0);
}

static void pack_key_form(TuiApp *app) {
    form_open(app, "!packkey", "Only this key opens the copy", "made_key last");
    form_set("made_key", "%s", g_pack.key);
    form_at("last");
    snprintf(g_form.msg, sizeof(g_form.msg), "Write it down and keep it apart from the copy. Without it nobody can "
             "open the copy, we neither.");
}

static bool pack_form(TuiApp *app, TuiForm *m, char *res, size_t cap) {
    const char *const db = fd_store_file(g_data.store);
    char *const at = m->f[0].val, stamp[24];
    struct stat sb;
    if (strcmp(m->op, "!packkey") == 0) {
        const size_t l = strlen(g_pack.key);
        if (l < 4 || strcasecmp(form_val(m, "last"), g_pack.key + l - 4) != 0) {
            snprintf(res, cap, "That is not how it ends: look at your paper again");
            return false;
        }
        pack_go();
        snprintf(res, cap, "The copy is being packed: about two seconds for each megabyte");
        return true;
    }
    if (strcmp(m->op, "!import") == 0) {
        if (!own_ok(app, m, res, cap)) return false;
        (void)fd_audit_append(g_data.store, "DESK", "IMPORT", "");
        g_import = g_pack.got;
        g_pack.got = NULL;
        atomic_store(&g_pack.state, 0);
        app->running = false;
        return true;
    }
    if (!db) { snprintf(res, cap, "This clinic is not kept in a file"); return false; }
    if (busy(res, cap)) return false;
    fd_files_unquote(at);
    const bool dir = stat(at, &sb) == 0 && S_ISDIR(sb.st_mode);
    const char *const key = form_val(m, m->op[1] == 'u' ? "open_key" : "pack_key"), *const end = strrchr(at, '.');
    if (m->op[1] == 'u') {
        if (dir || stat(at, &sb) != 0) { snprintf(res, cap, "There is no such file"); return false; }
        g_pack.in = true;
        snprintf(g_pack.path, sizeof(g_pack.path), "%s", at);
        snprintf(g_pack.key, sizeof(g_pack.key), "%s", key);
        pack_go();
        snprintf(res, cap, "The copy is being opened: about a second for each megabyte");
        return true;
    }
    if (strcmp(key, form_val(m, "pack_key2")) != 0) { snprintf(res, cap, "The two keys are not the same"); return false; }
    if (key[0] && strlen(key) < 10) { snprintf(res, cap, "At least 10 characters, please"); return false; }
    if (!own_ok(app, m, res, cap)) return false; /* else a passer-by takes everything along */
    if (dir) snprintf(g_pack.path, sizeof(g_pack.path), "%s/frontdesk-%s.fdz", at,
                      fd_local_fmt(time(NULL), "%Y-%m-%d-%H%M%S", stamp, sizeof(stamp)));
    else snprintf(g_pack.path, sizeof(g_pack.path), "%s%s", at, end && strcasecmp(end, ".fdz") == 0 ? "" : ".fdz");
    snprintf(g_pack.db, sizeof(g_pack.db), "%s", db);
    g_pack.in = false;
    if (key[0]) {
        snprintf(g_pack.key, sizeof(g_pack.key), "%s", key);
        pack_go();
        snprintf(res, cap, "The copy is being packed: about two seconds for each megabyte");
        return true;
    }
    char made[FD_PACK_KEY]; /* nothing is packed before somebody has written it down */
    if (!fd_vault_new_key(made)) { snprintf(res, cap, "out of memory"); return false; }
    snprintf(g_pack.key, sizeof(g_pack.key), "%s", made);
    fd_wipe(made, sizeof(made));
    atomic_store(&g_pack.state, 3);
    snprintf(res, cap, "Its key: write it down first");
    return true;
}

static void pack_tick(TuiApp *app) {
    char b[240], say[400];
    long long n[2];
    if (atomic_load(&g_pack.state) != 2) return;
    if (g_pack.ok && g_pack.in) {
        if (app->active_modal != MODAL_NONE) return; /* once nobody is in the middle of something */
        if (fd_store_fits(g_pack.got, n, g_pack.err, sizeof(g_pack.err))) {
            atomic_store(&g_pack.state, 3);
            form_own(app, "!import", "This copy takes the place of the clinic", "");
            snprintf(g_form.msg, sizeof(g_form.msg), T("It holds %lld patients and %lld visits. The present clinic is "
                     "set aside beside it. Then the program ends: start it again."), n[0], n[1]);
            g_ask_ms = fd_now_ms();
            return;
        }
        sqlite3_close(g_pack.got);
        g_pack.got = NULL;
        g_pack.ok = false;
    }
    if (g_pack.ok) snprintf(b, sizeof(b), T("The packed copy is there: %.150s"), g_pack.path);
    else snprintf(b, sizeof(b), g_pack.in ? T("NOT OPENED: %.150s") : T("NO PACKED COPY: %.150s"),
                  fd_say(g_pack.err, say, sizeof(say)));
    toast(app, b);
    atomic_store(&g_pack.state, 0);
}

/* ---- everything deleted: see fd_nuke, which decides ---- */
static void nuke_form(TuiApp *app) {
    char code[FD_NUKE_CODE], b[200];
    if (busy(b, sizeof(b)) || fd_nuke_arm(g_data.store, code, b, sizeof(b)) != FD_OK) { toast(app, b); return; }
    snprintf(b, sizeof(b), T("NUKE DATABASE: the six digits are %s"), code);
    form_own(app, "!nuke", b, fd_vault_on() ? "nuke_code old" : "nuke_code");
    snprintf(g_form.msg, sizeof(g_form.msg), "Patients, visits, bills, notes, charts and stock go. Sign-ins, settings, "
             "the log, the copies and the patients' folders stay.");
}

/* Nothing on any screen may still be of what was there. */
static void start_over(TuiApp *app) {
    chat_fresh();
    fd_wipe(g_data.chat_input, sizeof(g_data.chat_input));
    fd_wipe(g_data.img_path, sizeof(g_data.img_path));
    fd_wipe(&g_pc, sizeof(g_pc));
    fd_wipe(&g_tab, sizeof(g_tab));
    fd_wipe(&g_data.diag, sizeof(g_data.diag));
    g_pc_pat = g_data.diag_patient = 0;
    g_data.diag_valid = g_data.filter_on = false;
    g_data.stock_sel[0] = '\0';
    app->selected_appt_id = -1;
    look_load(g_data.store);
}

static bool nuke_go(TuiApp *app, const TuiForm *m, char *res, size_t cap) {
    char copy[400];
    if (busy(res, cap)) return false;
    const FdStatus st = fd_nuke(g_data.store, form_val(m, "nuke_code"), form_val(m, "own"), form_val(m, "old"),
                                form_val(m, "digits"), copy, sizeof(copy));
    if (st == FD_ERR_DENIED) { denied(app); return false; }
    if (st != FD_OK) { dialog_close(app); toast(app, copy); return false; } /* the digits have been used up */
    start_over(app);
    snprintf(res, cap, T("All records are deleted. What was there is in\n\n  %s\n\nTo have it back, close FrontDesk "
                         "and run fd_tui --restore with this file."), copy);
    return true;
}
