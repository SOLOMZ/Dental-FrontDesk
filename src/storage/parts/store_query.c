/* SQL from outside: what the agent may read, settings, and what a change would do before it is made.
 *
 * A part of sqlite_store.c, which includes it: not compiled by itself. */

FdStatus fd_store_exec(FdStore *store, const char *sql, const FdBind *b,
                       size_t n, int64_t *last_id, char *err, size_t errcap) {
    sqlite3 *db = store->db;
    sqlite3_stmt *st = NULL;
    if (err && errcap) err[0] = '\0';
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        if (err) snprintf(err, errcap, "%s", sqlite3_errmsg(db));
        return FD_ERR_STORAGE;
    }
    for (int p = 1; p <= sqlite3_bind_parameter_count(st); p++) {
        const char *nm = sqlite3_bind_parameter_name(st, p);
        for (size_t i = 0; nm && i < n; i++) {
            if (strcmp(nm + 1, b[i].name) != 0) continue;
            if (b[i].t == 'i') sqlite3_bind_int64(st, p, b[i].i);
            else if (b[i].t == 'r') sqlite3_bind_double(st, p, b[i].r);
            else if (b[i].t == 's') bind_text(st, p, b[i].s);
        }
    }
    int rc = sqlite3_step(st);
    FdStatus out = FD_OK;
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
        if (err) snprintf(err, errcap, "%s", sqlite3_errmsg(db));
        out = (rc == SQLITE_CONSTRAINT || rc == SQLITE_MISMATCH) ? FD_ERR_ARG : FD_ERR_STORAGE;
    } else if (sqlite3_changes(db) == 0) {
        if (err) snprintf(err, errcap, "no matching record");
        out = FD_ERR_NOT_FOUND;
    } else if (last_id) {
        *last_id = sqlite3_last_insert_rowid(db);
    }
    sqlite3_finalize(st);
    return out;
}

typedef struct {
    bool contact;
    char why[200];
} QueryAuth;

static int query_authorize(void *ud, int action, const char *a, const char *b,
                           const char *dbname, const char *via) {
    static const char *const TABLES[] = {
        "patients", "appointments", "coverage", "referrals", "audit_log",
        "outbox_jobs", "providers", "treatments", "ledger", "balances",
        "claims", "clinical_notes", "recalls", "tasks", "inventory",
        "perio_exams", "perio_teeth", "perio_sites", "perio_summary",
        "patient_flags", "stock_moves", "stock_kits", "stock_status",
    };
    static const char *const CONTACT[] = {
        "patients.phone", "patients.dob", "patients.allergies",
        "coverage.member_id", "coverage.group_id", "audit_log.detail",
    };
    (void)dbname;
    (void)via;
    QueryAuth *q = (QueryAuth *)ud;
    if (action == SQLITE_SELECT || action == SQLITE_RECURSIVE) return SQLITE_OK;
    if (action == SQLITE_FUNCTION) {
        return b && sqlite3_stricmp(b, "load_extension") == 0 ? SQLITE_DENY : SQLITE_OK;
    }
    if (action != SQLITE_READ) {
        snprintf(q->why, sizeof(q->why), "only SELECT is allowed here");
        return SQLITE_DENY;
    }
    if (!q->contact) {
        char col[96];
        snprintf(col, sizeof(col), "%.40s.%.40s", a ? a : "", b ? b : "");
        for (size_t i = 0; i < sizeof(CONTACT) / sizeof(CONTACT[0]); i++) {
            if (sqlite3_stricmp(col, CONTACT[i]) == 0) {
                snprintf(q->why, sizeof(q->why),
                         "%.50s is withheld by the clinic privacy setting, like "
                         "all of phone, dob, allergies, member_id, group_id; "
                         "select other columns", CONTACT[i]);
                return SQLITE_DENY;
            }
        }
    }
    for (size_t i = 0; i < sizeof(TABLES) / sizeof(TABLES[0]); i++) {
        if (a && sqlite3_stricmp(a, TABLES[i]) == 0) return SQLITE_OK;
    }
    /* Subqueries and CTEs report a read with an empty column name. */
    if (b && b[0] == '\0' && a && sqlite3_strnicmp(a, "sqlite_", 7) != 0 &&
        sqlite3_stricmp(a, "settings") != 0 && sqlite3_stricmp(a, "staff") != 0 &&
        sqlite3_stricmp(a, "llm_cache") != 0 && sqlite3_stricmp(a, "talks") != 0) {
        return SQLITE_OK;
    }
    snprintf(q->why, sizeof(q->why), "table %.40s is not available", a ? a : "?");
    return SQLITE_DENY;
}

static int query_too_long(void *ud) {
    return ++*(int *)ud > 2000; /* x 10k VM steps: about a second */
}

/* "no such column: c.ins_state" alone leaves a model guessing: name its table. */
static void say_where(sqlite3 *db, char *out, size_t cap) {
    static const char NO[] = "no such column: ";
    const char *col = strstr(out, NO), *dot = col ? strrchr(col, '.') : NULL;
    sqlite3_stmt *st = NULL;
    if (!col) return;
    col = dot ? dot + 1 : col + sizeof(NO) - 1;
    if (sqlite3_prepare_v2(db, "SELECT '. ' || ?1 || ' is a column of: ' || group_concat(m.name,', ')"
                           " FROM sqlite_master m JOIN pragma_table_info(m.name) c WHERE c.name=?1"
                           " AND m.type IN('table','view') AND m.name NOT IN('settings','staff',"
                           "'llm_cache','talks')", -1, &st, NULL) != SQLITE_OK) return;
    bind_text(st, 1, col);
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_text(st, 0)) {
        const size_t n = strlen(out);
        snprintf(out + n, cap - n, "%s", (const char *)sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
}

/* sep '|' and 60 rows for the model; '\x1f' and no row cap for the screen. */
static FdStatus run_select(FdStore *store, const char *sql, bool contact,
                           char sep, const char *find, char *out, size_t cap, bool *cut_out) {
    const bool screen = sep != '|';
    const int max_rows = screen ? INT_MAX : 60;
    sqlite3 *db = store->db;
    sqlite3_stmt *st = NULL;
    const char *tail = NULL;
    QueryAuth q = { contact, "" };
    if (cap < 128) return FD_ERR_ARG;
    sqlite3_set_authorizer(db, query_authorize, &q);
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, &tail);
    sqlite3_set_authorizer(db, NULL, NULL);
    while (tail && (*tail == ' ' || *tail == ';' || *tail == '\n' ||
                    *tail == '\r' || *tail == '\t')) tail++;
    if (rc != SQLITE_OK || !st || !sqlite3_stmt_readonly(st) || (tail && *tail)) {
        snprintf(out, cap, "SQL error: %s", q.why[0] ? q.why : rc != SQLITE_OK ? sqlite3_errmsg(db)
                                   : "send exactly one SELECT");
        sqlite3_finalize(st);
        if (!q.why[0]) say_where(db, out, cap);
        return FD_ERR_ARG;
    }
    int ticks = 0;
    sqlite3_progress_handler(db, 10000, query_too_long, &ticks);
    size_t n = 0;
    int cols = sqlite3_column_count(st), rows = 0;
    bool cut = false;
    const size_t lim = cap - 64; /* room for the truncation notice */
    for (int c = 0; c < cols && n < lim; c++) {
        if (c) out[n++] = sep;
        n += (size_t)snprintf(out + n, lim - n, "%s", sqlite3_column_name(st, c));
    }
    while (n < lim && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (rows == max_rows) { cut = true; break; }
        size_t start = n;
        out[n++] = '\n';
        for (int c = 0; c < cols && n < lim; c++) {
            const char *name = sqlite3_column_name(st, c);
            const size_t len = name ? strlen(name) : 0;
            char clock[32]; /* a model makes 2017 of a time in seconds */
            const char *t = !screen && len > 4 && strcmp(name + len - 4, "_utc") == 0 &&
                            sqlite3_column_type(st, c) == SQLITE_INTEGER
                ? !sqlite3_column_int64(st, c) ? "never"
                  : fd_local_fmt(sqlite3_column_int64(st, c), "%Y-%m-%d %H:%M", clock, sizeof(clock))
                : (const char *)sqlite3_column_text(st, c);
            if (c) out[n++] = sep;
            size_t from = n;
            n += (size_t)snprintf(out + n, lim - n, "%s", t ? t : screen ? "" : "NULL");
            for (; screen && from < n && from < lim; from++)
                if ((unsigned char)out[from] < 32) out[from] = ' ';
        }
        if (n >= lim) { n = start; cut = true; break; } /* whole rows only */
        if (find && !fd_has(out + start, find)) { n = start; continue; }
        rows++;
    }
    if (n >= lim) n = lim - 1;
    out[n] = '\0';
    sqlite3_progress_handler(db, 0, NULL, NULL);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        snprintf(out, cap, "SQL error: %s", rc == SQLITE_INTERRUPT ? "query too expensive, narrow it"
                                        : sqlite3_errmsg(db));
        sqlite3_finalize(st);
        return FD_ERR_ARG;
    }
    if (screen) *cut_out = cut;
    else if (cut) snprintf(out + n, cap - n, "\n(more rows cut: narrow or aggregate)");
    else if (rows == 0) snprintf(out + n, cap - n, "\n(no rows)");
    sqlite3_finalize(st);
    return FD_OK;
}

/* start_utc >= '2026-12-29', or date(start_utc) without 'unixepoch': SQLite
 * takes both, finds nothing or everything, and the model says "no visits today".
 * ponytail: looks at the text, not at the parsed query; sees the usual ways. */
static bool time_mixup(const char *sql) {
    static const char *const DATES[] = { "date(", "datetime(", "time(", "current_", "strftime(", "'2", "'1" };
    for (const char *p = sql; (p = strstr(p, "_utc")) != NULL;) {
        const char *b = p, *e = p += 4;
        if (isalnum((unsigned char)*p) || *p == '_') continue;
        e += strspn(e, " \t\r\n");
        const size_t op = strspn(e, "<>=!"), between = sqlite3_strnicmp(e, "between", 7) ? 0 : 7;
        if (op || between) { /* what is it compared with? */
            e += op + between;
            e += strspn(e, " \t\r\n(");
            for (size_t i = 0; i < sizeof(DATES) / sizeof(DATES[0]); i++) {
                const size_t n = strlen(DATES[i]);
                if (sqlite3_strnicmp(e, DATES[i], (int)n) != 0) continue;
                if (DATES[i][0] == '\'' ? e[strspn(e + 1, "0123456789") + 1] == '-'
                                        : strncmp(e, "strftime('%s'", 13) != 0) return true;
            }
        } else if (*e == ',' || *e == ')') { /* date(start_utc ...) */
            while (b > sql && *b != '(') b--;
            const char *f = b, *end = strchr(e, ')');
            while (f > sql && isalpha((unsigned char)f[-1])) f--;
            const size_t n = (size_t)(b - f);
            if (((n == 4 || n == 8) && (sqlite3_strnicmp(b - 4, "date", 4) == 0 ||
                                        sqlite3_strnicmp(b - 4, "time", 4) == 0)) && end) {
                bool known = false;
                for (const char *m = e; m < end; m++)
                    known = known || sqlite3_strnicmp(m, "'unixepoch'", 11) == 0 ||
                            sqlite3_strnicmp(m, "'auto'", 6) == 0;
                if (!known) return true;
            }
        }
    }
    return false;
}

FdStatus fd_store_query(FdStore *store, const char *sql, bool contact, char *out, size_t cap) {
    if (time_mixup(sql)) {
        snprintf(out, cap, "SQL error: *_utc columns are unix seconds, not dates. For a day write "
                 "date(start_utc,'unixepoch','localtime')='2026-12-29', for a time "
                 "start_utc>=unixepoch('2026-12-29 14:00','utc')");
        return FD_ERR_ARG;
    }
    return run_select(store, sql, contact, '|', NULL, out, cap, NULL);
}

FdStatus fd_store_rows(FdStore *store, const char *sql, const char *find, char *out, size_t cap, bool *cut) {
    *cut = false;
    return run_select(store, sql, true, '\x1f', find, out, cap, cut);
}

bool fd_setting_get(FdStore *store, const char *key, char *out, size_t cap) {
    return ask(store->db, "SELECT v FROM settings WHERE k=?1", key, out, cap);
}

void fd_setting_set(FdStore *store, const char *key, const char *val) {
    (void)fd_store_exec(store, "INSERT INTO settings VALUES(:k,:v) ON CONFLICT(k) DO UPDATE SET v=excluded.v WHERE "
                        "settings.v IS NOT excluded.v", BINDS(FD_S("k", key), FD_S("v", val)), NULL, NULL, 0);
}

void fd_used_add(FdStore *store, const char *model) {
    (void)fd_store_exec(store, "INSERT INTO settings VALUES('llm_used '||:m,'1') ON CONFLICT(k) DO UPDATE SET "
                        "v=CAST(CAST(v AS INTEGER)+1 AS TEXT)", BINDS(FD_S("m", model)), NULL, NULL, 0);
}

bool fd_used_most(FdStore *store, int nth, char *out, size_t cap) {
    char n[16];
    snprintf(n, sizeof(n), "%d", nth);
    return ask(store->db, "SELECT substr(k,10) FROM settings WHERE k GLOB 'llm_used *' ORDER BY CAST(v AS INTEGER) DESC,k "
               "LIMIT 1 OFFSET CAST(?1 AS INTEGER)", n, out, cap);
}

bool fd_llm_cache_get(FdStore *store, const char *key, char *out, size_t cap) {
    return ask(store->db, "SELECT resp FROM llm_cache WHERE k=?1 AND ts>unixepoch()-86400", key, out, cap);
}

void fd_llm_cache_put(FdStore *store, const char *key, const char *resp) {
    const bool one = fd_txn_begin(store) == FD_OK; /* one trip to the disk, not two */
    (void)run(store->db, "DELETE FROM llm_cache WHERE ts<=unixepoch()-86400");
    (void)fd_store_exec(store, "INSERT OR REPLACE INTO llm_cache(k,resp) VALUES(:k,:v)",
                        BINDS(FD_S("k", key), FD_S("v", resp)), NULL, NULL, 0);
    if (one) (void)fd_txn_commit(store);
}

/* ------------------------- conversations with the agent, and its memory ---------------- */

bool fd_talk_add(FdStore *s, fd_id_t *talk, const char *said) {
    char n[24];
    if (fd_txn_begin(s) != FD_OK) return false;
    bool ok = *talk || ask(s->db, "SELECT coalesce(max(talk),0)+1 FROM talks", NULL, n, sizeof(n));
    const fd_id_t to = *talk ? *talk : ok ? strtoll(n, NULL, 10) : 0;
    ok = ok && fd_store_exec(s, "INSERT INTO talks(talk,said) VALUES(:t,:s)", BINDS(FD_I("t", to), FD_S("s", said)), NULL, NULL, 0) == FD_OK;
    if (ok && !*talk) ok = run(s->db, "DELETE FROM talks WHERE talk NOT IN(SELECT talk FROM talks GROUP BY talk ORDER BY max(turn_id) DESC LIMIT 50)");
    if (!ok) fd_txn_rollback(s);
    if (!ok || fd_txn_commit(s) != FD_OK) return false;
    *talk = to;
    return true;
}

bool fd_talk_get(FdStore *s, fd_id_t *talk, FdStr *out) {
    sqlite3_stmt *st = NULL;
    const size_t from = out->n;
    if (sqlite3_prepare_v2(s->db, "SELECT said,talk FROM talks WHERE talk=CASE ?1 WHEN 0 THEN (SELECT talk FROM talks ORDER BY turn_id DESC "
                           "LIMIT 1) ELSE ?1 END ORDER BY turn_id", -1, &st, NULL) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, *talk);
    while (sqlite3_step(st) == SQLITE_ROW) {
        str_add(out, text_at(st, 0));
        str_add(out, "\n");
        *talk = sqlite3_column_int64(st, 1);
    }
    sqlite3_finalize(st);
    return out->n > from && !out->oom;
}

bool fd_talk_list(FdStore *s, char *out, size_t cap) {
    return ask(s->db, "SELECT group_concat(t,char(10)) FROM (SELECT talk||strftime(' %Y-%m-%d %H:%M ',max(at_utc),'unixepoch','localtime')||"
               "(SELECT replace(substr(f.said->>'q',1,90),char(10),' ') FROM talks f WHERE f.talk=g.talk ORDER BY f.turn_id LIMIT 1) AS t "
               "FROM talks g GROUP BY talk ORDER BY max(turn_id) DESC)", NULL, out, cap) && out[0];
}

FdStatus fd_talk_delete(FdStore *s, fd_id_t talk) {
    FdStatus st = fd_txn_begin(s);
    if (st != FD_OK) return st;
    st = fd_store_exec(s, "DELETE FROM talks WHERE :t IN(talk,0)", BINDS(FD_I("t", talk)), NULL, NULL, 0);
    return fd_txn_end(s, st, "DESK", "TALK_DELETED", "talk=%lld", (long long)talk);
}

bool fd_memory_list(FdStore *s, char *out, size_t cap) {
    return ask(s->db, "SELECT group_concat(t,char(10)) FROM (SELECT memory_id||' '||replace(title,char(10),' ') AS t FROM memory "
               "ORDER BY memory_id)", NULL, out, cap) && out[0];
}

uint64_t fd_store_stamp(FdStore *s) {
    sqlite3_int64 v = 0; /* moves when another connection commits */
    if (s->stamp || sqlite3_prepare_v3(s->db, "PRAGMA data_version", -1,
                                       SQLITE_PREPARE_PERSISTENT, &s->stamp, NULL) == SQLITE_OK) {
        if (sqlite3_step(s->stamp) == SQLITE_ROW) v = sqlite3_column_int64(s->stamp, 0);
        sqlite3_reset(s->stamp);
    }
    return (uint64_t)v << 40 ^ (uint64_t)sqlite3_total_changes64(s->db);
}

/* ------------------------- what a dry run changes ---------------------- */

static void seen_cell(FdStr *s, sqlite3_value *v) {
    const char *t = v ? (const char *)sqlite3_value_text(v) : NULL;
    str_add(s, "\x1f");
    const size_t from = s->n;
    if (t) str_add(s, t);
    for (size_t i = from; i < s->n; i++)
        if ((unsigned char)s->p[i] < 32) s->p[i] = ' ';
}

/* "~table", "+table" or "-table", then the old and the new value of every
 * column. Triggers' changes come by here too. */
static void on_change(void *ud, sqlite3 *db, int op, const char *dbname,
                      const char *table, sqlite3_int64 k1, sqlite3_int64 k2) {
    static const char *const SKIP[] = { "audit_log", "stock_moves", "patient_flags",
                                        "llm_cache", "settings" };
    FdStr *s = &((FdStore *)ud)->seen;
    (void)dbname;
    (void)k1;
    (void)k2;
    for (size_t i = 0; i < sizeof(SKIP) / sizeof(SKIP[0]); i++)
        if (strcmp(table, SKIP[i]) == 0) return;
    str_add(s, op == SQLITE_INSERT ? "+" : op == SQLITE_DELETE ? "-" : "~");
    str_add(s, table);
    for (int i = 0; i < sqlite3_preupdate_count(db); i++) {
        sqlite3_value *a = NULL, *b = NULL;
        if (op != SQLITE_INSERT) sqlite3_preupdate_old(db, i, &a);
        if (op != SQLITE_DELETE) sqlite3_preupdate_new(db, i, &b);
        seen_cell(s, a);
        seen_cell(s, b);
    }
    str_add(s, "\n");
}

void fd_store_watch(FdStore *store, bool on) {
    store->seen.n = 0;
    store->seen.oom = false;
    sqlite3_preupdate_hook(store->db, on ? on_change : NULL, store);
}

static bool ends(const char *s, const char *with) {
    const size_t n = strlen(s), k = strlen(with);
    return n > k && strcmp(s + n - k, with) == 0;
}

static bool one_of(const char *s, const char *const *list, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (strcmp(s, list[i]) == 0) return true;
    return false;
}

/* A stored value the way a person reads it. */
static const char *cell_text(const char *col, const char *v, char *b, size_t cap) {
    static const char *const FLAG[] = { "preauth_required", "preauth_approved",
        "financial_waiver_signed", "active", "in_network", "urgent", "done", "bop",
        "plaque", "supp" };
    const long long n = strtoll(v, NULL, 10);
    if (!v[0] || (n == 0 && ends(col, "_utc"))) return T("nothing");
    if (one_of(col, FLAG, sizeof(FLAG) / sizeof(FLAG[0]))) return n ? T("yes") : T("no");
    if (strcmp(col, "visit_state") == 0) return T(fd_visit_state_str((VisitState)n));
    if (strcmp(col, "ins_state") == 0) return T(fd_ins_state_str((InsuranceState)n));
    if (strcmp(col, "state") == 0) return T(fd_referral_state_str((ReferralState)n));
    if (strcmp(col, "status") == 0 || strcmp(col, "kind") == 0) return T(v);
    if (strcmp(col, "last_verified_utc") == 0) /* now: a plan may wait for its yes */
        return fd_local_fmt((fd_utc_t)n, "%Y-%m-%d", b, cap);
    if (ends(col, "_utc")) return fd_local_fmt((fd_utc_t)n, "%Y-%m-%d %H:%M", b, cap);
    if (ends(col, "_cents")) {
        snprintf(b, cap, "%s$%lld.%02lld", n < 0 ? "-" : "", llabs(n) / 100, llabs(n) % 100);
        return b;
    }
    size_t k = (size_t)snprintf(b, cap, "%s", v);
    if (k >= cap) { /* whole characters, and say that there is more */
        for (k = cap - 4; k && ((unsigned char)b[k] & 0xC0) == 0x80;) k--;
        snprintf(b + k, cap - k, "...");
    }
    return b;
}

static const char *col_text(const char *col, char *b, size_t cap) {
    static const char *const CUT[] = { "_cents", "_utc", "_id" };
    if (strcmp(col, "operatory_id") == 0) return T("room");
    if (strcmp(col, "visit_state") == 0 || strcmp(col, "state") == 0) return T("status");
    if (strcmp(col, "ins_state") == 0) return T("insurance");
    size_t n = (size_t)snprintf(b, cap, "%s", col);
    for (size_t i = 0; i < 3; i++)
        if (ends(b, CUT[i])) b[n -= strlen(CUT[i])] = '\0';
    for (char *p = b; *p; p++) if (*p == '_') *p = ' ';
    return T(b);
}

bool fd_store_changes(FdStore *store, char *out, size_t cap, size_t *n) {
    static const char *const NOUN[][2] = { { "appointments", "visit" },
        { "coverage", "insurance" }, { "clinical_notes", "note" },
        { "outbox_jobs", "message" }, { "inventory", "stock" }, { "stock_kits", "kit" },
        { "perio_exams", "perio exam" }, { "perio_teeth", "perio chart" },
        { "perio_sites", "perio chart" } };
    static const char *const DULL[] = { "row_version", "updated_utc", "created_utc",
        "last_touch_utc", "ts_utc" };
    bool ok = !store->seen.oom, described = false;
    char *line = store->seen.p, *next = NULL;
    for (; ok && store->seen.n && line && *line; line = next) {
        next = line + strcspn(line, "\n");
        *next++ = '\0';
        const char kind = line[0], *cell[2 * 40];
        size_t cells = 0;
        for (char *p = line; (p = strchr(p, '\x1f')) != NULL && cells < 80;) {
            *p++ = '\0';
            cell[cells++] = p;
        }
        const char *table = line + 1;
        if (kind == '+' && !described) { /* the operation's own line says it */
            described = true;
            continue;
        }
        char sql[96], who[96] = "", noun[32], b1[200], b2[200], b3[48];
        snprintf(sql, sizeof(sql), "SELECT * FROM \"%.40s\" LIMIT 0", table);
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(store->db, sql, -1, &st, NULL) != SQLITE_OK) return false;
        const int cols = sqlite3_column_count(st);
        #define CELL(i, side) ((size_t)(i) * 2 + 1 < cells ? cell[(i) * 2 + (side)] : "")
        for (int i = 0; i < cols && !who[0]; i++) {
            const char *col = sqlite3_column_name(st, i), *v = CELL(i, kind == '+');
            if (strcmp(col, "name") == 0 || strcmp(col, "item") == 0 ||
                strcmp(col, "title") == 0) snprintf(who, sizeof(who), "%s", v);
            else if (strcmp(col, "patient_id") == 0 && strcmp(table, "patients") != 0)
                (void)ask(store->db, "SELECT name FROM patients WHERE patient_id=?1", v, who, sizeof(who));
            else if (strcmp(col, "exam_id") == 0 && strcmp(table, "perio_exams") != 0)
                (void)ask(store->db, "SELECT name FROM patients JOIN perio_exams USING(patient_id) WHERE exam_id=?1", v,
                          who, sizeof(who));
        }
        snprintf(noun, sizeof(noun), "%.30s", table);
        if (ends(noun, "s")) noun[strlen(noun) - 1] = '\0';
        for (size_t i = 0; i < sizeof(NOUN) / sizeof(NOUN[0]); i++)
            if (strcmp(table, NOUN[i][0]) == 0) snprintf(noun, sizeof(noun), "%s", NOUN[i][1]);
        const size_t from = *n;
        ok = fd_chat_sbadd(out, cap, n, "    %s%s%s%s", kind == '-' ? T("deletes ") : kind == '+'
                           ? T("adds ") : "", T(noun), who[0] ? " " : "", who);
        size_t shown = 0;
        for (int i = 0; ok && i < cols; i++) {
            const char *col = sqlite3_column_name(st, i), *a = CELL(i, 0), *b = CELL(i, 1);
            const char *sep = shown ? ", " : ": ";
            if (one_of(col, DULL, sizeof(DULL) / sizeof(DULL[0]))) continue;
            if (kind == '~') {
                if (strcmp(a, b) == 0) continue;
                ok = fd_chat_sbadd(out, cap, n, "%s%s %s -> %s", sep, col_text(col, b3, sizeof(b3)),
                                   cell_text(col, a, b1, sizeof(b1)), cell_text(col, b, b2, sizeof(b2)));
            } else {
                const char *v = kind == '-' ? a : b;
                if (!v[0] || (strcmp(v, "0") == 0 && !ends(col, "state")) || ends(col, "_id") ||
                    strcmp(v, who) == 0) continue;
                ok = fd_chat_sbadd(out, cap, n, "%s%s %s", sep, col_text(col, b3, sizeof(b3)),
                                   cell_text(col, v, b1, sizeof(b1)));
            }
            shown++;
        }
        #undef CELL
        sqlite3_finalize(st);
        if (kind == '~' && !shown) *n = from; /* bookkeeping only */
        else ok = ok && fd_chat_sbadd(out, cap, n, "\n");
        out[*n] = '\0';
    }
    store->seen.n = 0;
    return ok;
}
