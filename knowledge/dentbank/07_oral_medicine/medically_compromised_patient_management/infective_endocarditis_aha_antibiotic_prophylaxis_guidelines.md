---
id: "infective_endocarditis_aha_antibiotic_prophylaxis_guidelines"
title: "AHA 2021 Prevention of Viridans Group Streptococcal Infective Endocarditis: Highest-Risk Conditions, Qualifying Dental Procedures, Regimens"
specialty: "07 Oral Medicine"
subspecialty: "Medically Compromised Patient Management"
icd10_codes: ["Z95.2", "Z86.79"]
cdt_codes: []
mesh_terms: ["Endocarditis, Bacterial", "Antibiotic Prophylaxis", "Dental Care", "Viridans Streptococci"]
evidence_level: "AHA scientific statement (2021) and ADA clinical guideline (2015); regimen table cross-checked in two reproductions on 2026-11-25"
clinical_safety_level: "Critical"
canonical_sources:
  - "Wilson WR, Gewitz M, Lockhart PB, et al. Prevention of Viridans Group Streptococcal Infective Endocarditis: A Scientific Statement From the American Heart Association. Circulation. 2021;143(20):e963-e978. doi:10.1161/CIR.0000000000000969"
  - "Sollecito TP, Abt E, Lockhart PB, et al. The use of prophylactic antibiotics prior to dental procedures in patients with prosthetic joints. J Am Dent Assoc. 2015;146(1):11-16.e8. doi:10.1016/j.adaj.2014.11.012"
last_reviewed: "2026-11-25"
status: "under_review"
review_status: "ai_drafted_source_linked_pending_clinician_signoff"
---

# Infective Endocarditis Prophylaxis for Dental Procedures (AHA 2021)

> **Review status: source-linked draft, not clinician-reviewed.** The AHA 2021 statement concluded that no changes to the 2007 recommendations were needed [1]. The journal site refused automated access during this check, so the regimen table was cross-checked against two reproductions (the ADA professional resource [3] and NCBI StatPearls [4]) on 2026-11-25 (dentasm source check).

## 1. Cardiac conditions for which prophylaxis is reasonable [1, 3, 4]

- Prosthetic cardiac valves, including transcatheter-implanted prostheses and homografts; prosthetic material used for valve repair, such as annuloplasty rings and chords.
- Left ventricular assist devices or implantable heart [4].
- Previous infective endocarditis.
- Unrepaired cyanotic congenital heart disease, including palliative shunts and conduits.
- A congenital heart defect completely repaired with prosthetic material or a device, during the first 6 months after the procedure.
- Repaired congenital heart disease with residual shunts or valvular regurgitation at or adjacent to the site of a prosthetic patch or device.
- Pulmonary artery valve or conduit placement (e.g. Melody valve, Contegra conduit) [4].
- Cardiac transplant recipients with valve regurgitation due to a structurally abnormal valve.

Not recommended for other cardiac conditions, e.g. pacemakers or implantable cardioverter-defibrillators, successfully repaired septal defects, peripheral vascular grafts or stents, ventriculoatrial shunts, vena cava filters, pledgets [4].

## 2. Dental procedures

All dental procedures that involve manipulation of gingival tissue or the periapical region of teeth, or perforation of the oral mucosa [1, 3]. StatPearls lists examples: periodontal procedures including scaling and root planing, extractions/oral surgery, implant placement, endodontic instrumentation beyond the apical foramen, intraligamentary injections; not: radiographs, impressions, restorative work with or without retraction cord, non-ligamentary anesthetic injections, placement of removable appliances, suture removal, shedding of primary teeth [4].

## 3. Regimens: single dose 30-60 minutes before the procedure [3, 4]

| Situation | Agent | Adults | Children |
|---|---|---|---|
| Oral | Amoxicillin | 2 g | 50 mg/kg |
| Unable to take oral medication | Ampicillin, or cefazolin or ceftriaxone | 2 g IM/IV; 1 g IM/IV | 50 mg/kg IM/IV; 50 mg/kg IM/IV |
| Allergic to penicillin or ampicillin, oral | Cephalexin*, or azithromycin or clarithromycin, or doxycycline | 2 g; 500 mg; 100 mg | 50 mg/kg; 15 mg/kg; <45 kg 2.2 mg/kg, >45 kg 100 mg |
| Allergic and unable to take oral medication | Cefazolin or ceftriaxone* | 1 g IM/IV | 50 mg/kg IM/IV |

\* Cephalosporins should not be used in a patient with a history of anaphylaxis, angioedema or urticaria with penicillins or ampicillin. Pediatric doses should not exceed adult doses. Clindamycin is no longer recommended (more frequent and severe reactions, including C. difficile infection) [3, 4]. If the dose was not given before the procedure, it may be given up to 2 hours after; a patient already taking an antibiotic should receive one of a different class [3].

## 4. Prosthetic joints

In general, prophylactic antibiotics are not recommended before dental procedures to prevent prosthetic joint infection [2].

## 5. In dentasm

The harness tool `endocarditis_prophylaxis` returns these regimens with weight-based child doses.

## 6. Sources

1. Wilson WR, Gewitz M, Lockhart PB, et al. Prevention of Viridans Group Streptococcal Infective Endocarditis: A Scientific Statement From the American Heart Association. Circulation. 2021;143(20):e963-e978. https://doi.org/10.1161/CIR.0000000000000969 (JADA adaptation: https://doi.org/10.1016/j.adaj.2021.09.003)
2. Sollecito TP, et al. The use of prophylactic antibiotics prior to dental procedures in patients with prosthetic joints. J Am Dent Assoc. 2015;146(1):11-16.e8. https://doi.org/10.1016/j.adaj.2014.11.012
3. American Dental Association. Antibiotic Prophylaxis Prior to Dental Procedures (Oral Health Topics; last updated July 15, 2026). https://www.ada.org/resources/ada-library/oral-health-topics/antibiotic-prophylaxis
4. Antibiotic Prophylaxis in Dental and Oral Surgery Practice. StatPearls, NCBI Bookshelf (2026). https://www.ncbi.nlm.nih.gov/books/n/statpearls/article-131801/
