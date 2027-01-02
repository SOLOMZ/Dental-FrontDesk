/* Copies: daily ones, restoring, importing a packed one, encryption of the file.
 *
 * A part of sqlite_store.c, which includes it: not compiled by itself. */

/* ------------------------- backups ------------------------------------ */

FdStatus fd_store_backup(FdStore *store, const char *path, char *err, size_t cap) {
    char tmp[1024];
    struct stat sb;
    if (stat(path, &sb) == 0) {
        snprintf(err, cap, "%s already exists", path);
        return FD_ERR_ARG;
    }
    /* Written under another name, flushed, then renamed: a crash half way
     * never leaves something that looks like a good backup. */
    snprintf(tmp, sizeof(tmp), "%.1000s.partial", path);
    (void)unlink(tmp);
    const FdStatus made = fd_store_exec(store, "VACUUM INTO :to", BINDS(FD_S("to", tmp)), NULL, err, cap);
    const bool full = made == FD_OK || made == FD_ERR_NOT_FOUND; /* it changes no row */
    int fd = full ? open(tmp, O_RDWR) : -1;
    bool ok = fd >= 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    if (ok) private_file(tmp);
    if (ok && rename(tmp, path) == 0) return FD_OK;
    if (full) snprintf(err, cap, "cannot write %s", path);
    (void)unlink(tmp);
    return FD_ERR_STORAGE;
}

/* The file's name in "C:/clinic/frontdesk.db"; base gets "frontdesk-", 0 = that is no name. */
static const char *base_name(const char *db, char base[64], int *bl) {
    const char *cut = strrchr(db, '/'), *back = strrchr(db, '\\');
    if (back && (!cut || back > cut)) cut = back;
    cut = cut ? cut + 1 : db;
    *bl = snprintf(base, 64, "%.*s-", (int)strcspn(cut, "."), cut);
    if (*bl < 2 || *bl >= 64) *bl = 0;
    return cut;
}

void fd_store_newest(const char *dir, const char *db) {
    enum { KEEP = 14 };
    char base[64], path[1000];
    int bl;
    (void)base_name(db, base, &bl);
    while (bl) { /* names sort by date: drop the oldest beyond KEEP */
        DIR *d = opendir(dir);
        char old[96] = "";
        int n = 0;
        for (struct dirent *e; d && (e = readdir(d));) {
            if (strlen(e->d_name) != (size_t)bl + 13 || strncmp(e->d_name, base, (size_t)bl) != 0 ||
                strspn(e->d_name + bl, "0123456789-") != 10 ||
                strcmp(e->d_name + bl + 10, ".db") != 0) continue;
            n++;
            if (!old[0] || strcmp(e->d_name, old) < 0)
                snprintf(old, sizeof(old), "%.90s", e->d_name);
        }
        if (d) closedir(d);
        if (n <= KEEP) return;
        snprintf(path, sizeof(path), "%.890s/%s", dir, old);
        if (unlink(path) != 0) return;
    }
}

FdStatus fd_store_daily_backup(FdStore *store, bool now, char *err, size_t cap) {
    const char *db = fd_store_file(store);
    char dir[900], day[24], path[1000], base[64];
    struct stat sb;
    int bl;
    if (!db) return FD_OK; /* in-memory */
    snprintf(dir, sizeof(dir), "%.*sbackups", (int)(base_name(db, base, &bl) - db), db);
    (void)mkdir(dir, 0700);
    if (!bl) return FD_ERR_ARG;
    fd_local_fmt(time(NULL), now ? "%Y-%m-%d-%H%M%S" : "%Y-%m-%d", day, sizeof(day));
    snprintf(path, sizeof(path), "%s/%s%s.db", dir, base, day);
    if (stat(path, &sb) == 0) return FD_OK;
    FdStatus rc = fd_store_backup(store, path, err, cap);
    if (rc != FD_OK) return rc;
    fd_vault_copy_key(db); /* a copy is worth nothing without it */
    snprintf(err, cap, "%s", path);
    fd_store_newest(dir, db);
    return FD_OK;
}

/* A table, and not a view or anything else that calls itself one. */
static bool real(sqlite3 *db, const char *table) {
    char v[8];
    return ask(db, "SELECT 1 FROM pragma_table_list WHERE schema='main' AND type='table' AND name=?1 COLLATE NOCASE", table, v, sizeof(v));
}

static long long count_of(sqlite3 *db, const char *table) {
    char sql[120], v[24];
    snprintf(sql, sizeof(sql), "SELECT count(*) FROM %.60s", table);
    return real(db, table) && ask(db, sql, NULL, v, sizeof(v)) ? atoll(v) : -1;
}

/* The rows of one of our tables, in the columns that both have; all of them, or false. */
static bool rows_in(sqlite3 *to, sqlite3 *from, const char *table, const char *where) {
    char cols[900] = "", marks[100] = "", sql[1200], v[8];
    sqlite3_stmt *st = NULL, *put = NULL;
    int k = 0, rc = SQLITE_DONE;
    long long n = count_of(to, table);
    if (!real(from, table)) return true; /* an older copy has not got it yet */
    snprintf(sql, sizeof(sql), "SELECT name FROM pragma_table_info('%.60s')", table);
    bool ok = sqlite3_prepare_v2(to, sql, -1, &st, NULL) == SQLITE_OK;
    snprintf(sql, sizeof(sql), "SELECT 1 FROM pragma_table_info('%.60s') WHERE name=?1 COLLATE NOCASE", table);
    while (ok && sqlite3_step(st) == SQLITE_ROW) {
        const size_t c = strlen(cols), m = strlen(marks);
        if (!ask(from, sql, text_at(st, 0), v, sizeof(v))) continue;
        ok = snprintf(cols + c, sizeof(cols) - c, "%s%s", k ? "," : "", text_at(st, 0)) < (int)(sizeof(cols) - c) &&
             snprintf(marks + m, sizeof(marks) - m, "%s?", k ? "," : "") < (int)(sizeof(marks) - m);
        k++;
    }
    sqlite3_finalize(st);
    st = NULL;
    if (!ok || !k) return ok;
    snprintf(sql, sizeof(sql), "SELECT %s FROM %.60s WHERE %.160s", cols, table, where);
    ok = sqlite3_prepare_v2(from, sql, -1, &st, NULL) == SQLITE_OK;
    snprintf(sql, sizeof(sql), "INSERT OR REPLACE INTO %.60s(%s) VALUES(%s)", table, cols, marks); /* NULL becomes the default */
    ok = ok && sqlite3_prepare_v2(to, sql, -1, &put, NULL) == SQLITE_OK;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        for (int i = 0; ok && i < k; i++) ok = sqlite3_bind_value(put, i + 1, sqlite3_column_value(st, i)) == SQLITE_OK;
        ok = ok && sqlite3_step(put) == SQLITE_DONE;
        ok = sqlite3_reset(put) == SQLITE_OK && ok;
        n++;
    }
    sqlite3_finalize(st);
    sqlite3_finalize(put);
    return ok && rc == SQLITE_DONE && count_of(to, table) == n;
}

/* What a copy may say about the program itself. All else (where the AI, the text messages, the insurers and the second
 * copy are, and what they may see) stays as this computer has it: a prepared copy would send the patients to a stranger. */
#define FROM_COPY "(k IN('rooms','lang','lock_min','code_all','ui_colors') OR k GLOB 'buddy_*' OR k GLOB 'payer:*')"

/* A clinic with our tables, triggers and views, of the version that src has, and the rows of src. Nothing else of a copy
 * comes along: it may have been made to delete all patients with the next one, by a trigger or by a rule of a table. */
static bool build(sqlite3 *to, sqlite3 *src, sqlite3 *was) {
    sqlite3_stmt *st = NULL;
    char v[40];
    int rc = SQLITE_DONE;
    bool ok = ask(src, "PRAGMA user_version", NULL, v, sizeof(v)) && run(to, SCHEMA) &&
              run(to, "PRAGMA journal_mode=DELETE;PRAGMA synchronous=FULL;PRAGMA foreign_keys=OFF;PRAGMA ignore_check_constraints=ON") &&
              sqlite3_db_config(to, SQLITE_DBCONFIG_ENABLE_TRIGGER, 0, NULL) == SQLITE_OK && run(to, "BEGIN IMMEDIATE");
    const int have = atoi(v) > 0 ? atoi(v) : 0;
    for (size_t i = 0; ok && i < sizeof(SCHEMA_CLINIC) / sizeof(SCHEMA_CLINIC[0]); i++) ok = run(to, SCHEMA_CLINIC[i]);
    for (int i = 0; ok && i < have; i++) ok = i < SCHEMA_VERSION && run(to, MIGRATE[i]);
    snprintf(v, sizeof(v), "PRAGMA user_version=%d", have);
    /* patient_flags is made anew when the clinic opens; kept answers of a model are nobody's records */
    ok = ok && run(to, v) && sqlite3_prepare_v2(to, "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' AND "
                                                "name NOT IN('settings','llm_cache','patient_flags')", -1, &st, NULL) == SQLITE_OK;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) ok = rows_in(to, src, text_at(st, 0), "1");
    sqlite3_finalize(st);
    return ok && rc == SQLITE_DONE && rows_in(to, src, "settings", FROM_COPY) &&
           (!was || rows_in(to, was, "settings", "NOT " FROM_COPY " AND k<>'folders_upto' AND k NOT GLOB 'last_talk*'")) && /* of 1.1 and before */
           run(to, "COMMIT");
}

/* Has another program this file open? Asked of SQLite's own locks, below everything that needs the key: the clinic may
 * have another one than the copy, or be damaged. */
static bool held(const char *path) {
    sqlite3 *db = NULL;
    sqlite3_file *f = NULL;
    bool is = false;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK &&
        sqlite3_file_control(db, "main", SQLITE_FCNTL_FILE_POINTER, &f) == SQLITE_OK && f && f->pMethods) {
        for (int l = SQLITE_LOCK_SHARED; !is && l <= SQLITE_LOCK_EXCLUSIVE; l += l == SQLITE_LOCK_RESERVED ? 2 : 1)
            is = (f->pMethods->xLock(f, l) & 0xFF) == SQLITE_BUSY;
        (void)f->pMethods->xUnlock(f, SQLITE_LOCK_NONE);
    }
    sqlite3_close(db);
    return is;
}

/* The new file takes the clinic's name in one step: a power cut leaves the one or the other. The one before has a second
 * name by then, and its log, if it could not be folded in, is out of the way. */
static bool swap_in(const char *fresh, const char *db_path, const char *stamp) {
    static const char *const PART[] = { "", "-wal", "-shm" };
    char was[3][1000], keep[3][1000];
    struct stat sb;
    bool had[3], ok = true;
    for (int i = 0; i < 3; i++) {
        snprintf(was[i], sizeof(was[i]), "%.900s%s", db_path, PART[i]);
        snprintf(keep[i], sizeof(keep[i]), "%.900s.before-restore-%s%s", db_path, stamp, PART[i]);
        had[i] = ok && stat(was[i], &sb) == 0;
        if (had[i] && !(i ? rename(was[i], keep[i]) == 0 : link(was[i], keep[i]) == 0 || fd_vault_copy_file(was[i], keep[i]))) ok = had[i] = false;
    }
    if (ok && rename(fresh, db_path) == 0) return true;
    for (int i = 1; i < 3; i++) if (had[i]) (void)rename(keep[i], was[i]);
    if (had[0]) (void)unlink(keep[0]);
    return false;
}

static FdStatus put_in(const char *db_path, sqlite3 *src, char *err, size_t cap);

bool fd_store_fits(sqlite3 *from, long long n[2], char *err, size_t cap) {
    char v[24];
    n[0] = count_of(from, "patients");
    n[1] = count_of(from, "appointments");
    const bool ok = ask(from, "PRAGMA user_version", NULL, v, sizeof(v)) && atoi(v) <= SCHEMA_VERSION;
    if (!ok) snprintf(err, cap, "It comes from a newer FrontDesk: update this computer first");
    return ok;
}

FdStatus fd_store_import(const char *db_path, sqlite3 *from, char *err, size_t cap) {
    long long n[2];
    if (fd_store_fits(from, n, err, cap)) return put_in(db_path, from, err, cap);
    sqlite3_close(from);
    return FD_ERR_ARG;
}

FdStatus fd_store_restore(const char *db_path, const char *from, char *err, size_t cap) {
    sqlite3 *src = NULL;
    char v[160] = "";
    struct stat sb;
    const size_t fl = strlen(from);
    err[0] = '\0';
    if (fl > 4 && strcmp(from + fl - 4, ".fdz") == 0) {
        if (!fd_vault_on() && fd_vault_sealed(db_path) && !fd_vault_ask(db_path, db_path)) { /* or it would lie here readable */
            snprintf(err, cap, "%s is encrypted, and neither password nor recovery code was given", db_path);
            return FD_ERR_ARG;
        }
        return (src = fd_vault_unpack_ask(from, err, cap)) ? fd_store_import(db_path, src, err, cap) : FD_ERR_ARG;
    }
    const bool sealed = fd_vault_sealed(from);
    if (sealed && !fd_vault_on() && !fd_vault_ask(from, db_path)) {
        snprintf(err, cap, "%s is encrypted, and neither password nor recovery code was given", from);
        return FD_ERR_ARG;
    }
    if (!sealed && !fd_vault_on() && fd_vault_sealed(db_path)) { /* an older copy: the clinic stays encrypted */
        char own[1000];
        snprintf(own, sizeof(own), "%.900s.key", db_path);
        if (stat(own, &sb) == 0 && !fd_vault_ask(db_path, db_path))
            fprintf(stderr, "Restored as it is: not encrypted\n");
    }
    if (fd_vault_sqlite(from, &src, SQLITE_OPEN_READONLY) != SQLITE_OK ||
        !ask(src, "PRAGMA quick_check(1)", NULL, v, sizeof(v)) || strcmp(v, "ok") != 0 || !real(src, "patients")) {
        snprintf(err, cap, "%s is not a usable FrontDesk database: %.100s", from, sqlite3_errmsg(src));
        sqlite3_close(src);
        return FD_ERR_ARG;
    }
    long long n[2];
    if (fd_store_fits(src, n, err, cap)) return put_in(db_path, src, err, cap);
    sqlite3_close(src);
    return FD_ERR_ARG;
}

/* Beside the clinic first, whole and closed, and only then in its place. Closes src. */
static FdStatus put_in(const char *db_path, sqlite3 *src, char *err, size_t cap) {
    sqlite3 *dst = NULL, *was = NULL;
    char stamp[32], fresh[1000], log[1010];
    /* Leaving WAL mode needs the file to itself, so this both notices another
     * program and folds the -wal in. A damaged file just fails here. */
    if (held(db_path) || (fd_vault_sqlite(db_path, &was, SQLITE_OPEN_READWRITE) == SQLITE_OK &&
                          (sqlite3_exec(was, "PRAGMA journal_mode=DELETE", NULL, NULL, NULL) & 0xFF) == SQLITE_BUSY)) {
        snprintf(err, cap, "close FrontDesk on this computer first, %s is in use", db_path);
        sqlite3_close(was);
        sqlite3_close(src);
        return FD_ERR_STORAGE;
    }
    snprintf(fresh, sizeof(fresh), "%.900s.restoring", db_path);
    snprintf(log, sizeof(log), "%s-journal", fresh);
    (void)unlink(fresh); /* from a time that was cut off */
    (void)unlink(log);
    bool ok = sqlite3_open(fresh, &dst) == SQLITE_OK;
    if (ok) private_file(fresh);
    ok = ok && run(dst, "PRAGMA temp_store=MEMORY") && (!fd_vault_on() || fd_vault_rekey(dst) == SQLITE_OK) && /* empty: it only gets the key */
         build(dst, src, real(was, "settings") ? was : NULL);
    if (!ok) snprintf(err, cap, "%s", sqlite3_errcode(dst) ? sqlite3_errmsg(dst) : "the copy cannot be read to its end");
    ok = sqlite3_close(dst) == SQLITE_OK && ok;
    sqlite3_close(was);
    sqlite3_close(src);
    fd_local_fmt(time(NULL), "%Y%m%d-%H%M%S", stamp, sizeof(stamp));
    const int key = ok ? fd_vault_key_brought(db_path) : 0;
    if (ok && (key < 0 || fd_vault_sealed(fresh) != fd_vault_on() || !swap_in(fresh, db_path, stamp))) {
        snprintf(err, cap, "cannot set %.900s aside", db_path);
        ok = false;
    }
    if (key > 0) fd_vault_key_swap(db_path, ok ? stamp : NULL);
    if (!ok) (void)unlink(fresh);
    return ok ? FD_OK : FD_ERR_STORAGE;
}

FdStatus fd_store_encrypt(FdStore *store, const char *password, char *err, size_t cap) {
    char at[1200];
    if (strlen(password) >= FD_VAULT_MIN && fd_store_daily_backup(store, true, at, sizeof(at)) != FD_OK) { /* first a copy; it becomes encrypted too */
        snprintf(err, cap, "Nothing was changed, because no copy could be made first: %.150s", at);
        return FD_ERR_STORAGE;
    }
    return fd_vault_encrypt(store->db, password, err, cap) ? FD_OK : FD_ERR_STORAGE;
}

FdStatus fd_store_decrypt(FdStore *store, char *err, size_t cap) {
    return fd_vault_decrypt(store->db, err, cap) ? FD_OK : FD_ERR_STORAGE;
}
