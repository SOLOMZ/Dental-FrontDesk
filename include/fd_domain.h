/* fd_domain.h - the clinic's rules: booking without double-booking, the states of
 * visits, insurance and referrals, the pre-authorization stop, the morning queue.
 * Money in int64_t cents, times in int64_t UTC seconds. */
#pragma once

#include "fd_store.h"

typedef enum {
    EXC_INS_UNVERIFIED = 0,   /* visit in 5 days or less, insurance not verified */
    EXC_STALE_VERIFY,         /* checked more than 30 days ago */
    EXC_PREAUTH_PENDING,      /* major procedure in 14 days or less, no approval */
    EXC_REFERRAL_STALLED,     /* out for 5 days or more */
    EXC_STOCK,                /* supplies out, short, low or expiring: one line, entity_id = how many */
    EXC_COPY,                 /* no copy of the clinic on another disk, or an old one */
    EXC_AUTO,                 /* an automated task of the last day that needs somebody: entity_id = its number */
    EXC_KIND_COUNT
} ExceptionKind;

typedef struct {
    ExceptionKind kind;
    fd_id_t       entity_id;   /* appt_id or referral_id */
    fd_utc_t      when_utc;    /* appt start or sent time */
    int           days_out;    /* negative = overdue */
    char          label[96];
} FdExceptionItem;

/* Books if room and provider are free. ins_state becomes
 * INS_TENTATIVE_PENDING_CARD when payer details are missing. */
FdStatus fd_schedule_book(FdStore *store, const Appointment *req, fd_id_t *out_id);

/* The moves the three state machines allow. The transitions make them, with an entry
 * in the audit log. VISIT_IN_CHAIR is refused for a major procedure with neither
 * approved pre-authorization nor signed waiver (FD_ERR_PREAUTH_REQUIRED),
 * VISIT_BOOKED when another visit has taken the slot meanwhile. */
bool fd_visit_can(VisitState from, VisitState to);
bool fd_ins_can(InsuranceState from, InsuranceState to);
bool fd_referral_can(ReferralState from, ReferralState to);
FdStatus fd_visit_transition(FdStore *store, fd_id_t appt, uint32_t ver, VisitState next, const char *actor);
FdStatus fd_ins_transition(FdStore *store, fd_id_t appt, uint32_t ver, InsuranceState next, const char *actor);
FdStatus fd_referral_transition(FdStore *store, fd_id_t referral, uint32_t ver, ReferralState next, const char *actor);
FdStatus fd_coverage_update(FdStore *store, const Coverage *cov, uint32_t ver, const char *actor);

/* What a referral needs now: a text on day 5, a call on day 7, on day 14 (urgent: 7)
 * it goes back to the dentist as at risk. */
typedef struct {
    int         touch_day;   /* 5, 7 or 14; 0 = nothing */
    const char *action;      /* SMS | CALL | AT_RISK */
} ReferralTouch;
ReferralTouch fd_referral_next_touch(const Referral *ref, fd_utc_t now);

/* Less than 48 h before a major procedure that is still not approved. */
bool fd_preauth_stop_due(const Appointment *appt, fd_utc_t now);

/* Everything that needs attention, most urgent first. */
FdStatus fd_build_morning_queue(FdStore *store, fd_utc_t now, FdExceptionItem *out, size_t cap, size_t *n);
