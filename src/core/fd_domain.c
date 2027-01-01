/* fd_domain.c - see fd_domain.h. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "fd_clinic.h"
#include "fd_domain.h"

/* ------------------------- states -------------------------------------- */

/* From each state, the states that may follow. */
#define TO(s) (1u << (s))
static const uint32_t VISIT_NEXT[VISIT_STATE_COUNT] = {
    [VISIT_BOOKED] = TO(VISIT_ARRIVED) | TO(VISIT_NO_SHOW) | TO(VISIT_CANCELED),
    [VISIT_ARRIVED] = TO(VISIT_INTAKE_READY) | TO(VISIT_NO_SHOW) | TO(VISIT_CANCELED),
    [VISIT_INTAKE_READY] = TO(VISIT_IN_CHAIR) | TO(VISIT_NO_SHOW) | TO(VISIT_CANCELED),
    [VISIT_IN_CHAIR] = TO(VISIT_CHECKOUT) | TO(VISIT_NO_SHOW),
    [VISIT_CHECKOUT] = TO(VISIT_COMPLETED),
    [VISIT_NO_SHOW] = TO(VISIT_BOOKED),
    [VISIT_CANCELED] = TO(VISIT_BOOKED),
};
static const uint32_t INS_NEXT[INS_STATE_COUNT] = {
    [INS_UNVERIFIED] = TO(INS_TENTATIVE_PENDING_CARD) | TO(INS_VERIFIED) | TO(INS_INACTIVE_OR_MAXED),
    [INS_TENTATIVE_PENDING_CARD] = TO(INS_VERIFIED) | TO(INS_INACTIVE_OR_MAXED) | TO(INS_UNVERIFIED),
    [INS_VERIFIED] = TO(INS_UNVERIFIED) | TO(INS_INACTIVE_OR_MAXED),
    [INS_INACTIVE_OR_MAXED] = TO(INS_UNVERIFIED) | TO(INS_TENTATIVE_PENDING_CARD),
};
static const uint32_t REF_NEXT[REF_STATE_COUNT] = {
    [REF_DRAFT] = TO(REF_SENT),
    [REF_SENT] = TO(REF_PATIENT_CONTACTED) | TO(REF_BOOKED) | TO(REF_AT_RISK),
    [REF_PATIENT_CONTACTED] = TO(REF_BOOKED) | TO(REF_AT_RISK) | TO(REF_SENT),
    [REF_BOOKED] = TO(REF_OUTCOME_RETURNED) | TO(REF_AT_RISK),
    [REF_AT_RISK] = TO(REF_BOOKED) | TO(REF_PATIENT_CONTACTED),
};

static bool can(const uint32_t *next, int count, int from, int to) {
    return from >= 0 && from < count && to >= 0 && to < count && ((next[from] >> to) & 1u);
}
bool fd_visit_can(VisitState from, VisitState to) { return can(VISIT_NEXT, VISIT_STATE_COUNT, (int)from, (int)to); }
bool fd_ins_can(InsuranceState from, InsuranceState to) { return can(INS_NEXT, INS_STATE_COUNT, (int)from, (int)to); }
bool fd_referral_can(ReferralState from, ReferralState to) { return can(REF_NEXT, REF_STATE_COUNT, (int)from, (int)to); }

/* FD_ERR_* when another visit (not `but`) has the room, or else the provider, at that time. */
static FdStatus slot_free(FdStore *s, const Appointment *a, fd_id_t but) {
    Appointment hit[16];
    size_t n = 0;
    FdStatus st = fd_appt_find_overlaps(s, a, but, hit, 16, &n);
    for (size_t i = 0; i < n && st != FD_ERR_CHAIR_CONFLICT; i++)
        st = hit[i].operatory_id == a->operatory_id ? FD_ERR_CHAIR_CONFLICT : FD_ERR_PROVIDER_OVERLAP;
    return st;
}

FdStatus fd_schedule_book(FdStore *store, const Appointment *req, fd_id_t *out_id) {
    if (req->end_utc <= req->start_utc) return FD_ERR_ARG;
    FdStatus st = fd_txn_begin(store);
    if (st != FD_OK) return st;
    Appointment a = *req;
    Coverage cov;
    *out_id = a.appt_id = 0;
    a.visit_state = VISIT_BOOKED;
    a.ins_state = fd_cov_get(store, a.patient_id, &cov) == FD_OK && cov.member_id[0] && cov.active
                      ? INS_UNVERIFIED : INS_TENTATIVE_PENDING_CARD;
    a.preauth_required = fd_is_major_procedure(a.procedure_code);
    st = slot_free(store, &a, 0);
    if (st == FD_OK) st = fd_appt_insert(store, &a, out_id);
    return fd_txn_end(store, st, "SYSTEM", "BOOK", "book appt=%lld patient=%lld op=%u prov=%u start=%lld code=%s ins=%s "
                      "preauth=%u", (long long)*out_id, (long long)a.patient_id, a.operatory_id, a.provider_id,
                      (long long)a.start_utc, a.procedure_code, fd_ins_state_str(a.ins_state), a.preauth_required);
}

FdStatus fd_visit_transition(FdStore *store, fd_id_t appt, uint32_t ver, VisitState next, const char *actor) {
    Appointment a;
    if ((int)next < 0 || next >= VISIT_STATE_COUNT) return FD_ERR_ARG;
    FdStatus st = fd_appt_get(store, appt, &a);
    if (st != FD_OK) return st;
    if (a.row_version != ver) return FD_ERR_STALE_VERSION;
    const VisitState was = a.visit_state;
    if (!fd_visit_can(was, next)) return FD_ERR_INVALID_TRANSITION;
    if (next == VISIT_IN_CHAIR && a.preauth_required && !a.preauth_approved && !a.financial_waiver_signed)
        return FD_ERR_PREAUTH_REQUIRED;
    if ((st = fd_txn_begin(store)) != FD_OK) return st;
    if (next == VISIT_BOOKED) st = slot_free(store, &a, appt); /* its slot may have been given away */
    a.visit_state = next;
    if (st == FD_OK) st = fd_appt_update(store, &a, ver);
    return fd_txn_end(store, st, actor, "VISIT", "visit appt=%lld %s -> %s ver=%u", (long long)appt,
                      fd_visit_state_str(was), fd_visit_state_str(next), ver);
}

FdStatus fd_ins_transition(FdStore *store, fd_id_t appt, uint32_t ver, InsuranceState next, const char *actor) {
    Appointment a;
    if ((int)next < 0 || next >= INS_STATE_COUNT) return FD_ERR_ARG;
    FdStatus st = fd_appt_get(store, appt, &a);
    if (st != FD_OK) return st;
    if (a.row_version != ver) return FD_ERR_STALE_VERSION;
    const InsuranceState was = a.ins_state;
    if (!fd_ins_can(was, next)) return FD_ERR_INVALID_TRANSITION;
    if ((st = fd_txn_begin(store)) != FD_OK) return st;
    a.ins_state = next;
    return fd_txn_end(store, fd_appt_update(store, &a, ver), actor, "INS", "ins appt=%lld %s -> %s", (long long)appt,
                      fd_ins_state_str(was), fd_ins_state_str(next));
}

FdStatus fd_referral_transition(FdStore *store, fd_id_t referral, uint32_t ver, ReferralState next, const char *actor) {
    Referral r;
    if ((int)next < 0 || next >= REF_STATE_COUNT) return FD_ERR_ARG;
    FdStatus st = fd_ref_get(store, referral, &r);
    if (st != FD_OK) return st;
    if (r.row_version != ver) return FD_ERR_STALE_VERSION;
    const ReferralState was = r.state;
    if (!fd_referral_can(was, next)) return FD_ERR_INVALID_TRANSITION;
    if ((st = fd_txn_begin(store)) != FD_OK) return st;
    r.state = next;
    return fd_txn_end(store, fd_ref_update(store, &r, ver), actor, "REFERRAL", "referral=%lld %s -> %s",
                      (long long)referral, fd_referral_state_str(was), fd_referral_state_str(next));
}

FdStatus fd_coverage_update(FdStore *store, const Coverage *c, uint32_t ver, const char *actor) {
    FdStatus st = fd_txn_begin(store);
    if (st != FD_OK) return st;
    return fd_txn_end(store, fd_cov_upsert(store, c, ver), actor, "COVERAGE", "coverage patient=%lld payer=%s "
                      "active=%u net=%u max=%lld.%02lld ded=%lld.%02lld ref=%s", (long long)c->patient_id, c->payer_name,
                      c->active, c->in_network, (long long)(c->remaining_max_cents / 100),
                      (long long)(c->remaining_max_cents % 100), (long long)(c->remaining_deductible_cents / 100),
                      (long long)(c->remaining_deductible_cents % 100), c->ref_code);
}

ReferralTouch fd_referral_next_touch(const Referral *ref, fd_utc_t now) {
    const int64_t days = (now - ref->sent_utc) / 86400;
    if (ref->sent_utc == 0 || ref->state == REF_BOOKED || ref->state == REF_OUTCOME_RETURNED || days < FD_REFERRAL_DAY5)
        return (ReferralTouch){ 0, "" };
    if (days >= (ref->urgent ? FD_REFERRAL_DAY7 : FD_REFERRAL_DAY14)) return (ReferralTouch){ FD_REFERRAL_DAY14, "AT_RISK" };
    return days >= FD_REFERRAL_DAY7 ? (ReferralTouch){ FD_REFERRAL_DAY7, "CALL" } : (ReferralTouch){ FD_REFERRAL_DAY5, "SMS" };
}

bool fd_preauth_stop_due(const Appointment *a, fd_utc_t now) {
    return a->preauth_required && !a->preauth_approved && !a->financial_waiver_signed && now < a->start_utc &&
           now >= a->start_utc - FD_PREAUTH_STOP_HOURS * 3600;
}

/* ------------------------- morning queue -------------------------------- */

typedef struct { FdExceptionItem *out; size_t cap, *n; } Queue;

static bool sooner(const FdExceptionItem *a, const FdExceptionItem *b) {
    return a->days_out != b->days_out ? a->days_out < b->days_out : a->when_utc < b->when_utc;
}

__attribute__((format(printf, 6, 7)))
static void add(Queue *q, ExceptionKind kind, fd_id_t id, fd_utc_t when, int days, const char *fmt, ...) {
    FdExceptionItem it = { kind, id, when, days, "" };
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(it.label, sizeof(it.label), fmt, ap);
    va_end(ap);
    size_t at = *q->n;
    if (at >= q->cap) { /* full: the least urgent one makes room */
        if (!at || !sooner(&it, &q->out[at - 1])) return;
        at--;
    } else (*q->n)++;
    for (; at > 0 && sooner(&it, &q->out[at - 1]); at--) q->out[at] = q->out[at - 1];
    q->out[at] = it;
}

/* Calendar days on the clinic's clock: 8 am tomorrow is 1, not "in 15 h". */
static int days_until(fd_utc_t when, fd_utc_t now) {
    const int64_t d = fd_local_day(when, 0) - fd_local_day(now, 0);
    return (int)((d + (d < 0 ? -43200 : 43200)) / 86400);
}

/* The day this disk dies, or somebody deletes what is on it: is there a copy elsewhere? "copy_ok" is
 * "when same-disk folder" of the last one that was whole, from copy_tick in fd_tui.c. */
static void add_copy(Queue *q, FdStore *s, fd_utc_t now) {
    char to[256] = "", was[320] = "";
    long long at = 0;
    int same = 0, n = 0;
    Patient p;
    size_t some = 0;
    if (!fd_store_file(s) || fd_setting_get(s, "demo", was, sizeof(was)) || fd_patient_list(s, &p, 1, &some) != FD_OK || !some) return;
    const bool set = fd_setting_get(s, "copy_to", to, sizeof(to)) && to[0];
    const bool made = set && fd_setting_get(s, "copy_ok", was, sizeof(was)) && sscanf(was, "%lld %d %n", &at, &same, &n) == 2 &&
                      strcmp(was + n, to) == 0;
    if (!set) add(q, EXC_COPY, 0, now, 0, "no copy on another disk: if this one dies, everything is lost");
    else if (!made) add(q, EXC_COPY, 0, now, 0, "the copy on another disk has not been made yet");
    else if (same) add(q, EXC_COPY, 0, now, 0, "the second copy is on the same disk as the clinic");
    else if (now - at > 3 * 86400)
        add(q, EXC_COPY, 0, now, 0, "the copy on another disk is %lld days old: is it connected?", (now - at) / 86400);
}

/* Nobody may have been there when it ran. */
static void add_auto(Queue *q, FdStore *s, fd_utc_t now) {
    FdAuto t[64];
    size_t n = 0;
    if (fd_auto_list(s, t, 64, &n) != FD_OK) return;
    for (size_t i = 0; i < n; i++) {
        const bool asks = strcmp(t[i].state, "asks") == 0; /* over the weekend, too */
        const char *const say = asks ? "the agent waits for your OK: %.50s"
            : strcmp(t[i].state, "failed") == 0 ? "automated task, not done: %.50s"
            : strcmp(t[i].state, "time up") == 0 ? "automated task, its time was over: %.50s"
            : strcmp(t[i].state, "missed") == 0 ? "automated task, never begun: %.50s" : NULL;
        if (say && t[i].ran_utc > now - (asks ? 7 : 1) * 86400) add(q, EXC_AUTO, t[i].auto_id, t[i].ran_utc, 0, say, t[i].what);
    }
}

FdStatus fd_build_morning_queue(FdStore *store, fd_utc_t now, FdExceptionItem *out, size_t cap, size_t *n) {
    enum { VISITS = 4096, REFERRALS = 512 }; /* of 15 days: more than 8 rooms can hold */
    Queue q = { out, cap, n };
    size_t count = 0;
    *n = 0;
    union { Appointment a[VISITS]; Referral r[REFERRALS]; } *all = malloc(sizeof(*all));
    if (!all) return FD_ERR_OOM;
    FdStatus st = fd_appt_list_window(store, now - 12 * 3600, now + FD_PREAUTH_WINDOW_DAYS * 86400, all->a, VISITS, &count);
    fd_utc_t next_day = INT64_MIN; /* they come by time: the calendar is asked once a day */
    int days = 0;
    for (size_t i = 0; st == FD_OK && i < count; i++) {
        const Appointment *a = &all->a[i];
        const long long id = (long long)a->appt_id;
        Coverage cov;
        if (a->start_utc >= next_day) {
            next_day = fd_local_day(a->start_utc, 1);
            days = days_until(a->start_utc, now);
        }
        if (a->visit_state >= VISIT_COMPLETED) continue; /* over, not come or cancelled */
        if (a->ins_state != INS_VERIFIED && days <= FD_VERIFY_WINDOW_DAYS)
            add(&q, EXC_INS_UNVERIFIED, id, a->start_utc, days, "appt %lld: insurance %s (%+dd)", id,
                fd_ins_state_str(a->ins_state), days);
        if (fd_cov_get(store, a->patient_id, &cov) == FD_OK && cov.last_verified_utc > 0) {
            const long long age = (now - cov.last_verified_utc) / 86400;
            if (age > FD_STALE_VERIFY_DAYS)
                add(&q, EXC_STALE_VERIFY, id, a->start_utc, days, "appt %lld: verification stale (%lldd old)", id, age);
        }
        if (a->preauth_required && !a->preauth_approved && days <= FD_PREAUTH_WINDOW_DAYS)
            add(&q, EXC_PREAUTH_PENDING, id, a->start_utc, days, "appt %lld: preauth pending, %s code=%s (%+dd)", id,
                fd_preauth_stop_due(a, now) ? "48H-STOP" : "waiting", a->procedure_code, days);
    }
    if (st == FD_OK) st = fd_ref_list_stalled(store, now - FD_REFERRAL_DAY5 * 86400, all->r, REFERRALS, &count);
    for (size_t i = 0; st == FD_OK && i < count; i++) {
        const Referral *r = &all->r[i];
        const ReferralTouch t = fd_referral_next_touch(r, now);
        if (t.touch_day)
            add(&q, EXC_REFERRAL_STALLED, r->referral_id, r->sent_utc, -(int)((now - r->sent_utc) / 86400),
                "referral %lld (%s%s): day %d -> %s", (long long)r->referral_id, r->specialty, r->urgent ? ", urgent" : "",
                t.touch_day, t.action);
    }
    free(all);
    if (st != FD_OK) return st;
    char stock[sizeof(out->label)];
    const int low = fd_stock_summary(store, stock, sizeof(stock));
    if (low > 0) add(&q, EXC_STOCK, low, now, 0, "%s", stock);
    add_copy(&q, store, now);
    add_auto(&q, store, now);
    return FD_OK;
}
