---
id: virtual_surgical_planning_vsp_in_orthognathic_surgery
title: 'Virtual Surgical Planning (VSP) in Orthognathic Surgery: Digital Workflows,
  CAD/CAM Splints, and PSI'
specialty: Oral and Maxillofacial Surgery
subspecialty: Orthognathic And Craniofacial Surgery
icd10_codes:
- M26.0
- M26.1
- Z48.0
cdt_codes:
- D7999
mesh_terms:
- Orthognathic Surgery
- Computer-Aided Design
- Imaging, Three-Dimensional
- Surgical Navigation Systems
keywords:
- virtual surgical planning
- VSP
- CAD/CAM splints
- patient-specific implants
- PSI
- CBCT segmentation
- orthognathic workflow
sources: ''
evidence_basis: Guidelines/consensus statements and standard specialty textbooks cited
  below
review_status: ai_drafted_unverified_pending_source_review
last_updated: '2026-10-22'
canonical_sources: []
status: under_review
evidence_level: Unassessed; source strength and claim support require review
clinical_safety_level: Unassessed (not for clinical use)
last_reviewed: null
---
# Virtual Surgical Planning (VSP) in Orthognathic Surgery: Digital Workflows, CAD/CAM Splints, and PSI

> **Review status: UNVERIFIED.** This legacy article has not completed a claim-by-claim source audit or qualified clinician review. Do not use it for patient-specific decisions; verify all claims against current authoritative guidance.

## 1. Digital Workflows in Modern Orthognathic Surgery

Traditional orthognathic surgical planning relying on manual cephalometric tracing, facebow transfer, and stone model surgery mounted on semi-adjustable articulators has been largely replaced by **Virtual Surgical Planning (VSP)**:
1. **Volumetric Data Acquisition**: High-resolution cone beam computed tomography (CBCT) scan of the craniofacial skeleton with the patient in centric relation (CR) and relaxed soft tissue posture.
2. **Digital Dental Surface Acquisition**: High-resolution optical intraoral surface scans (STL/PLY format) capturing precise occlusal morphology without metal streak artifacts.
3. **Data Fusion & Segmentation**: Fusion of the optical dental scan with the CBCT skeleton, followed by 3D virtual segmentation of the osteotomy segments (Maxilla, Mandibular distal segment, Condylar proximal segments, Chin).

---

## 2. Computer-Aided Simulation & Planning Steps

```
    VSP DIGITAL SEQUENCE:
    [ CBCT Data + Intraoral STL Scans ] ---> [ Digital Composite Skull ]
                                                    |
                                                    v
    [ Virtual Osteotomies (Le Fort I, BSSO, Genio) ]
                                                    |
                                                    v
    [ Spatial Repositioning: Pitch, Roll, Yaw, Midline, Overjet ]
                                                    |
                                                    v
    [ 3D CAD/CAM Fabrication: Intermediate & Final Splints + PSI Guides ]
```

### Critical Vector Corrections:
- **Pitch**: Sagittal tipping up or down (corrects occlusal plane angle).
- **Roll**: Transverse tilting (corrects frontal occlusal cant and smile asymmetry).
- **Yaw**: Axial rotation left or right (aligns dental midlines with facial skeletal midline).

---

## 3. CAD/CAM Splints vs. Patient-Specific Implants (PSI)

| Planning Modality | Mechanism of Transfer to Operating Room | Clinical Advantages | Limitations |
| :--- | :--- | :--- | :--- |
| **3D-Printed Acrylic Splints** | Intermediate splint positions maxilla relative to unoperated mandible; final splint locks completed occlusion. | Universal applicability; cost-effective; allows minor manual intraoperative adjustments. | Relies on condylar seating accuracy; soft tissue compression during splint seating. |
| **Patient-Specific Guides & Implants (PSGs / PSIs)** | 3D-printed titanium cutting guides seat on bone; pre-drilled screw holes precisely dictate 3D plate placement. | **Splintless surgery**; bypasses condylar sag errors; reduces operative time by 30–50%. | Higher cost; unforgiving of inaccurate pre-surgical digital planning or segment instability. |

---

## 4. Verification & Postoperative Accuracy

Postoperative CBCT scans registered to the preoperative VSP demonstrate that modern computer-guided orthognathic surgery achieves translational accuracy within **<1.0 mm** and rotational accuracy within **<1.5 degrees**, dramatically minimizing revision rates.
