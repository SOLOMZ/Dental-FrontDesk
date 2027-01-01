/* Looking things up: SQL that can only read, reports, one patient, one day.
 *
 * A part of fd_agent.c, which includes it: not compiled by itself. */

/* -------------------------------- query -------------------------------- */

#define REFERRED "CASE state WHEN 0 THEN 'DRAFT' WHEN 1 THEN 'SENT' WHEN 2 THEN 'CONTACTED' " \
    "WHEN 3 THEN 'BOOKED' WHEN 4 THEN 'RETURNED' ELSE 'AT_RISK' END"
#define INS_OF "CASE a.ins_state WHEN 0 THEN 'UNVERIFIED' WHEN 1 THEN 'TENTATIVE' WHEN 2 THEN 'VERIFIED' ELSE 'INACTIVE' END"
#define PREAUTH_OF "CASE WHEN a.preauth_required=0 THEN 'not needed' WHEN a.preauth_approved THEN 'approved' " \
    "WHEN a.financial_waiver_signed THEN 'waiver signed' ELSE 'MISSING' END"

/* All about one patient in one call, instead of five queries that a small model gets wrong. */
static bool run_patient(FdAgent *a, const char *name, fd_id_t id, char *out, size_t cap) {
    static const char LINES[] = /* @ = the number */
        "SELECT CASE WHEN balance_cents=0 THEN 'balance: owes nothing' ELSE printf('balance: %s $%.2f',CASE WHEN "
        "balance_cents>0 THEN 'owes' ELSE 'has a credit of' END,abs(balance_cents)/100.0) END FROM balances WHERE patient_id=@ "
        "UNION ALL SELECT * FROM (SELECT t FROM (SELECT a.start_utc AS s,CASE WHEN a.start_utc=(SELECT min(start_utc) FROM appointments "
        "WHERE patient_id=@ AND visit_state=0 AND date(start_utc,'unixepoch','localtime')>=date('now','localtime')) THEN 'next ' "
        "ELSE '' END||'visit id '||a.appt_id||': '||CASE julianday(date("
        "a.start_utc,'unixepoch','localtime'))-julianday(date('now','localtime')) WHEN 0 THEN 'today ' WHEN 1 THEN 'tomorrow ' "
        "ELSE '' END||strftime('%Y-%m-%d %H:%M',a.start_utc,'unixepoch','localtime')||strftime(' to %H:%M',a.end_utc,'unixepoch','localtime')||"
        "' ('||((a.end_utc-a.start_utc)/60)||' minutes), chair '||"
        "a.operatory_id||', with '||coalesce((SELECT v.name FROM providers v WHERE v.provider_id=a.provider_id),'provider '||"
        "a.provider_id)||', '||a.procedure_code||', '||" STATE_OF "||', insurance '||" INS_OF "||', pre-auth '||" PREAUTH_OF
        " AS t FROM appointments a WHERE a.patient_id=@ ORDER BY s DESC LIMIT 10) ORDER BY s) "
        "UNION ALL SELECT 'insurance: '||payer_name||CASE WHEN active THEN ', active' ELSE ', INACTIVE' END||CASE WHEN "
        "last_verified_utc>0 THEN ', last checked '||((unixepoch()-last_verified_utc)/86400)||' days ago' ELSE ', never checked' END"
        "||printf(', $%.2f left',remaining_max_cents/100.0) FROM coverage WHERE patient_id=@ "
        "UNION ALL SELECT 'referral id '||referral_id||': '||specialty||', '||" REFERRED " FROM referrals WHERE "
        "patient_id=@ UNION ALL SELECT 'treatment id '||treatment_id||': '||code||' '||descr||coalesce(', tooth '||tooth,'')||"
        "printf(', $%.2f, ',fee_cents/100.0)||status FROM treatments WHERE patient_id=@ AND status IN('planned','accepted',"
        "'scheduled') UNION ALL SELECT 'claim id '||claim_id||': '||payer||printf(', $%.2f, ',amount_cents/100.0)||status FROM "
        "claims WHERE patient_id=@ AND status<>'paid' UNION ALL SELECT 'recall id '||recall_id||': '||kind||', due '||due_date"
        "||', '||status FROM recalls WHERE patient_id=@ AND status IN('due','contacted') UNION ALL SELECT 'task id '||task_id||"
        "': '||title||coalesce(', due '||due_date,'') FROM tasks WHERE patient_id=@ AND NOT done";
    char fits[600], num[24];
    FdStr sql = { 0 };
    size_t w = 0;
    Patient p = { 0 };
    if (!id) {
        int n = called(a->store, name, true, " AND ", fits, sizeof(fits));
        if (!n) n = called(a->store, name, false, " AND ", fits, sizeof(fits)); /* a part of it will do to look */
        if (n > 1) return snprintf(out, cap, "several patients fit: %s. Send one whole name", fits), true;
        char dr[1000] = "SELECT p.name FROM providers p WHERE ";
        const size_t at = strlen(dr);
        if (!n && by_name(name, false, " AND ", dr + at, sizeof(dr) - at) && dr[at] && listed(a->store, dr, fits, sizeof(fits)))
            return snprintf(out, cap, "%s works here and is no patient. Who comes to them: send report day and a date", fits), true;
        if (!n) return snprintf(out, cap, "no patient named '%.60s'%s%s", name, similar(a->store, name, fits, sizeof(fits))
                                ? ". Similar: " : ". Tell the user, and add nobody whom they did not call new", fits), true;
        id = strtoll(fits, NULL, 10);
    }
    if (fd_patient_get(a->store, id, &p) != FD_OK) return snprintf(out, cap, "patient_id %lld not found", (long long)id), false;
    snprintf(num, sizeof(num), "%lld", (long long)id);
    for (const char *l = LINES; *l; l += *l == '@') {
        const size_t n = strcspn(l, "@");
        str_addn(&sql, l, n);
        if (*(l += n)) str_add(&sql, num);
    }
    if (a->cfg.contact) {
        str_add(&sql, " UNION ALL SELECT 'phone: '||phone||', born: '||dob||', allergies on file: '||allergies FROM patients "
                      "WHERE patient_id=");
        str_add(&sql, num);
    }
    fd_chat_sbadd(out, cap, &w, "%s, patient_id %lld", p.name, (long long)id);
    a->whose = id;
    char *const at = out + w;
    const bool ok = !sql.oom && fd_store_query(a->store, sql.p, a->cfg.contact, at, cap - w) == FD_OK;
    free(sql.p);
    char *const rows = strchr(at, '\n'); /* without the column's name */
    if (ok && rows) memmove(at, rows, strlen(rows) + 1);
    say_codes(out, cap);
    w = strlen(out);
    if (ok && !a->cfg.contact) fd_chat_sbadd(out, cap, &w, "\nphone, birth date, allergies, member number: withheld from you. "
                                             "If the user asks for one of them: FrontDesk shows it to them below your answer, say so");
    return ok;
}

static void lower(char *s);

/* Does the question name the dentist of this visit, a line of the day report? */
static bool with_whom(const char *low, const char *line) {
    char who[80];
    for (int i = 5; i > 0 && *line && *line != '\n'; line++) i -= *line == '|';
    snprintf(who, sizeof(who), "%.*s", (int)strcspn(line, "|\n"), line);
    lower(who);
    const char *const last = strrchr(who, ' ');
    return last && strstr(low, last);
}

/* The question every desk asks, answered in one call and readable text. */
static bool run_day(FdAgent *a, const char *date, char *out, size_t cap) {
    char sql[1600], day[24] = "'now','localtime'", at[40];
    const fd_utc_t word = day_word(date);
    if (word) {
        fd_local_fmt(word, "'%Y-%m-%d'", day, sizeof(day));
    } else if (date && date[0]) {
        if (strlen(date) != 10 || date[strspn(date, "0123456789-")]) {
            snprintf(out, cap, "date must be YYYY-MM-DD, today or tomorrow");
            return false;
        }
        snprintf(day, sizeof(day), "'%s'", date);
    }
    snprintf(sql, sizeof(sql),
        "SELECT strftime('%%H:%%M',a.start_utc,'unixepoch','localtime') AS time," /* first what is looked up */
        "p.name,a.appt_id AS visit_id,a.operatory_id AS chair,a.procedure_code AS procedure,coalesce((SELECT v.name FROM providers v WHERE "
        "v.provider_id=a.provider_id),a.provider_id) AS provider,"
        STATE_OF " AS status," INS_OF " AS insurance," PREAUTH_OF " AS preauth,"
        "coalesce((SELECT group_concat(CASE j.kind WHEN 1 THEN 'edi' ELSE 'sms' "
        "END) FROM outbox_jobs j WHERE j.appt_id=a.appt_id AND j.done=0),'none')"
        " AS queued FROM appointments a JOIN patients p USING(patient_id) "
        "WHERE a.start_utc>=unixepoch(date(%s),'utc') AND a.start_utc<unixepoch(date(%s,'+1 day'),'utc') ORDER BY "
        "a.start_utc", day, day);
    const bool ok = fd_store_query(a->store, sql, a->cfg.contact, out, cap) == FD_OK;
    say_codes(out, cap);
    size_t n = strlen(out), rows = 0, his = 0;
    char low[sizeof(a->asked)];
    snprintf(low, sizeof(low), "%s", a->asked);
    lower(low);
    for (const char *p = out; (p = strchr(p, '\n')) != NULL && p[1] >= '0' && p[1] <= '9'; p++, rows++) his += with_whom(low, p + 1);
    snprintf(sql, sizeof(sql), "SELECT date(%s)||CASE julianday(date(%s))-julianday(date('now','localtime')) WHEN 0 "
             "THEN ', today' WHEN 1 THEN ', tomorrow' ELSE '' END", day, day);
    if (!ok || !listed(a->store, sql, at, sizeof(at))) return ok;
    if (!rows) fd_chat_sbadd(out, cap, &n, "\n(nobody comes on %s)", at);
    else fd_chat_sbadd(out, cap, &n, "\n%zu visit%s on %s%s. Who comes, whether they are here already or not yet:", his ? his : rows,
                       (his ? his : rows) == 1 ? "" : "s", at, his ? ", with whom the user named" : "");
    const char *last = NULL;
    for (const char *p = out; rows && (p = strchr(p, '\n')) != NULL && p[1] >= '0' && p[1] <= '9' && p[6] == '|'; p++)
        if (!his || with_whom(low, p + 1))
            fd_chat_sbadd(out, cap, &n, " %.5s %.*s;", p + 1, (int)strcspn(p + 7, "|"), (last = p + 1) + 6);
    if (last && (his ? his : rows) > 1) /* "who is the last one today?": the 2B took the one before */
        fd_chat_sbadd(out, cap, &n, " the last one is %.*s at %.5s", (int)strcspn(last + 6, "|"), last + 6, last);
    return ok;
}

/* All that an outside model can look up. The SQL is ours, it only fills in a name
 * and two days. */
static bool run_times(FdAgent *a, const JNode *in, char *out, size_t cap) {
    const char *name = j_str(in, "name"), *day[2] = { j_str(in, "from"), j_str(in, "to") };
    char sql[1600], like[600] = "", when[200] = "";
    if (jd_get(in, "sql") || jd_get(in, "report")) {
        snprintf(out, cap, FEW ": send name, from and to, nothing else");
        return false;
    }
    for (int i = 0; i < 2; i++) {
        if (day[i] && !day[i][0]) day[i] = NULL;
        if (!day[i] || (strlen(day[i]) == 10 && !day[i][strspn(day[i], "0123456789-")])) continue;
        snprintf(out, cap, "from and to must be YYYY-MM-DD");
        return false;
    }
    if (!by_name(name ? name : "", false, " AND ", like, sizeof(like))) {
        snprintf(out, cap, "name is too long: one part of it will do");
        return false;
    }
    const bool n = like[0] != '\0';
    if (day[0] || day[1] || !n) {
        char d[2][24] = { "'now','localtime'", "'now','localtime'" };
        for (int i = 0; i < 2; i++)
            if (day[i] || day[!i]) snprintf(d[i], sizeof(d[i]), "'%s'", day[i] ? day[i] : day[!i]);
        snprintf(when, sizeof(when), " AND date(a.start_utc,'unixepoch','localtime') BETWEEN date(%s) AND date(%s)",
                 d[0], d[1]);
    }
    snprintf(sql, sizeof(sql),
        "SELECT p.patient_id,p.name,a.appt_id,strftime('%%Y-%%m-%%d %%H:%%M',a.start_utc,'unixepoch','localtime')"
        " AS starts,strftime('%%H:%%M',a.end_utc,'unixepoch','localtime') AS ends FROM patients p %s "
        "appointments a ON a.patient_id=p.patient_id AND a.visit_state<>7%s WHERE %s ORDER BY a.start_utc%s",
        n ? "LEFT JOIN" : "JOIN", when, n ? like : "1", when[0] ? "" : " DESC");
    return fd_store_query(a->store, sql, false, out, cap) == FD_OK;
}

static bool run_query(FdAgent *a, const JNode *input, char *out, size_t cap) {
    if (few(a)) return run_times(a, input, out, cap);
    const char *rep = j_str(input, "report"), *sql = j_str(input, "sql"), *who = j_str(input, "patient");
    double id = 0;
    if (sql && !sql[0]) sql = NULL;
    if (!sql && ((who && who[0]) || j_num(input, "patient", &id)))
        return run_patient(a, who, j_num(input, "patient", &id) && id >= 1 && id < 9e15 ? (fd_id_t)id : 0, out, cap);
    if (rep && strcmp(rep, "morning") == 0) {
        static _Thread_local FdExceptionItem it[64]; /* helpers look too */
        static const char *const KIND[EXC_KIND_COUNT] = {
            "insurance_unverified", "verification_stale", "preauth_pending",
            "referral_stalled", "stock", "backup", "automated_task" };
        size_t n = 0, w = 0;
        FdStatus st = fd_build_morning_queue(a->store, (fd_utc_t)time(NULL), it, 64, &n);
        out[0] = '\0';
        if (st == FD_OK && n == 0) snprintf(out, cap, "no exceptions");
        for (size_t i = 0; st == FD_OK && i < n; i++) {
            if (!fd_chat_sbadd(out, cap, &w, "%s id=%lld days_out=%d %s\n",
                               KIND[it[i].kind], (long long)it[i].entity_id,
                               it[i].days_out, it[i].label)) break;
        }
        if (st != FD_OK) snprintf(out, cap, "%s", fd_status_str(st));
        return st == FD_OK;
    }
    if (rep && strcmp(rep, "day") == 0)
        return run_day(a, j_str(input, "date"), out, cap);
    static const struct { const char *name, *sql, *says; } LIST[] = { /* and what a small model does not conclude */
        { "stock", "SELECT item,qty,unit,note,order_qty,printf('%.2f',order_qty*cost_cents/100.0) AS order_dollars,"
          "supplier,days_left,booked_14d FROM stock_status ORDER BY note='',level<>'OUT',expiry<>'EXPIRED',item", "" },
        { "debts", "SELECT patient_id,name,printf('$%.2f',balance_cents/100.0) AS owes FROM balances " /* not in cents: $120 */
          "WHERE balance_cents>0 ORDER BY balance_cents DESC", "\n(who is not listed owes nothing, or is no patient)" }, /* were $12000 */
        { "referrals", "SELECT referral_id,name,specialty," REFERRED " AS status,urgent,sent_utc FROM referrals JOIN patients "
          "USING(patient_id) WHERE state<>4 ORDER BY urgent DESC,sent_utc", "\n(each one listed is waiting for the specialist)" } };
    for (size_t i = 0; rep && i < sizeof(LIST) / sizeof(LIST[0]); i++) {
        if (strcmp(rep, LIST[i].name) != 0) continue;
        const bool ok = fd_store_query(a->store, LIST[i].sql, a->cfg.contact, out, cap) == FD_OK;
        size_t n = strlen(out);
        if (ok) fd_chat_sbadd(out, cap, &n, "%s", LIST[i].says);
        return ok;
    }
    if (rep && strcmp(rep, "insurance") == 0) { /* models get the days wrong, and nobody notices */
        char due[640];
        snprintf(due, sizeof(due), "SELECT patient_id,name,payer_name,CASE WHEN NOT active THEN "
            "'INACTIVE' ELSE 'active' END AS policy,last_verified_utc,CASE WHEN last_verified_utc>0 "
            "THEN (unixepoch()-last_verified_utc)/86400 END AS days_since_check FROM coverage JOIN "
            "patients USING(patient_id) WHERE NOT active OR last_verified_utc<unixepoch()-%d*86400 "
            "ORDER BY active,last_verified_utc", FD_STALE_VERIFY_DAYS);
        const bool ok = fd_store_query(a->store, due, a->cfg.contact, out, cap) == FD_OK;
        size_t n = strlen(out);
        if (ok) fd_chat_sbadd(out, cap, &n, "\n(each one listed has to be checked, the active ones too)");
        return ok;
    }
    if (rep && strcmp(rep, "audit_check") == 0) {
        bool ok = false;
        FdStatus st = fd_audit_verify_chain(a->store, &ok);
        snprintf(out, cap, "%s", st != FD_OK ? fd_status_str(st) : ok ? "audit chain intact"
                                      : "AUDIT CHAIN BROKEN: tell the owner");
        return st == FD_OK;
    }
    if (!sql) {
        snprintf(out, cap, "send patient (a name), or report = day | morning | stock | debts | "
                 "insurance | referrals | audit_check, or sql (one SELECT, for anything else)");
        return false;
    }
    const bool ok = fd_store_query(a->store, sql, a->cfg.contact, out, cap) == FD_OK;
    size_t n = strlen(out);
    if (ok && strstr(sql, "name") && n > 9 && strcmp(out + n - 9, "(no rows)") == 0)
        fd_chat_sbadd(out, cap, &n, "\nNames are stored as 'Last, First'. To find a person, in any spelling order: "
                      "query {\"patient\":\"the name\"}");
    return ok;
}
