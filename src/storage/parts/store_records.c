/* Records: from rows to structs and back, transactions, visits, patients, outbox, the audit chain.
 *
 * A part of sqlite_store.c, which includes it: not compiled by itself. */

/* ------------------------- rows and structs --------------------------- */

/* The columns of a table have the names of the struct's fields, so this is all
 * that reading, adding and changing a record need. t: i a number, n the same
 * where NULL reads as -1, b yes or no, s text. */
typedef struct { const char *name; char t; uint16_t at, size; } Col;
typedef struct { const char *name; const Col *col; int n; size_t size; bool ver; } Table; /* the first column is the key; ver: row_version is the last */
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "numbers of any size go through an int64_t");

#define F(t, f) { #f, t, offsetof(REC, f), sizeof(((REC *)0)->f) }
#define REC Appointment
static const Col APPT[] = { F('i', appt_id), F('i', patient_id), F('i', operatory_id), F('i', provider_id), F('i', start_utc),
    F('i', end_utc), F('i', est_patient_cents), F('i', visit_state), F('i', ins_state), F('b', preauth_required),
    F('b', preauth_approved), F('b', financial_waiver_signed), F('s', procedure_code), F('i', row_version) };
#undef REC
#define REC Coverage
static const Col COV[] = { F('i', patient_id), F('s', payer_name), F('s', member_id), F('s', group_id), F('i', plan_year),
    F('b', active), F('b', in_network), F('i', remaining_max_cents), F('i', remaining_deductible_cents),
    F('i', waiting_period_days), F('i', last_verified_utc), F('s', ref_code), F('i', row_version) };
#undef REC
#define REC Referral
static const Col REF[] = { F('i', referral_id), F('i', patient_id), F('s', specialty), F('i', state), F('i', sent_utc),
    F('i', last_touch_utc), F('b', urgent), F('s', notes), F('i', row_version) };
#undef REC
#define REC Patient
static const Col PAT[] = { F('i', patient_id), F('s', name), F('s', phone), F('s', dob), F('s', allergies) };
#undef REC
#define REC OutboxJob
static const Col JOB[] = { F('i', job_id), F('i', kind), F('i', appt_id), F('s', payload), F('i', attempts), F('i', backoff_s),
    F('i', next_attempt_utc) };
#undef REC
#define REC FdStockItem
static const Col STOCK[] = { F('s', item), F('s', category), F('s', unit), F('s', supplier), F('s', expires), F('s', level),
    F('s', note), F('n', qty), F('n', reorder_at), F('n', target), F('n', order_qty), F('n', used_30d), F('n', booked_14d),
    F('n', days_left), F('n', cost_cents) };
#undef REC
#define REC FdAuto
static const Col AUTO[] = { F('i', auto_id), F('s', what), F('i', due_utc), F('i', minutes), F('i', every), F('i', ran_utc),
    F('s', state) };
#undef REC
enum { T_APPT, T_COV, T_REF, T_PAT, T_JOB, T_STOCK, T_AUTO };
#define TABLE(name, col, rec, ver) { name, col, sizeof(col) / sizeof(col[0]), sizeof(rec), ver }
static const Table TABLE_OF[] = { TABLE("appointments", APPT, Appointment, true), TABLE("coverage", COV, Coverage, true),
    TABLE("referrals", REF, Referral, true), TABLE("patients", PAT, Patient, false),
    TABLE("outbox_jobs", JOB, OutboxJob, false), TABLE("stock_status", STOCK, FdStockItem, false),
    TABLE("auto_tasks", AUTO, FdAuto, false) };

static const char *text_at(sqlite3_stmt *st, int i) {
    const char *t = (const char *)sqlite3_column_text(st, i);
    return t ? t : "";
}

static void bind_text(sqlite3_stmt *st, int idx, const char *s) {
    sqlite3_bind_text(st, idx, s ? s : "", -1, SQLITE_TRANSIENT);
}

static void read_row(sqlite3_stmt *st, const Table *t, void *rec) {
    memset(rec, 0, t->size);
    for (int i = 0; i < t->n; i++) {
        const Col *c = &t->col[i];
        char *to = (char *)rec + c->at;
        if (c->t == 's') { snprintf(to, c->size, "%s", text_at(st, i)); continue; }
        int64_t v = c->t == 'n' && sqlite3_column_type(st, i) == SQLITE_NULL ? -1 : sqlite3_column_int64(st, i);
        if (c->t == 'b') v = v != 0;
        memcpy(to, &v, c->size);
    }
}

static sqlite3_stmt *select_from(FdStore *s, const Table *t, const char *rest, unsigned how) {
    char sql[1024];
    size_t n = 0;
    sqlite3_stmt *st = NULL;
    for (int i = 0; i < t->n; i++) fd_chat_sbadd(sql, sizeof(sql), &n, "%s%s", i ? "," : "SELECT ", t->col[i].name);
    fd_chat_sbadd(sql, sizeof(sql), &n, " FROM %s %s", t->name, rest);
    return sqlite3_prepare_v3(s->db, sql, -1, how, &st, NULL) == SQLITE_OK ? st : NULL;
}

/* One record by its number. Compiling the query costs several times what running
 * it does, so it is kept. */
static FdStatus get(FdStore *s, int table, fd_id_t id, void *out) {
    const Table *t = &TABLE_OF[table];
    sqlite3_stmt *st = s->ready[table];
    char key[64];
    snprintf(key, sizeof(key), "WHERE %s=?1", t->col[0].name);
    if (!st && !(st = s->ready[table] = select_from(s, t, key, SQLITE_PREPARE_PERSISTENT))) return FD_ERR_STORAGE;
    sqlite3_bind_int64(st, 1, id);
    const int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) read_row(st, t, out);
    sqlite3_reset(st);
    return rc == SQLITE_ROW ? FD_OK : rc == SQLITE_DONE ? FD_ERR_NOT_FOUND : FD_ERR_STORAGE;
}

/* text is ?1 when there is one, the numbers follow. */
#define ARGS(...) (const int64_t[]){ __VA_ARGS__ }, (int)(sizeof((const int64_t[]){ __VA_ARGS__ }) / sizeof(int64_t))
static FdStatus list(FdStore *s, int table, const char *rest, const char *text, const int64_t *arg, int args,
                     void *out, size_t cap, size_t *n) {
    const Table *t = &TABLE_OF[table];
    sqlite3_stmt *st = select_from(s, t, rest, 0);
    int rc = SQLITE_DONE;
    *n = 0;
    if (!st) return FD_ERR_STORAGE;
    if (text) bind_text(st, 1, text);
    for (int i = 0; i < args; i++) sqlite3_bind_int64(st, i + 1 + (text != NULL), arg[i]);
    while (*n < cap && (rc = sqlite3_step(st)) == SQLITE_ROW) read_row(st, t, (char *)out + t->size * (*n)++);
    sqlite3_finalize(st);
    return rc == SQLITE_ROW || rc == SQLITE_DONE ? FD_OK : FD_ERR_STORAGE;
}

/* A new record, or the changed one if it still has the version that was read. */
static FdStatus put(FdStore *s, int table, const void *rec, bool add, uint32_t ver) {
    const Table *t = &TABLE_OF[table];
    char names[400], marks[100], sql[700];
    size_t n = 0, m = 0;
    sqlite3_stmt *st = NULL;
    for (int i = !add; i < t->n; i++) {
        const char *sep = i > !add ? "," : "";
        fd_chat_sbadd(names, sizeof(names), &n, "%s%s", sep, t->col[i].name);
        if (t->ver && i == t->n - 1) fd_chat_sbadd(marks, sizeof(marks), &m, ",%s", add ? "1" : "row_version+1");
        else fd_chat_sbadd(marks, sizeof(marks), &m, "%s?%d", sep, i + 1);
    }
    if (add) snprintf(sql, sizeof(sql), "INSERT INTO %s(%s) VALUES(%s)", t->name, names, marks);
    else snprintf(sql, sizeof(sql), "UPDATE %s SET (%s)=(%s) WHERE %s=?1%s", t->name, names, marks, t->col[0].name,
                  t->ver ? " AND row_version=?99" : "");
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return FD_ERR_STORAGE;
    for (int i = 0; i < t->n - t->ver; i++) {
        const Col *c = &t->col[i];
        const char *from = (const char *)rec + c->at;
        int64_t v = 0;
        if (c->t == 's') { bind_text(st, i + 1, from); continue; }
        memcpy(&v, from, c->size);
        if (i || v) sqlite3_bind_int64(st, i + 1, v); /* no number yet: SQLite gives it one */
    }
    if (!add) sqlite3_bind_int64(st, 99, ver);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc != SQLITE_DONE ? FD_ERR_STORAGE : sqlite3_changes(s->db) ? FD_OK : FD_ERR_STALE_VERSION;
}

/* The first value of a query as text, ?1 = key if there is one. False without a
 * row, or when the value of a key does not fit. */
static bool ask(sqlite3 *db, const char *sql, const char *key, char *out, size_t cap) {
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK;
    if (ok && key) bind_text(st, 1, key);
    ok = ok && sqlite3_step(st) == SQLITE_ROW && (!key || (size_t)sqlite3_column_bytes(st, 0) < cap);
    if (ok) snprintf(out, cap, "%s", text_at(st, 0));
    sqlite3_finalize(st);
    return ok;
}

static bool run(sqlite3 *db, const char *sql) { return sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK; }

/* ------------------------- transactions ------------------------------ */

FdStatus fd_txn_begin(FdStore *s) {
    if (s->depth == 0 && !run(s->db, "BEGIN IMMEDIATE")) return FD_ERR_STORAGE;
    s->depth++;
    return FD_OK;
}

/* Inner commits only unwind: fd_schedule_book inside a batch must not make
 * the batch's earlier ops permanent before the batch as a whole succeeds. */
FdStatus fd_txn_commit(FdStore *s) {
    if (s->depth == 0 || --s->depth > 0 || run(s->db, "COMMIT")) return FD_OK;
    run(s->db, "ROLLBACK");
    return FD_ERR_STORAGE;
}

/* Rolls back everything, however deep: a failed step fails the batch. */
void fd_txn_rollback(FdStore *s) {
    if (s->depth > 0) run(s->db, "ROLLBACK");
    s->depth = 0;
}

FdStatus fd_txn_end(FdStore *s, FdStatus st, const char *actor, const char *action, const char *fmt, ...) {
    char det[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(det, sizeof(det), fmt, ap);
    va_end(ap);
    if (st == FD_OK) st = fd_audit_append(s, actor, action, det);
    if (st == FD_OK) return fd_txn_commit(s);
    fd_txn_rollback(s);
    return st;
}

/* ------------------------- records ------------------------------------ */

/* What still runs at a moment began at most this long before it. Without that every
 * look at one day goes through all the years before it. */
#define LONGEST "(SELECT max(end_utc-start_utc) FROM appointments)"

FdStatus fd_appt_get(FdStore *s, fd_id_t id, Appointment *out) { return get(s, T_APPT, id, out); }
FdStatus fd_appt_update(FdStore *s, const Appointment *a, uint32_t ver) { return put(s, T_APPT, a, false, ver); }
FdStatus fd_cov_get(FdStore *s, fd_id_t patient, Coverage *out) { return get(s, T_COV, patient, out); }
FdStatus fd_ref_get(FdStore *s, fd_id_t id, Referral *out) { return get(s, T_REF, id, out); }
FdStatus fd_ref_update(FdStore *s, const Referral *r, uint32_t ver) { return put(s, T_REF, r, false, ver); }
FdStatus fd_patient_get(FdStore *s, fd_id_t id, Patient *out) { return get(s, T_PAT, id, out); }

static FdStatus add(FdStore *s, int table, const void *rec, fd_id_t *id) {
    const FdStatus st = put(s, table, rec, true, 0);
    if (st == FD_OK) *id = sqlite3_last_insert_rowid(s->db);
    return st;
}
FdStatus fd_appt_insert(FdStore *s, const Appointment *a, fd_id_t *id) { return add(s, T_APPT, a, id); }
FdStatus fd_ref_insert(FdStore *s, const Referral *r, fd_id_t *id) { return add(s, T_REF, r, id); }

FdStatus fd_patient_upsert(FdStore *s, const Patient *p) {
    const FdStatus st = put(s, T_PAT, p, false, 0);
    return st == FD_ERR_STALE_VERSION ? put(s, T_PAT, p, true, 0) : st;
}

FdStatus fd_cov_upsert(FdStore *s, const Coverage *c, uint32_t ver) {
    const FdStatus st = put(s, T_COV, c, false, ver);
    if (st != FD_ERR_STALE_VERSION || ver) return st;
    return put(s, T_COV, c, true, 0) == FD_OK ? FD_OK : FD_ERR_STALE_VERSION; /* somebody else has just entered one */
}

FdStatus fd_appt_find_overlaps(FdStore *s, const Appointment *a, fd_id_t but, Appointment *out, size_t cap, size_t *n) {
    _Static_assert(VISIT_NO_SHOW == 6 && VISIT_CANCELED == 7, "numbers in the SQL");
    /* + : by time, not by room: only so do both ends of the time count */
    return list(s, T_APPT, "WHERE appt_id<>?1 AND visit_state NOT IN(6,7) AND start_utc<?2 AND end_utc>?3 AND "
                "start_utc>?3-" LONGEST " AND (+operatory_id=?4 OR +provider_id=?5)", NULL,
                ARGS(but, a->end_utc, a->start_utc, a->operatory_id, a->provider_id), out, cap, n);
}

FdStatus fd_appt_list_window(FdStore *s, fd_utc_t from, fd_utc_t to, Appointment *out, size_t cap, size_t *n) {
    return list(s, T_APPT, "WHERE end_utc>=?1 AND start_utc<=?2 AND start_utc>=?1-" LONGEST
                " ORDER BY start_utc,appt_id", NULL, ARGS(from, to), out, cap, n);
}

FdStatus fd_ref_list_all(FdStore *s, Referral *out, size_t cap, size_t *n) {
    return list(s, T_REF, "ORDER BY state=4,sent_utc,referral_id", NULL, NULL, 0, out, cap, n); /* 4 = returned, finished */
}

FdStatus fd_ref_list_stalled(FdStore *s, fd_utc_t cutoff, Referral *out, size_t cap, size_t *n) {
    return list(s, T_REF, "WHERE sent_utc>0 AND sent_utc<=?1 AND state IN(1,2,5) ORDER BY sent_utc", /* sent, contacted, at risk */
                NULL, ARGS(cutoff), out, cap, n);
}

FdStatus fd_patient_list(FdStore *s, Patient *out, size_t cap, size_t *n) {
    return list(s, T_PAT, "ORDER BY patient_id", NULL, NULL, 0, out, cap, n);
}

/* A number once given out never comes again, not even after a delete: the old
 * folder and old papers still carry it. The audit log remembers them all. */
FdStatus fd_patient_next_id(FdStore *s, fd_id_t *id) {
    char v[24];
    if (!ask(s->db, "SELECT coalesce(nullif(max((SELECT coalesce(max(patient_id),0) FROM patients),"
             "(SELECT coalesce(max(CAST(ltrim(substr(detail,instr(detail,'patient ')+8),'id=#') AS INTEGER)),0) FROM "
             "audit_log WHERE action IN('CHAT_PATIENT_ADD','CHAT_PATIENT_DELETE','NUKE'))),0),1000)+1", NULL, v, sizeof(v)))
        return FD_ERR_STORAGE;
    *id = strtoll(v, NULL, 10);
    return FD_OK;
}

/* Each statement in turn; the last one is the record itself, *before = the rows of
 * the one before it. Inside the caller's transaction: it is rolled back when a later
 * one fails. */
static FdStatus delete_all(FdStore *s, const char *const *sql, size_t n, fd_id_t id, int *before) {
    FdStatus st = FD_OK;
    for (size_t i = 0; i < n && (st == FD_OK || st == FD_ERR_NOT_FOUND); i++) {
        if (before) *before = sqlite3_changes(s->db);
        st = fd_store_exec(s, sql[i], BINDS(FD_I("id", id)), NULL, NULL, 0);
    }
    return st;
}

/* A visit's number is given out again, so its messages must not outlive it. */
FdStatus fd_appt_delete(FdStore *s, fd_id_t id) {
    static const char *const SQL[] = { "DELETE FROM outbox_jobs WHERE appt_id=:id", "DELETE FROM appointments WHERE appt_id=:id" };
    return delete_all(s, SQL, 2, id, NULL);
}

/* Bills, claims, notes, treatments and charts are not in this list: their
 * foreign keys refuse the last statement. */
FdStatus fd_patient_delete(FdStore *s, fd_id_t id, int *out_visits) {
    static const char *const SQL[] = {
        "DELETE FROM outbox_jobs WHERE appt_id IN(SELECT appt_id FROM appointments WHERE patient_id=:id)",
        "DELETE FROM coverage WHERE patient_id=:id", "DELETE FROM referrals WHERE patient_id=:id",
        "DELETE FROM recalls WHERE patient_id=:id", "DELETE FROM tasks WHERE patient_id=:id",
        "DELETE FROM appointments WHERE patient_id=:id", "DELETE FROM patients WHERE patient_id=:id" };
    return delete_all(s, SQL, sizeof(SQL) / sizeof(SQL[0]), id, out_visits);
}

/* ------------------------- outbox ------------------------------------- */

FdStatus fd_outbox_enqueue(FdStore *s, uint8_t kind, fd_id_t appt, const char *payload) {
    return fd_store_exec(s, "INSERT INTO outbox_jobs(kind,appt_id,payload) VALUES(:k,:a,:p)",
                         BINDS(FD_I("k", kind), FD_I("a", appt), FD_S("p", payload)), NULL, NULL, 0);
}

FdStatus fd_outbox_list(FdStore *s, OutboxJob *out, size_t cap, size_t *n) {
    return list(s, T_JOB, "WHERE done=0 ORDER BY next_attempt_utc,job_id", NULL, NULL, 0, out, cap, n);
}

FdStatus fd_outbox_complete(FdStore *s, fd_id_t job, bool success) { /* backoff: 1 minute, doubling, at most 1 hour */
    const FdStatus st = fd_store_exec(s, success ? "UPDATE outbox_jobs SET done=1 WHERE job_id=:j"
        : "UPDATE outbox_jobs SET attempts=attempts+1,backoff_s=min(max(backoff_s*2,60),3600),"
          "next_attempt_utc=unixepoch()+min(max(backoff_s*2,60),3600) WHERE job_id=:j", BINDS(FD_I("j", job)), NULL, NULL, 0);
    return st == FD_ERR_NOT_FOUND ? FD_OK : st;
}

/* ------------------------- automated tasks ---------------------------- */

/* The same time on the next day that counts. A time that the change to summer time leaves out does not
 * exist on that day: then the one after. */
fd_utc_t fd_auto_next(fd_utc_t due, int every, fd_utc_t now) {
    char hm[8], day[16], want[4], is[4];
    fd_local_fmt(due, "%H:%M", hm, sizeof(hm));
    fd_local_fmt(due, "%w", want, sizeof(want));
    for (int i = 0; every && i < 15; i++) {
        const fd_utc_t noon = fd_local_day(now, i) + 43200;
        const fd_utc_t t = fd_local_utc(fd_local_fmt(noon, "%Y-%m-%d", day, sizeof(day)), hm);
        if (t > now && (every == 1 || strcmp(fd_local_fmt(noon, "%w", is, sizeof(is)), want) == 0)) return t;
    }
    return 0;
}

FdStatus fd_auto_save(FdStore *s, const FdAuto *t) {
    FdStatus st = fd_txn_begin(s);
    if (st != FD_OK) return st;
    st = fd_store_exec(s, "INSERT INTO auto_tasks(auto_id,what,due_utc,minutes,every) VALUES(nullif(:id,0),:what,:due,:min,:every) "
                       "ON CONFLICT(auto_id) DO UPDATE SET (what,due_utc,minutes,every)=(:what,:due,:min,:every)",
                       BINDS(FD_I("id", t->auto_id), FD_S("what", t->what), FD_I("due", t->due_utc), FD_I("min", t->minutes),
                             FD_I("every", t->every)), NULL, NULL, 0);
    const long long id = (long long)(t->auto_id ? t->auto_id : sqlite3_last_insert_rowid(s->db));
    return fd_txn_end(s, st, "DESK", "AUTO_SET", "auto=%lld due=%lld minutes=%d every=%d", id, (long long)t->due_utc, t->minutes,
                      t->every);
}

FdStatus fd_auto_delete(FdStore *s, fd_id_t id) {
    FdStatus st = fd_txn_begin(s);
    if (st != FD_OK) return st;
    st = fd_store_exec(s, "DELETE FROM auto_tasks WHERE auto_id=:id", BINDS(FD_I("id", id)), NULL, NULL, 0);
    return fd_txn_end(s, st, "DESK", "AUTO_DELETED", "auto=%lld", (long long)id);
}

FdStatus fd_auto_list(FdStore *s, FdAuto *out, size_t cap, size_t *n) {
    return list(s, T_AUTO, "ORDER BY due_utc=0,due_utc,ran_utc DESC,auto_id", NULL, NULL, 0, out, cap, n);
}

static bool auto_due(FdStore *s, fd_utc_t now, FdAuto *out) {
    size_t n = 0;
    return list(s, T_AUTO, "WHERE due_utc BETWEEN 1 AND ?1 ORDER BY due_utc,auto_id LIMIT 1", NULL, ARGS(now), out, 1, &n) == FD_OK && n;
}

bool fd_auto_take(FdStore *s, fd_utc_t now, FdAuto *out) {
    while (auto_due(s, now, out)) {
        if (fd_txn_begin(s) != FD_OK) return false;
        if (!auto_due(s, now, out)) { fd_txn_rollback(s); return false; } /* another program was faster */
        const bool late = now >= out->due_utc + out->minutes * 60;
        FdAuto t = *out;
        t.due_utc = fd_auto_next(t.due_utc, t.every, now);
        t.ran_utc = now;
        snprintf(t.state, sizeof(t.state), late ? "missed" : "started");
        if (fd_txn_end(s, put(s, T_AUTO, &t, false, 0), "AGENT", late ? "AUTO_MISSED" : "AUTO_STARTED", "auto=%lld",
                       (long long)t.auto_id) != FD_OK) return false;
        if (!late) return true;
    }
    return false;
}

void fd_auto_end(FdStore *s, fd_id_t id, const char *state, const char *said) {
    if (fd_txn_begin(s) != FD_OK) return;
    const FdStatus st = fd_store_exec(s, "UPDATE auto_tasks SET state=:st,said=:said WHERE auto_id=:id",
                                      BINDS(FD_S("st", state), FD_S("said", said), FD_I("id", id)), NULL, NULL, 0);
    (void)fd_txn_end(s, st == FD_ERR_NOT_FOUND ? FD_OK : st, "AGENT", "AUTO_ENDED", "auto=%lld %s", (long long)id, state);
}

void fd_auto_said(FdStore *s, fd_id_t id, char *out, size_t cap) {
    char n[24];
    snprintf(n, sizeof(n), "%lld", (long long)id);
    if (!ask(s->db, "SELECT said FROM auto_tasks WHERE auto_id=CAST(?1 AS INTEGER)", n, out, cap)) out[0] = '\0';
}

/* ------------------------- audit chain -------------------------------- */

static void chain(const char *prev, int64_t ts, const char *who, const char *what, const char *det, char out[65]) {
    char in[1024];
    snprintf(in, sizeof(in), "%s|%lld|%s|%s|%s", prev, (long long)ts, who, what, det);
    fd_sha256_hex(in, strlen(in), out);
}

FdStatus fd_audit_append(FdStore *s, const char *actor, const char *action, const char *detail) {
    char who[64], what[64], det[256], prev[65], hash[65];
    const int64_t ts = time(NULL);
    snprintf(who, sizeof(who), "%s%s%s", actor, s->user[0] ? "/" : "", s->user);
    snprintf(what, sizeof(what), "%s", action);
    snprintf(det, sizeof(det), "%s", detail ? detail : "");
    /* One write lock around read-last-hash + insert, or two programs on the
     * same file could both extend the same entry and fork the chain. */
    FdStatus st = fd_txn_begin(s);
    if (st != FD_OK) return st;
    st = FD_ERR_STORAGE;
    if (ask(s->db, "SELECT coalesce((SELECT entry_hash FROM audit_log ORDER BY entry_id DESC LIMIT 1),'GENESIS')",
            NULL, prev, sizeof(prev))) {
        chain(prev, ts, who, what, det, hash);
        st = fd_store_exec(s, "INSERT INTO audit_log(ts_utc,actor,action,detail,prev_hash,entry_hash) "
                           "VALUES(:ts,:who,:what,:det,:prev,:hash)", BINDS(FD_I("ts", ts), FD_S("who", who),
                           FD_S("what", what), FD_S("det", det), FD_S("prev", prev), FD_S("hash", hash)), NULL, NULL, 0);
    }
    if (st == FD_OK) return fd_txn_commit(s);
    if (--s->depth == 0) run(s->db, "ROLLBACK"); /* undo this level only, not the caller's */
    return st;
}

FdStatus fd_audit_verify_chain(FdStore *s, bool *ok) {
    char prev[65] = "GENESIS";
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(s->db, "SELECT ts_utc,actor,action,detail,prev_hash,entry_hash FROM audit_log "
                                "ORDER BY entry_id", -1, &st, NULL);
    *ok = rc == SQLITE_OK;
    while (*ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        *ok = strcmp(text_at(st, 4), prev) == 0;
        chain(prev, sqlite3_column_int64(st, 0), text_at(st, 1), text_at(st, 2), text_at(st, 3), prev);
        *ok = *ok && strcmp(text_at(st, 5), prev) == 0;
    }
    sqlite3_finalize(st);
    *ok = *ok && rc == SQLITE_DONE; /* a table that cannot be read is not verified */
    return FD_OK;
}
