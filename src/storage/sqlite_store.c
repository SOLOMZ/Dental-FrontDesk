/*
 * sqlite_store.c - SQLite WAL storage backend behind fd_store.h.
 *
 * The tables stand here, what is done with them in parts/, included below.
 *  - WAL mode: several programs of this computer may have the file open.
 *  - Bookings run inside BEGIN IMMEDIATE, so desks stand in line.
 *  - Whoever changes a visit, a coverage or a referral names the row_version they read.
 *  - audit_log only grows, each entry with the hash of the one before.
 */
#define SQLITE_ENABLE_PREUPDATE_HOOK /* as sqlite3.c is built: Makefile */
#include <ctype.h>
#include <limits.h>
#include <sqlite3.h>

#include "fd_vault.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <dirent.h>
#include <stdarg.h>
#include <stddef.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#include <windows.h>
#endif

#include "fd_clinic.h"
#include "fd_chat.h"
#include "fd_crypt.h"
#include "fd_domain.h"
#include "fd_json.h"
#include "fd_lang.h"
#include "fd_sha256.h"

static const char *SCHEMA = "PRAGMA journal_mode=WAL;PRAGMA synchronous=NORMAL;PRAGMA foreign_keys=ON;"
    "PRAGMA temp_store=MEMORY;" /* no patient data in the temp folder */
    "CREATE TABLE IF NOT EXISTS patients("
    "  patient_id INTEGER PRIMARY KEY,"
    "  name TEXT NOT NULL DEFAULT '',"
    "  phone TEXT NOT NULL DEFAULT '',"
    "  dob TEXT NOT NULL DEFAULT '',"
    "  allergies TEXT NOT NULL DEFAULT '');"
    "CREATE TABLE IF NOT EXISTS appointments("
    "  appt_id INTEGER PRIMARY KEY,"
    "  patient_id INTEGER NOT NULL,"
    "  operatory_id INTEGER NOT NULL,"
    "  provider_id INTEGER NOT NULL,"
    "  start_utc INTEGER NOT NULL,"
    "  end_utc INTEGER NOT NULL,"
    "  est_patient_cents INTEGER NOT NULL DEFAULT 0,"
    "  visit_state INTEGER NOT NULL DEFAULT 0,"
    "  ins_state INTEGER NOT NULL DEFAULT 0,"
    "  preauth_required INTEGER NOT NULL DEFAULT 0,"
    "  preauth_approved INTEGER NOT NULL DEFAULT 0,"
    "  financial_waiver_signed INTEGER NOT NULL DEFAULT 0,"
    "  procedure_code TEXT NOT NULL DEFAULT '',"
    "  row_version INTEGER NOT NULL DEFAULT 1,"
    "  CHECK (end_utc > start_utc));"
    "CREATE INDEX IF NOT EXISTS idx_appt_window"
    "  ON appointments(start_utc, end_utc);"
    "CREATE INDEX IF NOT EXISTS idx_appt_op"
    "  ON appointments(operatory_id, start_utc);"
    "CREATE INDEX IF NOT EXISTS idx_appt_prov"
    "  ON appointments(provider_id, start_utc);"
    "CREATE INDEX IF NOT EXISTS idx_appt_len" /* the longest visit, at once: LONGEST */
    "  ON appointments(end_utc-start_utc);"
    "CREATE TABLE IF NOT EXISTS coverage("
    "  patient_id INTEGER PRIMARY KEY,"
    "  payer_name TEXT NOT NULL DEFAULT '',"
    "  member_id TEXT NOT NULL DEFAULT '',"
    "  group_id TEXT NOT NULL DEFAULT '',"
    "  plan_year INTEGER NOT NULL DEFAULT 0,"
    "  active INTEGER NOT NULL DEFAULT 0,"
    "  in_network INTEGER NOT NULL DEFAULT 0,"
    "  remaining_max_cents INTEGER NOT NULL DEFAULT 0,"
    "  remaining_deductible_cents INTEGER NOT NULL DEFAULT 0,"
    "  waiting_period_days INTEGER NOT NULL DEFAULT 0,"
    "  last_verified_utc INTEGER NOT NULL DEFAULT 0,"
    "  ref_code TEXT NOT NULL DEFAULT '',"
    "  row_version INTEGER NOT NULL DEFAULT 1);"
    "CREATE TABLE IF NOT EXISTS referrals("
    "  referral_id INTEGER PRIMARY KEY,"
    "  patient_id INTEGER NOT NULL,"
    "  specialty TEXT NOT NULL DEFAULT '',"
    "  state INTEGER NOT NULL DEFAULT 0,"
    "  sent_utc INTEGER NOT NULL DEFAULT 0,"
    "  last_touch_utc INTEGER NOT NULL DEFAULT 0,"
    "  urgent INTEGER NOT NULL DEFAULT 0,"
    "  notes TEXT NOT NULL DEFAULT '',"
    "  row_version INTEGER NOT NULL DEFAULT 1);"
    "CREATE INDEX IF NOT EXISTS idx_ref_stalled"
    "  ON referrals(state, sent_utc);"
    "CREATE TABLE IF NOT EXISTS audit_log("
    "  entry_id INTEGER PRIMARY KEY,"
    "  ts_utc INTEGER NOT NULL,"
    "  actor TEXT NOT NULL,"
    "  action TEXT NOT NULL,"
    "  detail TEXT NOT NULL DEFAULT '',"
    "  prev_hash TEXT NOT NULL,"
    "  entry_hash TEXT NOT NULL);"
    "CREATE TABLE IF NOT EXISTS outbox_jobs("
    "  job_id INTEGER PRIMARY KEY,"
    "  kind INTEGER NOT NULL,"
    "  appt_id INTEGER NOT NULL,"
    "  payload TEXT NOT NULL DEFAULT '',"
    "  attempts INTEGER NOT NULL DEFAULT 0,"
    "  backoff_s INTEGER NOT NULL DEFAULT 0,"
    "  next_attempt_utc INTEGER NOT NULL DEFAULT 0,"
    "  done INTEGER NOT NULL DEFAULT 0);"
    "CREATE INDEX IF NOT EXISTS idx_outbox_ready"
    "  ON outbox_jobs(done, next_attempt_utc);";


/* Clinic-wide tables (see fd_clinic.h). Split: C99 caps literal length. */
#define DATE_OK(c) "CHECK(date(" c ") IS " c ")"
/* DELETE + INSERT, not OR REPLACE: the firing statement's own conflict policy
 * overrides a trigger's, so REPLACE turns into ABORT under an upsert. */
#define FLAGS_SQL "DELETE FROM patient_flags WHERE patient_id=" \
                  "new.patient_id; INSERT INTO patient_flags"
static const char *const SCHEMA_CLINIC[] = {
    "CREATE TABLE IF NOT EXISTS providers("
    " provider_id INTEGER PRIMARY KEY, name TEXT NOT NULL,"
    " role TEXT NOT NULL CHECK(role IN('dentist','hygienist','assistant',"
    "'specialist','desk'))) STRICT;"
    "CREATE TABLE IF NOT EXISTS treatments("
    " treatment_id INTEGER PRIMARY KEY,"
    " patient_id INTEGER NOT NULL REFERENCES patients(patient_id),"
    " code TEXT NOT NULL CHECK(length(code) BETWEEN 2 AND 15),"
    " tooth INTEGER CHECK(tooth BETWEEN 1 AND 32), surfaces TEXT,"
    " descr TEXT NOT NULL DEFAULT '', fee_cents INTEGER NOT NULL DEFAULT 0"
    " CHECK(fee_cents>=0), phase INTEGER NOT NULL DEFAULT 1,"
    " status TEXT NOT NULL DEFAULT 'planned' CHECK(status IN('planned',"
    "'accepted','scheduled','completed','declined')),"
    " created_utc INTEGER NOT NULL DEFAULT(unixepoch())) STRICT;"
    "CREATE TABLE IF NOT EXISTS ledger("
    " entry_id INTEGER PRIMARY KEY,"
    " patient_id INTEGER NOT NULL REFERENCES patients(patient_id),"
    " kind TEXT NOT NULL CHECK(kind IN('charge','payment','insurance',"
    "'adjustment')), amount_cents INTEGER NOT NULL CHECK(amount_cents<>0),"
    " memo TEXT NOT NULL DEFAULT '', treatment_id INTEGER"
    " REFERENCES treatments(treatment_id),"
    " ts_utc INTEGER NOT NULL DEFAULT(unixepoch())) STRICT;"
    "CREATE VIEW IF NOT EXISTS balances AS SELECT patient_id,"
    " sum(amount_cents) AS balance_cents, max(ts_utc) AS last_utc"
    " FROM ledger GROUP BY patient_id;",
    "CREATE TABLE IF NOT EXISTS claims("
    " claim_id INTEGER PRIMARY KEY,"
    " patient_id INTEGER NOT NULL REFERENCES patients(patient_id),"
    " payer TEXT NOT NULL, amount_cents INTEGER NOT NULL"
    " CHECK(amount_cents>0), codes TEXT NOT NULL DEFAULT '',"
    " status TEXT NOT NULL DEFAULT 'draft' CHECK(status IN('draft',"
    "'submitted','accepted','denied','paid')), note TEXT NOT NULL DEFAULT '',"
    " updated_utc INTEGER NOT NULL DEFAULT(unixepoch())) STRICT;"
    "CREATE TABLE IF NOT EXISTS clinical_notes("
    " note_id INTEGER PRIMARY KEY,"
    " patient_id INTEGER NOT NULL REFERENCES patients(patient_id),"
    " author TEXT NOT NULL, body TEXT NOT NULL CHECK(length(body)>0),"
    " ts_utc INTEGER NOT NULL DEFAULT(unixepoch())) STRICT;"
    "CREATE TABLE IF NOT EXISTS recalls("
    " recall_id INTEGER PRIMARY KEY,"
    " patient_id INTEGER NOT NULL REFERENCES patients(patient_id),"
    " kind TEXT NOT NULL DEFAULT 'prophy',"
    " due_date TEXT NOT NULL " DATE_OK("due_date") ","
    " status TEXT NOT NULL DEFAULT 'due' CHECK(status IN('due','contacted',"
    "'booked','done','declined'))) STRICT;"
    "CREATE TABLE IF NOT EXISTS tasks("
    " task_id INTEGER PRIMARY KEY, title TEXT NOT NULL,"
    " due_date TEXT " DATE_OK("due_date") ","
    " patient_id INTEGER REFERENCES patients(patient_id),"
    " done INTEGER NOT NULL DEFAULT 0 CHECK(done IN(0,1))) STRICT;"
    "CREATE TABLE IF NOT EXISTS inventory("
    " item TEXT PRIMARY KEY COLLATE NOCASE, qty INTEGER NOT NULL"
    " CHECK(qty>=0), reorder_at INTEGER NOT NULL DEFAULT 0) STRICT;"
    /* What belongs to a patient, without reading the whole table. */
    "CREATE INDEX IF NOT EXISTS idx_appt_pat ON appointments(patient_id, start_utc);"
    "CREATE INDEX IF NOT EXISTS idx_ledger_pat ON ledger(patient_id);"
    "CREATE INDEX IF NOT EXISTS idx_treat_pat ON treatments(patient_id);"
    "CREATE INDEX IF NOT EXISTS idx_claim_pat ON claims(patient_id);"
    "CREATE INDEX IF NOT EXISTS idx_recall_pat ON recalls(patient_id);"
    "CREATE INDEX IF NOT EXISTS idx_note_pat ON clinical_notes(patient_id);"
    /* Every quantity change, written by triggers so no path can skip it. */
    "CREATE TABLE IF NOT EXISTS stock_moves("
    " move_id INTEGER PRIMARY KEY, item TEXT NOT NULL COLLATE NOCASE"
    " REFERENCES inventory(item) ON UPDATE CASCADE ON DELETE CASCADE,"
    " delta INTEGER NOT NULL, qty_after INTEGER NOT NULL,"
    " ts_utc INTEGER NOT NULL DEFAULT(unixepoch())) STRICT;"
    "CREATE INDEX IF NOT EXISTS idx_stock_moves ON stock_moves(item, ts_utc);"
    /* What one visit with this procedure code uses up. */
    "CREATE TABLE IF NOT EXISTS stock_kits("
    " code TEXT NOT NULL COLLATE NOCASE, item TEXT NOT NULL COLLATE NOCASE"
    " REFERENCES inventory(item) ON UPDATE CASCADE ON DELETE CASCADE,"
    " qty INTEGER NOT NULL CHECK(qty>0), PRIMARY KEY(code, item)"
    ") STRICT, WITHOUT ROWID;"
    /* Sign-ins. Never on the query allow-list. ponytail: no roles, any
     * signed-in person can add or reset one (audited); add a role column
     * when a clinic wants that restricted. */
    "CREATE TABLE IF NOT EXISTS staff("
    " initials TEXT PRIMARY KEY COLLATE NOCASE"
    " CHECK(length(initials) BETWEEN 2 AND 4),"
    " salt TEXT NOT NULL, pin_hash TEXT NOT NULL) STRICT;",
    /* Perio: NULL = not recorded, so CAL and averages can never mistake a
     * missing reading for 0. */
    "CREATE TABLE IF NOT EXISTS perio_exams("
    " exam_id INTEGER PRIMARY KEY,"
    " patient_id INTEGER NOT NULL REFERENCES patients(patient_id),"
    " exam_date TEXT NOT NULL " DATE_OK("exam_date") ","
    " UNIQUE(patient_id, exam_date)) STRICT;"
    "CREATE TABLE IF NOT EXISTS perio_teeth("
    " exam_id INTEGER NOT NULL REFERENCES perio_exams(exam_id),"
    " tooth INTEGER NOT NULL CHECK(tooth BETWEEN 1 AND 32),"
    " status INTEGER NOT NULL DEFAULT 0 CHECK(status BETWEEN 0 AND 4),"
    " mobility INTEGER CHECK(mobility BETWEEN 0 AND 3),"
    " furcation INTEGER CHECK(furcation IS NULL OR (furcation BETWEEN 0"
    " AND 3 AND (tooth<=3 OR tooth BETWEEN 14 AND 19 OR tooth>=30))),"
    " pi_d INTEGER CHECK(pi_d BETWEEN 0 AND 3),"
    " pi_f INTEGER CHECK(pi_f BETWEEN 0 AND 3),"
    " pi_m INTEGER CHECK(pi_m BETWEEN 0 AND 3),"
    " pi_l INTEGER CHECK(pi_l BETWEEN 0 AND 3),"
    " PRIMARY KEY(exam_id, tooth)) STRICT, WITHOUT ROWID;"
    "CREATE TABLE IF NOT EXISTS perio_sites("
    " exam_id INTEGER NOT NULL, tooth INTEGER NOT NULL,"
    " site INTEGER NOT NULL CHECK(site BETWEEN 0 AND 5),"
    " ppd INTEGER CHECK(ppd BETWEEN 0 AND 15),"
    " gm INTEGER CHECK(gm BETWEEN -10 AND 15),"
    " bop INTEGER CHECK(bop IN(0,1)), plaque INTEGER CHECK(plaque IN(0,1)),"
    " supp INTEGER CHECK(supp IN(0,1)),"
    " cal INTEGER GENERATED ALWAYS AS (ppd+gm) VIRTUAL,"
    " PRIMARY KEY(exam_id, tooth, site),"
    " FOREIGN KEY(exam_id, tooth) REFERENCES perio_teeth(exam_id, tooth)"
    ") STRICT, WITHOUT ROWID;",
    /* Missing/unerupted/excluded teeth never count toward a summary. */
    "CREATE VIEW IF NOT EXISTS perio_summary AS SELECT e.exam_id,"
    " e.patient_id, e.exam_date, count(s.ppd) AS sites, max(s.ppd) AS max_ppd,"
    " total(s.ppd>=4) AS sites_ge4, total(s.ppd>=6) AS sites_ge6,"
    " max(s.cal) AS max_cal, round(100.0*avg(s.bop),1) AS bop_pct,"
    " (SELECT round(avg((pi_d+pi_f+pi_m+pi_l)/4.0),2) FROM perio_teeth p"
    "  WHERE p.exam_id=e.exam_id AND p.status IN(0,4)) AS plaque_index"
    " FROM perio_exams e LEFT JOIN perio_teeth t ON t.exam_id=e.exam_id"
    " AND t.status IN(0,4) LEFT JOIN perio_sites s ON s.exam_id=t.exam_id"
    " AND s.tooth=t.tooth GROUP BY e.exam_id;"
    /* What the agent may know about withheld contact/allergy columns. A real
     * table: a view would need an authorizer exemption that a CTE of the
     * same name could borrow. */
    "CREATE TABLE IF NOT EXISTS patient_flags(patient_id INTEGER PRIMARY KEY,"
    " has_allergies INTEGER NOT NULL, has_phone INTEGER NOT NULL,"
    " has_dob INTEGER NOT NULL) STRICT;"
    "CREATE TRIGGER IF NOT EXISTS flags_ins AFTER INSERT ON patients BEGIN "
    FLAGS_SQL " VALUES(new.patient_id, new.allergies<>'', new.phone<>'', new.dob<>''); END;"
    "CREATE TRIGGER IF NOT EXISTS flags_upd AFTER UPDATE ON patients BEGIN "
    FLAGS_SQL " VALUES(new.patient_id, new.allergies<>'', new.phone<>'',"
    " new.dob<>''); END;"
    "CREATE TRIGGER IF NOT EXISTS flags_del AFTER DELETE ON patients BEGIN "
    "DELETE FROM patient_flags WHERE patient_id=old.patient_id; END;"
    "CREATE TABLE IF NOT EXISTS settings(k TEXT PRIMARY KEY,"
    " v TEXT NOT NULL) STRICT;"
    "CREATE TABLE IF NOT EXISTS llm_cache(k TEXT PRIMARY KEY,"
    " resp TEXT NOT NULL, ts INTEGER NOT NULL DEFAULT(unixepoch())) STRICT;",
};

#define STOCK_OK " WHEN length(CAST(trim(new.item) AS BLOB)) NOT BETWEEN 1 " \
    "AND 60 OR length(CAST(new.unit AS BLOB)) NOT BETWEEN 1 AND 16 OR " \
    "new.qty>1000000 BEGIN SELECT RAISE(ABORT,'a stock item needs a name of 1 " \
    "to 60 letters, a unit of 1 to 16 and a quantity up to 1000000'); END;"

/* Changes to tables that already exist somewhere: step i runs once, taking
 * user_version from i to i+1. New databases walk the same path. */
static const char *const MIGRATE[] = {
    /* ponytail: one expiry per item (the earliest on the shelf); add a lots
     * table when recalls have to be traced by lot number. */
    "ALTER TABLE inventory ADD COLUMN unit TEXT NOT NULL DEFAULT 'each';"
    "ALTER TABLE inventory ADD COLUMN category TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE inventory ADD COLUMN target INTEGER NOT NULL DEFAULT 0"
    " CHECK(target>=0);"
    "ALTER TABLE inventory ADD COLUMN supplier TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE inventory ADD COLUMN cost_cents INTEGER NOT NULL DEFAULT 0"
    " CHECK(cost_cents>=0);"
    "ALTER TABLE inventory ADD COLUMN expires TEXT " DATE_OK("expires") ";"
    "CREATE TRIGGER stock_ins AFTER INSERT ON inventory WHEN new.qty>0 BEGIN"
    " INSERT INTO stock_moves(item,delta,qty_after)"
    " VALUES(new.item,new.qty,new.qty); END;"
    "CREATE TRIGGER stock_upd AFTER UPDATE OF qty ON inventory"
    " WHEN new.qty<>old.qty BEGIN INSERT INTO stock_moves(item,delta,qty_after)"
    " VALUES(new.item,new.qty-old.qty,new.qty); END;"
    /* 5 = VISIT_COMPLETED: a finished visit takes its kit off the shelf. */
    "CREATE TRIGGER stock_kit AFTER UPDATE OF visit_state ON appointments"
    " WHEN new.visit_state=5 AND old.visit_state<>5 BEGIN"
    " UPDATE inventory SET qty=max(0,qty-(SELECT k.qty FROM stock_kits k"
    " WHERE k.item=inventory.item AND k.code=new.procedure_code)) WHERE item"
    " IN(SELECT item FROM stock_kits WHERE code=new.procedure_code); END;"
    "CREATE TRIGGER stock_ok_i BEFORE INSERT ON inventory" STOCK_OK
    "CREATE TRIGGER stock_ok_u BEFORE UPDATE ON inventory" STOCK_OK
    /* The one low-stock rule and its wording; the Stock tab, the alerts and
     * the agent all read it. level: OUT nothing left, SHORT less than the next
     * 14 days' booked visits need, LOW at or under the reorder level. */
    "CREATE VIEW stock_status AS WITH need AS (SELECT k.item, sum(k.qty) AS n"
    " FROM appointments a JOIN stock_kits k ON k.code=a.procedure_code"
    " WHERE a.visit_state<5 AND a.start_utc BETWEEN unixepoch()-43200 AND"
    " unixepoch()+14*86400 GROUP BY k.item), s AS (SELECT i.*,"
    " coalesce(need.n,0) AS booked_14d, coalesce((SELECT -sum(m.delta) FROM"
    " stock_moves m WHERE m.item=i.item AND m.delta<0 AND"
    " m.ts_utc>unixepoch()-30*86400),0) AS used_30d,"
    " (SELECT max(7,min(30,(unixepoch()-min(m.ts_utc))/86400)) FROM"
    " stock_moves m WHERE m.item=i.item) AS seen_days"
    " FROM inventory i LEFT JOIN need ON need.item=i.item), l AS (SELECT s.*,"
    " CASE WHEN qty=0 THEN 'OUT' WHEN qty<booked_14d THEN 'SHORT'"
    " WHEN qty<=reorder_at THEN 'LOW' ELSE 'OK' END AS level,"
    " CASE WHEN qty=0 OR expires IS NULL THEN ''"
    " WHEN expires<date('now','localtime') THEN 'EXPIRED'"
    " WHEN expires<=date('now','localtime','+30 days') THEN 'SOON' ELSE ''"
    " END AS expiry, max(target,2*reorder_at,reorder_at+booked_14d,"
    "reorder_at+1)-qty AS want FROM s)"
    " SELECT item, category, qty, unit, reorder_at, target, booked_14d,"
    " used_30d, CASE WHEN used_30d>0 THEN qty*seen_days/used_30d END AS"
    " days_left, level, expiry, expires,"
    " CASE level WHEN 'OK' THEN 0 ELSE want END AS order_qty,"
    " supplier, cost_cents, CASE level WHEN 'OK' THEN '' WHEN 'OUT' THEN"
    " printf('OUT, order %d',want) WHEN 'SHORT' THEN printf('SHORT, %d %s"
    " left but booked visits need %d, order %d',qty,unit,booked_14d,want) ELSE"
    " printf('LOW, %d %s left, order %d',qty,unit,want) END ||"
    " CASE WHEN level<>'OK' AND expiry<>'' THEN '; ' ELSE '' END ||"
    " CASE expiry WHEN 'EXPIRED' THEN 'EXPIRED '||expires WHEN 'SOON' THEN"
    " 'expires '||expires ELSE '' END AS note FROM l;",
    /* A model asked it for a name, was refused, and told another patient's sum. */
    "DROP VIEW balances; CREATE VIEW balances AS SELECT p.patient_id, p.name,"
    " coalesce(sum(l.amount_cents),0) AS balance_cents, max(l.ts_utc) AS last_utc"
    " FROM patients p LEFT JOIN ledger l ON l.patient_id=p.patient_id GROUP BY p.patient_id;",
    /* The second step of a sign-in, and the last half minute a code was used for. */
    "ALTER TABLE staff ADD COLUMN phone_key TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE staff ADD COLUMN phone_step INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE patients ADD COLUMN text_ok INTEGER NOT NULL DEFAULT 0;",
    /* What the agent does at a set time. due_utc 0 = not again; every = days until the next time, 0 = once. */
    "CREATE TABLE auto_tasks(auto_id INTEGER PRIMARY KEY,"
    " what TEXT NOT NULL CHECK(what<>''), due_utc INTEGER NOT NULL,"
    " minutes INTEGER NOT NULL CHECK(minutes BETWEEN 1 AND 720),"
    " every INTEGER NOT NULL CHECK(every IN(0,1,7)),"
    " ran_utc INTEGER NOT NULL DEFAULT 0, state TEXT NOT NULL DEFAULT '',"
    " said TEXT NOT NULL DEFAULT '') STRICT;",
    /* Conversations with the agent, a row for each question with its answer; and what it was told to remember,
     * which stands in its instructions: short, and not much of it, a small model has no room for more. */
    "CREATE TABLE talks(turn_id INTEGER PRIMARY KEY, talk INTEGER NOT NULL,"
    " at_utc INTEGER NOT NULL DEFAULT(unixepoch()), said TEXT NOT NULL) STRICT;"
    "CREATE INDEX talks_by ON talks(talk);"
    "CREATE TABLE memory(memory_id INTEGER PRIMARY KEY, title TEXT NOT NULL UNIQUE,"
    " made_utc INTEGER NOT NULL DEFAULT(unixepoch())) STRICT;"
    "CREATE TRIGGER memory_ok BEFORE INSERT ON memory WHEN length(new.title) NOT BETWEEN 1 AND 200 OR"
    " length(new.title)+(SELECT total(length(title)) FROM memory WHERE title<>new.title)>2000 BEGIN SELECT RAISE(ABORT,"
    "'what is to be remembered has 1 to 200 letters, and 2000 in all: shorten it, or forget something first'); END;"
    "DELETE FROM settings WHERE k GLOB 'last_talk*';",
};
#define SCHEMA_VERSION ((int)(sizeof(MIGRATE) / sizeof(MIGRATE[0])))

#include "parts/store_records.c"   /* Records */
#include "parts/store_open.c"      /* Opening the file */
#include "parts/store_copies.c"    /* Copies */
#include "parts/store_people.c"    /* Who may do what */
#include "parts/store_query.c"     /* SQL from outside */
#include "parts/store_perio.c"     /* Periodontal charts */
