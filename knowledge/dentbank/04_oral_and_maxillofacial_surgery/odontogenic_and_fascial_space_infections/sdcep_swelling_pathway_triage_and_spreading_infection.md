---
id: "sdcep_swelling_pathway_triage_and_spreading_infection"
title: "Facial or Oral Swelling Triage (SDCEP Swelling Pathway): Emergency, Urgent or Non-Urgent Care, Spreading Infection and Sepsis"
specialty: "04 Oral And Maxillofacial Surgery"
subspecialty: "Odontogenic And Fascial Space Infections"
icd10_codes: ["K12.2", "K04.7", "L03.211", "R65.20"]
cdt_codes: ["D7510", "D9110"]
mesh_terms: ["Focal Infection, Dental", "Cellulitis", "Ludwig's Angina", "Triage", "Sepsis", "Angioedema"]
evidence_level: "National clinical guidance (SDCEP, guideline development methodology); flowchart and text checked 2026-11-25"
clinical_safety_level: "Standard"
canonical_sources:
  - "Scottish Dental Clinical Effectiveness Programme (SDCEP). Management of Acute Dental Problems, 2nd edition: Swelling pathway. https://www.acutedentalproblems.sdcep.org.uk/guidance/pathways-to-providers-of-care/swelling-pathway/"
  - "SDCEP. Management of Acute Dental Problems, 2nd edition: Management of spreading or systemic infection. https://www.acutedentalproblems.sdcep.org.uk/guidance/overarching-principles/management-of-spreading-or-systemic-infection/"
last_reviewed: "2026-11-25"
status: "under_review"
review_status: "ai_drafted_source_linked_pending_clinician_signoff"
---

# Facial or Oral Swelling Triage: the SDCEP Swelling Pathway

> **Review status: source-linked draft, not clinician-reviewed.** On 2026-11-25 the pathway was read from the SDCEP swelling flowchart and the spreading/systemic infection page. The services named (999, emergency department) are UK services: use the local equivalents. dentasm's `/decide urgent` table and the LLM tool `clinical_decision` (framework `urgent`) apply this pathway. Any "yes" to a red flag gives emergency medical care. While a red-flag question is unanswered, emergency care stays in the result set.

## 1. Assess the degree of swelling

Ask or check:

- Is the patient having difficulty breathing?
- Does the patient have difficulty swallowing?
- Is the floor of the mouth raised?
- Is mouth opening restricted?
- Is the swelling closing the eye?
- Has the swelling worsened in the last hour?
- Is the swelling sudden and unexplained (possible angioedema)?

## 2. Decisions, in order

| Question | Yes | No |
|---|---|---|
| Is the swelling rapidly increasing or likely to obstruct the airway or close the eye? | **Emergency medical care: emergency department or 999** | next question |
| Is the patient systemically unwell (e.g. rigors, increasing temperature, dehydrated, lethargic)? A child, older adult or immunocompromised patient may deteriorate more rapidly. | **Emergency medical care: emergency department or 999** | next question |
| Is the swelling slowly increasing in size, hot or firm to touch? | **Urgent care: dental.** The patient may require antibiotics; in a non-dental setting, or when dental care is unavailable, consider prescribing antibiotics before referral. | next question |
| Is the patient also in pain? | Assess for atypical jaw pain with other signs of myocardial infarction (e.g. breathlessness, chest pain), or a pain-relief overdose: either one leads to **emergency medical care**; otherwise follow the pain pathway | **Non-urgent care: dental** |

**Paracetamol overdose (SDCEP footnote):** more than the licensed dose (4 g for adults) *and* ≥75 mg/kg in any 24-hour period; or more than the licensed dose but less than 75 mg/kg/24 h on each day of the last 72 hours. Concern is heightened in a child, an older adult or a patient of low body weight.

dentasm's table follows the flowchart with two conservative readings. Each assessment item that points to airway or eye compromise (breathing, swallowing, raised floor of mouth, eye closing, worse within the hour, sudden unexplained swelling) counts as a "rapidly increasing / likely to obstruct the airway" answer. Restricted mouth opening on its own gives at least urgent dental care, because SDCEP lists trismus among the cardinal signs of spreading infection.

## 3. Spreading and systemic infection (SDCEP overarching principle)

- Check for the cardinal signs of **spreading infection**: cellulitis, lymph node involvement, swelling, trismus. Check for signs of **systemic infection**: fever and malaise. Whether the patient looks or feels unwell helps to judge the likelihood of systemic infection.
- **Antibiotics** are only appropriate for oral infections with evidence of spreading or systemic infection, or for a patient who is immunocompromised. Immunocompromised patients are at higher risk of complications, including sepsis, so the threshold for prescribing is lower.
- **Local measures** (e.g. drainage of a dental abscess) are the recommended first option for bacterial infection without spreading or systemic infection. Rarely an antibiotic is needed, e.g. when swelling is severe and drainage cannot be achieved. Some patients at risk of infective endocarditis may need antibiotic prophylaxis before local measures (see the DentBank AHA prophylaxis article and dentasm's `endocarditis_prophylaxis` tool).
- **Sepsis:** be alert to signs that the infection is causing significant illness or deterioration:
  - non-specific: general malaise, agitation, behavioural change or confusion
  - rigors or fever, dehydration (reduced urine output in the previous 18 hours), breathlessness, mottled or discoloured skin
  - more vulnerable patients: the very young, older or frail people, pregnant people, people after recent trauma, surgery or an invasive procedure, and people with a weakened immune system
  - if sepsis is suspected, the patient needs urgent assessment in a clinical setting
- Cervicofacial infection such as Ludwig's angina is associated with acute morbidity and mortality.

## 4. Sources

1. SDCEP. Management of Acute Dental Problems, 2nd ed.: Swelling pathway (flowchart), and Decision support pathway endpoint 5 (swelling). acutedentalproblems.sdcep.org.uk
2. SDCEP. Management of Acute Dental Problems, 2nd ed.: Management of spreading or systemic infection. acutedentalproblems.sdcep.org.uk
