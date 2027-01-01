/*
 * test_clinical.c - Unit tests for the clinical engine bridge:
 * TSV parsing (pure, no GPU), the ICD-10-DA -> operations action mapping,
 * and engine location. The live GPU run is covered separately by
 * `make diag-smoke`.
 *
 * Build/run: see Makefile target `test`.
 */
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <poll.h>
#include <unistd.h>

#include "fd_clinical.h"
#include "fd_dentcpu.h"
#include "fd_types.h"

static int g_failures = 0;
#define CHECK(cond, name)                                              \
    do {                                                               \
        if (cond) {                                                    \
            printf("  ok   %s\n", name);                               \
        } else {                                                       \
            printf("  FAIL %s (%s:%d)\n", name, __FILE__, __LINE__);   \
            g_failures++;                                              \
        }                                                              \
    } while (0)

/* Realistic excerpt of dentasm stdout (truncated rows, same shape). */
static const char SAMPLE_TSV[] =
    "# dentasm DentNet-Micro-v1 | research prototype, not a medical device\n"
    "# WARNING: untrained pipeline-test weights - findings are meaningless\n"
    "# modality\tPanoramic_OPG\t0.964\n"
    "roi\tx\ty\tw\th\tquadrant\tfdi\tfdi_p\tcode\tfinding\tp\n"
    "1\t35\t0\t569\t579\t1\t64\t1.000\tK02.52\tDental caries on pit and "
    "fissure surface penetrating into dentin\t1.000\n"
    "2\t702\t0\t3\t576\t2\t64\t1.000\tK04.6\tPeriapical abscess with sinus"
    "\t0.87\n"
    "3\t271\t0\t96\t396\t4\t64\t1.000\tS02.5XXA\tFracture of tooth (traumatic)"
    "\t0.93\n";

static const char EMPTY_TSV[] =
    "# dentasm DentNet-Micro-v1\n"
    "# modality\tPeriapical\t0.91\n"
    "1\t35\t0\t569\t579\t1\t36\t0.910\t-\t-\t-\n";

static void test_parse_sample(void) {
    FdDiagnosis d;
    FdStatus st = fd_clinical_parse_tsv(SAMPLE_TSV, sizeof(SAMPLE_TSV) - 1, &d);
    CHECK(st == FD_OK, "parse: status OK");
    CHECK(d.untrained_weights, "parse: untrained-weights banner surfaced");
    CHECK(strcmp(d.modality, "Panoramic_OPG") == 0, "parse: modality name");
    CHECK(d.modality_p > 0.96 && d.modality_p < 0.965, "parse: modality conf");
    CHECK(d.n_findings == 3, "parse: 3 finding rows");
    if (d.n_findings == 3) {
        CHECK(d.findings[0].roi == 1 && d.findings[0].quadrant == 1 &&
              d.findings[0].fdi == 64, "parse: row 1 ints");
        CHECK(strcmp(d.findings[0].code, "K02.52") == 0, "parse: row 1 code");
        CHECK(strstr(d.findings[0].finding, "penetrating into dentin") != NULL,
              "parse: row 1 finding text");
        CHECK(d.findings[1].p > 0.86 && d.findings[1].p < 0.88,
              "parse: row 2 probability");
        CHECK(strcmp(d.findings[2].code, "S02.5XXA") == 0,
              "parse: row 3 long code kept");
        CHECK(d.findings[2].x == 271, "parse: row 3 x coord");
    }
    CHECK(d.engine_ok == false, "parse: pure fn never claims engine_ok");
}

static void test_parse_edge(void) {
    FdDiagnosis d;
    FdStatus st = fd_clinical_parse_tsv(EMPTY_TSV, sizeof(EMPTY_TSV) - 1, &d);
    CHECK(st == FD_OK && d.n_findings == 0, "parse: no-findings row -> 0");
    CHECK(strcmp(d.modality, "Periapical") == 0, "parse: modality without warn");
    CHECK(!d.untrained_weights, "parse: no false untrained flag");

    st = fd_clinical_parse_tsv("", 0, &d);
    CHECK(st == FD_OK && d.n_findings == 0, "parse: empty input");

    st = fd_clinical_parse_tsv("garbage\r\nroi\tx\r\n1\t2\r\n", 20, &d);
    CHECK(st == FD_OK, "parse: garbage does not fail hard");

    /* CRLF + truncated final row must not crash or overflow */
    const char crlf[] = "# modality\tBitewing\t0.5\r\n1\t1\t1\r\n";
    st = fd_clinical_parse_tsv(crlf, sizeof(crlf) - 1, &d);
    CHECK(st == FD_OK && d.n_findings == 0, "parse: short row skipped");
    CHECK(d.modality_p > 0.49 && d.modality_p < 0.51, "parse: CRLF modality");
}

static void test_mapping(void) {
    FdFinding f;
    FdSuggestion s;

    memset(&f, 0, sizeof(f));
    snprintf(f.code, sizeof(f.code), "K02.52");
    fd_clinical_suggest(&f, &s);
    CHECK(s.kind == SUGGEST_NONE && !s.cdt[0] && s.said > 2 * s.found,
          "map: no booking from K02.52, about which the model is mostly wrong");
    snprintf(f.code, sizeof(f.code), "K02.62");
    fd_clinical_suggest(&f, &s);
    CHECK(s.kind == SUGGEST_PROCEDURE && strcmp(s.cdt, "D2391") == 0 && !s.had,
          "map: K02.62 -> D2391 composite");

    memset(&f, 0, sizeof(f));
    snprintf(f.code, sizeof(f.code), "K01.1");
    fd_clinical_suggest(&f, &s);
    CHECK(s.kind == SUGGEST_PROCEDURE && strcmp(s.cdt, "D7210") == 0,
          "map: K01.1 -> D7210 surgical extraction");
    CHECK(fd_is_major_procedure(s.cdt),
          "map: D7210 is major -> pre-auth gate will fire");

    memset(&f, 0, sizeof(f));
    snprintf(f.code, sizeof(f.code), "K04.6");
    fd_clinical_suggest(&f, &s);
    CHECK(s.kind == SUGGEST_REFERRAL &&
          strcmp(s.specialty, "ENDODONTIST") == 0,
          "map: K04.6 -> ENDODONTIST referral");

    memset(&f, 0, sizeof(f));
    snprintf(f.code, sizeof(f.code), "S02.5XXA");
    fd_clinical_suggest(&f, &s);
    CHECK(s.kind == SUGGEST_REFERRAL, "map: S02.5XXA prefix -> referral");

    memset(&f, 0, sizeof(f));
    snprintf(f.code, sizeof(f.code), "K02.3");
    fd_clinical_suggest(&f, &s);
    CHECK(s.kind == SUGGEST_NONE, "map: K02.3 arrested -> monitor");

    memset(&f, 0, sizeof(f));
    snprintf(f.code, sizeof(f.code), "Z99.9");
    fd_clinical_suggest(&f, &s);
    CHECK(s.kind == SUGGEST_NONE && strstr(s.why, "unmapped") != NULL,
          "map: unknown code -> review");
}

static void test_engine_locate(void) {
    char path[512];
    FdStatus st = fd_clinical_find_engine(path, sizeof(path));
    if (st == FD_OK) {
        CHECK(strstr(path, "dentasm") || strcmp(path, FD_CLIN_CPU) == 0,
              "locate: GPU engine or the built-in one");
        printf("       engine: %s\n", path);
    } else {
        printf("  note  engine not found from cwd (%s) - skipped\n",
               fd_status_str(st));
    }
    (void)!system("mkdir -p build/run/plant/dentharness && cd build/run/plant && touch dentasm dentasm.exe && cp dentasm dentharness/dentnet_v1.dnet");
    if (chdir("build/run/plant") != 0) return;
    CHECK(fd_clinical_find_engine(path, sizeof(path)) != FD_OK || path[0] != '.', "locate: not one that lies in the working folder");
    if (chdir("../../..") != 0) exit(1);
}

static void test_knowledge(void) {
    void *know = NULL;
    FdStatus st = fd_clinical_know_open("knowledge/knowledge.db", &know);
    if (st != FD_OK) {
        printf("  note  knowledge index not built - skipped"
               " (run: make knowledge)\n");
        return;
    }
    FdKnowledgeRef kr;
    bool found = fd_clinical_know_lookup(know, "K04.6", &kr);
    CHECK(found, "know: K04.6 exact hit");
    CHECK(found && strlen(kr.title) > 0, "know: title present");
    CHECK(found && !kr.stub, "know: sourced AAE consensus not stub-flagged");
    CHECK(found && kr.n_sources > 0, "know: canonical sources counted");
    found = fd_clinical_know_lookup(know, "K02.512", &kr);
    CHECK(found, "know: prefix continuation K02.512 -> K02.51");
    found = fd_clinical_know_lookup(know, "ABC9.99", &kr);
    CHECK(!found, "know: unknown code misses");
    fd_clinical_know_close(know);
}

/* ---- built-in CPU engine ---- */
/* what dentasm on an NVIDIA GPU says about tests/docs/jaw.gray, an invented picture
 * (synthetic_radiograph() in dentharness/tools/selftest.py) */
#define REF_P 0.899
static const struct { const char *code; int fdi; double p; } REF[] = {
    { "K02.52", 25, 0.748 }, { "K02.52", 16, 0.835 }, { "K01.1", 25, 0.610 }, { "K04.5", 37, 0.843 } };
#define TMP_IMG "test_dentcpu.tmp"

static size_t dcm_el(unsigned char *p, unsigned g, unsigned e, const char *vr,
                     const void *v, size_t n) {
    p[0] = (unsigned char)g; p[1] = (unsigned char)(g >> 8);
    p[2] = (unsigned char)e; p[3] = (unsigned char)(e >> 8);
    memcpy(p + 4, vr, 2);
    size_t h = 8;
    memset(p + 6, 0, 6);
    if (strcmp(vr, "OW") == 0) h = 12;
    p[h == 12 ? 8 : 6] = (unsigned char)n;
    memcpy(p + h, v, n);
    return h + n;
}

/* 2x2 explicit-VR DICOM, MONOCHROME1, 12-bit, no window: min..max, inverted */
static size_t dcm_make(unsigned char *b, const char *ts) {
    static const unsigned char U1[2] = { 1, 0 }, U2[2] = { 2, 0 }, U16[2] = { 16, 0 },
        U12[2] = { 12, 0 }, U11[2] = { 11, 0 }, U0[2] = { 0, 0 },
        PIX[8] = { 0, 0xF0, 0xE8, 3, 0xD0, 7, 0xA0, 0xFF }; /* junk high bits */
    size_t n = 132;
    char t[32] = { 0 };
    memset(b, 0, 128);
    memcpy(b + 128, "DICM", 4);
    snprintf(t, sizeof(t), "%s", ts);
    n += dcm_el(b + n, 2, 0x10, "UI", t, (strlen(ts) + 1) / 2 * 2);
    n += dcm_el(b + n, 0x28, 2, "US", U1, 2);
    n += dcm_el(b + n, 0x28, 4, "CS", "MONOCHROME1 ", 12);
    n += dcm_el(b + n, 0x28, 0x10, "US", U2, 2);
    n += dcm_el(b + n, 0x28, 0x11, "US", U2, 2);
    n += dcm_el(b + n, 0x28, 0x100, "US", U16, 2);
    n += dcm_el(b + n, 0x28, 0x101, "US", U12, 2);
    n += dcm_el(b + n, 0x28, 0x102, "US", U11, 2);
    n += dcm_el(b + n, 0x28, 0x103, "US", U0, 2);
    n += dcm_el(b + n, 0x7FE0, 0x10, "OW", PIX, 8);
    return n;
}

static uint16_t *load_bytes(const unsigned char *b, size_t n, int *w, int *h) {
    FILE *f = fopen(TMP_IMG, "wb"), *null = fopen("/dev/null", "w");
    uint16_t *img = NULL;
    if (f && null) {
        fwrite(b, 1, n, f);
        fclose(f);
        *w = *h = 0;
        img = fd_dentcpu_load(TMP_IMG, w, h, null);
    }
    if (null) fclose(null);
    return img;
}

static void run_engine(const char *exe, FdDiagnosis *d) {
    FdClinicalEngine *e = fd_clinical_engine_new();
    memset(d, 0, sizeof(*d));
    if (e && fd_clinical_start(e, exe, TMP_IMG, 0, 0, NULL) == FD_OK)
        while (!fd_clinical_poll(e, d)) poll(NULL, 0, 20);
    fd_clinical_engine_free(e);
}

static void test_cpu_engine(void) {
    unsigned char b[512];
    int w, h;
    size_t n = dcm_make(b, "1.2.840.10008.1.2.1");
    uint16_t *img = load_bytes(b, n, &w, &h);
    /* stored 0, 1000, 2000, 4000 */
    CHECK(img && w == 2 && h == 2 && img[0] == 65535 && img[1] == 49151 &&
          img[2] == 32768 && img[3] == 0, "cpu: DICOM pixels decoded");
    free(img);
    bool safe = true;
    for (size_t cut = 0; cut < n; cut++) { /* every truncation is refused */
        img = load_bytes(b, cut, &w, &h);
        if (img) safe = false;
        free(img);
    }
    CHECK(safe, "cpu: truncated DICOM refused");
    uint32_t seed = 3;
    for (int i = 0; i < 300; i++) { /* sizes and lengths that are not true */
        unsigned char bad[512];
        memcpy(bad, b, n);
        for (int k = 0; k < 1 + i % 4; k++) {
            seed = seed * 1103515245u + 12345u;
            bad[132 + (seed >> 8) % (n - 132)] = (unsigned char)(i % 3 ? seed >> 24 : 255);
        }
        img = load_bytes(bad, n, &w, &h);
        if (img && (w < 1 || h < 1)) safe = false;
        if (img) { volatile uint16_t last = img[(size_t)w * (size_t)h - 1]; (void)last; }
        free(img);
    }
    CHECK(safe, "cpu: 300 damaged DICOM files");
    n = dcm_make(b, "1.2.840.10008.1.2.4.50");
    img = load_bytes(b, n, &w, &h);
    CHECK(img == NULL, "cpu: compressed DICOM refused");
    free(img);

    char path[512];
    if (access("dentharness/dentnet_v1.dnet", R_OK) != 0 ||
        fd_clinical_find_engine(path, sizeof(path)) != FD_OK) {
        printf("  note  model weights missing - run skipped\n");
        remove(TMP_IMG);
        return;
    }
    FdDiagnosis d, r;
    unsigned char jaw[64 * 64] = { 0 };
    for (int pass = 0; pass < 2; pass++) { /* first a pattern that is no X-ray at all */
        FILE *f = fopen(TMP_IMG, "wb");
        for (unsigned y = 0; f && y < 512; y++)
            for (unsigned x = 0; x < 512; x++) {
                const unsigned v = pass ? jaw[y / 8 * 64 + x / 8] * 257u : ((x * x * 3 + y * y * 5 + x * y) >> 3) & 0xFFFF;
                fputc((int)(v & 255), f);
                fputc((int)(v >> 8), f);
            }
        if (f) fclose(f);
        if (pass) break;
        run_engine(FD_CLIN_CPU, &d);
        CHECK(!d.engine_ok && d.unreadable && d.n_findings == 0, "cpu: what is no whole-jaw film is refused");
        f = fopen("tests/docs/jaw.gray", "rb");
        CHECK(f && fread(jaw, 1, sizeof(jaw), f) == sizeof(jaw), "the test picture is there");
        if (f) fclose(f);
    }
    run_engine(FD_CLIN_CPU, &d);
    printf("       %s p=%.3f, %d findings, %s\n", d.modality, d.modality_p,
           d.n_findings, d.error);
    CHECK(d.engine_ok && d.cpu, "cpu: runs without a GPU");
    bool same = strcmp(d.modality, "Panoramic_OPG") == 0 && d.modality_p > REF_P - 0.003 &&
                d.modality_p < REF_P + 0.003 && d.n_findings == 4 && !d.untrained_weights;
    for (int i = 0; same && i < 4; i++) {
        const FdFinding *g = &d.findings[i];
        printf("       %s FDI %d p=%.3f\n", g->code, g->fdi, g->p);
        same = strcmp(g->code, REF[i].code) == 0 && g->fdi == REF[i].fdi && g->p > REF[i].p - 0.005 && g->p < REF[i].p + 0.005;
    }
    CHECK(same, "cpu: agrees with the GPU engine");
    run_engine("/nonexistent/dentasm", &r);
    CHECK(r.engine_ok && r.cpu && r.n_findings == d.n_findings,
          "cpu: takes over when the GPU engine cannot run");
    remove(TMP_IMG);
}

int test_clinical(void);
int test_clinical(void) {
    printf("== test_clinical ==\n");
    test_parse_sample();
    test_parse_edge();
    test_mapping();
    test_engine_locate();
    test_cpu_engine();
    test_knowledge();
    if (g_failures == 0) {
        printf("== ALL PASS ==\n");
        return 0;
    }
    printf("== %d FAILURES ==\n", g_failures);
    return 1;
}