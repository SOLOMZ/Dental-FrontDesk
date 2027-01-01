; decide.asm - Laya-style typed decisions without a downloaded model, in two layers of different trust:
;  1. clinical decision tables (deterministic): the dentist's answers -> AAE pulpal + apical diagnosis, the 2017
;     AAP/EFP periodontitis stage, grade and extent, or the ADA caries risk (forms for age >6 and age 0-6, (c) ADA
;     2009, 2011: every option carries its form column, the risk is the highest column present, as the form says). Unanswered questions are enumerated over all their options:
;     one possible result = the answer (route auto); several = abstain, the prediction set and route review.
;     Sources (wording checked against the originals): AAE Consensus Conference Recommended Diagnostic Terminology,
;     J Endod 2009;35:1634, as given in AAE "Endodontic Diagnosis", Colleagues for Excellence, Fall 2013; Tonetti,
;     Greenwell, Kornman, J Periodontol 2018;89 Suppl 1:S159-S172, as tabulated by the AAP.
;  2. DentLM choice scoring: dentasm's own small LM (trained locally on dental-journal abstracts) ranks the user's
;     options by mean log-likelihood; temperature and conformal threshold come from tools/dentlm.py export (proxy
;     task calibration). Deterministic, but not clinical evidence.
; Used by: the TUI (/decide session with choice menus, /choose), the CLI (-D, -c) and the LLM tool clinical_decision.

%define DQ_MAX      24                  ; questions per framework
%define FW_N        7                   ; frameworks (fw_tab)
%define FW_Q        0                   ; fw_tab fields
%define FW_T        8
%define FW_H        16
%define FW_F        24
%define FW_FN       32
%define FW_NF       40
%define FW_R        48                  ; result names of field 0, 1, 2
%define FW_COL      72
%define FW_NAME     80
%define FW_SZ       88
%define CH_MAX      8                   ; options per /choose
%define CH_TOK      48                  ; tokens per option
%define CH_QBYTES   1400                ; question bytes

%macro YN 0
    db "no", 0, 0, "yes", 0, 0, 0
%endmacro

SEC_RODATA
; ---- questions: key, prompt, then (keyword, description) pairs ended by an empty keyword; an empty key ends the list
dq_pulp:
    db "history", 0, "Endodontic history of the tooth", 0
    db "none", 0, "no endodontic treatment so far", 0
    db "treated", 0, "previously treated: canals obturated with filling materials", 0
    db "initiated", 0, "previously initiated therapy: partial treatment such as pulpotomy or pulpectomy", 0
    db 0
    db "cold", 0, "Response to cold testing (test adjacent and contralateral teeth first, for comparison)", 0
    db "none", 0, "no response (calcification or recent trauma can also cause this)", 0
    db "normal", 0, "mild or transient, gone within one to two seconds after the stimulus is removed", 0
    db "brief", 0, "discomfort that goes away within a couple of seconds after removal", 0
    db "lingering", 0, "pain lingering after removal (often 30 seconds or longer)", 0
    db 0
    db "spontaneous", 0, "Spontaneous (unprovoked) or referred pain", 0
    YN
    db "deep", 0, "No symptoms, but deep caries or trauma that would likely expose the pulp on removal", 0
    YN
    db "percussion", 0, "Painful response to biting, percussion or palpation (compare with normal teeth)", 0
    YN
    db "radiolucency", 0, "Apical radiolucency (osseous destruction) on the radiograph", 0
    YN
    db "swelling", 0, "Rapid onset, spontaneous pain, extreme tenderness to pressure, pus and swelling", 0
    YN
    db "sinus", 0, "Sinus tract with intermittent discharge of pus, little or no discomfort", 0
    YN
    db "opacity", 0, "Diffuse radiopaque lesion at the apex", 0
    YN
    db 0
dq_perio:
    db "cal", 0, "Interdental clinical attachment loss (CAL) at the site of greatest loss", 0
    db "1-2", 0, "1-2 mm", 0, "3-4", 0, "3-4 mm", 0, "5+", 0, ">=5 mm", 0
    db "na", 0, "not available (radiographic bone loss is used)", 0, 0
    db "rbl", 0, "Radiographic bone loss (RBL)", 0
    db "lt15", 0, "coronal third (<15%)", 0, "15-33", 0, "coronal third (15%-33%)", 0
    db "middle", 0, "extending to the middle third of the root and beyond", 0, "na", 0, "not available", 0, 0
    db "toothloss", 0, "Teeth lost due to periodontitis", 0
    db "0", 0, "none", 0, "1-4", 0, "4 or fewer", 0, "5+", 0, "5 or more", 0, 0
    db "complex3", 0, "Any of: probing depth >=6 mm, vertical bone loss >=3 mm, furcation involvement class II or "
    db "III, moderate ridge defects", 0
    YN
    db "complex4", 0, "Need for complex rehabilitation due to masticatory dysfunction, secondary occlusal trauma "
    db "(tooth mobility degree >=2), severe ridge defects, bite collapse, drifting, flaring, or <20 remaining "
    db "teeth (10 opposing pairs)", 0
    YN
    db "extent", 0, "Extent and distribution", 0
    db "localized", 0, "<30% of teeth involved", 0, "generalized", 0, 0, "molar-incisor", 0, "molar/incisor pattern", 0, 0
    db "direct", 0, "Direct evidence of progression: radiographic bone loss or CAL over 5 years", 0
    db "none", 0, "no loss over 5 years", 0, "lt2", 0, "<2 mm over 5 years", 0, "2+", 0, ">=2 mm over 5 years", 0
    db "na", 0, "not available", 0, 0
    db "ratio", 0, "% bone loss / age (indirect evidence)", 0
    db "lt0.25", 0, "<0.25", 0, "0.25-1", 0, "0.25 to 1.0", 0, "gt1", 0, ">1.0", 0, "na", 0, "not available", 0, 0
    db "phenotype", 0, "Case phenotype (indirect evidence)", 0
    db "low", 0, "heavy biofilm deposits with low levels of destruction", 0
    db "commensurate", 0, "destruction commensurate with biofilm deposits", 0
    db "exceeds", 0, "destruction exceeds expectations given biofilm deposits; patterns suggesting periods of rapid "
    db "progression and/or early onset disease", 0
    db "na", 0, "not assessed", 0, 0
    db "smoking", 0, "Smoking", 0
    db "no", 0, "non-smoker", 0, "lt10", 0, "<10 cigarettes/day", 0, "10+", 0, ">=10 cigarettes/day", 0, 0
    db "diabetes", 0, "Diabetes", 0
    db "no", 0, "normoglycemic / no diagnosis of diabetes", 0, "lt7", 0, "HbA1c <7.0% in a patient with diabetes", 0
    db "7+", 0, "HbA1c >=7.0% in a patient with diabetes", 0, 0
    db 0
dq_caries:                              ; ADA Caries Risk Assessment Form (Age >6)
    db "fluoride", 0, "Fluoride exposure (through drinking water, supplements, professional applications, toothpaste)", 0
    db "yes", 0, 0, "no", 0, 0, 0
    db "sugar", 0, "Sugary foods or drinks (including juice, carbonated or non-carbonated soft drinks, energy drinks, "
    db "medicinal syrups)", 0
    db "mealtimes", 0, "primarily at mealtimes", 0, "between", 0, "frequent or prolonged between meal exposures/day", 0, 0
    db "family", 0, "Caries experience of mother, caregiver and/or other siblings (for patients ages 6-14)", 0
    db "none", 0, "no carious lesions in last 24 months", 0, "7-23mo", 0, "carious lesions in last 7-23 months", 0
    db "6mo", 0, "carious lesions in last 6 months", 0, "na", 0, "not applicable: patient over 14", 0, 0
    db "home", 0, "Dental home: established patient of record, receiving regular dental care in a dental office", 0
    db "yes", 0, 0, "no", 0, 0, 0
    db "needs", 0, "Special health care needs (developmental, physical, medical or mental disabilities that prevent or "
    db "limit performance of adequate oral health care by themselves or caregivers)", 0
    db "no", 0, 0, "over14", 0, "yes, patient over age 14", 0, "6-14", 0, "yes, patient ages 6-14", 0, 0
    db "chemo", 0, "Chemo/radiation therapy", 0
    YN
    db "eating", 0, "Eating disorders", 0
    YN
    db "meds", 0, "Medications that reduce salivary flow", 0
    YN
    db "abuse", 0, "Drug/alcohol abuse", 0
    YN
    db "lesions", 0, "Cavitated or non-cavitated (incipient) carious lesions or restorations (visually or "
    db "radiographically evident)", 0
    db "none", 0, "no new carious lesions or restorations in last 36 months", 0
    db "1-2", 0, "1 or 2 new carious lesions or restorations in last 36 months", 0
    db "3+", 0, "3 or more carious lesions or restorations in last 36 months", 0, 0
    db "missing", 0, "Teeth missing due to caries in past 36 months", 0
    YN
    db "plaque", 0, "Visible plaque", 0
    YN
    db "morphology", 0, "Unusual tooth morphology that compromises oral hygiene", 0
    YN
    db "interproximal", 0, "Interproximal restorations - 1 or more", 0
    YN
    db "roots", 0, "Exposed root surfaces present", 0
    YN
    db "margins", 0, "Restorations with overhangs and/or open margins; open contacts with food impaction", 0
    YN
    db "appliances", 0, "Dental/orthodontic appliances (fixed or removable)", 0
    YN
    db "drymouth", 0, "Severe dry mouth (xerostomia)", 0
    YN
    db 0
dq_caries06:                            ; ADA Caries Risk Assessment Form (Age 0-6)
    db "fluoride", 0, "Fluoride exposure (through drinking water, supplements, professional applications, toothpaste)", 0
    db "yes", 0, 0, "no", 0, 0, 0
    db "sugar", 0, "Sugary foods or drinks (including juice, carbonated or non-carbonated soft drinks, energy drinks, "
    db "medicinal syrups)", 0
    db "mealtimes", 0, "primarily at mealtimes", 0, "between", 0, "frequent or prolonged between meal exposures/day", 0
    db "bedtime", 0, "bottle or sippy cup with anything other than water at bed time", 0, 0
    db "programs", 0, "Eligible for government programs (WIC, Head Start, Medicaid or SCHIP)", 0
    YN
    db "family", 0, "Caries experience of mother, caregiver and/or other siblings", 0
    db "none", 0, "no carious lesions in last 24 months", 0, "7-23mo", 0, "carious lesions in last 7-23 months", 0
    db "6mo", 0, "carious lesions in last 6 months", 0, 0
    db "home", 0, "Dental home: established patient of record in a dental office", 0
    db "yes", 0, 0, "no", 0, 0, 0
    db "needs", 0, "Special health care needs (developmental, physical, medical or mental disabilities that prevent or "
    db "limit performance of adequate oral health care by themselves or caregivers)", 0
    YN
    db "cavitated", 0, "Visual or radiographically evident restorations/cavitated carious lesions", 0
    db "none", 0, "no new carious lesions or restorations in last 24 months", 0
    db "yes", 0, "carious lesions or restorations in last 24 months", 0, 0
    db "incipient", 0, "Non-cavitated (incipient) carious lesions", 0
    db "none", 0, "no new lesions in last 24 months", 0, "yes", 0, "new lesions in last 24 months", 0, 0
    db "missing", 0, "Teeth missing due to caries", 0
    YN
    db "plaque", 0, "Visible plaque", 0
    YN
    db "appliances", 0, "Dental/orthodontic appliances present (fixed or removable)", 0
    YN
    db "saliva", 0, "Salivary flow", 0
    db "adequate", 0, "visually adequate", 0, "inadequate", 0, "visually inadequate", 0, 0
    db 0
dq_urgent:                              ; SDCEP Management of Acute Dental Problems: swelling pathway
    db "breathing", 0, "Difficulty breathing", 0
    YN
    db "swallowing", 0, "Difficulty swallowing", 0
    YN
    db "floor", 0, "Floor of the mouth raised", 0
    YN
    db "trismus", 0, "Mouth opening restricted", 0
    YN
    db "eye", 0, "Swelling closing the eye", 0
    YN
    db "hour", 0, "Swelling worsened in the last hour", 0
    YN
    db "angioedema", 0, "Swelling sudden and unexplained (possible angioedema)", 0
    YN
    db "rapid", 0, "Swelling rapidly increasing or likely to obstruct the airway or close the eye", 0
    YN
    db "unwell", 0, "Systemically unwell (e.g. rigors, increasing temperature, dehydrated, lethargic)", 0
    YN
    db "slow", 0, "Swelling slowly increasing in size, hot or firm to touch", 0
    YN
    db "pain", 0, "The patient is also in pain", 0
    YN
    db "mi", 0, "Atypical jaw pain with other signs of myocardial infarction (e.g. breathlessness, chest pain)", 0
    YN
    db "overdose", 0, "Exceeded the recommended dose of pain relief (paracetamol: over 4 g in an adult and >= 75 "
    db "mg/kg in any 24 hours, or over 4 g but < 75 mg/kg/24 h on each of the last 72 hours)", 0
    YN
    db 0
dq_mronj:                               ; AAOMS 2022 case definition and staging
    db "drug", 0, "Current or previous antiresorptive therapy (bisphosphonate, denosumab), alone or with immune "
    db "modulators or antiangiogenic medications", 0
    YN
    db "radiation", 0, "Radiation therapy to the jaws, or metastatic disease in the jaws", 0
    YN
    db "exposed", 0, "Exposed bone, or bone that can be probed through an intraoral or extraoral fistula, in the "
    db "maxillofacial region", 0
    YN
    db "weeks", 0, "It has persisted for more than 8 weeks", 0
    YN
    db "nonspecific", 0, "Without exposed bone: nonspecific findings or symptoms (pain, altered sensation, tooth "
    db "mobility, mucosal swelling)", 0
    YN
    db "infection", 0, "Infection or inflammation: pain, erythema, purulent discharge, soft tissue swelling or "
    db "cellulitis", 0
    YN
    db "extent", 0, "Any of: necrosis beyond the alveolar bone (inferior border or ramus of the mandible, maxillary "
    db "sinus, nasal cavity, zygoma), pathological fracture, extraoral fistula, oroantral or oronasal "
    db "communication, osteolysis to the inferior border of the mandible or the sinus floor", 0
    YN
    db 0
dq_implant:                             ; 2017 World Workshop peri-implant case definitions
    db "bleeding", 0, "Bleeding on gentle probing", 0
    db "none", 0, "none, or a single bleeding spot", 0
    db "yes", 0, "more than one spot, a line of bleeding or profuse bleeding", 0, 0
    db "suppuration", 0, "Suppuration on gentle probing", 0
    YN
    db "baseline", 0, "Previous examination data (probing depths, radiograph after the prosthesis was placed)", 0
    db "yes", 0, "available", 0, "no", 0, "not available", 0, 0
    db "pdinc", 0, "With previous data: probing depth increased compared with previous examinations", 0
    YN
    db "boneloss", 0, "With previous data: bone loss beyond crestal bone-level changes from initial remodelling", 0
    YN
    db "pd6", 0, "Without previous data: probing depth >= 6 mm", 0
    YN
    db "bone3", 0, "Without previous data: bone level >= 3 mm apical of the most coronal portion of the intraosseous "
    db "part of the implant", 0
    YN
    db 0
; the form column of every option (0 low, 1 moderate, 2 high), 4 per question in question order
cra_col:    db 0,1,0,0, 0,2,0,0, 0,1,2,0, 0,1,0,0, 0,1,2,0, 0,2,0,0, 0,1,0,0, 0,1,0,0, 0,1,0,0
            db 0,1,2,0, 0,2,0,0, 0,1,0,0, 0,1,0,0, 0,1,0,0, 0,1,0,0, 0,1,0,0, 0,1,0,0, 0,2,0,0
cra_col06:  db 0,1,0,0, 0,1,2,0, 0,2,0,0, 0,1,2,0, 0,1,0,0, 0,2,0,0, 0,2,0,0, 0,2,0,0, 0,2,0,0
            db 0,1,0,0, 0,1,0,0, 0,2,0,0
; swelling triage: 1 pain pathway, 2 urgent dental care, 3 emergency medical care, per "yes"
urg_col:    db 0,3,0,0, 0,3,0,0, 0,3,0,0, 0,2,0,0, 0,3,0,0, 0,3,0,0, 0,3,0,0, 0,3,0,0, 0,3,0,0
            db 0,2,0,0, 0,1,0,0, 0,3,0,0, 0,3,0,0

; ---- results (NUL-separated lists, indexed by the rule's values)
dn_pulpal:  db "Normal pulp", 0, "Reversible pulpitis", 0, "Symptomatic irreversible pulpitis", 0
            db "Asymptomatic irreversible pulpitis", 0, "Pulp necrosis", 0, "Previously treated", 0
            db "Previously initiated therapy", 0
dn_apical:  db "Normal apical tissues", 0, "Symptomatic apical periodontitis", 0
            db "Asymptomatic apical periodontitis", 0, "Chronic apical abscess", 0, "Acute apical abscess", 0
            db "Condensing osteitis", 0, "Symptomatic apical periodontitis with condensing osteitis", 0
            db "Asymptomatic apical periodontitis with condensing osteitis", 0
            db "Chronic apical abscess with condensing osteitis", 0, "Acute apical abscess with condensing osteitis", 0
dn_stage:   db "Stage I", 0, "Stage II", 0, "Stage III", 0, "Stage IV", 0
            db "not determinable without CAL or radiographic bone loss", 0
dn_grade:   db "Grade A (slow rate)", 0, "Grade B (moderate rate)", 0, "Grade C (rapid rate)", 0
dn_extent:  db "localized (<30% of teeth)", 0, "generalized", 0, "molar/incisor pattern", 0
dn_risk:    db "Low risk", 0, "Moderate risk", 0, "High risk", 0
dn_urg:     db "Non-urgent care: dental", 0, "Pain pathway: its questions set the urgency", 0
            db "Urgent care: dental", 0, "Emergency medical care: emergency department or emergency number (999 UK)", 0
dn_mronj:   db "Not MRONJ by definition: no antiresorptive or antiangiogenic medication (look for another cause)", 0
            db "Not MRONJ by definition: radiation or metastatic disease in the jaws (consider osteoradionecrosis "
            db "or malignancy)", 0
            db "At risk: no exposed or necrotic bone", 0
            db "Stage 0: no exposed bone, nonspecific findings or symptoms", 0
            db "Stage 1: exposed necrotic bone or a fistula probing to bone, asymptomatic, no infection", 0
            db "Stage 2: exposed necrotic bone or a fistula probing to bone with infection or inflammation", 0
            db "Stage 3: stage 2 with at least one stage-3 feature", 0
            db "Exposed bone for 8 weeks or less: the MRONJ case definition is not met yet (reassess)", 0
            db "Stage-3 features without infection: outside the AAOMS stage wording, manage as stage 3 until "
            db "reviewed", 0
dn_implant: db "Peri-implant health", 0, "Peri-implant mucositis", 0, "Peri-implantitis", 0
            db "Not classifiable by the case definitions: review (bone loss without inflammation, or inflammation "
            db "and bone loss without a probing depth increase)", 0
df_urg:     db "care", 0
df_mronj:   db "MRONJ", 0
df_implant: db "diagnosis", 0
df_caries:  db "risk", 0
df_pulp:    db "pulpal", 0, "apical", 0
df_perio:   db "stage", 0, "grade", 0, "extent", 0

section .data
align 8
; the frameworks, 1..FW_N: questions, title, header, footer, field names, fields, result names per field,
; form columns (0 = a rule of its own), keyword
fw_tab:     dq dq_pulp, s_dt_pulp, s_dh_pulp, s_df_pulp, df_pulp, 2, dn_pulpal, dn_apical, 0, 0, s_fw_pulp
            dq dq_perio, s_dt_perio, s_dh_perio, s_df_perio, df_perio, 3, dn_stage, dn_grade, dn_extent, 0, s_fw_perio
            dq dq_caries, s_dt_car, s_dh_car, s_df_car, df_caries, 1, dn_risk, 0, 0, cra_col, s_fw_car
            dq dq_caries06, s_dt_car06, s_dh_car06, s_df_car, df_caries, 1, dn_risk, 0, 0, cra_col06, s_fw_car06
            dq dq_urgent, s_dt_urg, s_dh_urg, s_df_urg, df_urg, 1, dn_urg, 0, 0, urg_col, s_fw_urg
            dq dq_mronj, s_dt_mronj, s_dh_mronj, s_df_mronj, df_mronj, 1, dn_mronj, 0, 0, 0, s_fw_mronj
            dq dq_implant, s_dt_imp, s_dh_imp, s_df_imp, df_implant, 1, dn_implant, 0, 0, 0, s_fw_imp
SEC_RODATA
s_fw_names:                             ; framework 1..FW_N, in fw_tab order
s_fw_pulp:  db "pulp", 0
s_fw_perio: db "perio", 0
s_fw_car:   db "caries", 0
s_fw_car06: db "caries06", 0
s_fw_urg:   db "urgent", 0
s_fw_mronj: db "mronj", 0
s_fw_imp:   db "implant", 0
            db 0
s_fw_stop:  db "stop", 0
s_dt_pulp:  db "Pulp", 0
s_dt_perio: db "Perio", 0
s_dt_car:   db "Caries", 0
s_dt_car06: db "Caries 0-6", 0
s_dt_urg:   db "Swelling triage", 0
s_dt_mronj: db "MRONJ", 0
s_dt_imp:   db "Peri-implant", 0
s_dh_urg:   db "Swelling triage (SDCEP Management of Acute Dental Problems, 2nd edition: swelling pathway): "
            db "deterministic decision table; any red flag routes to emergency care, and while a red-flag question "
            db "is unanswered emergency care stays in the set", 0
s_df_urg:   db "SDCEP: a child, older adult or immunocompromised patient may deteriorate more rapidly. Restricted "
            db "mouth opening is judged with the airway items: emergency care when the swelling is rapidly "
            db "increasing or likely to obstruct the airway or close the eye. Antibiotics only for spreading "
            db "(cellulitis, lymph node involvement, swelling, trismus) or systemic infection (fever, malaise) or an "
            db "immunocompromised patient; drainage and other local measures come first. Suspected sepsis (malaise, "
            db "agitation or confusion, rigors or fever, reduced urine output, breathlessness, mottled skin): urgent "
            db "assessment in a clinical setting.", 0
s_dn_urg:   db "Red-flag questions are unanswered and emergency care is still possible: ask them before routing "
            db "the patient.", 0
s_dh_mronj: db "MRONJ (AAOMS position paper, 2022 update: Ruggiero et al., J Oral Maxillofac Surg 2022;80:920-943): "
            db "case definition and stage, deterministic decision table", 0
s_df_mronj: db "MRONJ needs all three: current or previous antiresorptive therapy alone or with immune modulators "
            db "or antiangiogenic medications; exposed bone, or bone probed through an intraoral or extraoral "
            db "fistula, in the maxillofacial region for more than 8 weeks; no radiation therapy to the jaws and no "
            db "metastatic disease in them. The 2023 Japanese position paper allows the diagnosis before 8 weeks "
            db "when the course and imaging clearly show necrosis.", 0
s_dh_imp:   db "Peri-implant health and diseases (2017 World Workshop case definitions: Berglundh et al., J Clin "
            db "Periodontol 2018;45 Suppl 20:S286-S291; Renvert et al., S278-S285): deterministic decision table", 0
s_df_imp:   db "Bleeding = more than one spot, a line or profuse bleeding on gentle probing; a single spot is "
            db "compatible with health. Without previous records peri-implantitis needs bleeding and/or suppuration, "
            db "probing depth >= 6 mm and bone level >= 3 mm apical of the most coronal portion of the intraosseous "
            db "part of the implant; below 3 mm dentasm reads the bone level as initial remodelling. Health can "
            db "exist around implants with reduced bone support. Record probing depths and a radiograph once the "
            db "prosthesis is placed.", 0
s_dh_car:   db "Caries risk assessment: ADA Caries Risk Assessment Form (Age >6), (c) American Dental Association "
            db "2009, 2011: deterministic decision table", 0
s_dh_car06: db "Caries risk assessment: ADA Caries Risk Assessment Form (Age 0-6), (c) American Dental Association "
            db "2009, 2011: deterministic decision table", 0
s_df_car:   db "ADA rule: Low = only Low-column conditions present; Moderate = only Low and/or Moderate; High = one or "
            db "more High-column conditions. The dentist's clinical judgment may change the level (e.g. missing teeth "
            db "may not be high risk for a follow-up patient, or risk factors not listed may be present); the form does "
            db "not replace the dentist's inquiry and judgment (ADA).", 0
s_d_drv:    db "deciding items:", 0
s_dh_pulp:  db "Endodontic diagnosis (AAE Consensus Conference terminology, J Endod 2009;35:1634; AAE Endodontic "
            db "Diagnosis, Colleagues for Excellence, Fall 2013): deterministic decision table", 0
s_dh_perio: db "Periodontitis staging and grading (2017 AAP/EFP World Workshop: Tonetti, Greenwell, Kornman, "
            db "J Periodontol 2018;89 Suppl 1:S159-S172): deterministic decision table", 0
s_df_pulp:  db "A complete endodontic diagnosis has a pulpal and an apical part; all testing is comparative; when "
            db "findings are inconclusive or conflict, do not treat without a diagnosis: reassess or refer (AAE).", 0
s_df_perio: db "Stage from CAL, or radiographic bone loss when CAL is not available; tooth loss and complexity factors "
            db "can raise it. Grade B is assumed until evidence shifts it; direct evidence is used whenever available; "
            db "smoking and diabetes raise it (AAP/EFP 2017).", 0
s_dn_necro: db "Non-response can also come from calcification, recent trauma or a patient who responds on no tooth: "
            db "confirm with comparative testing (AAE).", 0
s_d_auto:   db " · route auto", 0
s_d_abst:   db "abstain · set {", 0
s_d_abst2:  db "} · route review", 0
s_d_or:     db " | ", 0
s_d_sep:    db ": ", 0
s_d_unans:  db "unanswered: ", 0
s_d_unans2: db " (they do not change the result)", 0
s_d_ign:    db "ignored (no such question or option): ", 0
s_d_basis:  db "basis: ", 0
s_d_b0:     db "stage from CAL", 0
s_d_b1:     db "stage from radiographic bone loss (no CAL)", 0
s_d_b2:     db "; raised by tooth loss", 0
s_d_b3:     db "; raised by complexity factors", 0
s_d_b4:     db "; grade from direct evidence", 0
s_d_b5:     db "; grade from % bone loss / age", 0
s_d_b6:     db "; grade from the case phenotype", 0
s_d_b7:     db "; grade B assumed (no evidence of progression rate)", 0
s_d_b8:     db "; raised by smoking", 0
s_d_b9:     db "; raised by diabetes", 0
s_d_list:   db "Decision tables (deterministic; answer by number or keyword, ? to skip):", 10
            db "  /decide pulp    AAE pulpal + apical diagnosis, 9 questions", 10
            db "  /decide perio   2017 AAP/EFP periodontitis stage, grade, extent, 11 questions", 10
            db "  /decide caries  ADA caries risk assessment, age >6, 18 questions", 10
            db "  /decide caries06  ADA caries risk assessment, age 0-6, 12 questions", 10
            db "  /decide urgent  SDCEP swelling triage: emergency, urgent or routine care, 13 questions", 10
            db "  /decide mronj   AAOMS 2022 MRONJ case definition and stage, 7 questions", 10
            db "  /decide implant  2017 peri-implant health, mucositis or peri-implantitis, 7 questions", 10
            db "  /decide pulp cold=lingering spontaneous=yes ...   evaluate at once (unknowns may be left out)", 10
            db "  /decide stop    cancel a session", 0
s_d_q1:     db " ", 0
s_d_q2:     db "/", 0
s_d_q3:     db " · ", 0
s_d_skip:   db "  ?  not tested / unknown", 0
s_d_hint:   db "number, keyword or ? · /decide stop cancels", 0
s_d_bad:    db "Not an option of this question: choose a number, a keyword or ?", 0
s_d_stop:   db "Decision session cancelled.", 0
s_d_nofw:   db "No such decision table: /decide pulp, perio, caries, caries06, urgent, mronj or implant", 0
s_d_pad:    db "            ", 0         ; 12 blanks

; ---- DentLM choice
f_dlm_t:    dd DLM_TEMP
f_dlm_q:    dd DLM_QHAT
s_ch_hdr:   db "DentLM choice: deterministic likelihood ranking by dentasm's own small language model, trained "
            db "locally on dental-journal abstracts; not clinical evidence (", DLM_CALNOTE, ").", 0
s_ch_p:     db "  p ", 0
s_ch_ans:   db "answer: ", 0
s_ch_use:   db "usage: question | option | option ... (2 to 8 options)", 0
s_ch_long:  db "question or an option too long for DentLM's context", 0
s_ch_nolm:  db "DentLM is not available (export it with python tools/dentlm.py export, then rebuild)", 0
s_ch_noeng: db "DentLM needs the GPU engine, which is offline (/status)", 0
s_ch_ansq:  db 10, "Answer:", 0

SEC_BSS
g_dfw:      resb 1                      ; TUI decision session: 0 none, 1 pulp, 2 perio
g_dqi:      resd 1                      ; its current question
g_dnq:      resd 1
g_dbasis:   resd 1
g_dmask:    resd 4                      ; possible values per result field
g_dans:     resb DQ_MAX                 ; answers (option 1..n, 0 = unanswered)
g_dfull:    resb DQ_MAX                 ; one full assignment under enumeration
g_dnopt:    resb DQ_MAX
g_dign:     resd 1
            resb LST_MAX
g_dline:    resb LINE_MAX + 16
g_chq:      resb CH_QBYTES + 32
g_chn:      resd 1
g_chlen:    resd CH_MAX
g_chtok:    resd CH_MAX * CH_TOK
g_chopt:    resq CH_MAX                 ; option text and length
g_choptl:   resd CH_MAX
g_chs:      resd CH_MAX                 ; scores, then probabilities
g_chlse:    resd 1
g_chacc:    resq 1

section .text

; ---------------------------------------------------------------- question tables

; dq_list(edi = framework) -> rax = its first question
dq_list:
    mov esi, FW_Q
; fw_get(edi = framework 1..FW_N, esi = FW_ field) -> rax (rcx clobbered)
fw_get:
    lea eax, [rdi - 1]
    imul eax, eax, FW_SZ
    add eax, esi
    lea rcx, [rel fw_tab]
    mov rax, [rcx + rax]
    ret

; zskip(rdi) -> rax = just after its NUL
zskip:
    mov rax, rdi
.l:
    inc rax
    cmp byte [rax - 1], 0
    jne .l
    ret

; dq_nopt(rdi = question) -> eax = options, rdx = the first keyword
dq_nopt:
    call zskip                          ; key
    mov rdi, rax
    call zskip                          ; prompt
    mov rdx, rax
    xor ecx, ecx
.o:
    cmp byte [rax], 0
    je .ret
    inc ecx
    mov rdi, rax
    call zskip                          ; keyword
    mov rdi, rax
    call zskip                          ; description
    jmp .o
.ret:
    mov eax, ecx
    ret

; dq_next(rdi = question) -> rax = the next one (its key empty at the end)
dq_next:
    call dq_nopt
    mov rax, rdx
.o:
    cmp byte [rax], 0
    je .end
    mov rdi, rax
    call zskip
    mov rdi, rax
    call zskip
    jmp .o
.end:
    inc rax
    ret

; dq_get(edi = framework, esi = index) -> rax = that question
dq_get:
    push rbx
    mov ebx, esi
    call dq_list
.n:
    test ebx, ebx
    jz .ret
    mov rdi, rax
    call dq_next
    dec ebx
    jmp .n
.ret:
    pop rbx
    ret

; dq_opt(rdi = question, esi = option 1..n) -> rax = its keyword (the description follows)
dq_opt:
    push rbx
    mov ebx, esi
    call dq_nopt
    mov rax, rdx
.o:
    dec ebx
    jz .ret
    mov rdi, rax
    call zskip
    mov rdi, rax
    call zskip
    jmp .o
.ret:
    pop rbx
    ret

; dq_count(edi = framework) -> eax = questions; g_dnopt = their option counts
dq_count:
    push rbx
    push r12
    sub rsp, 8
    call dq_list
    mov rbx, rax
    xor r12d, r12d
.q:
    cmp byte [rbx], 0
    je .ret
    mov rdi, rbx
    call dq_nopt
    lea rcx, [rel g_dnopt]
    mov [rcx + r12], al
    inc r12d
    mov rdi, rbx
    call dq_next
    mov rbx, rax
    jmp .q
.ret:
    mov eax, r12d
    mov [rel g_dnq], eax
    add rsp, 8
    pop r12
    pop rbx
    ret

; nth(rdi = NUL-separated list, esi = index) -> rax = that entry
nth:
    mov rax, rdi
.n:
    test esi, esi
    jz .ret
    mov rdi, rax
    call zskip
    dec esi
    jmp .n
.ret:
    ret

; ieq(rdi = text, esi = length, rdx = NUL-terminated word) -> eax = 1 when equal ignoring ASCII case
ieq:
    xor ecx, ecx
.c:
    cmp ecx, esi
    je .end
    movzx eax, byte [rdx + rcx]
    test eax, eax
    jz .no
    movzx r8d, byte [rdi + rcx]
    or eax, 0x20
    or r8d, 0x20
    cmp eax, r8d
    jne .no
    inc ecx
    jmp .c
.end:
    cmp byte [rdx + rcx], 0
    jne .no
    mov eax, 1
    ret
.no:
    xor eax, eax
    ret

; ---------------------------------------------------------------- rules (g_dfull: option numbers, 1-based)

; rule_pulp -> eax = pulpal (dn_pulpal), edx = apical (dn_apical)
rule_pulp:
    lea r8, [rel g_dfull]
    movzx eax, byte [r8]                ; history
    cmp eax, 2
    je .treated
    cmp eax, 3
    je .initiated
    movzx eax, byte [r8 + 1]            ; cold
    cmp eax, 1
    je .necrosis
    cmp eax, 4
    je .sip
    cmp byte [r8 + 2], 2                ; spontaneous or referred pain
    je .sip
    cmp eax, 3
    je .rp
    cmp byte [r8 + 3], 2                ; deep, no symptoms
    je .aip
    xor eax, eax                        ; normal pulp
    jmp .apical
.rp:
    mov eax, 1
    jmp .apical
.sip:
    mov eax, 2
    jmp .apical
.aip:
    mov eax, 3
    jmp .apical
.necrosis:
    mov eax, 4
    jmp .apical
.treated:
    mov eax, 5
    jmp .apical
.initiated:
    mov eax, 6
.apical:
    mov edx, 4                          ; acute apical abscess
    cmp byte [r8 + 6], 2
    je .osteitis
    mov edx, 3                          ; chronic apical abscess
    cmp byte [r8 + 7], 2
    je .osteitis
    mov edx, 1                          ; symptomatic apical periodontitis
    cmp byte [r8 + 4], 2
    je .osteitis
    mov edx, 2                          ; asymptomatic apical periodontitis
    cmp byte [r8 + 5], 2
    je .osteitis
    xor edx, edx                        ; normal apical tissues
.osteitis:
    cmp byte [r8 + 8], 2
    jne .ret
    add edx, 5                          ; ... with condensing osteitis (alone: condensing osteitis)
.ret:
    ret

; rule_perio -> eax = stage (dn_stage), edx = grade (dn_grade), ecx = extent (dn_extent); g_dbasis = why
rule_perio:
    lea r8, [rel g_dfull]
    xor r9d, r9d                        ; basis bits
    movzx eax, byte [r8]                ; CAL
    cmp eax, 4
    je .rbl
    dec eax
    jmp .sev
.rbl:
    or r9d, 2
    movzx eax, byte [r8 + 1]
    cmp eax, 4
    je .nostage
    dec eax
    jmp .floor
.sev:
    or r9d, 1
.floor:
    movzx r10d, byte [r8 + 2]           ; tooth loss: option 2 (1-4 teeth) -> III, 3 (5+) -> IV
    cmp r10d, 2
    jb .c3
    cmp r10d, eax
    jbe .c3
    mov eax, r10d
    or r9d, 4
.c3:
    cmp byte [r8 + 3], 2
    jne .c4
    cmp eax, 2
    jae .c4
    mov eax, 2
    or r9d, 8
.c4:
    cmp byte [r8 + 4], 2
    jne .grade
    cmp eax, 3
    jae .grade
    mov eax, 3
    or r9d, 8
    jmp .grade
.nostage:
    mov eax, 4
.grade:
    movzx edx, byte [r8 + 6]            ; direct evidence
    cmp edx, 4
    je .ratio
    dec edx
    or r9d, 16
    jmp .mod
.ratio:
    movzx edx, byte [r8 + 7]
    cmp edx, 4
    je .pheno
    dec edx
    or r9d, 32
    jmp .mod
.pheno:
    movzx edx, byte [r8 + 8]
    cmp edx, 4
    je .default
    dec edx
    or r9d, 64
    jmp .mod
.default:
    mov edx, 1
    or r9d, 128
.mod:
    movzx ecx, byte [r8 + 9]            ; smoking: <10/day -> at least B, >=10 -> C
    dec ecx
    cmp ecx, edx
    jbe .dm
    mov edx, ecx
    or r9d, 256
.dm:
    movzx ecx, byte [r8 + 10]           ; diabetes: HbA1c <7% -> at least B, >=7% -> C
    dec ecx
    cmp ecx, edx
    jbe .ext
    mov edx, ecx
    or r9d, 512
.ext:
    movzx ecx, byte [r8 + 5]
    dec ecx
    mov [rel g_dbasis], r9d
    ret

; rule_col(rdi = form columns) -> eax = the highest column among the answers (ADA caries risk, swelling triage)
rule_col:
    mov rsi, rdi
    lea r8, [rel g_dfull]
    xor eax, eax
    xor ecx, ecx
.q:
    cmp ecx, [rel g_dnq]
    jae .ret
    movzx edx, byte [r8 + rcx]
    lea r9, [rsi + rcx*4 - 1]
    movzx edx, byte [r9 + rdx]
    cmp edx, eax
    cmova eax, edx
    inc ecx
    jmp .q
.ret:
    ret

; rule_mronj -> eax = dn_mronj (AAOMS 2022). Questions: drug, radiation, exposed, weeks, nonspecific, infection,
; extent (1 no, 2 yes)
rule_mronj:
    lea r8, [rel g_dfull]
    xor eax, eax
    cmp byte [r8], 1                    ; no antiresorptive / antiangiogenic medication
    je .ret
    mov eax, 1
    cmp byte [r8 + 1], 2                ; radiation or metastasis in the jaws
    je .ret
    cmp byte [r8 + 2], 2
    je .exposed
    mov eax, 2                          ; at risk
    cmp byte [r8 + 4], 2
    jne .ret
    mov eax, 3                          ; stage 0
    ret
.exposed:
    mov eax, 7
    cmp byte [r8 + 3], 2                ; more than 8 weeks
    jne .ret
    cmp byte [r8 + 6], 2
    je .s3
    mov eax, 4                          ; stage 1
    cmp byte [r8 + 5], 2
    jne .ret
    mov eax, 5                          ; stage 2
    ret
.s3:
    mov eax, 8                          ; stage-3 features without infection
    cmp byte [r8 + 5], 2
    jne .ret
    mov eax, 6                          ; stage 3
.ret:
    ret

; rule_implant -> eax = dn_implant (2017 case definitions). Questions: bleeding (1 none / single spot, 2 yes),
; suppuration, baseline (1 yes, 2 no), pdinc, boneloss, pd6, bone3 (1 no, 2 yes)
rule_implant:
    lea r8, [rel g_dfull]
    xor ecx, ecx                        ; inflammation: bleeding or suppuration
    cmp byte [r8], 2
    sete cl
    cmp byte [r8 + 1], 2
    sete dl
    or cl, dl
    cmp byte [r8 + 2], 1
    jne .nobase
    cmp byte [r8 + 4], 2                ; with previous data
    je .loss
    mov eax, 1                          ; mucositis
    test ecx, ecx
    jnz .ret
    xor eax, eax                        ; health, unless probing depth increased
    cmp byte [r8 + 3], 2
    jne .ret
    mov eax, 3
    ret
.loss:
    mov eax, 3
    test ecx, ecx
    jz .ret
    cmp byte [r8 + 3], 2
    jne .ret
    mov eax, 2                          ; peri-implantitis
    ret
.nobase:
    mov eax, 3
    test ecx, ecx
    jz .quiet
    cmp byte [r8 + 6], 2
    jne .muc
    cmp byte [r8 + 5], 2
    jne .ret
    mov eax, 2                          ; peri-implantitis: bleeding/suppuration, PD >= 6, bone >= 3 mm
    ret
.muc:
    mov eax, 1
    ret
.quiet:
    cmp byte [r8 + 6], 2
    je .ret
    xor eax, eax
.ret:
    ret

; ---------------------------------------------------------------- evaluation and report

; dec_eval(edi = framework): g_dmask = every result each field can take over the unanswered questions' options
dec_eval:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r15d, edi
    call dq_count
    mov r12d, eax
    xor eax, eax
    mov [rel g_dmask], eax
    mov [rel g_dmask + 4], eax
    mov [rel g_dmask + 8], eax
    xor ecx, ecx                        ; first assignment: the answers, 1 where unanswered
.init:
    cmp ecx, r12d
    jae .run
    lea rdx, [rel g_dans]
    movzx eax, byte [rdx + rcx]
    test eax, eax
    jnz .set
    inc eax
.set:
    lea rdx, [rel g_dfull]
    mov [rdx + rcx], al
    inc ecx
    jmp .init
.run:
    mov edi, r15d
    mov esi, FW_COL
    call fw_get
    test rax, rax
    jnz .col
    cmp r15d, 2
    je .perio
    cmp r15d, 6
    je .mronj
    ja .implant
    call rule_pulp
    xor ecx, ecx
    jmp .mark
.mronj:
    call rule_mronj
    jmp .one
.implant:
    call rule_implant
    jmp .one
.col:
    mov rdi, rax
    call rule_col
.one:
    xor edx, edx
    xor ecx, ecx
    jmp .mark
.perio:
    call rule_perio
.mark:
    bts dword [rel g_dmask], eax
    bts dword [rel g_dmask + 4], edx
    bts dword [rel g_dmask + 8], ecx
    xor ecx, ecx                        ; next assignment (mixed radix over the unanswered questions)
.inc:
    cmp ecx, r12d
    jae .done
    lea rdx, [rel g_dans]
    cmp byte [rdx + rcx], 0
    jne .nextq
    lea rdx, [rel g_dfull]
    movzx eax, byte [rdx + rcx]
    inc eax
    lea r8, [rel g_dnopt]
    cmp al, [r8 + rcx]
    jbe .store
    mov byte [rdx + rcx], 1
.nextq:
    inc ecx
    jmp .inc
.store:
    mov [rdx + rcx], al
    jmp .run
.done:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; dec_report(edi = framework): evaluate and write the result lines
dec_report:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r15d, edi
    call dec_eval
    mov edi, r15d
    mov esi, FW_H
    call fw_get
    mov rdi, rax
    call a_text
    xor r12d, r12d                      ; field
    xor r14d, r14d                      ; 1 when a field abstains
.field:
    mov edi, r15d
    mov esi, FW_NF
    call fw_get
    cmp r12d, eax
    jae .after
    call a_line
    mov edi, r15d
    mov esi, FW_FN
    call fw_get
    mov rdi, rax
    mov esi, r12d
    call nth
    mov rdi, rax
    call out_str
    lea rdi, [rel s_d_sep]
    call out_str
    lea rax, [rel g_dmask]
    mov ebx, [rax + r12*4]
    popcnt eax, ebx
    cmp eax, 1
    jne .abstain
    bsf esi, ebx
    mov edi, r12d
    call .names
    mov rdi, rax
    call out_str
    lea rdi, [rel s_d_auto]
    call out_str
    jmp .eol
.abstain:
    mov r14d, 1
    lea rdi, [rel s_d_abst]
    call out_str
    xor ecx, ecx
.set:
    test ebx, ebx
    jz .setend
    bsf esi, ebx
    btr ebx, esi
    test ecx, ecx
    jz .first
    push rsi
    push rsi
    lea rdi, [rel s_d_or]
    call out_str
    pop rsi
    pop rsi
.first:
    mov edi, r12d
    call .names
    mov rdi, rax
    call out_str
    mov ecx, 1
    jmp .set
.setend:
    lea rdi, [rel s_d_abst2]
    call out_str
.eol:
    call a_end
    inc r12d
    jmp .field
.after:
    xor ebx, ebx                        ; unanswered questions
    xor r13d, r13d
.un:
    cmp ebx, [rel g_dnq]
    jae .unend
    lea rax, [rel g_dans]
    cmp byte [rax + rbx], 0
    jne .unnext
    test r13d, r13d
    jnz .comma
    call a_line
    lea rdi, [rel s_d_unans]
    call out_str
    jmp .key
.comma:
    mov edi, ' '
    call out_chr
.key:
    mov edi, r15d
    mov esi, ebx
    call dq_get
    mov rdi, rax
    call out_str
    inc r13d
.unnext:
    inc ebx
    jmp .un
.unend:
    test r13d, r13d
    jz .basis
    test r14d, r14d
    jnz .unclose
    lea rdi, [rel s_d_unans2]
    call out_str
.unclose:
    call a_end
.basis:
    cmp r15d, 2                         ; perio: why, when everything was answered
    je .pbasis
    mov edi, r15d                       ; form-column tables: the deciding items
    mov esi, FW_COL
    call fw_get
    test rax, rax
    jnz .drivers
    jmp .notes
.pbasis:
    test r13d, r13d
    jnz .notes
    call a_line
    lea rdi, [rel s_d_basis]
    call out_str
    mov ebx, [rel g_dbasis]
    lea rdi, [rel s_d_b0]
    test ebx, 1
    jnz .b0
    lea rdi, [rel s_d_b1]
    test ebx, 2
    jz .b2
.b0:
    call out_str
.b2:
    xor r12d, r12d
.bits:
    inc r12d
    cmp r12d, 10
    jae .bend
    cmp r12d, 2
    jb .bits
    bt ebx, r12d
    jnc .bits
    lea rdi, [rel s_d_b2]
    mov esi, r12d
    sub esi, 2
    call nth
    mov rdi, rax
    call out_str
    jmp .bits
.bend:
    call a_end
    jmp .notes
.drivers:                               ; caries: the answered items in the deciding column
    mov ebx, [rel g_dmask]
    popcnt eax, ebx
    cmp eax, 1
    jne .notes
    bsf ebx, ebx                        ; the risk
    test ebx, ebx
    jz .notes
    call a_line
    lea rdi, [rel s_d_drv]
    call out_str
    mov edi, r15d
    mov esi, FW_COL
    call fw_get
    mov r14, rax
    xor r12d, r12d
.dq:
    cmp r12d, [rel g_dnq]
    jae .dend
    lea rax, [rel g_dans]
    movzx eax, byte [rax + r12]
    test eax, eax
    jz .dnext
    lea rcx, [r14 + r12*4 - 1]
    movzx eax, byte [rcx + rax]
    cmp eax, ebx
    jne .dnext
    mov edi, ' '
    call out_chr
    mov edi, r15d
    mov esi, r12d
    call dq_get
    mov rdi, rax
    call out_str
.dnext:
    inc r12d
    jmp .dq
.dend:
    call a_end
.notes:
    cmp r15d, 5                         ; swelling triage still open to emergency care
    jne .pnote
    mov eax, [rel g_dmask]
    bt eax, 3
    jnc .foot
    popcnt eax, eax
    cmp eax, 1
    je .foot
    lea rdi, [rel s_dn_urg]
    call a_text
    jmp .foot
.pnote:
    cmp r15d, 1
    jne .foot
    bt dword [rel g_dmask], 4           ; pulp necrosis possible
    jnc .foot
    lea rdi, [rel s_dn_necro]
    call a_text
.foot:
    mov edi, r15d
    mov esi, FW_F
    call fw_get
    mov rdi, rax
    call a_text
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
.names:                                 ; edi = field, esi = value -> rax = its name (framework r15d)
    push rsi
    lea esi, [rdi*8 + FW_R]
    mov edi, r15d
    call fw_get
    mov rdi, rax
    pop rsi
    jmp nth

; ---------------------------------------------------------------- answers

; dec_fw(rdi = word, esi = length) -> eax = the framework (fw_tab order), 0 none
dec_fw:
    push rbx
    push r12
    push r13
    push r14
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    lea r13, [rel s_fw_names]
    xor r14d, r14d
.n:
    cmp byte [r13], 0
    je .none
    inc r14d
    mov rdi, rbx
    mov esi, r12d
    mov rdx, r13
    call ieq
    test eax, eax
    jnz .hit
    mov rdi, r13
    call zskip
    mov r13, rax
    jmp .n
.hit:
    mov eax, r14d
    jmp .ret
.none:
    xor eax, eax
.ret:
    add rsp, 8
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; dec_option(edi = framework, esi = question, rdx = text, ecx = length) -> eax = option 1..n, 0 for "?", -1 if
; neither a number in range nor a keyword
dec_option:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r12, rdx
    mov r13d, ecx
    call dq_get
    mov rbx, rax
    cmp r13d, 1
    jne .num
    cmp byte [r12], '?'
    je .skip
.num:
    xor eax, eax                        ; a number?
    xor ecx, ecx
.d:
    cmp ecx, r13d
    jae .isnum
    movzx edx, byte [r12 + rcx]
    sub edx, '0'
    cmp edx, 9
    ja .kw
    imul eax, eax, 10
    add eax, edx
    inc ecx
    jmp .d
.isnum:
    test r13d, r13d
    jz .bad
    mov r14d, eax
    mov rdi, rbx
    call dq_nopt
    test r14d, r14d
    jz .kw
    cmp r14d, eax
    ja .kw                              ; "5+" style keywords start with a digit
    mov eax, r14d
    jmp .ret
.kw:
    mov rdi, rbx
    call dq_nopt
    mov r14d, eax
    mov r15, rdx
    mov ebx, 1
.k:
    cmp ebx, r14d
    ja .bad
    mov rdi, r12
    mov esi, r13d
    mov rdx, r15
    call ieq
    test eax, eax
    jnz .hit
    mov rdi, r15
    call zskip
    mov rdi, rax
    call zskip
    mov r15, rax
    inc ebx
    jmp .k
.hit:
    mov eax, ebx
    jmp .ret
.skip:
    xor eax, eax
    jmp .ret
.bad:
    mov eax, -1
.ret:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; dec_line(rdi = "framework key=value ...", esi = length) -> eax = framework (0 when the first word is none):
; g_dans from the pairs (blank or comma separated, "?" = unknown); unknown keys / values go to g_dign
dec_line:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 24                         ; [rsp] key length, [rsp + 8] question index
    mov rbx, rdi
    mov r12d, esi
    xor r13d, r13d                      ; position
    mov dword [rel g_dign], 0
    call .word
    mov rdi, rax
    mov esi, edx
    call dec_fw
    mov r15d, eax
    test eax, eax
    jz .ret
    lea rdi, [rel g_dans]
    xor eax, eax
    mov ecx, DQ_MAX
    rep stosb
    mov edi, r15d
    call dq_count
.pair:
    call .word
    test edx, edx
    jz .done
    mov r14, rax                        ; "key=value"
    mov ebp, edx
    xor ecx, ecx
.eq:
    cmp ecx, ebp
    jae .ignore
    cmp byte [r14 + rcx], '='
    je .split
    inc ecx
    jmp .eq
.split:
    mov [rsp], ecx
    mov dword [rsp + 8], 0
.q:
    mov eax, [rsp + 8]
    cmp eax, [rel g_dnq]
    jae .ignore
    mov edi, r15d
    mov esi, eax
    call dq_get
    mov rdx, rax
    mov rdi, r14
    mov esi, [rsp]
    call ieq
    test eax, eax
    jnz .qhit
    inc dword [rsp + 8]
    jmp .q
.qhit:
    mov ecx, [rsp]
    lea rdx, [r14 + rcx + 1]
    mov eax, ebp
    sub eax, ecx
    dec eax
    mov ecx, eax
    mov edi, r15d
    mov esi, [rsp + 8]
    call dec_option
    test eax, eax
    js .ignore
    mov ecx, [rsp + 8]
    lea rdx, [rel g_dans]
    mov [rdx + rcx], al
    jmp .pair
.ignore:
    lea rdi, [rel g_dign]
    mov rsi, r14
    mov edx, ebp
    call lst_add
    jmp .pair
.done:
    mov eax, r15d
.ret:
    add rsp, 24
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
.word:                                  ; -> rax = the next word of [rbx, rbx + r12) from r13, edx = its length
.w0:
    cmp r13d, r12d
    jae .wnone
    movzx eax, byte [rbx + r13]
    cmp eax, ' '
    je .wskip
    cmp eax, ','
    je .wskip
    cmp eax, 9
    je .wskip
    cmp eax, 10
    jne .w1
.wskip:
    inc r13d
    jmp .w0
.w1:
    lea rax, [rbx + r13]
    xor edx, edx
.w2:
    cmp r13d, r12d
    jae .wret
    movzx ecx, byte [rbx + r13]
    cmp ecx, ' '
    jbe .wret
    cmp ecx, ','
    je .wret
    inc r13d
    inc edx
    jmp .w2
.wnone:
    xor edx, edx
    lea rax, [rbx + r13]
.wret:
    ret

; dec_text(rdi = line, esi = length) -> eax = framework (0: none): the CLI, tool and one-shot TUI form
dec_text:
    push rbx
    sub rsp, 16
    call dec_line
    mov ebx, eax
    test eax, eax
    jnz .ok
    lea rdi, [rel s_d_nofw]
    call a_text
    jmp .ret
.ok:
    cmp dword [rel g_dign], 0
    je .rep
    lea rdi, [rel s_d_ign]
    lea rsi, [rel g_dign]
    call a_list_line
.rep:
    mov edi, ebx
    call dec_report
.ret:
    mov eax, ebx
    add rsp, 16
    pop rbx
    ret

; ---------------------------------------------------------------- TUI: /decide session with choice menus

; cmd_decide(rdi = argument, esi = length)
cmd_decide:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12d, esi
    mov qword [rel g_opos], 0
    test r12d, r12d
    jz .list
    xor ecx, ecx                        ; first word
.w:
    cmp ecx, r12d
    jae .w1
    cmp byte [rbx + rcx], ' '
    je .w1
    inc ecx
    jmp .w
.w1:
    mov r13d, ecx
    mov rdi, rbx
    mov esi, ecx
    lea rdx, [rel s_fw_stop]
    call ieq
    test eax, eax
    jnz .stop
    mov rdi, rbx
    mov esi, r13d
    call dec_fw
    test eax, eax
    jz .nofw
    cmp r13d, r12d                      ; pairs follow: evaluate at once
    jb .oneshot
    mov [rel g_dfw], al
    mov edi, eax
    call dq_count
    lea rdi, [rel g_dans]
    xor eax, eax
    mov ecx, DQ_MAX
    rep stosb
    mov dword [rel g_dqi], 0
    call dec_ask
    jmp .ret
.oneshot:
    mov byte [rel g_dfw], 0
    mov rdi, rbx
    mov esi, r12d
    call dec_text
    jmp .ingest
.stop:
    mov byte [rel g_dfw], 0
    lea rsi, [rel s_d_stop]
    mov edi, 'S'
    call tr_put
    jmp .ret
.nofw:
    lea rsi, [rel s_d_nofw]
    mov edi, 'E'
    call tr_put
    jmp .ret
.list:
    lea rdi, [rel s_d_list]
    call a_text
.ingest:
    mov edi, 'A'
    call tr_ingest
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; dec_ask: the session's current question and its numbered options as an answer block
dec_ask:
    push rbx
    push r12
    push r13
    mov qword [rel g_opos], 0
    movzx edi, byte [rel g_dfw]
    mov esi, [rel g_dqi]
    call dq_get
    mov rbx, rax
    movzx edi, byte [rel g_dfw]         ; "Pulp 2/9 · prompt"
    mov esi, FW_T
    call fw_get
    mov rdi, rax
    call out_str
    lea rdi, [rel s_d_q1]
    call out_str
    mov edi, [rel g_dqi]
    inc edi
    call out_u32
    lea rdi, [rel s_d_q2]
    call out_str
    mov edi, [rel g_dnq]
    call out_u32
    lea rdi, [rel s_d_q3]
    call out_str
    mov rdi, rbx
    call zskip
    mov rdi, rax
    call out_str
    mov edi, 10
    call out_chr
    mov rdi, rbx
    call dq_nopt
    mov r13d, eax
    mov rbx, rdx
    xor r12d, r12d
.o:
    cmp r12d, r13d
    jae .skip
    inc r12d
    lea rdi, [rel s_2sp]
    call out_str
    mov edi, r12d
    call out_u32
    mov edi, ' '
    call out_chr
    mov edi, ' '
    call out_chr
    mov rdi, rbx                        ; keyword, padded
    call out_str
    mov rdi, rbx
    call str_end
    sub rax, rbx
    mov ecx, 13
    sub ecx, eax
    jle .desc
    lea rdi, [rel s_d_pad]
    add rdi, 12
    sub rdi, rcx
    cmp ecx, 12
    jbe .padok
    lea rdi, [rel s_d_pad]
.padok:
    call out_str
.desc:
    mov rdi, rbx
    call zskip
    mov rbx, rax
    mov rdi, rax
    call out_str
    mov rdi, rbx
    call zskip
    mov rbx, rax
    mov edi, 10
    call out_chr
    jmp .o
.skip:
    lea rdi, [rel s_d_skip]
    call out_str
    mov edi, 10
    call out_chr
    lea rdi, [rel s_d_hint]
    call out_str
    mov edi, 'A'
    call tr_ingest
    pop r13
    pop r12
    pop rbx
    ret

; dec_typed(rdi = text, esi = length): a typed line while a session runs answers its current question
dec_typed:
    push rbx
    push r12
    push r13
.lead:
    test esi, esi
    jz .bad
    cmp byte [rdi], ' '
    jne .go
    inc rdi
    dec esi
    jmp .lead
.go:
    mov rdx, rdi
    mov ecx, esi
.trail:
    cmp byte [rdx + rcx - 1], ' '
    jne .opt
    dec ecx
    jmp .trail
.opt:
    movzx edi, byte [rel g_dfw]
    mov esi, [rel g_dqi]
    call dec_option
    test eax, eax
    js .bad
    mov ebx, [rel g_dqi]
    lea rcx, [rel g_dans]
    mov [rcx + rbx], al
    inc ebx
    mov [rel g_dqi], ebx
    cmp ebx, [rel g_dnq]
    jae .end
    call dec_ask
    jmp .ret
.end:
    movzx ebx, byte [rel g_dfw]
    mov byte [rel g_dfw], 0
    mov qword [rel g_opos], 0
    mov edi, ebx
    call dec_report
    mov edi, 'A'
    call tr_ingest
    jmp .ret
.bad:
    lea rsi, [rel s_d_bad]
    mov edi, 'E'
    call tr_put
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; menu_dec(edi = where the typed text starts): the current question's keywords as the completion menu
menu_dec:
    push rbx
    push r12
    push r13
    mov [rel g_mword], edi
    mov dword [rel g_mdirn], 0
    lea rax, [rel g_line]
    add rax, rdi
    mov [rel g_mpre], rax
    mov eax, [rel g_cur]
    sub eax, edi
    mov [rel g_mpren], eax
    mov dword [rel g_mn], 0
    movzx edi, byte [rel g_dfw]
    mov esi, [rel g_dqi]
    call dq_get
    mov rdi, rax
    call dq_nopt
    mov r12d, eax
    mov rbx, rdx
.o:
    test r12d, r12d
    jz .show
    mov rdi, rbx
    xor esi, esi
    call menu_add
    mov rdi, rbx
    call zskip
    mov rdi, rax
    call zskip
    mov rbx, rax
    dec r12d
    jmp .o
.show:
    mov edi, 2
    call menu_show
    pop r13
    pop r12
    pop rbx
    ret

; menu_fws(edi = where the typed argument starts): /decide's menu
menu_fws:
    push rbx
    mov [rel g_mword], edi
    mov dword [rel g_mdirn], 0
    lea rax, [rel g_line]
    add rax, rdi
    mov [rel g_mpre], rax
    mov eax, [rel g_cur]
    sub eax, edi
    mov [rel g_mpren], eax
    mov dword [rel g_mn], 0
    mov ebx, 1
.f:
    mov edi, ebx
    mov esi, FW_NAME
    call fw_get
    mov rdi, rax
    xor esi, esi
    call menu_add
    inc ebx
    cmp ebx, FW_N
    jbe .f
    lea rdi, [rel s_fw_stop]
    xor esi, esi
    call menu_add
    mov edi, 2
    call menu_show
    pop rbx
    ret

; ---------------------------------------------------------------- the LLM tool: key and keyword list

; emit_dec_keys: "pulp: history=none|treated|initiated; cold=... perio: ..." into the request (JSON-escaped)
emit_dec_keys:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r15d, 1
.fw:
    mov edi, r15d
    mov esi, FW_NAME
    call fw_get
    mov rdi, rax
    call req_esc_str
    mov al, ':'
    call req_byte
    mov edi, r15d
    call dq_list
    mov rbx, rax
.q:
    cmp byte [rbx], 0
    je .fwend
    mov al, ' '
    call req_byte
    mov rdi, rbx
    call req_esc_str
    mov al, '='
    call req_byte
    mov rdi, rbx
    call dq_nopt
    mov r12d, eax
    mov r13, rdx
    xor r14d, r14d
.o:
    cmp r14d, r12d
    jae .qend
    test r14d, r14d
    jz .kw
    mov al, '|'
    call req_byte
.kw:
    mov rdi, r13
    call req_esc_str
    mov rdi, r13
    call zskip
    mov rdi, rax
    call zskip
    mov r13, rax
    inc r14d
    jmp .o
.qend:
    mov al, ';'
    call req_byte
    mov rdi, rbx
    call dq_next
    mov rbx, rax
    jmp .q
.fwend:
    inc r15d
    cmp r15d, FW_N
    jbe .space
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
.space:
    mov al, ' '
    call req_byte
    jmp .fw

; ---------------------------------------------------------------- DentLM option scoring

; x87_exp(xmm0) -> xmm0 = e^x; x87_ln(xmm0) -> xmm0 = ln x (x87: exact enough, no libm)
x87_exp:
    sub rsp, 8
    movss [rsp], xmm0
    fld dword [rsp]
    fldl2e
    fmulp st1, st0
    fld st0
    frndint
    fsub st1, st0
    fxch st1
    f2xm1
    fld1
    faddp st1, st0
    fscale
    fstp st1
    fstp dword [rsp]
    movss xmm0, [rsp]
    add rsp, 8
    ret
x87_ln:
    sub rsp, 8
    movss [rsp], xmm0
    fldln2
    fld dword [rsp]
    fyl2x
    fstp dword [rsp]
    movss xmm0, [rsp]
    add rsp, 8
    ret

; ch_lse -> g_chlse = ln sum exp(g_lm_logits): the normaliser of the next-token distribution
ch_lse:
    push rbx
    sub rsp, 16
    lea rax, [rel g_lm_logits]
    movss xmm0, [rax]
    mov ecx, 1
.max:
    cmp ecx, [rel lm_V]
    jae .sum
    maxss xmm0, [rax + rcx*4]
    inc ecx
    jmp .max
.sum:
    movss [rsp], xmm0                   ; the maximum
    xorpd xmm1, xmm1
    movsd [rsp + 8], xmm1               ; the sum (double)
    xor ebx, ebx
.e:
    cmp ebx, [rel lm_V]
    jae .done
    lea rax, [rel g_lm_logits]
    movss xmm0, [rax + rbx*4]
    subss xmm0, [rsp]
    call x87_exp
    cvtss2sd xmm0, xmm0
    addsd xmm0, [rsp + 8]
    movsd [rsp + 8], xmm0
    inc ebx
    jmp .e
.done:
    cvtsd2ss xmm0, [rsp + 8]
    call x87_ln
    addss xmm0, [rsp]
    movss [rel g_chlse], xmm0
    add rsp, 16
    pop rbx
    ret

; ch_logp(edi = token) -> xmm0 = ln p(token) from the current logits (ch_lse first)
ch_logp:
    lea rax, [rel g_lm_logits]
    movss xmm0, [rax + rdi*4]
    subss xmm0, [rel g_chlse]
    ret

; ch_run(rdi = "question | option | option ...", esi = length): rank the options, Laya-style answer lines.
; The model must be resident (llm_open + llm_gpu).
ch_run:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    xor r13d, r13d                      ; segment start
    mov dword [rel g_chn], -1           ; -1: the question comes first
.seg:
    mov ecx, r13d
.find:
    cmp ecx, r12d
    jae .cut
    cmp byte [rbx + rcx], '|'
    je .cut
    inc ecx
    jmp .find
.cut:
    mov r14d, ecx                       ; segment [r13, r14), trimmed
    mov eax, r13d
.l:
    cmp eax, r14d
    jae .empty
    cmp byte [rbx + rax], ' '
    jne .r
    inc eax
    jmp .l
.r:
    cmp byte [rbx + r14 - 1], ' '
    jne .got
    dec r14d
    jmp .r
.got:
    mov edx, r14d
    sub edx, eax
    mov r8d, [rel g_chn]
    cmp r8d, -1
    jne .option
    cmp edx, CH_QBYTES
    ja .long
    lea rdi, [rel g_chq]                ; question + "\nAnswer:"
    lea rsi, [rbx + rax]
    mov ecx, edx
    rep movsb
    lea rsi, [rel s_ch_ansq]
    mov ecx, 8
    rep movsb
    mov byte [rdi], 0
    lea rcx, [rel g_chq]
    sub rdi, rcx
    mov [rel g_chacc], rdi              ; question bytes
    mov dword [rel g_chn], 0
    jmp .nextseg
.option:
    cmp r8d, CH_MAX
    jae .usage
    cmp edx, 200
    ja .long
    lea rcx, [rel g_chopt]
    lea rsi, [rbx + rax]
    mov [rcx + r8*8], rsi
    lea rcx, [rel g_choptl]
    mov [rcx + r8*4], edx
    inc dword [rel g_chn]
    jmp .nextseg
.empty:
    cmp dword [rel g_chn], -1
    je .usage
.nextseg:
    mov ecx, r14d                       ; r14 was trimmed: continue after this segment's '|'
.adv:
    cmp ecx, r12d
    jae .parsed
    cmp byte [rbx + rcx], '|'
    je .bar
    inc ecx
    jmp .adv
.bar:
    lea r13d, [rcx + 1]
    jmp .seg
.parsed:
    cmp dword [rel g_chn], 2
    jl .usage
    ; ---- tokens: <|endoftext|> question, then each option alone (" option")
    mov eax, [rel lm_eot]
    mov [rel g_lm_ids], eax
    mov dword [rel lm_n], 1
    lea rdi, [rel g_chq]
    mov rsi, [rel g_chacc]
    call llm_encode
    mov ebp, [rel lm_n]                 ; context tokens
    xor r15d, r15d
.enc:
    cmp r15d, [rel g_chn]
    jae .encoded
    mov [rel lm_n], ebp
    lea rdi, [rel g_dline]              ; " " + option
    mov byte [rdi], ' '
    inc rdi
    lea rcx, [rel g_chopt]
    mov rsi, [rcx + r15*8]
    lea rcx, [rel g_choptl]
    mov ecx, [rcx + r15*4]
    mov edx, ecx
    rep movsb
    lea rdi, [rel g_dline]
    lea esi, [rdx + 1]
    call llm_encode
    mov ecx, [rel lm_n]
    sub ecx, ebp
    jz .long
    cmp ecx, CH_TOK
    ja .long
    lea rax, [rel g_chlen]
    mov [rax + r15*4], ecx
    lea eax, [rbp + rcx]
    cmp eax, [rel lm_ctx]
    ja .long
    lea rsi, [rel g_lm_ids]             ; keep the option's tokens
    lea rsi, [rsi + rbp*4]
    imul rdi, r15, CH_TOK * 4
    lea rax, [rel g_chtok]
    add rdi, rax
    rep movsd
    inc r15d
    jmp .enc
.encoded:
    mov [rel lm_n], ebp
    ; ---- prefill the context
    xor r14d, r14d
.pre:
    mov eax, ebp
    sub eax, r14d
    jz .scored0
    mov ecx, LM_TMAX
    cmp eax, ecx
    cmova eax, ecx
    mov edi, eax
    mov esi, r14d
    add r14d, eax
    call lm_forward
    jmp .pre
.scored0:
    call ch_lse                         ; first token of every option
    xor r15d, r15d
.first:
    cmp r15d, [rel g_chn]
    jae .rest
    imul rax, r15, CH_TOK * 4
    lea rcx, [rel g_chtok]
    mov edi, [rcx + rax]
    call ch_logp
    lea rax, [rel g_chs]
    movss [rax + r15*4], xmm0
    inc r15d
    jmp .first
.rest:
    xor r15d, r15d                      ; option
.opt:
    cmp r15d, [rel g_chn]
    jae .probs
    xor r14d, r14d                      ; its token j: feed it, read j + 1
.tok:
    lea rax, [rel g_chlen]
    mov eax, [rax + r15*4]
    dec eax
    cmp r14d, eax
    jae .mean
    imul rax, r15, CH_TOK * 4
    lea rcx, [rel g_chtok]
    add rcx, rax
    mov eax, [rcx + r14*4]
    lea edx, [rbp + r14]
    lea r8, [rel g_lm_ids]
    mov [r8 + rdx*4], eax
    mov edi, 1
    mov esi, edx
    call lm_forward
    call ch_lse
    imul rax, r15, CH_TOK * 4
    lea rcx, [rel g_chtok]
    add rcx, rax
    mov edi, [rcx + r14*4 + 4]
    call ch_logp
    lea rax, [rel g_chs]
    addss xmm0, [rax + r15*4]
    movss [rax + r15*4], xmm0
    inc r14d
    jmp .tok
.mean:
    lea rax, [rel g_chlen]
    cvtsi2ss xmm1, dword [rax + r15*4]
    lea rax, [rel g_chs]
    movss xmm0, [rax + r15*4]
    divss xmm0, xmm1
    divss xmm0, [rel f_dlm_t]           ; / temperature
    movss [rax + r15*4], xmm0
    inc r15d
    jmp .opt
.probs:
    lea rax, [rel g_chs]                ; softmax
    movss xmm0, [rax]
    mov ecx, 1
.pm:
    cmp ecx, [rel g_chn]
    jae .pe
    maxss xmm0, [rax + rcx*4]
    inc ecx
    jmp .pm
.pe:
    movss [rsp], xmm0
    xor r15d, r15d
    xorps xmm0, xmm0
    movss [rsp + 4], xmm0               ; sum
.px:
    cmp r15d, [rel g_chn]
    jae .pn
    lea rax, [rel g_chs]
    movss xmm0, [rax + r15*4]
    subss xmm0, [rsp]
    call x87_exp
    lea rax, [rel g_chs]
    movss [rax + r15*4], xmm0
    addss xmm0, [rsp + 4]
    movss [rsp + 4], xmm0
    inc r15d
    jmp .px
.pn:
    xor r15d, r15d
.pd:
    cmp r15d, [rel g_chn]
    jae .report
    lea rax, [rel g_chs]
    movss xmm0, [rax + r15*4]
    divss xmm0, [rsp + 4]
    movss [rax + r15*4], xmm0
    inc r15d
    jmp .pd
.report:
    lea rdi, [rel s_ch_hdr]
    call a_text
    xor r15d, r15d
    xor r14d, r14d                      ; prediction set: p >= 1 - qhat (bits)
    movss xmm1, [rel f_one]
    subss xmm1, [rel f_dlm_q]
    movss [rsp], xmm1
.line:
    cmp r15d, [rel g_chn]
    jae .verdict
    call a_line
    lea rdi, [rel s_2sp]
    call out_str
    lea edi, [r15 + 1]
    call out_u32
    mov edi, ' '
    call out_chr
    lea rcx, [rel g_chopt]
    mov rdi, [rcx + r15*8]
    lea rcx, [rel g_choptl]
    mov esi, [rcx + r15*4]
    call out_mem
    lea rdi, [rel s_ch_p]
    call out_str
    lea rax, [rel g_chs]
    movss xmm0, [rax + r15*4]
    comiss xmm0, [rsp]
    jb .notin
    bts r14d, r15d
.notin:
    call out_f3
    call a_end
    inc r15d
    jmp .line
.verdict:
    call a_line
    popcnt eax, r14d
    cmp eax, 1
    jne .abst
    lea rdi, [rel s_ch_ans]
    call out_str
    bsf ebx, r14d
    lea rcx, [rel g_chopt]
    mov rdi, [rcx + rbx*8]
    lea rcx, [rel g_choptl]
    mov esi, [rcx + rbx*4]
    call out_mem
    lea rdi, [rel s_d_auto]
    call out_str
    jmp .vend
.abst:
    lea rdi, [rel s_d_abst]
    call out_str
    xor ebp, ebp
.as:
    test r14d, r14d
    jz .asend
    bsf ebx, r14d
    btr r14d, ebx
    test ebp, ebp
    jz .asf
    lea rdi, [rel s_d_or]
    call out_str
.asf:
    lea rcx, [rel g_chopt]
    mov rdi, [rcx + rbx*8]
    lea rcx, [rel g_choptl]
    mov esi, [rcx + rbx*4]
    call out_mem
    mov ebp, 1
    jmp .as
.asend:
    lea rdi, [rel s_d_abst2]
    call out_str
.vend:
    call a_end
    jmp .ret
.long:
    lea rdi, [rel s_ch_long]
    call a_text
    jmp .ret
.usage:
    lea rdi, [rel s_ch_use]
    call a_text
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; cmd_choose(rdi = argument, esi = length): /choose in the TUI (the model loads on first use)
cmd_choose:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    mov qword [rel g_opos], 0
    cmp byte [rel g_eng], 0
    jne .eng
    lea rdi, [rel s_ch_noeng]
    call a_text
    jmp .out
.eng:
    call llm_open
    test eax, eax
    jz .open
    mov qword [rel g_opos], 0           ; llm_open's own message went to the message line
    lea rdi, [rel s_ch_nolm]
    call a_text
    jmp .out
.open:
    call llm_gpu
    mov rdi, rbx
    mov esi, r12d
    call ch_run
.out:
    mov edi, 'A'
    call tr_ingest
    add rsp, 8
    pop r12
    pop rbx
    ret

; ---------------------------------------------------------------- command line: -D and -c

; dec_cli(rdi = "framework key=value ...") -> eax = exit status: 0, or 2 for no such framework
dec_cli:
    push rbx
    mov qword [rel g_cpfx], 0
    mov rbx, rdi
    call str_len
    mov esi, eax
    mov rdi, rbx
    call dec_text
    mov ebx, eax
    mov edi, 1
    call out_flush
    xor eax, eax
    test ebx, ebx
    jnz .ret
    mov eax, 2
.ret:
    pop rbx
    ret

; ch_cli(rdi = "question | option | ...") -> eax = exit status
ch_cli:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov qword [rel g_cpfx], 0
    call stage0
    test eax, eax
    jnz .ret
    call llm_open
    test eax, eax
    jnz .ret
    call llm_gpu
    mov rdi, rbx
    call str_len
    mov esi, eax
    mov rdi, rbx
    call ch_run
    mov edi, 1
    call out_flush
    call cuda_shutdown
    xor eax, eax
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret
