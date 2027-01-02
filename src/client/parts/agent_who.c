/* How a name becomes a patient's number, and what one operation does.
 *
 * A part of fd_agent.c, which includes it: not compiled by itself. */

/* ---- who is meant ----
 * A small model has the name from the request and gets lost on the way to the numbers. So a
 * name does wherever an operation wants one: its words in any order, "Jane Doe" or "Doe, Jane". */

/* A condition for each word of a name; whole = no parts of words. false: too long */
static bool by_name(const char *name, bool whole, const char *join, char *out, size_t cap) {
    size_t n = 0;
    out[0] = '\0';
    for (const char *p = name; *p;) {
        char w[160];
        size_t k = 0;
        for (; *p && !strchr(" ,.;%_\t\n", *p); p++) {
            if (k + 2 >= sizeof(w)) continue; /* both quotes or none: one alone ends the text, and SQL follows */
            w[k++] = *p;
            if (*p == '\'') w[k++] = '\'';
        }
        w[k] = '\0';
        if (k && !fd_chat_sbadd(out, cap, &n, whole ? "%s' '||replace(p.name,',',' ')||' ' LIKE '%% %s %%'"
                                                    : "%sp.name LIKE '%%%s%%'", n ? join : "", w)) return false;
        p += strspn(p, " ,.;%_\t\n");
    }
    return true;
}

/* The rows of a query with one column as "a; b; c"; how many there are. */
static int listed(FdStore *store, const char *sql, char *out, size_t cap) {
    char got[900];
    int n = 0;
    size_t w = 0;
    out[0] = '\0';
    if (fd_store_query(store, sql, false, got, sizeof(got)) != FD_OK) return 0;
    for (char *l = strchr(got, '\n'); l && l[1] && l[1] != '('; l = strchr(l + 1, '\n'), n++)
        fd_chat_sbadd(out, cap, &w, "%s%.*s", n ? "; " : "", (int)strcspn(l + 1, "\n"), l + 1);
    return n;
}

/* The patients that a name fits: "1001 Doe, Jane; 1007 Doe, John" */
static int called(FdStore *store, const char *name, bool whole, const char *join, char *out, size_t cap) {
    char like[900], sql[1100];
    out[0] = '\0';
    if (!by_name(name, whole, join, like, sizeof(like)) || !like[0]) return 0;
    snprintf(sql, sizeof(sql), "SELECT p.patient_id||' '||p.name FROM patients p WHERE %s ORDER BY p.name LIMIT 6", like);
    return listed(store, sql, out, cap);
}

/* Who may be meant by a name that is nobody's: "Jane Deo" -> "1001 Doe, Jane"; else those with a part of it. */
static int similar(FdStore *store, const char *name, char *out, size_t cap) {
    char sql[700], w[330];
    size_t k = 0;
    for (const char *p = name; *p && k + 2 < sizeof(w); p++) {
        w[k++] = *p;
        if (*p == '\'') w[k++] = '\'';
    }
    w[k] = '\0';
    snprintf(sql, sizeof(sql), "SELECT patient_id||' '||name FROM (SELECT patient_id,name,near(name,'%s') AS n FROM patients) "
             "WHERE n IS NOT NULL ORDER BY n,name LIMIT 4", w);
    const int n = listed(store, sql, out, cap);
    return n ? n : called(store, name, true, " OR ", out, cap);
}

/* The one patient whose name stands in a text of small letters, "jane doe's" or "doe, jane": the number, or 0 for
 * nobody and for several. last: the last name alone will do, which is enough to look, not to change. */
static int s_found; /* how many it found, 2 = several */
static fd_id_t person_in(FdStore *store, const char *low, bool last, char *name, size_t cap) {
    static const char WHOLE[] = "(instr(x,' '||trim(r||' '||l)||' ') OR instr(x,' '||trim(r||' '||l)||'s ') OR "
        "instr(x,' '||f||' '||l||' ') OR instr(x,' '||f||' '||l||'s ') OR (r<>'' AND instr(x,' '||l||' '||r||' ')))";
    static const char LAST[] = "length(l)>2 AND l NOT IN('new','may','will','bill','mark','long','short','day',"
        "'young','price','cash','page','case','white','black','brown','rose','early','best','good','call','book','doctor') AND "
        "instr(x,' '||l||' ')"; /* no "doe" in "does" */
    char x[1100], sql[2400], got[400];
    size_t n = 0;
    for (const char *p = low; *p && n + 3 < sizeof(x); p++) {
        const size_t q = *p == '\'' ? 1 : strncmp(p, "\xE2\x80\x99", 3) == 0 ? 3 : 0;
        if (q && p[q] == 's' && !letter(p[q + 1])) p += q; /* 's */
        else if (q) x[n++] = '\'', x[n++] = '\'', p += q - 1;
        else if (strncmp(p, "\xD8\x9F", 2) == 0 || strncmp(p, "\xD8\x8C", 2) == 0) x[n++] = ' ', p++;
        else if (!strchr(" \t\r\n,.;:!?()\"/", *p)) x[n++] = *p;
        else if (n && x[n - 1] != ' ') x[n++] = ' ';
    }
    x[n] = '\0';
    snprintf(sql, sizeof(sql), "WITH w(x) AS (SELECT replace(' %s ',' new patient ',' ')), p AS (SELECT patient_id,name,"
             "lower(trim(substr(name,1,instr(name||',',',')-1))) AS l,lower(trim(substr(name,instr(name||',',',')+1))) AS r "
             "FROM patients), n AS (SELECT *,substr(r,1,instr(r||' ',' ')-1) AS f FROM p) "
             "SELECT patient_id||' '||name FROM n,w WHERE instr(x,l) AND l<>'' AND %s LIMIT 2", x, last ? LAST : WHOLE);
    name[0] = '\0';
    if ((s_found = listed(store, sql, got, sizeof(got))) != 1 || !strchr(got, ' ') || strpbrk(got, "\"\\<>")) return 0;
    snprintf(name, cap, "%s", strchr(got, ' ') + 1);
    return strtoll(got, NULL, 10);
}

#define STATE_OF "CASE a.visit_state WHEN 0 THEN 'BOOKED' WHEN 1 THEN 'ARRIVED' WHEN 2 THEN 'INTAKE_READY' " \
    "WHEN 3 THEN 'IN_CHAIR' WHEN 4 THEN 'CHECKOUT' WHEN 5 THEN 'COMPLETED' WHEN 6 THEN 'NO_SHOW' ELSE 'CANCELED' END"

/* Their visits that are not over: "3 at 2026-12-29 11:00 BOOKED; ..." */
static int visits_of(FdStore *store, fd_id_t patient, bool today, char *out, size_t cap) {
    char sql[800];
    snprintf(sql, sizeof(sql), "SELECT a.appt_id||strftime(' at %%Y-%%m-%%d %%H:%%M',a.start_utc,'unixepoch','localtime')%s "
             "FROM appointments a WHERE a.patient_id=%lld AND a.visit_state<5 AND date(a.start_utc,'unixepoch',"
             "'localtime')%sdate('now','localtime') ORDER BY a.start_utc LIMIT 6",
             s_few ? "" : "||' '||" STATE_OF, (long long)patient, today ? "=" : ">=");
    return listed(store, sql, out, cap);
}

/* *to = the operation with the number, and the name as it is stored, where only a name was
 * sent; NULL = it is fine as it is. Exactly one must fit: else the answer lists them. */
static char s_times[100]; /* the times in the user's words: "15:00 09:30 " */
static char s_day[11];    /* and the day, if they named one */

/* The only one of these visits with that in its line, or 0: " BOOKED" are those that have not begun. */
static fd_id_t only_one(const char *open, const char *with) {
    fd_id_t is = 0;
    for (const char *p = open; with[0] && (p = strstr(p, with)) != NULL; p++) {
        const char *from = p;
        while (from > open && from[-1] != ';') from--;
        if (is) return 0;
        is = strtoll(from, NULL, 10);
    }
    return is;
}

/* Several visits: the one whose time the user named, or 0. "Move the 9:00 to 15:00" does not mean the visit at 15:00. */
static fd_id_t of_that_time(const char *open, const char *to) {
    fd_id_t is = 0;
    for (const char *p = open; p; p = strstr(p, "; "), p = p ? p + 2 : NULL) { /* "6 at 2026-12-30 15:00 BOOKED; " */
        const char *const at = strstr(p, " at ");
        char hhmm[7];
        if (!at || strlen(at) < 20) return 0;
        snprintf(hhmm, sizeof(hhmm), "%.5s ", at + 15);
        if (!strstr(s_times, hhmm) || (to && strncmp(to, hhmm, 5) == 0)) continue;
        if (is) return 0;
        is = strtoll(p, NULL, 10);
    }
    return is;
}

static FdStatus aim(FdStore *store, const char *op, const JNode *o, FdStr *text, JNode **to, char *res, size_t cap) {
    static const char *const VISIT[] = { "set_status", "update_appointment", "delete_appointment", /* these check expect */
                                         "set_insurance", "set_preauth", "queue_message" };
    const int v = name_index(op, VISIT, 6);
    const bool visit = v >= 0, person = strcmp(op, "update_patient") == 0 || strcmp(op, "delete_patient") == 0;
    const JNode *const expect = jd_get(o, "expect");
    char whose_name[sizeof(((Patient *)0)->name)];
    const char *key = visit || person ? "id" : "patient_id", *said = "patient_name", *who = j_str(o, said);
    bool wants = visit || person || strcmp(op, "add_appointment") == 0 || strcmp(op, "perio") == 0 ||
                 strcmp(op, "set_coverage") == 0;
    for (size_t i = 0; !wants && i < sizeof(k_sql) / sizeof(k_sql[0]); i++)
        wants = strcmp(op, k_sql[i].op) == 0 && strstr(k_sql[i].args, key);
    if (!who) who = j_str(o, said = "patient");
    if (!who && (visit || strcmp(op, "delete_patient") == 0)) who = j_str(o, said = "name");
    if (!who) who = j_str(expect, said = "name");
    *to = NULL;
    Patient p = { 0 };
    int64_t num;
    if (!who && visit && j_int(o, "patient_id", 1, 9e15, &num) && fd_patient_get(store, num, &p) == FD_OK) {
        snprintf(whose_name, sizeof(whose_name), "%s", p.name);
        who = whose_name;
        said = "patient_id";
    }
    if (!wants || !who || !who[0]) return FD_OK;

    memset(&p, 0, sizeof(p));
    Appointment a = { 0 };
    double d = 0;
    fd_id_t id = 0;
    char fits[500], open[400];
    for (size_t i = 0; i < o->n_keys; i++)
        if (strcmp(act_key(o, i), key) == 0 && jd_as_num(o->vals[i], &d) && d >= 1 && d < 9e15) id = (fd_id_t)d;
    if (id && (!visit || fd_appt_get(store, id, &a) == FD_OK))
        (void)fd_patient_get(store, visit ? a.patient_id : id, &p);
    if (id && strcmp(p.name, who) == 0) {
        if (who == j_str(expect, "name")) return FD_OK;
    } else {
        const int n = called(store, who, true, " AND ", fits, sizeof(fits));
        if (n == 0)
            return snprintf(res, cap, "no patient named '%.60s'%s%s. Do not take another one and add nobody: tell the user", who,
                            similar(store, who, open, sizeof(open)) ? ", but there is " : "", open),
                   FD_ERR_NOT_FOUND;
        if (n > 1)
            return snprintf(res, cap, "several patients are named '%.60s': %s. Send %s, or ask the user which one",
                            who, fits, visit ? "the visit's id and the whole name" : key), FD_ERR_NOT_FOUND;
        const fd_id_t whose = strtoll(fits, NULL, 10);
        const char *const name = strchr(fits, ' ') + 1;
        if (visit && id == whose && !a.appt_id) id = 0; /* the patient's number for the visit's */
        if (id && (visit ? a.patient_id : p.patient_id) != whose) {
            if (visit) (void)visits_of(store, whose, false, open, sizeof(open));
            else snprintf(open, sizeof(open), "%lld", (long long)whose);
            return snprintf(res, cap, "expect.name mismatch: %s #%lld is %.60s, not %s, whose %s: %s", visit ? "visit" : "patient",
                            (long long)id, p.name[0] ? p.name : "nobody's", name, visit ? "open visits are" : "number is",
                            open[0] ? open : "none"), FD_ERR_NOT_FOUND;
        }
        (void)fd_patient_get(store, whose, &p);
        if (!id && visit) {
            const char *st = j_str(o, "status");
            const bool now = v == 0 && st && strcmp(st, "CANCELED") != 0 && strcmp(st, "BOOKED") != 0;
            fd_id_t one = 0; /* "no-show for monday" had met the visit of today */
            const bool off = v == 2 || (v == 0 && st && (strcmp(st, "NO_SHOW") == 0 || strcmp(st, "CANCELED") == 0));
            if (off && visits_of(store, whose, false, open, sizeof(open))) one = only_one(open, s_day);
            const int m = one ? 1 : visits_of(store, whose, now, open, sizeof(open));
            if (m > 1) one = of_that_time(open, j_str(o, "time"));
            if (m > 1 && !one && v == 1) one = only_one(open, " BOOKED"); /* who is here already is not moved */
            if (one) snprintf(open, sizeof(open), "%lld", (long long)one);
            else if (m > 1 && v == 3) key = "patient_id"; /* one insurance for all visits of that day */
            else if (m != 1)
                return snprintf(res, cap, m ? "%s has several visits: %s. Send \"id\": and the number of the one that is meant, or ask the user"
                                            : "%s has no open visit %s", p.name, m ? open : now ? "today" : "from today on"),
                       FD_ERR_NOT_FOUND;
            id = !one && v == 3 && m > 1 ? whose : strtoll(open, NULL, 10);
        } else if (!id) id = whose;
    }
    str_add(text, "{");
    for (size_t i = 0; i < o->n_keys; i++) {
        if (strcmp(o->keys[i], said) == 0 || strcmp(o->keys[i], "expect") == 0 || strcmp(act_key(o, i), key) == 0) continue;
        str_json(text, o->keys[i]);
        str_add(text, ":");
        str_addn(text, o->vals[i]->raw, o->vals[i]->raw_len);
        str_add(text, ",");
    }
    snprintf(fits, sizeof(fits), "\"%s\":%lld", key, (long long)id);
    str_add(text, fits);
    if (person || (visit && v < 3)) {
        const JNode *st = jd_get(expect, "status");
        str_add(text, ",\"expect\":{\"name\":");
        str_json(text, p.name);
        if (st) str_add(text, ",\"status\":");
        if (st) str_addn(text, st->raw, st->raw_len);
        str_add(text, "}");
    }
    str_add(text, "}");
    size_t pos = 0;
    if (text->oom || !(*to = json_parse_at(text->p, &pos))) return FD_ERR_ARG;
    scrub_all(*to);
    return FD_OK;
}

/* One operation inside the caller's transaction. */
static FdStatus do_op(FdStore *store, const JNode *o, bool *ask, char *res, size_t cap) {
    const char *op = j_str(o, "op");
    if (!op) {
        snprintf(res, cap, "each operation needs an \"op\" name");
        return FD_ERR_ARG;
    }
    FdStatus st = FD_ERR_ARG;
    bool known = false;
    const SqlOp *so = NULL;
    for (size_t i = 0; !so && i < sizeof(k_sql) / sizeof(k_sql[0]); i++)
        if (strcmp(op, k_sql[i].op) == 0) so = &k_sql[i];
    if (so) {
        known = true;
        *ask = *ask || so->ask;
        st = op_sql(store, so, o, res, cap);
    } else {
        st = op_domain(store, op, o, &known, res, cap);
        const char *to = j_str(o, "status");
        double v = 0;
        *ask = *ask || strcmp(op, "set_preauth") == 0 || (strcmp(op, "set_insurance") == 0 && to &&
                strcmp(to, "VERIFIED") == 0) ||
               (strcmp(op, "set_coverage") == 0 && j_num(o, "verified", &v) && v != 0);
    }
    if (known) {
        if (st == FD_OK) {
            /* fields only by name: free text stays out of the audit log */
            char act[48], det[200];
            size_t n = 0;
            det[0] = '\0';
            snprintf(act, sizeof(act), "%s_%.40s", s_actor, op);
            for (size_t i = 0; i < o->n_keys; i++) {
                const JNode *v = o->vals[i];
                if (strcmp(o->keys[i], "op") == 0) continue;
                bool shown = v->type == JJ_NUM || v->type == JJ_BOOL || strcmp(o->keys[i], "status") == 0 ||
                             strcmp(o->keys[i], "kind") == 0;
                if (!fd_chat_sbadd(det, sizeof(det), &n, shown ? "%s=%.*s " : "%s ",
                                   o->keys[i], (int)v->raw_len, v->raw)) break;
            }
            st = fd_audit_append(store, s_actor, act, det);
            if (st != FD_OK) snprintf(res, cap, "audit write failed");
        }
        return st;
    }

    /* Patient/appointment records: fd_chat's expect-guarded protocol. It
     * skips unknown fields, which would book "chair":3 into another chair. */
    static const char *const REC[] = { "op", "id", "patient_id", "patient_name",
        "name", "phone", "dob", "allergies", "set", "clear", "expect", "date",
        "time", "operatory", "provider", "duration_min", "procedure",
        "est_dollars", "status" };
    for (size_t i = 0; help_line(k_record_help, op) && i < o->n_keys; i++) {
        if (name_index(act_key(o, i), REC, (int)(sizeof(REC) / sizeof(REC[0]))) >= 0)
            continue;
        snprintf(res, cap, UNKNOWN, o->keys[i]);
        return FD_ERR_ARG;
    }
    FdChatOp c;
    char *key[32];
    JNode view = *o;
    if (o->n_keys > sizeof(key) / sizeof(key[0])) {
        snprintf(res, cap, "too many fields");
        return FD_ERR_ARG;
    }
    for (size_t i = 0; i < o->n_keys; i++) key[i] = (char *)(uintptr_t)act_key(o, i);
    view.keys = key;
    if (!fd_chat_op(&view, &c, res, cap)) return FD_ERR_ARG;
    /* what a patient must not be given is nobody's routine */
    *ask = *ask || strncmp(op, "delete_", 7) == 0 || (strcmp(op, "update_patient") == 0 &&
            ((c.clear_fields | c.set_fields) & FCHAT_F_ALLERGIES));
    return fd_chat_apply(store, &c, s_actor, res, cap);
}

static bool s_steps; /* the steps between are true: the user said so (told), or the same call came once more */
static FdStatus run_op(FdStore *store, const JNode *o, bool *ask, char *res, size_t cap);

/* A status that does not follow the present one: which steps lead there. A small model took any
 * other status and said it was done. With s_steps they are all made, each a line in the audit log. */
static FdStatus way(FdStore *store, const char *op, const JNode *o, bool *ask, char *res, size_t cap) {
    const int kind = strcmp(op, "set_status") == 0 ? 0 : strcmp(op, "set_referral") == 0 ? 1 : 2;
    const char *const *const name = kind == 0 ? VISIT_NAMES : kind == 1 ? REF_NAMES : INS_NAMES;
    const int count = kind == 0 ? 8 : kind == 1 ? 6 : 4, wish = name_index(j_str(o, "status"), name, count);
    int next[8] = { 0 }; /* the step after this one on the shortest way to wish, upwards only */
    int64_t id = 0;
    Appointment v;
    Referral r;
    Patient p = { 0 };
    size_t n = 0;
    if (wish < 0 || !j_int(o, "id", 1, 9e15, &id) || (kind == 1 ? fd_ref_get(store, id, &r) : fd_appt_get(store, id, &v)) != FD_OK ||
        (kind == 0 && fd_patient_get(store, v.patient_id, &p) != FD_OK)) return FD_ERR_INVALID_TRANSITION;
    const int was = kind == 0 ? (int)v.visit_state : kind == 1 ? (int)r.state : (int)v.ins_state;
#define CAN(f, t) (kind == 0 ? fd_visit_can((VisitState)(f), (VisitState)(t)) : kind == 1 \
                   ? fd_referral_can((ReferralState)(f), (ReferralState)(t)) : fd_ins_can((InsuranceState)(f), (InsuranceState)(t)))
    for (int f = wish - 1; f >= was; f--)
        for (int t = wish; t > f && !next[f]; t--)
            if ((t == wish || next[t]) && CAN(f, t)) next[f] = t;
    if (was == wish) return snprintf(res, cap, "ok: it is %s already", name[was]), FD_OK;
    if (wish < was || !next[was]) {
        fd_chat_sbadd(res, cap, &n, "it is %s, and %s can not follow that. What can:", name[was], name[wish]);
        for (int t = 0; t < count; t++) if (CAN(was, t)) fd_chat_sbadd(res, cap, &n, " %s", name[t]);
        fd_chat_sbadd(res, cap, &n, ". Another status is not what the user asked for: tell them and ask");
        return FD_ERR_INVALID_TRANSITION;
    }
#undef CAN
    FdStatus st = FD_OK;
    char step[400], done[200] = "";
    if (!s_steps) {
        fd_chat_sbadd(res, cap, &n, "it is %s, and %s does not follow that directly: between them comes", name[was], name[wish]);
        for (int f = next[was]; f != wish; f = next[f]) fd_chat_sbadd(res, cap, &n, " %s", name[f]);
        fd_chat_sbadd(res, cap, &n, ". If the user's words mean that this has happened too, send the same call once more: then it is all "
                      "recorded. If not, tell the user");
        return FD_ERR_INVALID_TRANSITION;
    }
    s_steps = false;
    *ask = true;
    for (int f = was; st == FD_OK && f != wish; f = next[f]) {
        FdStr t = { 0 };
        size_t pos = 0;
        snprintf(step, sizeof(step), "{\"op\":\"%s\",\"id\":%lld,\"status\":\"%s\",\"expect\":{\"name\":", op, (long long)id, name[next[f]]);
        str_add(&t, step);
        str_json(&t, p.name);
        str_add(&t, "}}");
        if (kind != 0) snprintf(step, sizeof(step), "{\"op\":\"%s\",\"id\":%lld,\"status\":\"%s\"}", op, (long long)id, name[next[f]]);
        JNode *one = t.oom ? NULL : json_parse_at(kind == 0 ? t.p : step, &pos);
        st = one ? run_op(store, one, ask, res, cap) : FD_ERR_ARG;
        jnode_free(one);
        free(t.p);
        fd_chat_sbadd(done, sizeof(done), &n, "%s%s", f == was ? "" : ", then ", name[next[f]]);
    }
    s_steps = true;
    if (st == FD_OK) snprintf(res, cap, "ok: %s -> %s", name[was], done);
    return st;
}

static FdStatus run_op(FdStore *store, const JNode *o, bool *ask, char *res, size_t cap) {
    const char *op = j_str(o, "op");
    FdStr text = { 0 };
    JNode *to = NULL;
    if (s_few && op && !few_op(o, op, res, cap)) return FD_ERR_ARG;
    for (size_t i = 0; i < o->n_keys; i++) { /* a small model booked for the patient of the example */
        const char *v = j_str(o, o->keys[i]);
        if (v && v[0] == '<' && v[strlen(v) - 1] == '>')
            return snprintf(res, cap, "%s is only the example's %.40s: send what the user said, and if they said nothing "
                            "of it, leave %s out", o->keys[i], v, o->keys[i]), FD_ERR_ARG;
    }
    const char *const from = j_str(o, "from"), *const right = j_str(o, "to");
    if (!s_few && op && strcmp(op, "rename_patient") == 0 && from && right) { /* patient_name and set.name got mixed up */
        const char *const last = strchr(right, ',') ? NULL : strrchr(right, ' ');
        const bool two = last && strchr(right, ' ') == last;
        char stored[340];
        snprintf(stored, sizeof(stored), two ? "%.160s, %.*s" : "%.160s", two ? last + 1 : right, two ? (int)(last - right) : 0, right);
        str_add(&text, "{\"op\":\"update_patient\",\"patient_name\":");
        str_json(&text, from);
        str_add(&text, ",\"set\":{\"name\":");
        str_json(&text, stored);
        str_add(&text, "}}");
        size_t pos = 0;
        JNode *const one = text.oom ? NULL : json_parse_at(text.p, &pos);
        const FdStatus done = one ? run_op(store, one, ask, res, cap) : FD_ERR_ARG;
        jnode_free(one);
        free(text.p);
        return done;
    }
    const char *const name = op && strcmp(op, "add_patient") == 0 ? j_str(o, "name")
                           : op && strcmp(op, "update_patient") == 0 ? j_str(jd_get(o, "set"), "name") : NULL;
    if (!s_few && name && strchr(name, ' ') && !strchr(name, ',') && !strstr(name, "\xd8\x8c") && strcmp(s_actor, "AGENT") == 0)
        return snprintf(res, cap, "a patient's name is written 'Last, First', with a comma: not '%.80s' but '%.80s, %.*s'", name,
                        strrchr(name, ' ') + 1, (int)(strrchr(name, ' ') - name), name), FD_ERR_ARG;
    if (!s_few && name && name[0] && strcmp(op, "update_patient") == 0 && strcmp(s_actor, "AGENT") == 0 &&
        !strpbrk(name, " ,") && !strstr(name, "\xd8\x8c")) {
        char is[500]; /* "Smith" -> "Miller" had left a patient without a first name */
        const char *const who = j_str(o, "patient_name"), *comma;
        Patient p;
        double id = 0;
        if (!j_num(o, "patient_id", &id) && who && called(store, who, true, " AND ", is, sizeof(is)) == 1) id = atof(is);
        if (id > 0 && fd_patient_get(store, (fd_id_t)id, &p) == FD_OK && (comma = strchr(p.name, ',')) != NULL)
            return snprintf(res, cap, "'%.80s' is only a part of the name. Send the whole one: '%.80s%.80s' if the last "
                            "name is new, '%.*s, %.80s' if the first name is", name, name, comma, (int)(comma - p.name), p.name, name), FD_ERR_ARG;
    }
    if (!s_few && name && strcmp(op, "add_patient") == 0 && strcmp(s_actor, "AGENT") == 0) { /* one added the same three times */
        char same[500];
        Patient p;
        const char *const phone = j_str(o, "phone"), *const dob = j_str(o, "dob");
        if (called(store, name, true, " AND ", same, sizeof(same)) && fd_patient_get(store, strtoll(same, NULL, 10), &p) == FD_OK &&
            strcmp(p.name, name) == 0 && (!phone || !phone[0] || strcmp(p.phone, phone) == 0) && (!dob || !dob[0] || strcmp(p.dob, dob) == 0))
            return snprintf(res, cap, "%.80s is a patient already, number %lld. Somebody else of that name needs another phone or "
                            "dob here", p.name, (long long)p.patient_id), FD_ERR_ARG;
    }
    FdStatus st = op ? aim(store, op, o, &text, &to, res, cap) : FD_OK;
    if (st == FD_OK) st = do_op(store, to ? to : o, ask, res, cap);
    if (st == FD_ERR_INVALID_TRANSITION && !s_few) st = way(store, op, to ? to : o, ask, res, cap);
    jnode_free(to);
    free(text.p);
    return st;
}

static bool add_words(char *out, size_t cap, size_t *n, const char *sep, const char *name) {
    char w[48];
    snprintf(w, sizeof(w), "%s", name);
    for (char *p = w; *p; p++) if (*p == '_') *p = ' ';
    return fd_chat_sbadd(out, cap, n, "%s%s", sep, T(w));
}

static bool plan_fields(const JNode *o, const char **sep, char *out, size_t cap, size_t *n) {
    bool ok = true;
    for (size_t k = 0; ok && k < o->n_keys; k++) {
        const JNode *v = o->vals[k];
        const char *key = o->keys[k];
        /* expect was compared already: the line below names the record */
        if (strcmp(key, "op") == 0 || strcmp(key, "expect") == 0) continue;
        if (v->type == JJ_OBJ && strcmp(key, "set") == 0) {
            ok = plan_fields(v, sep, out, cap, n);
            continue;
        }
        ok = add_words(out, cap, n, *sep, key) &&
             fd_chat_sbadd(out, cap, n, " %.*s", (int)v->raw_len, v->raw);
        *sep = ", ";
    }
    return ok;
}

/* [1] use stock: item "Gloves", qty 2. Names in words, values as sent. */
static bool plan_line(const JNode *o, size_t i, char *out, size_t cap, size_t *n) {
    const char *sep = ": ";
    return fd_chat_sbadd(out, cap, n, "[%zu]", i) && add_words(out, cap, n, " ", jd_get(o, "op")->s) &&
           plan_fields(o, &sep, out, cap, n) && fd_chat_sbadd(out, cap, n, "\n");
}

/* Run a batch in one transaction. commit=false is a true dry run: the same
 * code, rolled back, so a plan shown to a person has already proved legal.
 * shown = the plan (len bytes) a person said yes to, NULL if nobody was asked.
 * The changes have to come out as exactly that text again, or the records are
 * no longer what they were then and nothing is kept. */
static bool run_ops(FdStore *store, JNode *const *ops, size_t n_ops, bool commit,
                    const char *shown, size_t len, bool *ask, char *out, size_t cap) {
    static char again[sizeof(((FdAgent *)0)->plan)];
    size_t n = 0, an = 0;
    bool fits = true;
    char *const plan = commit ? again : out;
    size_t *const pn = commit ? &an : &n;
    const size_t pcap = commit ? sizeof(again) : cap;
    *ask = false;
    out[0] = '\0';
    if (n_ops == 0 || n_ops > MAX_OPS) {
        snprintf(out, cap, "ops must be an array of 1-%d operations", MAX_OPS);
        return false;
    }
    if (fd_txn_begin(store) != FD_OK) {
        snprintf(out, cap, "database is busy, nothing applied");
        return false;
    }
    fd_store_watch(store, !commit || shown);
    for (size_t i = 0; i < n_ops; i++) {
        const JNode *o = ops[i];
        char res[900] = "";
        scrub_all(ops[i]);
        FdStatus st = run_op(store, o, ask, res, sizeof(res));
        const char *op = j_str(o, "op");
        if (st != FD_OK) {
            fd_store_watch(store, false);
            fd_txn_rollback(store);
            snprintf(out, cap, "FAILED at op %zu (%.40s): %s. Whole batch "
                     "rolled back, nothing applied.", i + 1, op ? op : "?", res[0] ? res : fd_status_str(st));
            if (op && st == FD_ERR_ARG && strncmp(res, "REFUSED", 7) != 0) { /* show the format, save a retry */
                const char *h = help_line(k_domain_help, op);
                if (!h) h = help_line(k_record_help, op);
                for (size_t k = 0; !h && k < sizeof(k_sql) / sizeof(k_sql[0]); k++)
                    if (strcmp(op, k_sql[k].op) == 0) h = k_sql[k].args;
                n = strlen(out);
                if (h) fd_chat_sbadd(out, cap, &n, " Send {\"op\":\"%s\"} and "
                                     "beside op, in the same object, the fields %.*s", op,
                                     (int)strcspn(h, "\n"), h + (h[0] == ' '));
            }
            return false;
        }
        if (commit) fd_chat_sbadd(out, cap, &n, "%zu %.40s: %s\n", i + 1, op, res);
        if (!commit || shown) {
            /* What a person approves: every field that was sent, whole. Too
             * big to show = empty out, and the caller won't offer it. */
            size_t from = *pn;
            fits = fits && plan_line(o, i + 1, plan, pcap, pn);
            fd_scrub(plan + from);
            for (size_t k = from; k + 1 < *pn; k++) /* one line per operation */
                if (plan[k] == '\n') plan[k] = ' ';
            from = *pn; /* and under it what that does to the records */
            fits = fits && fd_store_changes(store, plan, pcap, pn);
            fd_scrub(plan + from);
        }
    }
    fd_store_watch(store, false);
    if (!commit) {
        if (!fits) out[0] = '\0';
        fd_txn_rollback(store);
        return true;
    }
    if (shown && (!fits || an != len || memcmp(again, shown, len) != 0)) {
        fd_txn_rollback(store);
        snprintf(out, cap, "The records have changed since the user approved this, so nothing "
                 "was applied. Look again and send it anew.");
        return false;
    }
    if (fd_txn_commit(store) != FD_OK) {
        snprintf(out, cap, "commit failed, nothing applied");
        return false;
    }
    return true;
}

bool fd_desk_act(FdStore *store, const char *json, char *res, size_t cap) {
    size_t pos = 0;
    bool ask = false;
    JNode *o = json_parse_at(json, &pos);
    FdStatus st = o && o->type == JJ_OBJ ? fd_txn_begin(store) : FD_ERR_ARG;
    res[0] = '\0';
    if (st == FD_OK) {
        s_actor = "DESK";
        scrub_all(o);
        st = run_op(store, o, &ask, res, cap);
        s_actor = "AGENT";
        if (st != FD_OK) fd_txn_rollback(store);
        else if ((st = fd_txn_commit(store)) != FD_OK) res[0] = '\0';
    }
    if (st != FD_OK && !res[0]) snprintf(res, cap, "%s", fd_status_str(st));
    jnode_free(o);
    return st == FD_OK;
}

/* Weaker models send one bare operation, or the array as a string. */
static bool run_act(FdStore *store, const JNode *input, bool commit, const char *shown,
                    size_t len, bool *ask, char *out, size_t cap) {
    const JNode *ops = jd_get(input, "ops");
    JNode *parsed = NULL;
    size_t pos = 0;
    if (!ops) ops = jd_get(input, "operations");
    if (!ops && input && (input->type == JJ_ARR || jd_get(input, "op"))) ops = input;
    if (jd_is_str(ops)) ops = parsed = json_parse_at(ops->s, &pos);
    JNode *one = (JNode *)ops;
    bool obj = ops && ops->type == JJ_OBJ, arr = ops && ops->type == JJ_ARR;
    bool ok = run_ops(store, obj ? &one : arr ? ops->items : NULL,
                      obj ? 1 : arr ? ops->n_items : 0, commit, shown, len, ask, out, cap);
    jnode_free(parsed);
    return ok;
}

bool fd_desk_ops(FdStore *store, const char *json, bool commit, char *res, size_t cap) {
    size_t pos = strcspn(json, "[{"); /* past a byte order mark or ```json */
    bool ask = false, ok = false;
    JNode *o = json_parse_at(json, &pos);
    if (!o) {
        snprintf(res, cap, "this is not a JSON list of operations");
    } else if (json[pos + strspn(json + pos, " \t\r\n`")]) {
        snprintf(res, cap, "one list only: there is more text after it");
    } else {
        s_actor = "DESK";
        ok = run_act(store, o, commit, NULL, 0, &ask, res, cap);
        s_actor = "AGENT";
    }
    jnode_free(o);
    return ok;
}
