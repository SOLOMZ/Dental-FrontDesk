/* Windows over the screen: the frame of a dialog, the kill switch, and forms with their fields.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ------------------------------ dialogs ------------------------------- */
/* Every dialog is a form, a menu or a table.
 *
 * A form is made from a spec such as "name phone? kind=charge/payment": ? may
 * stay empty, = lists the choices, and FIELD gives each name its label and
 * type. It is saved through fd_desk_act, so the checks, the all-or-nothing
 * write and the audit entry are the very ones the agent gets. An operation
 * starting with ! is done here instead (form_local). */
typedef struct {
    char key[32], opts[96], val[256], was[256];
    const char *label, *hint;
    char type;  /* t text, n whole number, $ money, d date, h time, p patient,
                   c choice, s secret, # what nobody dictates */
    bool need;
} FormField;

typedef struct {
    char      op[24], title[200], fixed[300]; /* fixed: JSON that goes along */
    fd_id_t   id;
    bool      edit;        /* send only what was changed */
    FormField f[12];
    int       n, cur;
    char      msg[512];    /* what is wrong, or what to think about */
    bool      bad, warned; /* warned: the same Enter again goes through */
} TuiForm;

typedef struct {
    char    title[200], find[64];
    struct { char label[160]; int id; } it[72];
    int     n, sel;        /* sel counts only what find leaves */
    fd_id_t id;            /* the record it is about */
    void  (*pick)(TuiApp *app, int id);
} TuiMenu;

enum { T_TEXT = -2, T_CARD = -1 }; /* else an index into LISTS */
typedef struct {
    int     list, from;    /* from: the list the patient page came from */
    size_t  from_sel;
    char    from_find[48];
    fd_id_t patient;
    char    title[200], find[48], head[3][400];
    bool    allergic;      /* head[1] is a warning */
    size_t  sel, n;
    bool    cut;
    char    buf[131072];   /* rows as fd_store_rows gives them */
} TuiTable;

static TuiForm  g_form, g_sign;          /* g_sign: the lock screen's own */
static TuiMenu  g_menu;

/* ---- the kill switch: Ctrl+X, everywhere, see fd_net.h ----
 * fd_curl ends by itself what is under way. The models of this computer go on, but
 * not for others: fd_host begins anew and then listens to this computer alone. */

/* Every tick: another program may have thrown it, fd_chat or a second FrontDesk. */
static void net_tick(TuiApp *app) {
    const bool off = fd_offline();
    if (off == g_net_off) return;
    g_net_off = off;
    app->dirty = true;
    if (off) g_warmed = false;
    if (g_agent.cfg.share && g_preload) share_start();
}

static void net_switch(TuiApp *app) {
    const bool off = fd_offline();
    if (off && app->active_modal == MODAL_LOCK_SCREEN && app->staff) {
        snprintf(g_sign.msg, sizeof(g_sign.msg), "Sign in first: then Ctrl+X connects again");
        app->dirty = true;
        return;
    }
    const bool ok = fd_offline_set(!off);
    (void)fd_audit_append(g_data.store, "DESK", off ? "NET_CONNECTED" : "NET_DISCONNECTED", "");
    net_tick(app);
    toast(app, off ? ok ? "Connected again" : "Still disconnected: the file that says so cannot be deleted"
               : ok ? "Disconnected: nothing leaves this computer any more"
                    : "Disconnected here, but the other programs could not be told: is the disk full?");
}
static TuiTable g_tab;
static TuiModal g_under, g_locked_over;  /* what a closing dialog goes back to */
static char     g_say[512];
static bool     g_first;                 /* the language is asked before all else */

static const struct { const char *key; char type; const char *label, *hint; } FIELD[] = {
    { "name", 't', "Name", "Last, First" },
    { "phone", 't', "Phone", "" },
    { "dob", 'd', "Birth date", "" },
    { "allergies", 't', "Allergies", "write \"none\" when the patient says there are none" },
    { "patient_id", 'p', "Patient", "" },
    { "date", 'd', "Date", "" },
    { "time", 'h', "Time", "" },
    { "operatory", 'n', "Room", "" },
    { "provider", 'n', "Provider", "" },
    { "provider_id", 'n', "Number", "the number bookings use" },
    { "duration_min", 'n', "Minutes", "5 to 480" },
    { "procedure", 't', "Procedure", "CDT code, like D1110" },
    { "est_dollars", 'n', "Patient pays", "whole dollars" },
    { "code", 't', "Procedure", "CDT code, like D1110" },
    { "descr", 't', "Description", "" },
    { "tooth", 'n', "Tooth", "universal number, 1 to 32" },
    { "surfaces", 't', "Surfaces", "like MOD" },
    { "fee_dollars", '$', "Fee", "dollars" },
    { "phase", 'n', "Phase", "1 is done first" },
    { "author", 't', "Written by", "" },
    { "body", 't', "Note", "" },
    { "kind", 't', "Kind", "" },
    { "amount_dollars", '$', "Amount", "dollars" },
    { "memo", 't', "Memo", "" },
    { "payer", 't', "Insurer", "" },
    { "codes", 't', "Procedures", "CDT codes" },
    { "note", 't', "Note", "" },
    { "due_date", 'd', "Due", "" },
    { "title", 't', "Task", "" },
    { "member_id", 't', "Member no.", "" },
    { "group_id", 't', "Group no.", "" },
    { "plan_year", 'n', "Plan year", "" },
    { "active", 'c', "Active", "" },
    { "in_network", 'c', "In network", "" },
    { "remaining_max_dollars", '$', "Maximum left", "dollars" },
    { "remaining_deductible_dollars", '$', "Deduct. left", "dollars" },
    { "waiting_days", 'n', "Waiting days", "" },
    { "ref_code", 't', "Reference", "of the call or the portal page" },
    { "verified", 'c', "Checked now", "yes: you have just checked it with the insurer" },
    { "required", 'c', "Needed", "" },
    { "approved", 'c', "Approved", "" },
    { "waiver_signed", 'c', "Waiver signed", "" },
    { "done", 'c', "Done", "" },
    { "specialty", 't', "Specialty", "like endodontics" },
    { "notes", 't', "Notes", "" },
    { "urgent", 'c', "Urgent", "" },
    { "item", 't', "Item", "" },
    { "new_name", 't', "New name", "" },
    { "qty", 'n', "Quantity", "" },
    { "unit", 't', "Unit", "box, bottle, each" },
    { "category", 't', "Category", "" },
    { "reorder_at", 'n', "Reorder at", "warn when this many or fewer are left" },
    { "target", 'n', "Fill up to", "how many you want after a delivery" },
    { "expires", 'd', "Expires", "the earliest date on the shelf" },
    { "supplier", 't', "Supplier", "" },
    { "cost_dollars", '$', "Unit cost", "dollars" },
    { "role", 'c', "Role", "" },
    { "text", 't', "Text", "" },
    { "initials", 't', "Initials", "2 to 4 letters" },
    { "pin", 's', "PIN", "at least 4 characters" },
    { "pin2", 's', "PIN again", "" },
    { "old", 's', "Password now", "the one that opens the clinic today" },
    { "password", 's', "New password", "10 characters or more: a sentence is easy to remember" },
    { "password2", 's', "Once more", "" },
    { "code", 't', "Recovery code", "write both lines down, on paper" },
    { "code2", 't', "", "write both lines down, on paper" },
    { "last", 't', "Its last 4", "from your paper, so that you know it is right" },
    { "digits", 't', "Six digits", "what the phone shows for FrontDesk now" },
    { "code_all", 'c', "Phone at sign-in", "yes: everyone needs the six digits of their phone too" },
    { "sms_sid", 't', "Account", "Twilio: the Account SID, it begins with AC" },
    { "sms_key", 's', "Key", "the account's auth token, or an API key as SK...:secret" },
    { "sms_from", 't', "Sent from", "your number there, like +14155550101" },
    { "sms_cc", 'n', "Country code", "for numbers without one: 1 USA, 20 Egypt, 966 Saudi Arabia" },
    { "sms_url", 't', "Address", "empty for Twilio itself" },
    { "ins_kind", 'c', "Insurers in", "USA: through Stedi. Elsewhere: FHIR, if they offer it" },
    { "npi", 't', "Clinic's number", "USA: the NPI, 10 digits. Elsewhere the licence number" },
    { "ins_key", 's', "Key", "from your account there" },
    { "ins_url", 't', "Address", "FHIR only: what the insurer or the country's gateway gave you" },
    { "to", 't', "To", "the patient's mobile number" },
    { "agreed", 'c', "Patient agreed", "to get text messages: asked once, then remembered" },
    { "payer_id", 't', "Insurer's ID", "their payer ID; kept for the next patient insured there" },
    { "given", 't', "First name", "" },
    { "family", 't', "Family name", "" },
    { "rooms", 'n', "Rooms", "1 to 8" },
    { "lock_min", 'n', "Lock after", "minutes without a key, 1 to 60" },
    { "copy_to", 't', "Second copy", "a folder on another disk, for the day this one dies" },
    { "file", 't', "File", "its path, or drag the file into this window" },
    { "folder", 'c', "Folder", "" },
    { "path", 't', "File or folder", "its path, or drag it into this window" },
    { "may_change", 'c', "It may change files", "each time only after your yes" },
    { "own", 's', "Your own PIN", "so that nobody does this at a screen you left open" },
    { "what", 't', "What to do", "in your own words, or a ready-made task like /morning" },
    { "minutes", 'n', "Minutes", "1 to 720: then it is stopped, and if it could not begin by then it does not" },
    { "repeat", 'c', "Repeat", "" },
    { "nuke_code", '#', "The digits", "those above; they count once, and for two minutes" },
    { "color", '#', "Colour", "red, green and blue as six digits 0-9 A-F, like 1E90FF" },
    { "buddy_name", 't', "Name", "" },
    { "pack_to", 't', "Save to", "a folder, on a USB stick for example" },
    { "pack_key", 's', "Key", "10 characters or more; empty: a strong one is made for you" },
    { "pack_key2", 's', "Once more", "" },
    { "open_key", 's', "Key", "the one that was written down when the copy was made" },
    { "made_key", 't', "Key", "write it down, on paper" },
};

/* One typed byte onto the end of s; a character that does not fit whole is
 * left out whole. False when k is neither text nor a way to delete it. */
static bool text_key(char *s, size_t cap, int k) {
    static bool skip;
    size_t l = strlen(s);
    if (k == 127 || k == 8) { /* backspace: the whole character */
        while (l && ((unsigned char)s[--l] & 0xC0) == 0x80) {}
        s[l] = '\0';
    } else if (k == 21) { /* Ctrl+U */
        s[0] = '\0';
    } else if (k >= 32 && k < 256) {
        if (k < 0x80 || k >= 0xC0) skip = l + (k < 0x80 ? 1 : 4) >= cap;
        if (!skip && l + 1 < cap) {
            s[l] = (char)k;
            s[l + 1] = '\0';
        }
    } else return false;
    return true;
}

/* ---- forms ---- */
static void form_spec(TuiForm *m, const char *op, const char *title, const char *spec) {
    memset(m, 0, sizeof(*m));
    snprintf(m->op, sizeof(m->op), "%s", op);
    snprintf(m->title, sizeof(m->title), "%s", title); /* F12 may come while it is open */
    while (*spec && m->n < 12) {
        FormField *f = &m->f[m->n++];
        const size_t len = strcspn(spec, " "), k = strcspn(spec, "?= ");
        snprintf(f->key, sizeof(f->key), "%.*s", (int)k, spec);
        f->need = spec[k] != '?';
        f->type = 't';
        f->label = f->key;
        f->hint = "";
        for (size_t i = 0; i < sizeof(FIELD) / sizeof(FIELD[0]); i++) {
            if (strcmp(FIELD[i].key, f->key) != 0) continue;
            f->type = FIELD[i].type;
            f->label = FIELD[i].label;
            f->hint = FIELD[i].hint;
        }
        if (spec[k] == '=') { /* the first choice is the default */
            f->type = 'c';
            snprintf(f->opts, sizeof(f->opts), "%.*s", (int)(len - k - 1), spec + k + 1);
            memcpy(f->val, f->opts, strcspn(f->opts, "/"));
            memcpy(f->was, f->val, sizeof(f->was));
        }
        spec += len + (spec[len] == ' ');
    }
}

/* Menus and forms opened from a table go back to it. */
static void dialog_open(TuiApp *app, TuiModal m) {
    if (app->active_modal == MODAL_TABLE && m != MODAL_TABLE) g_under = MODAL_TABLE;
    else if (app->active_modal == MODAL_NONE || m == MODAL_TABLE) g_under = MODAL_NONE;
    app->active_modal = m;
    app->dirty = true;
}

static void form_open(TuiApp *app, const char *op, const char *title, const char *spec) {
    form_spec(&g_form, op, title, spec);
    dialog_open(app, MODAL_FORM);
}

/* The same, for what a passer-by at an open screen must not do: whoever is signed in gives their
 * PIN again, and the digits of their phone if they have one. Where nobody has a sign-in the password
 * of the clinic is asked for, or anybody could give themselves the first one. See own_ok. */
static void form_own(TuiApp *app, const char *op, const char *title, const char *spec) {
    char b[160];
    const char *const me = g_data.store->user;
    const bool any = fd_staff_count(g_data.store) != 0;
    snprintf(b, sizeof(b), "%s%s%s", spec, any ? " own" : fd_vault_on() ? " old" : "", any && me[0] && fd_staff_second(g_data.store, me) ? " digits" : "");
    form_open(app, op, title, b + (b[0] == ' '));
}

/* What a field starts with; a field the form does not have is ignored. */
static void form_set(const char *key, const char *fmt, ...) {
    for (int i = 0; i < g_form.n; i++) {
        FormField *f = &g_form.f[i];
        if (strcmp(f->key, key) != 0) continue;
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(f->val, sizeof(f->val), fmt, ap);
        va_end(ap);
        snprintf(f->was, sizeof(f->was), "%s", f->val);
    }
}

static void form_yes(const char *key, bool on) { form_set(key, "%s", on ? "yes" : "no"); }

static void form_money(const char *key, fd_cents_t c) {
    form_set(key, "%s%lld.%02lld", c < 0 ? "-" : "", llabs(c) / 100, llabs(c) % 100);
}

/* The cursor starts here instead of on the first field. */
static void form_at(const char *key) {
    for (int i = 0; i < g_form.n; i++)
        if (strcmp(g_form.f[i].key, key) == 0) g_form.cur = i;
}

/* A string sent along unseen, like the item an edit is about. */
static void form_fix(const char *key, const char *val) {
    char esc[300];
    size_t n = strlen(g_form.fixed);
    if (chat_json_escape(val, esc, sizeof(esc)))
        fd_chat_sbadd(g_form.fixed, sizeof(g_form.fixed), &n, ",\"%s\":\"%s\"", key, esc);
}

/* The record a form changes, and whose it is: refused if that has changed. */
static void form_about(fd_id_t id, const char *patient) {
    char esc[200];
    size_t n = strlen(g_form.fixed);
    g_form.id = id;
    fd_chat_sbadd(g_form.fixed, sizeof(g_form.fixed), &n, ",\"id\":%lld", (long long)id);
    if (patient && chat_json_escape(patient, esc, sizeof(esc)))
        fd_chat_sbadd(g_form.fixed, sizeof(g_form.fixed), &n, ",\"expect\":{\"name\":\"%s\"}", esc);
}

/* "#12" at the end names one patient exactly; anything else is searched. */
static size_t form_patient(const char *text, Patient *out, size_t cap) {
    size_t n = 0;
    const char *h = strrchr(text, '#');
    if (h && h[1] >= '0' && h[1] <= '9')
        return fd_patient_get(g_data.store, strtoll(h + 1, NULL, 10), out) == FD_OK;
    if (!text[strspn(text, " ")]) return 0;
    if (fd_patient_find(g_data.store, text, true, out, cap, &n) == FD_OK && n == 1)
        return 1;
    return fd_patient_find(g_data.store, text, false, out, cap, &n) == FD_OK ? n : 0;
}

/* Arrows change a choice, a date, a time or a number. */
static void field_step(FormField *f, int d) {
    if (f->type == 'c') {
        int n = 0, at = 0;
        const char *p = f->opts;
        for (;; p++) { /* which one is chosen, and how many there are */
            const size_t l = strcspn(p, "/");
            if (strlen(f->val) == l && strncmp(p, f->val, l) == 0) at = n;
            n++;
            p += l;
            if (!*p) break;
        }
        at = (at + d + n) % n;
        for (p = f->opts; at > 0; at--) p = strchr(p, '/') + 1;
        snprintf(f->val, sizeof(f->val), "%.*s", (int)strcspn(p, "/"), p);
    } else if (f->type == 'd') {
        const fd_utc_t t = fd_local_utc(f->val, "12:00");
        fd_local_fmt(fd_local_day(t == -1 ? g_data.now_utc : t, t == -1 ? 0 : d) + 43200,
                     "%Y-%m-%d", f->val, sizeof(f->val));
    } else if (f->type == 'h') {
        int q = 36; /* quarters of an hour since midnight */
        if (fd_local_utc("2026-01-15", f->val) != -1)
            q = (atoi(f->val) * 4 + atoi(f->val + 3) / 15 + d + 96) % 96;
        snprintf(f->val, sizeof(f->val), "%02d:%02d", q / 4, q % 4 * 15);
    } else if (f->type == 'n' && strlen(f->val) < 10) {
        const long v = atol(f->val) + d;
        snprintf(f->val, sizeof(f->val), "%ld", v > 0 ? v : 0);
    }
}

/* One line under the form about the field the cursor is in. */
static const char *field_hint(const FormField *f, char *b, size_t cap) {
    const char *v = f->val;
    size_t bn = 0;
    b[0] = '\0';
    if (f->type == 'p') {
        Patient p[4];
        const size_t n = form_patient(v, p, 4);
        if (n == 1)
            snprintf(b, cap, T("%s, born %s, phone %s"), p[0].name,
                     p[0].dob[0] ? p[0].dob : "?", p[0].phone[0] ? p[0].phone : "?");
        else if (!v[0]) return T("part of the name, the phone number, or #number");
        else if (n == 0) return T("nobody matches");
        for (size_t i = 0; n > 1 && i < n; i++)
            fd_chat_sbadd(b, cap, &bn, "%s%s #%lld", i ? "; " : "", p[i].name, (long long)p[i].patient_id);
    } else if (f->type == 'd') {
        const fd_utc_t t = fd_local_utc(v, "12:00");
        if (t == -1) snprintf(b, cap, "%s%s%s", T(f->hint), f->hint[0] ? ": " : "",
                              T("year-month-day, or ← →"));
        else fd_local_fmt(t, "%A %d %B %Y", b, cap);
    } else if (f->type == 'h') {
        return T("24-hour clock, ← → by a quarter");
    } else if (strcmp(f->key, "provider") == 0) {
        for (const char *p = strchr(g_data.provs, '\n'); p; p = strchr(p + 1, '\n')) {
            const char *nm = strchr(p + 1, '\x1f');
            if (nm && !fd_chat_sbadd(b, cap, &bn, "%s%d %.*s", bn ? ", " : "",
                                     atoi(p + 1), (int)strcspn(nm + 1, "\n"), nm + 1)) break;
        }
        if (!bn) return T("a number; give it a name under A, \"Provider\"");
    } else if (strcmp(f->key, "item") == 0 && v[0] && strcmp(g_form.op, "set_stock") != 0) {
        (void)fd_stock_line(g_data.store, v, g_say, sizeof(g_say));
        return fd_say(g_say, b, cap);
    } else if (strcmp(f->hint, "CDT code, like D1110") == 0) {
        FdKnowledgeRef k;
        snprintf(b, cap, "%s", v[0] && tui_know_lookup(v, &k) ? k.title : T(f->hint));
    } else if (f->type == 'c' && !f->hint[0]) {
        return T("← → changes it");
    } else {
        return T(f->hint);
    }
    return b;
}

/* The form as one operation. False, with the reason in msg, when a field is
 * wrong; the cursor is then on that field. */
static bool form_json(TuiForm *m, char *js, size_t cap) {
    static char esc[1600];
    size_t n = 0;
    const int cur = m->cur;
    const bool set = strcmp(m->op, "update_patient") == 0;
    bool any = !m->edit, moved = false, fits;
    for (int i = 0; i < m->n; i++) {
        FormField *f = &m->f[i];
        if (f->type == 's') continue; /* a password is what was typed */
        const size_t lead = strspn(f->val, " ");
        size_t l = strlen(f->val);
        while (l > lead && f->val[l - 1] == ' ') l--;
        memmove(f->val, f->val + lead, l - lead);
        f->val[l - lead] = '\0';
        /* a new time needs its date as well, and the other way round */
        moved |= (strcmp(f->key, "date") == 0 || strcmp(f->key, "time") == 0) && strcmp(f->val, f->was) != 0;
    }
    fits = fd_chat_sbadd(js, cap, &n, "{\"op\":\"%s\"%s%s", m->op, m->fixed, set ? ",\"set\":{" : "");
    for (int i = 0; i < m->n; i++) {
        FormField *f = &m->f[i];
        const char *v = f->val, *why = NULL;
        const bool yn = strcmp(f->opts, "no/yes") == 0 || strcmp(f->opts, "yes/no") == 0;
        char *end = NULL;
        m->cur = i;
        if (!v[0]) why = f->need ? T("%s is needed") : NULL;
        else if (f->type == 'd' && fd_local_utc(v, "12:00") == -1)
            why = T("%s must be a date like 2026-12-25");
        else if (f->type == 'h' && fd_local_utc("2026-01-15", v) == -1)
            why = T("%s must be a time like 14:30");
        else if (f->type == 'n' && (strspn(v, "0123456789") != strlen(v) || strlen(v) > 9))
            why = T("%s must be a whole number");
        else if (f->type == '$' && (strspn(v, "-.0123456789") != strlen(v) ||
                                    strlen(v) > 12 || (strtod(v, &end), *end)))
            why = T("%s must be an amount like 1250.50");
        if (why) {
            snprintf(m->msg, sizeof(m->msg), why, T(f->label));
            return false;
        }
        if (f->type == 'p' && v[0]) {
            Patient p[2];
            const size_t k = form_patient(v, p, 2);
            if (k != 1) {
                snprintf(m->msg, sizeof(m->msg), k ? T("Several patients match \"%.60s\": write "
                         "more of the name, or #number") : T("No patient matches \"%.60s\""), v);
                return false;
            }
            snprintf(esc, sizeof(esc), "%lld", (long long)p[0].patient_id);
        } else if (f->type == 'n') {
            snprintf(esc, sizeof(esc), "%ld", atol(v)); /* emptied = 0 */
        } else if (f->type == '$') {
            snprintf(esc, sizeof(esc), "%.2f", strtod(v, NULL));
        } else if (yn) {
            snprintf(esc, sizeof(esc), "%d", v[0] == 'y');
        } else {
            esc[0] = '"';
            fits &= chat_json_escape(v, esc + 1, sizeof(esc) - 2);
            strcat(esc, "\"");
        }
        const bool same = strcmp(v, f->was) == 0;
        if (m->edit ? same && !(moved && (f->type == 'd' || f->type == 'h')) : !v[0])
            continue;
        any = true;
        fits &= fd_chat_sbadd(js, cap, &n, "%s\"%s\":%s", js[n - 1] == '{' ? "" : ",", f->key, esc);
    }
    m->cur = cur;
    fits &= fd_chat_sbadd(js, cap, &n, set ? "}}" : "}");
    if (!any) snprintf(m->msg, sizeof(m->msg), "Nothing has been changed yet");
    else if (!fits) snprintf(m->msg, sizeof(m->msg), "That text is too long");
    return any && fits;
}

/* The key for the phone, as a picture for its camera and in letters. */
static char g_phone_key[FD_TOTP_KEY];
/* Something may have to be done before anybody works: the clinic encrypted, and the
 * phone where everyone needs one. Looked at after the start and each sign-in. */
static bool g_must = true;

static bool must_encrypt(void) {
    char v[4];
    return fd_store_file(g_data.store) && !fd_vault_on() && !fd_setting_get(g_data.store, "demo", v, sizeof(v));
}

static void draw_phone(TuiRenderer *r, const TuiForm *m) {
    uint8_t qr[FD_QR][FD_QR];
    char b[120];
    int fx, fy;
    snprintf(b, sizeof(b), "otpauth://totp/FrontDesk:%.4s?secret=%s", g_data.store->user, g_phone_key);
    draw_dialog(r, 76, 21, T(m->title), &fx, &fy);
    if (fd_qr(b, qr))
        for (int y = 0; y < 19; y++) /* two squares in a cell, with a light margin of two */
            for (int x = 0; x < FD_QR + 4; x++) {
                uint32_t c[2];
                for (int k = 0; k < 2; k++) {
                    const int qy = y * 2 + k - 2, qx = x - 2;
                    const bool dark = qy >= 0 && qx >= 0 && qy < FD_QR && qx < FD_QR && qr[qy][qx];
                    c[k] = dark ? 0xFF000000u : 0xFFFFFFFFu;
                }
                *cell_at(r, fy + 1 + y, fx + 1 + x) = cell_of(0x2580, c[0], c[1], 0);
            }
    unturn(r, fx + 1, FD_QR + 4, fy + 1, 19);
    const int x = fx + 40;
    draw_wrap(r, fy + 1, x, 35, 5, "Read this with an authenticator app on your phone. It then shows "
              "six new digits every half minute.", COL_TEXT_FG, 0);
    draw_wrap(r, fy + 6, x, 35, 3, "Or type the key. Write it down too: a new phone needs it.",
              COL_DIM_FG, 0);
    for (int i = 0; i < 2; i++) {
        const char *k = g_phone_key + i * 16;
        snprintf(b, sizeof(b), "%.4s %.4s %.4s %.4s", k, k + 4, k + 8, k + 12);
        draw_raw(r, fy + 9 + i, x, b, COL_ACCENT, BG_DEFAULT, ATTR_BOLD, 35);
    }
    for (int i = 0; i < m->n; i++) { /* the digits, and the PIN of whoever is signed in */
        const int y = fy + 11 + i;
        size_t n = 0;
        snprintf(b, sizeof(b), "%.6s", m->f[i].val);
        if (m->f[i].type == 's')
            for (b[0] = '\0'; n / 3 < strlen(m->f[i].val) && n / 3 < 12 && fd_chat_sbadd(b, sizeof(b), &n, "•");) {}
        draw_text(r, y, x, m->f[i].label, i == m->cur ? COL_TEXT_FG : COL_DIM_FG, BG_DEFAULT, 0, 16);
        draw_raw(r, y, x + 18, b, COL_TEXT_FG, BG_DEFAULT, ATTR_BOLD, 14);
        if (i == m->cur) draw_text(r, y, x + 18 + (int)fd_cols(b), "▏", COL_ACCENT, BG_DEFAULT, 0, 1);
    }
    draw_wrap(r, fy + 14, x, 35, 4, m->msg, m->bad ? COL_DANGER_FG : COL_WARN_FG, ATTR_BOLD);
    draw_text(r, fy + 19, x, "Enter save   Esc cancel", COL_DIM_FG, BG_DEFAULT, 0, 35);
}

static void draw_form(TuiRenderer *r, const TuiForm *m) {
    if (strcmp(m->op, "!phone") == 0) { draw_phone(r, m); return; }
    const int w = r->cols >= 90 ? 84 : r->cols - 6;
    const int h = m->n + 6;
    int fx, fy;
    char b[600];
    draw_dialog(r, w, h, T(m->title), &fx, &fy);
    for (int i = 0; i < m->n; i++) {
        const FormField *f = &m->f[i];
        const bool cur = i == m->cur;
        const int y = fy + 1 + i, vx = fx + 18;
        const uint32_t bg = draw_row_bg(r, y, fx, w, cur);
        snprintf(b, sizeof(b), "%s%s", T(f->label), f->need && !f->val[0] ? " *" : "");
        draw_text(r, y, fx + 2, b, cur ? COL_TEXT_FG : COL_DIM_FG, bg, 0, 15);
        /* a long value shows its end, where the typing happens */
        const char *v = f->val;
        const int room = w - 22;
        while (*v && (int)fd_cols(v) > room) (void)fd_utf8(&v);
        size_t n = 0;
        if (f->type == 's')
            for (b[0] = '\0'; n / 3 < strlen(f->val) && fd_chat_sbadd(b, sizeof(b), &n, "•");) {}
        else if (f->type == 'c') snprintf(b, sizeof(b), cur ? "‹ %s ›" : "%s", T(v));
        else snprintf(b, sizeof(b), "%s", v);
        const int vw = (int)fd_cols(b);
        draw_raw(r, y, vx, b, COL_TEXT_FG, bg, cur ? ATTR_BOLD : 0, room + 1);
        if (cur && f->type != 'c')
            draw_text(r, y, vx + vw, "▏", COL_ACCENT, bg, 0, 1);
    }
    const int y = fy + m->n + 2;
    if (m->n)
        draw_text(r, y, fx + 2, field_hint(&m->f[m->cur], b, sizeof(b)), COL_DIM_FG, BG_DEFAULT, 0, w - 4);
    draw_wrap(r, m->n ? y + 1 : fy + 1, fx + 2, w - 4,
              m->n ? 2 : 4, m->msg, m->bad ? COL_DANGER_FG : COL_WARN_FG, m->n ? ATTR_BOLD : 0);
    draw_text(r, fy + h - 1, fx + 2, m->n == 0 ? "Enter yes   Esc no" : m->n == 1 ? "Enter save   Esc cancel"
                          : "Enter next or save   ↑ ↓ move   ← → change   Ctrl+S save   Esc cancel",
              COL_DIM_FG, BG_DEFAULT, 0, w - 3);
}
