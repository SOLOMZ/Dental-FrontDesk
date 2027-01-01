/* fd_clinical.h - clinical engine bridge for the unified front-desk client.
 *
 * The FrontDesk client owns clinic operations (scheduling, insurance,
 * referrals). The dentasm harness (dentharness/) owns
 * clinical AI: radiograph diagnosis on an NVIDIA GPU; fd_dentcpu.c does the
 * same on any CPU. This module is the seam: it runs either as a child process,
 * streams its TSV findings back through a non-blocking pipe, parses them
 * into structured findings, and maps each finding to an operations action
 * (CDT procedure draft, specialist referral, or monitor-only).
 *
 * Design rules (same discipline as fd_server):
 *   - child stderr/stdin go to /dev/null (never pollute the TUI screen)
 *   - stdout is a non-blocking pipe drained by the TUI poll loop
 *   - hard deadline: the engine is killed if it exceeds FD_CLIN_TIMEOUT_S
 *   - TSV parsing is a pure function, unit-tested without a GPU
 *   - the engine banner "# WARNING: untrained" is surfaced, never hidden
 */
#ifndef FD_CLINICAL_H
#define FD_CLINICAL_H

#include <stdbool.h>
#include <stddef.h>

#include "fd_net.h" /* fd_exe_dir */
#include "fd_types.h"

#define FD_CLIN_MAX_FINDINGS 256
#define FD_CLIN_CODE_MAX     16   /* ICD-10-DA / SNODENT / CDT-style code  */
#define FD_CLIN_TEXT_MAX     128  /* dictionary finding text               */
#define FD_CLIN_TIMEOUT_S    120  /* engine kill deadline                  */
#define FD_CLIN_CPU         "cpu" /* engine "path" of the built-in one  */
#define FD_CLIN_TSV_CAP      (2u * 1024u * 1024u)

typedef enum {
    SUGGEST_NONE = 0,    /* no action suggested - clinician review only   */
    SUGGEST_PROCEDURE,   /* draft a CDT procedure appointment             */
    SUGGEST_REFERRAL     /* refer to a specialist                         */
} FdSuggestKind;

typedef struct {
    int  roi, x, y, w, h;  /* ROI box in source pixels (-1 = unknown)    */
    int  quadrant;         /* FDI quadrant 1-4                           */
    int  fdi;              /* FDI tooth code from the classifier head    */
    char code[FD_CLIN_CODE_MAX];    /* e.g. "K02.52"                     */
    char finding[FD_CLIN_TEXT_MAX]; /* verified dictionary text          */
    double p;              /* pathology sigmoid probability              */
} FdFinding;

typedef struct {
    bool engine_ok;        /* child ran and exited 0                     */
    bool cpu;              /* produced by the built-in CPU engine        */
    bool unreadable;       /* engine exit 1: UNREADABLE_RADIOGRAPH       */
    bool untrained_weights;/* '# WARNING: untrained' banner seen         */
    char modality[32];     /* e.g. "Panoramic_OPG"                       */
    double modality_p;
    int  n_findings;       /* capped at FD_CLIN_MAX_FINDINGS             */
    FdFinding findings[FD_CLIN_MAX_FINDINGS];
    char error[96];        /* spawn/timeout/parse failure detail         */
    int  exit_status;
} FdDiagnosis;

typedef struct {
    FdSuggestKind kind;
    char cdt[16];          /* SUGGEST_PROCEDURE: CDT-style code          */
    char specialty[32];    /* SUGGEST_REFERRAL: specialist target        */
    char why[96];          /* one-line rationale for the front desk      */
    int found, had, said;  /* in the test films: found of had, and it said so that often; 0: not tested */
} FdSuggestion;

/* ---- pure functions (unit-testable without a GPU) ---- */

/* Parse dentasm TSV (stdout of a run) into *out. Never fails hard: unknown
 * lines are skipped; returns FD_OK with n_findings == 0 for "no findings". */
FdStatus fd_clinical_parse_tsv(const char *text, size_t len, FdDiagnosis *out);

/* Curated ICD-10-DA/SNODENT -> operations action mapping. Demo-grade and
 * clearly labelled: findings always need clinician review (engine banner).
 * What the model gets wrong more often than right comes back as SUGGEST_NONE. */
void fd_clinical_suggest(const FdFinding *f, FdSuggestion *out);

/* ---- engine process management (POSIX fork/exec/pipes) ---- */

typedef struct FdClinicalEngine FdClinicalEngine;

FdClinicalEngine *fd_clinical_engine_new(void);
void fd_clinical_engine_free(FdClinicalEngine *e);

/* The GPU engine (dentasm) if it is installed, else FD_CLIN_CPU: the built-in
 * engine, which needs no GPU. FD_ENGINE=cpu forces the latter. NOT_FOUND only
 * when the model weights are missing too. A GPU engine that turns out not to
 * work here is replaced by the CPU one during the run. */
FdStatus fd_clinical_find_engine(char *out, size_t cap);

/* Spawn the engine on `image` (DICOM, or 16-bit raw with w/h; w==h==0 infers
 * square dimensions from the raw file size). `weights` may be NULL (the
 * engine then resolves dentnet_v1.dnet beside itself). FD_OK = spawned. */
FdStatus fd_clinical_start(FdClinicalEngine *e, const char *exe,
                           const char *image, int w, int h,
                           const char *weights);

/* Drain the pipe non-blockingly. Returns true once the child has exited
 * (result written to *out, including exit_status). Call every UI tick. */
bool fd_clinical_poll(FdClinicalEngine *e, FdDiagnosis *out);

/* True while a child is running. */
bool fd_clinical_busy(const FdClinicalEngine *e);

/* ---- DentBank knowledge references (SQLite index) ---------------------- */

typedef struct {
    bool stub;        /* topic is a quarantined/incomplete stub */
    int  n_sources;   /* canonical sources cited by the topic */
    char title[160];
    char specialty[96];
} FdKnowledgeRef;

/* Open the knowledge index built by tools/build_knowledge_index.py.
 * FD_ERR_NOT_FOUND when the db file is absent (callers degrade gracefully). */
FdStatus fd_clinical_know_open(const char *db_path, void **out_handle);
void fd_clinical_know_close(void *handle);

/* Look up an ICD-10 code: exact match first, then prefix against indexed
 * codes (S02.5XXA -> S02.5). Prefers exact > non-stub > most-sourced.
 * Returns true when a reference was found. */
bool fd_clinical_know_lookup(const void *handle, const char *code,
                             FdKnowledgeRef *out);

#endif /* FD_CLINICAL_H */