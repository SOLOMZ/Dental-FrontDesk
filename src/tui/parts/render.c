/* From cells to the terminal: text in both directions, only what has changed is sent. And tui_refresh,
 * which reads the records of the screen again.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ----------------------------- renderer ------------------------------- */
static bool renderer_alloc(TuiRenderer *r, int rows, int cols) {
    size_t cells = (size_t)rows * (size_t)cols;
    r->rows = rows;
    r->cols = cols;
    r->front = (TuiCell *)calloc(cells, sizeof(TuiCell));
    r->back = (TuiCell *)calloc(cells, sizeof(TuiCell));
    r->full_redraw = true;
    return r->front && r->back;
}

static void renderer_free(TuiRenderer *r) {
    free(r->front);
    free(r->back);
    memset(r, 0, sizeof(*r));
}

static TuiCell cell_of(uint32_t cp, uint32_t fg, uint32_t bg, unsigned attrs) {
    return (TuiCell){ cp & 0xFFFFFFu, attrs & 0xFFu, fg, bg };
}

/* A place of the next frame, which must be on the screen. */
static TuiCell *cell_at(const TuiRenderer *r, int row, int col) { return &r->back[row * r->cols + col]; }

/* Draw a string into the back buffer at (row, col). Text that does not fit ends
 * in "…", so that a cut name or number never passes for the whole one. */
static void draw_raw(TuiRenderer *r, int row, int col, const char *s, uint32_t fg,
                     uint32_t bg, unsigned attrs, int max_w) {
    uint32_t cp[FD_CELLS];
    if (row < 0 || row >= r->rows || col < 0 || col >= r->cols || max_w <= 0) return;
    const int room = r->cols - col;
    const size_t n = fd_cells(s, cp, (size_t)(max_w < room ? max_w : room), fd_arabic && !g_ltr);
    TuiCell *c = cell_at(r, row, col);
    for (size_t i = 0; i < n; i++) c[i] = cell_of(cp[i], fg, bg, attrs);
}

/* The same for the program's own words, in the language chosen; what a person
 * typed goes through draw_raw. Column headings and labels need no T() so. */
static void draw_text(TuiRenderer *r, int row, int col, const char *s, uint32_t fg,
                      uint32_t bg, unsigned attrs, int max_w) {
    draw_raw(r, row, col, T(s), fg, bg, attrs, max_w);
}

/* Turns a part of the screen over, so that the turn at the end undoes it. */
static void unturn(TuiRenderer *r, int x0, int w, int y0, int h) {
    if (!fd_arabic || x0 >= r->cols) return;
    if (w > r->cols - x0) w = r->cols - x0;
    for (int y = y0; y < y0 + h && y < r->rows; y++) {
        TuiCell *a = cell_at(r, y, x0), *b = a + w - 1;
        for (; a < b; a++, b--) {
            const TuiCell t = *a;
            *a = *b;
            *b = t;
        }
    }
}

static void draw_fill(TuiRenderer *r, int row, int col, int w, int h, uint32_t bg) {
    const TuiCell blank = cell_of(' ', FG_DEFAULT, bg, 0);
    if (row < 0 || col < 0) return;
    for (int y = row; y < r->rows && y < row + h; y++)
        for (int x = col; x < r->cols && x < col + w; x++) *cell_at(r, y, x) = blank;
}

/* The nearest of the 256 xterm colours, for terminals that know no others (the
 * macOS one; FD_COLORS=256 asks for it anywhere). */
static bool g_colors_256;
static unsigned to_256(uint32_t rgb) {
    static const int L[] = { 0, 95, 135, 175, 215, 255 };
    const int v[3] = { (int)(rgb >> 16 & 255), (int)(rgb >> 8 & 255), (int)(rgb & 255) };
    int q[3], cube = 0, grey = 0;
    const int g = (v[0] + v[1] + v[2]) / 3 > 238 ? 23
                  : (v[0] + v[1] + v[2]) / 3 < 13 ? 0 : ((v[0] + v[1] + v[2]) / 3 - 3) / 10;
    for (int i = 0; i < 3; i++) {
        q[i] = v[i] < 48 ? 0 : v[i] < 115 ? 1 : (v[i] - 35) / 40;
        cube += (v[i] - L[q[i]]) * (v[i] - L[q[i]]);
        grey += (v[i] - 8 - 10 * g) * (v[i] - 8 - 10 * g);
    }
    return (unsigned)(grey < cube ? 232 + g : 16 + 36 * q[0] + 6 * q[1] + q[2]);
}

/* snprintf would take most of the time of a frame here. */
static uint8_t *put_str(uint8_t *o, const char *s) {
    while (*s) *o++ = (uint8_t)*s++;
    return o;
}

static uint8_t *put_num(uint8_t *o, unsigned v) {
    uint8_t d[10];
    int n = 0;
    do d[n++] = (uint8_t)('0' + v % 10); while ((v /= 10) != 0);
    while (n) *o++ = d[--n];
    return o;
}

static uint8_t *put_color(uint8_t *o, const char *lead, uint32_t rgb) {
    o = put_str(o, lead);
    if (g_colors_256) {
        o = put_num(put_str(o, "5;"), to_256(rgb));
    } else {
        o = put_num(put_str(o, "2;"), rgb >> 16 & 255u);
        o = put_num(put_str(o, ";"), rgb >> 8 & 255u);
        o = put_num(put_str(o, ";"), rgb & 255u);
    }
    return put_str(o, "m");
}

/* The frame as the terminal is to get it: an Arabic one turned over, and lines
 * for a terminal that orders such text itself in the order it undoes. */
static void turn_rows(TuiRenderer *r) {
    unturn(r, 0, r->cols, 0, r->rows);
    if (!g_term_bidi || r->cols > FD_CELLS) return;
    uint32_t cp[FD_CELLS];
    uint16_t to[FD_CELLS];
    TuiCell was[FD_CELLS];
    for (int y = 0; y < r->rows; y++) {
        TuiCell *row = cell_at(r, y, 0);
        for (int x = 0; x < r->cols; x++) cp[x] = row[x].codepoint;
        fd_unbidi(cp, to, (size_t)r->cols);
        memcpy(was, row, (size_t)r->cols * sizeof(*row));
        for (int x = 0; x < r->cols; x++) row[x] = was[to[x]];
    }
}

/* And the two halves of a character side by side, left one first. What has lost its
 * other half to a frame or the edge of the screen is left blank. */
static void order_rows(TuiRenderer *r) {
    turn_rows(r);
    for (int y = 0; y < r->rows; y++) {
        TuiCell *c = cell_at(r, y, 0), *const end = c + r->cols;
        for (; c < end; c++) {
            const bool half = c->codepoint == FD_HALF;
            if (!half && fd_width(c->codepoint) != 2) continue;
            TuiCell *const next = c + 1 < end ? c + 1 : NULL;
            if (!half && next && next->codepoint == FD_HALF) c++;
            else if (half && next && fd_width(next->codepoint) == 2) {
                const TuiCell t = *c;
                *c = *next;
                *next = t;
                c++;
            } else c->codepoint = ' ';
        }
    }
}

/* Terminals do not agree how wide these are: the next one is sent to its place. */
static bool unsure(uint32_t c) {
    return c >= 0x900u && !(c >= 0x2000u && c < 0x2300u) && !(c >= 0x2500u && c < 0x2600u) && !(c >= 0xFB50u && c < 0xFF00u);
}

/* All of it: a Linux pty takes a large frame in pieces. */
static bool put_out(const uint8_t *p, const uint8_t *end) {
    while (p < end) {
        const ssize_t n = write(g_out_fd, p, (size_t)(end - p));
        if (n > 0) p += n;
        else if (n < 0 && errno == EAGAIN) {
            struct pollfd pw = { g_out_fd, POLLOUT, 0 };
            if (poll(&pw, 1, 1000) <= 0) return false;
        } else if (n == 0 || errno != EINTR) return false;
    }
    return true;
}

/* Sends what differs between the two frames, between the marks of one update.
 * After a failure the front stays as it was and the next flush repaints everything. */
static bool renderer_flush(TuiRenderer *r) {
    /* one changed cell needs 66 bytes at most: move 12, bold and dim 12, two colours 38, a character 4 */
    static uint8_t out[1 << 16];
    const size_t line = (size_t)r->cols * sizeof(TuiCell);
    order_rows(r);
    uint8_t *o = put_str(out, "\x1b[?2026h"); /* begin synchronized update */
    if (r->full_redraw) o = put_str(o, "\x1b[2J");
    uint32_t cur_fg = 0xDEADBEEFu, cur_bg = 0xDEADBEEFu;
    unsigned cur_attrs = 0xFFFF;
    int cur_row = -1, cur_col = -1;
    bool arabic = false;

    for (int y = 0; y < r->rows; y++) {
        const TuiCell *const now = cell_at(r, y, 0), *const was = &r->front[y * r->cols];
        if (!r->full_redraw && memcmp(now, was, line) == 0) continue;
        for (int x = 0; x < r->cols; x++) {
            const TuiCell *const b = now + x;
            /* the terminal's cursor does not move then, so cur_col must not */
            if (!r->full_redraw && memcmp(b, was + x, sizeof(*b)) == 0) continue;
            if (b->codepoint == FD_HALF) continue; /* comes with the one before */
            if (o > out + sizeof(out) - 100) {
                if (!put_out(out, o)) { r->full_redraw = true; return false; }
                o = out;
            }
            if (y != cur_row || x != cur_col) {
                o = put_num(put_str(o, "\x1b["), (unsigned)y + 1u);
                o = put_str(put_num(put_str(o, ";"), (unsigned)x + 1u), "H");
                cur_row = y;
                cur_col = x;
            }
            if (b->attrs != cur_attrs) {
                o = put_str(o, "\x1b[0m");
                if (b->attrs & ATTR_BOLD) o = put_str(o, "\x1b[1m");
                if (b->attrs & ATTR_DIM) o = put_str(o, "\x1b[2m");
                cur_attrs = b->attrs;
                cur_fg = cur_bg = 0xDEADBEEFu;
            }
            if (b->fg_rgb != cur_fg && b->codepoint != ' ')
                o = put_color(o, "\x1b[38;", cur_fg = b->fg_rgb);
            if (b->bg_rgb != cur_bg) o = put_color(o, "\x1b[48;", cur_bg = b->bg_rgb);
            o += fd_utf8_put(b->codepoint, (char *)o);
            arabic |= b->codepoint >= 0xFB50u && b->codepoint <= 0xFEFCu;
            cur_col = unsure(b->codepoint) ? -1 : cur_col + 1;
        }
    }
    if (!put_out(out, put_str(o, "\x1b[?2026l"))) { r->full_redraw = true; return false; } /* end of the update */
    if (arabic && g_raw_active) fd_console_font(true);
    /* Commit the front buffer only once the frame is fully on screen. The next one is
     * drawn from blank, over the old front. */
    TuiCell *const shown = r->back;
    r->back = r->front;
    r->front = shown;
    r->full_redraw = false;
    return true;
}

/* Patients on screen: read by id when first needed and forgotten at every
 * refresh, so nobody is missing however many there are. */
static const Patient *patient_rec(fd_id_t id) {
    for (size_t i = 0; i < g_data.patient_count; i++)
        if (g_data.patients[i].patient_id == id) return &g_data.patients[i];
    if (g_data.patient_count == MAX_APPTS) g_data.patient_count = 0;
    Patient *p = &g_data.patients[g_data.patient_count];
    if (!g_data.store || fd_patient_get(g_data.store, id, p) != FD_OK) return NULL;
    g_data.patient_count++;
    return p;
}

static const char *patient_name(fd_id_t id) {
    static char fallback[64];
    const Patient *p = patient_rec(id);
    if (p) return p->name;
    snprintf(fallback, sizeof(fallback), T("Patient %lld"), (long long)id);
    return fallback;
}

/* NULL = could not be read, which is not the same as none recorded. */
static const char *patient_allergies(fd_id_t id) {
    const Patient *p = patient_rec(id);
    return p ? p->allergies : NULL;
}

/* A visit by number: from the day on screen, else from the database. */
static bool visit_rec(fd_id_t id, Appointment *a) {
    for (size_t i = 0; i < g_data.appt_count; i++) {
        if (g_data.appts[i].appt_id != id) continue;
        *a = g_data.appts[i];
        return true;
    }
    return fd_appt_get(g_data.store, id, a) == FD_OK;
}

/* The clinic's name for a provider number, "" when it has none. */
static const char *provider_name(uint32_t id) {
    static char out[48];
    out[0] = '\0';
    for (const char *p = strchr(g_data.provs, '\n'); p; p = strchr(p + 1, '\n')) {
        if (strtoul(p + 1, NULL, 10) != id) continue;
        const char *nm = strchr(p + 1, '\x1f');
        if (nm) snprintf(out, sizeof(out), "%.*s", (int)strcspn(nm + 1, "\n"), nm + 1);
    }
    return out;
}

static void fmt_time(fd_utc_t t, char *out, size_t cap) {
    fd_local_fmt(t, "%H:%M", out, cap);
}

static void fmt_cents(fd_cents_t c, char *out, size_t cap) {
    snprintf(out, cap, "%s$%lld.%02lld", c < 0 ? "-" : "", llabs(c) / 100, llabs(c) % 100);
}

/* Whole characters of s, as many as fit. */
static void text_copy(char *out, size_t cap, const char *s) {
    size_t n = strlen(s);
    if (n >= cap) for (n = cap - 1; n && ((unsigned char)s[n] & 0xC0) == 0x80;) n--;
    memmove(out, s, n);
    out[n] = '\0';
}

static void toast(TuiApp *app, const char *msg) {
    char b[512];
    text_copy(app->toast_msg, sizeof(app->toast_msg), fd_say(msg, b, sizeof(b)));
    app->toast_expires_ms = fd_now_ms() + 5000;
    app->dirty = true;
}

static const Appointment *visit_sel(const TuiApp *app) {
    for (size_t i = 0; i < g_data.appt_count; i++)
        if (g_data.appts[i].appt_id == app->selected_appt_id) return &g_data.appts[i];
    return NULL;
}

/* True for the views that show visits; only there do visit keys work. */
static bool on_visits(const TuiApp *app) {
    return app->active_view == VIEW_TODAY_BOARD || (app->active_view == VIEW_CALENDAR && g_data.cal_rooms);
}

static size_t view_row_count(const TuiApp *app);

/* Everything on the shelf that passes the filter, most urgent first. */
static bool stock_load(void) {
    size_t n = 0, k = 0;
    const FdStatus st = fd_stock_list(g_data.store, false, g_data.stock, MAX_STOCK, &n);
    const char *f = g_data.filter_on ? g_data.filter_buf : "";
    for (size_t i = 0; i < n; i++)
        if (fd_has(g_data.stock[i].item, f) || fd_has(g_data.stock[i].category, f) ||
            fd_has(g_data.stock[i].supplier, f)) g_data.stock[k++] = g_data.stock[i];
    g_data.stock_count = k;
    return st == FD_OK;
}

/* How full each day of the chosen day's month is. */
static bool cal_load(void) {
    char b[32], sql[400], rows[2048];
    const fd_utc_t noon = g_data.day0 + 43200;
    const int dom = atoi(fd_local_fmt(noon, "%d", b, sizeof(b)));
    const fd_utc_t first = fd_local_day(noon, 1 - dom);
    const int lead = atoi(fd_local_fmt(first + 43200, "%w", b, sizeof(b)));
    memset(g_data.cal, 0, sizeof(g_data.cal));
    g_data.cal_sel = lead + dom - 1;
    for (int i = 0; i < 42; i++) { /* noon + whole days stays on its date */
        const fd_utc_t t = first + 43200 + (i - lead) * (fd_utc_t)86400;
        g_data.cal[i].dom = (uint8_t)atoi(fd_local_fmt(t, "%d", b, sizeof(b)));
        g_data.cal[i].in = i >= lead && (i < lead + 28 || g_data.cal[i].dom > 28);
    }
    fd_local_fmt(first + 43200 - lead * (fd_utc_t)86400, "%Y-%m-%d", b, sizeof(b));
    snprintf(sql, sizeof(sql), "SELECT CAST(julianday(date(start_utc,'unixepoch','localtime'))"
             "-julianday('%s') AS INT),count(*),sum(end_utc-start_utc)/60 FROM appointments "
             "WHERE start_utc>=%lld AND start_utc<%lld AND visit_state<>%d GROUP BY 1", b,
             (long long)fd_local_day(first, -lead), (long long)fd_local_day(first, 42 - lead),
             VISIT_CANCELED);
    bool cut;
    if (fd_store_rows(g_data.store, sql, NULL, rows, sizeof(rows), &cut) != FD_OK) return false;
    for (const char *p = strchr(rows, '\n'); p && p[1]; p = strchr(p + 1, '\n')) {
        int day = -1, n = 0, min = 0;
        if (sscanf(p + 1, "%d\x1f%d\x1f%d", &day, &n, &min) == 3 && day >= 0 && day < 42) {
            g_data.cal[day].visits = (uint16_t)n;
            g_data.cal[day].minutes = (uint16_t)(min > 60000 ? 60000 : min);
        }
    }
    return true;
}

/* A folder for every patient, a few at a time: also for those who came in by
 * the agent, or before there were folders. Their page looks after it later. */
static void files_make(FdStore *store) {
    char upto[32] = "0", rows[600], dir[1200], sql[120];
    bool cut;
    if (!fd_store_file(store)) return;
    (void)fd_setting_get(store, "folders_upto", upto, sizeof(upto));
    snprintf(sql, sizeof(sql), "SELECT patient_id FROM patients WHERE patient_id>%lld ORDER BY 1 LIMIT 20",
             strtoll(upto, NULL, 10));
    if (fd_store_rows(store, sql, NULL, rows, sizeof(rows), &cut) != FD_OK) return;
    fd_id_t last = 0;
    for (const char *l = strchr(rows, '\n'); l && l[1]; l = strchr(l + 1, '\n')) {
        const Patient *p = patient_rec(strtoll(l + 1, NULL, 10));
        if (!p) break;
        (void)fd_files_dir(store, p, dir, sizeof(dir)); /* refused: again when the page opens */
        last = p->patient_id;
    }
    if (!last) return;
    snprintf(upto, sizeof(upto), "%lld", (long long)last);
    fd_setting_set(store, "folders_upto", upto);
}

static void tui_refresh(TuiApp *app) {
    static int stock_seen = -1;
    FdStore *store = (FdStore *)app->store;
    if (!store) return;
    g_data.now_utc = (fd_utc_t)time(NULL);
    g_data.day0 = fd_local_day(g_data.now_utc, g_data.day_off);
    g_data.day1 = fd_local_day(g_data.now_utc, g_data.day_off + 1);
    g_data.patient_count = 0; /* names and allergies are read afresh */
    files_make(store);

    bool ok = fd_appt_list_window(store, g_data.day0 + 1, g_data.day1 - 1, g_data.appts, MAX_APPTS,
                                          &g_data.appt_count) == FD_OK;
    if (!visit_sel(app))
        app->selected_appt_id = g_data.appt_count ? g_data.appts[0].appt_id : -1;

    /* Morning exceptions (one indexed pass per view). */
    ok &= fd_build_morning_queue(store, g_data.now_utc, g_data.excs, MAX_EXC, &g_data.exc_count) == FD_OK;
    ok &= fd_ref_list_all(store, g_data.refs, MAX_REFS, &g_data.ref_count) == FD_OK;
    ok &= fd_outbox_list(store, g_data.jobs, MAX_JOBS, &g_data.job_count) == FD_OK;

    bool cut;
    ok &= fd_store_rows(store, "SELECT provider_id,name FROM providers ORDER BY 1", NULL,
                        g_data.provs, sizeof(g_data.provs), &cut) == FD_OK;

    /* Header telemetry. */
    app->unverified_cnt = 0;
    app->preauth_cnt = 0;
    app->referral_alert_cnt = 0;
    app->stock_alert_cnt = 0;
    const char *stock = "";
    for (size_t i = 0; i < g_data.exc_count; i++) {
        if (g_data.excs[i].kind == EXC_INS_UNVERIFIED || g_data.excs[i].kind == EXC_STALE_VERIFY) {
            app->unverified_cnt++;
        } else if (g_data.excs[i].kind == EXC_PREAUTH_PENDING) {
            app->preauth_cnt++;
        } else if (g_data.excs[i].kind == EXC_REFERRAL_STALLED) {
            app->referral_alert_cnt++;
        } else if (g_data.excs[i].kind == EXC_STOCK) {
            app->stock_alert_cnt = (uint32_t)g_data.excs[i].entity_id;
            stock = g_data.excs[i].label;
        }
    }
    if (stock_seen >= 0 && (int)app->stock_alert_cnt > stock_seen) {
        char msg[120];
        snprintf(msg, sizeof(msg), T("Stock: %s"), stock);
        toast(app, msg);
    }
    stock_seen = (int)app->stock_alert_cnt;

    if (app->active_view == VIEW_STOCK) {
        ok &= stock_load();
        for (size_t i = 0; i < g_data.stock_count; i++)
            if (strcmp(g_data.stock[i].item, g_data.stock_sel) == 0)
                app->scroll_offset = i;
    }
    if (app->active_view == VIEW_CALENDAR && !g_data.cal_rooms) ok &= cal_load();
    const size_t rows = view_row_count(app);
    if (app->scroll_offset >= rows) app->scroll_offset = rows ? rows - 1 : 0;
    g_data.read_failed = !ok;
    app->dirty = true;
}
