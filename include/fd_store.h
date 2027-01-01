/* fd_store.h - the clinic's records in one SQLite file (WAL).
 *
 * Never open the file over SMB/NFS. Writes that must hold together run between
 * fd_txn_begin (BEGIN IMMEDIATE) and fd_txn_end, so two receptionists grabbing the
 * same slot get one booking and one FD_ERR_CHAIR_CONFLICT. Lists fill out[cap] and
 * set *n. Changing a record needs the row_version that was read (ver); if somebody
 * was faster: FD_ERR_STALE_VERSION. */
#pragma once

#include "fd_entities.h"
#include "fd_json.h"

typedef struct FdStore {
    struct sqlite3      *db;
    struct sqlite3_stmt *stamp, *ready[4]; /* compiled once, used for every look at one record */
    FdStr                seen;    /* fd_store_watch: "action table rowid" lines */
    int                  depth;   /* transactions begun inside one another */
    char                 user[8]; /* signed-in initials, added to every audit actor: "DESK/JD"; "" = none */
    char                 nuke[7]; /* fd_nuke_arm: the code that counts now, "" = none, */
    int64_t              nuke_end; /* and until when */
    bool                 net;     /* fd_server: wrong PINs there do not keep the desk waiting */
    int                  tries;   /* fd_staff_sign: wrong ones that the file could not take, */
    int64_t              tries_end; /* and until when to wait */
} FdStore;

/* Opens or creates the file, checks it and upgrades older ones. NULL (and the
 * reason on stderr) when it is damaged or from a newer program. An encrypted one
 * asks for its password in the terminal, or takes FD_DB_PASSWORD: fd_vault.h. */
const char *fd_sql_path(const char *path, char abs[768]); /* as sqlite can open it */
FdStore *fd_store_sqlite_open(const char *path);
void     fd_store_close(FdStore *store);
/* The same file once more, for another thread, and only to read: SQLite itself
 * refuses every write through it. NULL for a database in memory. */
FdStore *fd_store_reader(FdStore *store);
/* Path of the database file, NULL for one in memory. */
const char *fd_store_file(FdStore *store);

/* NAME in the folder of the clinic's file. False: it is not in a file, or the path is too long. */
bool fd_store_beside(FdStore *store, const char *name, char *out, size_t cap);

FdStatus fd_txn_begin(FdStore *s);
FdStatus fd_txn_commit(FdStore *s);
void     fd_txn_rollback(FdStore *s);
/* The last step of a change: with st FD_OK it is saved together with its entry in the
 * audit log, otherwise all of it is rolled back and st comes back. */
FdStatus fd_txn_end(FdStore *s, FdStatus st, const char *actor, const char *action, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

FdStatus fd_appt_insert(FdStore *s, const Appointment *a, fd_id_t *id);
FdStatus fd_appt_get(FdStore *s, fd_id_t id, Appointment *out);
FdStatus fd_appt_update(FdStore *s, const Appointment *a, uint32_t ver);
/* Visits in the same room or with the same person at that time, but not visit `but`. */
FdStatus fd_appt_find_overlaps(FdStore *s, const Appointment *a, fd_id_t but, Appointment *out, size_t cap, size_t *n);
FdStatus fd_appt_list_window(FdStore *s, fd_utc_t from, fd_utc_t to, Appointment *out, size_t cap, size_t *n);

FdStatus fd_cov_get(FdStore *s, fd_id_t patient, Coverage *out);
FdStatus fd_cov_upsert(FdStore *s, const Coverage *c, uint32_t ver); /* ver 0: there is none yet */

FdStatus fd_ref_insert(FdStore *s, const Referral *r, fd_id_t *id);
FdStatus fd_ref_get(FdStore *s, fd_id_t id, Referral *out);
FdStatus fd_ref_update(FdStore *s, const Referral *r, uint32_t ver);
FdStatus fd_ref_list_stalled(FdStore *s, fd_utc_t cutoff, Referral *out, size_t cap, size_t *n);
FdStatus fd_ref_list_all(FdStore *s, Referral *out, size_t cap, size_t *n);

FdStatus fd_patient_get(FdStore *s, fd_id_t id, Patient *out);
FdStatus fd_patient_upsert(FdStore *s, const Patient *p);
FdStatus fd_patient_next_id(FdStore *s, fd_id_t *id);
FdStatus fd_patient_list(FdStore *s, Patient *out, size_t cap, size_t *n);
/* Inside a transaction. A visit takes its messages along; a patient the visits
 * (*out_visits = how many), insurance, referrals, recalls and tasks. FD_ERR_ARG
 * while there are bills, claims, notes, treatments or charts: roll back. */
FdStatus fd_appt_delete(FdStore *s, fd_id_t id);
FdStatus fd_patient_delete(FdStore *s, fd_id_t id, int *out_visits);

/* What still has to be sent. A failed try waits longer each time. */
FdStatus fd_outbox_enqueue(FdStore *s, uint8_t kind, fd_id_t appt, const char *payload);
FdStatus fd_outbox_list(FdStore *s, OutboxJob *out, size_t cap, size_t *n);
FdStatus fd_outbox_complete(FdStore *s, fd_id_t job, bool success);

/* The audit log only grows, and every entry carries the hash of the one before:
 * SHA-256(prev|time|actor|action|detail). */
FdStatus fd_audit_append(FdStore *s, const char *actor, const char *action, const char *detail);
FdStatus fd_audit_verify_chain(FdStore *s, bool *ok);
