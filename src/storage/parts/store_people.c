/* Who may do what: PINs, the phone, waiting after wrong ones, and deleting everything.
 *
 * A part of sqlite_store.c, which includes it: not compiled by itself. */

/* ------------------------- sign-ins ----------------------------------- */

enum { PIN_ROUNDS = 100000 }; /* about 50 ms per try */

/* One change and its entry in the audit log, both or neither. */
static FdStatus change(FdStore *s, const char *action, const char *detail, const char *sql, const FdBind *b, size_t n,
                       char *err, size_t cap) {
    FdStatus st = fd_txn_begin(s);
    if (st == FD_OK) st = fd_store_exec(s, sql, b, n, NULL, err, cap);
    return fd_txn_end(s, st, "DESK", action, "%s", detail);
}

int fd_staff_count(FdStore *store) {
    char n[24];
    return ask(store->db, "SELECT count(*) FROM staff", NULL, n, sizeof(n)) ? atoi(n) : -1;
}

void fd_staff_list(FdStore *store, char *out, size_t cap) {
    out[0] = '\0';
    ask(store->db, "SELECT coalesce(group_concat(initials,' '),'') FROM (SELECT initials FROM staff ORDER BY 1)", NULL, out, cap);
}

bool fd_staff_check(FdStore *store, const char *initials, const char *pin) {
    char salt[80], want[65], got[65];
    if (!ask(store->db, "SELECT salt FROM staff WHERE initials=?1", initials, salt, sizeof(salt)) ||
        !ask(store->db, "SELECT pin_hash FROM staff WHERE initials=?1", initials, want, sizeof(want))) return false;
    fd_pbkdf2_hex(pin, salt, PIN_ROUNDS, got);
    return strcmp(want, got) == 0;
}

FdStatus fd_staff_set(FdStore *store, const char *initials, const char *pin, char *err, size_t cap) {
    size_t l = strlen(initials);
    char salt[80], hash[65];
    if (l < 2 || l > 4 || strspn(initials, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") != l) {
        snprintf(err, cap, "initials are 2 to 4 letters");
        return FD_ERR_ARG;
    }
    if (strlen(pin) < 4) {
        snprintf(err, cap, "the PIN needs at least 4 characters");
        return FD_ERR_ARG;
    }
    if (!ask(store->db, "SELECT hex(randomblob(16))", NULL, salt, sizeof(salt)) || strlen(salt) != 32) return FD_ERR_STORAGE;
    fd_pbkdf2_hex(pin, salt, PIN_ROUNDS, hash);
    /* with a new PIN the phone goes too: that is how a lost one is dealt with */
    return change(store, "STAFF_PIN_SET", initials, "INSERT INTO staff(initials,salt,pin_hash) VALUES(:i,:s,:h) ON "
                  "CONFLICT(initials) DO UPDATE SET salt=excluded.salt,phone_key='',pin_hash=excluded.pin_hash",
                  BINDS(FD_S("i", initials), FD_S("s", salt), FD_S("h", hash)), err, cap);
}

FdStatus fd_staff_remove(FdStore *store, const char *initials, char *err, size_t cap) {
    /* the last sign-in stays: without one the lock screen opens for anybody */
    return change(store, "STAFF_REMOVED", initials, "DELETE FROM staff WHERE initials=:i AND (SELECT count(*) FROM staff)>1",
                  BINDS(FD_S("i", initials)), err, cap);
}

/* ---- the second step ---- */
static const char B32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

bool fd_totp_key(FdStore *store, char out[FD_TOTP_KEY]) {
    char hex[41];
    if (!ask(store->db, "SELECT hex(randomblob(20))", NULL, hex, sizeof(hex)) || strlen(hex) != 40) return false;
    for (int i = 0; i < 32; i++) { /* 5 bits each, out of 40 digits of 4 */
        unsigned v = 0;
        for (int b = i * 5; b < i * 5 + 5; b++) {
            const char h = hex[b / 4];
            v = v << 1 | ((unsigned)(h <= '9' ? h - '0' : h - 'A' + 10) >> (3 - b % 4) & 1u);
        }
        out[i] = B32[v];
    }
    out[32] = '\0';
    return true;
}

bool fd_totp(const char *key, int64_t step, char out[7]) {
    uint8_t in[64] = { 0 }, outer[64], msg[8], h[64], inner[20];
    size_t bits = 0;
    if (strlen(key) != 32 || strspn(key, B32) != 32) return false;
    for (size_t i = 0; i < 32; i++)
        for (int b = 4; b >= 0; b--, bits++) in[bits / 8] |= (uint8_t)(((strchr(B32, key[i]) - B32) >> b & 1) << (7 - bits % 8));
    for (size_t i = 0; i < 64; i++) outer[i] = in[i] ^ 0x5C, in[i] ^= 0x36;
    for (int i = 0; i < 8; i++) msg[i] = (uint8_t)(step >> (56 - 8 * i));
    fd_hash(FD_SHA1, in, 64, msg, 8, NULL, 0, h);
    memcpy(inner, h, 20);
    fd_hash(FD_SHA1, outer, 64, inner, 20, NULL, 0, h);
    const int o = h[19] & 15;
    snprintf(out, 7, "%06u", ((uint32_t)(h[o] & 0x7F) << 24 | (uint32_t)h[o + 1] << 16 |
                              (uint32_t)h[o + 2] << 8 | h[o + 3]) % 1000000u);
    return true;
}

int64_t fd_totp_step(const char *key, const char *code, int64_t now) {
    char c[7];
    int64_t right = 0;
    for (int64_t step = now / 30 - 1; step <= now / 30 + 1; step++)
        if (fd_totp(key, step, c) && strcmp(c, code) == 0) right = step;
    return right;
}

bool fd_staff_second(FdStore *store, const char *initials) {
    char key[FD_TOTP_KEY];
    return ask(store->db, "SELECT phone_key FROM staff WHERE initials=?1", initials, key, sizeof(key)) && key[0];
}

bool fd_staff_code(FdStore *store, const char *initials, const char *code) {
    char key[FD_TOTP_KEY], last[24], err[128];
    if (!ask(store->db, "SELECT phone_key FROM staff WHERE initials=?1", initials, key, sizeof(key)) ||
        !ask(store->db, "SELECT phone_step FROM staff WHERE initials=?1", initials, last, sizeof(last))) return false;
    const int64_t step = fd_totp_step(key, code, (int64_t)time(NULL));
    /* whoever looked over a shoulder cannot use it again */
    return step > strtoll(last, NULL, 10) &&
           fd_store_exec(store, "UPDATE staff SET phone_step=:n WHERE initials=:i",
                         BINDS(FD_S("i", initials), FD_I("n", step)), NULL, err, sizeof(err)) == FD_OK;
}

FdStatus fd_staff_phone(FdStore *store, const char *initials, const char *key, const char *code,
                        char *err, size_t cap) {
    const int64_t step = key[0] ? fd_totp_step(key, code, (int64_t)time(NULL)) : 0;
    if (key[0] && !step) {
        snprintf(err, cap, "Those are not the digits: is the clock of this computer right?");
        return FD_ERR_ARG;
    }
    return change(store, key[0] ? "STAFF_PHONE_SET" : "STAFF_PHONE_REMOVED", initials,
                  "UPDATE staff SET phone_key=:k, phone_step=:n WHERE initials=:i",
                  BINDS(FD_S("i", initials), FD_S("k", key), FD_I("n", step)), err, cap);
}

/* ---- wrong PINs cost more and more time ----
 * Counted in the file, so that neither a new start nor a second program begins at nothing, and before the PIN
 * is looked at, so that ending the program in between is no way out. ponytail: it goes by the computer's clock,
 * and whoever may set that can shorten the wait. */
enum { WAIT_MAX = 320 };

/* was: what stood there, or NULL for whatever does. FD_ERR_NOT_FOUND: another program was faster. */
static FdStatus tries_put(FdStore *s, const char *was, int n, int64_t end) {
    char v[48];
    snprintf(v, sizeof(v), "%d %lld", n, (long long)end);
    const FdStatus st = fd_store_exec(s, "INSERT INTO settings VALUES(:k,:v) ON CONFLICT(k) DO UPDATE SET v=excluded.v "
                                      "WHERE :w='*' OR settings.v=:w", BINDS(FD_S("k", s->net ? "pin_tries_net" : "pin_tries"),
                                      FD_S("v", v), FD_S("w", was ? was : "*")), NULL, NULL, 0);
    s->tries = st == FD_OK || st == FD_ERR_NOT_FOUND ? 0 : n; /* the disk is full: then at least in here */
    s->tries_end = end;
    return st;
}

static int tries_get(FdStore *s, char was[48], int64_t *left) {
    const int64_t now = time(NULL);
    long long end = 0;
    int n = 0;
    if (!fd_setting_get(s, s->net ? "pin_tries_net" : "pin_tries", was, 48)) was[0] = '\0';
    if (sscanf(was, "%d %lld", &n, &end) != 2 || n < 0) n = 0, end = 0;
    if (s->tries > n) n = s->tries, end = s->tries_end;
    if (n > 1000) n = 1000;
    if (end > now + WAIT_MAX) (void)tries_put(s, was, n, end = now + WAIT_MAX); /* the clock was wrong, then or now */
    *left = end > now ? end - now : 0;
    return n;
}

int64_t fd_staff_wait(FdStore *store) {
    char was[48];
    int64_t left;
    (void)tries_get(store, was, &left);
    return left;
}

FdPin fd_staff_sign(FdStore *s, const char *initials, const char *pin, const char *digits) {
    char was[48], who[8];
    int64_t left;
    const int n = tries_get(s, was, &left);
    if (left || tries_put(s, was, n + 1, n < 2 ? 0 : time(NULL) + (5 << (n < 8 ? n - 2 : 6))) == FD_ERR_NOT_FOUND) return FD_PIN_WAIT;
    const bool right = fd_staff_check(s, initials, pin);
    if (right && (!fd_staff_second(s, initials) || fd_staff_code(s, initials, digits))) {
        (void)tries_put(s, NULL, 0, 0);
        return FD_PIN_OK;
    }
    if (right && !digits[0]) { /* they are only asked for now */
        (void)tries_put(s, NULL, n, 0);
        return FD_PIN_DIGITS;
    }
    /* only real initials reach the log: somebody may have typed their PIN there */
    const bool real = ask(s->db, "SELECT initials FROM staff WHERE initials=?1", initials, who, sizeof(who));
    (void)fd_audit_append(s, s->net ? "LAN" : "DESK", "SIGN_IN_FAILED", real ? who : "unknown initials");
    return right ? FD_PIN_DIGITS : FD_PIN_WRONG;
}

bool fd_staff_mark(FdStore *store, const char *initials, char out[65]) {
    return ask(store->db, "SELECT pin_hash FROM staff WHERE initials=?1", initials, out, 65);
}

/* ------------------------- deleting everything ------------------------ */

static int64_t seconds(void) { /* not the clock on the wall: somebody may set that */
    struct timespec t = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec;
}

/* What stands in the way whatever is typed; NULL = nothing. What cannot be looked up does, too. */
static const char *nuke_bar(FdStore *s) {
    char fresh[24];
    if (!fd_store_file(s)) return "This clinic is not in a file, so there can be no copy of it";
    if (s->depth) return "Something else is just being saved";
    if (!s->user[0] || fd_staff_count(s) < 1) return "Sign in with initials and a PIN first";
    /* else whoever finds a clinic without a PIN, open, gives themselves one and goes on */
    if (!ask(s->db, "SELECT count(*) FROM audit_log WHERE action='STAFF_PIN_SET' AND detail=?1 COLLATE NOCASE AND "
             "ts_utc>unixepoch()-86400", s->user, fresh, sizeof(fresh)) || strcmp(fresh, "0") != 0)
        return "Your PIN is less than a day old. For your safety this has to wait until tomorrow";
    return NULL;
}

void fd_nuke_disarm(FdStore *s) { memset(s->nuke, 0, sizeof(s->nuke)); }

FdStatus fd_nuke_arm(FdStore *s, char code[FD_NUKE_CODE], char *err, size_t cap) {
    const char *const why = nuke_bar(s);
    char n[24] = "";
    fd_nuke_disarm(s);
    code[0] = '\0';
    if (why || !ask(s->db, "SELECT printf('%06d',abs(random())%1000000)", NULL, n, sizeof(n)) || strlen(n) != FD_NUKE_CODE - 1) {
        snprintf(err, cap, "%s", why ? why : fd_status_str(FD_ERR_STORAGE));
        return why ? FD_ERR_ARG : FD_ERR_STORAGE;
    }
    memcpy(s->nuke, n, FD_NUKE_CODE);
    memcpy(code, n, FD_NUKE_CODE);
    s->nuke_end = seconds() + 120;
    return FD_OK;
}

/* Every table there is, those of later versions too. copy: has it as many rows in each? NULL:
 * the clinic's records are deleted. */
static bool each_table(FdStore *s, sqlite3 *copy) {
    static const char *const STAY[] = { "audit_log", "staff", "settings" };
    char sql[200], here[24], there[24];
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(s->db, "SELECT name FROM sqlite_master WHERE type='table' AND name NOT GLOB 'sqlite_*'", -1, &st, NULL);
    bool ok = rc == SQLITE_OK;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *const name = text_at(st, 0);
        bool stays = false;
        for (size_t i = 0; i < sizeof(STAY) / sizeof(STAY[0]); i++) stays = stays || strcmp(name, STAY[i]) == 0;
        sqlite3_snprintf(sizeof(sql), sql, copy ? "SELECT count(*) FROM \"%w\"" : "DELETE FROM \"%w\"", name);
        if (copy) ok = ask(s->db, sql, NULL, here, sizeof(here)) && ask(copy, sql, NULL, there, sizeof(there)) && strcmp(here, there) == 0;
        else ok = stays || run(s->db, sql);
    }
    sqlite3_finalize(st);
    return ok && rc == SQLITE_DONE;
}

/* Can the copy be read to its end, has it everything, and does the password open it later? */
static bool copy_whole(FdStore *s, const char *copy, const char *key, const char *password) {
    sqlite3 *c = NULL;
    char v[160];
    const bool ok = fd_vault_sqlite(copy, &c, SQLITE_OPEN_READONLY) == SQLITE_OK && ask(c, "PRAGMA quick_check(1)", NULL, v, sizeof(v)) &&
                    strcmp(v, "ok") == 0 && each_table(s, c) && (!fd_vault_on() || fd_vault_right(key, password));
    sqlite3_close(c);
    return ok;
}

FdStatus fd_nuke(FdStore *s, const char *code, const char *pin, const char *password, const char *digits, char *err, size_t cap) {
    const char *const db = fd_store_file(s), *const bar = nuke_bar(s);
    const bool right = s->nuke[0] && seconds() < s->nuke_end && strcmp(s->nuke, code) == 0;
    char dir[900], base[64], day[24], copy[1100], key[1200];
    int bl;
    fd_nuke_disarm(s); /* one try, whatever comes of it */
    if (bar || !right) {
        snprintf(err, cap, "%s", bar ? bar : "Those are not the digits of this window, or it was open for more than two minutes");
        return FD_ERR_ARG;
    }
    if (fd_staff_sign(s, s->user, pin, digits) != FD_PIN_OK || (fd_vault_on() && !fd_vault_right(db, password))) {
        (void)fd_audit_append(s, "DESK", "NUKE_REFUSED", "");
        snprintf(err, cap, "Wrong PIN, password or digits of the phone: nothing was deleted");
        return FD_ERR_DENIED;
    }
    /* The copy: a name of its own, which fd_store_newest never takes for an old daily one. */
    const char *const file = base_name(db, base, &bl);
    snprintf(dir, sizeof(dir), "%.*sbackups", (int)(file - db), db);
    (void)mkdir(dir, 0700);
    fd_local_fmt(time(NULL), "%Y-%m-%d-%H%M%S", day, sizeof(day));
    snprintf(copy, sizeof(copy), "%s/%sbefore-nuke-%s.db", dir, bl ? base : "", day);
    snprintf(key, sizeof(key), "%s/%.200s", dir, file); /* its key file is KEY.key */
    const uint64_t at = fd_store_stamp(s);
    FdStatus st = fd_store_backup(s, copy, err, cap);
    if (st != FD_OK) return st;
    fd_vault_copy_key(db);
    /* From here on nobody else can write. What came after the copy would be lost: then not at all. */
    fd_id_t next = 0;
    const char *why = "Nothing was deleted: the database could not be changed";
    if ((st = fd_txn_begin(s)) != FD_OK) {
        snprintf(err, cap, "%s", why);
        return st;
    }
    if (fd_store_stamp(s) != at) st = FD_ERR_STALE_VERSION, why = "Nothing was deleted: somebody else has just saved something";
    else if (!copy_whole(s, copy, key, password)) st = FD_ERR_STORAGE, why = "Nothing was deleted: the copy could not be read back";
    else if ((st = fd_patient_next_id(s, &next)) == FD_OK &&
             !(run(s->db, "PRAGMA defer_foreign_keys=ON;PRAGMA secure_delete=ON") && each_table(s, NULL) &&
               run(s->db, "DELETE FROM settings WHERE k GLOB 'last_talk*'"))) /* patients are in that, too */
        st = FD_ERR_STORAGE;
    /* the number stands there for fd_patient_next_id: the old folders keep theirs */
    st = fd_txn_end(s, st, "DESK", "NUKE", "patient %lld was the last number, all records deleted, copy: %.150s", (long long)next - 1,
                    strrchr(copy, '/') + 1);
    snprintf(err, cap, "%s", st == FD_OK ? copy : why);
    /* Old pages out of the file and its log. Another program may be reading: then later, they are zeros anyway. */
    if (st == FD_OK) (void)run(s->db, "VACUUM");
    if (st == FD_OK) (void)run(s->db, "PRAGMA wal_checkpoint(TRUNCATE)");
    (void)run(s->db, "PRAGMA secure_delete=OFF");
    return st;
}

/* ---- text messages: who has agreed ---- */
bool fd_text_ok(FdStore *store, fd_id_t patient) {
    char id[24], v[8];
    snprintf(id, sizeof(id), "%lld", (long long)patient);
    return ask(store->db, "SELECT text_ok FROM patients WHERE patient_id=CAST(?1 AS INTEGER)", id, v, sizeof(v)) && v[0] == '1';
}

FdStatus fd_text_ok_set(FdStore *store, fd_id_t patient, bool ok) {
    char det[48];
    snprintf(det, sizeof(det), "patient=%lld", (long long)patient);
    return change(store, ok ? "TEXTS_AGREED" : "TEXTS_REFUSED", det, "UPDATE patients SET text_ok=:v WHERE patient_id=:p",
                  BINDS(FD_I("p", patient), FD_I("v", ok)), NULL, 0);
}
