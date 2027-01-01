/* Runs without a person: --bench, --diag, --smoke.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* Idle time before the screen locks: 1 to 60 minutes, 2 unless changed. */
static int64_t lock_setting(void) {
    char v[24];
    const int m = fd_setting_get(g_data.store, "lock_min", v, sizeof(v)) ? atoi(v) : 2;
    return (m < 1 ? 1 : m > 60 ? 60 : m) * 60000LL;
}

/* ------------------------------ bench mode ------------------------------ */
/* Empirical proof of the input->frame budget: drives the REAL dispatch
 * (tui_feed_bytes), layout, cell-diff renderer and flush with a
 * deterministic mix of synthetic key events, then reports per-phase
 * latency percentiles and the memory footprint. Frames sink to /dev/null
 * so the full encode+write path is timed without polluting the report. */
static LatStats g_lat;

static int run_bench(int iters) {
    FdStore *store = g_data.store;

    int sink = open("/dev/null", O_WRONLY);
    const bool sunk = (sink >= 0);
    if (sunk) g_out_fd = sink;

    /* Seed a realistic clinic day (in-memory store). */
    fd_utc_t now = (fd_utc_t)time(NULL);
    fd_utc_t base = now - 3600;
    for (int i = 0; i < 4; i++) {
        Patient p;
        memset(&p, 0, sizeof(p));
        p.patient_id = (fd_id_t)(1001 + i);
        snprintf(p.name, sizeof(p.name), "Bench, Patient %d", i);
        snprintf(p.phone, sizeof(p.phone), "+15550100%02d", i);
        (void)fd_patient_upsert(store, &p);
    }
    static const char *codes[] = { "D1206", "D2740", "D6050",
                                   "D0140", "D4341", "D7140" };
    for (int i = 0; i < 12; i++) {
        Appointment a;
        memset(&a, 0, sizeof(a));
        a.patient_id   = (fd_id_t)(1001 + (i % 4));
        a.operatory_id = (uint32_t)(1 + (i % 4));
        a.provider_id  = (uint32_t)(7 + (i % 4));
        a.start_utc    = base + (fd_utc_t)(i * 1800);
        a.end_utc      = a.start_utc + 1800;
        a.est_patient_cents = 15000;
        snprintf(a.procedure_code, sizeof(a.procedure_code), "%s", codes[i % 6]);
        fd_id_t id = 0;
        (void)fd_schedule_book(store, &a, &id);
    }
    tui_refresh(&g_app);

    /* Deterministic event mix: navigation, view switches (SS3 + CSI),
     * visit-advance store transactions, typing in the day's filter and in the
     * patient search (which asks the database at every letter). */
    static const char *seq[] = {
        "\033[B",   /* down arrow                 */
        "\033[A",   /* up arrow                   */
        "\r",       /* advance visit (txn + audit) */
        "\033OQ",   /* F2 via SS3                 */
        "\033OP",   /* F1 via SS3                 */
        "\033[15~", /* F5 via CSI tilde           */
        "\033[11~", /* F1 via CSI tilde           */
        "/",        /* filter the day             */
        "D",        /* type filter                */
        "7",        /* type filter                */
        "\033",     /* close it                   */
        "\x0b",     /* find a patient             */
        "3",        /* type, one database read    */
        "\033",     /* clear the text             */
        "\033",     /* close it                   */
        "\r",       /* advance visit again        */
        "\033[B",
        "\033[A",
    };
    static const bool nav_flag[] = { /* pure-UI events: no store writes,
                                        no full view repaint */
        true, true, false, false, false, false, false, false, true, true,
        false, false, false, false, false, false, true, true,
    };
    const size_t nseq = sizeof(seq) / sizeof(seq[0]);

    LatStats feed = {0}, frame = {0}, total = {0}, nav = {0};
    for (int i = 0; i < iters; i++) {
        size_t k = (size_t)i % nseq;
        const char *ev = seq[k];
        int64_t t0 = monotonic_ns();
        tui_feed_bytes(&g_app, ev, (ssize_t)strlen(ev));
        int64_t t1 = monotonic_ns();
        if (g_app.dirty) paint(&g_app);
        int64_t t2 = monotonic_ns();
        lat_record(&feed, t1 - t0);
        lat_record(&frame, t2 - t1);
        lat_record(&total, t2 - t0);
        if (nav_flag[k]) lat_record(&nav, t2 - t0);
    }

    const int64_t budget_ns = 100000; /* 0.1 ms interactive budget */
    int64_t nav_p99 = lat_pct(&nav, 99);
    const bool pass = (nav_p99 <= budget_ns);

    printf("== fd_tui latency bench ==\n");
    printf("events   : %d over a cycle of %zu synthetic key events\n", iters, nseq);
    printf("frame    : %ux%u cells, sink=%s (full encode+write timed)\n",
           (unsigned)g_app.renderer.rows, (unsigned)g_app.renderer.cols, sunk ? "/dev/null" : "stdout");
    printf("phase                min       avg       p50       p95       p99       max\n");
    lat_report(stdout, "key feed", &feed);
    lat_report(stdout, "layout+draw+flush", &frame);
    lat_report(stdout, "input->frame", &total);
    lat_report(stdout, "nav-only in->frame", &nav);
    printf("0.1 ms interactive budget (nav p99): %s  [p99=%.1fus, headroom %.1fx]\n",
           pass ? "PASS" : "FAIL", (double)nav_p99 * 1e-3,
           nav_p99 > 0 ? (double)budget_ns / (double)nav_p99 : 0.0);
    mem_report(stdout);

    free(feed.s);
    free(frame.s);
    free(total.s);
    free(nav.s);
    if (sunk) close(sink);
    renderer_free(&g_app.renderer);
    fd_store_close(store);
    return pass ? 0 : 3;
}

/* Headless diagnosis run: --diag IMAGE prints the engine result and
 * the mapped operations actions, then exits (0 = engine OK). Used by
 * `make diag-smoke`; no store, no terminal required. */
static int run_diag_headless(const char *image) {
    char exe[512];
    if (fd_clinical_find_engine(exe, sizeof(exe)) != FD_OK) {
        fprintf(stderr, "[diag] no engine: dentnet_v1.dnet is missing\n");
        return 2;
    }
    FdClinicalEngine *e = fd_clinical_engine_new();
    if (!e) {
        fprintf(stderr, "[diag] OOM\n");
        return 1;
    }
    FdStatus st = fd_clinical_start(e, exe, image, 0, 0, NULL);
    if (st != FD_OK) {
        fprintf(stderr, "[diag] start failed: %s\n", fd_status_str(st));
        fd_clinical_engine_free(e);
        return 1;
    }
    FdDiagnosis d;
    int spins = 0;
    while (!fd_clinical_poll(e, &d) && spins < 2400) { /* up to 240 s */
        struct timespec ts = { 0, 100000000 };
        nanosleep(&ts, NULL);
        spins++;
    }
    if (!d.engine_ok) {
        fprintf(stderr, "[diag] engine failure: %s (exit %d)\n", d.error, d.exit_status);
        fd_clinical_engine_free(e);
        return 1;
    }
    printf("[diag] engine: %s\n[diag] image:  %s\n", d.cpu ? FD_CLIN_CPU : exe, image);
    if (d.untrained_weights) {
        printf("[diag] WARNING: untrained pipeline-test weights - findings are meaningless\n");
    }
    printf("[diag] modality: %s p=%.3f | findings: %d\n", d.modality, d.modality_p, d.n_findings);
    int shown = 0;
    void *know = NULL;
    (void)fd_clinical_know_open("knowledge/knowledge.db", &know);
    for (int i = 0; i < d.n_findings && shown < 12; i++) {
        FdSuggestion s;
        fd_clinical_suggest(&d.findings[i], &s);
        if (s.kind == SUGGEST_NONE) {
            FdKnowledgeRef kr;
            printf("[diag]   %s FDI %d p=%.2f -> review | %s\n", d.findings[i].code, d.findings[i].fdi, d.findings[i].p, s.why);
            if (know != NULL && fd_clinical_know_lookup(know, d.findings[i].code, &kr))
                printf("             ref: %s (%s)%s\n", kr.title, kr.specialty, kr.stub ? " [STUB]" : "");
            shown++;
            continue;
        }
        printf("[diag]   %s FDI %d p=%.2f -> %s %s%s%s\n", d.findings[i].code, d.findings[i].fdi,
               d.findings[i].p, s.kind == SUGGEST_PROCEDURE ? "PROCEDURE" : "REFERRAL",
               s.cdt, s.specialty[0] != '\0' ? s.specialty : "", s.why[0] != '\0' ? " | " : "");
        if (s.why[0] != '\0') printf("             %s\n", s.why);
        shown++;
    }
    fd_clinical_know_close(know);
    fd_clinical_engine_free(e);
    printf("[diag] OK\n");
    return 0;
}

static int usage(void) {
    fprintf(stderr,
        "fd_tui [--db FILE] [--view 1-11]   the front desk (FILE: frontdesk.db)\n"
        "fd_tui [--db FILE] --backup COPY   save a copy, also while in use\n"
        "fd_tui [--db FILE] --restore COPY  put a copy back; the present file is\n"
        "                                   kept beside it\n"
        "      a COPY that ends in .fdz is packed: very small, and encrypted with a key of\n"
        "      its own, which is made and shown, or taken from FD_PACK_KEY\n"
        "fd_tui --host [--help]             only serve this computer's models to the\n"
        "                                   others, without a screen (fd_host)\n"
        "fd_tui --smoke | --bench [N] | --diag IMAGE   checks for technicians\n");
    return 2;
}
