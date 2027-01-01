/* fd_chat.c - changes to patients and appointments that a model or a person asks
 * for, and the way to the models. See fd_chat.h; the curl child process and the
 * event stream are in fd_net.c, the built-in model in fd_llm.c. */
#define _POSIX_C_SOURCE 200809L

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "fd_chat.h"
#include "fd_clinic.h"
#include "fd_domain.h"
#include "fd_host.h"
#include "fd_llm.h"

bool fd_chat_sbadd(char *out, size_t cap, size_t *n, const char *fmt, ...) {
    if (*n >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    const int w = vsnprintf(out + *n, cap - *n, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= cap - *n) return false;
    *n += (size_t)w;
    return true;
}

/* ------------------------- one operation ------------------------------- */

__attribute__((format(printf, 4, 5)))
static FdStatus no(FdStatus st, char *err, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
    return st;
}
#define SAY(...) (no(FD_ERR_ARG, err, cap, __VA_ARGS__) == FD_OK) /* false */

/* The names of the states and what people call them; -1 = no such state. */
static int visit_state(const char *s) {
    static const struct { const char *name; VisitState st; } ALSO[] = {
        { "WAITING", VISIT_BOOKED }, { "SCHEDULED", VISIT_BOOKED }, { "INTAKE", VISIT_INTAKE_READY },
        { "IN CHAIR", VISIT_IN_CHAIR }, { "SEATED", VISIT_IN_CHAIR }, { "DONE", VISIT_COMPLETED },
        { "FINISHED", VISIT_COMPLETED }, { "NOSHOW", VISIT_NO_SHOW }, { "CANCELLED", VISIT_CANCELED },
        { "CANCEL", VISIT_CANCELED } };
    const char *bare = s + (strncasecmp(s, "VISIT_", 6) == 0 ? 6 : 0);
    for (int i = 0; i < VISIT_STATE_COUNT; i++) if (strcasecmp(bare, fd_visit_state_str((VisitState)i)) == 0) return i;
    for (size_t i = 0; i < sizeof(ALSO) / sizeof(ALSO[0]); i++) if (strcasecmp(s, ALSO[i].name) == 0) return (int)ALSO[i].st;
    return -1;
}

static bool str_field(const JNode *o, const char *key, char *dst, size_t size, bool needed, char *err, size_t cap) {
    const JNode *v = jd_get(o, key);
    dst[0] = '\0';
    if (!v || v->type == JJ_NULL)
        return !needed || SAY("op '%s' missing required field '%s'", jd_get(o, "op")->s, key);
    if (!jd_is_str(v)) return SAY("field '%s' must be a string", key);
    if (strlen(v->s) >= size) return SAY("field '%s' too long (max %zu)", key, size - 1);
    snprintf(dst, size, "%s", v->s);
    return true;
}

/* A whole number from lo to hi; *dst stays as it is when there is none. */
static bool num_field(const JNode *o, const char *key, double lo, double hi, const char *wrong, int64_t *dst,
                      char *err, size_t cap) {
    const JNode *v = jd_get(o, key);
    double d;
    if (!v || v->type == JJ_NULL) return true;
    if (!jd_as_num(v, &d)) return SAY("field '%s' must be a number", key);
    if (!(d >= lo && d <= hi) || d != (double)(int64_t)d) return SAY("field '%s' %s", key, wrong); /* 7.9 is not number 7 */
    *dst = (int64_t)d;
    return true;
}

static const struct { const char *name; size_t at, size; } PERSON[] = { /* bit i of set_fields and clear_fields */
    #define P(f) { #f, offsetof(Patient, f), sizeof(((Patient *)0)->f) }
    P(name), P(phone), P(dob), P(allergies)
    #undef P
};
enum { PERSON_N = 4 };

bool fd_chat_op(const JNode *o, FdChatOp *op, char *err, size_t cap) {
    static const char *const KIND[] = { "add_patient", "add_appointment", "update_patient", "delete_patient",
        "update_appointment", "set_status", "delete_appointment" };
    static const char WHOLE[] = "must be a whole number";
    char word[32];
    memset(op, 0, sizeof(*op));
    op->est_dollars = op->status = op->expect_status = -1;
    if (!str_field(o, "op", word, sizeof(word), true, err, cap)) return false;
    while (op->kind < FCHAT_OPS && strcmp(word, KIND[op->kind]) != 0) op->kind++;
    if (op->kind == FCHAT_OPS) return SAY("unknown op '%s'", word);
    const bool change = op->kind >= FCHAT_OP_UPDATE_PATIENT, add_visit = op->kind == FCHAT_OP_ADD_APPT;
    const JNode *id = jd_get(o, "id");
    if (change && (!id || id->type == JJ_NULL)) return SAY("op requires 'id'");
    if (!num_field(o, "id", 0, 9.2e18, "out of range", &op->id, err, cap) ||
        !num_field(o, "patient_id", 0, 9.2e18, "out of range", &op->patient_id, err, cap)) return false;
    if (add_visit) {
        if (!str_field(o, "patient_name", op->p.name, sizeof(op->p.name), false, err, cap)) return false;
        if (!op->patient_id && !op->p.name[0]) return SAY("add_appointment needs patient_id or patient_name");
    }
    if (op->kind == FCHAT_OP_ADD_PATIENT || op->kind == FCHAT_OP_UPDATE_PATIENT) {
        const JNode *set = jd_get(o, "set"), *clear = jd_get(o, "clear");
        const bool flat = change && !set && !clear; /* the new values beside the rest: "name" then says who it is */
        if (flat) set = o;
        for (int from = 0; from < 2; from++) { /* the operation itself, then its "set" */
            for (int i = 0; i < PERSON_N; i++) {
                const JNode *v = jd_get(set, PERSON[i].name);
                if (from && (!v || (flat && !i) || v->type == JJ_NULL)) continue; /* null is no order to clear */
                if (from) op->set_fields |= 1u << i;
                if (!str_field(from ? set : o, PERSON[i].name, (char *)&op->p + PERSON[i].at, PERSON[i].size,
                               !from && !i && !change, err, cap)) return false;
            }
        }
        for (size_t k = 0; clear && clear->type == JJ_ARR && k < clear->n_items; k++) {
            const JNode *it = clear->items[k];
            int i = 0;
            if (!jd_is_str(it)) return SAY("clear entries must be strings");
            while (i < PERSON_N && strcmp(it->s, PERSON[i].name) != 0) i++;
            if (i == PERSON_N) return SAY("cannot clear '%s'", it->s);
            op->clear_fields |= 1u << i;
        }
        if (change && !op->set_fields && !op->clear_fields) return SAY("update_patient needs a 'set' or 'clear' block");
    }
    if (add_visit || op->kind == FCHAT_OP_UPDATE_APPT) {
        const JNode *est = jd_get(o, "est_dollars");
        double d = -1;
        if (!str_field(o, "date", op->date, sizeof(op->date), add_visit, err, cap) ||
            !str_field(o, "time", op->time_, sizeof(op->time_), add_visit, err, cap)) return false;
        if (op->date[0] && fd_local_utc(op->date, "12:00") == -1) return SAY("date must be yyyy-mm-dd");
        if (op->time_[0] && fd_local_utc("2026-01-15", op->time_) == -1) return SAY("time must be HH:MM (24h)");
        if (!num_field(o, "duration_min", INT_MIN, INT_MAX, WHOLE, &op->duration_min, err, cap) ||
            !num_field(o, "operatory", INT_MIN, INT_MAX, WHOLE, &op->operatory, err, cap) ||
            !num_field(o, "provider", INT_MIN, INT_MAX, WHOLE, &op->provider, err, cap) ||
            !str_field(o, "procedure", op->procedure, sizeof(op->procedure), false, err, cap)) return false;
        if (est && est->type != JJ_NULL && (!jd_as_num(est, &d) || !(d > -9e15 && d < 9e15)))
            return SAY("est_dollars must be a number");
        if (d != (double)(int64_t)d) return SAY("est_dollars must be whole dollars");
        op->est_dollars = (int64_t)d;
    }
    if (op->kind == FCHAT_OP_SET_STATUS) {
        if (!str_field(o, "status", word, 24, true, err, cap)) return false;
        if ((op->status = visit_state(word)) < 0)
            return SAY("unknown status '%s' (use VISIT_* names or Waiting / In Chair / Done / Cancelled)", word);
    }
    const JNode *expect = jd_get(o, "expect"), *name = jd_get(expect, "name"), *status = jd_get(expect, "status");
    if (jd_is_str(name)) {
        if (strlen(name->s) >= sizeof(op->expect_name)) return SAY("expect.name too long");
        snprintf(op->expect_name, sizeof(op->expect_name), "%s", name->s);
    }
    if (jd_is_str(status) && (op->expect_status = visit_state(status->s)) < 0)
        return SAY("expect.status unknown '%s'", status->s);
    return !change || jd_is_str(name) ||
           SAY("op '%s' must carry expect.name: add patient_name, the patient it is for", KIND[op->kind]);
}

/* What may be stored about a patient; empty phone and dob mean unknown. */
static bool person_ok(const char *name, const char *phone, const char *dob, char *err, size_t cap) {
    size_t digits = 0;
    for (const char *p = phone; *p; p++) digits += *p >= '0' && *p <= '9';
    if (name[strspn(name, " ")] == '\0') return SAY("a patient needs a name");
    const fd_utc_t born = dob[0] ? fd_local_utc(dob, "12:00") : 0;
    if (dob[0] && born == -1) return SAY("dob must be yyyy-mm-dd");
    if (born > time(NULL) + 86400) return SAY("dob is in the future");
    if (phone[0] && (digits < 5 || digits > 15 || phone[strspn(phone, "+0123456789 -().x/")]))
        return SAY("phone needs 5 to 15 digits, like 555-0100");
    return true;
}

/* The numbers a booking or a change to one may carry (0 = not given). */
static bool visit_ok(FdStore *store, const FdChatOp *op, char *err, size_t cap) {
    const int rooms = fd_room_count(store);
    if (op->duration_min != 0 && (op->duration_min < 5 || op->duration_min > 480)) return SAY("duration_min must be 5..480");
    if (op->operatory < 0 || op->operatory > rooms) return SAY("operatory must be 1..%d", rooms);
    if (op->provider < 0) return SAY("provider must be >= 1");
    if (op->est_dollars < -1 || op->est_dollars > 1000000) return SAY("est_dollars must be 0..1000000");
    if (op->date[0] && op->time_[0] && fd_local_utc(op->date, op->time_) == -1) /* clocks going forward */
        return SAY("no such date and time");
    return true;
}

/* Refuses a taken slot, saying what is in the way and when it is free again. */
static FdStatus slot(FdStore *store, Appointment a, char *err, size_t cap) {
    Appointment hit;
    size_t hits = 0;
    const fd_utc_t len = a.end_utc - a.start_utc, day_end = fd_local_day(a.start_utc, 1);
    FdStatus st = fd_appt_find_overlaps(store, &a, a.appt_id, &hit, 1, &hits);
    if (st != FD_OK || hits == 0) return st;
    if (!a.appt_id && hit.patient_id == a.patient_id && hit.start_utc == a.start_utc)
        return no(FD_ERR_CHAIR_CONFLICT, err, cap, "this visit is booked already: appointment #%lld, the same patient at the same time",
                  (long long)hit.appt_id);
    const bool chair = hit.operatory_id == a.operatory_id;
    const long long who = (long long)hit.appt_id;
    for (int i = 0; i < 200 && st == FD_OK && hits > 0; i++) {
        a.start_utc = hit.end_utc;
        a.end_utc = a.start_utc + len;
        st = fd_appt_find_overlaps(store, &a, a.appt_id, &hit, 1, &hits);
    }
    char at[16], then[48] = "";
    if (st == FD_OK && hits == 0 && a.end_utc <= day_end)
        snprintf(then, sizeof(then), ", next free that day: %s", fd_local_fmt(a.start_utc, "%H:%M", at, sizeof(at)));
    snprintf(err, cap, "REFUSED: %s %u is taken then by appointment #%lld%s", chair ? "operatory" : "provider",
             chair ? a.operatory_id : a.provider_id, who, then);
    return chair ? FD_ERR_CHAIR_CONFLICT : FD_ERR_PROVIDER_OVERLAP;
}

/* The patient that a new visit is for: by number, by exact name, or both alike. The
 * name of one added earlier in the same list counts, too. */
static FdStatus whose(FdStore *store, const FdChatOp *op, fd_id_t *id, char *err, size_t cap) {
    Patient p[2] = { { 0 } };
    const char *name = op->p.name;
    size_t n = 0;
    FdStatus st = *id ? fd_patient_get(store, *id, p) : FD_OK;
    if (st != FD_OK) return no(st, err, cap, "patient #%lld not found", (long long)*id);
    if (!name[0] || (*id && strcmp(p[0].name, name) == 0)) return FD_OK;
    const Patient other = p[0];
    if ((st = fd_patient_find(store, name, true, p, 2, &n)) != FD_OK) return st;
    if (n == 0) return no(FD_ERR_NOT_FOUND, err, cap, "no patient named '%s'", name);
    if (n > 1) return no(FD_ERR_ARG, err, cap, "several patients are named '%s' - use patient_id", name);
    if (*id) return no(FD_ERR_ARG, err, cap, "patient #%lld is %.60s, not %.60s", (long long)*id, other.name, name);
    *id = p[0].patient_id;
    return FD_OK;
}

FdStatus fd_chat_apply(FdStore *store, const FdChatOp *op, const char *actor, char *err, size_t cap) {
    static const char *const DID[FCHAT_OPS] = { "CHAT_PATIENT_ADD", "CHAT_BOOK", "CHAT_PATIENT_UPDATE",
        "CHAT_PATIENT_DELETE", "CHAT_APPT_UPDATE", NULL, "CHAT_APPT_DELETE" }; /* fd_visit_transition writes its own */
    const long long id = (long long)op->id;
    const bool person = op->kind <= FCHAT_OP_DELETE_PATIENT;
    char det[256] = "";
    Patient p = { 0 };
    Appointment a = { 0 };
    FdStatus st = FD_OK;
    err[0] = '\0';
    if (op->kind >= FCHAT_OP_UPDATE_PATIENT) { /* the record, and is it the one that was meant? */
        st = person ? fd_patient_get(store, op->id, &p) : fd_appt_get(store, op->id, &a);
        if (st == FD_ERR_NOT_FOUND) snprintf(err, cap, "%s #%lld not found", person ? "patient" : "appointment", id);
        if (st != FD_OK) return st;
        if (!person && fd_patient_get(store, a.patient_id, &p) != FD_OK) snprintf(p.name, sizeof(p.name), "?");
        if (strcmp(op->expect_name, p.name) != 0) {
            if (!person) return no(FD_ERR_ARG, err, cap, "expect.name mismatch: appointment belongs to '%s'", p.name);
            size_t n = 0;
            fd_chat_sbadd(err, cap, &n, "expect.name mismatch: record is '%s'", p.name);
            if (op->kind == FCHAT_OP_UPDATE_PATIENT) fd_chat_sbadd(err, cap, &n, ", ops say '%s'", op->expect_name);
            return FD_ERR_ARG;
        }
    }
    switch (op->kind) {
        case FCHAT_OP_ADD_PATIENT:
            p = op->p;
            if (!person_ok(p.name, p.phone, p.dob, err, cap)) return FD_ERR_ARG;
            st = fd_patient_next_id(store, &p.patient_id);
            if (st == FD_OK) st = fd_patient_upsert(store, &p);
            snprintf(det, sizeof(det), "add patient id=%lld", (long long)p.patient_id);
            snprintf(err, cap, "patient #%lld added (%s)", (long long)p.patient_id, p.name);
            break;
        case FCHAT_OP_UPDATE_PATIENT:
            for (int i = 0; i < PERSON_N; i++) {
                char *f = (char *)&p + PERSON[i].at;
                if (op->set_fields >> i & 1u) memcpy(f, (const char *)&op->p + PERSON[i].at, PERSON[i].size);
                if (op->clear_fields >> i & 1u) f[0] = '\0';
            }
            /* what was there before may be as it is */
            if (!person_ok(p.name, op->set_fields & FCHAT_F_PHONE ? op->p.phone : "",
                           op->set_fields & FCHAT_F_DOB ? op->p.dob : "", err, cap)) return FD_ERR_ARG;
            st = fd_patient_upsert(store, &p);
            snprintf(det, sizeof(det), "update patient #%lld set=%02x clear=%02x", id, op->set_fields, op->clear_fields); /* no names: the log is kept for good */
            snprintf(err, cap, "patient #%lld updated (%s)", id, p.name);
            break;
        case FCHAT_OP_DELETE_PATIENT: {
            int visits = 0;
            st = fd_patient_delete(store, op->id, &visits);
            if (st == FD_ERR_ARG)
                return no(st, err, cap, "REFUSED: this patient has bills, claims, notes, treatments or charts. Those are kept, "
                           "so the patient cannot be deleted");
            snprintf(det, sizeof(det), "delete patient #%lld visits=%d", id, visits);
            snprintf(err, cap, "patient #%lld deleted (%s), visits: %d", id, p.name, visits);
            break;
        }
        case FCHAT_OP_ADD_APPT:
            a.patient_id = op->patient_id;
            if (!op->p.name[0]) st = whose(store, op, &a.patient_id, err, cap);
            if (st != FD_OK) return st;
            if (!op->date[0] || !op->time_[0]) return no(FD_ERR_ARG, err, cap, "add_appointment needs date and time");
            if (!visit_ok(store, op, err, cap)) return FD_ERR_ARG;
            if (op->p.name[0] && (st = whose(store, op, &a.patient_id, err, cap)) != FD_OK) return st;
            a.operatory_id = op->operatory ? (uint32_t)op->operatory : 1;
            a.provider_id = (uint32_t)(op->provider ? op->provider : fd_default_provider(store));
            a.start_utc = fd_local_utc(op->date, op->time_);
            a.end_utc = a.start_utc + (op->duration_min ? op->duration_min : 30) * 60;
            a.est_patient_cents = op->est_dollars > 0 ? op->est_dollars * 100 : 0;
            snprintf(a.procedure_code, sizeof(a.procedure_code), "%s", op->procedure[0] ? op->procedure : "D0120");
            st = fd_schedule_book(store, &a, &a.appt_id);
            if (st == FD_ERR_CHAIR_CONFLICT || st == FD_ERR_PROVIDER_OVERLAP) return slot(store, a, err, cap);
            snprintf(det, sizeof(det), "book appt #%lld patient=#%lld %s %s op=%u prov=%u %s", (long long)a.appt_id,
                     (long long)a.patient_id, op->date, op->time_, a.operatory_id, a.provider_id, a.procedure_code);
            char day[24]; /* a wrong date shows by its day */
            snprintf(err, cap, "appointment #%lld booked (%s %s, %s, op%u prov%u, %s)", (long long)a.appt_id, op->date, op->time_,
                      fd_local_fmt(a.start_utc, "%A", day, sizeof(day)),
                      a.operatory_id, a.provider_id, a.procedure_code);
            break;
        case FCHAT_OP_UPDATE_APPT: {
            fd_utc_t len = a.end_utc - a.start_utc;
            if (!op->date[0] && !op->time_[0] && op->duration_min <= 0 && op->operatory <= 0 && op->provider <= 0 &&
                !op->procedure[0] && op->est_dollars < 0)
                return no(FD_ERR_ARG, err, cap, "update_appointment has no changes (set date/time/duration_min/operatory/provider/procedure/"
                           "est_dollars)");
            if (!visit_ok(store, op, err, cap)) return FD_ERR_ARG;
            if (op->date[0] || op->time_[0]) { /* one of them alone: the other stays */
                char was_on[24], was_at[16];
                a.start_utc = fd_local_utc(op->date[0] ? op->date : fd_local_fmt(a.start_utc, "%Y-%m-%d", was_on, sizeof(was_on)),
                                           op->time_[0] ? op->time_ : fd_local_fmt(a.start_utc, "%H:%M", was_at, sizeof(was_at)));
                len = len < 300 ? 1800 : len / 60 * 60;
            }
            a.end_utc = a.start_utc + (op->duration_min ? op->duration_min * 60 : len);
            if (op->operatory) a.operatory_id = (uint32_t)op->operatory;
            if (op->provider) a.provider_id = (uint32_t)op->provider;
            if (op->est_dollars >= 0) a.est_patient_cents = op->est_dollars * 100;
            if (a.visit_state != VISIT_CANCELED && a.visit_state != VISIT_NO_SHOW &&
                (st = slot(store, a, err, cap)) != FD_OK) return st;
            if (op->procedure[0] && strcmp(op->procedure, a.procedure_code) != 0) {
                snprintf(a.procedure_code, sizeof(a.procedure_code), "%s", op->procedure);
                a.preauth_required = fd_is_major_procedure(a.procedure_code);
                a.preauth_approved = a.financial_waiver_signed = false; /* they were given for the old one */
            }
            st = fd_appt_update(store, &a, a.row_version);
            snprintf(det, sizeof(det), "update appt #%lld ver %u->%u", id, a.row_version, a.row_version + 1);
            snprintf(err, cap, "appointment #%lld updated (ver %u->%u)", id, a.row_version, a.row_version + 1);
            break;
        }
        case FCHAT_OP_SET_STATUS: {
            const char *now = fd_visit_state_str(a.visit_state), *next = fd_visit_state_str((VisitState)op->status);
            if (op->expect_status >= 0 && op->expect_status != (int)a.visit_state)
                return no(FD_ERR_ARG, err, cap, "expect.status mismatch: appointment is %s", now);
            if (op->status == (int)a.visit_state) return no(FD_ERR_ARG, err, cap, "appointment is already %s", now);
            st = fd_visit_transition(store, op->id, a.row_version, (VisitState)op->status, actor);
            if (st == FD_ERR_PREAUTH_REQUIRED)
                return no(st, err, cap, "REFUSED: %s needs an approved pre-auth or signed financial waiver (SOP 48h hard stop)", next);
            if (st == FD_ERR_INVALID_TRANSITION) return no(st, err, cap, "REFUSED: %s -> %s is not a legal transition", now, next);
            if (st == FD_ERR_CHAIR_CONFLICT || st == FD_ERR_PROVIDER_OVERLAP) return slot(store, a, err, cap);
            snprintf(err, cap, "appt #%lld: %s -> %s", id, now, next);
            break;
        }
        default:
            st = fd_appt_delete(store, op->id);
            snprintf(det, sizeof(det), "delete appt #%lld patient=#%lld %s op=%u", id, (long long)a.patient_id,
                     a.procedure_code, a.operatory_id);
            snprintf(err, cap, "appointment #%lld deleted (%s)", id, p.name);
    }
    if (st == FD_OK && DID[op->kind]) st = fd_audit_append(store, actor, DID[op->kind], det);
    if (st != FD_OK) err[0] = '\0';
    return st;
}

FdStatus fd_chat_build_snapshot(FdStore *store, char *out, size_t cap) {
    Patient pats[64], p;
    Appointment appts[96];
    size_t n = 0, np = 0, na = 0;
    const fd_utc_t now = time(NULL);
    out[0] = '\0';
    fd_chat_sbadd(out, cap, &n, "CURRENT DATA (authoritative - copy ids and values from here; never guess):\n"
                  "PATIENTS (id, name only - PHI hidden): ");
    fd_patient_list(store, pats, 64, &np);
    for (size_t i = 0; i < np; i++)
        if (!fd_chat_sbadd(out, cap, &n, "#%lld %s; ", (long long)pats[i].patient_id, pats[i].name)) break;
    fd_appt_list_window(store, now - 12 * 3600, now + 7 * 86400, appts, 96, &na);
    fd_chat_sbadd(out, cap, &n, "\nAPPOINTMENTS (clinic time, -12h..+7d): %zu shown\n", na);
    for (size_t i = 0; i < na; i++) {
        const Appointment *a = &appts[i];
        char at[24];
        if (!fd_chat_sbadd(out, cap, &n, "  #%lld patient=#%lld (%s) %s op=%u prov=%u %s %s\n", (long long)a->appt_id,
                           (long long)a->patient_id, fd_patient_get(store, a->patient_id, &p) == FD_OK ? p.name : "?",
                           fd_local_fmt(a->start_utc, "%Y-%m-%dT%H:%M", at, sizeof(at)), a->operatory_id, a->provider_id,
                           a->procedure_code, fd_visit_state_str(a->visit_state))) break;
    }
    return FD_OK;
}

/* ------------------------- the models ----------------------------------- */

/* The way of writing goes by the address: .../chat/completions is OpenAI's, any
 * other Anthropic's. An own model name: "openai:NAME". */
static const struct { const char *name, *url, *model; } PRESET[] = {
    { "built-in", FD_LLM_URL, "automatic" },
    { "claude", "https://api.anthropic.com/v1/messages", "claude-opus-5-6" },
    { "openai", "https://api.openai.com/v1/chat/completions", "gpt-4o-mini" },
    { "ollama", "http://127.0.0.1:11434/v1/chat/completions", "local" },
    { "llama.cpp", "http://127.0.0.1:8080/v1/chat/completions", "local" },
    { "lmstudio", "http://127.0.0.1:1234/v1/chat/completions", "local" },
    { "vllm", "http://127.0.0.1:8000/v1/chat/completions", "local" },
    { "host", FD_HOST_URL, "automatic" },
};
enum { PRESETS = sizeof(PRESET) / sizeof(PRESET[0]) };

void fd_chat_preset_list(char buf[], size_t cap) {
    size_t n = 0;
    for (int k = 0; k < PRESETS; k++) fd_chat_sbadd(buf, cap, &n, "%s%s", k ? ", " : "", PRESET[k].name);
    fd_chat_sbadd(buf, cap, &n, " (default: built-in, local)");
}

FdStatus fd_chat_llm_resolve(const char *spec, FdChatLlm *out) {
    const char *s = spec && spec[0] ? spec : "built-in", *colon = strchr(s, ':'), *model = NULL;
    const bool url = strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0;
    memset(out, 0, sizeof(*out));
    if (url) {
        for (const char *p = s; *p; p++) if (*p < 0x21 || *p > 0x7E || *p == '"' || *p == '\'') return FD_ERR_ARG;
        snprintf(out->url, sizeof(out->url), "%s", s);
        model = strstr(s, "api.openai.com") ? "gpt-4o-mini" : strstr(s, "api.anthropic.com") ? "claude-opus-5-6" : "local";
    }
    const size_t len = colon ? (size_t)(colon - s) : strlen(s);
    for (int k = 0; !model && k < PRESETS; k++) {
        if (strlen(PRESET[k].name) != len || strncasecmp(PRESET[k].name, s, len) != 0) continue;
        snprintf(out->url, sizeof(out->url), "%s", PRESET[k].url);
        model = PRESET[k].model;
    }
    if (!model) return FD_ERR_NOT_FOUND;
    snprintf(out->model, sizeof(out->model), "%s", model);
    out->anthropic = strstr(out->url, "/chat/completions") == NULL;
    if (url || !colon) return FD_OK;
    char *to = fd_llm_is(out) ? out->file : fd_host_is(out) ? out->host : out->model;
    const size_t cap = fd_llm_is(out) ? sizeof(out->file) : fd_host_is(out) ? sizeof(out->host) : sizeof(out->model);
    if (strlen(colon + 1) >= cap) return FD_ERR_ARG;
    snprintf(to, cap, "%s", colon + 1);
    if (fd_llm_is(out)) fd_llm_name(out);
    return FD_OK;
}

bool fd_chat_llm_is_local(const FdChatLlm *llm) {
    /* Ollama names the models that it only passes on: gpt-oss:120b-cloud */
    const size_t n = strlen(llm->model);
    const bool passed_on = n > 6 && strcasecmp(llm->model + n - 5, "cloud") == 0 && strchr(":-", llm->model[n - 6]);
    return fd_host_is(llm) || llm->pin[0] || (fd_url_here(llm->url) && !passed_on);
}

void fd_chat_env_key(FdChatLlm *llm) {
    const char *k = NULL;
    /* Vendor keys go to their own host only, never to a custom URL. */
    if (strncmp(llm->url, "https://api.anthropic.com/", 26) == 0) {
        k = getenv("ANTHROPIC_API_KEY");
    } else if (strncmp(llm->url, "https://api.openai.com/", 23) == 0) {
        k = getenv("OPENAI_API_KEY");
    }
    if (!k || !k[0]) k = getenv("FD_CHAT_KEY");
    snprintf(llm->api_key, sizeof(llm->api_key), "%s", k ? k : "");
}

static bool stream_on(void *ud, const char *p, size_t n) {
    return fd_stream_feed((FdStream *)ud, p, n);
}

/* Ctrl+X, too: where Ollama on this computer passes a model on, fd_curl sees only an address that is here. */
static bool stream_out(void *ud, const char *p, size_t n) { return !fd_offline() && stream_on(ud, p, n); }

/* *rc is curl's exit code, or the HTTP status when that is 400 or more. */
static FdStatus complete(const FdChatLlm *llm, const char *request_json,
                         FdTokOn on, void *ud, char *out, size_t cap,
                         char *err, size_t errcap, int *curl_rc) {
    /* Local models can spend minutes loading weights before the first word. */
    const long timeout = (llm->timeout_s > 0) ? llm->timeout_s : 300;

    if (fd_offline() && fd_url_here(llm->url) && !fd_chat_llm_is_local(llm)) {
        snprintf(err, errcap, FD_OFF_TEXT);
        return FD_ERR_ARG;
    }
    if (llm->api_key[0] && strncmp(llm->url, "https://", 8) != 0 && !fd_url_here(llm->url)) {
        snprintf(err, errcap, "refusing to send an API key over plain http to %.100s - use https", llm->url);
        return FD_ERR_ARG;
    }
    for (const char *p = llm->api_key; *p; p++) {
        if ((unsigned char)*p < 0x21u || (unsigned char)*p > 0x7Eu) {
            snprintf(err, errcap, "API key contains an invalid character");
            return FD_ERR_ARG;
        }
    }
    FdStream *s = fd_stream_new(llm->anthropic ? FD_WIRE_ANTHROPIC : FD_WIRE_OPENAI, on, ud);
    if (!s) {
        snprintf(err, errcap, "out of memory");
        return FD_ERR_OOM;
    }
    FdStr cfg = { 0 };
    char tmp[320], most[24], idle[24];
    if (llm->api_key[0]) {
        snprintf(tmp, sizeof(tmp), llm->anthropic ? "x-api-key: %s" : "Authorization: Bearer %s",
                 llm->api_key);
        fd_curl_opt(&cfg, "header", tmp);
    }
    fd_curl_opt(&cfg, "data-raw", request_json);
    fd_curl_pin(&cfg, llm->pin);
    fd_curl_direct(&cfg, llm->url);
    /* The limit is on silence. A slow model that is still writing may finish;
     * the total only stops one that never does. */
    snprintf(idle, sizeof(idle), "%ld", timeout);
    snprintf(most, sizeof(most), "%ld", timeout * 6);
    const char *av[24];
    size_t n = 0;
    static const char *const A[] = { "-s", "-S", "-N", "--connect-timeout", "8",
        "--speed-limit", "1", "-X", "POST", "-H", "Content-Type: application/json",
        "-w", FD_NET_STATUS };
    for (size_t i = 0; i < sizeof(A) / sizeof(A[0]); i++) av[n++] = A[i];
    av[n++] = "--speed-time";
    av[n++] = idle;
    av[n++] = "--max-time";
    av[n++] = most;
    if (llm->anthropic) {
        av[n++] = "-H";
        av[n++] = "anthropic-version: 2026-10-21";
    }
    av[n++] = "--config";
    av[n++] = "-";
    av[n++] = llm->url;
    av[n] = NULL;

    char detail[512];
    FdStatus st = FD_ERR_ARG;
    const int rc = fd_curl(av, &cfg, fd_chat_llm_is_local(llm) ? stream_on : stream_out, s, detail, sizeof(detail));
    *curl_rc = rc;
    if (rc != 0) {
        fd_curl_why(rc, llm->url, timeout, detail, err, errcap);
    } else if (fd_stream_end(s, out, cap, err, errcap)) {
        if (fd_stream_http(s) >= 400) {
            char why[256];
            fd_net_error_text(out, why, sizeof(why));
            snprintf(err, errcap, "server returned HTTP %d from %.60s: %.160s",
                     fd_stream_http(s), llm->url, why);
            *curl_rc = fd_stream_http(s);
        } else if (!out[0]) {
            snprintf(err, errcap, "empty response from %s", llm->url);
        } else {
            st = FD_OK;
        }
    }
    fd_stream_free(s);
    return st;
}

FdStatus fd_chat_llm_complete(const FdChatLlm *llm, const char *request_json,
                              FdTokOn on, void *ud, char *out, size_t cap, char *err, size_t errcap) {
    int rc = 0;
    if (!llm || !request_json || !out || cap == 0 || !err) return FD_ERR_ARG;
    err[0] = '\0';
    out[0] = '\0';
    FdChatLlm run = *llm;
    run.eyes = strstr(request_json, "\"image_url\"") != NULL; /* within a text the quotes would have a \ */
    if (fd_llm_is(llm) && !fd_llm_ready(&run, &run, on, ud, err, errcap)) return FD_ERR_ARG;
    FdStatus st = FD_ERR_ARG;
    if (!fd_host_is(llm)) {
        /* A service that is busy, or out of reach for a moment, gets three more
         * tries, after 2, 4 and 8 s; none of these come once it has begun to answer.
         * ponytail: its own Retry-After is not read. */
        static const int BUSY[] = { 408, 429, 500, 502, 503, 504, 529, 6, 7, 35, 52 };
        for (int wait = 2;; wait *= 2) {
            bool busy = false;
            st = complete(&run, request_json, on, ud, out, cap, err, errcap, &rc);
            for (size_t i = 0; i < sizeof(BUSY) / sizeof(BUSY[0]); i++) busy = busy || rc == BUSY[i];
            if (st == FD_OK || !busy || wait > 8 || strstr(err, "quota") || fd_chat_llm_is_local(llm)) return st;
            for (int i = 0; i < wait * 10; i++) {
                nanosleep(&(struct timespec){ 0, 100000000 }, NULL);
                if (on && !on(ud, FD_TOK_WAIT, "")) return st; /* a person has enough */
            }
        }
    }
    for (int again = 0; again < 2; again++) {
        FdHost h;
        if (!fd_host_ready(llm->host, again, &h, err, errcap)) return FD_ERR_ARG;
        snprintf(run.url, sizeof(run.url), "%s" FD_HOST_CHAT, h.base);
        snprintf(run.api_key, sizeof(run.api_key), "%s", h.key);
        snprintf(run.pin, sizeof(run.pin), "%s", h.pin);
        const time_t t0 = time(NULL);
        st = complete(&run, request_json, on, ud, out, cap, err, errcap, &rc);
        /* It may have another address since: that shows at once. */
        if (rc != 6 && rc != 7 && rc != 35 && rc != 90 && !(rc == 28 && time(NULL) - t0 < 15)) break;
    }
    return st;
}
