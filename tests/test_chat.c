/*
 * test_chat.c - Unit tests for the LLM-chat ops layer (no LLM, no network):
 * ops parsing from reply text, expect-guard validation, atomic apply (conflict rollback, FSM
 * rejection, delete guards), snapshot PHI hygiene, audit attribution.
 *
 * Build/run: see Makefile target `test`.
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "fd_chat.h"
#include "fd_clinic.h"
#include "fd_domain.h"
#include "fd_clinical.h"
#include "fd_json.h"
#include "fd_net.h"
#include "fd_protocol.h"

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
                         const char *phone, const char *allergies) {
    Patient p;
    memset(&p, 0, sizeof(p));
    p.patient_id = id;
    snprintf(p.name, sizeof(p.name), "%s", name);
    snprintf(p.phone, sizeof(p.phone), "%s", phone);
    snprintf(p.dob, sizeof(p.dob), "1980-05-04");
    snprintf(p.allergies, sizeof(p.allergies), "%s", allergies);
    if (fd_patient_upsert(s, &p) != FD_OK) {
        fprintf(stderr, "seed patient failed\n");
        exit(2);
    }
}

/* Book an appointment directly through the domain layer. */
static fd_id_t seed_appt(FdStore *s, fd_id_t pid,
                         uint32_t op, uint32_t prov, fd_utc_t start,
                         const char *code) {
    Appointment a;
    memset(&a, 0, sizeof(a));
    a.patient_id = pid;
    a.operatory_id = op;
    a.provider_id = prov;
    a.start_utc = start;
    a.end_utc = start + 1800;
    a.est_patient_cents = 12500;
    snprintf(a.procedure_code, sizeof(a.procedure_code), "%s", code);
    fd_id_t id = 0;
    if (fd_schedule_book(s, &a, &id) != FD_OK) {
        fprintf(stderr, "seed appt failed\n");
        exit(2);
    }
    return id;
}

static bool audit_has(FdStore *s, const char *action) {
    char sql[120], out[1024];
    snprintf(sql, sizeof(sql), "SELECT count(*) FROM audit_log WHERE action='%s'", action);
    return fd_store_query(s, sql, true, out, sizeof(out)) == FD_OK && atoi(out + strlen("count(*)\n")) > 0;
}

/* The operations of a list, as the agent hands them on one by one. */
static FdStatus parse_ops(const char *text, FdChatOp *ops, size_t cap, size_t *n, char *err, size_t errcap) {
    size_t at = 0;
    JNode *all = json_parse_at(text, &at);
    bool ok = true;
    *n = 0;
    err[0] = '\0';
    for (size_t i = 0; all && ok && i < all->n_items && *n < cap; i++)
        if ((ok = fd_chat_op(all->items[i], &ops[*n], err, errcap))) (*n)++;
    jnode_free(all);
    return ok ? FD_OK : FD_ERR_ARG;
}

/* Tried out, and nothing of it kept. */
static FdStatus try_op(FdStore *s, const FdChatOp *op, char *err, size_t cap) {
    fd_txn_begin(s);
    const FdStatus st = fd_chat_apply(s, op, "CHAT", err, cap);
    fd_txn_rollback(s);
    return st;
}

/* All or none. */
static FdStatus apply_all(FdStore *s, const FdChatOp *ops, size_t n, const char *who, char *report, size_t cap, size_t *okc) {
    FdStatus st = fd_txn_begin(s);
    *okc = 0;
    for (size_t i = 0; st == FD_OK && i < n; i++) st = fd_chat_apply(s, &ops[i], who, report, cap);
    if (st != FD_OK) { fd_txn_rollback(s); return st; }
    *okc = n;
    return fd_txn_commit(s);
}

/* ------------------------------------------------------------------ */

static void test_parse_ops(void) {
    printf("-- parse_ops --\n");
    FdChatOp ops[FCHAT_MAX_OPS];
    size_t n = 0;
    char err[256];

    CHECK(parse_ops(
              "[{\"op\":\"add_patient\","
              "\"name\":\"New, Person\",\"phone\":\"+1555\",\"dob\":\"1990-"
              "01-02\"}]",
              ops, FCHAT_MAX_OPS, &n, err, sizeof(err)) == FD_OK &&
          n == 1 && ops[0].kind == FCHAT_OP_ADD_PATIENT &&
          strcmp(ops[0].p.name, "New, Person") == 0,
          "a new patient");

    CHECK(parse_ops(
              "[{\"op\":\"set_status\",\"id\":3,\"expect\":{\"name\":\"Doe, "
              "Jane\",\"status\":\"VISIT_BOOKED\"},\"status\":\"ARRIVED\"}]",
              ops, FCHAT_MAX_OPS, &n, err, sizeof(err)) == FD_OK &&
          n == 1 && ops[0].kind == FCHAT_OP_SET_STATUS &&
          ops[0].status == VISIT_ARRIVED && ops[0].expect_status == VISIT_BOOKED,
          "a state by its long name and by its short one");

    CHECK(parse_ops(
              "[{\"op\":\"fly_to_moon\"}]", ops, FCHAT_MAX_OPS, &n, err,
              sizeof(err)) == FD_ERR_ARG && err[0] != '\0',
          "unknown op rejected");

    CHECK(parse_ops(
              "[{\"op\":\"update_patient\",\"id\":1001,\"set\":{\"phone\":"
              "\"+1\"}}]",
              ops, FCHAT_MAX_OPS, &n, err, sizeof(err)) == FD_ERR_ARG &&
          strstr(err, "expect.name") != NULL,
          "mutator without expect.name rejected");

    CHECK(parse_ops(
              "[{\"op\":\"add_appointment\",\"patient_id\":1001,"
              "\"date\":\"2030-13-45\",\"time\":\"09:00\"}]",
              ops, FCHAT_MAX_OPS, &n, err, sizeof(err)) == FD_ERR_ARG,
          "invalid date rejected");
}

static void test_snapshot_phi(FdStore *s) {
    printf("-- snapshot PHI hygiene --\n");
    static char snap[FCHAT_SNAP_CAP + 8192];
    CHECK(fd_chat_build_snapshot(s, snap, sizeof(snap)) == FD_OK,
          "snapshot built");
    CHECK(strstr(snap, "#1001") != NULL &&
              strstr(snap, "Doe, Jane") != NULL,
          "ids and names present");
    CHECK(strstr(snap, "+14155550101") == NULL &&
              strstr(snap, "Penicillin") == NULL,
          "phone and allergies hidden");
}

static void test_validate(FdStore *s, fd_id_t appt_id) {
    printf("-- validate_op --\n");
    char err[256];
    FdChatOp op;
    size_t n = 0;

    /* expect mismatch */
    parse_ops(
        "[{\"op\":\"update_patient\",\"id\":1001,\"expect\":{\"name\":\"WRONG"
        ", Name\"},\"set\":{\"phone\":\"+1\"}}]",
        &op, 1, &n, err, sizeof(err));
    CHECK(n == 1 && try_op(s, &op, err, sizeof(err)) ==
              FD_ERR_ARG,
          "expect.name mismatch rejected");

    /* expect match */
    parse_ops(
        "[{\"op\":\"update_patient\",\"id\":1001,\"expect\":{\"name\":\"Doe, "
        "Jane\"},\"set\":{\"phone\":\"+1 415 555-0199\"}}]",
        &op, 1, &n, err, sizeof(err));
    CHECK(n == 1 && try_op(s, &op, err, sizeof(err)) == FD_OK,
          "expect.name match accepted");

    /* what may be stored about a patient */
    static const struct { const char *set; bool ok; } P[] = {
        { "\"phone\":\"2010\"", false }, { "\"phone\":\"call mum\"", false },
        { "\"dob\":\"8274\"", false },   { "\"dob\":\"2999-01-01\"", false },
        { "\"name\":\"  \"", false },    { "\"dob\":\"1931-02-28\"", true },
        { "\"phone\":\"\"", true },
    };
    for (size_t i = 0; i < sizeof(P) / sizeof(P[0]); i++) {
        char js[200];
        snprintf(js, sizeof(js), "[{\"op\":\"update_patient\",\"id\":1001,"
                 "\"expect\":{\"name\":\"Doe, Jane\"},\"set\":{%s}}]", P[i].set);
        parse_ops(js, &op, 1, &n, err, sizeof(err));
        CHECK(n == 1 && (try_op(s, &op, err, sizeof(err)) == FD_OK)
                            == P[i].ok, P[i].set);
    }

    /* unknown patient */
    parse_ops(
        "[{\"op\":\"delete_patient\",\"id\":9999,\"expect\":{\"name\":\"X\"}}]",
        &op, 1, &n, err, sizeof(err));
    CHECK(n == 1 && try_op(s, &op, err, sizeof(err)) ==
              FD_ERR_NOT_FOUND,
          "missing patient not found");

    /* status already held */
    {
        char jbuf[512];
        snprintf(jbuf, sizeof(jbuf),
                 "[{\"op\":\"set_status\",\"id\":%lld,\"expect\":{\"name\":"
                 "\"Doe, Jane\",\"status\":\"VISIT_BOOKED\"},"
                 "\"status\":\"BOOKED\"}]",
                 (long long)appt_id);
        parse_ops(jbuf, &op, 1, &n, err, sizeof(err));
    }
    CHECK(n == 1 && try_op(s, &op, err, sizeof(err)) ==
              FD_ERR_ARG,
          "no-op status change rejected");

}

static void test_apply(FdStore *s) {
    printf("-- apply_all --\n");
    static char report[2048];
    size_t okc = 0;
    char err[256];
    FdChatOp ops[FCHAT_MAX_OPS];
    size_t n = 0;
    FdChatOp op;

    /* add patient */
    parse_ops(
        "[{\"op\":\"add_patient\",\"name\":\"Chat, Added\",\"phone\":\"+"
        "15550001\",\"dob\":\"1975-06-07\",\"allergies\":\"none\"}]",
        ops, FCHAT_MAX_OPS, &n, err, sizeof(err));
    CHECK(n == 1, "add op parsed");
    CHECK(apply_all(s, ops, n, "CHAT", report, sizeof(report),
                            &okc) == FD_OK &&
          okc == 1,
          "add_patient applies");
    Patient p;
    CHECK(fd_patient_get(s, 1003, &p) == FD_OK &&
          strcmp(p.name, "Chat, Added") == 0,
          "new patient row exists (id 1003)");
    CHECK(audit_has(s, "CHAT_PATIENT_ADD"), "audit CHAT_PATIENT_ADD");

    /* update patient with clear */
    parse_ops(
        "[{\"op\":\"update_patient\",\"id\":1003,\"expect\":{\"name\":\"Chat,"
        " Added\"},\"set\":{\"phone\":\"+15550002\"},\"clear\":[\"dob\"]}]",
        ops, FCHAT_MAX_OPS, &n, err, sizeof(err));
    CHECK(n == 1 &&
          apply_all(s, ops, n, "CHAT", report, sizeof(report),
                            &okc) == FD_OK,
          "update_patient applies");
    CHECK(fd_patient_get(s, 1003, &p) == FD_OK &&
          strcmp(p.phone, "+15550002") == 0 && p.dob[0] == '\0',
          "set phone + clear dob landed");

    /* atomic rollback: [add ok, book conflict] -> nothing applied.
     * The booking conflicts with vapid (op2 prov8 @ T0+86400) seeded in
     * main - same chair AND provider, same 30-minute slot. */
    parse_ops(
        "[{\"op\":\"add_patient\",\"name\":\"Rollback, Probe\"},"
        "{\"op\":\"add_appointment\",\"patient_id\":1001,\"date\":\"2030-"
        "01-02\",\"time\":\"09:00\",\"operatory\":2,\"provider\":8,"
        "\"procedure\":\"D1206\",\"duration_min\":30}]",
        ops, FCHAT_MAX_OPS, &n, err, sizeof(err));
    CHECK(n == 2, "rollback batch parsed");
    FdStatus st = apply_all(s, ops, n, "CHAT", report,
                                    sizeof(report), &okc);
    CHECK(st != FD_OK && okc == 0,
          "conflict rolls the whole batch back");
    CHECK(fd_patient_get(s, 1004, &p) == FD_ERR_NOT_FOUND,
          "rolled-back patient absent");

    /* a booking earlier in a failing batch must go too (nested txn); a patient
     * with a note cannot be deleted */
    CHECK(fd_store_exec(s, "INSERT INTO clinical_notes(patient_id,author,body) "
                        "VALUES(1001,'x','n')", NULL, 0, NULL, err, sizeof(err)) == FD_OK, "a note");
    parse_ops(
        "[{\"op\":\"add_appointment\",\"patient_id\":1001,\"date\":\"2031-"
        "01-02\",\"time\":\"09:00\"},{\"op\":\"delete_patient\",\"id\":1001,"
        "\"expect\":{\"name\":\"Doe, Jane\"}}]",
        ops, FCHAT_MAX_OPS, &n, err, sizeof(err));
    CHECK(apply_all(s, ops, n, "CHAT", report, sizeof(report), &okc) !=
              FD_OK, "book + failing op rejected");
    {
        Appointment left;
        size_t nl = 0;
        fd_appt_list_window(s, 1920000000LL, 1930000000LL, &left, 1, &nl);
        CHECK(nl == 0, "rolled-back booking is really gone");
    }

    /* reschedule onto a taken chair is refused like a new booking */
    {
        fd_id_t aid = seed_appt(s, 1001, 5, 11, 1893488400LL + 604800,
                                "D1110");
        char jbuf[256];
        snprintf(jbuf, sizeof(jbuf),
                 "[{\"op\":\"update_appointment\",\"id\":%lld,\"expect\":{"
                 "\"name\":\"Doe, Jane\"},\"date\":\"2030-01-02\",\"time\":"
                 "\"09:00\",\"operatory\":2}]", (long long)aid);
        parse_ops(jbuf, &op, 1, &n, err, sizeof(err));
        CHECK(apply_all(s, &op, 1, "CHAT", report, sizeof(report),
                                &okc) == FD_ERR_CHAIR_CONFLICT,
              "reschedule double-booking refused");
        CHECK(strstr(report, "next free that day: 09:30"),
              "and the next free time is offered");
        snprintf(jbuf, sizeof(jbuf),
                 "[{\"op\":\"update_appointment\",\"id\":%lld,\"expect\":{"
                 "\"name\":\"Doe, Jane\"},\"operatory\":5}]", (long long)aid);
        parse_ops(jbuf, &op, 1, &n, err, sizeof(err));
        CHECK(try_op(s, &op, err, sizeof(err)) == FD_ERR_ARG,
              "a room the clinic does not have is refused");
    }

    /* an approval belongs to the procedure it was given for */
    {
        fd_id_t aid = seed_appt(s, 1001, 1, 12, 1893488400LL + 864000,
                                "D6010");
        Appointment a;
        fd_appt_get(s, aid, &a);
        a.preauth_approved = a.financial_waiver_signed = true;
        fd_appt_update(s, &a, a.row_version);
        for (int i = 0; i < 2; i++) { /* same code, then another major one */
            char jbuf[256];
            snprintf(jbuf, sizeof(jbuf),
                     "[{\"op\":\"update_appointment\",\"id\":%lld,\"expect\":{"
                     "\"name\":\"Doe, Jane\"},\"procedure\":\"%s\"}]",
                     (long long)aid, i ? "D7240" : "D6010");
            parse_ops(jbuf, &op, 1, &n, err, sizeof(err));
            CHECK(apply_all(s, &op, 1, "CHAT", report, sizeof(report),
                                    &okc) == FD_OK, "procedure change applies");
            fd_appt_get(s, aid, &a);
            CHECK(a.preauth_required && a.preauth_approved == !i &&
                  a.financial_waiver_signed == !i,
                  i ? "a new procedure needs its own approval"
                    : "the same procedure keeps its approval");
        }
    }

    /* FSM-legal status change */
    {
        fd_id_t aid = seed_appt(s, 1001, 3, 9, 1893488400LL + 172800,
                                "D1110");
        char jbuf[512];
        snprintf(jbuf, sizeof(jbuf),
                 "[{\"op\":\"set_status\",\"id\":%lld,\"expect\":{\"name\":"
                 "\"Doe, Jane\",\"status\":\"VISIT_BOOKED\"},"
                 "\"status\":\"ARRIVED\"}]",
                 (long long)aid);
        parse_ops(jbuf, &op, 1, &n, err, sizeof(err));
    }
    CHECK(n == 1 &&
          apply_all(s, &op, 1, "CHAT", report, sizeof(report),
                            &okc) == FD_OK,
          "set_status BOOKED->ARRIVED applies");

    /* FSM-illegal transition rejected (expect.name must match the
     * seeded patient before the edge check fires) */
    {
        fd_id_t aid = seed_appt(s, 1001, 4, 10, 1893488400LL + 259200,
                                "D1120");
        char jbuf[512];
        snprintf(jbuf, sizeof(jbuf),
                 "[{\"op\":\"set_status\",\"id\":%lld,\"expect\":{\"name\":"
                 "\"Doe, Jane\",\"status\":\"VISIT_BOOKED\"},"
                 "\"status\":\"DONE\"}]",
                 (long long)aid);
        parse_ops(jbuf, &op, 1, &n, err, sizeof(err));
    }
    CHECK(n == 1 &&
          apply_all(s, &op, 1, "CHAT", report, sizeof(report),
                            &okc) == FD_ERR_INVALID_TRANSITION,
          "set_status BOOKED->COMPLETED rejected by FSM");

    /* delete guards */
    parse_ops(
        "[{\"op\":\"delete_patient\",\"id\":1001,\"expect\":{\"name\":\"Doe, "
        "Jane\"}}]",
        ops, FCHAT_MAX_OPS, &n, err, sizeof(err));
    CHECK(n == 1 &&
          apply_all(s, ops, n, "CHAT", report, sizeof(report),
                            &okc) == FD_ERR_ARG,
          "delete_patient refused while there are notes");
    {
        Appointment left[8];
        size_t nl = 0;
        fd_appt_list_window(s, 0, 1900000000LL, left, 8, &nl);
        bool still = false;
        for (size_t i = 0; i < nl; i++) still = still || left[i].patient_id == 1001;
        CHECK(still && strstr(report, "REFUSED"), "and the visits are still there");
    }

    parse_ops(
        "[{\"op\":\"delete_patient\",\"id\":1004,\"expect\":{\"name\":\"Nope\"}}]",
        ops, FCHAT_MAX_OPS, &n, err, sizeof(err));
    /* 1004 was rolled back, so this patient does not exist */
    CHECK(n == 1 &&
          apply_all(s, ops, n, "CHAT", report, sizeof(report),
                            &okc) != FD_OK,
          "delete_patient missing id fails");

    /* delete appointment (explicit removal) */
    {
        fd_id_t aid = seed_appt(s, 1002, 1, 7, 1893488400LL + 345600,
                                "D1110");
        char jbuf[512];
        snprintf(jbuf, sizeof(jbuf),
                 "[{\"op\":\"delete_appointment\",\"id\":%lld,"
                 "\"expect\":{\"name\":\"Smith, Alex\"}}]",
                 (long long)aid);
        parse_ops(jbuf, &op, 1, &n, err, sizeof(err));
    }
    CHECK(n == 1 &&
          apply_all(s, &op, 1, "CHAT", report, sizeof(report),
                            &okc) == FD_OK,
          "delete_appointment applies");
    CHECK(audit_has(s, "CHAT_APPT_DELETE"), "audit CHAT_APPT_DELETE");

    /* same-batch reference: add patient + book by name in one txn */
    parse_ops(
        "[{\"op\":\"add_patient\",\"name\":\"Batch, Ref\"},"
        "{\"op\":\"add_appointment\",\"patient_name\":\"Batch, Ref\","
        "\"date\":\"2030-01-03\",\"time\":\"10:00\",\"operatory\":3,"
        "\"provider\":9,\"procedure\":\"D1206\",\"duration_min\":30}]",
        ops, FCHAT_MAX_OPS, &n, err, sizeof(err));
    CHECK(n == 2 &&
          apply_all(s, ops, n, "CHAT", report, sizeof(report),
                            &okc) == FD_OK,
          "same-batch patient_name reference applies");
}

/* ---- damaged on the way: guard.c sees each byte read or written beside a block ---- */
static uint32_t g_seed = 20261229;
static uint32_t dice(uint32_t n) {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed % n;
}

/* A copy of exactly its size, with bytes changed, cut out and doubled. */
static char *spoil(const char *s, size_t *len) {
    size_t n = strlen(s);
    char *b = (char *)malloc(2 * n + 1), *p;
    memcpy(b, s, n);
    for (uint32_t i = dice(4); n > 8 && i; i--) {
        const size_t at = dice((uint32_t)n), l = 1 + dice((uint32_t)(n - at) > 40 ? 40 : (uint32_t)(n - at));
        const uint32_t how = dice(4);
        if (how == 0) { memmove(b + at, b + at + l, n - at - l); n -= l; }
        else if (how == 1 && n + l < 2 * strlen(s)) { memmove(b + at + l, b + at, n - at); n += l; }
        else if (how == 2) b[at] = "\"\\{}[]:,0-9e\n\x80\xF0"[dice(16)];
        else b[at] = (char)dice(256);
    }
    p = (char *)malloc(n + 1);
    memcpy(p, b, n);
    p[n] = '\0';
    free(b);
    *len = n;
    return p;
}

static bool any_tok(void *ud, FdTokKind k, const char *t) { *(size_t *)ud += (size_t)k + (t ? strlen(t) : 0); return true; }

static void test_noise(void) {
    static const char *const WIRE[] = {
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\",\"reasoning_content\":\"so \\ud83e\\uddb7\"}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"<think>a</think>b\"}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"c\",\"function\":{\"name\":\"act\",\"arguments\":\"{\\\"a\\\":\"}}]}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":1,\"function\":{\"arguments\":\"1}\"}}]}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}],\"usage\":{\"prompt_tokens\":3,\"completion_tokens\":4}}\n\n"
        "data: [DONE]\n\n--FDHTTP:200--",
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":5}}}\n\n"
        "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"\"}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"hm\"}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"abc\"}}\n\n"
        "data: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
        "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"t1\",\"name\":\"query\",\"input\":{}}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"sql\\\":\\\"x\\\"}\"}}\n\n"
        "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"},\"usage\":{\"output_tokens\":9}}\n\n"
        "data: {\"type\":\"message_stop\"}\n\n",
        "data: {\"type\":\"transcript.text.delta\",\"delta\":\"good \"}\n\ndata: {\"type\":\"transcript.text.done\",\"text\":\"good day\"}\n\n" };
    static const char TSV[] = "# modality\tpano\t0.98\nroi\tx\ty\tw\th\tq\tfdi\tcls\tcode\tfinding\tp\n"
                              "0\t10\t20\t30\t40\t1\t11\t3\tK02.9\tcaries\t0.91\n1\t1\t2\t3\t4\t4\t48\t5\tK01.1\timpacted\t0.5\n# end";
    static const char DOC[] = "{\"ops\":[{\"op\":\"add\",\"n\":-1.5e3,\"t\":\"a\\ud83e\\uddb7\\n\"},[true,null,[]]],\"x\":\"y\"}";
    printf("[damaged on the way]\n");
    int whole = 0, left = 0;
    for (int i = 0; i < 1500; i++) {
        size_t n, at = 0, seen = 0;
        const int w = i % 3;
        char *b = spoil(WIRE[w], &n), err[80];
        FdStream *s = fd_stream_new((FdWire)w, any_tok, &seen);
        while (at < n) { /* in pieces, each a block of its own */
            const size_t l = 1 + dice(n - at > 90 ? 90 : (uint32_t)(n - at));
            char *piece = (char *)malloc(l);
            memcpy(piece, b + at, l);
            (void)fd_stream_feed(s, piece, l);
            free(piece);
            at += l;
        }
        const size_t cap = 1 + dice(dice(2) ? 60 : 2000);
        char *out = (char *)malloc(cap);
        if (fd_stream_end(s, out, cap, err, sizeof(err)) &&
            (strncmp(out, "{\"content\":[", 12) == 0 || strncmp(out, "{\"choices\":[{\"message", 21) == 0 || strncmp(out, "{\"text", 6) == 0)) {
            size_t p = 0;
            JNode *j = json_parse_at(out, &p);
            if (j && !out[p]) whole++;
            else if (!left++) printf("       %s\n", out);
            jnode_free(j);
        }
        fd_stream_free(s);
        free(out);
        free(b);
    }
    CHECK(whole > 100 && left == 0, "of 1500 damaged answers each one taken for whole is sound JSON");

    int ok = 0;
    for (int i = 0; i < 2000; i++) {
        size_t n, p = 0;
        char *b = spoil(DOC, &n);
        JNode *j = json_parse_at(b, &p);
        if (j) ok += p <= n;
        jnode_free(j);
        const size_t cap = 1 + dice(300);
        char *esc = (char *)malloc(cap);
        if (chat_json_escape(b, esc, cap)) ok += strlen(esc) < cap;
        fd_net_error_text(b, esc, cap);
        free(esc);
        free(b);
    }
    CHECK(ok > 200, "damaged JSON, and texts into places too small for them");

    static FdDiagnosis d;
    int found = 0;
    for (int i = 0; i < 1500; i++) {
        size_t n;
        char *b = spoil(TSV, &n), *t = (char *)malloc(n ? n : 1); /* it need not end in a zero */
        memcpy(t, b, n);
        (void)fd_clinical_parse_tsv(t, n, &d);
        found += d.n_findings;
        for (int k = 0; k < d.n_findings; k++) if (!(d.findings[k].p >= 0 && d.findings[k].p <= 1)) ok = 0;
        free(t);
        free(b);
    }
    CHECK(ok && found > 1000, "damaged findings");
    static const char LATER[] = "# engine\n0\t1\t2\t3\t4\t1\t11\t3\tK02.9\tuntrained\tnan\n";
    CHECK(fd_clinical_parse_tsv(LATER, sizeof(LATER) - 1, &d) == FD_OK && d.n_findings == 1 && !d.untrained_weights &&
          d.findings[0].p >= 0, "each line speaks for itself, and nan is no probability");

    size_t taken = 0;
    for (int i = 0; i < 6000; i++) { /* from the network: any length, any bytes, some of them likely */
        const size_t n = i % 4 == 0 ? FD_NET_APPT_WIRE * (1 + dice(3)) + dice(40) : 1 + dice(200);
        uint8_t *b = (uint8_t *)malloc(n);
        for (size_t k = 0; k < n; k++) b[k] = (uint8_t)(dice(3) ? dice(4) : dice(256));
        NetSnapshotHead h;
        NetCmdType ty;
        NetCmdTransition tr;
        NetCmdInsSet in;
        NetAck ack;
        NetHeader hd;
        const uint8_t *wire = NULL;
        size_t rows = 0;
        const size_t cap = dice(3);
        Appointment *a = (Appointment *)malloc((cap ? cap : 1) * sizeof(*a)), one;
        taken += fd_net_snapshot_decode(b, n, &h, a, cap, &rows) != 0;
        if (rows > cap) taken = 0;
        if (fd_net_cmd_decode((uint8_t)dice(16), b, n, &ty, &tr, &in, &wire) && wire) taken += fd_net_appt_decode(wire, &one);
        taken += fd_net_ack_decode(b, n, &ack);
        char who[8], pin[256], digits[8];
        taken += fd_net_hello_decode(b, n, who, pin, digits);
        if (n >= FD_NET_HEADER) taken += fd_net_decode_header(b, &hd);
        free(a);
        free(b);
    }
    CHECK(taken > 0, "messages of a stranger in the network");
}

static void test_json(void) {
    static const char *const NO[] = { "-inf", "-nan", "-", "[-Infinity]", "-0x", "{\"a\":-nan(1)}" };
    printf("[json]\n");
    for (size_t i = 0; i < sizeof(NO) / sizeof(NO[0]); i++) {
        size_t at = 0;
        JNode *n = json_parse_at(NO[i], &at);
        CHECK(!n || NO[i][at], "what is no number is not taken for one");
        jnode_free(n);
    }
    size_t at = 0;
    JNode *n = json_parse_at("[-1.5e3,\"a\\ud83dz\",\"\\ud83e\\uddb7\"]", &at);
    CHECK(n && n->n_items == 3 && n->items[0]->num == -1500 && strcmp(n->items[1]->s, "a\xEF\xBF\xBDz") == 0 &&
          strcmp(n->items[2]->s, "\xF0\x9F\xA6\xB7") == 0, "half an emoji becomes a sign of its own, a whole one stays");
    jnode_free(n);
    at = 0;
    n = json_parse_at("\"before\\u0000after\"", &at);
    CHECK(n && strcmp(n->s, "before\xEF\xBF\xBD""after") == 0, "a zero in a text does not end it");
    jnode_free(n);

    char out[600], err[100];
    size_t seen = 0;
    static const char TORN[] = "data: {\"choices\":[{\"delta\":{\"content\":\"take 5\"}}]}\n\ndata: {\"choices\":[{\"delta\":{\"con\x01tent\":\"0 mg\"}}]}\n\n"
                               "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n";
    FdStream *s = fd_stream_new(FD_WIRE_OPENAI, any_tok, &seen);
    (void)fd_stream_feed(s, TORN, sizeof(TORN) - 1);
    CHECK(!fd_stream_end(s, out, sizeof(out), err, sizeof(err)), "an answer with an unreadable piece is not taken for whole");
    fd_stream_free(s);
}

int test_chat(void);
int test_chat(void) {
    setenv("TZ", "UTC0", 1); /* the dates below are written in UTC */
    tzset();
    printf("== test_chat ==\n");
    FdStore *s = open_test_store("test_chat.db");

    seed_patient(s, 1001, "Doe, Jane", "+14155550101", "Penicillin");
    seed_patient(s, 1002, "Smith, Alex", "+14155550102", "");
    seed_appt(s, 1001, 1, 7, 1893488400LL, "D1206");

    test_json();
    test_noise();
    test_parse_ops();
    test_snapshot_phi(s);

    /* validate + apply need known appointment ids; seed one more and grab
     * it back via the window list. */
    fd_id_t vapid = seed_appt(s, 1001, 2, 8, 1893488400LL + 86400,
                              "D2740");
    test_validate(s, vapid);
    test_apply(s);

    fd_store_close(s);
    unlink("test_chat.db");
    unlink("test_chat.db-wal");
    unlink("test_chat.db-shm");

    if (g_failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURES\n", g_failures);
    return 1;
}
