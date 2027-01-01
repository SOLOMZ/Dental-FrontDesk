/*
 * fd_seed.c - Seed a demo clinic day into the SQLite store so fd_tui and
 * fd_morning_queue have realistic data: patients, coverage (some stale,
 * some inactive), appointments across the visit/insurance FSMs, referrals
 * at different cadence ages, and queued outbox jobs.
 *
 * Usage: fd_seed [--db path] [--force]
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "fd_clinic.h"
#include "fd_domain.h"
#include "fd_vault.h"

#define T0 ((fd_utc_t)(time(NULL) / 3600 * 3600)) /* today, hour-aligned UTC */

static void put_patient(FdStore *s, fd_id_t id, const char *name, const char *phone, const char *dob,
                        const char *allergies) {
    Patient p;
    memset(&p, 0, sizeof(p));
    p.patient_id = id;
    snprintf(p.name, sizeof(p.name), "%s", name);
    snprintf(p.phone, sizeof(p.phone), "%s", phone);
    snprintf(p.dob, sizeof(p.dob), "%s", dob);
    snprintf(p.allergies, sizeof(p.allergies), "%s", allergies);
    if (fd_patient_upsert(s, &p) != FD_OK) fprintf(stderr, "seed: patient %lld failed\n", (long long)id);
}

static void put_coverage(FdStore *s, fd_id_t pid, const char *payer,
                         const char *member, bool active, bool in_network,
                         fd_cents_t max_cents, int verified_age_days) {
    Coverage c;
    memset(&c, 0, sizeof(c));
    c.patient_id = pid;
    snprintf(c.payer_name, sizeof(c.payer_name), "%s", payer);
    snprintf(c.member_id, sizeof(c.member_id), "%s", member);
    c.plan_year = 2026;
    c.active = active;
    c.in_network = in_network;
    c.remaining_max_cents = max_cents;
    c.remaining_deductible_cents = 5000;
    c.last_verified_utc = verified_age_days >= 0 ? T0 - (fd_utc_t)verified_age_days * 86400 : 0;
    snprintf(c.ref_code, sizeof(c.ref_code), "PORTAL-%05d", (int)(pid % 100000));
    fd_cov_upsert(s, &c, 0);
}

static fd_id_t put_appt(FdStore *s, fd_id_t pid, uint32_t op, uint32_t prov,
                        int hour_off, int dur_min, fd_cents_t est, const char *code) {
    Appointment a;
    memset(&a, 0, sizeof(a));
    a.patient_id = pid;
    a.operatory_id = op;
    a.provider_id = prov;
    a.start_utc = T0 + (fd_utc_t)hour_off * 3600;
    a.end_utc = a.start_utc + (fd_utc_t)dur_min * 60;
    a.est_patient_cents = est;
    snprintf(a.procedure_code, sizeof(a.procedure_code), "%s", code);
    fd_id_t id = 0;
    if (fd_schedule_book(s, &a, &id) != FD_OK) {
        fprintf(stderr, "seed: appt pid=%lld op=%u h=%d failed\n", (long long)pid, op, hour_off);
        return 0;
    }
    return id;
}

int main(int argc, char **argv) {
    const char *db = "demo.db"; /* never the clinic's own by default */
    bool force = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) db = argv[++i];
        else if (strcmp(argv[i], "--force") == 0) force = true;
        else {
            fprintf(stderr, "fd_seed [--db demo.db] [--force]\n");
            return 2;
        }
    }
    if (!force && access(db, F_OK) == 0) {
        fprintf(stderr, "fd_seed: %s exists; --force replaces it and every "
                "record in it with demo data\n", db);
        return 1;
    }
    if (access(db, F_OK) == 0) { /* --force is for made-up clinics, not for somebody's real one */
        char v[8];
        FdStore *was = fd_vault_sealed(db) ? NULL : fd_store_sqlite_open(db);
        Patient p;
        size_t n = 1;
        const bool ours = was && (fd_setting_get(was, "demo", v, sizeof(v)) || (fd_patient_list(was, &p, 1, &n) == FD_OK && n == 0));
        fd_store_close(was);
        if (!ours) {
            fprintf(stderr, "fd_seed: %s is no demo clinic: it stays as it is\n", db);
            return 1;
        }
    }
    unlink(db);
    /* Also drop stale WAL/SHM sidecars so a fresh DB never reopens them. */
    {
        char side[512];
        snprintf(side, sizeof(side), "%s-wal", db);
        unlink(side);
        snprintf(side, sizeof(side), "%s-shm", db);
        unlink(side);
    }

    FdStore *s = fd_store_sqlite_open(db);
    if (!s) {
        fprintf(stderr, "fd_seed: cannot open %s\n", db);
        return 1;
    }

    /* Patients & coverage. */
    put_patient(s, 1001, "Doe, Jane", "+14155550101", "1980-05-04", "Penicillin");
    put_coverage(s, 1001, "Delta Care PPO", "MEM-774120", true, true,
                 135000, 2); /* verified recently */

    put_patient(s, 1002, "Smith, Alex", "+14155550102", "1975-11-23", "");
    put_coverage(s, 1002, "MetLife", "MEM-EXP-00912", false, false, 0,
                 45); /* inactive + stale */

    put_patient(s, 1003, "Rojas, Maria", "+14155550103", "1992-02-17", "Latex");
    put_coverage(s, 1003, "Cigna DPPO", "MEM-55201", true, true, 85000, 33);

    put_patient(s, 1004, "Kim, David", "+14155550104", "1968-08-09", "");
    /* no coverage on file -> tentative pending card */

    put_patient(s, 1005, "New, Patient", "+14155550105", "2001-01-30", "");
    put_coverage(s, 1005, "Aetna", "MEM-31887", true, true, 200000, 1);

    /* Appointments across the day. */
    fd_id_t a1 = put_appt(s, 1001, 1, 7, 0, 60, 12500, "D1110");   /* hygiene */
    fd_id_t a2 = put_appt(s, 1002, 1, 7, 1, 90, 0, "D6050");       /* implant crown: preauth */
    fd_id_t a3 = put_appt(s, 1003, 2, 8, 2, 60, 4500, "D2740");    /* crown, unverified (stale cov) */
    fd_id_t a4 = put_appt(s, 1004, 2, 8, 3, 45, 0, "D1206");       /* no coverage */
    fd_id_t a5 = put_appt(s, 1005, 3, 9, 4, 120, 0, "D4260");      /* perio surgery: preauth */
    fd_id_t a6 = put_appt(s, 1001, 4, 10, 5, 30, 2500, "D0120");   /* recall, chair 4 */

    /* Drive a few visit states for a lively board. */
    Appointment got;
    if (a1 && fd_appt_get(s, a1, &got) == FD_OK) {
        Appointment u = got;
        u.visit_state = VISIT_ARRIVED;
        fd_appt_update(s, &u, got.row_version);
    }
    if (a6 && fd_appt_get(s, a6, &got) == FD_OK) {
        Appointment u = got;
        u.visit_state = VISIT_BOOKED;
        fd_appt_update(s, &u, got.row_version);
    }

    /* Referrals at different cadence ages. */
    struct { fd_id_t pid; const char *spec; ReferralState st; int age_d; bool urgent; }
    refs[] = {
        {1002, "endodontics",   REF_SENT,             6, true},
        {1003, "oral_surgery",  REF_PATIENT_CONTACTED, 8, false},
        {1004, "periodontics",  REF_SENT,            15, false},
        {1005, "endodontics",   REF_BOOKED,           3, false},
    };
    for (size_t i = 0; i < sizeof(refs) / sizeof(refs[0]); i++) {
        Referral r;
        memset(&r, 0, sizeof(r));
        r.patient_id = refs[i].pid;
        snprintf(r.specialty, sizeof(r.specialty), "%s", refs[i].spec);
        r.state = refs[i].st;
        r.sent_utc = T0 - (fd_utc_t)refs[i].age_d * 86400;
        r.urgent = refs[i].urgent;
        snprintf(r.notes, sizeof(r.notes), "HIPAA packet complete");
        fd_id_t rid = 0;
        fd_ref_insert(s, &r, &rid);
    }

    /* Outbox jobs pending drain. */
    fd_outbox_enqueue(s, 1, a3, "EDI270 eligibility appt=3 patient=1003");
    fd_outbox_enqueue(s, 2, a4, "SMS insurance card upload link appt=4");

    /* A few audit entries so the chain is visible. */
    fd_audit_append(s, "SEED", "BOOT", "demo clinic day seeded");
    fd_setting_set(s, "demo", "1"); /* nobody in it is real: no password needed */

    (void)a2; (void)a5;
    printf("seeded %s (T0=%lld)\n", db, (long long)T0);
    fd_store_close(s);
    return 0;
}