/* fd_clinic.h - whole-clinic tables behind the agent and the perio tab.
 *
 * Integrity lives in the schema (STRICT tables, CHECKs, foreign keys), so
 * one generic writer covers treatments, ledger, claims, notes, recalls,
 * tasks, inventory and perio instead of a struct for each.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fd_json.h"
#include "fd_store.h"

/* A named SQL parameter (":name" in the statement). t: n=null i=int r=real
 * s=text. Parameters the statement names but the caller omits bind NULL. */
typedef struct {
    const char *name;
    char        t;
    int64_t     i;
    double      r;
    const char *s;
} FdBind;
#define FD_I(name, v) { name, 'i', v, 0, NULL }
#define FD_S(name, v) { name, 's', 0, 0, v }
#define BINDS(...) (const FdBind[]){ __VA_ARGS__ }, sizeof((const FdBind[]){ __VA_ARGS__ }) / sizeof(FdBind)

/* Run one write statement. FD_ERR_NOT_FOUND when no row was touched;
 * constraint failures come back as FD_ERR_ARG with SQLite's reason. */
FdStatus fd_store_exec(FdStore *store, const char *sql, const FdBind *b,
                       size_t n, int64_t *last_id, char *err, size_t errcap);

/* Run one untrusted read-only SELECT; "a|b\n1|2\n" text into out.
 * Allow-listed tables only, row/size/work capped. contact=false refuses the
 * phone/dob/allergy/member-id columns (an error, never a silent NULL). */
FdStatus fd_store_query(FdStore *store, const char *sql, bool contact,
                        char *out, size_t cap);

/* A number that differs once anything in the database has changed, whichever
 * program did it. Costs microseconds, reads no table. */
uint64_t fd_store_stamp(FdStore *store);

/* Between watch(true) and watch(false) the store notes every row that changes,
 * by triggers as well. changes() appends those since the last call to out in
 * words, "    stock Gloves: qty 14 -> 12", and is false when they do not fit.
 * The first new row is left out: the operation itself describes it. */
void fd_store_watch(FdStore *store, bool on);
bool fd_store_changes(FdStore *store, char *out, size_t cap, size_t *n);

/* The program's own lists: columns split by \x1f, rows by \n, header first,
 * only rows containing `find`. *cut = the buffer was too small for them all. */
FdStatus fd_store_rows(FdStore *store, const char *sql, const char *find,
                       char *out, size_t cap, bool *cut);

/* Small key/value settings table (never holds API keys). */
bool fd_setting_get(FdStore *store, const char *key, char *out, size_t cap);
void fd_setting_set(FdStore *store, const char *key, const char *val);

/* How often people here asked each model; the nth in that order, from 0. */
void fd_used_add(FdStore *store, const char *model);
bool fd_used_most(FdStore *store, int nth, char *out, size_t cap);

/* Patients by name (exact, or part of it ignoring case), phone or id. */
FdStatus fd_patient_find(FdStore *store, const char *text, bool exact,
                         Patient *out, size_t cap, size_t *n);

/* The patient before (dir < 0) or after id, wrapping; 0 = no patients. */
fd_id_t fd_patient_step(FdStore *store, fd_id_t id, int dir);

/* ---- stock ------------------------------------------------------------ */
typedef struct {
    char    item[64], category[32], unit[24], supplier[48], expires[12];
    char    level[8];   /* OUT | SHORT | LOW | OK (rule: view stock_status) */
    char    note[128];  /* what to do about it, "" when all is well */
    int64_t qty, reorder_at, target, order_qty, used_30d, booked_14d;
    int64_t days_left;  /* at the recent rate of use, -1 = not known */
    int64_t cost_cents;
} FdStockItem;

/* Most urgent first. alerts: only what is out, short, low or expiring. */
FdStatus fd_stock_list(FdStore *store, bool alerts, FdStockItem *out,
                       size_t cap, size_t *n);
/* "Gloves M OUT; Lidocaine 2% LOW"; returns how many items need attention. */
int  fd_stock_summary(FdStore *store, char *out, size_t cap);
/* "Gloves M: 3 box left. LOW, ..."; false and similar names if not stocked. */
bool fd_stock_line(FdStore *store, const char *item, char *out, size_t cap);

/* ---- automated tasks ---------------------------------------------------
 * What the agent is to do at a set time, as if somebody typed it then: src/tui/parts/auto.c. */
typedef struct {
    fd_id_t  auto_id;
    char     what[256];
    fd_utc_t due_utc;   /* the next time, 0 = not again */
    int      minutes;   /* as long as it may take; after that it does not begin any more either */
    int      every;     /* days until the next time: 0 = once, 1, 7 */
    fd_utc_t ran_utc;   /* the last time */
    char     state[16]; /* and what came of it: started, asks, done, stopped, time up, failed, missed */
} FdAuto;
/* A new one with number 0. The rest of an old one stays as it is. */
FdStatus fd_auto_save(FdStore *store, const FdAuto *t);
FdStatus fd_auto_delete(FdStore *store, fd_id_t id);
/* What is due next comes first. */
FdStatus fd_auto_list(FdStore *store, FdAuto *out, size_t cap, size_t *n);
/* After now, at the same time of the day as due. 0 = not again. */
fd_utc_t fd_auto_next(fd_utc_t due, int every, fd_utc_t now);
/* One that is due, for this program alone; out has the time that it was meant for. What could not begin
 * while there was time is entered as missed. */
bool     fd_auto_take(FdStore *store, fd_utc_t now, FdAuto *out);
void     fd_auto_end(FdStore *store, fd_id_t id, const char *state, const char *said);
void     fd_auto_said(FdStore *store, fd_id_t id, char *out, size_t cap); /* the last answer */

/* Who a booking goes to when nobody is named: the first provider, else 1. */
int fd_default_provider(FdStore *store);
/* Treatment rooms: setting "rooms", 1-8, 4 unless changed. */
int fd_room_count(FdStore *store);

/* A consistent copy in one file, safe while the program runs. */
FdStatus fd_store_backup(FdStore *store, const char *path, char *err,
                         size_t cap);
/* backups/frontdesk-DATE.db beside the database: once a day, newest 14 kept.
 * now = one more at this moment, with the time in its name, never removed.
 * err gets the reason, or the name of the file that was written. */
FdStatus fd_store_daily_backup(FdStore *store, bool now, char *err, size_t cap);
/* Of the daily copies of db in this folder only the newest 14 stay. */
void fd_store_newest(const char *dir, const char *db);
/* Puts a backup in place of db_path; the present file is set aside. No other
 * FrontDesk program may be running. */
struct sqlite3;
/* A packed copy (fd_vault_pack), opened with fd_vault_unpack, becomes the clinic's file, the
 * same way: the present one is set aside. Closes from. fits: before anybody closes anything;
 * n = how many patients and visits are in it. */
bool     fd_store_fits(struct sqlite3 *from, long long n[2], char *err, size_t cap);
FdStatus fd_store_import(const char *db_path, struct sqlite3 *from, char *err, size_t cap);
FdStatus fd_store_restore(const char *db_path, const char *from, char *err,
                          size_t cap);
/* The file and its daily copies, see fd_vault.h. OK with something in err: the
 * clinic is encrypted, but not every old copy. */
FdStatus fd_store_encrypt(FdStore *store, const char *password, char *err, size_t cap);
FdStatus fd_store_decrypt(FdStore *store, char *err, size_t cap);

/* ---- deleting everything ----
 * All records of the clinic, all or nothing, after a copy that was read back and compared. What
 * guards it is in here and not in the screen before it, so that no agent, no other program and no
 * mistake in a form gets round it: whoever is signed in, with a PIN at least a day old, gives that
 * again, with the password of an encrypted clinic and the phone's digits where there is a second
 * step, and the six digits that arm made up a moment ago. Those count once, for two minutes.
 *
 * Sign-ins, settings, the audit log, the copies and the patients' folders stay. FD_ERR_DENIED: a
 * wrong PIN, password or phone (it is in the audit log). err: why not, or the name of the copy. */
enum { FD_NUKE_CODE = 7 };
FdStatus fd_nuke_arm(FdStore *store, char code[FD_NUKE_CODE], char *err, size_t cap);
void     fd_nuke_disarm(FdStore *store);
FdStatus fd_nuke(FdStore *store, const char *code, const char *pin, const char *password, const char *digits,
                 char *err, size_t cap);

/* Sign-ins: 2-4 capital letters and a PIN, stored salted and hashed. They say
 * who did what; they do not protect the file itself. */
int      fd_staff_count(FdStore *store); /* -1 = cannot tell */
void     fd_staff_list(FdStore *store, char *out, size_t cap); /* "JD MK" */
bool     fd_staff_check(FdStore *store, const char *initials, const char *pin); /* does not count: see fd_staff_sign */
/* The way in for people: PIN, and the phone's digits where there is a second step. From the third wrong
 * try on each costs more time, 5 s to 5 min, in every program and after a new start too. FD_PIN_DIGITS:
 * the PIN is right, the digits are missing or wrong. Wrong ones are in the audit log. */
typedef enum { FD_PIN_OK, FD_PIN_WRONG, FD_PIN_DIGITS, FD_PIN_WAIT } FdPin;
FdPin    fd_staff_sign(FdStore *store, const char *initials, const char *pin, const char *digits);
int64_t  fd_staff_wait(FdStore *store); /* seconds until the next try counts, 0 = now */
bool     fd_staff_mark(FdStore *store, const char *initials, char out[65]); /* another one after each new PIN */
FdStatus fd_staff_set(FdStore *store, const char *initials, const char *pin,
                      char *err, size_t cap);
FdStatus fd_staff_remove(FdStore *store, const char *initials, char *err,
                         size_t cap);
/* The second step: six digits that the person's phone shows (RFC 6238, as every
 * authenticator app does it). key: 32 letters, see fd_totp_key; "" ends it. */
enum { FD_TOTP_KEY = 33 };
bool     fd_totp_key(FdStore *store, char out[FD_TOTP_KEY]);
bool     fd_totp(const char *key, int64_t step, char out[7]); /* the digits of one half minute */
/* The number of the half minute that code belongs to, 30 s of a wrong clock allowed
 * for; 0 = wrong. */
int64_t  fd_totp_step(const char *key, const char *code, int64_t now);
bool     fd_staff_second(FdStore *store, const char *initials); /* has one */
bool     fd_staff_code(FdStore *store, const char *initials, const char *code); /* each counts once */
FdStatus fd_staff_phone(FdStore *store, const char *initials, const char *key, const char *code,
                        char *err, size_t cap);
/* May this patient get text messages? Nobody may who has not agreed. */
bool     fd_text_ok(FdStore *store, fd_id_t patient);
FdStatus fd_text_ok_set(FdStore *store, fd_id_t patient, bool ok);

/* LLM answer cache: rows older than a day are purged on write. */
bool fd_llm_cache_get(FdStore *store, const char *key, char *out, size_t cap);
void fd_llm_cache_put(FdStore *store, const char *key, const char *resp);

/* ---- conversations with the agent ----
 * said: one question with all that belongs to it, one line of JSON as agent_talk.c writes it. *talk 0 = a new
 * conversation, which gets its number; the newest 50 stay. get: its lines, *talk 0 = the last one. list: "12
 * 2027-01-02 09:15 What does Jane Doe owe?", a line for each, the newest first; false: there is none. */
bool     fd_talk_add(FdStore *store, fd_id_t *talk, const char *said);
bool     fd_talk_get(FdStore *store, fd_id_t *talk, FdStr *out);
bool     fd_talk_list(FdStore *store, char *out, size_t cap);
FdStatus fd_talk_delete(FdStore *store, fd_id_t talk); /* 0 = all */
/* What it is to remember for good, "3 Dr. Kim does no extractions", a line for each; false: nothing. It changes by
 * the operations remember and forget. */
bool     fd_memory_list(FdStore *store, char *out, size_t cap);

/* ---- perio charting ------------------------------------------------ */
#define FD_PERIO_NR (-99) /* not recorded - never the same as 0 */

typedef struct {
    int status;           /* 0 present 1 missing 2 unerupted 3 excluded 4 implant */
    int mobility;         /* 0..3 */
    int furcation;        /* 0..3, molars only */
    int ppd[6], gm[6], bop[6], supp[6]; /* sites MB B DB ML L DL */
} FdPerioTooth;

typedef struct {
    int64_t exam_id;      /* 0 = no exam yet */
    char    exam_date[16];
    FdPerioTooth tooth[32];   /* universal number - 1 */
    int     max_ppd, sites_ge4, sites, bop_pct;
} FdPerioChart;

FdStatus fd_perio_load(FdStore *store, fd_id_t patient_id, FdPerioChart *out);

/* Record one value on the patient's exam for that date (NULL = today; the
 * exam is created on first use, older exams are never altered). tooth is
 * universal 1..32; site 0..5, or -1 for tooth-level fields. field: ppd gm bop
 * plaque supp | status mobility furcation pi_d pi_f pi_m pi_l. */
FdStatus fd_perio_set(FdStore *store, fd_id_t patient_id, const char *date,
                      int tooth, int site, const char *field, int value,
                      char *err, size_t errcap);

int fd_tooth_fdi(int universal);        /* 1..32 -> FDI, else -1 */
bool fd_tooth_is_molar(int universal);  /* furcation applies */
