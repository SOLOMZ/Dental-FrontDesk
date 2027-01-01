/* Opening the file: is it whole, from which version, which upgrades does it need. Rooms, stock.
 *
 * A part of sqlite_store.c, which includes it: not compiled by itself. */

/* ------------------------- open / close ------------------------------ */

/* ---- names with a slip in them ----
 * near('Doe, Jane', 'jane deo') = 1: how many letters are wrong if each word of the second is one of the first; NULL =
 * somebody else. In a word of 3 letters and more one may be wrong, missing, too many or two swapped; from 7 on two. */
enum { LETTERS = 24 };

static size_t near_word(const char **p, unsigned w[LETTERS]) {
    size_t n = 0;
    *p += strspn(*p, " ,.");
    for (; **p && !strchr(" ,.", **p); (*p)++) {
        const unsigned char c = (unsigned char)**p;
        if ((c & 0xC0) == 0x80 && n) w[n - 1] = w[n - 1] << 6 | (c & 0x3F); /* the rest of a letter */
        else if (n < LETTERS) w[n++] = c >= 'A' && c <= 'Z' ? c + 32u : c;
        else return 0;
    }
    return n;
}

static int near_by(const unsigned *a, size_t n, const unsigned *b, size_t m) {
    int d[3][LETTERS + 1] = { { 0 } };
    if (n > m + 2 || m > n + 2) return 9;
    for (size_t j = 0; j <= m; j++) d[0][j] = (int)j;
    for (size_t i = 1; i <= n; i++) {
        int *const now = d[i % 3], *const up = d[(i + 2) % 3], *const before = d[(i + 1) % 3];
        now[0] = (int)i;
        for (size_t j = 1; j <= m; j++) {
            int k = up[j - 1] + (a[i - 1] != b[j - 1]);
            if (up[j] + 1 < k) k = up[j] + 1;
            if (now[j - 1] + 1 < k) k = now[j - 1] + 1;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && before[j - 2] + 1 < k) k = before[j - 2] + 1;
            now[j] = k;
        }
    }
    return d[n % 3][m];
}

static void near_sql(sqlite3_context *c, int argc, sqlite3_value **v) {
    const char *const name = (const char *)sqlite3_value_text(v[0]), *said = (const char *)sqlite3_value_text(v[1]);
    unsigned a[LETTERS], b[LETTERS];
    int sum = 0, words = 0;
    (void)argc;
    for (size_t n; name && said && (n = near_word(&said, a)) > 0; words++) {
        int best = 9;
        const char *p = name;
        for (size_t m; best && (m = near_word(&p, b)) > 0;) {
            const int k = near_by(a, n, b, m);
            if (k < best) best = k;
        }
        if (best > (n < 3 ? 0 : n < 7 ? 1 : 2)) return;
        sum += best;
    }
    if (words) sqlite3_result_int(c, sum);
}

static bool near_on(sqlite3 *db) {
    return sqlite3_create_function(db, "near", 2, SQLITE_UTF8 | SQLITE_DETERMINISTIC | SQLITE_DIRECTONLY, NULL, near_sql, NULL,
                                   NULL) == SQLITE_OK;
}

/* Integrity, version check, schema and upgrades. why explains a refusal. */
static bool db_prepare(sqlite3 *db, char *why, size_t cap) {
    char v[160] = "";
    sqlite3_busy_timeout(db, 5000); /* another FrontDesk program is writing */
    if (!ask(db, "PRAGMA quick_check(1)", NULL, v, sizeof(v)) || strcmp(v, "ok") != 0) {
        snprintf(why, cap, "it is damaged (%.90s). Copy back a file from the backups folder with --restore",
                 v[0] ? v : sqlite3_errmsg(db));
        return false;
    }
    ask(db, "PRAGMA user_version", NULL, v, sizeof(v));
    if (atoi(v) > SCHEMA_VERSION) {
        snprintf(why, cap, "a newer FrontDesk wrote it (version %s, this program knows %d)", v, SCHEMA_VERSION);
        return false;
    }
    bool ok = run(db, SCHEMA) && run(db, "BEGIN IMMEDIATE");
    for (size_t i = 0; ok && i < sizeof(SCHEMA_CLINIC) / sizeof(SCHEMA_CLINIC[0]); i++) ok = run(db, SCHEMA_CLINIC[i]);
    /* read again under the lock: two programs may start together */
    ok = ok && ask(db, "PRAGMA user_version", NULL, v, sizeof(v));
    for (int i = atoi(v); ok && i < SCHEMA_VERSION; i++) {
        snprintf(v, sizeof(v), "PRAGMA user_version=%d", i + 1);
        ok = run(db, MIGRATE[i]) && run(db, v);
    }
    /* Backfill for databases that predate the triggers (no-op afterwards). */
    ok = ok && run(db, "INSERT INTO patient_flags SELECT patient_id,allergies<>'',phone<>'',dob<>'' FROM patients "
                   "WHERE patient_id NOT IN(SELECT patient_id FROM patient_flags);COMMIT");
    if (!ok) snprintf(why, cap, "%s", sqlite3_errmsg(db));
    return ok;
}

/* Patient data: this user only. Windows keeps the folder's permissions. */
static void private_file(const char *path) {
#if defined(_WIN32) || defined(__CYGWIN__)
    (void)path;
#else
    (void)chmod(path, 0600);
#endif
}

/* Cygwin quirk: when the process cwd equals the POSIX root ("/" - the relocated
 * msys-2.0.dll in the unified bundle makes root == cwd), sqlite's relative-path
 * open fails with CANTOPEN even though plain open() works. So the Windows cwd goes
 * in front; drive letters, ":memory:" and a leading '/' pass through untouched. */
const char *fd_sql_path(const char *path, char abs[768]) {
#if defined(_WIN32) || defined(__CYGWIN__)
    char win[MAX_PATH];
    if (path[0] && path[0] != '/' && path[0] != '\\' && !strchr(path, ':') && GetCurrentDirectoryA(sizeof(win), win) > 0) {
        win[MAX_PATH - 1] = '\0';
        const size_t l = strlen(win);
        snprintf(abs, 768, "%s%s%s", win, l && strchr("\\/", win[l - 1]) ? "" : "/", path);
        return abs;
    }
#else
    (void)abs;
#endif
    return path;
}

FdStore *fd_store_sqlite_open(const char *path) {
    /* A runaway query fails with "out of memory" instead of taking the
     * machine down. Normal use stays under 10 MB. */
    sqlite3_hard_heap_limit64(256 * 1024 * 1024);
    char abs[768];
    path = fd_sql_path(path, abs);
    char why[256], half[800];
    for (int i = 0; i < 2; i++) {
        snprintf(half, sizeof(half), "%s.restoring%s", path, i ? "-journal" : ""); /* put_in was cut off: it holds the patients too */
        (void)unlink(half);
    }
    if (fd_vault_sealed(path) && !fd_vault_on() && !fd_vault_ask(path, path)) return NULL;
    FdStore *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    if (fd_vault_sqlite(path, &s->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE) != SQLITE_OK) {
        fprintf(stderr, "Cannot open %s: %s\n", path, sqlite3_errmsg(s->db));
    } else {
        if (path[0] && strcmp(path, ":memory:") != 0) private_file(path);
        if (db_prepare(s->db, why, sizeof(why)) && near_on(s->db)) return s;
        fprintf(stderr, "Cannot use %s: %s\n", path, why);
    }
    fd_store_close(s);
    return NULL;
}

const char *fd_store_file(FdStore *store) {
    const char *file = sqlite3_db_filename(store->db, "main");
    return file && file[0] ? file : NULL;
}

bool fd_store_beside(FdStore *store, const char *name, char *out, size_t cap) {
    const char *const file = fd_store_file(store);
    if (!file) return false;
    size_t dir = strlen(file);
    while (dir && file[dir - 1] != '/' && file[dir - 1] != '\\') dir--;
    const int n = snprintf(out, cap, "%.*s%s", (int)dir, file, name);
    return n > 0 && (size_t)n < cap;
}

FdStore *fd_store_reader(FdStore *store) {
    const char *file = fd_store_file(store);
    FdStore *r = file ? calloc(1, sizeof(*r)) : NULL;
    if (r && fd_vault_sqlite(file, &r->db, SQLITE_OPEN_READONLY) == SQLITE_OK &&
        run(r->db, "PRAGMA query_only=ON; PRAGMA temp_store=MEMORY") && near_on(r->db)) {
        sqlite3_busy_timeout(r->db, 5000);
        return r;
    }
    fd_store_close(r);
    return NULL;
}

void fd_store_close(FdStore *s) {
    if (!s) return;
    fd_txn_rollback(s);
    sqlite3_finalize(s->stamp);
    for (size_t i = 0; i < sizeof(s->ready) / sizeof(s->ready[0]); i++) sqlite3_finalize(s->ready[i]);
    sqlite3_close_v2(s->db);
    free(s->seen.p);
    free(s);
}

/* ------------------------- clinic tables (fd_clinic.h) ---------------- */

#define DIGITS(x) "replace(replace(replace(replace(replace(" x ",'-',''),' ',''),'(',''),')',''),'.','')"

FdStatus fd_patient_find(FdStore *s, const char *text, bool exact, Patient *out, size_t cap, size_t *n) {
    return list(s, T_PAT, exact ? "WHERE name=?1 ORDER BY patient_id LIMIT ?2"
                : "WHERE instr(lower(name),lower(?1)) OR (length(?1)>2 AND instr(" DIGITS("phone") "," DIGITS("?1")
                  ")) OR patient_id=?1 ORDER BY name,patient_id LIMIT ?2", text, ARGS((int64_t)cap), out, cap, n);
}

fd_id_t fd_patient_step(FdStore *store, fd_id_t id, int dir) {
    char key[24], out[24];
    snprintf(key, sizeof(key), "%lld", (long long)id);
    #define STEP(agg, op) "SELECT coalesce((SELECT " agg "(patient_id) FROM " \
        "patients WHERE patient_id" op "CAST(?1 AS INTEGER)),(SELECT " agg \
        "(patient_id) FROM patients),0)"
    return ask(store->db, dir < 0 ? STEP("max", "<") : STEP("min", ">"), key, out, sizeof(out)) ? strtoll(out, NULL, 10) : 0;
    #undef STEP
}

/* ------------------------- stock --------------------------------------- */

FdStatus fd_stock_list(FdStore *s, bool alerts, FdStockItem *out, size_t cap, size_t *n) {
    #define URGENT " ORDER BY CASE WHEN level='OUT' THEN 0 WHEN expiry='EXPIRED' THEN 1 WHEN level='SHORT' THEN 2 " \
        "WHEN level='LOW' THEN 3 ELSE 4+(expiry='') END, item"
    return list(s, T_STOCK, alerts ? "WHERE note<>''" URGENT : URGENT, NULL, NULL, 0, out, cap, n);
}

int fd_stock_summary(FdStore *store, char *out, size_t cap) {
    static _Thread_local FdStockItem it[256]; /* helpers of the agent look too */
    size_t n = 0, w = 0;
    if (cap) out[0] = '\0';
    if (fd_stock_list(store, true, it, 256, &n) != FD_OK) return 0;
    for (size_t i = 0; i < n; i++) {
        const char *bad = strstr(it[i].note, "EXPIRED");
        size_t k = bad ? 7 : strcspn(it[i].note, ",;"); /* just the level */
        char one[96];
        int l = snprintf(one, sizeof(one), "%s%s %.*s", i ? "; " : "",
                         it[i].item, (int)k, bad ? bad : it[i].note);
        if (w + (size_t)l + 16 > cap) { /* room for the count that follows */
            snprintf(out + w, cap - w, "; +%zu more", n - i);
            break;
        }
        w += (size_t)snprintf(out + w, cap - w, "%s", one);
    }
    return (int)n;
}

bool fd_stock_line(FdStore *store, const char *item, char *out, size_t cap) {
    if (ask(store->db, "SELECT CASE WHEN level IN ('LOW','SHORT') THEN item||': '||note ELSE printf('%s: %d %s left%s%s',"
            "item,qty,unit,CASE note WHEN '' THEN '' ELSE '. ' END,note) END FROM stock_status WHERE item=trim(?1)",
            item, out, cap)) return true;
    char alike[160] = "";
    ask(store->db, "SELECT group_concat(item,'; ') FROM (SELECT item FROM inventory WHERE instr(lower(item),lower(trim(?1))) "
        "OR instr(lower(?1),lower(item)) ORDER BY item LIMIT 5) HAVING count(*)>0", item, alike, sizeof(alike));
    snprintf(out, cap, "no stock item \"%.60s\"%s%s", item, alike[0] ? ", did you mean: " : "", alike);
    return false;
}

int fd_default_provider(FdStore *store) {
    char id[24] = "";
    ask(store->db, "SELECT coalesce(min(provider_id),1) FROM providers WHERE role<>'desk'", NULL, id, sizeof(id));
    return atoi(id) > 0 ? atoi(id) : 1;
}

int fd_room_count(FdStore *store) {
    char v[16];
    int n = fd_setting_get(store, "rooms", v, sizeof(v)) ? atoi(v) : 4;
    return n >= 1 && n <= 8 ? n : 4;
}
