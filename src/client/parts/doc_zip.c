/* Letters of old code pages, zip archives and XML: what the other parts are made of.
 *
 * A part of fd_doc.c, which includes it: not compiled by itself. */

/* ------------------------------ letters -------------------------------- */

#define ITEMS(T, s) ((s).n / sizeof(T))
#define ITEM(T, s, i) (((T *)(void *)(s).p)[i])

#define NEEDS_PASSWORD "it needs a password. Ask the user for it, then read the file again with password"

/* 0x80 to 0x9F, as Windows has them */
static const uint16_t CP1252[32] = { 0x20AC, 0x2022, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160,
    0x2039, 0x152, 0x2022, 0x17D, 0x2022, 0x2022, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122,
    0x161, 0x203A, 0x153, 0x2022, 0x17E, 0x178 };

static const uint16_t MAC[128] = {
    0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8,
    0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF, 0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC,
    0x2020, 0xB0, 0xA2, 0xA3, 0xA7, 0x2022, 0xB6, 0xDF, 0xAE, 0xA9, 0x2122, 0xB4, 0xA8, 0x2260, 0xC6, 0xD8,
    0x221E, 0xB1, 0x2264, 0x2265, 0xA5, 0xB5, 0x2202, 0x2211, 0x220F, 0x3C0, 0x222B, 0xAA, 0xBA, 0x3A9, 0xE6, 0xF8,
    0xBF, 0xA1, 0xAC, 0x221A, 0x192, 0x2248, 0x2206, 0xAB, 0xBB, 0x2026, 0xA0, 0xC0, 0xC3, 0xD5, 0x152, 0x153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7, 0x25CA, 0xFF, 0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0xB7, 0x201A, 0x201E, 0x2030, 0xC2, 0xCA, 0xC1, 0xCB, 0xC8, 0xCD, 0xCE, 0xCF, 0xCC, 0xD3, 0xD4,
    0xF8FF, 0xD2, 0xDA, 0xDB, 0xD9, 0x131, 0x2C6, 0x2DC, 0xAF, 0x2D8, 0x2D9, 0x2DA, 0xB8, 0x2DD, 0x2DB, 0x2C7 };

/* Letters from before Unicode, by the number of their code page, in two bytes each: the
 * system knows them all. */
static bool widen(const char *p, size_t n, unsigned cp, FdStr *out) {
#ifdef __CYGWIN__
    const int w = n < 1 << 28 ? MultiByteToWideChar(cp, 0, p, (int)n, NULL, 0) : 0;
    if (w <= 0 || !str_room(out, 2 * (size_t)w)) return false;
    MultiByteToWideChar(cp, 0, p, (int)n, (wchar_t *)(void *)out->p, w);
    out->n = 2 * (size_t)w;
    return true;
#else
    char name[16], *in = (char *)(uintptr_t)p;
    snprintf(name, sizeof(name), "CP%u", cp);
#ifdef __APPLE__ /* a library of its own, which is not there where the packages are made */
    void *const lib = dlopen("/usr/lib/libiconv.2.dylib", RTLD_LAZY);
    iconv_t (*start)(const char *, const char *) = NULL;
    size_t (*go)(iconv_t, char **, size_t *, char **, size_t *) = NULL;
    int (*stop)(iconv_t) = NULL;
    if (lib) { *(void **)&start = dlsym(lib, "iconv_open"); *(void **)&go = dlsym(lib, "iconv"); *(void **)&stop = dlsym(lib, "iconv_close"); }
    if (!start || !go || !stop) return false;
#else
    iconv_t (*const start)(const char *, const char *) = iconv_open;
    size_t (*const go)(iconv_t, char **, size_t *, char **, size_t *) = iconv;
    int (*const stop)(iconv_t) = iconv_close;
#endif
    const iconv_t c = start("UTF-16LE", name);
    if (c == (iconv_t)-1) return false;
    while (n && str_room(out, 2 * n + 8)) { /* what is no letter there becomes a mark */
        char *to = out->p + out->n;
        size_t room = 2 * n + 4;
        const size_t got = go(c, &in, &n, &to, &room);
        out->n = (size_t)(to - out->p);
        if (got == (size_t)-1 && n) { str_addn(out, "\xFD\xFF", 2); in++; n--; }
    }
    stop(c);
    return !out->oom;
#endif
}

static void put(FdStr *s, uint32_t c) {
    char b[4];
    if (c >= 0xFB00 && c <= 0xFB06) { /* melted: ff fi fl ffi ffl st st */
        str_add(s, (const char *[]){ "ff", "fi", "fl", "ffi", "ffl", "st", "st" }[c - 0xFB00]);
        return;
    }
    if (c == 0xAD || c == 0xFEFF || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) ||
        (c >= 0x2066 && c <= 0x2069)) return; /* unseen: marks of direction and such */
    if (c >= 0xE000 && c < 0xF900) c = 0x2022; /* a sign of one font only, mostly a bullet */
    if ((c < 32 && c != '\n') || (c >= 127 && c <= 0xA0)) c = ' ';
    if ((c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) c = 0xFFFD;
    size_t n = 1;
    if (c < 0x80) b[0] = (char)c;
    else {
        n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        for (size_t i = n; i-- > 1; c >>= 6) b[i] = (char)(0x80 | (c & 63));
        b[0] = (char)((0xF00u >> n & 0xFF) | c);
    }
    str_addn(s, b, n);
}

/* Lines that a page of the model's reading can hold: long ones go on in the next, and
 * of many empty ones, with which people push things down a page, one is left. */
static void wrap(FdStr *s) {
    FdStr to = { 0 };
    size_t col = 0, breaks = 0;
    while (s->n > 1 && s->p[s->n - 1] == '\n' && s->p[s->n - 2] == '\n') s->p[--s->n] = '\0';
    for (size_t i = 0; i < s->n; i++, col++) {
        const char c = s->p[i];
        breaks = c == '\n' ? breaks + 1 : 0;
        if (breaks > 2) continue;
        if (c == '\n') col = 0;
        else if (col > LINE && (c == ' ' || (col > 2 * LINE && ((Byte)c & 0xC0) != 0x80))) {
            str_add(&to, "\n");
            col = 0;
            if (c == ' ') continue;
        }
        str_addn(&to, &c, 1);
    }
    if (to.oom || !to.p) { free(to.p); return; }
    free(s->p);
    *s = to;
}

/* ----------------------------- unpacking ------------------------------- */

typedef struct { const Byte *p, *e; uint32_t bits; int have; bool bad; } Bits;
typedef struct { uint16_t count[16], sym[288]; } Code;

static unsigned take(Bits *b, int k) {
    while (b->have < k) {
        if (b->p >= b->e) { b->bad = true; return 0; }
        b->bits |= (uint32_t)*b->p++ << b->have;
        b->have += 8;
    }
    const unsigned v = b->bits & ((1u << k) - 1);
    b->bits >>= k;
    b->have -= k;
    return v;
}

static void code_make(Code *c, const Byte *lens, int n) {
    uint16_t at[16] = { 0 };
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < n; i++) c->count[lens[i]]++;
    c->count[0] = 0;
    for (int i = 1; i < 15; i++) at[i + 1] = (uint16_t)(at[i] + c->count[i]);
    for (int i = 0; i < n; i++) if (lens[i]) c->sym[at[lens[i]]++] = (uint16_t)i;
}

static int code_read(Bits *b, const Code *c) {
    int code = 0, first = 0, at = 0;
    for (int i = 1; i < 16; i++) {
        code |= (int)take(b, 1);
        if (b->bad) return -1;
        const int n = c->count[i];
        if (code - n < first) return c->sym[at + code - first];
        at += n;
        first = (first + n) << 1;
        code <<= 1;
    }
    b->bad = true;
    return -1;
}

/* DEFLATE (RFC 1951). What came out before a fault stays in out. */
static bool inflate(const Byte *p, size_t n, FdStr *out, size_t *work) {
    static const uint16_t LEN[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                    67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint16_t DIST[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                     1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const Byte ORDER[] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    Bits b = { p, p + n, 0, 0, false };
    const size_t start = out->n;
    for (bool last = false; !last && !b.bad;) {
        Code lit, dist;
        Byte l[320] = { 0 };
        last = take(&b, 1);
        const unsigned kind = take(&b, 2);
        if (kind == 0) {
            b.have = 0;
            b.bits = 0;
            if (b.e - b.p < 4) return false;
            size_t k = b.p[0] | (size_t)b.p[1] << 8;
            b.p += 4;
            const bool cut = k > (size_t)(b.e - b.p) || k > *work;
            if (k > *work) *work = 0;
            if (cut) k = 0;
            str_addn(out, (const char *)b.p, k);
            *work -= k;
            b.p += k;
            if (cut) return false;
            continue;
        }
        if (kind == 3) return false;
        if (kind == 1) {
            memset(l, 8, 144); memset(l + 144, 9, 112); memset(l + 256, 7, 24); memset(l + 280, 8, 8);
            code_make(&lit, l, 288);
            memset(l, 5, 30);
            code_make(&dist, l, 30);
        } else {
            const int nl = (int)take(&b, 5) + 257, nd = (int)take(&b, 5) + 1, nc = (int)take(&b, 4) + 4;
            if (nl > 286 || nd > 30) return false;
            for (int i = 0; i < nc; i++) l[ORDER[i]] = (Byte)take(&b, 3);
            code_make(&lit, l, 19);
            memset(l, 0, sizeof(l));
            for (int i = 0; i < nl + nd && !b.bad;) {
                const int s = code_read(&b, &lit);
                if (s < 0) return false;
                if (s < 16) { l[i++] = (Byte)s; continue; }
                if (s == 16 && !i) return false;
                const Byte v = s == 16 ? l[i - 1] : 0;
                int k = s == 16 ? 3 + (int)take(&b, 2) : s == 17 ? 3 + (int)take(&b, 3) : 11 + (int)take(&b, 7);
                if (i + k > nl + nd) return false;
                while (k--) l[i++] = v;
            }
            code_make(&dist, l + nl, nd);
            code_make(&lit, l, nl);
        }
        for (int s; (s = code_read(&b, &lit)) != 256;) {
            if (s < 0 || s > 285 || *work < 258 || !str_room(out, 258)) return false;
            if (s < 256) { out->p[out->n++] = (char)s; --*work; continue; }
            s -= 257;
            size_t k = LEN[s] + (s < 8 || s == 28 ? 0 : take(&b, (s - 4) / 4));
            const int d = code_read(&b, &dist);
            if (d < 0 || d > 29) return false;
            const size_t back = DIST[d] + (d < 4 ? 0 : take(&b, (d - 2) / 2));
            if (b.bad || back > out->n - start) return false;
            *work -= k;
            for (; k; k--, out->n++) out->p[out->n] = out->p[out->n - back];
        }
    }
    return !b.bad && !out->oom;
}

static bool unpack(const Byte *p, size_t n, FdStr *out, size_t *work) {
    const bool ok = inflate(p, n, out, work);
    if (!str_room(out, 0)) {
        free(out->p);
        *out = (FdStr){ .oom = true };
        return false;
    }
    out->p[out->n] = '\0'; /* also behind what is damaged: it is read as a string */
    return ok;
}

/* -------------------------------- zip ---------------------------------- */

static unsigned le(const Byte *p, int n) {
    unsigned v = 0;
    while (n--) v = v << 8 | p[n];
    return v;
}

/* The next file in the list at *at (0 = begin). */
static bool zip_next(Span z, size_t *at, Span *name, Span *data, unsigned *how) {
    if (!*at) {
        size_t i = len(z) < 22 ? 0 : len(z) - 22;
        const size_t end = i > 66000 ? i - 66000 : 0;
        while (i > end && memcmp(z.p + i, "PK\5\6", 4) != 0) i--;
        if (i <= end) return false;
        *at = le(z.p + i + 16, 4);
    }
    if (*at > len(z) || len(z) - *at < 46 || memcmp(z.p + *at, "PK\1\2", 4) != 0) return false;
    const Byte *const c = z.p + *at;
    const size_t nn = le(c + 28, 2), size = le(c + 20, 4), local = le(c + 42, 4);
    *at += 46 + nn + le(c + 30, 2) + le(c + 32, 2);
    if (*at > len(z)) return false;
    *name = (Span){ c + 46, c + 46 + nn };
    *data = NONE;
    *how = le(c + 10, 2);
    if (local < len(z) && len(z) - local >= 30 && !(le(c + 8, 2) & 1)) {
        const size_t from = local + 30 + le(z.p + local + 26, 2) + le(z.p + local + 28, 2);
        if (from <= len(z) && size <= len(z) - from) *data = (Span){ z.p + from, z.p + from + size };
    }
    return true;
}

static bool named(Span name, const char *want) {
    return len(name) == strlen(want) && strncasecmp((const char *)name.p, want, len(name)) == 0;
}

static bool begins(Span name, const char *want) {
    return len(name) >= strlen(want) && strncasecmp((const char *)name.p, want, strlen(want)) == 0;
}

static bool zip_open(Span data, unsigned how, FdStr *out, size_t *work) {
    if (how == 8) return unpack(data.p, len(data), out, work);
    if (how != 0) return false;
    if (len(data) > *work) { *work = 0; return false; }
    str_addn(out, (const char *)data.p, len(data));
    *work -= len(data);
    return !out->oom;
}

static bool zip_get(Span z, const char *want, FdStr *out, size_t *work) {
    Span name, data;
    unsigned how;
    for (size_t at = 0; *work > 46 && zip_next(z, &at, &name, &data, &how); *work -= 46)
        if (named(name, want)) return zip_open(data, how, out, work);
    return false;
}

/* -------------------------------- XML ---------------------------------- */

/* One tag after the other, by the name behind the colon; text = what was before it. */
typedef struct { const char *p; Span text, name, attr; bool close, self; } Xml;

static Span span(const char *p, const char *e) { return (Span){ (const Byte *)p, (const Byte *)e }; }

static bool xml_next(Xml *x) {
    for (;;) {
        const char *const at = x->p, *lt = at ? strchr(at, '<') : NULL, *end;
        if (!lt) return false;
        if (strncmp(lt, "<!--", 4) == 0) end = strstr(lt, "-->");
        else for (end = lt + 1; *end && *end != '>'; end++) /* a > may stand in quotes */
            if (*end == '"' || *end == '\'') { end = strchr(end + 1, *end); if (!end) return false; }
        if (!end || !*end) return false;
        x->p = strchr(end, '>') + 1;
        if (lt[1] == '!' || lt[1] == '?') continue;
        x->text = span(at, lt);
        x->close = lt[1] == '/';
        x->self = end[-1] == '/';
        const char *n = lt + 1 + x->close, *e = n + strcspn(n, " \t\r\n/>"), *colon = memchr(n, ':', (size_t)(e - n));
        x->name = span(colon ? colon + 1 : n, e);
        x->attr = span(e, end);
        return true;
    }
}

static bool tag(const Xml *x, const char *name) {
    return len(x->name) == strlen(name) && memcmp(x->name.p, name, len(x->name)) == 0;
}
static bool opens(const Xml *x, const char *name) { return !x->close && tag(x, name); }
static bool closes(const Xml *x, const char *name) { return (x->close || x->self) && tag(x, name); }

/* Over all that is in the tag that has just opened. */
static void xml_skip(Xml *x, const char *name) {
    for (int deep = !x->self; deep && xml_next(x);) if (tag(x, name) && !x->self) deep += x->close ? -1 : 1;
}

static void xml_text(FdStr *out, Span s) {
    static const struct { const char *name; char c; } E[] = { { "lt;", '<' }, { "gt;", '>' }, { "amp;", '&' },
                                                              { "quot;", '"' }, { "apos;", '\'' } };
    for (const char *p = (const char *)s.p, *const e = (const char *)s.e; p < e;) {
        if (*p != '&') {
            const uint32_t c = fd_utf8(&p);
            put(out, c == '\n' ? ' ' : c);
            continue;
        }
        const char *const semi = memchr(p, ';', (size_t)(e - p));
        if (semi && p[1] == '#') put(out, (uint32_t)strtoul(p + 2 + (p[2] == 'x'), NULL, p[2] == 'x' ? 16 : 10));
        for (size_t i = 0; semi && i < sizeof(E) / sizeof(E[0]); i++)
            if (strncmp(p + 1, E[i].name, strlen(E[i].name)) == 0) put(out, (Byte)E[i].c);
        p = semi ? semi + 1 : p + 1;
    }
}

/* The value of an attribute, "" = none. */
static const char *attr(const Xml *x, const char *name, char *b, size_t cap) {
    b[0] = '\0';
    for (const char *p = (const char *)x->attr.p, *const e = (const char *)x->attr.e; p < e;) {
        p += strspn(p, " \t\r\n/");
        const char *const n = p, *eq = memchr(p, '=', p < e ? (size_t)(e - p) : 0);
        if (!eq || eq + 1 >= e || (eq[1] != '"' && eq[1] != '\'')) break;
        const char *const v = eq + 2, *const end = memchr(v, eq[1], (size_t)(e - v));
        if (!end) break;
        const char *const colon = memchr(n, ':', (size_t)(eq - n)), *const own = colon ? colon + 1 : n;
        if ((size_t)(eq - own) == strlen(name) && strncmp(own, name, strlen(name)) == 0) {
            FdStr t = { 0 };
            xml_text(&t, span(v, end));
            snprintf(b, cap, "%s", t.p ? t.p : "");
            free(t.p);
            break;
        }
        p = end + 1;
    }
    return b;
}
