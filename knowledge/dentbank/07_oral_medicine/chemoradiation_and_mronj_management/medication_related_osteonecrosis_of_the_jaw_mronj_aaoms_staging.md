---
id: "medication_related_osteonecrosis_of_the_jaw_mronj_aaoms_staging"
title: "AAOMS MRONJ Diagnostic Criteria and Staging (Stage 0 to Stage 3): Exposed Necrotic Bone >8 Weeks Duration"
specialty: "07 Oral Medicine"
subspecialty: "Chemoradiation And Mronj Management"
icd10_codes: ["M87.180"]
cdt_codes: []
mesh_terms: ["Bisphosphonate-Associated Osteonecrosis of the Jaw", "Bone Density Conservation Agents", "Osteonecrosis"]
evidence_level: "Professional association position paper (AAOMS 2022, expert consensus); wording checked 2026-11-25"
clinical_safety_level: "Standard"
canonical_sources:
  - "Ruggiero SL, Dodson TB, Aghaloo T, Carlson ER, Ward BB, Kademani D. American Association of Oral and Maxillofacial Surgeons' Position Paper on Medication-Related Osteonecrosis of the Jaws - 2022 Update. J Oral Maxillofac Surg. 2022;80(5):920-943. doi:10.1016/j.joms.2022.02.008"
  - "Asia-Pacific consensus statement on MRONJ. Osteoporos Sarcopenia. 2026. doi:10.1016/j.afos.2026.02.001 (PMC13069298), section 3.1"
last_reviewed: "2026-11-25"
status: "under_review"
review_status: "ai_drafted_source_linked_pending_clinician_signoff"
---

# AAOMS MRONJ Case Definition and Staging (2022 Update)

> **Review status: source-linked draft, not clinician-reviewed.** The publisher's full text was not reachable on 2026-11-25. The case definition and stage wording below were checked against the open-access Asia-Pacific consensus (Osteoporos Sarcopenia 2026, PMC13069298, section 3.1). That paper quotes the 2022 AAOMS definition and the staging adopted from it. dentasm's `/decide mronj` table and the LLM tool `clinical_decision` (framework `mronj`) apply these rules.

## 1. Case definition (all three must be met)

1. Current or previous treatment with antiresorptive therapy alone or in combination with immune modulators or antiangiogenic medications.
2. Exposed bone, or bone that can be probed through an intraoral or extraoral fistula, in the maxillofacial region that has persisted for more than 8 weeks.
3. No history of radiation therapy to the jaws or metastatic disease to the jaws.

A patient with exposed bone after radiation to the jaws does not meet the definition: consider osteoradionecrosis. A lesion that may be a primary malignancy or a metastasis needs that excluded (biopsy when indicated). The 2023 Japanese position paper allows MRONJ to be diagnosed before 8 weeks when the clinical course and imaging clearly show bone necrosis without healing (quoted in the same consensus).

## 2. Staging

| Stage | Findings |
|---|---|
| At risk | No apparent exposed or necrotic bone in a patient who has been treated with antiresorptive or antiangiogenic agents |
| Stage 0 | No clinical evidence of necrotic bone, but nonspecific clinical findings or symptoms (for example pain, altered neurosensory function, tooth mobility, mucosal swelling) |
| Stage 1 | Exposed and necrotic bone, or a fistula that probes to bone, in a patient who is asymptomatic and has no evidence of infection or inflammation |
| Stage 2 | Exposed and necrotic bone, or a fistula that probes to bone, with infection or inflammation: pain and erythema in the region, with or without purulent drainage, soft tissue swelling or cellulitis |
| Stage 3 | As stage 2 with at least one of: exposed necrotic bone extending beyond the region of alveolar bone (inferior border and ramus of the mandible; maxillary sinus, nasal cavity or zygoma in the maxilla), pathological fracture, extraoral fistula, oroantral or oronasal communication, osteolysis extending to the inferior border of the mandible or the sinus floor |

## 3. How the dentasm decision table reads the answers

- No antiresorptive or antiangiogenic history: not MRONJ by definition. Radiation to the jaws or metastatic disease in them: not MRONJ by definition.
- No exposed bone: *at risk*, or *stage 0* when nonspecific findings are present.
- Exposed bone for 8 weeks or less: the case definition is not met yet, so the table says to reassess and does not stage.
- Stage 3 features with no sign of infection fall outside the AAOMS stage wording. The table reports this explicitly and advises managing as stage 3 until clinicians review it.
- Any unanswered question keeps every stage it could lead to in the prediction set (abstain, route review).

## 4. Practical points

- Record the drug, its indication (osteoporosis versus oncologic dosing), the route and the treatment duration. The risk differs widely between osteoporosis doses and oncologic doses of bisphosphonates and denosumab: see the DentBank articles on antiresorptive agents and MRONJ risk assessment.
- Treatment strategy by stage is set out in the AAOMS 2022 position paper. Refer to oral and maxillofacial surgery for stages 2 and 3 and whenever the diagnosis is uncertain.

## 5. Sources

1. Ruggiero SL, et al. AAOMS Position Paper on Medication-Related Osteonecrosis of the Jaws - 2022 Update. J Oral Maxillofac Surg. 2022;80:920-943. doi:10.1016/j.joms.2022.02.008
2. Asia-Pacific consensus statement on MRONJ. Osteoporos Sarcopenia. 2026. doi:10.1016/j.afos.2026.02.001 (PMC13069298), section 3.1: the 2022 AAOMS definition, and the staging adopted by the 2025 Korean position paper.
