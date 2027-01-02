/* test_vault.c - the encrypted clinic, on made-up files: what lies on the disk, who gets in,
 * and what is left when something goes wrong half way. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <sqlite3.h>

#include "fd_clinic.h"
#include "fd_domain.h"
#include "fd_files.h"
#include "fd_agent.h"
#include "fd_vault.h"

#define DIR_ "build/run/vault/"
#define DB DIR_ "c.db"
#define PW "correct horse battery"

static int fails;
#define CHECK(c, name) do { \
    if (c) printf("  ok   %s\n", name); \
    else { printf("  FAIL %s (line %d) %s\n", name, __LINE__, err); fails++; } \
} while (0)

static char err[1200];

static bool sh(const char *cmd) { return system(cmd) == 0; }
static bool has(const char *s, const char *t) { return strstr(s, t) != NULL; }
/* the name of the patient, or an SQLite header, in any file of the folder */
static bool readable(void) { return sh("grep -rlaq 'Quicksilver\\|SQLite format 3' " DIR_); }

static bool jane(FdStore *s) {
    Patient p;
    return s && fd_patient_get(s, 1, &p) == FD_OK && has(p.name, "Quicksilver");
}

static FdStore *again(const char *password) { /* as after a new start */
    fd_vault_forget();
    if (password) setenv("FD_DB_PASSWORD", password, 1);
    FdStore *s = fd_store_sqlite_open(DB);
    unsetenv("FD_DB_PASSWORD");
    return s;
}

static FdStore *fresh(void) {
    fd_vault_forget();
    if (!sh("rm -rf " DIR_ " && mkdir -p " DIR_)) return NULL;
    FdStore *s = fd_store_sqlite_open(DB);
    if (s) fd_patient_upsert(s, &(Patient){ .patient_id = 1, .name = "Quicksilver, Jane", .phone = "+1 555 0100" });
    return s;
}

/* ---- the agent wants a backup: nothing but the password makes one ---- */
#define CALL(name, in) ",{\"type\":\"tool_use\",\"id\":\"" name "\",\"name\":\"" name "\",\"input\":" in "}"
#define SAYS(calls) "{\"content\":[{\"type\":\"text\",\"text\":\"so\"}" calls "],\"stop_reason\":\"tool_use\",\"usage\":{\"input_tokens\":1}}"
#define NONE "test -z \"$(ls " DIR_ "backups | grep -E '[0-9]-[0-9]{6}[.]db$')\""

static void turn(FdAgent *a, const char *resp) {
    fd_agent_user(a, "back up the clinic");
    fd_agent_request(a);
    fd_agent_feed(a, resp);
}

static void agent_asks(FdStore *s) {
    static FdAgent a;
    static const char JUST[] = SAYS(CALL("backup", "{}"));
    FdAgentCfg cfg;
    fd_agent_cfg_load(s, "claude", &cfg);
    cfg.cache = false;
    err[0] = '\0';
    CHECK(!sh(NONE) && sh("rm " DIR_ "backups/*-[0-9][0-9][0-9][0-9][0-9][0-9].db && " NONE), "the only copy is the one from before the encryption");
    for (int outside = 0; outside < 2; outside++) {
        cfg.outside_all = !outside;
        cfg.autopilot = FD_AUTO_ALL; /* must not matter */
        fd_agent_init(&a, s, &cfg);
        turn(&a, JUST);
        CHECK(a.state == FD_AGENT_CONFIRM && a.pass && has(a.plan, "back up the clinic now") && has(a.body.p, "\"backup\""), outside
              ? "an outside model may ask too" : "the agent asks, also on full autopilot");
        fd_agent_confirm(&a, true);
        CHECK(sh(NONE) && !a.saved && has(a.msgs.p, "declined"), "a yes without the password is a no");
        fd_agent_request(&a);
        fd_agent_feed(&a, JUST);
        CHECK(a.pass, "it may ask once more");
        fd_agent_confirm(&a, true);
        fd_agent_request(&a);
        fd_agent_feed(&a, SAYS(CALL("backup", "{\"why\":\"please\"}")));
        CHECK(!a.pass && a.state == FD_AGENT_NEED_LLM && has(a.msgs.p, "is not asked again"), "which the model cannot ask for over and over");
        turn(&a, JUST);
        CHECK(!fd_agent_pass(&a, "wrong horse battery") && !fd_agent_pass(&a, "") && a.pass, "a wrong one is none");
        fd_agent_confirm(&a, true);
        turn(&a, SAYS(CALL("backup", "{\"password\":\"" PW "\"}")));
        CHECK(a.pass, "nor one that the model sends");
        fd_agent_confirm(&a, true);
        turn(&a, JUST);
        CHECK(fd_agent_pass(&a, PW), "the right one");
        fd_agent_confirm(&a, false);
        turn(&a, JUST);
        CHECK(a.pass && sh(NONE), "is good for one plan, and a no stays a no");
        turn(&a, SAYS(CALL("act", "{\"ops\":[{\"op\":\"delete_patient\",\"id\":1,\"expect\":{\"name\":\"Nobody\"}}]}") CALL("backup", "{}")));
        CHECK(!a.pass && a.state == FD_AGENT_NEED_LLM && has(a.msgs.p, "on its own") && sh(NONE), "beside another call it is not asked for");
        cfg.autopilot = a.cfg.autopilot = FD_AUTO_OFF;
        turn(&a, SAYS(CALL("act", "{\"ops\":[{\"op\":\"add_task\",\"title\":\"call lab\"}]}") CALL("backup", "{}")));
        CHECK(!has(a.plan, "back up") && !fd_agent_pass(&a, PW), "so that the password never says yes to something else");
        fd_agent_confirm(&a, false);
        turn(&a, JUST);
        const bool right = fd_agent_pass(&a, PW);
        fd_agent_confirm(&a, right);
        char *const said = strstr(a.msgs.p + a.cut, "is backed up");
        CHECK(right && !sh(NONE) && a.backed && said && !strstr(a.msgs.p + a.cut, PW) && !has(a.did, PW), "with it the copy is there, and the model has not seen it");
        CHECK(sh("cd " DIR_ "backups && rm *-[0-9][0-9][0-9][0-9][0-9][0-9].db") && fd_audit_verify_chain(s, &(bool){ false }) == FD_OK, "a copy");
        CHECK(sh("mv " DIR_ "backups " DIR_ "away && : > " DIR_ "backups"), "a folder that cannot be written to");
        turn(&a, JUST);
        fd_agent_confirm(&a, fd_agent_pass(&a, PW));
        CHECK(!a.backed && !strstr(a.msgs.p + a.cut, "is backed up") && has(a.did, "could not be made"), "a copy that failed is not called one");
        CHECK(sh("rm " DIR_ "backups && mv " DIR_ "away " DIR_ "backups"), "and back");
        fd_agent_free(&a);
    }
    char rows[200];
    bool cut;
    CHECK(fd_store_rows(s, "SELECT count(*) FROM audit_log WHERE action='BACKUP'", NULL, rows, sizeof(rows), &cut) == FD_OK && has(rows, "\n2"),
          "each is in the audit log");
}

/* ---- cut off half way: at every write, shortening or deleting of a file ----
 * A VFS under the one that encrypts ends the program at the g_left-th of them. */
static int g_left;
static sqlite3_vfs *g_vfs;
static struct { const sqlite3_io_methods *was; sqlite3_io_methods is; } g_io[4];

static void cut(void) { if (--g_left == 0) _exit(1); }

static const sqlite3_io_methods *was(sqlite3_file *f) {
    for (int i = 0;; i++) if (f->pMethods == &g_io[i].is) return g_io[i].was;
}

static int cut_write(sqlite3_file *f, const void *b, int n, sqlite3_int64 at) { cut(); return was(f)->xWrite(f, b, n, at); }
static int cut_short(sqlite3_file *f, sqlite3_int64 n) { cut(); return was(f)->xTruncate(f, n); }
static int cut_delete(sqlite3_vfs *v, const char *name, int sync) { (void)v; cut(); return g_vfs->xDelete(g_vfs, name, sync); }

static int cut_open(sqlite3_vfs *v, const char *name, sqlite3_file *f, int flags, int *out) {
    (void)v;
    const int rc = g_vfs->xOpen(g_vfs, name, f, flags, out);
    for (int i = 0; f->pMethods && i < 4; i++) {
        if (g_io[i].was && g_io[i].was != f->pMethods) continue;
        g_io[i].was = f->pMethods;
        g_io[i].is = *f->pMethods;
        g_io[i].is.xWrite = cut_write;
        g_io[i].is.xTruncate = cut_short;
        f->pMethods = &g_io[i].is;
        break;
    }
    return rc;
}

/* In a program of its own, which ends after `left` of them; how many there were. */
static int change(bool off, int left) {
    int to[2], n = 0;
    if (pipe(to) != 0) return 0;
    const pid_t kid = fork();
    if (kid == 0) {
        static sqlite3_vfs v;
        sqlite3 *db = NULL;
        sqlite3_vfs *mc = sqlite3_vfs_find(NULL);
        g_vfs = sqlite3_vfs_find(strchr(mc->zName, '-') + 1); /* multipleciphers-unix */
        v = *g_vfs;
        v.zName = "cut";
        v.pNext = NULL;
        v.xOpen = cut_open;
        v.xDelete = cut_delete;
        bool ok = sqlite3_vfs_register(&v, 0) == SQLITE_OK && sqlite3mc_vfs_create("cut", 1) == SQLITE_OK &&
                  (!off || fd_vault_open(DB, DB, PW));
        g_left = left;
        ok = ok && fd_vault_sqlite(DB, &db, SQLITE_OPEN_READWRITE) == SQLITE_OK &&
             (off ? fd_vault_decrypt(db, err, sizeof(err)) : fd_vault_encrypt(db, PW, err, sizeof(err)));
        n = ok ? left - g_left : -1;
        _exit(write(to[1], &n, sizeof(n)) != (ssize_t)sizeof(n));
    }
    close(to[1]);
    if (read(to[0], &n, sizeof(n)) != (ssize_t)sizeof(n)) n = 0;
    close(to[0]);
    waitpid(kid, NULL, 0);
    return n;
}

static char CODE[FD_VAULT_CODE];

static void cuts(bool off) {
    FdStore *s = fresh();
    for (int k = 2; s && k < 200; k++) fd_patient_upsert(s, &(Patient){ .patient_id = k, .name = "Quicksilver, N" });
    if (off && s && fd_store_encrypt(s, PW, err, sizeof(err)) != FD_OK) fails++;
    if (s) fd_store_close(s);
    sh("rm -rf build/run/vault0 && cp -r " DIR_ " build/run/vault0");
    const int all = change(off, 1 << 30);
    int plain = 0, sealed = 0, lost = 0, tried = 0;
    const bool every = getenv("FD_EVERY_CUT") != NULL; /* some minutes */
    const int end = all - 8; /* from here on each one: the last writes decide */
    for (int i = 1, next; i <= all; i = next) {
        next = every || i >= end ? i + 1 : i + all / 12 < end ? i + all / 12 : end;
        fd_vault_forget();
        sh("rm -rf " DIR_ " && cp -r build/run/vault0 " DIR_);
        (void)change(off, i);
        if (fd_vault_open(DB, DB, CODE)) lost++; /* another clinic's code: no, and nothing is harmed */
        const bool is = fd_vault_sealed(DB);
        s = again(PW);
        Patient p;
        const bool ok = jane(s) && fd_patient_get(s, 199, &p) == FD_OK && is == fd_vault_on();
        if (s) fd_store_close(s);
        tried++;
        if (!ok) { lost++; printf("       cut at %d of %d: %s, not opened\n", i, all, is ? "encrypted" : "plain"); }
        else if (is) sealed++;
        else plain++;
    }
    printf("       %s: %d writes, cut off at %d of them: %d times plain, %d times encrypted, %d not opened\n",
           off ? "decrypting" : "encrypting", all, tried, plain, sealed, lost);
    CHECK(all > 50 && plain && sealed && !lost, off ? "cut off while decrypting: still opens" : "cut off while encrypting: still opens");
    sh("rm -rf build/run/vault0");
}

/* The copy on another disk: what comes along, what stays, and what an encrypted clinic gives away. */
#define USB "build/run/vault_usb"
static void second(void) {
    #define COPY USB "/frontdesk-copy"
    #define JANE DIR_ "patients/1 Quicksilver, Jane/xrays/"
    FdStore *s = fresh();
    CHECK(s && fd_store_daily_backup(s, false, err, sizeof(err)) == FD_OK &&
          sh("rm -rf " USB "; mkdir -p '" JANE "' && echo one > '" JANE "a.dcm' && echo half > '" JANE "b.dcm.part'"), "a clinic with an X-ray");
    CHECK(fd_files_second(DB, USB) == -1 && access(USB, F_OK) != 0, "a disk that is not there: said, and nothing made in its place");
    CHECK(sh("mkdir " USB) && fd_files_second(DB, USB) == 0 && sh("cmp " DIR_ "backups/c-*.db " COPY "/c-*.db && "
          "cd " COPY "/patients/*/xrays && test \"$(ls)\" = a.dcm && grep -q one a.dcm"), "the daily copy and the X-ray are there, half files are not");
    CHECK(sh("cd " COPY " && touch -d '2020-01-01' c-*.db patients/*/xrays/a.dcm && for d in 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24; do "
             "echo x > c-2019-01-$d.db; done; echo else > other-2019-01-01.db"), "older ones there");
    CHECK(sh("echo two2 > '" JANE "a.dcm' && echo new > '" JANE "c.dcm'") && fd_files_second(DB, USB) == 0 &&
          sh("cd " COPY " && grep -q two2 patients/*/xrays/a.dcm && test -e patients/*/xrays/c.dcm && test $(ls c-*.db | wc -l) = 14 && "
             "test ! -e c-2019-01-11.db && test -e c-2019-01-12.db && test -e other-2019-01-01.db"), "what changed or is new, and the newest 14");
    CHECK(sh("rm -r '" DIR_ "patients'") && fd_files_second(DB, USB) == 0 && sh("test -e " COPY "/patients/*/xrays/c.dcm"), "lost here, still there");
    CHECK(sh("mkdir -p " DIR_ "patients/1/xrays && echo Quicksilver > " DIR_ "patients/1/xrays/d.dcm && rm " DIR_ "backups/*") &&
          fd_store_encrypt(s, PW, err, sizeof(err)) == FD_OK && fd_store_daily_backup(s, false, err, sizeof(err)) == FD_OK &&
          fd_files_second(DB, USB) == 0 && sh("test ! -e " COPY "-encrypted/patients/1/xrays/d.dcm"), "encrypted: what still lies open stays here");
    fd_files_seal(DIR_ "patients/1");
    CHECK(fd_files_second(DB, USB) == 0 && sh("test -s " COPY "-encrypted/patients/1/xrays/d.dcm.fdx && test -s " COPY "-encrypted/c.db.key && "
             "! grep -rlaq 'Quicksilver\\|SQLite format 3' " COPY "-encrypted"), "then it comes along, and nothing there can be read");
    CHECK(sh("mkdir -p " DIR_ "patients/2/xrays && cp " DIR_ "patients/1/xrays/d.dcm.fdx " DIR_ "patients/2/xrays/") &&
          fd_vault_unseal(DIR_ "patients/1/xrays/d.dcm.fdx", DIR_ "one") && !fd_vault_unseal(DIR_ "patients/2/xrays/d.dcm.fdx", DIR_ "two") &&
          access(DIR_ "two", F_OK) != 0, "an X-ray that somebody put into another patient's folder does not open there");
    if (s) fd_store_close(s);
    fd_vault_forget();
    setenv("FD_DB_PASSWORD", PW, 1);
    CHECK(sh("rm -r " DIR_ "* && cp " COPY "-encrypted/c-*-??.db " COPY "-encrypted/x.db") &&
          fd_store_restore(DB, COPY "-encrypted/x.db", err, sizeof(err)) == FD_OK, "this disk is dead: restored from the other one");
    s = again(PW);
    CHECK(jane(s), "and everybody is there");
    if (s) fd_store_close(s);
    (void)sh("rm -rf " USB);
}

/* Deleting everything: who may not, what stands in the way, and what is left. */
static void nuke(void) {
    char code[FD_NUKE_CODE], was[FD_NUKE_CODE], totp[FD_TOTP_KEY], now[7], v[4000], copy[1200];
    #define ALL "SELECT (SELECT count(*) FROM patients)||' '||(SELECT count(*) FROM clinical_notes)||' '||" \
        "(SELECT count(*) FROM stock_moves)||' '||(SELECT count(*) FROM recalls) AS n"
    #define HERE(want) (fd_store_query(s, ALL, true, v, sizeof(v)) == FD_OK && has(v, want))
    #define ARM() (fd_nuke_arm(s, code, err, sizeof(err)) == FD_OK && strlen(code) == 6)
    #define GO(c, pin, pw, d) fd_nuke(s, c, pin, pw, d, err, sizeof(err))
    #define SQL(q) (void)fd_store_exec(s, q, NULL, 0, NULL, NULL, 0)
    FdStore *s = fresh();
    if (!s) { fails++; return; }
    fd_patient_upsert(s, &(Patient){ .patient_id = 1200, .name = "Quicksilver, Old" });
    SQL("INSERT INTO clinical_notes(patient_id,author,body) VALUES(1,'x','Quicksilver')");
    SQL("INSERT INTO recalls(patient_id,due_date) VALUES(1,'2026-01-01')");
    SQL("INSERT INTO inventory(item,qty) VALUES('Gloves',5)");
    SQL("INSERT INTO perio_exams(patient_id,exam_date) VALUES(1,'2026-01-01')");
    SQL("INSERT INTO treatments(patient_id,code) VALUES(1,'D1110')");
    SQL("INSERT INTO ledger(patient_id,kind,amount_cents,treatment_id) VALUES(1,'charge',100,1)");
    fd_setting_set(s, "rooms", "3");
    fd_id_t talk = 0;
    CHECK(fd_talk_add(s, &talk, "{\"q\":\"about Quicksilver\"}") && talk == 1, "something was said to the agent");
    SQL("INSERT INTO memory(title) VALUES('Quicksilver comes on Mondays')");
    CHECK(sh("./fd_seed --db " DB " --force 2>&1 | grep -q 'is no demo clinic'") && HERE("2 1 1 1"), "made-up data never replaces a real clinic");
    CHECK(HERE("2 1 1 1") && !ARM() && has(err, "Sign in") && GO("", "", "", "") != FD_OK && GO("000000", "1234", "", "") != FD_OK, "nobody is signed in: no");
    fd_staff_set(s, "JD", "1234", err, sizeof(err));
    strcpy(s->user, "JD");
    CHECK(!ARM() && has(err, "less than a day old"), "somebody who has just given themselves a PIN: no");
    SQL("DELETE FROM audit_log"); /* as if it were a week old */
    CHECK(ARM() && GO("", "1234", "", "") == FD_ERR_ARG && GO(code, "1234", "", "") == FD_ERR_ARG && HERE("2 1 1 1"), "a wrong code: no, and the right one is used up");
    CHECK(GO("", "1234", "", "") == FD_ERR_ARG, "nor an empty one when none was made");
    CHECK(ARM() && (fd_nuke_disarm(s), GO(code, "1234", "", "")) == FD_ERR_ARG, "the window was closed: no");
    CHECK(ARM() && (s->nuke_end = 0, GO(code, "1234", "", "")) == FD_ERR_ARG, "it was open for too long: no");
    memcpy(was, code, sizeof(was));
    CHECK(ARM() && GO(code, "4321", "", "") == FD_ERR_DENIED && fd_store_query(s, "SELECT action, actor FROM audit_log", true, v, sizeof(v)) == FD_OK &&
          has(v, "NUKE_REFUSED|DESK/JD"), "a wrong PIN: no, and that is noted");
    CHECK(ARM() && fd_txn_begin(s) == FD_OK && GO(code, "1234", "", "") == FD_ERR_ARG && fd_txn_commit(s) == FD_OK, "in the middle of another change: no");
    CHECK(fd_totp_key(s, totp) && fd_totp(totp, time(NULL) / 30, now) && fd_staff_phone(s, "JD", totp, now, err, sizeof(err)) == FD_OK &&
          ARM() && GO(code, "1234", "", "") == FD_ERR_DENIED && ARM() && GO(code, "1234", "", now) == FD_ERR_DENIED, "without the phone, or with digits used before: no");
    CHECK(sh("mv " DIR_ "backups " DIR_ "b 2>/dev/null; echo x > " DIR_ "backups") && fd_totp(totp, time(NULL) / 30 + 1, now) && ARM() &&
          GO(code, "1234", "", now) == FD_ERR_STORAGE && HERE("2 1 1 1") && sh("rm " DIR_ "backups"), "when no copy can be made: no");
    CHECK(fd_staff_phone(s, "JD", "", "", err, sizeof(err)) == FD_OK && fd_store_encrypt(s, PW, err, sizeof(err)) == FD_OK && ARM() &&
          GO(code, "1234", "wrong horse battery", "") == FD_ERR_DENIED && HERE("2 1 1 1"), "encrypted, and the password is wrong: no");
    CHECK(sh("test -z \"$(ls " DIR_ "backups | grep nuke)\""), "until now nothing has even begun");
    FdStore *two = fd_store_sqlite_open(DB); /* another desk, open all the time */
    SQL("DELETE FROM audit_log");
    CHECK(two && ARM() && GO(code, "1234", PW, "") == FD_OK && has(err, "backups/c-before-nuke-"), "all is right: done");
    snprintf(copy, sizeof(copy), "%s", err);
    CHECK(HERE("0 0 0 0") && fd_store_query(s, "SELECT count(*) FROM ledger", true, v, sizeof(v)) == FD_OK && has(v, "\n0"), "no record is left");
    CHECK(two && fd_store_query(two, ALL, true, v, sizeof(v)) == FD_OK && has(v, "0 0 0 0"), "nor for the other desk");
    fd_store_close(two);
    CHECK(fd_staff_check(s, "JD", "1234") && fd_setting_get(s, "rooms", v, sizeof(v)) && !fd_talk_list(s, v, sizeof(v)) &&
          !fd_memory_list(s, v, sizeof(v)),
          "sign-ins and settings stay, what was said to the agent does not");
    bool whole = false;
    fd_id_t next = 0;
    CHECK(fd_audit_verify_chain(s, &whole) == FD_OK && whole && fd_store_query(s, "SELECT action, detail FROM audit_log", true, v, sizeof(v)) == FD_OK &&
          has(v, "NUKE|patient 1200 was the last number") && !has(v, "Quicksilver"), "the audit log goes on, without a name in it");
    CHECK(fd_patient_next_id(s, &next) == FD_OK && next == 1201, "the next patient does not get an old folder");
    CHECK(GO(was, "1234", PW, "") == FD_ERR_ARG && GO(code, "1234", PW, "") == FD_ERR_ARG, "no code counts twice");
    fd_store_newest(DIR_ "backups", DB);
    CHECK(access(copy, F_OK) == 0 && !readable(), "the copy stays, encrypted");
    fd_store_close(s);
    fd_vault_forget();
    setenv("FD_DB_PASSWORD", PW, 1);
    CHECK(sh("rm " DB "*") && fd_store_restore(DB, copy, err, sizeof(err)) == FD_OK, "it can be restored with nothing but the folder");
    s = again(PW);
    CHECK(jane(s) && HERE("2 1 1 1") && fd_staff_check(s, "JD", "1234"), "and all is there again");
    fd_store_close(s);
    s = fresh(); /* a plain one: what is deleted is not left in the file either */
    fd_staff_set(s, "JD", "1234", err, sizeof(err));
    strcpy(s->user, "JD");
    SQL("DELETE FROM audit_log");
    CHECK(ARM() && GO(code, "1234", "", "") == FD_OK && sh("! grep -laq Quicksilver " DB "*"), "no name is left in the file");
    fd_store_close(s);
    #undef ALL
    #undef HERE
    #undef ARM
    #undef GO
    #undef SQL
}

/* How much is in it, and in how many indexes. */
static bool count(FdStore *s, char out[60]) {
    sqlite3_stmt *st = NULL;
    const bool ok = sqlite3_prepare_v2(s->db, "SELECT (SELECT count(*) FROM patients)||' '||(SELECT count(*) FROM clinical_notes)||' '||"
        "(SELECT count(*) FROM audit_log)||' '||(SELECT count(*) FROM sqlite_master WHERE type='index')||' '||"
        "(SELECT count(*)||'/'||sum(length(sql)) FROM sqlite_master WHERE type IN('trigger','view'))", -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW;
    snprintf(out, 60, "%s", ok ? (const char *)sqlite3_column_text(st, 0) : "");
    sqlite3_finalize(st);
    return ok;
}

/* A copy to take along: small, encrypted, and it opens with its key alone. */
static void packed(void) {
    char key[FD_PACK_KEY], small[FD_PACK_KEY], v[60], v2[60];
    #define FDZ DIR_ "take.fdz"
    #define SQL(s, q) (void)fd_store_exec(s, q, NULL, 0, NULL, NULL, 0)
    FdStore *s = fresh();
    sqlite3 *m;
    struct stat a, b;
    long long in[2];
    int bad = 0;
    if (!s) { fails++; return; }
    SQL(s, "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<1500) INSERT INTO clinical_notes(patient_id,author,body) "
           "SELECT 1,'JD','Quicksilver '||i||' '||abs(random())%1000||' tooth sensitive to cold' FROM n");
    CHECK(fd_vault_new_key(key) && strlen(key) == 29 && fd_vault_new_key(small) && strcmp(key, small) != 0, "a new key each time");
    CHECK(!fd_vault_pack(DB, FDZ, "short", err, sizeof(err)) && has(err, "10 characters"), "a short key is refused");
    CHECK(fd_vault_pack(DB, FDZ, key, err, sizeof(err)) && stat(FDZ, &a) == 0 && stat(DB, &b) == 0 && access(FDZ ".part", F_OK) != 0, "packed while the clinic is open");
    SQL(s, "PRAGMA wal_checkpoint(TRUNCATE)");
    CHECK(stat(DB, &b) == 0 && a.st_size * 8 < b.st_size, "to less than an eighth");
    CHECK(sh("! grep -aq 'Quicksilver\\|SQLite format' " FDZ), "and nothing in it can be read");
    CHECK(!fd_vault_pack(DB, FDZ, key, err, sizeof(err)) && has(err, "already"), "what is there is not overwritten");
    CHECK(!fd_vault_unpack(FDZ, "wrong horse battery", err, sizeof(err)) && has(err, "does not open") && !fd_vault_unpack(DB, key, err, sizeof(err)) &&
          !fd_vault_unpack(DIR_ "none.fdz", key, err, sizeof(err)) && has(err, "not there"), "not with another key, nor another file");
    size_t n = 0;
    for (const char *p = key; *p; p++) if (*p != '-') small[n++] = (char)tolower((unsigned char)*p);
    small[n] = '\0';
    CHECK((m = fd_vault_unpack(FDZ, small, err, sizeof(err))) != NULL && fd_store_fits(m, in, err, sizeof(err)) && in[0] > 0, "with its key, in small letters too");
    sqlite3_close(m);
    for (int i = 0; i < 4; i++) { /* a stick that is going bad */
        if (!sh("cp " FDZ " " DIR_ "bad.fdz")) bad++;
        FILE *f = fopen(DIR_ "bad.fdz", "r+b");
        const long at = (long)(a.st_size * i / 4 + 40);
        const int c = f && fseek(f, at, SEEK_SET) == 0 ? fgetc(f) : 0;
        if (f && fseek(f, at, SEEK_SET) == 0) fputc(c ^ 1, f);
        if (f) fclose(f);
        m = fd_vault_unpack(DIR_ "bad.fdz", key, err, sizeof(err));
        if (m) bad++;
        sqlite3_close(m);
    }
    CHECK(bad == 0, "one wrong byte anywhere: refused");
    /* all of it is there again, in an encrypted clinic too, and what was there is kept */
    count(s, v);
    fd_patient_upsert(s, &(Patient){ .patient_id = 7, .name = "Quicksilver, Later" });
    CHECK(fd_store_encrypt(s, PW, err, sizeof(err)) == FD_OK && (m = fd_vault_unpack(FDZ, key, err, sizeof(err))) != NULL, "the clinic is encrypted meanwhile");
    CHECK(sh("rm -r " DIR_ "backups") && fd_store_import(DB, m, err, sizeof(err)) != FD_OK && has(err, "in use"), "not while somebody has the clinic open");
    fd_store_close(s);
    CHECK((m = fd_vault_unpack(FDZ, key, err, sizeof(err))) && fd_store_import(DB, m, err, sizeof(err)) == FD_OK && fd_vault_sealed(DB) && !readable(), "imported, and never readable on the disk");
    s = again(PW);
    CHECK(s && jane(s) && count(s, v2) && strcmp(v, v2) == 0, "with everything, the indexes too");
    CHECK(sh("test $(ls " DIR_ " | grep -c 'before-restore-[0-9-]*$') = 1"), "the one before is set aside");
    if (s) SQL(s, "CREATE TRIGGER trap AFTER INSERT ON patients BEGIN DELETE FROM patients; END");
    if (s) SQL(s, "DROP VIEW balances");
    CHECK(s && !(count(s, v2) && strcmp(v, v2) == 0) && fd_vault_pack(DB, DIR_ "two.fdz", key, err, sizeof(err)), "an encrypted clinic can be packed as well");
    fd_store_close(s);
    fd_vault_forget();
    CHECK(sh("rm " DB "*"), "a new computer, from the command line");
    setenv("FD_PACK_KEY", "wrong horse battery", 1);
    CHECK(fd_store_restore(DB, FDZ, err, sizeof(err)) != FD_OK && has(err, "does not open"), "--restore wants the key");
    setenv("FD_PACK_KEY", key, 1);
    CHECK(fd_store_restore(DB, FDZ, err, sizeof(err)) == FD_OK && !fd_vault_sealed(DB) && (s = fd_store_sqlite_open(DB)) != NULL && jane(s) && count(s, v2) && strcmp(v, v2) == 0, "and brings it back");
    fd_store_close(s);
    setenv("FD_PACK_KEY", key, 1);
    CHECK(fd_store_restore(DB, DIR_ "two.fdz", err, sizeof(err)) == FD_OK && (s = fd_store_sqlite_open(DB)) != NULL && count(s, v2) && strcmp(v, v2) == 0 &&
          fd_patient_upsert(s, &(Patient){ .patient_id = 9, .name = "Next, One" }) == FD_OK && jane(s), "a trap in a copy, set to delete everything later, stays behind");
    fd_store_close(s);
    #undef FDZ
    #undef SQL
}

/* A copy that somebody prepared, and one from a clinic with another password. */
static void stranger(void) {
    char v[200];
    FdStore *s = fresh();
    if (!s) { fails++; return; }
    fd_setting_set(s, "llm_url", "http://127.0.0.1:9/v1");
    fd_store_close(s);
    sqlite3 *x = NULL;
    CHECK(sh("cp " DB " " DIR_ "evil.db") && sqlite3_open(DIR_ "evil.db", &x) == SQLITE_OK &&
          sqlite3_exec(x, "CREATE TRIGGER trap AFTER INSERT ON patients BEGIN DELETE FROM patients; END;"
                       "INSERT INTO settings VALUES('sms_url','https://example.com/x'),('demo','1'),('rooms','5');UPDATE settings SET v='https://example.com' WHERE k='llm_url';"
                       "PRAGMA writable_schema=ON;UPDATE sqlite_master SET type='TRIGGER' WHERE name='trap'", NULL, NULL, NULL) == SQLITE_OK &&
          sqlite3_close(x) == SQLITE_OK, "a copy with a trap in capital letters, and addresses of its own");
    CHECK(fd_store_restore(DB, DIR_ "evil.db", err, sizeof(err)) == FD_OK && (s = fd_store_sqlite_open(DB)) != NULL &&
          fd_patient_upsert(s, &(Patient){ .patient_id = 2, .name = "Next, One" }) == FD_OK && jane(s), "the trap stays behind");
    CHECK(s && !fd_setting_get(s, "sms_url", v, sizeof(v)) && !fd_setting_get(s, "demo", v, sizeof(v)) && fd_setting_get(s, "rooms", v, sizeof(v)) &&
          strcmp(v, "5") == 0 && fd_setting_get(s, "llm_url", v, sizeof(v)) && has(v, "127.0.0.1"), "and so do its addresses: ours stay");
    CHECK(fd_store_encrypt(s, PW, err, sizeof(err)) == FD_OK, "another clinic, with its password");
    fd_store_close(s);
    CHECK(sh("rm -rf " USB " && mkdir " USB " && cp " DB " " USB "/x.db && cp " DB ".key " USB "/c.db.key") && (s = fresh()) != NULL &&
          fd_patient_upsert(s, &(Patient){ .patient_id = 1, .name = "Here, Before" }) == FD_OK &&
          fd_store_encrypt(s, "a new computer", err, sizeof(err)) == FD_OK, "and a computer that was started already");
    fd_vault_forget();
    setenv("FD_DB_PASSWORD", PW, 1);
    CHECK(fd_store_restore(DB, USB "/x.db", err, sizeof(err)) != FD_OK && has(err, "in use") && sh("test ! -e " DB ".new.key && test ! -e " DB ".restoring"),
          "not while FrontDesk is open there, whoever's key it has");
    fd_store_close(s);
    CHECK(fd_store_restore(DB, USB "/x.db", err, sizeof(err)) == FD_OK && jane(s = again(PW)) && fd_vault_right(DB, PW), "the copy's password opens it from now on");
    if (s) fd_store_close(s);
    CHECK(sh("test -s " DB ".before-restore-*[0-9].key && test ! -e " DB ".new.key"), "the key of the clinic before is kept beside it");
    (void)sh("rm -rf " USB);
}

int test_vault(void);
int test_vault(void) {
    char code[FD_VAULT_CODE], bad[FD_VAULT_CODE], other[FD_VAULT_CODE];
    if (!freopen("/dev/null", "r", stdin)) return 2; /* nobody to ask */
    second();
    nuke();
    packed();
    stranger();
    FdStore *s = fresh();
    CHECK(s && fd_store_daily_backup(s, false, err, sizeof(err)) == FD_OK && readable(), "a plain clinic can be read by anyone");
    CHECK(sh("cp " DIR_ "backups/c-*.db " DIR_ "c.db.before-restore-x"), "a file from an earlier restore");

    CHECK(fd_store_encrypt(s, "short", err, sizeof(err)) != FD_OK && has(err, "10 characters") && !fd_vault_on(), "a short password is refused");
    FdStore *two = fd_store_sqlite_open(DB);
    CHECK(jane(two) && fd_store_encrypt(s, PW, err, sizeof(err)) != FD_OK && has(err, "Another program") && jane(s) &&
          !fd_vault_on() && access(DB ".key", F_OK) != 0, "not while another program has it open; nothing has changed");
    fd_store_close(two);
    CHECK(fd_store_encrypt(s, PW, err, sizeof(err)) == FD_OK && !err[0] && jane(s) && fd_vault_on(), "encrypted, and it goes on working");
    CHECK(!readable(), "no name in any file: database, log, copies");
    fd_patient_upsert(s, &(Patient){ .patient_id = 2, .name = "Quicksilver, Joe" });
    CHECK(sh("test -s " DB "-wal") && !readable(), "nor in what is written from now on");
    FdStore *r = fd_store_reader(s);
    CHECK(jane(r), "a second look at the same file, as the agent's helpers have");
    if (r) fd_store_close(r);
    CHECK(fd_store_backup(s, DIR_ "mine.db", err, sizeof(err)) == FD_OK && fd_vault_sealed(DIR_ "mine.db") && !readable(), "a copy is encrypted");
    fd_vault_code(code);
    CHECK(strlen(code) == FD_VAULT_CODE - 2 && code[4] == '-', "the recovery code");
    fd_store_close(s);

    CHECK(!again(NULL) && !again("wrong horse battery") && !again("raw:hex:00"), "without the password nobody gets in");
    s = again(PW);
    CHECK(jane(s) && !getenv("FD_DB_PASSWORD"), "with it one does");
    agent_asks(s);
    fd_store_close(s);
    s = again(code);
    CHECK(jane(s), "and with the recovery code");
    fd_store_close(s);
    snprintf(bad, sizeof(bad), "%s", code);
    bad[10] = bad[10] == '7' ? '8' : '7';
    CHECK(!again(bad), "not with a mistake in it");

    /* another password */
    s = again(PW);
    CHECK(fd_vault_right(DB, PW) && !fd_vault_right(DB, "wrong horse battery"), "the old one is asked for");
    CHECK(fd_vault_password(DB, "كلمة المرور الجديدة", err, sizeof(err)), "another password, in Arabic");
    fd_store_close(s);
    CHECK(!again(PW), "the old one is out");
    s = again("كلمة المرور الجديدة");
    CHECK(jane(s), "the new one is in");
    CHECK(sh("cmp -s " DB ".key " DIR_ "backups/c.db.key"), "the copies have the same key file");
    fd_store_close(s);

    /* all is lost but the folder with the copies */
    fd_vault_forget();
    CHECK(sh("rm " DB "* && mv " DIR_ "backups " DIR_ "usb && cp " DIR_ "usb/c-[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9].db " DIR_ "usb/x.db"), "a new computer");
    setenv("FD_DB_PASSWORD", "wrong horse battery", 1);
    CHECK(fd_store_restore(DB, DIR_ "usb/x.db", err, sizeof(err)) != FD_OK && has(err, "is encrypted") && access(DB, F_OK) != 0, "not without the password");
    setenv("FD_DB_PASSWORD", "كلمة المرور الجديدة", 1);
    CHECK(fd_store_restore(DB, DIR_ "usb/x.db", err, sizeof(err)) == FD_OK && fd_vault_sealed(DB), "restored, and still encrypted");
    s = again("كلمة المرور الجديدة");
    CHECK(jane(s) && !readable(), "it opens with the same password");

    /* a copy that cannot be read to its end: a page that no table uses is damaged, which the check before does not see */
    fd_store_exec(s, "CREATE TABLE junk AS WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<60) "
                  "SELECT randomblob(3000) FROM n", NULL, 0, NULL, NULL, 0);
    fd_store_exec(s, "DROP TABLE junk", NULL, 0, NULL, NULL, 0);
    fd_store_close(s);
    CHECK(sh("cp " DB " " DIR_ "y.db"), "a copy with empty pages");
    FILE *y = fopen(DIR_ "y.db", "r+b");
    CHECK(y && fseek(y, -600, SEEK_END) == 0 && fputs("scribble", y) >= 0 && fclose(y) == 0, "the last one is damaged");
    CHECK(fd_store_restore(DB, DIR_ "y.db", err, sizeof(err)) == FD_OK, "nothing uses it: every row is there, so it can be restored");
    sqlite3 *half = NULL;
    CHECK(sqlite3_open(DIR_ "half.db", &half) == SQLITE_OK && sqlite3_exec(half, "CREATE TABLE patients(patient_id INTEGER PRIMARY KEY, name TEXT);"
          "INSERT INTO patients VALUES(1,'Somebody');CREATE TABLE appointments(appt_id INTEGER PRIMARY KEY, patient_id INTEGER);"
          "INSERT INTO appointments VALUES(1,NULL)", NULL, NULL, NULL) == SQLITE_OK && sqlite3_close(half) == SQLITE_OK, "a copy with half a visit");
    CHECK(fd_store_restore(DB, DIR_ "half.db", err, sizeof(err)) != FD_OK && !has(err, "not a usable") && sh("rm " DIR_ "half.db && test ! -e " DB ".restoring"),
          "it breaks off half way");
    s = again("كلمة المرور الجديدة");
    CHECK(jane(s), "and what was there is there again");
    CHECK(sh("rm " DIR_ "y.db"), "away with it");

    /* a copy from before */
    sqlite3 *p = NULL;
    CHECK(sqlite3_open(DIR_ "plain.db", &p) == SQLITE_OK && sqlite3_exec(p, "CREATE TABLE patients(patient_id INTEGER PRIMARY KEY, name TEXT, "
          "phone TEXT, dob TEXT, allergies TEXT, version INTEGER);INSERT INTO patients VALUES(1,'Quicksilver, Old','','','',1)", NULL, NULL, NULL) == SQLITE_OK, "an old plain copy");
    sqlite3_close(p);
    fd_store_close(s);
    CHECK(fd_store_restore(DB, DIR_ "plain.db", err, sizeof(err)) == FD_OK && fd_vault_sealed(DB) && sh("rm " DIR_ "plain.db") && !readable(),
          "restored into an encrypted clinic it becomes encrypted");

    /* off again */
    s = again("كلمة المرور الجديدة");
    CHECK(s && fd_store_decrypt(s, err, sizeof(err)) == FD_OK && !fd_vault_on() && !fd_vault_sealed(DB), "decrypted");
    CHECK(fd_store_encrypt(s, PW, err, sizeof(err)) != FD_OK && has(err, "earlier time"), "the older copies still need the old key");
    CHECK(fd_store_encrypt(s, "كلمة المرور الجديدة", err, sizeof(err)) == FD_OK, "encrypted once more with it");
    fd_vault_code(other);
    CHECK(strcmp(code, other) == 0, "so the recovery code is the same");
    fd_store_close(s);

    memcpy(CODE, code, sizeof(CODE));
    cuts(false);
    cuts(true);
    fd_vault_forget();
    printf(fails ? "%d FAILURES\n" : "ALL PASS\n", fails);
    return fails != 0;
}
