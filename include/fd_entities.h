/*
 * fd_entities.h - Domain entity structs shared by the domain core and the
 * store. Flat, POD, pointer-free layouts (fixed char arrays) so
 * rows can be memcpy'd across process boundaries without padding leaks.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "fd_types.h"

typedef struct {
    fd_id_t       appt_id;
    fd_id_t       patient_id;
    uint32_t      operatory_id;
    uint32_t      provider_id;
    fd_utc_t      start_utc;
    fd_utc_t      end_utc;
    fd_cents_t    est_patient_cents;
    VisitState    visit_state;
    InsuranceState ins_state;
    bool          preauth_required;
    bool          preauth_approved;
    bool          financial_waiver_signed; /* SOP §2: 48-hour hard-stop escape */
    char          procedure_code[16];      /* CDT-style code, e.g. "D6050"     */
    uint32_t      row_version;             /* Optimistic lock for multi-desk   */
} Appointment;

typedef struct {
    fd_id_t patient_id;
    char    name[64];
    char    phone[24];
    char    dob[16];        /* ISO yyyy-mm-dd */
    char    allergies[128];
} Patient;

typedef struct {
    fd_id_t    patient_id;
    char       payer_name[48];
    char       member_id[32];
    char       group_id[32];
    uint16_t   plan_year;
    bool       active;
    bool       in_network;
    fd_cents_t remaining_max_cents;
    fd_cents_t remaining_deductible_cents;
    uint16_t   waiting_period_days;
    fd_utc_t   last_verified_utc;   /* 0 = never */
    char       ref_code[32];        /* portal/rep reference for audit     */
    uint32_t   row_version;
} Coverage;

typedef struct {
    fd_id_t       referral_id;
    fd_id_t       patient_id;
    char          specialty[32];    /* e.g. "endodontics"                 */
    ReferralState state;
    fd_utc_t      sent_utc;         /* 0 = not sent yet                   */
    fd_utc_t      last_touch_utc;
    bool          urgent;           /* endo pain, lesion, surgical extr   */
    char          notes[160];
    uint32_t      row_version;
} Referral;

typedef struct {
    fd_id_t  job_id;
    uint8_t  kind;                  /* 1 = EDI eligibility, 2 = SMS       */
    fd_id_t  appt_id;
    char     payload[256];
    uint32_t attempts;
    int32_t  backoff_s;             /* exponential backoff                */
    fd_utc_t next_attempt_utc;
} OutboxJob;