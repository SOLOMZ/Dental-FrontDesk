---
id: "maximum_recommended_dose_mrd_mg_kg_absolute_limits"
title: "Maximum Recommended Doses of Dental Local Anesthetics: US FDA Labeling per kg, Absolute Limits and Cartridge Contents"
specialty: "13 Dental Anesthesiology"
subspecialty: "Local Anesthetic Pharmacology"
icd10_codes: []
cdt_codes: []
mesh_terms: ["Anesthetics, Local", "Lidocaine", "Carticaine", "Mepivacaine", "Prilocaine", "Bupivacaine"]
evidence_level: "US FDA prescribing information (DailyMed), checked 2026-11-25"
clinical_safety_level: "Critical"
canonical_sources:
  - "Articaine HCl and Epinephrine Injection prescribing information. DailyMed set ID d9402ac2-fedd-4fb0-90a3-2c466a786526."
  - "Lidocaine HCl 2% and Epinephrine 1:100,000 Injection (dental) prescribing information. DailyMed set ID 1afeb9e0-1f86-43d8-ad37-c69ca783c39e."
  - "Mepivacaine HCl 3% Injection (dental) prescribing information. DailyMed set ID c9a5a849-d010-4637-a66a-c26176401fbd."
  - "4% Citanest Plain Dental (prilocaine HCl) Injection prescribing information. DailyMed set ID db23a56f-1e41-4843-9220-1b2e3059db41."
  - "Marcaine 0.5% with epinephrine 1:200,000 (dental) prescribing information. DailyMed set ID 3e196aa4-0b01-44db-9267-98a995b54743."
last_reviewed: "2026-11-25"
status: "under_review"
review_status: "ai_drafted_source_linked_pending_clinician_signoff"
---

# Maximum Recommended Doses of Dental Local Anesthetics (US FDA labeling)

> **Review status: source-linked draft, not clinician-reviewed.** Values were checked on 2026-11-25 against the US prescribing information listed in Section 5 (dentasm source check). Products, cartridge volumes and limits differ between manufacturers and countries: confirm against the label of the product in hand. The previous topic stub (Clark's rule, "rule of 2s") was replaced; only labeled statements are given below.

## 1. Labeled maximum doses

| Agent (US dental cartridge) | Cartridge | mg per cartridge | Labeled maximum |
|---|---|---|---|
| Articaine 4% with epinephrine 1:100,000 or 1:200,000 | 1.7 mL | 68 mg | 7 mg/kg articaine and 0.0017 mg/kg epinephrine (0.175 mL/kg) for healthy adults; the same per-kg limits for pediatric patients 4-16 years [1] |
| Lidocaine 2% with epinephrine 1:100,000 (or 1:50,000) | 1.7 mL | 34 mg | Healthy adults: keep below 500 mg and in any case not more than 7 mg/kg (3.2 mg/lb) [2] |
| Mepivacaine 3% plain | 1.7 mL | 51 mg | Up to 3 mg/lb (6.6 mg/kg); total for all injected sites at one sitting not more than 400 mg in adults [3] |
| Prilocaine 4% plain | 1.8 mL | 72 mg | Within a two-hour period: below 70 kg, 8 mg/kg (4 mg/lb); 70 kg and above, 600 mg ("8 cartridges") [4] |
| Bupivacaine 0.5% with epinephrine 1:200,000 | 1.8 mL | 9 mg | Total for all sites at one sitting should not ordinarily exceed 90 mg for a healthy adult (ten 1.8 mL injections); not recommended under 12 years [5] |

## 2. Working the numbers

- mg per cartridge = concentration in mg/mL (percent x 10) x cartridge volume: lidocaine 2% = 20 mg/mL x 1.7 mL = 34 mg.
- Maximum mg = mg/kg x body weight, capped by the absolute limit where the label gives one (prilocaine: the absolute 600 mg applies from 70 kg).
- Maximum cartridges = maximum mg / mg per cartridge, rounded down.
- The labels give no rule for combining agents. Keeping the combined total under the lower agent's maximum is a common conservative convention (textbook teaching, not labeling).
- Children: besides the per-kg maximum, the lidocaine, mepivacaine and prilocaine labels give Clark's-rule examples (e.g. lidocaine, a 5-year-old of 50 lb: 75-100 mg) [2-4].
- Use the lowest dose that gives effective anesthesia; reduce doses for debilitated, elderly or acutely ill patients [5].

## 3. Safety statements from the labels

- Aspirate before every injection; a negative aspiration does not ensure against intravascular injection [5].
- Small doses injected into the head and neck can produce reactions similar to systemic toxicity [5].
- Methemoglobinemia has been reported with local anesthetics; G6PD deficiency, congenital or idiopathic methemoglobinemia, cardiac or pulmonary compromise, infants under 6 months and concurrent oxidizing drugs increase susceptibility [5].

## 4. In dentasm

The harness tool `anesthetic_max_dose` computes these limits from the same labels for a given weight, including the articaine epinephrine limit. See also `vasoconstrictors_epinephrine_levonordefrin_max_cardiac_dose.md`.

## 5. Sources

1. Articaine HCl and Epinephrine Injection, prescribing information (NDA020971). https://dailymed.nlm.nih.gov/dailymed/drugInfo.cfm?setid=d9402ac2-fedd-4fb0-90a3-2c466a786526
2. Lidocaine HCl 2% and Epinephrine 1:100,000 Injection, dental cartridges, prescribing information. https://dailymed.nlm.nih.gov/dailymed/drugInfo.cfm?setid=1afeb9e0-1f86-43d8-ad37-c69ca783c39e
3. Mepivacaine HCl 3% Injection, dental cartridges, prescribing information. https://dailymed.nlm.nih.gov/dailymed/drugInfo.cfm?setid=c9a5a849-d010-4637-a66a-c26176401fbd
4. 4% Citanest Plain Dental (prilocaine HCl) Injection, prescribing information. https://dailymed.nlm.nih.gov/dailymed/drugInfo.cfm?setid=db23a56f-1e41-4843-9220-1b2e3059db41
5. Marcaine 0.5% with epinephrine 1:200,000 Injection, dental, prescribing information (ANDA077250). https://dailymed.nlm.nih.gov/dailymed/drugInfo.cfm?setid=3e196aa4-0b01-44db-9267-98a995b54743
