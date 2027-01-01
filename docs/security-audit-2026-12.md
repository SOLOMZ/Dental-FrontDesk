# Security & robustness audit — 2026-12-13

Scope: all first-party C (~4,300 LOC), the Cloudflare worker, and the Python
mail/knowledge tooling. Method: systematic grep for bug classes (unsafe fns,
alloc/free pairing, prepare/finalize pairing, format strings, SQL string
building, decode bounds), full reads of the highest-risk paths (clinical
bridge, audit chain, store transactions, server protocol), plus the existing
test suite and pty-level behavioral tests.

## Findings fixed in this pass

| # | Severity | Component | Finding | Fix |
|---|----------|-----------|---------|-----|
| 1 | MED | `fd_clinical.c` | `parse_tsv` used `strstr` on a **non-NUL-terminated** buffer; a scan could run past the 2 MB allocation (uninitialized tail, no NUL) | Caller NUL-terminates `buf[len]` before parse (bounded: only when `len < cap`) |
| 2 | MED | `fd_audit.c` | `fd_audit_verify_chain` returned "chain OK" (`*ok_out = true`) when `audit_iter` **errored** mid-walk — a corrupted/unreadable audit table verified as clean | Store error now sets `*ok_out = false` |
| 3 | LOW | `fd_clinical.c` | TSV output hitting the 2 MB cap was silently re-parsed on exit 0 (the overflow error was erased by the parser's reset) and presented as a complete diagnosis | Truncated output is now rejected: `engine_ok = false` + explicit error |
| 4 | LOW | `fd_tui.c` | Live-session engine handle and knowledge index never freed at exit (process-exit reclaims; cosmetic) | `fd_clinical_engine_free(g_eng)` + `fd_clinical_know_close(g_know)` on the exit path |
| 5 | LOW | indexer | Stub-marker false positives ("has **not completed** an audit" flagged real AAE consensus docs), duplicate `_build/backup` trees indexed, stub counter never incremented | Exact quarantine-banner phrases only; `_`/`.`-prefixed dirs skipped; counter fixed |

## Suspicions investigated and REFUTED (code was already safe)

- `parse_int_field` "off-by-one": the guard is `len > 20` into `tmp[24]` —
  always in bounds. (A redundant guard was added briefly, then reverted.)
- SQL injection: **zero** string-built queries; 75 `sqlite3_bind_*` calls,
  every user-controlled value parameterized.
- `strcpy` in `fd_audit.c`: both targets are `char[65]` fed by ≤64-char
  hashes / the 7-char literal "GENESIS" — size-safe.
- Format-string vulnerabilities: no `printf` family call uses a runtime
  format string.

## Verified-clean areas

- **SQLite store**: every `sqlite3_prepare_v2` has a `sqlite3_finalize` on
  all paths (checked the two-statement `cov_upsert` and the overlap-probe
  loop individually); optimistic locking via `row_version` +
  `sqlite3_changes()`; `ON CONFLICT DO NOTHING` insert path returns
  STALE_VERSION on race — correct concurrency semantics.
- **Clinical engine lifecycle**: no fd leaks on any start-failure path
  (fork error closes both pipe ends; child closes both); **no zombies**
  (every reap/timeout/cancel path ends in `waitpid`); stdout buffer is a
  fixed 2 MB cap (no unbounded growth); child stderr/stdin → `/dev/null`
  (no TUI pollution, no pipe deadlock).
- **Wire protocols** (`fd_protocol`, `fd_ipc_worker`): header validation
  (magic/version/`payload_len <= MAX`) **before** any allocation; snapshot
  decode checks `len >= 12`, `row_count <= cap`, `len >= need`; command
  decode checks minimum lengths per type.
- **TUI input**: every input buffer bounded (`search_buf` 63, `img_path`
  256, quick-book/new-patient fields via cap helpers); cell renderer clips
  at panel bounds; escape-sequence state machine consumes all SS3/CSI bytes
  (no stray literals reach handlers).
- **Cloudflare worker**: Bearer auth with constant-time compare on all
  three endpoints; `/raw` + `/ack` keys validated (`pending/` prefix,
  `.eml.enc` suffix); R1 flat namespace — no path-traversal semantics;
  ZK crypto via `crypto.subtle` (X25519 ephemeral, HKDF-SHA-256,
  AES-256-GCM, `getRandomValues` salt/IV, timing-safe compares).
- **mail_sync.py**: Message-ID is SHA-1-hashed into filenames (no traversal
  from email headers); atomic tmp→rename writes with fsync; Message-ID
  dedupe; self-test covers tamper + wrong-key rejection.

## Residual risks (documented, accepted for current scope)

1. **Localhost-only server**: `fd_server` binds 127.0.0.1; the planned
   production edge (mTLS proxy) is documented but not implemented. Any LAN
   exposure must terminate through an authenticated proxy.
2. ~~No at-rest encryption yet~~: since 2026-12-29 the clinic can be encrypted
   ([security.md](security.md)).
3. **Mail dedupe race**: two concurrent `mail_sync` processes can both pass
   the `exists()` check and double-ingest one message (harmless duplicate,
   no corruption).
4. **`/raw` key length unbounded**: an authenticated caller can pass very
   long keys (minor DoS vector against R1 lookups).
5. **Knowledge lookup wildcards**: a finding code containing `%`/`_` would
   act as a SQL LIKE wildcard in the prefix fallback — benign (read-only
   lookup, parameterized), noted for completeness.
6. **Fork-from-threaded-process**: the TUI forks the engine from a process
   with a reader thread; the child only calls async-signal-safe functions
   before `execvp` (standard, accepted pattern).
7. **Platform**: cygwin-ABI binaries + `msys-2.0.dll`; Linux build path
   exists in the Makefile but is untested.

## Second pass, 2026-12-29

All of `src/` that talks to a network, runs programs or handles files was read again. No memory
fault and no way to run a command from outside was found. Found and fixed:

| Severity | Where | Finding | Fix |
|---|---|---|---|
| HIGH | `fd_agent.c` | Ollama's cloud models run behind a local address and got patient data as if they were local | they count as a service elsewhere |
| HIGH | `fd_agent.c`, `fd_net.c` | patient data could go to a server in the network over plain http | refused unless allowed in the settings |
| MED | `fd_agent.c` | "is this address on this computer" compared the beginning of the text, so `127.0.0.1.example.com` passed | the host itself is compared |
| MED | `fd_agent.c` | the conversation so far went along to a newly chosen provider | it starts anew |
| MED | `fd_agent.c` | Claude requests used a beta feature that a HIPAA agreement may not cover | removed |
| HIGH | `fd_vault.c` | switching the encryption off, cut off half way (power, crash): the clinic was called damaged, with the advice to go back to an older copy, although all of it was there | taken back at the next start; tested at each of the 182 writes |
| HIGH | `fd_vault.c` | the same while switching it on, in the last moment: the right password was refused | the same, at each of the 186 writes |
| MED | `worker.js` | the inbox used X25519 alone: recorded mail could be read later with a quantum computer | ML-KEM-768 with it |
| LOW | `fd_agent.c` | conversations with thinking could end in HTTP 400 | thoughts go back only where they belong |
| LOW | `Makefile` | a changed header of Mbed TLS did not rebuild the objects that use it | dependencies are tracked |

## Third pass, 2026-12-29

All of `src/` was read for reads and writes past the end of memory and for plain bugs (the input
thread and the option parsing of `fd_tui.c` only skimmed), and then fed with damaged
JSON, model answers, network messages, X-ray files and texts (`test_chat.c`, `test_clinical.c`,
`test_tui.c`). Each fix marked T has a test that failed before it.

| Severity | Where | Finding | Fix |
|---|---|---|---|
| HIGH | `fd_agent.c` | a service that may see names and times only could put SQL of its own into the query by a name of exactly 157 characters and a quote, and so read more than it may | both quotes or none (T) |
| HIGH | `sqlite_store.c` | a `--restore` that broke off half way left a half copy or nothing in the clinic's place | the clinic's file is put back (T) |
| HIGH | `fd_tui.c` | the lists are read again while a menu is open: when another desk moved the visit meanwhile, "Canceled" or an insurance state went to another patient's visit | only to the visit the menu named, else a message (T) |
| MED | `fd_work.c` | an empty file read from a later line on crashed the program | read from the start (T) |
| MED | `fd_exceptions.c` | from 512 visits in the window on, or with a full list, urgent warnings could be missing | 4096 visits; the least urgent one makes room (T) |
| MED | `fd_net.c` | a piece of a model's answer that could not be read was left out without a word | the answer counts as broken off (T) |
| MED | `fd_arena.c` | memory could grow with each refresh, and a request could fail although there was room | the first block with room is used (T) |
| MED | `guard.c` | a crash inside a system function ended with exit code 0 on Cygwin: `make test` passed | a mark that only a finished suite removes |
| LOW | `fd_json.c` | `-inf`, `0x1F` and halves of emoji were taken; `\u0000` cut the text off there | refused, or replaced by U+FFFD (T) |
| LOW | `fd_lang.c`, `fd_doc.c`, `fd_clinical.c`, `fd_types.c` | reads one element past the end, a missing check for NULL, a search past the given length (its one caller prevented harm), absurd dates | bounded (T, but for the NULL) |
| LOW | `fd_tui.c` | emoji and Chinese characters counted as one column, so letters beside them were written over; a long field of them showed nothing | they take two (T) |
| LOW | `fd_tui.c` | -$0.50 was shown as $0.50, -$5.00 as $-5.00 | the sign stands in front (T) |
| LOW | `fd_chat.c` | visit number 7.9 was taken for 7 | refused |

Not done: a run with AddressSanitizer on Linux (needs a throwaway system of 1 GB). `guard.c`
sees a read or write past the end of a block, use after free and leaks, but not a read of a value
never set.

## Fourth pass, 2026-12-31

Before "NUKE DATABASE" and the packed copy went in: every way in which records can be deleted, replaced or carried away, by
somebody at an open screen, by the AI, by another program or by a mistake. All but the row marked - have a test.

| Severity | Where | Finding | Fix |
|---|---|---|---|
| HIGH | `fd_tui.c` | whoever found the screen unlocked could reset anybody's PIN, which takes the phone off too, and sign in as them later | one's own PIN once more |
| HIGH | `fd_tui.c` | the same person could set up *their* phone for whoever was signed in, or encrypt the clinic with *their* password, and lock everybody out | the same |
| HIGH | `fd_tui.c` | and could have the second copy written to a stick of their own | the same |
| HIGH | `fd_seed.c` | `--force` deleted any database it was pointed at, a real clinic too | only made-up or empty ones |
| MED | `fd_tui.c` | a form with a PIN or password half typed outlived the lock screen and went on for the next person | closed when the screen locks |
| MED | `fd_chat.c`, `fd_domain.c` | names and member numbers of patients stood in the audit log, which nothing ever deletes | numbers only; what is there already stays, or the chain would break |
| MED | `sqlite_store.c` | for a moment after encrypting, another program did not notice that the clinic was open | the file is read once more at once |
| HIGH | `sqlite_store.c` | a copy that somebody prepared could bring a trigger along that deletes all patients at the next change, long after `--restore` | triggers and views of a copy are replaced by the program's own |
| LOW | `sqlite_store.c` | `--restore` put a copy from a newer FrontDesk in place, which then did not open | refused before anything is touched (-) |
| LOW | `Makefile` | `make` alone built one object and nothing else (-) | builds all |

What was found on the way and kept out of the new parts: a daily copy counts as made when there is a file of that name, so
the nuke makes one of its own; numbers of patients would start again at 1001 and lead to old folders; the last
conversations and the kept answers of the model hold patients too.

Looked at and found right: names cannot carry control sequences to the terminal; the agent's file tools cannot reach the
database, its key or `backups`; its SQL can neither write nor read sign-ins; each of its delete operations names one record.

Open when this pass ended: the wait after wrong PINs was forgotten on a restart; `fd_server` had no sign-in; whoever has the computer's
account can delete the files without FrontDesk; nobody outside has looked at it. The fifth pass takes them up.

## Fifth pass, 2026-12-31: what was still open

| Severity | Where | Finding | Now |
|---|---|---|---|
| MED | `store_people.c` | the wait after wrong PINs began anew with each start of the program | kept in the clinic's file, written before the PIN is looked at; longest 320 seconds |
| HIGH | `fd_server.c` | every program of this computer could read and move the visits | initials, PIN and phone first; one connection has 5 seconds for it; does not start while nobody has a sign-in; the audit log names the person |
| HIGH | `saving.c`, `actions.c` | in a clinic without sign-ins the first one could be made by anybody at the screen | an encrypted clinic asks for its password. One that is not encrypted has no secret to ask for: the first start therefore asks for both |
| MED | `actions.c` | found on the way: taking the phone off asked for the PIN without counting wrong ones, so it could be guessed there | goes the same way as signing in, digits included |
| - | the computer's account | whoever has it can delete files without FrontDesk | cannot be prevented by a program. The alerts name a second copy that is missing, old or on the same disk |
| - | the review | nobody outside has done one | cannot be done from here. [What to attack first](security.md#for-the-reviewer) is written down |

The files named in the older tables have been cut into parts since: `fd_tui.c`, `fd_agent.c`, `sqlite_store.c` now include theirs from `parts/`
([architecture.md](architecture.md#files-in-parts)).

## Sixth pass, 2026-12-31: before a release

Several AI agents, each with one area and the rule to prove what it says with a program. All but the rows marked - have a test.

| Severity | Where | Finding | Now |
|---|---|---|---|
| HIGH | `store_copies.c` | the check for triggers in a prepared copy looked for `trigger`, SQLite takes `TRIGGER` too; rules of a table (`CHECK`, `ON DELETE CASCADE`) were not looked at at all | nothing but rows is taken from a copy: a new file with the program's own tables is built beside the clinic |
| HIGH | `store_copies.c` | a copy brought its settings along: where the AI, text messages, insurance checks and the second copy go | those stay as this computer has them |
| HIGH | `store_copies.c` | after restoring a copy with another key neither password opened the clinic (the one before was kept) | the key file of the copy comes along, the old one is kept |
| HIGH | `fd_net.c` | a `.curlrc` in the home folder could switch off certificates and ML-KEM, and send past `Ctrl+X` | curl does not read it |
| HIGH | `mail_sync.py` | 50 mails with a known Message-ID filled the mailbox for good, and a stranger could suppress a mail that way | acknowledged; told apart by the whole mail; all pages of the list are read |
| MED | `store_copies.c` | a power cut while restoring could leave no clinic, and the next start an empty one | one rename; a program that has the clinic open is seen whatever key it uses |
| MED | `doc_pdf.c`, `doc_office97.c` | a PDF of 460 bytes kept the reader busy for ever, others of a few KB for minutes | the endless loop ends; no file gets more than 20 seconds |
| MED | `actions.c`, `saving.c` | the address of the text service could be changed at an open screen, and the stored key went there | one's own PIN once more |
| MED | `records.c` | a text went out although "tried" could not be written down, so it could go out twice (-) | it does not |
| MED | `fd_send.c` | an answer by FHIR was read without looking at the kind of cover, or whether it was withdrawn or still waiting | dental cover is asked for and preferred; only a finished answer counts |
| MED | `fd_clinical.c` | the X-ray engine was looked for in the working folder and the one above, and started | only beside the program |
| MED | `fd_launcher.c` | Windows took `Cabinet.dll` from beside `fd_unified.exe`, and `msys-2.0.dll` from the folder it was started from, into the program that gets the password | the launcher's own only from System32 (`make bundle` checks that); the folder it is started from is not searched |
| MED | `fd_net.c` | on a computer without a graphics driver the model or the X-ray engine would have loaded a planted `vulkan-1.dll` or `nvcuda.dll` from there; `fd_chat.exe` started by itself too | not searched by any of our programs, nor by what they start |
| LOW | `fd_vault.c` | an encrypted file moved into another patient's folder opened there | it holds the patient's number; files from before do not |
| LOW | `fd_vault.c` | a small `.fdz` could claim a gigabyte and take a quarter of an hour (-) | refused at once |
| LOW | `fd_chat.c`, `fd_voice.c` | `-Cloud` in capitals passed for a model of this computer; `Ctrl+X` did not cut one that Ollama passes on; `127.0.0.1.example.com` passed for this computer in dictation | the same check everywhere |
| LOW | `fd_tui.c` | files that were open when the computer went off lay readable until somebody typed the password (-) | removed before it is asked for |
| LOW | `worker.js` | without `SYNC_TOKEN` the word "undefined" opened the mailbox (-) | refuses everybody |
| LOW | `make_dist.py` | the packages of 29 December lacked the fixes of the 31st (-) | does not pack programs that are older than the sources |

Found and left: single old pages can be put back into the file ([security.md](security.md)); the packages have no signature.

Not covered: the agents for `src/net/` (`fd_server`, `fd_host`), for what a hostile model can do, and for sign-in and lock
screen were stopped before they had looked. For those three areas this pass says nothing.
