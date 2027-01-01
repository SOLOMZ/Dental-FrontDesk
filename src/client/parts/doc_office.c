/* Word and Excel since 2007.
 *
 * A part of fd_doc.c, which includes it: not compiled by itself. */

/* -------------------------------- Word --------------------------------- */

static void strip(FdStr *s, const char *what) { /* from its end */
    while (s->n && strchr(what, s->p[s->n - 1])) s->p[--s->n] = '\0';
}

static void word_part(const char *xml, FdStr *out) {
    Xml x = { .p = xml };
    int table = 0;
    bool run = false;
    char b[40];
    while (xml_next(&x) && out->n < MOST_TEXT) {
        /* Fallback says the same again for old programs; moveFrom is where text was */
        if (opens(&x, "Fallback")) { xml_skip(&x, "Fallback"); continue; }
        if (opens(&x, "moveFrom")) { xml_skip(&x, "moveFrom"); continue; }
        if (tag(&x, "r")) run = !x.close && !x.self;
        else if (closes(&x, "t")) xml_text(out, x.text);
        else if (run && opens(&x, "tab")) str_add(out, "\t");
        else if (run && (opens(&x, "br") || opens(&x, "cr"))) str_add(out, table ? " " : "\n");
        else if (run && opens(&x, "noBreakHyphen")) str_add(out, "-");
        else if (opens(&x, "numPr")) str_add(out, "- ");
        else if (opens(&x, "pStyle") && strncasecmp(attr(&x, "val", b, sizeof(b)), "Heading", 7) == 0)
            str_add(out, &"###### "[b[7] > '0' && b[7] < '7' ? '6' - b[7] : 5]);
        else if (opens(&x, "pStyle") && (strncmp(b, "ListBullet", 10) == 0 || strncmp(b, "ListNumber", 10) == 0))
            str_add(out, "- "); /* b: from the line above */
        else if (closes(&x, "p")) str_add(out, table ? " " : "\n");
        else if (tag(&x, "tbl")) table += x.close ? -(table > 0) : !x.self;
        else if (closes(&x, "tc")) { strip(out, " "); str_add(out, " | "); }
        else if (closes(&x, "tr")) { strip(out, " |"); str_add(out, table > 1 ? "; " : "\n"); }
    }
}

static bool word(Span z, FdStr *out, size_t *work) {
    static const struct { const char *name, *title; } PART[] = { { "word/header", "-- top of the page --\n" },
        { "word/document", "" }, { "word/footnotes", "-- footnotes --\n" }, { "word/endnotes", "-- endnotes --\n" },
        { "word/footer", "-- foot of the page --\n" }, { "word/comments", "-- comments --\n" } };
    bool found = false;
    for (size_t i = 0; i < sizeof(PART) / sizeof(PART[0]); i++) {
        Span name, data;
        unsigned how;
        for (size_t at = 0; zip_next(z, &at, &name, &data, &how);) { /* document2.xml is there, too */
            const Byte *const rest = name.p + strlen(PART[i].name);
            if (!begins(name, PART[i].name) || memchr(rest, '/', (size_t)(name.e - rest)) ||
                len(name) < 4 || memcmp(name.e - 4, ".xml", 4) != 0) continue;
            FdStr xml = { 0 };
            (void)zip_open(data, how, &xml, work);
            const size_t was = out->n;
            str_add(out, PART[i].title);
            const size_t from = out->n;
            if (xml.p) word_part(xml.p, out);
            if (i == 1 && xml.n) { found = true; strip(out, " \n"); str_add(out, "\n"); }
            else if (out->p && !out->p[from + strspn(out->p + from, " \t\r\n|;-#")]) out->p[out->n = was] = '\0';
            free(xml.p);
        }
    }
    return found;
}

/* ------------------------------- Excel --------------------------------- */

enum { FORMATS = 65536 }; /* more than Excel has */
typedef enum { AS_IS, DATE, TIME, BOTH, PERCENT } Kind;
typedef struct {
    Byte  kind[FORMATS];   /* by a cell's style */
    Byte  custom[FORMATS]; /* by a format's number */
    FdStr words, at;       /* shared texts, one after the other with a 0; where each begins */
    bool  from_1904;
    unsigned cp;           /* the letters before Excel 97; 0 = from then on */
} Book;

static Kind kind_of(const char *f) { /* "yyyy\-mm\-dd;@", "0.0%", "[Red]0.00" */
    bool day = false, hour = false;
    for (; *f; f++) {
        if (*f == '"') { f = strchr(f + 1, '"'); if (!f) break; }
        else if (*f == '[') {
            if (strchr("hHmMsS", f[1])) hour = true; /* [h]:mm */
            f = strchr(f, ']');
            if (!f) break;
        } else if (*f == '\\' && f[1]) f++;
        else if (strchr("yYdD", *f)) day = true;
        else if (strchr("hHsS", *f)) hour = true;
        else if (*f == '%') return PERCENT;
        else if (*f == ';') break;
    }
    return day && hour ? BOTH : day ? DATE : hour ? TIME : AS_IS;
}

static void book_kinds(Book *k) { /* the formats that have a number only */
    for (int i = 0; i < 60; i++)
        k->custom[i] = (i >= 14 && i <= 17) || (i >= 27 && i <= 36) || (i >= 50 && i <= 58) ? DATE
                       : (i >= 18 && i <= 21) || (i >= 45 && i <= 47) ? TIME : i == 22 ? BOTH
                       : i == 9 || i == 10 ? PERCENT : AS_IS;
}

static void book_styles(const char *xml, Book *k) {
    Xml x = { .p = xml };
    char b[300];
    size_t n = 0;
    bool cells = false;
    book_kinds(k);
    while (xml_next(&x)) {
        if (opens(&x, "numFmt")) {
            const unsigned long id = strtoul(attr(&x, "numFmtId", b, sizeof(b)), NULL, 10);
            if (id < FORMATS) k->custom[id] = (Byte)kind_of(attr(&x, "formatCode", b, sizeof(b)));
        } else if (tag(&x, "cellXfs")) cells = !x.close;
        else if (cells && opens(&x, "xf") && n < FORMATS) {
            const unsigned long id = strtoul(attr(&x, "numFmtId", b, sizeof(b)), NULL, 10);
            k->kind[n++] = id < FORMATS ? k->custom[id] : AS_IS;
        }
    }
}

static void book_words(const char *xml, Book *k) {
    Xml x = { .p = xml };
    while (xml_next(&x) && k->words.n < MOST_TEXT) {
        if (opens(&x, "rPh")) xml_skip(&x, "rPh"); /* how a name is read aloud, in Japanese */
        else if (closes(&x, "t")) xml_text(&k->words, x.text);
        else if (opens(&x, "si")) {
            str_addn(&k->words, "", 1);
            str_addn(&k->at, (const char *)&k->words.n, sizeof(size_t));
        }
    }
    str_addn(&k->words, "", 1);
}

/* 45000.5 -> 2023-03-15 12:00 */
static void show_day(double v, Kind kind, const Book *k, FdStr *out) {
    char b[60];
    long day = (long)floor(v);
    long sec = lround((v - (double)day) * 86400);
    if (sec == 86400) { day++; sec = 0; }
    if (kind == TIME && day > 1000) kind = BOTH; /* a date of which the cell shows the hour */
    if (kind == TIME) { sec += day * 86400; day = 0; } /* also 26:30 worked hours */
    else {
        /* days since 1899-12-30 to a date, by the 400 years that repeat */
        const long z = day + (k->from_1904 ? 1462 : 0) - 25569 + 719468, era = z / 146097, d = z % 146097;
        const long y = (d - d / 1460 + d / 36524 - d / 146096) / 365, in = d - (365 * y + y / 4 - y / 100);
        const long m = (5 * in + 2) / 153, mon = m < 10 ? m + 3 : m - 9;
        snprintf(b, sizeof(b), "%04ld-%02ld-%02ld", y + era * 400 + (mon <= 2), mon, in - (153 * m + 2) / 5 + 1);
        str_add(out, b);
        if (kind == DATE) return;
        str_add(out, " ");
    }
    snprintf(b, sizeof(b), sec % 60 ? "%02ld:%02ld:%02ld" : "%02ld:%02ld", sec / 3600, sec / 60 % 60, sec % 60);
    str_add(out, b);
}

static void show_number(double d, unsigned long style, const Book *k, FdStr *out) {
    char b[40];
    const Kind kind = style < FORMATS ? (Kind)k->kind[style] : AS_IS;
    if (kind != AS_IS && kind != PERCENT && d >= 0 && d < 2958466) { show_day(d, kind, k, out); return; }
    snprintf(b, sizeof(b), kind == PERCENT ? "%.12g%%" : "%.15g", kind == PERCENT ? d * 100 : d);
    str_add(out, b);
}

static void show_cell(const char *v, const char *type, unsigned long style, const Book *k, FdStr *out) {
    char *end;
    if (strcmp(type, "s") == 0) {
        const size_t i = strtoul(v, NULL, 10), *const at = (const size_t *)(const void *)k->at.p;
        if (*v && i < k->at.n / sizeof(size_t)) str_add(out, k->words.p + at[i]);
        return;
    }
    const double d = strtod(v, &end);
    if (strcmp(type, "b") == 0) str_add(out, *v == '1' ? "TRUE" : "FALSE");
    else if ((type[0] && strcmp(type, "n") != 0) || end == v || *end || !isfinite(d)) str_add(out, v);
    else show_number(d, style, k, out);
}

/* What stands before a cell: the row's number, | for each one that is empty. now: the row
 * that is being written, last: the column, 0 = none yet. */
static void cell_begin(FdStr *out, long row, long *now, long col, long *last) {
    char b[40], name[8];
    if (*last && (*now != row || col <= *last)) { str_add(out, "\n"); *last = 0; }
    *now = row;
    if (!*last) { snprintf(b, sizeof(b), "%ld: ", row); str_add(out, b); }
    if (col - *last > 30) { /* far away: by its name */
        size_t i = sizeof(name) - 1;
        name[i] = '\0';
        for (long c = col; c > 0 && i; c = (c - 1) / 26) name[--i] = (char)('A' + (c - 1) % 26);
        snprintf(b, sizeof(b), "%s%s%ld = ", *last ? " | " : "", name + i, row);
        str_add(out, b);
    } else for (long i = *last ? *last : 1; i < col; i++) str_add(out, " | ");
    *last = col;
}

static void sheet(const char *xml, const Book *k, FdStr *out) {
    Xml x = { .p = xml };
    FdStr v = { 0 }, f = { 0 };
    char type[16] = "", ref[24] = "", b[40];
    unsigned long style = 0;
    long row = 0, now = 0, at = 0, last = 0; /* the column, and the last one written */
    while (xml_next(&x) && out->n < MOST_TEXT) {
        if (closes(&x, "row")) {
            if (last) str_add(out, "\n");
            last = 0;
        } else if (opens(&x, "row")) {
            const long r = strtol(attr(&x, "r", b, sizeof(b)), NULL, 10);
            row = r > 0 ? r : row + 1;
            at = 0;
        } else if (opens(&x, "c")) {
            attr(&x, "t", type, sizeof(type));
            attr(&x, "r", ref, sizeof(ref));
            style = strtoul(attr(&x, "s", b, sizeof(b)), NULL, 10);
            long col = 0;
            for (const char *p = ref; *p >= 'A' && *p <= 'Z' && col < 20000; p++) col = col * 26 + *p - 'A' + 1;
            at = col ? col : at + 1;
            v.n = f.n = 0;
        } else if (opens(&x, "rPh")) xml_skip(&x, "rPh");
        else if (closes(&x, "v") || closes(&x, "t")) xml_text(&v, x.text);
        else if (closes(&x, "f")) { str_add(&f, "="); xml_text(&f, x.text); }
        if (!closes(&x, "c") || !(v.n || f.n)) continue;
        cell_begin(out, row, &now, at, &last);
        if (v.n) show_cell(v.p, type, style, k, out);
        else str_add(out, f.p); /* never worked out */
    }
    free(v.p);
    free(f.p);
}

/* Where a sheet lies, by the number that the book has for it; "" = nowhere. */
static void rel_path(const char *rels, const char *id, char path[320]) {
    char b[300];
    path[0] = '\0';
    for (Xml r = { .p = rels }; !path[0] && xml_next(&r);)
        if (opens(&r, "Relationship") && strcmp(attr(&r, "Id", b, sizeof(b)), id) == 0) {
            attr(&r, "Target", b, sizeof(b));
            snprintf(path, 320, b[0] == '/' ? "%s" : "xl/%s", b + (b[0] == '/'));
        }
}

static bool excel(Span z, FdStr *out, size_t *work) {
    FdStr book = { 0 }, rels = { 0 }, xml = { 0 };
    Book *k = (Book *)calloc(1, sizeof(*k));
    char id[60], name[200], state[20], b[300], path[320];
    const bool ok = k && zip_get(z, "xl/workbook.xml", &book, work);
    if (ok) {
        if (zip_get(z, "xl/styles.xml", &xml, work)) book_styles(xml.p, k);
        xml.n = 0;
        if (zip_get(z, "xl/sharedStrings.xml", &xml, work)) book_words(xml.p, k);
        (void)zip_get(z, "xl/_rels/workbook.xml.rels", &rels, work);
    }
    for (Xml x = { .p = ok ? book.p : NULL }; ok && xml_next(&x) && out->n < MOST_TEXT && !late();) {
        if (opens(&x, "workbookPr")) k->from_1904 = strchr("1t", attr(&x, "date1904", b, sizeof(b))[0]) && b[0];
        if (!opens(&x, "sheet")) continue;
        if (*work < rels.n) { *work = 0; break; } /* a list without end */
        *work -= rels.n;
        attr(&x, "name", name, sizeof(name));
        attr(&x, "id", id, sizeof(id));
        attr(&x, "state", state, sizeof(state));
        rel_path(rels.p, id, path);
        str_add(out, out->n ? "\n== sheet " : "== sheet ");
        str_add(out, name);
        str_add(out, state[0] && strcmp(state, "visible") != 0 ? " (hidden) ==\n" : " ==\n");
        const size_t was = out->n;
        xml.n = 0;
        if (path[0] && zip_get(z, path, &xml, work)) sheet(xml.p, k, out);
        if (out->n == was) str_add(out, "(empty)\n");
    }
    if (k) { free(k->words.p); free(k->at.p); }
    free(k);
    free(book.p);
    free(rels.p);
    free(xml.p);
    return ok;
}
