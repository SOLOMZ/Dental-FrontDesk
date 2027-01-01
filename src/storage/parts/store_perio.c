/* Periodontal charts.
 *
 * A part of sqlite_store.c, which includes it: not compiled by itself. */

/* ------------------------- perio ------------------------------------- */

int fd_tooth_fdi(int u) {
    return u < 1 || u > 32 ? -1 : u <= 8 ? 19 - u : u <= 16 ? 12 + u : u <= 24 ? 55 - u : 16 + u;
}

bool fd_tooth_is_molar(int u) {
    return (u >= 1 && u <= 3) || (u >= 14 && u <= 19) || (u >= 30 && u <= 32);
}

static int col_nr(sqlite3_stmt *st, int c) {
    return sqlite3_column_type(st, c) == SQLITE_NULL ? FD_PERIO_NR : sqlite3_column_int(st, c);
}

FdStatus fd_perio_load(FdStore *store, fd_id_t patient_id, FdPerioChart *out) {
    sqlite3 *db = store->db;
    sqlite3_stmt *st = NULL;
    memset(out, 0, sizeof(*out));
    for (int t = 0; t < 32; t++) {
        FdPerioTooth *p = &out->tooth[t];
        p->mobility = p->furcation = FD_PERIO_NR;
        for (int s = 0; s < 6; s++) p->ppd[s] = p->gm[s] = p->bop[s] = p->supp[s] = FD_PERIO_NR;
    }
    if (sqlite3_prepare_v2(db, "SELECT exam_id, exam_date, max_ppd, sites_ge4,"
                           " sites, bop_pct FROM perio_summary WHERE "
                           "patient_id=?1 ORDER BY exam_date DESC LIMIT 1",
                           -1, &st, NULL) != SQLITE_OK) return FD_ERR_STORAGE;
    sqlite3_bind_int64(st, 1, patient_id);
    if (sqlite3_step(st) == SQLITE_ROW) {
        out->exam_id = sqlite3_column_int64(st, 0);
        snprintf(out->exam_date, sizeof(out->exam_date), "%s", text_at(st, 1));
        out->max_ppd = sqlite3_column_int(st, 2);
        out->sites_ge4 = sqlite3_column_int(st, 3);
        out->sites = sqlite3_column_int(st, 4);
        out->bop_pct = sqlite3_column_int(st, 5);
    }
    sqlite3_finalize(st);
    if (out->exam_id == 0) return FD_ERR_NOT_FOUND;
    if (sqlite3_prepare_v2(db, "SELECT t.tooth, status, mobility, furcation,"
                           " site, ppd, gm, bop, supp FROM perio_teeth t "
                           "LEFT JOIN perio_sites s USING(exam_id, tooth) "
                           "WHERE t.exam_id=?1", -1, &st, NULL) != SQLITE_OK) {
        return FD_ERR_STORAGE;
    }
    sqlite3_bind_int64(st, 1, out->exam_id);
    while (sqlite3_step(st) == SQLITE_ROW) {
        const int tooth = sqlite3_column_int(st, 0);
        if (tooth < 1 || tooth > 32) continue; /* a file from elsewhere may lack our checks */
        FdPerioTooth *p = &out->tooth[tooth - 1];
        p->status = sqlite3_column_int(st, 1);
        p->mobility = col_nr(st, 2);
        p->furcation = col_nr(st, 3);
        int s = col_nr(st, 4);
        if (s < 0 || s > 5) continue;
        p->ppd[s] = col_nr(st, 5);
        p->gm[s] = col_nr(st, 6);
        p->bop[s] = col_nr(st, 7);
        p->supp[s] = col_nr(st, 8);
    }
    sqlite3_finalize(st);
    return FD_OK;
}

FdStatus fd_perio_set(FdStore *store, fd_id_t patient_id, const char *date,
                      int tooth, int site, const char *field, int value, char *err, size_t errcap) {
    static const char *const FIELD[] = { "ppd", "gm", "bop", "plaque", "supp", /* of a site; the others of the tooth */
        "status", "mobility", "furcation", "pi_d", "pi_f", "pi_m", "pi_l" };
    const char *f = NULL; /* matched constant: safe to splice into SQL */
    for (size_t i = site >= 0 ? 0 : 5; i < (site >= 0 ? 5 : 12); i++)
        if (strcmp(field, FIELD[i]) == 0) f = FIELD[i];
    if (!f) {
        snprintf(err, errcap, "unknown perio field '%s'", field);
        return FD_ERR_ARG;
    }
    FdBind b[] = { FD_I("p", patient_id), { "d", date ? 's' : 'n', 0, 0, date }, FD_I("t", tooth), FD_I("s", site),
                   { "v", value == FD_PERIO_NR ? 'n' : 'i', value, 0, NULL } };
    char sql[320];
    FdStatus st = fd_store_exec(store,
        "INSERT INTO perio_exams(patient_id,exam_date) VALUES(:p,"
        "coalesce(:d,date('now','localtime'))) ON CONFLICT DO UPDATE SET "
        "exam_date=excluded.exam_date", b, 5, NULL, err, errcap);
    if (st != FD_OK) return st;
#define EXAM "(SELECT exam_id FROM perio_exams WHERE patient_id=:p AND " \
             "exam_date=coalesce(:d,date('now','localtime')))"
    st = fd_store_exec(store, "INSERT INTO perio_teeth(exam_id,tooth) VALUES(" EXAM ",:t) "
        "ON CONFLICT DO UPDATE SET tooth=excluded.tooth", b, 5, NULL, err, errcap);
    if (st != FD_OK) return st;
    if (site >= 0) {
        snprintf(sql, sizeof(sql), "INSERT INTO perio_sites(exam_id,tooth,site,"
                 "%s) VALUES(" EXAM ",:t,:s,:v) ON CONFLICT DO UPDATE SET " "%s=excluded.%s", f, f, f);
    } else {
        snprintf(sql, sizeof(sql), "UPDATE perio_teeth SET %s=:v WHERE " "exam_id=" EXAM " AND tooth=:t", f);
    }
#undef EXAM
    return fd_store_exec(store, sql, b, 5, NULL, err, errcap);
}
