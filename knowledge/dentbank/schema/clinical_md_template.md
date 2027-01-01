---
schema_version: "2.1.0"
title: "Clinical Dentistry Knowledge Bank Markdown Specification"
format_target: "Large Language Models (LLM), Retrieval-Augmented Generation (RAG), Semantic Vector Indexing"
compliance_standard: "Oxford CEBM Evidence Hierarchy, HIPAA/GDPR De-identification, Global Specialty Associations"
---

# Clinical Dentistry Markdown Document Schema (`SCHEMA.md`)

This specification defines the formal structure required for all `.md` files in the `dentbank` database to ensure:
1. **Deterministic LLM Ingestion**: Explicit YAML frontmatter keys facilitate hybrid semantic + BM25 keyword retrieval, metadata filtering, and citation verification.
2. **Clinical Accuracy & Citation Auditability**: Coding metadata (ICD-10-CM, ADA CDT, MeSH) and source-specific references make claims traceable; clinician review remains necessary.
3. **Clinical Safety & Decision Support**: Structured sections for contraindications, red-flag surgical hazards, pharmacotherapeutic dosing, and emergency escalation paths.

---

## 1. Mandatory Frontmatter Schema (YAML)

Every markdown file in `dentbank` MUST open with a YAML frontmatter block containing the following schema:

```yaml
---
id: "string (unique slug matching filename without .md)"
document_type: "clinical_article | index | catalog (optional; default clinical_article)"
title: "string (full clinical title including diagnostic or procedural name)"
specialty: "string (canonical dental specialty: Endodontics, Periodontics, etc.)"
subspecialty: "string (sub-discipline or anatomical/pathological category)"
icd10_codes:
  - "string (valid ICD-10-CM code, e.g. K04.01, or empty array [])"
cdt_codes:
  - "string (valid ADA CDT procedure code, e.g. D3330, or empty array [])"
mesh_terms:
  - "string (standard Medical Subject Headings index term)"
evidence_level: "string describing the evidence actually assessed, or Unassessed"
clinical_safety_level: "Critical | Standard | Unassessed (not for clinical use)"
canonical_sources: [] # or named, source-specific references; never generic placeholders
last_reviewed: null # set YYYY-MM-DD only after an actual evidence check
status: "active | under_review | deprecated (editorial state only; not clinical approval)"
review_status: "ai_drafted_unverified_pending_source_review | ai_drafted_source_linked_pending_clinician_signoff | ai_drafted_source_referenced_pending_clinician_signoff | clinician_signed_off"
reviewed_by: "Clinician name or accountable reviewer identifier (required if clinician_signed_off)"
reviewer_qualification: "Relevant dental/medical qualification and specialty (required if clinician_signed_off)"
clinician_review_date: "YYYY-MM-DD (required if clinician_signed_off)"
---
```

---

## 2. Literature Sourcing, Citation Quality & Review Status

For every new or substantively revised clinical article:

- Cite identifiable sources: author or issuing organization, exact title, publication year, journal/book/guideline, and DOI or stable official URL when available. Do not use generic entries such as “official specialty guidelines” or “canonical textbooks” as a substitute for named references.
- Prefer current specialty guidelines, systematic reviews, consensus reports, and landmark primary studies appropriate to the question. Use textbooks for foundational concepts, but do not invent edition, chapter, or page details that have not been checked.
- Put numbered in-text citations next to the claims they support where practical; map each number to a complete reference under Section 8. Distinguish direct source statements from educational synthesis.
- State the target population, date/version, evidence certainty, and material limitations when they affect interpretation. Identify guideline disagreement, low certainty, and gaps rather than presenting one protocol as universal.
- Verify DOI/URL, bibliographic metadata, and the relevant recommendation before marking a claim source-linked. A title-only listing or an abstract does not establish that every detail in a source has been reviewed.
- For every new or substantively revised clinical article, require YAML `review_status`; do not omit it. Use an explicit AI-draft/pending value until review is complete. `status: active`, citations, bibliographic checks, and AI source review are not clinician approval.
- Use `clinician_signed_off` only after the relevant qualified clinician has reviewed the clinical claims and records their identity, specialty/qualification, and review date (`reviewed_by`, `reviewer_qualification`, `clinician_review_date`). Do not infer this status from the issuing guideline's own professional endorsement.
- For clinical decision-support deployment, exclude any article that is not explicitly `clinician_signed_off`; missing or ambiguous status means unapproved.
- Keep `last_reviewed` as the date of the latest actual evidence check, not merely the date of file creation. Mark time-sensitive guidance for re-review when the issuing body maintains a living guideline.

### Case-based documents

- Label each case as a published case report, a de-identified case with appropriate permission, or a synthetic/composite educational scenario. Never present an invented or composite scenario as a real patient or published case.
- For a real published case, cite the exact report and do not fill gaps by inference. For a synthetic scenario, explicitly identify assumed details and ground each decision branch in guidelines or reviews; do not treat the scenario as clinical-outcome evidence.
- Include the presenting problem and timeline, relevant history/medications, positive and negative findings, differential diagnosis, uncertainty, rationale for decisions, reasonable alternatives, scope/referral considerations, treatment and follow-up, and foreseeable complications/red flags.
- Separate source recommendations from case-specific educational reasoning; state when a recommendation is conditional, low-certainty, jurisdiction-specific, or dependent on clinician skill and patient preference.

## 3. Standardized Clinical Body Hierarchy

Every `clinical_article` must implement the following 8 standardized Markdown H2 headings in sequential order. An `index` or `catalog` document must identify itself with `document_type` and use headings appropriate to its organizational purpose.

Clinical articles use the eight H2 headings below for consistent chunking, but **content must be topic-specific**. A section may say “not applicable” when that domain does not apply. Do not invent imaging, laboratory tests, procedures, drugs, dosages, staging systems, or emergency pathways merely to fill a heading. Flowcharts, procedures, and numeric protocols are required only when the topic and a checked source justify them. A quarantined stub must clearly say it is incomplete and must not contain generic filler.

### `## 1. Clinical Overview & Background`
- Define the topic, intended population, and scope where applicable; identify uncertainty and relevant context.

### `## 2. Etiology & Pathogenesis`
- Summarize causes/mechanisms only when relevant and supported; otherwise explain that this section is not applicable or not established.

### `## 3. Diagnostic Criteria & Staging / Classification`
- Include the relevant assessment, validated criteria, or classification system; distinguish validated tools from descriptive heuristics.

### `## 4. Radiographic, Histopathologic & Laboratory Features`
- Include only tests/findings relevant to the topic, with indications, limitations, and interpretation scope; otherwise state not applicable.

### `## 5. Evidence-Based Clinical Decision Tree & Management Protocols`
- Summarize source recommendations with population, jurisdiction, strength, and alternatives preserved. Include a decision diagram or procedure only when warranted and source-verified.

### `## 6. Clinical Pharmacotherapy & Dosing Regimens`
- Include only relevant, current, source-verified medication information. Do not add a dosage section to non-pharmacologic topics or infer a regimen from general practice.

### `## 7. Complications, Red-Flag Warnings & Risk Mitigation`
- Include material, topic-specific risks and escalation limits. Avoid generic callouts and distinguish urgent findings from routine complications.

### `## 8. Authoritative References & Clinical Guidelines`
- List identifiable sources and number them to match claim-adjacent in-text citations. State when no topic-specific source has been verified.
