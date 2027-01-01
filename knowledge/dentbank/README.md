# DentBank: Clinical Dentistry Knowledge Bank & RAG Database

> **Clinical Verification Disclaimer**: This is an evolving educational reference, not a substitute for professional judgment or patient-specific care. As of the 2026-10-23 audit, no topic file records qualified clinician sign-off. Treat all DentBank summaries as unapproved educational material; cite and consult the original current professional guidance, verify local requirements, and obtain qualified review before clinical use.

---

## Architecture Overview

`dentbank` is an open clinical reference database architected specifically for Large Language Models (LLMs), Retrieval-Augmented Generation (RAG), and clinical decision-support engines.

- **Total Specialty Domains**: 17 (12 ADA-recognized and international specialties + 5 core foundational disciplines)
- **Nested Subdirectories**: 116 specialized clinical category directories (counted from the current tree on 2026-10-22)
- **File Format**: Standardized Markdown (`.md`) with deterministic YAML frontmatter; article-level documents cite named guidelines, reviews, and primary literature where available
- **Literature Coverage**: Incomplete. The 2026-10-23 structural audit found 364/552 files without named `canonical_sources`, 88/552 without a recognizable references section, and 268 generic topic stubs explicitly quarantined as incomplete. Thirty-two of the 300 former scaffolds have source-linked topic drafts (18 forensic-odontology and 14 pediatric-dentistry); these remain AI-drafted, source-linked, and unapproved. All 552 files are marked `under_review`; none is clinician-signed-off. A listed source does not imply claim verification. See [CLINICAL_GUIDANCE_AUDIT_2026-10.md](CLINICAL_GUIDANCE_AUDIT_2026-10.md).
- **Indexing Standards**: ICD-10-CM diagnosis codes, ADA Current Dental Terminology (CDT) codes, Medical Subject Headings (MeSH), and Oxford CEBM Evidence Levels

---

## Directory Hierarchy & Specialties

```
dentbank/
├── 00_core_foundations/                      # Anatomy, Histology, Biomaterials, Pharmacology, Emergencies, Clinical Assessment
├── 01_endodontics/                           # AAE/ESE Pulpal Diagnostics, Microsurgery, Traumatology
├── 02_periodontics/                          # 2017 AAP/EFP Classification, Regeneration, Plastic Surgery
├── 03_prosthodontics/                        # Fixed, RPD, Complete Dentures, Maxillofacial, Occlusion (GPT-10)
├── 04_oral_and_maxillofacial_surgery/        # Dentoalveolar, Infections, Trauma, Orthognathic, TMJ (AAOMS)
├── 05_orthodontics_and_dentofacial_orthopedics/ # Biomechanics, Cephalometrics, Aligners, Skeletal TADs (AAO)
├── 06_pediatric_dentistry/                   # Behavior Guidance, ECC, Primary Pulp Therapy, SSCs (AAPD)
├── 07_oral_medicine/                         # Vesiculobullous, Salivary, OPMD, Lesion Triage, Medically Compromised (AAOM)
├── 08_orofacial_pain/                        # DC/TMD Axis I/II, Neuropathic Pain, Sleep Apnea (AAOP)
├── 09_oral_and_maxillofacial_pathology/      # Odontogenic Tumors, Cysts, OSCC, WHO 5th Ed (2024)
├── 10_oral_and_maxillofacial_radiology/      # 2D, CBCT, MRI, Radiation Safety ALADAIP (AAOMR)
├── 11_restorative_and_operative_dentistry/   # Cariology, Minimally Invasive Care, Adhesion, Direct/Indirect Resins
├── 12_implantology/                          # Osseointegration, SAC Classification, GBR, Sinus Lifts (ITI)
├── 13_dental_anesthesiology/                 # Local Anesthetics, Sedation Protocols, LAST Rescue (ADSA)
├── 14_dental_public_health/                  # Epidemiology, Behavior Change, Fluoridation, CDC Infection Control
├── 15_special_care_dentistry_and_gerodontology/ # Cognitive Impairment, Neurodegenerative Care, Frailty
├── 16_forensic_odontology/                   # DVI (INTERPOL), Dental Age Estimation, Bitemarks (ABFO)
└── schema/                                   # Frontmatter specification and Markdown templates
```

---

## Ingestion Instructions for LLMs & Vector Pipelines

1. **Chunking Strategy**: 
   - Retain the YAML frontmatter across all child chunks as metadata attributes (`specialty`, `icd10_codes`, `cdt_codes`, `mesh_terms`).
   - Split documents along Markdown H2 headings (`## 1. Clinical Overview`, `## 5. Clinical Decision Tree`, `## 7. Complications & Red-Flags`).
2. **Hybrid Search Filtering**:
   - Query vectors using dense semantic embeddings while filtering by exact `icd10_codes` or `specialty` to eliminate off-specialty hallucinations.
3. **Safety Guardrails**:
   - Prioritize parsing `## 7. Complications, Red-Flag Warnings & Risk Mitigation` whenever queries contain surgical risk factors or systemic medical compromise keywords.
   - **Clinical-use gate**: only serve a DentBank summary for clinical decision support if `review_status: clinician_signed_off` is present with reviewer identity/qualification and review date. `status: active`, a guideline citation, or AI/source-review status is not clinician approval. Exclude files with missing, pending, or ambiguous `review_status` from clinical-use indexes.
