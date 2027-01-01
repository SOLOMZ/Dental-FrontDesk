/*
 * test_domain.c - Unit tests for libfrontdesk: SHA-256 vectors,
 * booking conflicts, visit/insurance/referral FSMs, pre-auth gates,
 * morning exception queue, audit hash chain, outbox backoff.
 *
 * Build/run: see Makefile target `test`.
 */
#define _POSIX_C_SOURCE 200809L

#undef NDEBUG /* the asserts below do the work */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include <sqlite3.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "fd_clinic.h"
#include "fd_domain.h"
#include "fd_lang.h"
#include "fd_sha256.h"

static int g_failures = 0;
#define CHECK(cond, name)                                              \
    do {                                                               \
        if (cond) {                                                    \
            printf("  ok   %s\n", name);                               \
        } else {                                                       \
            printf("  FAIL %s (%s:%d)\n", name, __FILE__, __LINE__);   \
            g_failures++;                                              \
        }                                                              \
    } while (0)

/* Base "today 09:00 UTC" for deterministic tests. */
#define T0 1893488400LL /* 2030-01-01T09:00:00Z */

static FdStore *open_test_store(const char *path) {
    unlink(path);
    FdStore *s = fd_store_sqlite_open(path);
    if (!s) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(2);
    }
    return s;
}

static void seed_patient(FdStore *s, fd_id_t id, const char *name,
                         const char *allergies) {
    Patient p;
    memset(&p, 0, sizeof(p));
    p.patient_id = id;
    snprintf(p.name, sizeof(p.name), "%s", name);
    snprintf(p.phone, sizeof(p.phone), "+141555501%02d", (int)(id % 100));
    snprintf(p.dob, sizeof(p.dob), "1980-05-04");
    snprintf(p.allergies, sizeof(p.allergies), "%s", allergies);
    assert(fd_patient_upsert(s, &p) == FD_OK);
}

static void seed_coverage(FdStore *s, fd_id_t pid, const char *member,
                          bool active) {
    Coverage c;
    memset(&c, 0, sizeof(c));
    c.patient_id = pid;
    snprintf(c.payer_name, sizeof(c.payer_name), "Delta-Care");
    snprintf(c.member_id, sizeof(c.member_id), "%s", member);
    c.plan_year = 2030;
    c.active = active;
    c.in_network = true;
    c.remaining_max_cents = 135000;
    c.remaining_deductible_cents = 5000;
    c.last_verified_utc = T0 - 40 * 86400; /* stale: > 30 days */
    snprintf(c.ref_code, sizeof(c.ref_code), "PORTAL-88412");
    assert(fd_cov_upsert(s, &c, 0) == FD_OK);
}

static Appointment make_appt(fd_id_t pid, uint32_t op, uint32_t prov,
                             fd_utc_t start, const char *code) {
    Appointment a;
    memset(&a, 0, sizeof(a));
    a.patient_id = pid;
    a.operatory_id = op;
    a.provider_id = prov;
    a.start_utc = start;
    a.end_utc = start + 3600;
    a.est_patient_cents = 12500;
    snprintf(a.procedure_code, sizeof(a.procedure_code), "%s", code);
    return a;
}

/* ------------------------------ tests -------------------------------- */

static void test_sha256(void) {
    printf("[sha256]\n");
    char hex[65];
    fd_sha256_hex("abc", 3, hex);
    CHECK(strcmp(hex,
                 "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
          "NIST vector 'abc'");
    fd_sha256_hex("", 0, hex);
    CHECK(strcmp(hex,
                 "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
          "empty string vector");
    fd_pbkdf2_hex("password", "salt", 4096, hex);
    CHECK(strcmp(hex,
                 "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a") == 0,
          "PBKDF2-HMAC-SHA256 vector");
}

static void test_local_time(void) {
    printf("[local time]\n");
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1); /* no zone database needed */
    tzset();
    char b[32];
    CHECK(fd_local_utc("2026-01-15", "09:30") == 1768487400, "winter 09:30 is 14:30Z");
    CHECK(fd_local_utc("2026-07-15", "09:30") == 1784122200, "summer 09:30 is 13:30Z");
    CHECK(fd_local_utc("2026-02-30", "09:30") == -1 &&
              fd_local_utc("2027-02-29", "09:30") == -1 &&
              fd_local_utc("2028-02-29", "09:30") != -1 &&
              fd_local_utc("2026-01-15", "24:00") == -1 &&
              fd_local_utc("2026-1-15", "09:30") == -1 &&
              fd_local_utc("2026-03-08", "02:30") == -1,
          "dates and times that do not exist are refused");
    fd_utc_t d = fd_local_utc("2026-03-08", "00:00");
    CHECK(fd_local_day(d + 40000, 0) == d && fd_local_day(d, 1) - d == 23 * 3600,
          "the day the clocks change has 23 hours");
    CHECK(strcmp(fd_local_fmt(1768487400, "%Y-%m-%d %H:%M", b, sizeof(b)),
                 "2026-01-15 09:30") == 0, "shown on the clinic's clock");
    setenv("TZ", "UTC0", 1); /* the rest of this file counts in UTC */
    tzset();
}

/* A model may ask for any number as a time. */
static void test_far(void) {
    char b[64];
    const fd_utc_t FAR[] = { INT64_MAX, INT64_MIN, INT64_MAX / 2 };
    for (int ar = 0; ar < 2; ar++) {
        fd_arabic = ar;
        for (size_t i = 0; i < 3; i++) {
            strcpy(b, "as it was");
            CHECK(strcmp(fd_local_fmt(FAR[i], "%a %b %Y", b, sizeof(b)), "") == 0 && fd_local_day(FAR[i], 1) == FAR[i],
                  "a time that no calendar has");
        }
    }
    fd_arabic = false;
}

static void test_booking_conflicts(void) {
    printf("[booking]\n");
    FdStore *s = open_test_store("test_domain.db");

    seed_patient(s, 1001, "Doe, Jane", "Penicillin");
    seed_coverage(s, 1001, "MEM-774120", true);

    Appointment a1 = make_appt(1001, 1, 7, T0, "D1206");
    fd_id_t id1 = 0;
    CHECK(fd_schedule_book(s, &a1, &id1) == FD_OK, "first books OK");
    CHECK(id1 > 0, "id assigned");

    /* Same chair, overlapping time -> chair conflict. */
    Appointment a2 = make_appt(1002, 1, 8, T0 + 1800, "D1110");
    fd_id_t id2 = 0;
    CHECK(fd_schedule_book(s, &a2, &id2) == FD_ERR_CHAIR_CONFLICT,
          "chair conflict detected");

    /* Same provider, different chair -> provider overlap. */
    Appointment a3 = make_appt(1002, 2, 7, T0 + 600, "D1120");
    fd_id_t id3 = 0;
    CHECK(fd_schedule_book(s, &a3, &id3) == FD_ERR_PROVIDER_OVERLAP,
          "provider overlap detected");

    /* Non-overlapping same chair -> OK. */
    Appointment a4 = make_appt(1002, 1, 8, T0 + 3600, "D1110");
    fd_id_t id4 = 0;
    CHECK(fd_schedule_book(s, &a4, &id4) == FD_OK,
          "adjacent slot books OK");

    /* Missing coverage -> tentative pending card. */
    Appointment a5 = make_appt(2002, 3, 9, T0 + 7200, "D1206");
    fd_id_t id5 = 0;
    CHECK(fd_schedule_book(s, &a5, &id5) == FD_OK, "no-coverage books");
    Appointment got;
    CHECK(fd_appt_get(s, id5, &got) == FD_OK &&
              got.ins_state == INS_TENTATIVE_PENDING_CARD,
          "no-coverage -> TENTATIVE_PENDING_CARD");

    /* Existing coverage -> UNVERIFIED (not tentative). */
    Appointment got1;
    CHECK(fd_appt_get(s, id1, &got1) == FD_OK &&
              got1.ins_state == INS_UNVERIFIED,
          "covered -> UNVERIFIED");

    /* Invalid range rejected. */
    Appointment bad = make_appt(1001, 1, 7, T0, "D1206");
    bad.end_utc = bad.start_utc;
    fd_id_t dummy = 0;
    CHECK(fd_schedule_book(s, &bad, &dummy) == FD_ERR_ARG,
          "zero-length slot rejected");

    /* Only what can still run is looked at: that goes by the longest visit there is. */
    Appointment days = make_appt(1002, 5, 20, T0 - 3 * 86400, "D1110"), one[16];
    days.end_utc = T0 + 86400;
    CHECK(fd_schedule_book(s, &days, &dummy) == FD_OK, "a visit of four days");
    Appointment in = make_appt(1001, 5, 21, T0 + 7200, "D1110");
    CHECK(fd_schedule_book(s, &in, &dummy) == FD_ERR_CHAIR_CONFLICT, "stands in the way on its last day");
    size_t n = 0;
    CHECK(fd_appt_list_window(s, T0, T0 + 60, one, 16, &n) == FD_OK && n == 2 && one[0].operatory_id == 5,
          "and is on that day's list");

    fd_store_close(s);
    unlink("test_domain.db");
}

static void test_visit_fsm(void) {
    printf("[visit fsm]\n");
    FdStore *s = open_test_store("test_domain.db");
    seed_patient(s, 1001, "Doe, Jane", "");
    seed_coverage(s, 1001, "MEM-1", true);

    /* Major procedure (implant crown D6050) requires pre-auth. */
    Appointment m = make_appt(1001, 1, 7, T0, "D6050");
    fd_id_t mid = 0;
    CHECK(fd_schedule_book(s, &m, &mid) == FD_OK, "major books");
    Appointment got;
    fd_appt_get(s, mid, &got);
    CHECK(got.preauth_required, "D6050 flagged preauth_required");

    /* Happy path up to IN_CHAIR is blocked without pre-auth/waiver. */
    CHECK(fd_visit_transition(s, mid, got.row_version, VISIT_ARRIVED, "JD") == FD_OK,
          "BOOKED->ARRIVED ok");
    fd_appt_get(s, mid, &got);
    CHECK(fd_visit_transition(s, mid, got.row_version, VISIT_INTAKE_READY, "JD") == FD_OK,
          "ARRIVED->INTAKE ok");
    fd_appt_get(s, mid, &got);
    CHECK(fd_visit_transition(s, mid, got.row_version, VISIT_IN_CHAIR, "JD") ==
              FD_ERR_PREAUTH_REQUIRED,
          "INTAKE->IN_CHAIR blocked (preauth)");

    /* Illegal edge. */
    fd_appt_get(s, mid, &got);
    CHECK(fd_visit_transition(s, mid, got.row_version, VISIT_COMPLETED, "JD") ==
              FD_ERR_INVALID_TRANSITION,
          "INTAKE->COMPLETED illegal");

    /* Stale version. */
    CHECK(fd_visit_transition(s, mid, 999, VISIT_NO_SHOW, "JD") ==
              FD_ERR_STALE_VERSION,
          "stale row_version rejected");

    /* Waiver escape hatch: sign waiver, then IN_CHAIR succeeds. */
    fd_appt_get(s, mid, &got);
    got.financial_waiver_signed = true;
    CHECK(fd_appt_update(s, &got, got.row_version) == FD_OK,
          "waiver update ok");
    fd_appt_get(s, mid, &got);
    CHECK(fd_visit_transition(s, mid, got.row_version, VISIT_IN_CHAIR, "JD") == FD_OK,
          "waiver unlocks IN_CHAIR");

    /* A cancelled visit cannot come back into a slot given to someone else. */
    Appointment a = make_appt(1001, 2, 8, T0, "D1110"), b = a;
    fd_id_t aid = 0, bid = 0;
    fd_schedule_book(s, &a, &aid);
    fd_appt_get(s, aid, &got);
    CHECK(fd_visit_transition(s, aid, got.row_version, VISIT_CANCELED, "JD") == FD_OK &&
          fd_schedule_book(s, &b, &bid) == FD_OK, "cancelled slot is free");
    fd_appt_get(s, aid, &got);
    CHECK(fd_visit_transition(s, aid, got.row_version, VISIT_BOOKED, "JD") ==
              FD_ERR_CHAIR_CONFLICT, "the cancelled visit cannot take it back");
    fd_appt_delete(s, bid);
    CHECK(fd_visit_transition(s, aid, got.row_version, VISIT_BOOKED, "JD") == FD_OK,
          "it can when the slot is free again");
    CHECK(fd_visit_can(VISIT_BOOKED, VISIT_CANCELED) &&
          !fd_visit_can(VISIT_COMPLETED, VISIT_BOOKED) &&
          !fd_visit_can(VISIT_BOOKED, VISIT_STATE_COUNT), "menu moves match");
    CHECK(fd_has("Nitrile Gloves", "GLOVE") && fd_has("x", "") &&
          !fd_has("Glove", "gloves"), "case-blind search");

    fd_store_close(s);
    unlink("test_domain.db");
}

static void test_preauth_stop(void) {
    printf("[preauth 48h stop]\n");
    Appointment a;
    memset(&a, 0, sizeof(a));
    a.start_utc = T0;
    a.preauth_required = true;
    CHECK(fd_preauth_stop_due(&a, T0 - 47 * 3600), "47h out -> stop due");
    CHECK(!fd_preauth_stop_due(&a, T0 - 49 * 3600), "49h out -> not yet");
    CHECK(!fd_preauth_stop_due(&a, T0 + 3600), "after start -> not due");
    a.preauth_approved = true;
    CHECK(!fd_preauth_stop_due(&a, T0 - 47 * 3600), "approved -> not due");
}

static void test_referral_cadence(void) {
    printf("[referral cadence]\n");
    Referral r;
    memset(&r, 0, sizeof(r));
    r.sent_utc = T0;
    r.state = REF_SENT;

    ReferralTouch t5 = {0, ""};
    r.state = REF_SENT;
    snprintf(r.specialty, sizeof(r.specialty), "endodontics");
    t5 = fd_referral_next_touch(&r, T0 + 5 * 86400);
    CHECK(t5.touch_day == 5 && strcmp(t5.action, "SMS") == 0, "day 5 -> SMS");

    ReferralTouch t7 = fd_referral_next_touch(&r, T0 + 7 * 86400);
    CHECK(t7.touch_day == 7 && strcmp(t7.action, "CALL") == 0, "day 7 -> CALL");

    ReferralTouch t14 = fd_referral_next_touch(&r, T0 + 14 * 86400);
    CHECK(t14.touch_day == 14 && strcmp(t14.action, "AT_RISK") == 0,
          "day 14 -> AT_RISK (routine)");

    r.urgent = true;
    ReferralTouch tu = fd_referral_next_touch(&r, T0 + 7 * 86400);
    CHECK(tu.touch_day == 14, "urgent escalates AT_RISK at day 7 window");

    r.state = REF_BOOKED;
    ReferralTouch tb = fd_referral_next_touch(&r, T0 + 20 * 86400);
    CHECK(tb.touch_day == 0, "booked -> no touch");
}

static void test_morning_queue(void) {
    printf("[morning exception queue]\n");
    FdStore *s = open_test_store("test_domain.db");

    seed_patient(s, 1001, "Doe, Jane", "Penicillin");
    seed_coverage(s, 1001, "MEM-774120", true); /* stale verify (40d) */

    /* Unverified hygiene within 5 days. */
    Appointment a1 = make_appt(1001, 1, 7, T0 + 86400, "D1110");
    fd_id_t id1 = 0;
    fd_schedule_book(s, &a1, &id1);

    /* Major pre-auth pending within 14 days, inside 48h stop. */
    Appointment a2 = make_appt(1001, 2, 8, T0 + 30 * 3600, "D6050");
    fd_id_t id2 = 0;
    fd_schedule_book(s, &a2, &id2);

    /* Stalled referral (sent 6 days ago). */
    Referral rf;
    memset(&rf, 0, sizeof(rf));
    rf.patient_id = 1001;
    snprintf(rf.specialty, sizeof(rf.specialty), "oral_surgery");
    rf.state = REF_SENT;
    rf.sent_utc = T0 - 6 * 86400;
    fd_id_t ref_id = 0;
    CHECK(fd_ref_insert(s, &rf, &ref_id) == FD_OK, "referral seeded");

    FdExceptionItem items[64];
    size_t n = 0;
    CHECK(fd_build_morning_queue(s, T0, items, 64, &n) == FD_OK,
          "queue builds");
    CHECK(n >= 4, "queue has >= 4 items (unverified+stale+preauth+referral)");

    bool saw_ins = false, saw_preauth = false, saw_stale = false,
         saw_ref = false;
    for (size_t i = 0; i < n; i++) {
        if (items[i].kind == EXC_INS_UNVERIFIED) saw_ins = true;
        if (items[i].kind == EXC_PREAUTH_PENDING) saw_preauth = true;
        if (items[i].kind == EXC_STALE_VERIFY) saw_stale = true;
        if (items[i].kind == EXC_REFERRAL_STALLED) saw_ref = true;
    }
    CHECK(saw_ins, "unverified item present");
    CHECK(saw_preauth, "preauth item present");
    CHECK(saw_stale, "stale-verify item present");
    CHECK(saw_ref, "stalled referral item present");

    /* Sorted: soonest first. */
    bool sorted = true;
    for (size_t i = 1; i < n; i++) {
        if (items[i].days_out < items[i - 1].days_out) sorted = false;
    }
    CHECK(sorted, "queue sorted by urgency");

    fd_store_close(s);
    unlink("test_domain.db");
}

/* Straight into the file, past the store. */
static void raw_sql(const char *path, const char *sql) {
    sqlite3 *db = NULL;
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    assert(sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
}

static void test_audit_chain(void) {
    printf("[audit chain]\n");
    FdStore *s = open_test_store("test_domain.db");
    CHECK(fd_audit_append(s, "JD", "TEST", "first") == FD_OK, "append 1");
    CHECK(fd_audit_append(s, "JD", "TEST", "second") == FD_OK, "append 2");
    CHECK(fd_audit_append(s, "OM", "TEST", "third") == FD_OK, "append 3");
    bool ok = false;
    CHECK(fd_audit_verify_chain(s, &ok) == FD_OK && ok,
          "chain verifies clean");

    char longer[600];
    memset(longer, 'x', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = '\0';
    snprintf(s->user, sizeof(s->user), "JD");
    FdStore *two = fd_store_sqlite_open("test_domain.db"); /* another program */
    CHECK(two && fd_audit_append(s, "DESK", "TEST", longer) == FD_OK &&
              fd_audit_append(two, "LAN", "TEST", "from the other program") == FD_OK &&
              fd_audit_append(s, "DESK", "TEST", "and back") == FD_OK &&
              fd_audit_verify_chain(s, &ok) == FD_OK && ok,
          "long details and two programs keep one chain");
    fd_store_close(two);
    char out[256];
    fd_store_query(s, "SELECT actor FROM audit_log ORDER BY entry_id DESC LIMIT 1",
                   true, out, sizeof(out));
    CHECK(strcmp(out, "actor\nDESK/JD") == 0, "entries name who is signed in");
    raw_sql("test_domain.db", "UPDATE audit_log SET detail='edited' WHERE entry_id=2");
    CHECK(fd_audit_verify_chain(s, &ok) == FD_OK && !ok,
          "an edited entry is found");
    fd_store_close(s);
    unlink("test_domain.db");
}

static bool q_is(FdStore *s, const char *sql, const char *want) {
    char out[1024];
    fd_store_query(s, sql, true, out, sizeof(out));
    const char *nl = strchr(out, '\n');
    if (nl && strcmp(nl + 1, want) == 0) return true;
    printf("    got: %s\n", out);
    return false;
}

static void test_stock(void) {
    printf("[stock]\n");
    /* a database from before units, expiry dates and the moves log */
    unlink("test_domain.db");
    raw_sql("test_domain.db",
            "CREATE TABLE inventory(item TEXT PRIMARY KEY COLLATE NOCASE, qty "
            "INTEGER NOT NULL CHECK(qty>=0), reorder_at INTEGER NOT NULL DEFAULT "
            "0) STRICT; INSERT INTO inventory VALUES('Bibs',4,10)");
    FdStore *s = fd_store_sqlite_open("test_domain.db");
    CHECK(s && q_is(s, "SELECT qty,unit,level,order_qty FROM stock_status",
                    "4|each|LOW|16"), "an older database is upgraded in place");
    fd_store_close(s);
    s = fd_store_sqlite_open("test_domain.db"); /* upgraded only once */

    char err[200];
#define RUN(sql) fd_store_exec(s, sql, NULL, 0, NULL, err, sizeof(err))
    RUN("INSERT INTO inventory(item,qty,reorder_at,target,unit) VALUES"
        "('Lidocaine 2%',12,10,40,'box')");
    CHECK(q_is(s, "SELECT level,order_qty,note FROM stock_status WHERE item LIKE "
               "'lido%'", "OK|0|"), "above the reorder level: nothing to do");
    RUN("UPDATE inventory SET qty=10 WHERE item='lidocaine 2%'");
    CHECK(q_is(s, "SELECT note,used_30d,days_left FROM stock_status WHERE item "
               "LIKE 'lido%'", "LOW, 10 box left, order 30|2|35"),
          "at the reorder level: low, order up to target");
    CHECK(RUN("UPDATE inventory SET qty=qty-11 WHERE item='lidocaine 2%'") ==
              FD_ERR_ARG, "cannot use more than is there");
    RUN("UPDATE inventory SET qty=0, expires='2020-01-01' WHERE item='bibs'");
    CHECK(q_is(s, "SELECT level,expiry,note FROM stock_status WHERE item='bibs'",
               "OUT||OUT, order 20"), "an empty shelf has nothing to expire");
    RUN("UPDATE inventory SET qty=50 WHERE item='bibs'");
    CHECK(q_is(s, "SELECT note FROM stock_status WHERE item='bibs'",
               "EXPIRED 2020-01-01"), "expired stock is flagged");
    RUN("UPDATE inventory SET expires=date('now','localtime','+10 days') WHERE "
        "item='bibs'");
    CHECK(q_is(s, "SELECT expiry FROM stock_status WHERE item='bibs'", "SOON"),
          "expiring within 30 days is flagged");
    CHECK(RUN("UPDATE inventory SET expires='soon' WHERE item='bibs'") ==
              FD_ERR_ARG, "expiry must be a date");
    CHECK(RUN("INSERT INTO inventory(item,qty) VALUES(' ',1)") == FD_ERR_ARG,
          "a name is needed");

    /* booked visits: 2 crowns at 3 capsules each, 5 on the shelf */
    fd_id_t id = 0, late = 0;
    fd_utc_t now = (fd_utc_t)time(NULL);
    Appointment a = make_appt(1001, 1, 7, now + 86400, "D2740");
    fd_schedule_book(s, &a, &id);
    a.start_utc += 7200;
    a.end_utc += 7200;
    fd_schedule_book(s, &a, &late);
    RUN("INSERT INTO inventory(item,qty,unit) VALUES('Cement',5,'capsule')");
    RUN("INSERT INTO stock_kits VALUES('d2740','cement',3)");
    CHECK(q_is(s, "SELECT level,booked_14d,order_qty FROM stock_status WHERE "
               "item='cement'", "SHORT|6|1"), "booked visits need more than is there");
    static const VisitState WAY[] = { VISIT_ARRIVED, VISIT_INTAKE_READY,
                                      VISIT_IN_CHAIR, VISIT_CHECKOUT,
                                      VISIT_COMPLETED };
    bool walked = true;
    for (int i = 0; i < 5; i++) {
        fd_appt_get(s, id, &a);
        walked = walked && fd_visit_transition(s, id, a.row_version, WAY[i], "T") == FD_OK;
    }
    CHECK(walked && q_is(s, "SELECT qty,booked_14d,level FROM stock_status WHERE "
                         "item='cement'", "2|3|SHORT"),
          "a finished visit takes its kit off the shelf");
    fd_appt_get(s, late, &a);
    CHECK(fd_visit_transition(s, late, a.row_version, VISIT_NO_SHOW, "T") == FD_OK &&
              q_is(s, "SELECT qty,level FROM stock_status WHERE item='cement'", "2|OK"),
          "a no-show uses nothing");
    RUN("UPDATE inventory SET item='Cement caps' WHERE item='cement'");
    CHECK(q_is(s, "SELECT (SELECT count(*) FROM stock_kits WHERE item='cement caps'),"
               "sum(delta) FROM stock_moves WHERE item='cement caps'", "1|2"),
          "renaming keeps the kit and the history");
    fd_setting_set(s, "demo", "1"); /* made up: no second copy is asked for */
    FdExceptionItem q[16];
    size_t n = 0;
    fd_build_morning_queue(s, now, q, 16, &n);
    CHECK(n == 1 && q[0].kind == EXC_STOCK && q[0].entity_id == 2 &&
              strncmp(q[0].label, "Lidocaine 2% LOW; Bibs expires 20", 33) == 0,
          "one alert line for all the stock");
    char line[256];
    CHECK(fd_stock_line(s, "BIBS", line, sizeof(line)) &&
              strncmp(line, "Bibs: 50 each left. expires ", 28) == 0 &&
              !fd_stock_line(s, "caps", line, sizeof(line)) &&
              strstr(line, "did you mean: Cement caps"),
          "item line, and similar names for a wrong one");
#undef RUN
    fd_store_close(s);
    unlink("test_domain.db");
}

/* Many visits must not hide a warning. */
static void test_busy(void) {
    printf("[a busy clinic]\n");
    FdStore *s = open_test_store("test_domain.db");
    seed_patient(s, 1, "Doe, John", "");
    fd_id_t id = 0;
    fd_txn_begin(s);
    for (int i = 0; i < 900; i++) { /* 100 a day */
        Appointment a = make_appt(1, 1, 7, T0 + (i / 100 + 1) * 86400 + i % 100, "D0120");
        a.ins_state = INS_VERIFIED;
        fd_appt_insert(s, &a, &id);
    }
    Appointment big = make_appt(1, 1, 7, T0 + 11 * 86400, "D7240");
    big.ins_state = INS_VERIFIED;
    big.preauth_required = true;
    fd_appt_insert(s, &big, &id);
    fd_txn_commit(s);
    fd_setting_set(s, "demo", "1"); /* made up: no second copy is asked for */
    FdExceptionItem q[16];
    size_t n = 0;
    CHECK(fd_build_morning_queue(s, T0, q, 16, &n) == FD_OK && n == 1 && q[0].kind == EXC_PREAUTH_PENDING &&
          q[0].entity_id == id, "the pre-authorization behind 900 visits is seen");
    fd_store_exec(s, "UPDATE appointments SET ins_state=0 WHERE preauth_required=0", NULL, 0, NULL, NULL, 0);
    Referral r;
    memset(&r, 0, sizeof(r));
    r.patient_id = 1;
    snprintf(r.specialty, sizeof(r.specialty), "oral_surgery");
    r.state = REF_SENT;
    r.sent_utc = T0 - 6 * 86400;
    fd_ref_insert(s, &r, &id);
    CHECK(fd_build_morning_queue(s, T0, q, 16, &n) == FD_OK && n == 16 && q[0].kind == EXC_REFERRAL_STALLED &&
          q[1].days_out == 1 && q[15].days_out == 1, "a full list keeps what is most urgent");
    fd_store_close(s);
    unlink("test_domain.db");
}

static void test_people(void) {
    printf("[patients, sign-ins]\n");
    FdStore *s = open_test_store("test_domain.db");
    for (fd_id_t i = 1; i <= 300; i++) seed_patient(s, i, "Doe, John", "");
    seed_patient(s, 301, "Zed, Ann", "Latex");
    Patient p[4];
    size_t n = 0;
    CHECK(fd_patient_find(s, "zed", false, p, 4, &n) == FD_OK && n == 1 &&
              p[0].patient_id == 301 && strcmp(p[0].allergies, "Latex") == 0,
          "patient 301 is found, with allergies");
    CHECK(fd_patient_find(s, "(415) 555-0117", false, p, 4, &n) == FD_OK && n == 3,
          "phone search ignores punctuation");
    CHECK(fd_patient_find(s, "Doe, John", true, p, 2, &n) == FD_OK && n == 2,
          "same names are noticed");
    char err[160], out[256];
    CHECK(fd_staff_count(s) == 0 && fd_staff_set(s, "JD", "123", err, sizeof(err)) != FD_OK &&
              fd_staff_set(s, "J1", "1234", err, sizeof(err)) != FD_OK,
          "short PINs and odd initials refused");
    CHECK(fd_staff_set(s, "JD", "4711", err, sizeof(err)) == FD_OK &&
              fd_staff_set(s, "AB", "4711", err, sizeof(err)) == FD_OK &&
              fd_staff_check(s, "JD", "4711") && fd_staff_check(s, "jd", "4711") &&
              !fd_staff_check(s, "JD", "4712") && !fd_staff_check(s, "XX", "4711") &&
              !fd_staff_check(s, "JD", ""), "only the right PIN signs in");
    CHECK(fd_store_query(s, "SELECT count(*) FROM staff", true, out, sizeof(out)) !=
              FD_OK, "the agent cannot see sign-ins");
    CHECK(fd_staff_remove(s, "AB", err, sizeof(err)) == FD_OK &&
              fd_staff_remove(s, "JD", err, sizeof(err)) != FD_OK &&
              fd_staff_count(s) == 1, "the last sign-in cannot be removed");
    /* guessing: counted in the file */
    #define SIGN(pin) fd_staff_sign(s, "JD", pin, "")
    CHECK(SIGN("1") == FD_PIN_WRONG && SIGN("2") == FD_PIN_WRONG && SIGN("4711") == FD_PIN_OK && SIGN("1") == FD_PIN_WRONG &&
              SIGN("2") == FD_PIN_WRONG && fd_staff_wait(s) == 0 && fd_staff_sign(s, "4711", "x", "") == FD_PIN_WRONG,
          "two wrong PINs are forgiven by the right one, the third costs time");
    CHECK(fd_staff_wait(s) > 0 && fd_staff_wait(s) <= 5 && SIGN("4711") == FD_PIN_WAIT, "meanwhile not even the right one counts");
    CHECK(fd_store_query(s, "SELECT detail FROM audit_log ORDER BY entry_id DESC LIMIT 1", true, out, sizeof(out)) == FD_OK &&
              strstr(out, "unknown initials") && !strstr(out, "4711"), "a PIN typed in the wrong place is not in the log");
    fd_store_close(s);
    s = fd_store_sqlite_open("test_domain.db");
    CHECK(s && SIGN("4711") == FD_PIN_WAIT, "a new start does not end the wait");
    s->net = true;
    CHECK(SIGN("4711") == FD_PIN_OK, "wrong PINs at the screen and over a connection are counted apart");
    s->net = false;
    fd_setting_set(s, "pin_tries", "20 0");
    CHECK(SIGN("1") == FD_PIN_WRONG && fd_staff_wait(s) > 300 && fd_staff_wait(s) <= 320, "it grows to five minutes and no more");
    fd_setting_set(s, "pin_tries", "5 99999999999");
    CHECK(SIGN("4711") == FD_PIN_WAIT && fd_staff_wait(s) <= 320 && fd_setting_get(s, "pin_tries", out, sizeof(out)) &&
              atoll(out + 2) < 99999999999LL, "a clock that was wrong locks nobody out for years");
    fd_setting_set(s, "pin_tries", "5 0");
    CHECK(SIGN("4711") == FD_PIN_OK && fd_setting_get(s, "pin_tries", out, sizeof(out)) && strcmp(out, "0 0") == 0, "then the right one");
    #undef SIGN
    /* the copy on another disk */
    FdExceptionItem q[16];
    #define COPY(text) (fd_build_morning_queue(s, 1000000, q, 16, &n) == FD_OK && n == 1 && q[0].kind == EXC_COPY && strstr(q[0].label, text))
    CHECK(COPY("no copy on another disk"), "no second copy: that is a problem of the morning");
    fd_setting_set(s, "copy_to", "E:/copy 1");
    fd_setting_set(s, "copy_ok", "999999 0 F:/other");
    CHECK(COPY("not been made yet"), "one in the folder of before does not count");
    fd_setting_set(s, "copy_ok", "999999 1 E:/copy 1");
    CHECK(COPY("same disk"), "nor one on the same disk");
    fd_setting_set(s, "copy_ok", "500000 0 E:/copy 1");
    CHECK(COPY("5 days old"), "an old one is said to be old");
    fd_setting_set(s, "copy_ok", "999999 0 E:/copy 1");
    CHECK(fd_build_morning_queue(s, 1000000, q, 16, &n) == FD_OK && n == 0, "a good one is no problem");
    #undef COPY
    CHECK(fd_store_query(s, "SELECT length(hex(zeroblob(200000000)))", true, out,
                         sizeof(out)) != FD_OK, "a query cannot eat the memory");
    fd_store_close(s);
    unlink("test_domain.db");
}

/* Counts the files in dir whose name contains part; del removes them too. */
static int files_with(const char *dir, const char *part, bool del) {
    char path[600];
    int n = 0;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (e->d_name[0] == '.' || !strstr(e->d_name, part)) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        n++;
        if (del) unlink(path);
    }
    if (d) closedir(d);
    return n;
}

static void test_backup(void) {
    printf("[backup]\n");
    struct stat sb;
    char err[256], old[128];
    mkdir("test_backup", 0700);
    mkdir("test_backup/backups", 0700);
    files_with("test_backup/backups", "", true); /* from a run that crashed */
    files_with("test_backup", "db", true);
    FdStore *s = open_test_store("test_backup/clinic.db");
    seed_patient(s, 1, "Before, Ann", "");
    CHECK(fd_store_backup(s, "test_backup/copy.db", err, sizeof(err)) == FD_OK &&
              fd_store_backup(s, "test_backup/copy.db", err, sizeof(err)) == FD_ERR_ARG,
          "backup written, never over an existing file");
    for (int d = 10; d < 30; d++) {
        snprintf(old, sizeof(old), "test_backup/backups/clinic-2020-01-%d.db", d);
        FILE *f = fopen(old, "w");
        if (f) fclose(f);
    }
    fclose(fopen("test_backup/backups/other-2020-01-01.db", "w"));
    CHECK(fd_store_daily_backup(s, false, err, sizeof(err)) == FD_OK &&
              fd_store_daily_backup(s, false, err, sizeof(err)) == FD_OK &&
              fd_store_daily_backup(s, true, err, sizeof(err)) == FD_OK &&
              stat("test_backup/backups/clinic-2020-01-16.db", &sb) != 0 &&
              stat("test_backup/backups/clinic-2020-01-17.db", &sb) == 0 &&
              stat("test_backup/backups/other-2020-01-01.db", &sb) == 0,
          "one a day, newest 14 kept, other files untouched");
    seed_patient(s, 2, "After, Bob", "");
    CHECK(fd_store_restore("test_backup/clinic.db", "test_backup/copy.db", err,
                           sizeof(err)) != FD_OK && strstr(err, "in use"),
          "no restore while a program has it open");
    fd_store_close(s);
    CHECK(fd_store_restore("test_backup/clinic.db", "Makefile", err, sizeof(err)) !=
              FD_OK && stat("test_backup/clinic.db", &sb) == 0,
          "a file that is no database is refused");
    CHECK(fd_store_restore("test_backup/clinic.db", "test_backup/copy.db", err,
                           sizeof(err)) == FD_OK, "restored");
    s = fd_store_sqlite_open("test_backup/clinic.db");
    Patient p;
    CHECK(s && fd_patient_get(s, 1, &p) == FD_OK &&
              fd_patient_get(s, 2, &p) == FD_ERR_NOT_FOUND,
          "back to the state of the copy");
    fd_store_close(s);
    CHECK(files_with("test_backup", "before-restore", false) == 1,
          "the replaced file is kept");

    raw_sql("test_backup/clinic.db", "PRAGMA user_version=99");
    CHECK(fd_store_sqlite_open("test_backup/clinic.db") == NULL,
          "a newer program's file is left alone");
    FILE *f = fopen("test_backup/clinic.db", "r+");
    if (f) {
        fputs("scribble", f);
        fclose(f);
    }
    CHECK(fd_store_sqlite_open("test_backup/clinic.db") == NULL,
          "a damaged file is refused");
    files_with("test_backup/backups", "", true);
    rmdir("test_backup/backups");
    files_with("test_backup", "db", true);
    CHECK(rmdir("test_backup") == 0, "nothing else was written");
}

static void test_outbox(void) {
    printf("[outbox]\n");
    FdStore *s = open_test_store("test_domain.db");
    CHECK(fd_outbox_enqueue(s, 1, 401, "EDI270 appt=401") == FD_OK,
          "enqueue EDI");
    CHECK(fd_outbox_enqueue(s, 2, 401, "SMS reminder") == FD_OK, "enqueue SMS");
    OutboxJob j;
    size_t n = 0;
    CHECK(fd_outbox_list(s, &j, 1, &n) == FD_OK && n == 1 && j.kind == 1, "FIFO by insert order");
    CHECK(fd_outbox_complete(s, j.job_id, false) == FD_OK, "fail -> backoff");
    CHECK(fd_outbox_list(s, &j, 1, &n) == FD_OK && n == 1 && j.kind == 2, "failed job backed off");
    CHECK(fd_outbox_complete(s, 2, true) == FD_OK, "complete SMS");
    fd_outbox_complete(s, 1, false);
    CHECK(fd_outbox_list(s, &j, 1, &n) == FD_OK && n == 1 &&
              j.attempts == 2 && j.backoff_s == 120, "each failure waits longer");
    fd_store_close(s);
    unlink("test_domain.db");
}

static void test_auto(void) {
    printf("[automated tasks]\n");
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    const fd_utc_t sat = fd_local_utc("2026-03-07", "08:00"), night = fd_local_utc("2026-03-07", "02:30");
    CHECK(fd_auto_next(sat, 1, sat) == fd_local_utc("2026-03-08", "08:00"), "daily: the same time by the clock, though that night has 23 hours");
    CHECK(fd_auto_next(night, 1, night) == fd_local_utc("2026-03-09", "02:30"), "a time that is left out that night comes the night after");
    CHECK(fd_auto_next(sat, 7, sat + 3 * 86400) == fd_local_utc("2026-03-14", "08:00"), "weekly: the same day of the week");
    CHECK(fd_auto_next(sat, 1, sat - 60) == sat && fd_auto_next(sat, 0, sat) == 0, "still today if it is not over; once is once");
    setenv("TZ", "UTC0", 1);
    tzset();

    FdStore *s = fd_store_sqlite_open(":memory:");
    FdAuto t = { .what = "/morning", .due_utc = T0, .minutes = 30, .every = 1 }, got, all[4];
    FdExceptionItem ex[8];
    size_t n = 0;
    CHECK(fd_auto_save(s, &t) == FD_OK && !fd_auto_take(s, T0 - 1, &got), "not before its time");
    CHECK(fd_auto_take(s, T0 + 60, &got) && strcmp(got.what, "/morning") == 0 && got.due_utc == T0, "then it is");
    CHECK(!fd_auto_take(s, T0 + 60, &got), "once: no second program takes it, too");
    CHECK(fd_auto_list(s, all, 4, &n) == FD_OK && n == 1 && all[0].due_utc == T0 + 86400 && strcmp(all[0].state, "started") == 0,
          "and it is due again tomorrow");
    fd_auto_end(s, all[0].auto_id, "done", "All is well.");
    char said[64];
    fd_auto_said(s, all[0].auto_id, said, sizeof(said));
    CHECK(strcmp(said, "All is well.") == 0 && fd_build_morning_queue(s, T0 + 120, ex, 8, &n) == FD_OK && n == 0, "nobody needs to look");
    CHECK(!fd_auto_take(s, T0 + 86400 + 30 * 60, &got) && fd_auto_list(s, all, 4, &n) == FD_OK && strcmp(all[0].state, "missed") == 0 &&
          all[0].due_utc == T0 + 2 * 86400, "after its time is over it does not begin any more");
    CHECK(fd_build_morning_queue(s, T0 + 86400 + 1860, ex, 8, &n) == FD_OK && n == 1 && ex[0].kind == EXC_AUTO &&
          strstr(ex[0].label, "never begun: /morning"), "which somebody is told");
    t = all[0];
    t.minutes = 721;
    CHECK(fd_auto_save(s, &t) != FD_OK, "twelve hours at most");
    t.minutes = 5;
    snprintf(t.what, sizeof(t.what), "/stock");
    CHECK(fd_auto_save(s, &t) == FD_OK && fd_auto_list(s, all, 4, &n) == FD_OK && n == 1 && all[0].minutes == 5 &&
          strcmp(all[0].state, "missed") == 0, "changed, it is still the same one");
    bool whole = false;
    CHECK(fd_auto_delete(s, t.auto_id) == FD_OK && fd_auto_list(s, all, 4, &n) == FD_OK && n == 0 &&
          fd_audit_verify_chain(s, &whole) == FD_OK && whole, "deleted, and all of it is in the audit log");
    fd_store_close(s);
}

static void test_major_procedure(void) {
    printf("[procedure classes]\n");
    CHECK(fd_is_major_procedure("D6050"), "implant crown major");
    CHECK(fd_is_major_procedure("D4260"), "perio surgery major");
    CHECK(fd_is_major_procedure("D8080"), "ortho major");
    CHECK(!fd_is_major_procedure("D1206"), "sealant not major");
    CHECK(!fd_is_major_procedure("D1110"), "prophy not major");
    CHECK(!fd_is_major_procedure(""), "empty not major");
}

int test_domain(void);
int test_domain(void) {
    printf("== libfrontdesk domain tests ==\n");
    test_sha256();
    test_local_time();
    test_far();
    test_booking_conflicts();
    test_visit_fsm();
    test_preauth_stop();
    test_referral_cadence();
    test_morning_queue();
    test_audit_chain();
    test_stock();
    test_busy();
    test_people();
    test_backup();
    test_outbox();
    test_auto();
    test_major_procedure();
    printf("== %s ==\n", g_failures == 0 ? "ALL PASS" : "FAILURES");
    return g_failures == 0 ? 0 : 1;
}