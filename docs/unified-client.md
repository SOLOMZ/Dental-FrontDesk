# Unified client: one executable, operations + clinical AI

`fd_tui.exe` **is** the single software client. It runs the full FrontDesk
operations workspace (F1–F5, stock on F10) *and* drives the merged `dentasm` clinical-AI
harness (F6) as an integrated engine — one process, one UI, one audit chain.

```
┌────────────────────────── fd_tui.exe (unified client) ──────────────────────────┐
│  F1 Board · F2 Alerts · F3 Calendar · F4 Referrals · F5 Outbox · F10 Stock      │
│  F11 Settings: rooms, sign-ins, colours, services, copies, safety               │
│  F6 X-RAY ── fd_clinical ──► dentasm (GPU) or fd_dentcpu (CPU), child process   │
│        ▲                                   fork/exec, piped stdout, TSV out     │
│        │                                   weights resolve beside the engine    │
│  findings → ICD-10-DA/SNODENT → curated mapping → CDT draft / referral          │
│  [S] handoff → quick-book form (prefilled) or DRAFT referral → same store,      │
│               same FSMs, same pre-auth gates, same audit hash-chain             │
└──────────────────────────────────────────────────────────────────────────────────┘
```

## Why a bridge, not one binary

`dentasm` is a zero-bloat native PE (NASM, no libc, its own `_start`, direct
`nvcuda.dll` driver path). The client is cygwin C11 + SQLite. Merging them
into a single linked image would couple two incompatible ABI/runtime worlds
for no gain — so the client spawns the engine as a **child process** with the
same IPC discipline as `fd_server`: piped stdout, non-blocking
drain in the UI poll loop, child stdin/stderr → `/dev/null` (the TUI screen is
never polluted), hard kill deadline (120 s), graceful "engine unavailable"
degradation (operations keep working with no GPU / no engine present).

## The F6 workflow

1. Select a patient's appointment on the board (associates the run).
2. `d` (or `F6` / `ESC [ 17~`) → diagnosis workspace.
3. `i` → type the radiograph path (DICOM grayscale, or 16-bit raw; square raw
   sizes are inferred from the file), `Enter` → reads it, on the GPU if there is
   one, else on the CPU. The header shows `X-ray: running` → `done (GPU)` or
   `done (CPU)`.
4. Findings list (ROI, quadrant, FDI, code, finding, p) + finding inspector
   with the mapped **suggestion** and how often the model found such a thing and was
   right about it in the test. That it is a hint and no diagnosis stands above every result.
5. `s` → **clinical → operations handoff**:
   - procedure suggestion → quick-book form prefilled (patient id + CDT);
     booking goes through `fd_schedule_book`, so chair/provider conflict
     checks and the 48 h pre-auth hard stop apply exactly as manual bookings;
   - referral suggestion → a `REF_DRAFT` referral (urgent) is inserted for
     the patient and audited.
6. Every completed run appends a `DIAGNOSIS` audit entry (image, patient,
   findings count, modality, confidence) to the same SHA-256 hash-chain.

`b` opens the quick-book form manually from any view. Headless mode:
`./fd_tui --diag IMAGE` prints engine result + mapped actions and exits
(`make diag-smoke` runs it on the synthetic fixture).

## Finding → action mapping (curated, demo-grade)

| ICD-10-DA / SNODENT | Action |
|---|---|
| K02.51 | PROCEDURE D1208 (fluoride/prophylaxis) |
| K02.52 / K02.62 | PROCEDURE D2391 (composite restoration) |
| K02.63 / K04.5 | PROCEDURE D3330 (root canal track) |
| K04.6 / K04.7 | REFERRAL ENDODONTIST (abscess, urgent) |
| K08.3 / K01.0 | PROCEDURE D7240 (surgical extraction — **pre-auth**) |
| K01.1 / K00.1 | PROCEDURE D7210 (surgical extraction — **pre-auth**) |
| K09.0 / M27.40 | REFERRAL ORAL_SURGEON |
| M27.52 / M27.53 | REFERRAL ENDODONTIST (revision) |
| S02.5* | REFERRAL ENDODONTIST (traumatic fracture) |
| K02.3 / K03.* / K04.3 | REVIEW ONLY |
| anything else | REVIEW ONLY (unmapped) |

What the bundled model gets wrong more often than right (`TESTED` in `fd_clinical.c`: K02.52, K02.53,
K04.5) is REVIEW ONLY whatever the table says; from K01.1 it still drafts.

D72xx codes are CDT family 72 → `fd_is_major_procedure()` → the IN_CHAIR
pre-auth gate and 48 h hard stop fire on drafted bookings. That handoff is
the point: a GPU finding becomes a governed operational action, not a
free-text suggestion.

**The mapping table and the engine itself are a research prototype.** The
engine's own banner ("not a medical device: findings need clinician review")
is surfaced in the UI, and the inspector footer repeats it. No autonomous
diagnosis or treatment decision is made anywhere in the client.

## Verified (2026-12-13)

- `tests/test_clinical.c`: TSV parse (real engine output shape), mapping,
  engine location — **ALL PASS**, no GPU needed (part of `make test`).
- CPU engine: the same test decodes DICOM, refuses damaged files and a picture that is
  no whole-jaw film, and compares a run with values recorded from the GPU engine
  (`tests/docs/jaw.gray`, an invented picture, nobody's film).
- Both engines on the 74 test films of DENTEX (2026-12-29): the same findings on 72 films;
  of 342 findings 5 differ by more than 0.006, the most by 0.065.
- `make diag-smoke`: full headless round-trip with that picture: 4 findings, mapped actions printed.
- pty-driven UI test: board selection → F6 → typed path → GPU run → findings
  rendered → arrow to finding #2 → `s` → quick-book prefilled `D2391` → Esc
  (no booking) → audit row `DIAGNOSIS image=... patient=1002 findings=173`.
- Full `make test` still green after integration (domain, clinical, IPC,
  smoke, LAN).

## Honest caveats

- The bundled `dentnet_v1.dnet` was trained on 2026-12-29 with
  `dentharness/tools/train_dentex.py`. It reads whole-jaw films only, knows four findings and
  is wrong in two of three alarms about caries: the numbers are in
  [production-readiness.md](production-readiness.md), section 2.
- Engine latency: ~0.7–1 s per radiograph (GPU or CPU). The UI
  never blocks: the run is async, status bar + view show progress.
- The engine's own TUI/chat (`dentasm` with no args) remains available as a
  standalone clinical console; the unified client consumes its TSV output.