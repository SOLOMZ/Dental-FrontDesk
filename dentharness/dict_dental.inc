; dict_dental.inc - fixed-stride .rodata dictionaries for FSM state 4 (no free text is generated).
; Pathology codes are ICD-10-CM (FY2027), each confirmed valid/billable against the CMS code set.
; Row order = output index of the DentNet-Fine pathology head; tools/train_export_dnet.py parses this file.

%define PATHO_STRIDE 96                 ; 12-byte code + 84-byte description, NUL padded
%macro PATHO 2
  %%c: db %1
  times 12-($-%%c) db 0
  %%t: db %2
  times 84-($-%%t) db 0
%endmacro

SEC_RODATA
align 16
modality_names:                         ; 16-byte stride, index = DentNet-Coarse modality class
  db "Invalid", 0, 0,0,0,0,0,0,0,0
  db "Periapical", 0, 0,0,0,0,0
  db "Bitewing", 0, 0,0,0,0,0,0,0
  db "Panoramic_OPG", 0, 0,0

fdi_lut:                                ; FDI tooth codes, index = DentNet-Fine FDI class
  db 11,12,13,14,15,16,17,18, 21,22,23,24,25,26,27,28
  db 31,32,33,34,35,36,37,38, 41,42,43,44,45,46,47,48
  db 51,52,53,54,55, 61,62,63,64,65, 71,72,73,74,75, 81,82,83,84,85

align 16
path_lut:
  PATHO "K02.51",   "Dental caries on pit and fissure surface limited to enamel"
  PATHO "K02.52",   "Dental caries on pit and fissure surface penetrating into dentin"
  PATHO "K02.53",   "Dental caries on pit and fissure surface penetrating into pulp"
  PATHO "K02.61",   "Dental caries on smooth surface limited to enamel"
  PATHO "K02.62",   "Dental caries on smooth surface penetrating into dentin"
  PATHO "K02.63",   "Dental caries on smooth surface penetrating into pulp"
  PATHO "K02.7",    "Dental root caries"
  PATHO "K02.3",    "Arrested dental caries"
  PATHO "K03.0",    "Excessive attrition of teeth"
  PATHO "K03.3",    "Pathological resorption of teeth"
  PATHO "K03.4",    "Hypercementosis"
  PATHO "K03.5",    "Ankylosis of teeth"
  PATHO "K03.81",   "Cracked tooth"
  PATHO "K04.1",    "Necrosis of pulp"
  PATHO "K04.2",    "Pulp degeneration"
  PATHO "K04.3",    "Abnormal hard tissue formation in pulp"
  PATHO "K04.4",    "Acute apical periodontitis of pulpal origin"
  PATHO "K04.5",    "Chronic apical periodontitis"
  PATHO "K04.6",    "Periapical abscess with sinus"
  PATHO "K04.7",    "Periapical abscess without sinus"
  PATHO "K04.8",    "Radicular cyst"
  PATHO "K05.30",   "Chronic periodontitis, unspecified"
  PATHO "K08.3",    "Retained dental root"
  PATHO "K01.0",    "Embedded teeth"
  PATHO "K01.1",    "Impacted teeth"
  PATHO "K00.1",    "Supernumerary teeth"
  PATHO "K00.2",    "Abnormalities of size and form of teeth"
  PATHO "K09.0",    "Developmental odontogenic cysts"
  PATHO "M27.40",   "Unspecified cyst of jaw"
  PATHO "M27.52",   "Endodontic overfill"
  PATHO "M27.53",   "Endodontic underfill"
  PATHO "S02.5XXA", "Fracture of tooth (traumatic), initial encounter for closed fracture"
path_lut_end:
  times -((path_lut_end - path_lut) != 32 * PATHO_STRIDE) db 0   ; assembly error unless exactly 32 rows
