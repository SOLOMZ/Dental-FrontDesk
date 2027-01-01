# Escalation and Decision Matrix

> Front-desk staff resolve routine exceptions directly; escalate only when
> the threshold below is triggered.

| Exception Scenario | Front-Desk Action | Escalate To | Trigger / Deadline |
|---|---|---|---|
| **Inactive insurance discovered on day of visit** | Present self-pay fee or in-house membership plan; collect at check-in or reschedule. | **Office Manager** | Patient disputes coverage status or refuses out-of-pocket estimate. |
| **Mandatory pre-auth missing within 48 hours** | Call patient to choose between a signed financial waiver or rescheduling. | **Dentist** | Treatment is clinically urgent (acute infection, fractured tooth) and cannot wait. |
| **Payer denies pre-auth for missing clinical proof** | Pull exact denial reason code and attach it to the patient task. | **Dentist / Clinical Lead** | Same day, so clinical narrative or updated radiograph is returned within 24 hours. |
| **Urgent specialist referral unbooked past 7 days** | Complete Day 5 SMS and Day 7 call; document patient barrier in tracker. | **Referring Dentist** | Endodontic pain, suspicious lesion, or surgical extraction still unbooked at Day 7 (Day 14 for routine). |
| **Out-of-network balance or plan downgrade surprise** | Explain benefit limitation in plain language with a written itemized estimate. | **Office Manager** | Estimated patient balance exceeds office courtesy-adjustment threshold or requires a custom payment plan. |

## Enforcement in code

- Pre-auth hard stop: `fd_preauth_stop_due()` + `FD_ERR_PREAUTH_REQUIRED`
  gate `VISIT_IN_CHAIR` until `preauth_approved` or
  `financial_waiver_signed` (src/core/fd_domain.c).
- Urgent-referral escalation: `Referral.urgent` shortens the AT_RISK
  window from Day 14 to Day 7 (`fd_referral_next_touch`,
  src/core/fd_domain.c).
- Insurance states: `INS_INACTIVE_OR_MAXED` appointments surface in the
  Morning Exception Queue for same-day resolution.