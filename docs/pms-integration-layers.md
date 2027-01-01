# PMS Integration Layers & Handoff Rules

> Keep the Practice Management System as the single system of record; wrap
> it with dedicated layers that **write data back automatically** rather than
> dumping tasks into separate portals or staff inboxes.

| Stack Layer | Operational Job | Non-Negotiable Integration Rule | Representative Tools |
|---|---|---|---|
| **1. Core PMS (System of Record)** | Master schedules, clinical charts, ledgers, fee schedules, coverage tables. | Must expose live read/write sync via API, cloud connectors, or native modules. | Open Dental (open API/bridges), CareStack / Denticon, Dentrix Ascend, Curve Dental |
| **2. Scheduling, Intake & Engagement** | Real-time online booking, after-hours call capture, digital intake, insurance card uploads, waitlist fills. | Writes bookings, medical histories, and card images **directly into PMS patient records** — never a standalone inbox. | NexHealth, Dental Intelligence, Weave, Yapi |
| **3. Insurance Verification & Claims** | Automated eligibility checks, benefit breakdowns, e-claims with attachments, electronic remittances. | Populates PMS coverage tables automatically; flags missing pre-authorizations before the appointment date. | Vyne Trellis, DentalXChange, Dentifi, mConsent |
| **4. Specialist Referral Loop** | HIPAA-compliant packets (radiographs, notes, insurance), booking-status tracking, returned outcome reports. | Replaces unencrypted email/fax with a shared, timestamped case record visible to both offices. | CaseLink, PepCare, Refera.io, OneClickReferral, CareStack referrals |

## Critical handoff rules (implemented in libfrontdesk)

1. **Gate bookings with a verification status.** Newly booked appointments
   with missing payer details are tentative and flagged "insurance
   incomplete" in the PMS (`fd_schedule_book` sets
   `INS_TENTATIVE_PENDING_CARD` when coverage is missing/inactive).
   Automated intake link + 48-hour escalation; appointments move to
   confirmed only after coverage clears.
2. **Separate booking automation from benefit accuracy.** Schedulers/AI
   receptionists confirm carrier acceptance and write slots, but do NOT
   verify procedure-level benefits. Verification triggers automatically 3–5
   days before every visit (`EXC_INS_UNVERIFIED` window =
   `FD_VERIFY_WINDOW_DAYS`) to catch frequency limits, waiting periods, and
   pre-auth requirements.
3. **Track backlogs, not just completed tasks.** One daily exception queue
   (`fd_build_morning_queue`) for unverified appointments, open
   predeterminations, and unbooked referrals. Automated referral tracking
   shortens stalled-case detection from 2–4 weeks to 5–7 days and lifts
   referral-to-booking conversion from ~45–60% to 65–78%.

## Local architecture mapping

This repository implements the clinic-side edge of layers 2–4:

- `fd_server` (single-writer daemon) = the write-back engine: every
  booking, verification result, waiver, and referral touch lands in the
  SQLite store of record inside `BEGIN IMMEDIATE` transactions.
- `src/client/fd_send.c` = insurance checks and text messages, started by a person
  (layer 2/3 integration edge) with the `outbox_jobs` table providing
  offline survivability and exponential-backoff drain.
- Referral FSM (`ReferralState`, 3-touch cadence) = layer 4 tracking.