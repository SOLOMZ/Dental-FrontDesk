# Reference

[Programs](#programs-and-their-options) · [Variables](#environment-variables) · [Files](#files) · [Settings](#settings) ·
[States](#states) · [Alerts](#alerts) · [Database](#the-database) · [Operations](#operations) ·
[`fd_server`](#the-protocol-of-fd_server) · [Exit codes](#exit-codes) · [Limits](#limits)

## Programs and their options

### `fd_tui`: the front desk

| option | does |
|---|---|
| `--db FILE` | another clinic instead of `frontdesk.db` in this folder (the packages use the [data folder](install.md#where-the-data-is)) |
| `--view N` | starts on tab N, 1 to 11 |
| `--backup COPY` | saves a copy and ends, also while the program is in use elsewhere; `.fdz` = [packed](backup.md#a-packed-copy-to-take-along) |
| `--restore COPY` | puts a copy in place of the clinic and ends; the present file is kept beside it |
| `--host ...` | starts `fd_host` instead, with the options after it |
| `--diag IMAGE` | reads one X-ray, prints what it finds and ends |
| `--smoke` | draws one frame and ends |
| `--bench N` | measures from key to frame with N keys (20000) |

`fd_unified.exe` takes the same options.

### `fd_chat`: the agent in a terminal

| option | does |
|---|---|
| `--db FILE` | the clinic (`frontdesk.db`) |
| `--model SPEC` | `built-in`, `built-in:FILE.gguf`, `lmstudio`, `ollama`, `llama.cpp`, `vllm`, `openai`, `claude`, `PRESET:MODEL`, an address, or `host:CODE` |
| `--key KEY` | the key of the service. Other users of the computer can see it: better a [variable](#environment-variables) |
| `--run TASK` | does one task and ends, for example `--run /morning`; for the Task Scheduler or cron |
| `--auto` | routine changes without asking; money, deletes and sign-offs still ask, and are refused when nobody answers |
| `--yes` | every change without asking |
| `--ops FILE` | carries out [operations](#operations) from a file, after showing them |
| `--timeout N` | gives up after N seconds of silence (300) |

In it: `/auto` `/think` `/folder PATH` `/reset` `/compact` `/history` `/resume` `/memory` `/forget N` `/cost` `/offline` `/online` `/outside` `/tls`
`/models` `/model SPEC` `/key KEY` `/db` `/ops FILE` `/quit`, `@PATH` in a message, and the ready-made tasks
`/morning` `/confirm` `/recall` `/billing` `/close` `/stock` and [your own](llm-chat.md#your-own-rules-and-tasks).

### `fd_host`: this computer's models for others

| option | does |
|---|---|
| `--model FILE`, `--voice FILE` | which models; without, the best that fit |
| `--internet` | asks the router to open the port, for other places |
| `--ctx N`, `--cpu`, `--gpu-layers N`, `--threads N` | how the model runs |
| `--port N` | instead of 8788 |
| `--show-code`, `--new-code` | the code for the other computers; a new one shuts all of them out |

### The others

| program | options |
|---|---|
| `fd_server` | `--db FILE`, `--port N` (8787). Needs somebody with a sign-in in that clinic |
| `fd_voice` | `--check` tells what speech to text finds here. Else it is started by `fd_tui` |
| `fd_seed` | `--db FILE` (`demo.db`), `--force` replaces it, but only a made-up or empty one |
| `fd_ascii` | the companion alone; `--smoke COLUMNS ROWS`, `--frames N`, `--yaw N`, `--mood NAME`, `--close` |

## Environment variables

| variable | does |
|---|---|
| `FD_DB_PASSWORD` | the password of an encrypted clinic, where nobody can type it. Programs that we start do not get it |
| `FD_PACK_KEY` | the key of a packed copy, for `--backup` and `--restore` |
| `ANTHROPIC_API_KEY`, `OPENAI_API_KEY`, `FD_CHAT_KEY` | the key of the agent's service; the last is for any other |
| `FD_CHAT_MODEL`, `FD_CHAT_TIMEOUT` | the model when none is set (like `--model`), and the seconds of silence |
| `MISTRAL_API_KEY`, `FD_VOICE_KEY` | the key of the service for speech |
| `FD_VOICE_MODEL`, `FD_VOICE_LIB` | the speech model, and the folder of its library |
| `FD_VOICE_RECORD` | a command that records instead of ours: raw, 16 bits, 16,000 a second, one channel |
| `FD_VOICE_LOG` | lets the speech library write what it does |
| `FD_LLM_DIR` | the folder of `llama-server` |
| `FD_THINK` | how many tokens a model on this computer may think, instead of the recipe |
| `FD_FREE_MB` | the free memory to reckon with, to leave more to other programs |
| `FD_ENGINE` | `cpu`: X-rays never on the graphics card |
| `FD_LANG` | `ar` or `en`, before the settings |
| `FD_COLORS` | `256` for terminals without 24-bit colour |
| `FD_OPENER` | the program that opens a patient's file |
| `FD_OFFLINE` | the file that means "disconnected"; set for the programs that we start |
| `FD_HOST_DIR`, `FD_HOST_PORT` | where `fd_host` keeps its key, and the port that others look for |
| `FD_HOST_ROUTER` | the address of the router, for tests |
| `FD_TUI_LATENCY`, `FD_TUI_DEBUG`, `FD_TUI_NO_THREAD` | time of each key at the end; what the keyboard thread does; without that thread |
| `FD_WORKER_URL`, `FD_SYNC_TOKEN`, `FD_INBOX_KEY`, `FD_MAILDIR` | for `tools/mail_sync.py`: [the mailbox](../cloudflare/README.md) |
| `ZIG` | the compiler for `make dist` |
| `LINES`, `COLUMNS` | the size of the frame of `--smoke` |

The usual ones of the system are read too: `HOME`, `USERPROFILE`, `LOCALAPPDATA`, `XDG_STATE_HOME`, `XDG_DATA_HOME`,
`TEMP`, `TMPDIR`, `PATH`, `TERM_PROGRAM`.

## Files

In the [data folder](install.md#where-the-data-is), or beside the file that `--db` names:

| file | what it is |
|---|---|
| `frontdesk.db`, `-wal`, `-shm` | the clinic. The three belong together: never copy only the first while a program is open |
| `frontdesk.db.key` | the key of an encrypted clinic, locked with its password and its recovery code. **Without it only the code opens the data** |
| `frontdesk.db.offline` | there while everything is disconnected (`Ctrl+X`) |
| `frontdesk.db.before-restore-DATE` | the clinic as it was before a copy took its place; with `.key` its key file, if the copy had another |
| `backups/` | [copies](backup.md) |
| `patients/` | a folder for each patient, `1001 Doe, Jane`, or in an encrypted clinic only `1001` with encrypted files. `.open` holds what is being looked at |
| `agent/` | the clinic's [own rules and tasks](llm-chat.md#your-own-rules-and-tasks) for the agent |
| `old-files/` | files as they were before the agent changed them |
| `model-cache/` | the agent's instructions as the model has read them; no patients. May be deleted |

Beside the programs: `llm/` (llama.cpp), `voice/` (transcribe.cpp), `knowledge/` (DentBank), `models/` (your `.gguf`
files), `fonts/`. Models are also found in `models` and `.lmstudio/models` in the home folder, and on Windows in
`D:\MODELS`.

`fd_host` keeps `host.key` in `%LOCALAPPDATA%\fd-unified\host` or `~/.local/state/frontdesk`. Whoever has that file
has the code.

## Settings

They are in the clinic's file, table `settings`, and are changed on the tab `F11` and in `F7`, `O`.

| key | holds | without it |
|---|---|---|
| `rooms`, `lock_min` | rooms 1 to 8; minutes until the screen locks, 1 to 60 | 4; 2 |
| `copy_to`, `copy_ok` | folder of the second copy; when it last worked | none |
| `code_all` | `yes`: everybody needs the phone to sign in | no |
| `lang`, `term_bidi` | `en`, `ar`; `1`: the terminal turns Arabic itself | asked |
| `ui_colors`, `buddy_colors` | the ten colours of the screen, the five of the companion | dark; her own |
| `buddy_name`, `buddy_chat`, `buddy_moves` | her name; beside the agent; moving | none; yes; yes |
| `autopilot` | whether the agent asks for every change, only for important ones, or never | every |
| `llm_url`, `llm_model`, `llm_file`, `llm_host` | where the agent's model is | built-in |
| `llm_ctx`, `llm_cpu`, `llm_think`, `llm_effort`, `llm_opt_...` | how it runs | [recipes](llm-chat.md#recipes-which-model-for-what) |
| `llm_contact`, `llm_outside` | what a model here, and a service elsewhere, may see | no contact data; names and times |
| `llm_net` | `any`: connections that are not quantum-safe too | refused |
| `llm_cache`, `llm_share` | answers kept for a day; the model lent to others | yes; no |
| `voice_engine`, `voice_file`, `voice_model`, `voice_url` | speech to text | found by itself |
| `folder_N`, `folders_upto` | what the agent may open | nothing |
| `sms_...`, `ins_...`, `npi` | accounts for messages and insurers | not connected |
| `llm_used ...` | how often each model answered a person; for [automated tasks](user-guide.md#automated-tasks) | |
| `nopin`, `demo` | sign-in skipped at the first start; a made-up clinic | |

## States

**A visit**: Booked → Arrived → Ready → In room → Checkout → Completed. No-show and Canceled can be booked again. The
board and `X` offer only what is possible; the rule is `VISIT_NEXT` in `src/core/fd_domain.c`.

| | in the database |
|---|---|
| visit | 0 BOOKED, 1 ARRIVED, 2 INTAKE_READY, 3 IN_CHAIR, 4 CHECKOUT, 5 COMPLETED, 6 NO_SHOW, 7 CANCELED |
| insurance of a visit | 0 UNVERIFIED, 1 TENTATIVE_PENDING_CARD, 2 VERIFIED, 3 INACTIVE_OR_MAXED |
| referral | 0 DRAFT, 1 SENT, 2 PATIENT_CONTACTED, 3 BOOKED, 4 OUTCOME_RETURNED, 5 AT_RISK |
| treatment | planned, accepted, scheduled, completed, declined |
| claim | draft, submitted, accepted, denied, paid |
| recall | due, contacted, booked, done, declined |

## Alerts

What puts a line on `F2`; the rule is `fd_build_morning_queue`.

| line | when |
|---|---|
| insurance not verified | the visit is in 5 days or less |
| insurance checked long ago | more than 30 days |
| pre-authorization | the visit is in 14 days or less; `48H-STOP` from two days on |
| referral | nobody reacted for 5 days; a text on day 5, a call on day 7, at risk on day 14 (urgent: day 7) |
| stock | nothing left, less than the visits of the next 14 days need, at the reorder level, expired or within 30 days |
| Backup | no second copy, on the same disk as the clinic, or older than 3 days |
| Agent | an automated task waits for your OK, or was not done in the last 24 hours |

## The database

SQLite. Money in cents, times in UTC seconds, dates as `YYYY-MM-DD`. The exact columns and their limits: `SCHEMA`, the
clinic tables below it and `MIGRATE` in `src/storage/sqlite_store.c`.

| table | one row is |
|---|---|
| `patients` | a patient: name, phone, birth date, allergies, `text_ok` (agreed to text messages) |
| `appointments` | a visit: room, provider, start, end, state, insurance state, approval, waiver, procedure |
| `coverage` | a patient's insurance: payer, member number, what is left of maximum and deductible, last check |
| `referrals`, `recalls`, `tasks` | what somebody has to follow up |
| `treatments`, `clinical_notes` | what is planned, and what was written |
| `ledger`, `claims` | money. The ledger only grows; view `balances` adds it up |
| `perio_exams`, `perio_teeth`, `perio_sites` | the periodontal chart; view `perio_summary` |
| `inventory`, `stock_moves`, `stock_kits` | what is on the shelf, every change of it (written by triggers), what a procedure uses; view `stock_status` |
| `providers` | a dentist, hygienist ... |
| `outbox_jobs` | a message or insurance check that waits |
| `auto_tasks` | what the agent does at a set time, when next, and how it went the last time |
| `talks` | the newest 50 conversations with the agent, a row of JSON for each question: for `/resume`. The agent cannot query it |
| `memory` | what the agent was told to remember: every conversation begins with it |
| `staff` | a sign-in: initials, PIN as a hash, the phone's key. The agent cannot read it |
| `audit_log` | who did what and when, each entry with the hash of the one before |
| `patient_flags` | whether there is a phone, birth date, allergy, without saying which: for the agent |
| `settings`, `llm_cache` | the table above; answers of the model for a day |

`appointments`, `coverage` and `referrals` carry a `row_version`: change a record only with the version that you read.

## Operations

What the agent and `fd_chat --ops FILE` can do. A file holds one operation or a list, and all of them are done or none:

```json
{"ops": [
  {"op": "add_appointment", "patient_id": 1001, "date": "2027-01-15", "time": "09:30", "duration_min": 60, "operatory": 2, "procedure": "D1110"},
  {"op": "add_task", "title": "Call the lab", "due_date": "2027-01-10"}
]}
```

`?` = may be left out. For patients and visits `patient_name` does instead of the number, as long as only one fits.

| operation | fields |
|---|---|
| `add_patient` | name (`Doe, Jane`) phone? dob? allergies? |
| `update_patient` | id, and `set` with the new values or `clear` with names of fields |
| `rename_patient` | from to |
| `delete_patient`, `delete_appointment` | id |
| `add_appointment` | patient_id date time duration_min? operatory? provider? procedure? est_dollars? |
| `update_appointment` | id, and what changes: date? time? duration_min? operatory? provider? procedure? est_dollars? |
| `set_status` | id status |
| `set_insurance` | id (of the visit) or patient_id, status |
| `set_coverage` | patient_id payer member_id? group_id? plan_year? active? in_network? remaining_max_dollars? remaining_deductible_dollars? waiting_days? ref_code? verified? |
| `set_preauth` | id required? approved? waiver_signed? |
| `add_referral`, `set_referral` | patient_id specialty notes? urgent?; id status |
| `queue_message` | id (of the visit) kind (`sms`, `edi`) text. Puts it on the list; a person sends it |
| `add_note` | patient_id author body |
| `add_treatment`, `set_treatment` | patient_id code descr? tooth? surfaces? fee_dollars? phase?; id status |
| `post_ledger` | patient_id kind (`charge`, `payment`, `insurance`, `adjustment`) amount_dollars memo? treatment_id? |
| `add_claim`, `set_claim` | patient_id payer amount_dollars codes? note?; id status note? |
| `add_recall`, `set_recall` | patient_id due_date kind?; id status due_date? |
| `add_task`, `set_task` | title due_date? patient_id?; id done |
| `remember`, `forget` | title; id. What every conversation begins with |
| `set_stock` | item qty? unit? category? reorder_at? target? expires? supplier? cost_dollars? |
| `receive_stock`, `use_stock` | item qty expires?; item qty |
| `rename_stock`, `delete_stock` | item new_name; item |
| `set_kit`, `delete_kit` | code item qty; code item |
| `set_provider` | provider_id name role |
| `perio` | patient_id tooth exam_date? ppd? gm? bop? plaque? supp? (six values each: MB, B, DB, ML, L, DL) status? ... |

There is none that deletes everything, changes a sign-in or sends something.

## The protocol of `fd_server`

For programs of your own that show or move visits. It listens on `127.0.0.1` only: reach it from elsewhere through a
TLS proxy that checks who is there, since the PIN is not encrypted on its way. Types and functions:
`include/fd_protocol.h`; an example that uses all of it: `tests/test_lan.c`.

Each message is a header of 16 bytes, all numbers with the low byte first, then up to 65,536 bytes:

| bytes | |
|---|---|
| 0-1 | `0xFD02` |
| 2 | version, 2 |
| 3 | kind: 1 HELLO, 2 SNAPSHOT, 3 CMD, 4 ACK |
| 4-7 | length of what follows |
| 8-15 | number of the connection |

1. **HELLO** comes first: initials, PIN, the phone's six digits (empty if there is none), each ending with a zero
   byte. Anything else, or a wrong one, and the connection is closed after the answer. Wrong tries make everybody wait
   who signs in there, not the desk.
2. The server answers with an **ACK**, and with a **SNAPSHOT** of the visits. Each time a visit changes, a new
   snapshot comes by itself.
3. **CMD** moves a visit on, books one, signs a waiver or sets the insurance state. Every rule holds as on the screen,
   and the audit log names who signed in. The ACK holds the result and the new version of the visit.

## Exit codes

0 = done. 1 = it did not work, the reason is on stderr. 2 = wrong options, or a file that is not there.

## Limits

| | |
|---|---|
| window | 80 x 24 characters or more |
| rooms | 8 |
| PIN, password of the clinic, key of a packed copy | from 4, 10 and 10 characters on |
| X-ray | 32 million pixels, 96 MB |
| connections to `fd_server` | 16 |
| memory SQLite may use | 256 MB |

How fast it is with 30,000 patients and 300,000 visits: [performance.md](performance.md).
