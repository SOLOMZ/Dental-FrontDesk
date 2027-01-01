/*
 * fd_types.h - Fixed-width IDs, cents, UTC epochs, and shared enums.
 *
 * Rules:
 *  - Monetary values are int64_t minor units (cents). Never float/double.
 *  - Timestamps are int64_t UTC Unix seconds; conversion to clinic-local
 *    time happens exclusively at the UI boundary.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int64_t fd_id_t;     /* Patient / appointment / referral ids       */
typedef int64_t fd_cents_t;  /* Money in minor units (cents), exact ints   */
typedef int64_t fd_utc_t;    /* UTC Unix seconds                           */

/* ------------------------- Visit lifecycle FSM ------------------------- */
typedef enum {
    VISIT_BOOKED = 0,
    VISIT_ARRIVED,
    VISIT_INTAKE_READY,
    VISIT_IN_CHAIR,
    VISIT_CHECKOUT,
    VISIT_COMPLETED,
    VISIT_NO_SHOW,
    VISIT_CANCELED,
    VISIT_STATE_COUNT
} VisitState;

/* ----------------------- Insurance verification FSM --------------------- */
typedef enum {
    INS_UNVERIFIED = 0,
    INS_TENTATIVE_PENDING_CARD,
    INS_VERIFIED,
    INS_INACTIVE_OR_MAXED,
    INS_STATE_COUNT
} InsuranceState;

/* --------------------------- Referral FSM ------------------------------ */
typedef enum {
    REF_DRAFT = 0,
    REF_SENT,
    REF_PATIENT_CONTACTED,
    REF_BOOKED,
    REF_OUTCOME_RETURNED,
    REF_AT_RISK,
    REF_STATE_COUNT
} ReferralState;

/* ----------------------------- Status codes ----------------------------- */
typedef enum {
    FD_OK = 0,
    FD_ERR_CHAIR_CONFLICT,
    FD_ERR_PROVIDER_OVERLAP,
    FD_ERR_INVALID_TRANSITION,
    FD_ERR_PREAUTH_REQUIRED,
    FD_ERR_STALE_VERSION,
    FD_ERR_STORAGE,
    FD_ERR_NOT_FOUND,
    FD_ERR_ARG,
    FD_ERR_OOM,
    FD_ERR_DENIED           /* a wrong PIN, password or code of the phone */
} FdStatus;

/* The clinic's wall clock (the computer's time zone), for the UI boundary. */
/* "2026-03-02","09:30" -> UTC; -1 when no such date or time exists. */
fd_utc_t    fd_local_utc(const char *ymd, const char *hm);
/* Midnight of t's local day, plus days. */
fd_utc_t    fd_local_day(fd_utc_t t, int days);
/* strftime on the local clock; returns out. */
const char *fd_local_fmt(fd_utc_t t, const char *fmt, char *out, size_t cap);

const char *fd_status_str(FdStatus s);
const char *fd_visit_state_str(VisitState s);
const char *fd_ins_state_str(InsuranceState s);
const char *fd_referral_state_str(ReferralState s);

/* Procedure classes that trigger mandatory pre-authorization (SOP §2). */
bool fd_is_major_procedure(const char *procedure_code);

/* text contains part, ignoring ASCII case; an empty part always matches. */
bool fd_has(const char *text, const char *part);

/* Days constants from the SOP / escalation matrix. */
#define FD_PREAUTH_STOP_HOURS 48
#define FD_REFERRAL_DAY5 5
#define FD_REFERRAL_DAY7 7
#define FD_REFERRAL_DAY14 14
#define FD_VERIFY_WINDOW_DAYS 5
#define FD_PREAUTH_WINDOW_DAYS 14
#define FD_STALE_VERIFY_DAYS 30