# Morning Exception Queue SOP (40-minute block)

> Run during the first minutes of the shift — before patient arrivals and the morning
> huddle — to prevent chairside billing surprises, denied claims, and
> dropped specialist care.

Automated data source: `fd_build_morning_queue()` (src/core/fd_domain.c),
rendered in the TUI under **F2 Alerts** with red/amber count
badges. Every item touched must leave with either a cleared status or a
dated next-action flag — never unmarked on the schedule.

## 1. Clear Unverified Insurance — 15 min (strict date order: Today → Tomorrow → 3–5 days out)

1. **Pull the exception list.** Filter the PMS schedule for appointments
   flagged `Unverified` or `Insurance Incomplete` (`EXC_INS_UNVERIFIED`,
   `EXC_STALE_VERIFY`). Never skip re-verification if >30 days have passed
   since the last check (`FD_STALE_VERIFY_DAYS`) or a new plan year started.
2. **Confirm benefit rules beyond active status.** Check active dates,
   in-network status for the specific rendering provider, remaining annual
   max, remaining deductible, waiting periods, frequency limits, and
   missing-tooth clauses. Dual coverage: confirm primary vs. secondary order
   (birthday rule for dependents).
3. **Update the PMS coverage table.** Enter verified figures directly into
   the coverage table (`fd_coverage_update`) — not free-text notes — so
   treatment estimates calculate accurately. Attach the portal PDF or
   screenshot; log date, portal/rep name, and reference number.
4. **Resolve missing/inactive coverage immediately.**
   - *3–5 days out:* send the digital insurance card upload link via SMS;
     leave the appointment `Tentative` (`INS_TENTATIVE_PENDING_CARD`).
   - *Within 48 h:* call the patient. If coverage cannot be verified or has
     terminated, present the out-of-pocket cash estimate and secure payment
     agreement or reschedule before the chair is held.

Uniform note format (Documentation Standards):
`[Date] | [Initials] | [Portal/Rep + Ref #] | [Verified Status / Action Taken] | [Next Follow-Up Date]`
— produced by `fd_format_note()`.

## 2. Audit Pending Pre-Authorizations — 10 min (major treatment within 14 days)

1. **Separate mandatory approvals from optional estimates.** Filter upcoming
   crowns, bridges, implants, periodontal surgery, and orthodontics
   (`fd_is_major_procedure`: CDT families 42xx, 60xx, 62xx, 72xx, 80xx–89xx).
   Prioritize mandatory **pre-authorizations** over optional
   **pre-determinations**.
2. **Check submission completeness.** Diagnostic radiographs, periodontal
   charting, and the clinical narrative attached before clearinghouse
   transmission.
3. **Chase stalled payer responses.** Flag anything pending >10 business
   days. Payer portal first; call provider services only if the portal is
   blank or shows missing documentation. Log follow-up date + reference
   number in the PMS claim tracker.
4. **Enforce the 48-hour hard stop.** `fd_preauth_stop_due()` fires when a
   mandatory pre-auth is still pending <48 h before the procedure. Call the
   patient; offer two options only: sign a written financial responsibility
   waiver (`financial_waiver_signed`), or move the appointment out 10–14 days.
   The domain core **refuses** `VISIT_IN_CHAIR` for such procedures
   (`FD_ERR_PREAUTH_REQUIRED`) until waiver or approval exists.

## 3. Work Unbooked Specialist Referrals — 10 min (outbound cases stalled 5–7 days)

1. **Pull the referral exception report** (`EXC_REFERRAL_STALLED`): outbound
   cases stuck in `Sent` / `Patient Contacted` with no confirmed date.
2. **Verify the packet reached the specialist** (radiographs, tooth numbers,
   clinical notes, active insurance). Resend missing items immediately.
3. **3-touch cadence** (`fd_referral_next_touch`):
   - *Day 5:* brief HIPAA-safe text offering booking help (`SMS`).
   - *Day 7:* live phone call; offer direct connection or an alternate
     in-network specialist (`CALL`).
   - *Day 14:* move to `At Risk`; route a task to the referring dentist.
   Urgent referrals (endo pain, lesion, surgical extraction) escalate at
   Day 7 per the Escalation Matrix.
4. **Close the loop on completed consults:** returned specialist reports
   from the prior 24 h → upload notes/imaging to the chart, set referral
   status `Outcome Returned`, schedule follow-up restorative work.

## 4. Brief the Team at Morning Huddle — 5 min

3-point summary to dentist, hygienists, and office manager:

- **Same-day coverage holds:** patients arriving today with inactive
  coverage, exhausted maximums, or unsigned financial estimates.
- **Chairside pre-auth blockers:** scheduled major procedures waiting on a
  patient waiver or payer decision.
- **High-priority referral delays:** urgent endo/oral-surgery/pathology
  referrals unbooked past 7 days needing a direct doctor call.

## Ownership

One front-desk coordinator owns the queue each day, with a cross-trained
backup designated before vacations/absences. End the block at **zero
unflagged items**.