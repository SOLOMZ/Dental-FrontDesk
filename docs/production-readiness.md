# Production readiness — honest assessment (2026-12-13, updated 2026-12-31)

## What changed on 31 December 2026

- **Settings on a tab of their own** (`F11`), colours and the companion's looks included, and deleting all records, with
  [what guards that](security.md#deleting-everything).
- **Packed copies** with a key of their own, to take along ([backup.md](backup.md#a-packed-copy-to-take-along)).
- **Closed**: guessing a PIN by restarting the program; `fd_server` without a sign-in; the first sign-in made by a stranger.
- **An alert** when there is no second copy, an old one, or one on the clinic's own disk.
- **A sixth pass before a release** found 19 things and closed them: restoring copies, `.curlrc`, the mail bridge, planted DLLs, PDFs that
  never end ([the table](security-audit-2026-12.md#sixth-pass-2026-12-31-before-a-release)). **Still open before a release**:
  nobody has attacked `fd_server`, `fd_host`, the limits of the AI and the sign-in in that pass.
- The large source files were cut into parts, a frame takes a quarter less time, and every program less memory
  ([performance.md](performance.md)).

## What changed on 29 December 2026

- **The clinic has to be encrypted**: the first start asks for the password, and there is no way around it.
- **A second step at the sign-in**: six digits from an app on the phone, for one person or for everybody.
- **Text messages and insurance checks are sent**, when a person says so, through Twilio, Stedi (USA) or a
  FHIR R4 address (elsewhere). What goes out: [security.md](security.md#text-messages-and-insurance-checks).
- **Linux**: all 12 parts of the tests pass there again, 1,266 checks under the guard on memory (Alpine, x86-64). That
  found a missing include and a fault of zig 0.16's C library that could have ended the program; `tools/zig_libc.c`
  goes around it.
- **Encryption** of the database, its copies and the patients' files with a password
  (AES-256-GCM-SIV, Argon2id, a recovery code), of every connection with ML-KEM-768 beside X25519,
  and of the email inbox with both.
- **A service elsewhere gets names and visit times only**, by default and enforced by the program.
- **`Ctrl+X` disconnects** all of FrontDesk at once.
- **The model on this computer answers sooner**: figures in [performance.md](performance.md).
- **A second backup on another disk**: a folder in the settings (`A`, "Rooms, lock, second backup,
  phone for all") gets the daily copies and the patients' files, which no copy held before.
- **Lists that other dental programs have and this one lacked**: visits missed or canceled and not booked
  again, patients not seen for 6 months with nothing booked, balances by age (0-30, 31-60, 61-90,
  over 90 days; payments go to the oldest charges).
- **Smaller and faster**: `fd_unified.exe` 53 MB instead of 170 MB; looking up a day or a free room no longer
  takes longer with every year of visits; a frame costs about a quarter to a third less.
- **Fixed, privacy**: Ollama's cloud models counted as models on this computer; a server on the
  network could get patient data over plain http; whole conversations went along when the provider
  was changed. All in [security.md](security.md).

## What changed on 28 December 2026

- **Arabic**: the first start asks for Arabic or English; every screen, form and
  message follows, laid out from the right.
- **Arabic speech** by Cohere Transcribe Arabic, on this computer.
- **Model options** (temperature and the others) in the settings, checked when typed.
- **`fd_host`** serves the language and speech models of one computer to others:
  TLS 1.3, the server proven by the pairing code, an access key, limits on size and
  number of requests, nothing kept on disk. It hands out models, not the database.
- **Fixed, a privacy fault**: with `http_proxy` set, requests to a model on this
  computer went to that proxy, patient data included. They now never do.
- **Fixed**: Arabic was boxes in the classic Windows console, whose fonts have no joined
  letters; the program brings its own.
- **Fixed**: a request could hang when a model was started at the same moment; a
  client that left while `fd_server` was writing to it; a model server that could
  outlive the program.

## What changed on 25 December 2026

Done since the first assessment:

- **Sign-in**: initials and a PIN (salted PBKDF2-SHA-256, 100,000 rounds, slower
  after wrong tries); the lock screen hides everything. The audit log names the
  person as well as the source (`DESK/JD`, `AGENT/JD`).
- **Backups**: one a day by itself, on demand, and from the command line, each one
  checked; restoring keeps the present file. A damaged database is reported at
  start instead of being used.
- **Every desk job has a form**, saved through the same checks, transaction and
  audit entry as the agent's operations.
- **Stock**, with one low-stock rule for the screen, the alerts and the agent.
- **Packages** for Windows, Linux and macOS (`make dist`), measured memory
  ([performance.md](performance.md)), and the whole test suite with a
  guard on memory (`tests/guard.c`); before that under the Linux sanitizers.

Still open, and yours to decide before real patients:

1. **The computer's own disk encryption** (BitLocker, LUKS, FileVault) covers what FrontDesk cannot: swap, sleep
   mode, the X-ray device's own files.
2. **Accounts and agreements.** Text messages and insurance checks need an account at the service and its signed
   agreement (BAA in the USA). They were tested against a server of our own and, with made-up keys, against the real
   ones, which refused them as documented; never with a real account.
3. **The second backup has to be switched on** and needs a disk of yours: until then all copies are on
   the clinic's own disk. Try a restore from it once (`fd_tui --restore`).
4. **The macOS programs have never run on a Mac** and are not notarized.
5. **The X-ray findings are weak hints**: right in 3 of 4 alarms about impacted teeth, in 1 of 3 about caries, and it
   misses more caries than it finds (section 2). It is no medical device, and no dentist has judged it.
   Whether its training films may be used commercially is unclear, too: the DENTEX record says CC BY 4.0, its authors'
   page at Hugging Face CC BY-NC-SA 4.0. Ask the authors before selling FrontDesk with these weights.
6. One computer at a time writes: `fd_server` asks for a sign-in but listens on this computer only.
   `fd_host` shares the models between computers, not the patients.
7. **Nobody outside has reviewed the security.** [What to attack first](security.md#for-the-reviewer) is written down for whoever does. The new parts and `fd_host` were read again on 2026-12-29 and the finds
   corrected, but by the one who wrote them. For `fd_host` open to the internet (`--internet`) a VPN between the places is
   the safer choice.
8. **The Arabic texts** were all proofread on 2026-12-29 and corrected, but not by a native speaker working at a front desk.

The question: *can this ship as production grade with actual dental
knowledge (DentBank merged)?* The honest answer splits the system in two,
because the two halves have completely different evidence profiles.

## Verdict

| Layer | Verdict | Basis |
|-------|---------|-------|
| **Operations** (scheduling, insurance, referrals, claims outbox, audit) | **Production-capable architecture — hardening list remaining** | Deterministic business logic, more than 1,200 checks green, tamper-evident audit chain, parameterized SQL, measured 0.1 ms UI budget |
| **Clinical AI** (radiograph diagnosis, finding→action mapping) | **NOT production grade — and no code change can make it so** | Weak model, measured on 74 films of one collection; knowledge base with zero clinician sign-off; no clinical validation; no regulatory clearance |

No amount of software engineering proves clinical validity. What *can* be
proved — and what this document does — is that the architecture is sound
enough that the clinical layer can be swapped from demo-grade to validated
components **without redesign**, and that every place the system touches
clinical judgment is explicitly gated, labeled, and audited.

## 1. Operations layer: what is proven

- **Deterministic correctness**: visit/insurance/referral FSMs with edge
  tables, optimistic concurrency (`row_version`), chair+provider overlap
  rejection, 48 h pre-auth hard stop — all under `make test`.
- **Tamper evidence** (not proof: the chain has no key, so whoever can open the
  file can compute it anew): SHA-256 hash-chain audit log (NIST-verified pure-C
  implementation), GENESIS root, chain verification with break reporting —
  the fix in this audit pass (finding #2) closed the last "verify reports
  success on unreadable table" hole.
- **Data safety**: WAL mode, `BEGIN IMMEDIATE` transactions, foreign keys,
  integer-cents money, UTC timestamps; SQL 100% parameterized (75 binds,
  zero string-built queries).
- **Resource discipline**: no leaks, bad accesses or undefined behaviour in the
  whole test suite under the Linux sanitizers (one leak per agent reply was found
  that way and fixed); bounded buffers everywhere; measured latency
  (nav p99 ≈ 42–66 µs vs 100 µs budget) and memory (~780 KB structured
  state).
- **Protocol safety**: magic/version/length validation before allocation on
  both wire protocols; non-blocking state machines; no fd leaks, no zombies.

### Hardening list before real deployment

1. ~~At-rest encryption~~: done, see [security.md](security.md). An outside review is still open.
2. Authenticated edge: `fd_server` asks for initials, PIN and phone, and is localhost-only by design; LAN exposure
   needs a proxy with mutual TLS in front, since the PIN is not encrypted on its way.
3. Real PMS write-back: the store is the system of record *here*; production
   needs the [PMS integration layers](pms-integration-layers.md) 1–3 with conflict
   resolution.
4. HIPAA operational controls: BAA-covered hosting and a copy outside the building (a
   network drive can be the second backup). Signing in with a second step, per-person audit entries,
   encryption, daily backups and the second one are done. The stricter Security Rule (encryption and sign-in with two
   factors required) is [now expected for July 2027](https://hklaw.com/en/insights/publications/2026/07/hipaa-security-rule-amendments-now-projected-for-july-2027).
5. Multi-user: single-writer daemon is per-machine; a clinic-wide deploy
   needs the PMS as the true system of record.

## 2. Clinical layer: why it is not production grade

The evidence is in the components themselves, not in opinion:

- **The engine says so.** `dentasm` prints its own banner: *"research
  prototype, not a medical device"*, and the client says at every result that it
  is a hint and no diagnosis.
- **The numbers say so.** Trained on 2026-12-29 with `dentharness/tools/train_dentex.py`
  on [DENTEX](https://zenodo.org/records/7812323) (whole-jaw films), measured on
  its 74 test films, which were used for nothing else; both engines read them through
  the whole way from the file to the finding:

  | Finding | Found | Right when it says so | Wrong alarms a film |
  |---|---|---|---|
  | K01.1 impacted tooth | 42 of 58 (72 %) | 42 of 57 (74 %) | 0.2 |
  | K02.52 caries into dentin | 82 of 201 (41 %) | 82 of 247 (33 %) | 2.2 |
  | K02.53 caries into pulp | 15 of 51 (29 %) | 15 of 43 (35 %) | 0.4 |
  | K04.5 apical periodontitis | 3 of 11 (27 %) | 3 of 5 | 0.03 |

  The tooth number was right in 304 of 384 places (79 %). It looks at 8 places a
  film at most, knows these four findings only, and reads whole-jaw films only: all 74
  were let in, and none of the other pictures tried (pieces, turned, negative, text, noise;
  made by us, no real small films). Films of another
  device or country can do worse; nobody has measured it.
- **So it drafts next to nothing.** A finding turns into a booking draft only if the model
  was right at least every second time in that test: K01.1 alone. The rest says
  "the dentist looks at the film first", and shows how often it was right.
- **The knowledge base says so.** DentBank's own README and
  `CLINICAL_GUIDANCE_AUDIT_2026-10.md`: *"no topic file records qualified
  clinician sign-off"*, all 552+ files `under_review`, 364/552 without
  named `canonical_sources`, 268 generic stubs quarantined. The merge
  preserved every one of those flags (265 stubs indexed as `is_stub=1` and
  labeled `[STUB]` in the UI; 196 sourced topics labeled `[SOURCED]`).
- **The mapping is curated demo-grade.** 22 ICD→CDT/referral entries,
  explicitly labeled as such in `docs/unified-client.md`. Real deployment
  needs a clinically-maintained mapping with owner and review cadence.

### What production would actually require

1. **A far better, validated model**: many more films with a clear licence, from several
   devices, judged by several dentists. `dentharness/tools/train_dentex.py` trains,
   measures and exports; its numbers go into `TESTED` in `fd_clinical.c` and into `chat.asm`.
2. **Clinician-approved knowledge** — DentBank's review pipeline
   (`SOURCE_CHECK`, `CLINICAL_GUIDANCE_AUDIT`) driven to sign-off; the
   `[SOURCED]`/`[UNVERIFIED]` badges already give the UI the hooks to
   *refuse* to cite unapproved topics if policy requires.
3. **Regulatory clearance** — CAD/CAM decision-support is SaMD (FDA 510(k)
   / EU MDR Class IIa+ depending on claims); "not a medical device" claims
   only hold while output is decision-*support* for licensed clinicians.
4. **Clinical workflow validation** — the pre-auth gate and referral drafts
   are *proposals a human confirms*; autonomous booking from a finding is
   never enabled and should not be.

## 3. What the DentBank merge added (real knowledge, real provenance)

`knowledge/dentbank/` (563 files) is indexed by `tools/build_knowledge_index.py` into
`knowledge/knowledge.db`:

- **138 unique ICD-10 codes**, 1,676 code rows (ICD-10 + CDT + MeSH),
  196 topics with canonical sources, 265 quarantined stubs flagged.
- `fd_clinical_know_lookup()` resolves any engine finding code — exact,
  then hierarchical prefix (`S02.5XXA` → `S02.5`) — preferring exact >
  non-stub > most-sourced.
- The TUI finding inspector now cites the reference topic with a provenance
  badge (`[SOURCED]` / `[UNVERIFIED]` / `[STUB]`), and headless `--diag`
  prints citations for review-only findings (verified: K02.3 → *"Early
  Childhood Caries (ECC): AAPD Staging..."*, K00.2 → *"Dens Invaginatus
  (Oehlers Types I-III)"*).
- Coverage gap handled honestly: DentBank indexes caries at K02.3/K02.51/
  K02.9 granularity while the engine emits K02.52 — those findings fall
  through to the curated CLIN_MAP (action) and show no citation when the
  knowledge base has nothing (no fabricated references).

**What this proves:** every clinical suggestion in the client can now carry
a named, traceable source from a 563-file, specialty-organized knowledge
base — explainability that a hardcoded table never had.

**What it does not prove:** that any DentBank content is clinically
correct. Its own audit says it isn't yet approved. The system's job is to
make that status *visible* at the point of use — which it now does.

## 4. Bottom line

- **Shipping the operations product**: not impossible — the architecture is
  proven, tested, audited; the hardening list above is engineering work with
  known shapes.
- **Shipping autonomous clinical AI**: impossible today, and impossible for
  any codebase without trained+validated models, clinician-approved
  knowledge, and regulatory clearance. The client is built so that when
  those arrive, they plug into existing seams (weights path, knowledge
  index, mapping table) with the safety rails (banners, badges, pre-auth
  gates, audit chain) already in place.