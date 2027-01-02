/* The operations of the agent on the clinic's records: k_sql (one line each) and those with rules.
 *
 * A part of fd_agent.c, which includes it: not compiled by itself. */

/* ------------------------------ operations ----------------------------- */

/* Plain-SQL operations. args is documentation, whitelist and required-check
 * in one: "name" is required, "name?" optional. ask = a person must approve
 * even on autopilot (money, and facts only a human can attest). */
typedef struct {
    const char *op, *args, *sql;
    bool ask;
} SqlOp;

#define CENTS(x) "CAST(round(:" x "*100) AS INTEGER)"

static const SqlOp k_sql[] = {
    { "add_note", "patient_id author body",
      "INSERT INTO clinical_notes(patient_id,author,body) VALUES(:patient_id,:author,:body)", false },
    { "add_treatment", "patient_id code descr? tooth? surfaces? fee_dollars? phase?",
      "INSERT INTO treatments(patient_id,code,descr,tooth,surfaces,fee_cents,"
      "phase) VALUES(:patient_id,:code,coalesce(:descr,''),:tooth,:surfaces,"
      "coalesce(" CENTS("fee_dollars") ",0),coalesce(:phase,1))", false },
    { "set_treatment", "id status",
      "UPDATE treatments SET status=:status WHERE treatment_id=:id", false },
    { "post_ledger", "patient_id kind amount_dollars memo? treatment_id?",
      /* charges raise the balance; the other kinds always lower it, except a
       * negative adjustment amount, which raises it */
      "INSERT INTO ledger(patient_id,kind,amount_cents,memo,treatment_id) "
      "SELECT :patient_id,:kind,CASE WHEN :kind='charge' THEN 1 ELSE -1 END*"
      CENTS("amount_dollars") ",coalesce(:memo,''),:treatment_id "
      "WHERE :amount_dollars+0>0 OR :kind='adjustment'", true },
    { "add_claim", "patient_id payer amount_dollars codes? note?",
      "INSERT INTO claims(patient_id,payer,amount_cents,codes,note) "
      "VALUES(:patient_id,:payer," CENTS("amount_dollars") ",coalesce(:codes,''),"
      "coalesce(:note,''))", false },
    { "set_claim", "id status note?",
      "UPDATE claims SET status=:status, note=coalesce(:note,note), "
      "updated_utc=unixepoch() WHERE claim_id=:id", true },
    { "add_recall", "patient_id due_date kind?",
      "INSERT INTO recalls(patient_id,due_date,kind) "
      "VALUES(:patient_id,:due_date,coalesce(:kind,'prophy'))", false },
    { "set_recall", "id status due_date?",
      "UPDATE recalls SET status=:status, due_date=coalesce(:due_date,due_date) WHERE recall_id=:id", false },
    { "add_task", "title due_date? patient_id?",
      "INSERT INTO tasks(title,due_date,patient_id) VALUES(:title,:due_date,:patient_id)", false },
    { "set_task", "id done",
      "UPDATE tasks SET done=:done WHERE task_id=:id", false },
    /* Every conversation begins with them from then on: a person says yes to each */
    { "remember", "title",
      "INSERT INTO memory(title) VALUES(trim(:title)) ON CONFLICT(title) DO UPDATE SET made_utc=unixepoch()", true },
    { "forget", "id",
      "DELETE FROM memory WHERE memory_id=:id", true },
    /* Fields left out keep their value; without qty nothing new is created, so
     * a misspelt name cannot turn into an empty item. */
    { "set_stock", "item qty? unit? category? reorder_at? target? expires? supplier? cost_dollars?",
      "INSERT INTO inventory(item,qty,unit,category,reorder_at,target,expires,"
      "supplier,cost_cents) SELECT trim(:item),coalesce(:qty,0),coalesce(:unit,"
      "'each'),coalesce(:category,''),coalesce(:reorder_at,0),coalesce(:target,"
      "0),nullif(:expires,''),coalesce(:supplier,''),coalesce("
      CENTS("cost_dollars") ",0) WHERE :qty IS NOT NULL OR EXISTS(SELECT 1 FROM "
      "inventory WHERE item=trim(:item)) ON CONFLICT(item) DO UPDATE SET "
      "qty=coalesce(:qty,qty), unit=coalesce(:unit,unit), "
      "category=coalesce(:category,category), "
      "reorder_at=coalesce(:reorder_at,reorder_at), "
      "target=coalesce(:target,target), expires=CASE WHEN :expires IS NULL "
      "THEN expires ELSE nullif(:expires,'') END, "
      "supplier=coalesce(:supplier,supplier), "
      "cost_cents=coalesce(" CENTS("cost_dollars") ",cost_cents)", true },
    /* expires is the earliest date on the shelf. A count and a delivery ask: two
     * models saved the stock alert as if somebody had counted */
    { "receive_stock", "item qty expires?",
      "UPDATE inventory SET expires=CASE WHEN qty=0 OR expires IS NULL THEN "
      "nullif(:expires,'') WHEN coalesce(:expires,'')='' THEN expires ELSE "
      "min(expires,:expires) END, "
      "qty=qty+:qty WHERE item=trim(:item) AND :qty+0>0", true },
    { "use_stock", "item qty",
      "UPDATE inventory SET qty=qty-:qty WHERE item=trim(:item) AND :qty+0>0",
      false },
    { "rename_stock", "item new_name",
      "UPDATE inventory SET item=trim(:new_name) WHERE item=trim(:item)", false },
    { "delete_stock", "item",
      "DELETE FROM inventory WHERE item=trim(:item)", true },
    { "set_kit", "code item qty",
      "INSERT INTO stock_kits(code,item,qty) VALUES(upper(trim(:code)),"
      "trim(:item),:qty) ON CONFLICT DO UPDATE SET qty=excluded.qty", false },
    { "delete_kit", "code item",
      "DELETE FROM stock_kits WHERE code=trim(:code) AND item=trim(:item)",
      false },
    { "set_provider", "provider_id name role",
      "INSERT INTO providers VALUES(:provider_id,:name,:role) ON CONFLICT("
      "provider_id) DO UPDATE SET name=excluded.name, role=excluded.role",
      false },
    { "add_referral", "patient_id specialty notes? urgent?",
      "INSERT INTO referrals(patient_id,specialty,notes,urgent) SELECT "
      "patient_id,:specialty,coalesce(:notes,''),coalesce(:urgent,0) "
      "FROM patients WHERE patient_id=:patient_id", false },
};

/* A model that is refused a field likes to leave it out, and then books the
 * usual room instead of the one that was asked for. */
#define UNKNOWN "unknown field %.30s: give it its right name, do not leave it out"
/* how every "no" to an outside model begins */
#define FEW "an outside model gets only names and visit times"

/* Operations that go through the domain layer's state machines. */
static const char k_domain_help[] =
    "set_coverage: patient_id payer member_id? group_id? plan_year? active? "
    "in_network? remaining_max_dollars? remaining_deductible_dollars? "
    "waiting_days? ref_code? "
    "verified?\n"
    "set_insurance: id?(appt) patient_id? status(UNVERIFIED|TENTATIVE|VERIFIED|INACTIVE)\n"
    "set_preauth: id(appt) required? approved? waiver_signed?\n"
    "set_referral: id status(SENT|CONTACTED|BOOKED|RETURNED|AT_RISK)\n"
    "queue_message: id(appt) kind(sms|edi) text\n"
    "perio: patient_id tooth(1-32) exam_date? ppd? gm? bop? plaque? supp? "
    "(arrays of 6 for sites MB,B,DB,ML,L,DL; null = not recorded) status?"
    "(0 present,1 missing,2 unerupted,3 excluded,4 implant) mobility?(0-3) "
    "furcation?(0-3, molars) pi_d? pi_f? pi_m? pi_l?(0-3)\n";

static const char k_record_help[] =
    "add_patient: name(Last, First) phone? dob? allergies?\n"
    "update_patient: patient_name|id set{name|phone|dob|allergies} clear?[..]\n"
    "rename_patient: from to\n"
    "delete_patient: patient_name|id (visits, insurance, referrals, recalls and "
    "tasks go with it)\n"
    "add_appointment: patient_name|patient_id date time operatory?(chair) provider? "
    "duration_min? procedure? est_dollars?\n"
    "update_appointment: patient_name|id and what changes: date? time? "
    "operatory? provider? duration_min? procedure? est_dollars?\n"
    "set_status: patient_name|id status(BOOKED|ARRIVED|INTAKE_READY|IN_CHAIR|CHECKOUT|"
    "COMPLETED|NO_SHOW|CANCELED = the new one)\n"
    "delete_appointment: patient_name|id\n";

static bool j_num(const JNode *o, const char *k, double *out) {
    const JNode *v = jd_get(o, k);
    if (v && v->type == JJ_BOOL) { *out = v->b ? 1 : 0; return true; }
    return jd_as_num(v, out);
}

static const char *j_str(const JNode *o, const char *k) {
    const JNode *v = jd_get(o, k);
    return jd_is_str(v) ? v->s : NULL;
}

/* Whole number in [lo, hi]; doubles outside int range never get cast. */
static bool j_int(const JNode *o, const char *k, double lo, double hi, int64_t *out) {
    double d;
    if (!j_num(o, k, &d) || !(d >= lo && d <= hi) || d != floor(d)) return false;
    *out = (int64_t)d;
    return true;
}

static FdStatus op_sql(FdStore *store, const SqlOp *so, const JNode *o, char *res, size_t cap) {
    FdBind b[MAX_PARAMS];
    size_t n = 0;
    char args[160];
    snprintf(args, sizeof(args), "%s", so->args);
    char *save = NULL;
    static char names[MAX_PARAMS][24], params[MAX_PARAMS][24];
    double big;
    for (char *t = strtok_r(args, " ", &save); t && n < MAX_PARAMS; t = strtok_r(NULL, " ", &save)) {
        size_t l = strlen(t);
        bool opt = t[l - 1] == '?';
        if (opt) t[l - 1] = '\0';
        snprintf(names[n], sizeof(names[n]), "%s", t);
        snprintf(params[n], sizeof(params[n]), "%s", t);
        FdBind *x = &b[n];
        memset(x, 0, sizeof(*x));
        x->name = params[n];
        x->t = 'n';
        const JNode *v = jd_get(o, t);
        /* Money names its unit: a bare "amount" beside *_cents tables got a
         * $50 payment posted as $5000. x_cents is taken for x_dollars. */
        char cents[32] = "";
        const char *unit = strstr(t, "_dollars");
        if (unit) snprintf(cents, sizeof(cents), "%.*s_cents", (int)(unit - t), t);
        if (unit && !v && j_num(o, cents, &x->r)) {
            x->t = 'r';
            x->r /= 100.0;
            snprintf(names[n], sizeof(names[n]), "%.23s", cents); /* whitelist */
        } else if (unit && v && v->type != JJ_NULL && !j_num(o, t, &x->r)) {
            snprintf(res, cap, "%s must be a number", t);
            return FD_ERR_ARG;
        } else if (v && v->type == JJ_STR) {
            x->t = 's';
            x->s = v->s;
        } else if (j_num(o, t, &x->r)) {
            bool whole = x->r == floor(x->r) && fabs(x->r) < 9e15;
            x->t = whole ? 'i' : 'r';
            if (whole) x->i = (int64_t)x->r;
        } else if (v && v->type != JJ_NULL) {
            snprintf(res, cap, "%s must be a string or number", t);
            return FD_ERR_ARG;
        } else if (!opt) {
            snprintf(res, cap, "%s needs %s", so->op, t);
            return FD_ERR_ARG;
        }
        /* One amount too long for its column breaks every sum over it. */
        if ((j_num(o, t, &big) || (x->t == 'r' && (big = x->r, true))) && !(fabs(big) < 1e9)) {
            snprintf(res, cap, "%s is too large", t);
            return FD_ERR_ARG;
        }
        n++;
    }
    for (size_t i = 0; i < o->n_keys; i++) { /* a typo must not be dropped */
        bool known = strcmp(o->keys[i], "op") == 0;
        for (size_t j = 0; !known && j < n; j++)
            known = strcmp(o->keys[i], names[j]) == 0;
        if (!known) {
            snprintf(res, cap, UNKNOWN, o->keys[i]);
            return FD_ERR_ARG;
        }
    }
    int64_t id = 0;
    char err[200];
    FdStatus st = fd_store_exec(store, so->sql, b, n, &id, err, sizeof(err));
    /* Stock answers with what is on the shelf now, so running low is seen at
     * the moment it happens. */
    const bool kit = strstr(so->op, "_kit") != NULL;
    const char *item = kit || strstr(so->op, "_stock") ? j_str(o, "item") : NULL;
    char line[256] = "";
    if (st != FD_OK) {
        bool have = item && fd_stock_line(store, item, line, sizeof(line));
        bool none = st == FD_ERR_NOT_FOUND;
        if (item && !have && (none || kit)) snprintf(res, cap, "%s", line);
        else if (have && !kit)
            snprintf(res, cap, "%s. %s", none ? "qty must be above 0" : err, line);
        else snprintf(res, cap, "%s", err);
        return st;
    }
    if (item && strcmp(so->op, "delete_stock") != 0) {
        const char *now = j_str(o, "new_name");
        fd_stock_line(store, now ? now : item, line, sizeof(line));
        snprintf(res, cap, "ok, %s", line);
        return FD_OK;
    }
    double usd = 0;
    if (j_num(o, "amount_cents", &usd)) usd /= 100.0;
    else j_num(o, "amount_dollars", &usd);
    if (usd != 0) { /* say the sum back, so nobody reports another one */
        snprintf(res, cap, "ok, id %lld, $%.2f", (long long)id, usd);
    } else if (strncmp(so->op, "add_", 4) == 0) {
        snprintf(res, cap, "ok, id %lld", (long long)id);
    } else {
        snprintf(res, cap, "ok");
    }
    return FD_OK;
}

static FdStatus op_perio(FdStore *store, const JNode *o, char *res, size_t cap) {
    static const char *const SITE[] = { "ppd", "gm", "bop", "plaque", "supp" };
    static const char *const TOOTH[] = { "status", "mobility", "furcation",
                                         "pi_d", "pi_f", "pi_m", "pi_l" };
    int64_t pid, tooth, v;
    if (!j_int(o, "patient_id", 1, 9e15, &pid) || !j_int(o, "tooth", 1, 32, &tooth)) {
        snprintf(res, cap, "perio needs patient_id and tooth 1-32");
        return FD_ERR_ARG;
    }
    const char *date = j_str(o, "exam_date");
    int wrote = 0;
    for (size_t f = 0; f < 5; f++) {
        const JNode *arr = jd_get(o, SITE[f]);
        if (!arr || arr->type == JJ_NULL) continue;
        if (arr->type != JJ_ARR || arr->n_items != 6) {
            snprintf(res, cap, "%s must be an array of 6", SITE[f]);
            return FD_ERR_ARG;
        }
        for (int s = 0; s < 6; s++) {
            const JNode *it = arr->items[s];
            if (it->type == JJ_NULL) continue;
            double d = it->type == JJ_BOOL ? (it->b ? 1 : 0) : it->num;
            if ((it->type != JJ_NUM && it->type != JJ_BOOL) || d != floor(d) || fabs(d) > 50) {
                snprintf(res, cap, "%s: whole numbers or null only", SITE[f]);
                return FD_ERR_ARG;
            }
            FdStatus st = fd_perio_set(store, pid, date, (int)tooth, s, SITE[f], (int)d, res, cap);
            if (st != FD_OK) return st;
            wrote++;
        }
    }
    for (size_t f = 0; f < 7; f++) {
        const JNode *n = jd_get(o, TOOTH[f]);
        if (!n || n->type == JJ_NULL) continue;
        if (!j_int(o, TOOTH[f], -50, 50, &v)) {
            snprintf(res, cap, "%s must be a whole number", TOOTH[f]);
            return FD_ERR_ARG;
        }
        FdStatus st = fd_perio_set(store, pid, date, (int)tooth, -1, TOOTH[f], (int)v, res, cap);
        if (st != FD_OK) return st;
        wrote++;
    }
    if (wrote == 0) {
        snprintf(res, cap, "nothing to record");
        return FD_ERR_ARG;
    }
    snprintf(res, cap, "ok, tooth %d: %d value(s)", (int)tooth, wrote);
    return FD_OK;
}

static int name_index(const char *s, const char *const *names, int n) {
    for (int i = 0; s && i < n; i++)
        if (strcmp(s, names[i]) == 0) return i;
    return -1;
}

static const char *const INS_NAMES[] = { "UNVERIFIED", "TENTATIVE", "VERIFIED",
                                         "INACTIVE" };
static const char *const VISIT_NAMES[] = { "BOOKED", "ARRIVED", "INTAKE_READY", "IN_CHAIR", "CHECKOUT", "COMPLETED",
                                           "NO_SHOW", "CANCELED" };
static const char *const REF_NAMES[] = { "DRAFT", "SENT", "CONTACTED", "BOOKED",
                                         "RETURNED", "AT_RISK" };

/* The help line doubles as each domain operation's field whitelist. */
static const char *help_line(const char *text, const char *op) {
    size_t l = strlen(op);
    for (const char *p = text; *p; p = strchr(p, '\n') + 1)
        if (strncmp(p, op, l) == 0 && p[l] == ':') return p + l + 1;
    return NULL;
}

static bool help_has(const char *help, const char *field) {
    size_t l = strlen(field), end = strcspn(help, "\n");
    for (const char *p = help; (p = strstr(p, field)) && p < help + end; p++)
        if (p[-1] == ' ' && strchr(" ?(\n", p[l])) return true;
    return false;
}

/* *known=false when op is not a domain operation. */
static int visits_of(FdStore *store, fd_id_t patient, bool today, char *out, size_t cap);
static FdStatus op_domain(FdStore *store, const char *op, const JNode *o,
                          bool *known, char *res, size_t cap) {
    int64_t id = 0;
    double d;
    FdStatus st;
    *known = true;
    const char *help = help_line(k_domain_help, op);
    if (!help) {
        *known = false;
        return FD_ERR_ARG;
    }
    for (size_t i = 0; i < o->n_keys; i++) { /* reject typos and wrong types */
        static const char *const NUM[] = { "plan_year", "active", "in_network",
            "remaining_max_dollars", "remaining_deductible_dollars", "waiting_days", "verified",
            "required", "approved", "waiver_signed" };
        const char *k = o->keys[i];
        if (strcmp(k, "op") == 0) continue;
        if (!help_has(help, k)) {
            snprintf(res, cap, UNKNOWN, k);
            return FD_ERR_ARG;
        }
        if (name_index(k, NUM, 10) >= 0 && o->vals[i]->type != JJ_NULL && !j_num(o, k, &d)) {
            snprintf(res, cap, "%s must be a number or true/false", k);
            return FD_ERR_ARG;
        }
    }
    if (strcmp(op, "perio") == 0) return op_perio(store, o, res, cap);

    if (strcmp(op, "set_coverage") == 0) {
        Patient p;
        Coverage c;
        if (!j_int(o, "patient_id", 1, 9e15, &id) || fd_patient_get(store, id, &p) != FD_OK) {
            snprintf(res, cap, "patient_id not found");
            return FD_ERR_NOT_FOUND;
        }
        if (fd_cov_get(store, id, &c) != FD_OK) {
            memset(&c, 0, sizeof(c));
            c.patient_id = id;
        }
        const struct { const char *key; char *to; size_t cap; } T[] = {
            { "payer", c.payer_name, sizeof(c.payer_name) },
            { "member_id", c.member_id, sizeof(c.member_id) },
            { "group_id", c.group_id, sizeof(c.group_id) },
            { "ref_code", c.ref_code, sizeof(c.ref_code) } };
        for (size_t i = 0; i < 4; i++) {
            const char *s = j_str(o, T[i].key);
            if (s && strlen(s) >= T[i].cap) { /* a cut number is a wrong number */
                snprintf(res, cap, "%s is longer than %zu characters", T[i].key, T[i].cap - 1);
                return FD_ERR_ARG;
            }
            if (s) snprintf(T[i].to, T[i].cap, "%s", s);
        }
        if (!c.payer_name[0]) {
            snprintf(res, cap, "set_coverage needs payer");
            return FD_ERR_ARG;
        }
        int64_t v;
        if (j_int(o, "plan_year", 2000, 2100, &v)) c.plan_year = (uint16_t)v;
        if (j_int(o, "waiting_days", 0, 3650, &v)) c.waiting_period_days = (uint16_t)v;
        if (j_num(o, "active", &d)) c.active = d != 0;
        if (j_num(o, "in_network", &d)) c.in_network = d != 0;
        static const char *const LEFT[] = { "remaining_max_dollars", "remaining_deductible_dollars" };
        for (int i = 0; i < 2; i++) {
            const JNode *left = jd_get(o, LEFT[i]);
            if (!left || left->type == JJ_NULL) continue;
            if (!j_num(o, LEFT[i], &d) || !(d >= 0 && d < 1e9)) {
                snprintf(res, cap, "%s must be a number from 0 to 999999999", LEFT[i]);
                return FD_ERR_ARG;
            }
            *(i ? &c.remaining_deductible_cents : &c.remaining_max_cents) = (fd_cents_t)llround(d * 100);
        }
        if (j_num(o, "verified", &d) && d != 0)
            c.last_verified_utc = (fd_utc_t)time(NULL);
        st = fd_coverage_update(store, &c, c.row_version, s_actor);
    } else if (strcmp(op, "set_insurance") == 0 || strcmp(op, "set_preauth") == 0) {
        Appointment a;
        char open[400];
        if (strcmp(op, "set_insurance") == 0 && !jd_get(o, "id") && j_int(o, "patient_id", 1, 9e15, &id) &&
            visits_of(store, id, false, open, sizeof(open)) > 1) { /* "1 at 2026-12-30 09:00 ARRIVED; 6 at ..." */
            const int to = name_index(j_str(o, "status"), INS_NAMES, 4);
            const char *const day = strstr(open, " at ") + 4;
            size_t n = 0;
            st = to < 0 ? FD_ERR_ARG : FD_OK;
            for (const char *p = open; st == FD_OK && p; p = strstr(p, "; "), p = p ? p + 2 : NULL) {
                if (strncmp(strstr(p, " at ") + 4, day, 10) != 0 || (st = fd_appt_get(store, strtoll(p, NULL, 10), &a)) != FD_OK ||
                    a.ins_state == (InsuranceState)to) continue;
                st = fd_ins_transition(store, a.appt_id, a.row_version, (InsuranceState)to, s_actor);
            }
            fd_chat_sbadd(res, cap, &n, st == FD_OK ? "ok: insurance %s for all visits of %.10s" : to < 0
                          ? "status must be UNVERIFIED, TENTATIVE, VERIFIED or INACTIVE" : "insurance not changed to %s for the visits of "
                          "%.10s", INS_NAMES[to < 0 ? 0 : to], day);
            return st;
        }
        if (!j_int(o, "id", 1, 9e15, &id) || fd_appt_get(store, id, &a) != FD_OK) {
            snprintf(res, cap, "appointment id not found");
            return FD_ERR_NOT_FOUND;
        }
        if (strcmp(op, "set_insurance") == 0) {
            int to = name_index(j_str(o, "status"), INS_NAMES, 4);
            if (to < 0) {
                snprintf(res, cap, "status must be UNVERIFIED, TENTATIVE, VERIFIED or INACTIVE");
                return FD_ERR_ARG;
            }
            st = fd_ins_transition(store, id, a.row_version, (InsuranceState)to, s_actor);
        } else {
            if (j_num(o, "required", &d)) a.preauth_required = d != 0;
            if (j_num(o, "approved", &d)) a.preauth_approved = d != 0;
            if (j_num(o, "waiver_signed", &d)) a.financial_waiver_signed = d != 0;
            st = fd_appt_update(store, &a, a.row_version);
        }
    } else if (strcmp(op, "set_referral") == 0) {
        Referral r;
        int to = name_index(j_str(o, "status"), REF_NAMES, 6);
        if (!j_int(o, "id", 1, 9e15, &id) || fd_ref_get(store, id, &r) != FD_OK || to < 0) {
            snprintf(res, cap, "needs a known referral id and a valid status");
            return FD_ERR_ARG;
        }
        st = fd_referral_transition(store, id, r.row_version, (ReferralState)to, s_actor);
    } else if (strcmp(op, "queue_message") == 0) {
        Appointment a;
        const char *kind = j_str(o, "kind"), *text = j_str(o, "text");
        bool sms = kind && strcmp(kind, "sms") == 0;
        if (!j_int(o, "id", 1, 9e15, &id) || !text || !text[0] ||
            strlen(text) > 255 || (!sms && !(kind && strcmp(kind, "edi") == 0)) ||
            fd_appt_get(store, id, &a) != FD_OK) {
            snprintf(res, cap, "needs a known appointment id, kind sms|edi and text up to 255 bytes");
            return FD_ERR_ARG;
        }
        st = fd_outbox_enqueue(store, sms ? 2 : 1, id, text);
        if (st == FD_OK) {
            snprintf(res, cap, "queued in the outbox, NOT sent yet");
            return FD_OK;
        }
    } else {
        *known = false;
        return FD_ERR_ARG;
    }
    if (st == FD_OK) snprintf(res, cap, "ok");
    else snprintf(res, cap, "%s", fd_status_str(st));
    return st;
}

/* The tables say operatory_id where act says operatory, and everybody says chair: all are understood. */
static const char *act_key(const JNode *o, size_t i) {
    static const char *const TWIN[][2] = { { "chair", "operatory" }, { "operatory_id", "operatory" }, { "appt_id", "id" },
        { "provider_id", "provider" }, { "procedure_code", "procedure" } };
    for (size_t t = 0; t < sizeof(TWIN) / sizeof(TWIN[0]); t++)
        if (strcmp(o->keys[i], TWIN[t][0]) == 0 && !jd_get(o, TWIN[t][1])) return TWIN[t][1];
    return o->keys[i];
}

/* The appointment book is all that an outside model may touch. What is not named
 * here is refused, or it could ask by way of expect{status}. */
static bool few_op(const JNode *o, const char *op, char *res, size_t cap) {
    static const char *const MAY[] = { "op", "id", "appt_id", "patient_id", "patient_name", "name",
        "set", "expect", "date", "time", "chair", "operatory", "operatory_id", "provider", "provider_id",
        "duration_min", "procedure", "procedure_code", "status" };
    bool ok = help_line(k_record_help, op) != NULL;
    for (size_t i = 0; ok && i < o->n_keys; i++) {
        const JNode *v = o->vals[i];
        ok = name_index(o->keys[i], MAY, (int)(sizeof(MAY) / sizeof(MAY[0]))) >= 0;
        for (size_t k = 0; ok && v->type == JJ_OBJ && k < v->n_keys; k++) ok = strcmp(v->keys[k], "name") == 0;
    }
    if (!ok) snprintf(res, cap, FEW " and may change nothing else. The user does this in FrontDesk");
    return ok;
}

/* What an outside model hears of a change; the person sees the whole of it. */
static void few_result(char *out, size_t cap, bool ok) {
    static const char *const MAY[] = { FEW, "declined", "could not be shown", "have changed since",
        "name mismatch", "must carry expect.name", "not found", "no patient named", "several patients are named", "patient_name must",
        "a patient needs a name", "date and time", "date must be", "time must be", "duration_min must",
        "operatory must be", "provider must be", "unknown field", "unknown op", "unknown status",
        "missing required field", "op requires", "must be a", "needs a 'set'", "has no changes",
        "has several visits", "has no open visit",
        "each operation needs", "ops must be", "database is busy", "not valid JSON" };
    const char *const next = strstr(out, "next free that day: ");
    char b[160];
    if (ok) { /* "1 set_status: appt #5: BOOKED -> CANCELED", "... booked (2026-12-30 ...": up to there */
        char *w = out;
        for (char *p = out; *p;) {
            const size_t n = strcspn(p, "\n");
            size_t k = strcspn(p, "(\n"), c = strcspn(p, ":\n") + 1;
            if (c < n && c + strcspn(p + c, ":\n") < k) k = c + strcspn(p + c, ":\n");
            while (k && p[k - 1] == ' ') k--;
            const bool more = p[n] == '\n';
            memmove(w, p, k);
            w += k;
            if (more) *w++ = '\n';
            p += n + more;
        }
        *w = '\0';
        return;
    }
    if (strstr(out, "is taken then")) {
        snprintf(b, sizeof(b), "That time is taken%s%.5s. Nothing was applied.",
                 next ? "; next free that day: " : "", next ? next + 20 : "");
        snprintf(out, cap, "%s", b);
        return;
    }
    for (size_t i = 0; !strstr(out, "REFUSED") && i < sizeof(MAY) / sizeof(MAY[0]); i++)
        if (strstr(out, MAY[i])) return;
    snprintf(out, cap, "The program does not allow this change; the user sees the reason. Nothing was applied.");
}

/* Every text of an operation, as it will be stored. What it expects is only
 * compared, with what may be stored already. "NULL" is how small models leave a field out. */
/* Noon of today, tomorrow or the next "friday"; 0 = another word. Small models count days wrong. */
static fd_utc_t day_word(const char *s) {
    char name[40];
    for (int d = 0; s && d < 8; d++) {
        const fd_utc_t noon = fd_local_day((fd_utc_t)time(NULL), d) + 43200;
        if (strcasecmp(s, d == 0 ? "today" : d == 1 ? "tomorrow" : "") == 0 ||
            (d && strcasecmp(s, fd_local_fmt(noon, "%A", name, sizeof(name))) == 0)) return noon;
    }
    return 0;
}

static void scrub_all(JNode *n) {
    if (n->type == JJ_STR && n->s) fd_scrub(n->s);
    if (n->type == JJ_STR && n->s && strcasecmp(n->s, "null") == 0) n->type = JJ_NULL;
    for (size_t i = 0; i < n->n_items; i++) scrub_all(n->items[i]);
    for (size_t i = 0; i < n->n_keys; i++) {
        JNode *const v = n->vals[i];
        for (char *u = v->type == JJ_STR && strcmp(n->keys[i], "item") == 0 ? v->s : NULL; u && (u = strchr(u, '_')) != NULL;)
            *u = ' '; /* a 2B model counted "face_masks", and then there were two of them */
        const fd_utc_t day = v->type == JJ_STR && strstr(n->keys[i], "date") ? day_word(v->s) : 0;
        char *s = day ? (char *)realloc(v->s, 16) : NULL, is[24] = "";
        if (s) fd_local_fmt(day, "%Y-%m-%d", v->s = s, 16);
        if (v->type == JJ_STR) meant(n->keys[i], v->s, is);
        if (is[0] && (s = (char *)realloc(v->s, 64)) != NULL) { /* and the plan shows what is saved */
            v->s = s;
            v->raw_len = (size_t)snprintf(s + 32, 32, "\"%s\"", strcpy(s, is));
            v->raw = s + 32;
        }
        if (strcmp(n->keys[i], "expect") != 0) scrub_all(v);
    }
}
