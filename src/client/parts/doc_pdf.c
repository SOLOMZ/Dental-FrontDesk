/* PDF: its objects, fonts, and lines of text from letters placed anywhere on a page.
 *
 * A part of fd_doc.c, which includes it: not compiled by itself. */

/* -------------------------------- PDF ---------------------------------- */

/* A PDF is a heap of numbered objects. They are found by looking through the
 * whole file for "12 0 obj", not by its table: that is often damaged, and a file
 * that was changed holds an object more than once: the last one counts. */
typedef struct { uint32_t no, seq; Span s; /* from its value on */ } Obj;
typedef struct { const Byte *at; uint32_t no, gen; Span raw, pack; } Place; /* in the order of the file: its stream, and
                                                                              its dictionary if others are packed in it */
typedef enum { OPEN, RC4, AES, AES_ONE /* one key for the whole file */ } Lock;

typedef struct { double a, b, c, d, e, f; } Mat;
typedef struct { uint32_t lo, hi, at; int n; } Map;   /* codes to letters, which lie in Font.text */
typedef struct { uint32_t lo, hi; double w; } Wide;
typedef struct {
    const Byte *id;
    bool   two;          /* codes of two bytes */
    bool   ucs;          /* and they are the letters themselves */
    double unit, other;  /* of the widths; of a letter without one */
    FdStr  map, wide, text; /* Map, Wide, uint32_t */
    uint32_t plain[256];
} Font;
typedef struct { float x, x1; uint32_t at; Byte n; bool gap; /* a blank follows */ } Glyph;
typedef struct { float x, x1, y, size; uint32_t from, n; Byte turn; } Seg; /* what is written in one go */
typedef struct { float x, y0, y1, all; Byte kind; } Edge; /* the side of something: */
enum { UP, FLAT, TEXT }; /* a line or a box; one that lies, x is y then; where a piece of text begins or ends */
typedef struct {
    Span   file;
    FdStr  objs;             /* Obj */
    FdStr  bufs[2000];       /* unpacked objects lie in these until the end */
    size_t n_bufs, work, visits;
    size_t looked;           /* bytes gone through to look things up */
    Font  *fonts[400];
    size_t n_fonts;
    FdStr  places;             /* Place */
    Span   lock;               /* what says how the file is protected */
    Byte   key[32];
    size_t nkey;
    Lock   lock_text, lock_data; /* of strings, of streams */
    FdStr *sheets;             /* FdSheet: pages that are pictures */
    FdStr  glyphs, segs, text; /* of this page: Glyph, Seg, uint32_t */
    FdStr  edges;              /* Edge */
    double pictures;           /* how much of the page they cover */
    float  end[3];             /* of the last letter: x, and from where to where it is high */
    bool   jump;               /* the next letter is put somewhere new */
    size_t seen, lost;       /* letters, and those that no table explains */
    int    page;
    FdStr *out;
} Pdf;


static bool blank(int c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
static bool regular(int c) { return !blank(c) && !strchr("()<>[]{}/%", c); }
static bool digit(int c) { return c >= '0' && c <= '9'; }

static Span token(Span *s) {
    for (; s->p < s->e && (blank(*s->p) || *s->p == '%'); s->p++)
        if (*s->p == '%') while (s->p + 1 < s->e && *s->p != '\n' && *s->p != '\r') s->p++;
    Span t = { s->p, s->p };
    if (t.p >= s->e) return NONE;
    const int c = *t.e++;
    if (c == '(') {
        for (int deep = 1; t.e < s->e && deep; t.e++) {
            if (*t.e == '\\') { if (t.e + 1 < s->e) t.e++; }
            else deep += *t.e == '(' ? 1 : *t.e == ')' ? -1 : 0;
        }
    } else if ((c == '<' || c == '>') && t.e < s->e && *t.e == c) t.e++;
    else if (c == '<') { while (t.e < s->e && *t.e++ != '>') {} }
    else if (c == '/' || regular(c)) while (t.e < s->e && regular(*t.e)) t.e++;
    s->p = t.e;
    return t;
}

static bool is(Span t, const char *what) { return len(t) == strlen(what) && memcmp(t.p, what, len(t)) == 0; }

static bool whole(Span t) {
    for (const Byte *p = t.p; p < t.e; p++) if (!digit(*p)) return false;
    return len(t) > 0 && len(t) < 10;
}

static double num(Span t) {
    char b[40];
    double v = 0, unit = 0;
    snprintf(b, sizeof(b), "%.*s", (int)(len(t) < 39 ? len(t) : 39), len(t) ? (const char *)t.p : "");
    const char *p = b;
    const bool minus = *p == '-';
    for (p += strspn(p, "+-"); digit(*p) || *p == '.'; p++) {
        if (*p == '.') unit = 1;
        else if (unit > 0) v += (*p - '0') * (unit /= 10);
        else v = v * 10 + (*p - '0');
    }
    return minus ? -v : v;
}

/* A whole value: a word, "12 0 R", or all between << and >> or [ and ]. */
static Span value(Span *s) {
    Span t = token(s);
    int deep = is(t, "<<") || is(t, "[");
    if (whole(t)) {
        Span more = *s;
        if (whole(token(&more)) && is(token(&more), "R")) { *s = more; t.e = more.p; }
    }
    while (deep) {
        const Span n = token(s);
        if (!len(n)) break;
        deep += is(n, "<<") || is(n, "[") ? 1 : is(n, ">>") || is(n, "]") ? -1 : 0;
        t.e = n.e;
    }
    return t;
}

static Span object(const Pdf *d, uint32_t no) { /* they are in order by now */
    size_t lo = 0, hi = ITEMS(Obj, d->objs);
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (ITEM(Obj, d->objs, mid).no <= no) lo = mid + 1; else hi = mid;
    }
    return lo && ITEM(Obj, d->objs, lo - 1).no == no ? ITEM(Obj, d->objs, lo - 1).s : NONE;
}

static bool tired(const Pdf *d) { return d->looked > MOST_LOOK || late(); }

static Span follow(Pdf *d, Span v) {
    for (int i = 0; i < 8 && len(v) > 4 && digit(*v.p) && v.e[-1] == 'R'; i++) {
        Span s = object(d, (uint32_t)num(token(&v)));
        v = tired(d) ? NONE : value(&s);
        d->looked += len(v);
    }
    return v;
}

static Span get(Pdf *d, Span dict, const char *key) {
    Span s = dict;
    if (tired(d) || !is(token(&s), "<<")) return NONE;
    for (;;) {
        const Byte *const from = s.p;
        const Span k = token(&s);
        if (!len(k) || is(k, ">>")) return NONE;
        if (*k.p != '/') continue;
        const Span v = value(&s);
        d->looked += (size_t)(s.p - from);
        if (len(k) == strlen(key) + 1 && memcmp(k.p + 1, key, len(k) - 1) == 0) return follow(d, v);
    }
}

static Span item(Pdf *d, Span list, int i) { /* of [ ... ] */
    Span s = list, v;
    if (!is(token(&s), "[")) return NONE;
    do { v = value(&s); if (!len(v) || is(v, "]")) return NONE; } while (i--);
    return follow(d, v);
}

static bool find(Span in, const char *what, const Byte **at) {
    *at = len(in) ? (const Byte *)memmem(in.p, len(in), what, strlen(what)) : NULL;
    return *at != NULL;
}

static const Place *place(const Pdf *d, const Byte *p) { /* the object that this lies in */
    size_t lo = 0, hi = ITEMS(Place, d->places);
    if (p < d->file.p || p >= d->file.e) return NULL;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (ITEM(Place, d->places, mid).at <= p) lo = mid + 1; else hi = mid;
    }
    return lo ? &ITEM(Place, d->places, lo - 1) : NULL;
}

/* The bytes behind a dictionary, still packed. */
static Span stream_find(Pdf *d, Span dict) {
    Span s = { dict.e, d->file.e };
    if (!is(token(&s), "stream")) return NONE;
    if (s.p < s.e && *s.p == '\r') s.p++;
    if (s.p < s.e && *s.p == '\n') s.p++;
    const double n = num(get(d, dict, "Length"));
    if (n >= 0 && n <= (double)len(s)) {
        Span after = { s.p + (size_t)n, s.e };
        const Span t = token(&after);
        if (len(t) >= 9 && memcmp(t.p, "endstream", 9) == 0) return (Span){ s.p, s.p + (size_t)n };
    }
    const Byte *end;
    return (Span){ s.p, find(s, "endstream", &end) ? end : s.e };
}

static int hex(int c) { return digit(c) ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

static void from_hex(Span s, FdStr *out) {
    int half = -1;
    for (const Byte *p = s.p; p < s.e && *p != '>'; p++) {
        const int h = hex(*p);
        if (h < 0) continue;
        if (half >= 0) str_addn(out, &(char){ (char)(half << 4 | h) }, 1);
        half = half >= 0 ? -1 : h;
    }
    if (half >= 0) str_addn(out, &(char){ (char)(half << 4) }, 1);
}

static void from_85(Span s, FdStr *out) {
    uint32_t v = 0;
    int n = 0;
    for (const Byte *p = s.p; p < s.e && *p != '~'; p++) {
        if (*p == 'z' && !n) { str_addn(out, "\0\0\0\0", 4); continue; }
        if (*p < '!' || *p > 'u') continue;
        v = v * 85 + (*p - 33u);
        if (++n < 5) continue;
        str_addn(out, (char[]){ (char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v }, 4);
        v = 0;
        n = 0;
    }
    for (int i = n; n > 1 && i < 5; i++) v = v * 85 + 84;
    if (n > 1) str_addn(out, (char[]){ (char)(v >> 24), (char)(v >> 16), (char)(v >> 8) }, (size_t)n - 1);
}

/* A string or a stream of a protected file, in place; returns how long it is then. */
static size_t unlock(const Pdf *d, Lock how, const Place *at, Byte *b, size_t n) {
    Byte key[64];
    size_t nk = d->nkey;
    if (how == OPEN || !at) return n;
    if (how == AES_ONE) memcpy(key, d->key, nk);
    else { /* each object has its own */
        const Byte id[] = { (Byte)at->no, (Byte)(at->no >> 8), (Byte)(at->no >> 16), (Byte)at->gen, (Byte)(at->gen >> 8) };
        fd_hash(FD_MD5, d->key, nk, id, sizeof(id), "sAlT", how == AES ? 4 : 0, key);
        nk = nk + 5 < 16 ? nk + 5 : 16;
    }
    if (how == RC4) { fd_rc4(key, nk, b, n); return n; }
    if (n < 32) return 0; /* the first block is where it starts from, the last one says what is too much */
    n &= ~(size_t)15;
    const Byte iv[16] = { b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15] };
    memmove(b, b + 16, n -= 16);
    fd_aes(key, nk, iv, b, n, 0);
    return b[n - 1] <= 16 ? n - b[n - 1] : n;
}

/* ponytail: LZW, of files from before 1997, is not unpacked: such a page is read as a picture. */
static bool stream(Pdf *d, Span dict, FdStr *out) {
    const Place *const at = place(d, dict.p);
    const Span raw = at ? at->raw : NONE, how = get(d, dict, "Filter");
    FdStr now = { 0 };
    if (len(raw) > d->work) { d->work = 0; return false; }
    d->work -= len(raw);
    str_addn(&now, (const char *)raw.p, len(raw));
    if (now.p && d->nkey && raw.p > dict.p) now.n = unlock(d, d->lock_data, at, (Byte *)now.p, now.n);
    for (int i = 0; i < 4; i++) {
        const Span f = len(how) && *how.p == '[' ? item(d, how, i) : i ? NONE : how;
        const Span s = span(now.p, now.p + now.n);
        FdStr to = { 0 };
        if (!len(f)) break;
        if (is(f, "/FlateDecode")) { /* 2 bytes in front say how; a damaged end is no reason to give up */
            const bool head = len(s) > 2 && (s.p[0] & 15) == 8 && (s.p[0] * 256 + s.p[1]) % 31 == 0;
            (void)unpack(s.p + 2 * head, len(s) - 2 * (size_t)head, &to, &d->work);
        } else if (is(f, "/ASCII85Decode")) from_85(s, &to);
        else if (is(f, "/ASCIIHexDecode")) from_hex(s, &to);
        else if (is(f, "/Crypt")) str_addn(&to, now.p, now.n);
        else { free(now.p); return false; }
        free(now.p);
        now = to;
    }
    str_addn(out, now.p ? now.p : "", now.n);
    free(now.p);
    return !out->oom;
}

static void add_obj(Pdf *d, uint32_t no, uint32_t seq, Span s) {
    const Obj o = { no, seq, s };
    str_addn(&d->objs, (const char *)&o, sizeof(o));
}

static int by_no(const void *a, const void *b) {
    const Obj *x = (const Obj *)a, *y = (const Obj *)b;
    return x->no != y->no ? (x->no < y->no ? -1 : 1) : (x->seq > y->seq) - (x->seq < y->seq);
}

/* Objects can be packed together into the stream of another one. */
static void add_packed(Pdf *d, uint32_t seq, Span dict) {
    if (d->n_bufs == sizeof(d->bufs) / sizeof(d->bufs[0])) return;
    FdStr *const b = &d->bufs[d->n_bufs];
    const double first = num(get(d, dict, "First"));
    if (!stream(d, dict, b) || first < 0 || first > (double)b->n) { free(b->p); *b = (FdStr){ 0 }; return; }
    d->n_bufs++;
    Span s = span(b->p, b->p + (size_t)first);
    for (;;) {
        const Span no = token(&s), at = token(&s);
        if (!whole(no) || !whole(at)) break;
        const size_t from = (size_t)first + (size_t)num(at);
        if (from < b->n) add_obj(d, (uint32_t)num(no), seq, span(b->p + from, b->p + b->n));
    }
}

static void scan(Pdf *d) {
    Span s = d->file;
    for (const Byte *at; find(s, "obj", &at);) {
        const Byte *p = at, *no;
        s.p = at + 3;
        while (p > d->file.p && blank(p[-1])) p--;
        const Byte *const gen = p;
        while (p > d->file.p && digit(p[-1])) p--;
        const Byte *const gen0 = p;
        if (p == gen || p == d->file.p || !blank(p[-1])) continue;
        while (p > d->file.p && blank(p[-1])) p--;
        no = p;
        while (p > d->file.p && digit(p[-1])) p--;
        const Span id = { p, no };
        if (!whole(id)) continue;
        const uint32_t seq = (uint32_t)ITEMS(Place, d->places);
        Place here = { p, (uint32_t)num(id), (uint32_t)num((Span){ gen0, gen }), NONE, NONE };
        add_obj(d, here.no, seq, s);
        Span more = s;
        const Span dict = value(&more);
        d->looked += len(dict);
        if (!len(dict) || tired(d)) return;
        if (is(token(&(Span){ dict.p, dict.e }), "<<")) {
            here.raw = stream_find(d, dict);
            s.p = len(here.raw) ? here.raw.e : dict.e; /* what is in a stream is no object of ours */
            const Span type = len(here.raw) ? get(d, dict, "Type") : NONE;
            if (is(type, "/ObjStm")) here.pack = dict;
            if (is(type, "/XRef")) d->lock = dict;
        }
        str_addn(&d->places, (const char *)&here, sizeof(here));
    }
}

static void str_bytes(Span v, FdStr *out) { /* (text\051) or <0A1B> */
    if (!len(v)) return;
    if (*v.p == '<') { from_hex((Span){ v.p + 1, v.e }, out); return; }
    for (const Byte *p = v.p + 1; p + 1 < v.e; p++) {
        char c = (char)*p;
        if (c == '\\' && p + 2 < v.e) {
            static const char FROM[] = "nrtbf", TO[] = "\n\r\t\b\f";
            const char *at = memchr(FROM, *++p, 5);
            if (*p >= '0' && *p <= '7') {
                int o = 0;
                for (int i = 0; i < 3 && p + 1 < v.e && *p >= '0' && *p <= '7'; i++) o = o * 8 + *p++ - '0';
                p--;
                c = (char)o;
            } else if (*p == '\n' || *p == '\r') {
                if (*p == '\r' && p[1] == '\n') p++;
                continue;
            } else c = at ? TO[at - FROM] : (char)*p;
        }
        str_addn(out, &c, 1);
    }
}

/* The key of a protected file, from its password (ISO 32000-2, 7.6.4). */
static bool key_old(Pdf *d, Span how, const Byte *pw, size_t npw, Span id, int r) { /* until 2008 */
    static const Byte PAD[33] = "\x28\xBF\x4E\x5E\x4E\x75\x8A\x41\x64\x00\x4E\x56\xFF\xFA\x01\x08"
                                "\x2E\x2E\x00\xB6\xD0\x68\x3E\x80\x2F\x0C\xA9\xFE\x64\x53\x69\x7A";
    FdStr o = { 0 }, u = { 0 }, first = { 0 };
    Byte pad[32], h[64], try[64];
    str_bytes(get(d, how, "O"), &o);
    str_bytes(get(d, how, "U"), &u);
    str_bytes(id, &first);
    bool ok = o.n >= 32 && u.n >= 16;
    const double bits = num(get(d, how, "Length"));
    d->nkey = r < 3 || bits < 40 || bits > 128 ? 5 : (size_t)bits / 8;
    if (d->lock_data == AES) d->nkey = 16;
    if (npw > 32) npw = 32;
    for (int owner = 0; ok && owner < 2; owner++) {
        memcpy(pad, pw, npw);
        memcpy(pad + npw, PAD, 32 - npw);
        if (owner) { /* the owner's one hides the other */
            Byte k[64], x[16];
            fd_hash(FD_MD5, pad, 32, NULL, 0, NULL, 0, k);
            for (int i = 0; r > 2 && i < 50; i++) fd_hash(FD_MD5, k, 16, NULL, 0, NULL, 0, k);
            memcpy(pad, o.p, 32);
            for (int i = r > 2 ? 19 : 0; i >= 0; i--) {
                for (size_t j = 0; j < d->nkey; j++) x[j] = (Byte)(k[j] ^ i);
                fd_rc4(x, d->nkey, pad, 32);
            }
        }
        const double pn = num(get(d, how, "P"));
        const uint32_t p = (uint32_t)(int64_t)pn;
        FdStr all = { 0 };
        str_addn(&all, (const char *)pad, 32);
        str_addn(&all, o.p, 32);
        str_addn(&all, (char[]){ (char)p, (char)(p >> 8), (char)(p >> 16), (char)(p >> 24) }, 4);
        str_addn(&all, first.p, first.n);
        if (r > 3 && is(get(d, how, "EncryptMetadata"), "false")) str_addn(&all, "\xFF\xFF\xFF\xFF", 4);
        fd_hash(FD_MD5, all.p, all.n, NULL, 0, NULL, 0, h);
        free(all.p);
        for (int i = 0; r > 2 && i < 50; i++) fd_hash(FD_MD5, h, d->nkey, NULL, 0, NULL, 0, h);
        memcpy(d->key, h, d->nkey);
        if (r > 2) fd_hash(FD_MD5, PAD, 32, first.p, first.n, NULL, 0, try); else memcpy(try, PAD, 32);
        for (int i = 0; i < (r > 2 ? 20 : 1); i++) {
            Byte x[16];
            for (size_t j = 0; j < d->nkey; j++) x[j] = (Byte)(d->key[j] ^ i);
            fd_rc4(x, d->nkey, try, r > 2 ? 16 : 32);
        }
        if (memcmp(try, u.p, 16) == 0) break;
        ok = !owner;
    }
    free(o.p); free(u.p); free(first.p);
    if (!ok) d->nkey = 0;
    return ok;
}

static void hash_new(const Byte *pw, size_t npw, const char *salt, const char *u, size_t nu, int r, Byte out[64]) {
    fd_hash(FD_SHA256, pw, npw, salt, 8, u, nu, out);
    size_t n = 32;
    for (int i = 0, last = 0; r > 5 && (i < 64 || last > i - 32); i++) {
        Byte k[64 * (127 + 64 + 48)];
        const size_t one = npw + n + nu;
        memcpy(k, pw, npw);
        memcpy(k + npw, out, n);
        if (nu) memcpy(k + npw + n, u, nu);
        for (size_t j = 1; j < 64; j++) memcpy(k + j * one, k, one);
        Byte key[32];
        memcpy(key, out, 32);
        fd_aes(key, 16, key + 16, k, 64 * one, 1);
        unsigned sum = 0;
        for (int j = 0; j < 16; j++) sum += k[j];
        n = 32 + 16 * (sum % 3);
        fd_hash((FdHash)n, k, 64 * one, NULL, 0, NULL, 0, out);
        last = k[64 * one - 1];
    }
}

static bool key_new(Pdf *d, Span how, const Byte *pw, size_t npw, int r) {
    FdStr o = { 0 }, u = { 0 }, oe = { 0 }, ue = { 0 };
    static const Byte ZERO[16] = { 0 };
    Byte h[64];
    str_bytes(get(d, how, "O"), &o);
    str_bytes(get(d, how, "U"), &u);
    str_bytes(get(d, how, "OE"), &oe);
    str_bytes(get(d, how, "UE"), &ue);
    bool ok = o.n >= 48 && u.n >= 48 && oe.n >= 32 && ue.n >= 32;
    if (npw > 127) npw = 127;
    for (int owner = 0; ok && owner < 2; owner++) {
        const char *const x = owner ? o.p : u.p;
        const size_t nu = owner ? 48 : 0;
        hash_new(pw, npw, x + 32, u.p, nu, r, h);
        if (memcmp(h, x, 32) == 0) {
            hash_new(pw, npw, x + 40, u.p, nu, r, h);
            memcpy(d->key, owner ? oe.p : ue.p, 32);
            fd_aes(h, 32, ZERO, d->key, 32, 0);
            d->nkey = 32;
            break;
        }
        ok = !owner;
    }
    free(o.p); free(u.p); free(oe.p); free(ue.p);
    return ok;
}

static Lock lock_of(Pdf *d, Span how, const char *which) {
    char name[60];
    const Span f = get(d, how, which);
    snprintf(name, sizeof(name), "%.*s", len(f) > 1 && len(f) < 60 ? (int)len(f) - 1 : 0, len(f) ? (const char *)f.p + 1 : "");
    const Span m = get(d, get(d, get(d, how, "CF"), name), "CFM");
    return is(m, "/V2") ? RC4 : is(m, "/AESV2") ? AES : is(m, "/AESV3") ? AES_ONE : OPEN;
}

/* Is it open now? Most protected files need no password to be read, only to be printed. */
static bool open_up(Pdf *d, const char *password, char *why, size_t cap) {
    Span at = d->file, end = d->lock;
    for (const Byte *t; find(at, "trailer", &t);) {
        at.p = t + 7;
        Span s = at;
        const Span v = value(&s);
        d->looked += len(v);
        if (tired(d)) break;
        if (len(get(d, v, "Encrypt"))) end = v;
    }
    const Span how = get(d, end, "Encrypt");
    if (!len(how)) return true;
    const int v = (int)num(get(d, how, "V")), r = (int)num(get(d, how, "R"));
    d->lock_text = d->lock_data = v < 4 ? RC4 : OPEN;
    if (v >= 4) { d->lock_text = lock_of(d, how, "StrF"); d->lock_data = lock_of(d, how, "StmF"); }
    if (!is(get(d, how, "Filter"), "/Standard") || v < 1 || v == 3 || v > 5 || r < 2 || r > 6) {
        snprintf(why, cap, "it is protected in a way that only the program that made it can open");
        return false;
    }
    const Span id = item(d, get(d, end, "ID"), 0);
    for (int i = 0; i < 2; i++) {
        const Byte *const pw = (const Byte *)(i ? password : "");
        const size_t n = strlen((const char *)pw);
        if (r < 5 ? key_old(d, how, pw, n, id, r) : key_new(d, how, pw, n, r)) return true;
        if (!password[0]) break;
    }
    snprintf(why, cap, "%s", password[0] ? "the password is wrong. Ask the user" : NEEDS_PASSWORD);
    return false;
}

/* ------------------------------- fonts --------------------------------- */

/* Adobe's own, where it differs from Latin-1 and is used */
static const uint16_t ADOBE[][2] = { { 0x27, 0x2019 }, { 0x60, 0x2018 }, { 0xA4, 0x2044 }, { 0xA9, 0x27 }, { 0xAA, 0x201C },
    { 0xAC, 0x2039 }, { 0xAD, 0x203A }, { 0xAE, 0xFB01 }, { 0xAF, 0xFB02 }, { 0xB1, 0x2013 }, { 0xB2, 0x2020 },
    { 0xB3, 0x2021 }, { 0xB7, 0x2022 }, { 0xB8, 0x201A }, { 0xB9, 0x201E }, { 0xBA, 0x201D }, { 0xBC, 0x2026 },
    { 0xBD, 0x2030 }, { 0xD0, 0x2014 }, { 0xE1, 0xC6 }, { 0xE8, 0x141 }, { 0xE9, 0xD8 }, { 0xEA, 0x152 }, { 0xF1, 0xE6 },
    { 0xF5, 0x131 }, { 0xF8, 0x142 }, { 0xF9, 0xF8 }, { 0xFA, 0x153 }, { 0xFB, 0xDF } };

/* The names of letters, in the order of their codes. */
static const struct { uint16_t from; const char *names; } NAMES[] = {
    { 0x20, "space exclam quotedbl numbersign dollar percent ampersand quotesingle parenleft parenright asterisk plus "
            "comma hyphen period slash zero one two three four five six seven eight nine colon semicolon less equal "
            "greater question at" },
    { 0x5B, "bracketleft backslash bracketright asciicircum underscore grave" },
    { 0x7B, "braceleft bar braceright asciitilde" },
    { 0xA0, "nbspace exclamdown cent sterling currency yen brokenbar section dieresis copyright ordfeminine "
            "guillemotleft logicalnot sfthyphen registered macron degree plusminus twosuperior threesuperior acute mu "
            "paragraph periodcentered cedilla onesuperior ordmasculine guillemotright onequarter onehalf threequarters "
            "questiondown Agrave Aacute Acircumflex Atilde Adieresis Aring AE Ccedilla Egrave Eacute Ecircumflex "
            "Edieresis Igrave Iacute Icircumflex Idieresis Eth Ntilde Ograve Oacute Ocircumflex Otilde Odieresis "
            "multiply Oslash Ugrave Uacute Ucircumflex Udieresis Yacute Thorn germandbls agrave aacute acircumflex "
            "atilde adieresis aring ae ccedilla egrave eacute ecircumflex edieresis igrave iacute icircumflex "
            "idieresis eth ntilde ograve oacute ocircumflex otilde odieresis divide oslash ugrave uacute ucircumflex "
            "udieresis yacute thorn ydieresis" },
    { 0x391, "Alpha Beta Gamma Delta Epsilon Zeta Eta Theta Iota Kappa Lambda Mu Nu Xi Omicron Pi Rho . Sigma Tau "
             "Upsilon Phi Chi Psi Omega" },
    { 0x3B1, "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda . nu xi omicron pi rho sigma1 sigma tau "
             "upsilon phi chi psi omega" },
    { 0xFB00, "ff fi fl ffi ffl" }, { 0xFB00, "f_f f_i f_l f_f_i f_f_l" }, { 0x2013, "endash emdash" },
    { 0x2018, "quoteleft quoteright quotesinglbase . quotedblleft quotedblright quotedblbase . dagger daggerdbl bullet" },
    { 0x2039, "guilsinglleft guilsinglright" }, { 0x2026, "ellipsis" }, { 0x2030, "perthousand" }, { 0x20AC, "Euro" },
    { 0x2122, "trademark" }, { 0x2212, "minus" }, { 0x2044, "fraction" }, { 0x192, "florin" }, { 0x152, "OE oe" },
    { 0x160, "Scaron scaron" }, { 0x17D, "Zcaron zcaron" }, { 0x178, "Ydieresis" }, { 0x131, "dotlessi" },
    { 0x141, "Lslash lslash" }, { 0x2C6, "circumflex caron" }, { 0x2DC, "tilde" }, { 0x2264, "lessequal greaterequal" },
    { 0x2260, "notequal" }, { 0x2248, "approxequal" }, { 0x221E, "infinity" }, { 0x25A0, "filledbox" },
    { 0x2190, "arrowleft arrowup arrowright arrowdown" } };

static uint32_t by_name(Span n) { /* "eacute", "uni0639", "u1F9B7", "a.alt"; 0 = unknown */
    const Byte *dot = memchr(n.p, '.', len(n));
    if (dot && dot > n.p) n.e = dot;
    if (len(n) == 1) return *n.p;
    char b[24];
    if (!len(n) || len(n) >= sizeof(b)) return 0;
    memcpy(b, n.p, len(n));
    b[len(n)] = '\0';
    const size_t skip = strncmp(b, "uni", 3) == 0 ? 3 : b[0] == 'u' ? 1 : 0;
    if (skip && strlen(b + skip) >= 4 && strspn(b + skip, "0123456789ABCDEF") == strlen(b + skip))
        return (uint32_t)strtoul(skip == 3 ? (b[7] = '\0', b + 3) : b + 1, NULL, 16);
    if (strncmp(b, "afii574", 7) == 0) return (uint32_t)strtoul(b + 4, NULL, 10) - 55840; /* Arabic */
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) {
        uint32_t c = NAMES[i].from;
        for (const char *p = NAMES[i].names; *p; c++) {
            const size_t l = strcspn(p, " ");
            if (l == len(n) && memcmp(p, b, l) == 0) return c;
            p += l + (p[l] == ' ');
        }
    }
    return 0;
}

static uint32_t code_of(const FdStr *b) { /* up to 4 bytes */
    uint32_t v = 0;
    for (size_t i = 0; i < b->n && i < 4; i++) v = v << 8 | (Byte)b->p[i];
    return v;
}

static void add_map(Font *f, uint32_t lo, uint32_t hi, const FdStr *to) { /* to: UTF-16, the high byte first */
    Map m = { lo, hi, (uint32_t)ITEMS(uint32_t, f->text), 0 };
    for (size_t i = 0; i + 1 < to->n && m.n < 16; i += 2, m.n++) {
        uint32_t c = (uint32_t)(Byte)to->p[i] << 8 | (Byte)to->p[i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < to->n) {
            c = 0x10000 + ((c - 0xD800) << 10) + (((uint32_t)(Byte)to->p[i + 2] << 8 | (Byte)to->p[i + 3]) - 0xDC00);
            i += 2;
        }
        str_addn(&f->text, (const char *)&c, sizeof(c));
    }
    if (to->n == 1) { /* against the rules, but seen */
        str_addn(&f->text, (const char *)&(uint32_t){ (Byte)to->p[0] }, sizeof(uint32_t));
        m.n = 1;
    }
    if (m.n && lo <= hi) str_addn(&f->map, (const char *)&m, sizeof(m));
}

static int by_lo(const void *a, const void *b) { /* Map and Wide */
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; /* it stands first in both */
    return (x > y) - (x < y);
}

static void read_map(const FdStr *cmap, Font *f) { /* "ToUnicode" */
    Span s = span(cmap->p, cmap->p + cmap->n);
    FdStr lo = { 0 }, hi = { 0 }, to = { 0 };
    for (int kind = 0;;) {
        Span t = token(&s);
        if (!len(t)) break;
        if (is(t, "beginbfchar") || is(t, "beginbfrange")) { kind = is(t, "beginbfchar") ? 1 : 2; continue; }
        if (*t.p != '<' || is(t, "<<")) { if (*t.p == 'e') kind = 0; continue; }
        if (!kind) continue;
        lo.n = hi.n = to.n = 0;
        str_bytes(t, &lo);
        if (kind == 2) str_bytes(token(&s), &hi);
        const uint32_t from = code_of(&lo), end = kind == 2 ? code_of(&hi) : from;
        t = value(&s);
        if (!is(token(&(Span){ t.p, t.e }), "[")) { str_bytes(t, &to); add_map(f, from, end, &to); continue; }
        Span list = { t.p + 1, t.e };
        for (uint32_t c = from; c <= end; c++) {
            const Span one = token(&list);
            if (!len(one) || *one.p != '<') break;
            to.n = 0;
            str_bytes(one, &to);
            add_map(f, c, c, &to);
        }
    }
    free(lo.p); free(hi.p); free(to.p);
    if (f->map.p) qsort(f->map.p, ITEMS(Map, f->map), sizeof(Map), by_lo);
}

/* Helvetica, from the blank on: for the fonts that every reader has, files leave the widths out. */
static const uint16_t HELV[95] = { 278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278, 556,
    556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611, 778,
    722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469,
    556, 333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556,
    500, 722, 500, 500, 500, 334, 260, 334, 584 };

static void add_wide(Font *f, uint32_t lo, uint32_t hi, double w) {
    str_addn(&f->wide, (const char *)&(Wide){ lo, hi, w }, sizeof(Wide));
}

static void font_plain(Pdf *d, Span dict, Font *f) {
    const Span enc = get(d, dict, "Encoding"), base = len(enc) && *enc.p == '/' ? enc : get(d, enc, "BaseEncoding");
    const Span face = get(d, dict, "BaseFont");
    const Byte *at;
    const bool mac = is(base, "/MacRomanEncoding"), dings = find(face, "Dingbats", &at);
    for (uint32_t c = 0; c < 256; c++)
        f->plain[c] = c < 32 ? 0 : dings ? (c == '4' || c == '3' ? 0x2714 : c >= '5' && c <= '8' ? 0x2718 : 0x2022)
                      : mac && c >= 128 ? MAC[c - 128] : c >= 128 && c < 160 ? CP1252[c - 128] : c;
    if (!len(base) && !is(get(d, dict, "Subtype"), "/TrueType") && !dings)
        for (size_t i = 0; i < sizeof(ADOBE) / sizeof(ADOBE[0]); i++) f->plain[ADOBE[i][0]] = ADOBE[i][1];
    Span diff = get(d, enc, "Differences");
    uint32_t c = 0;
    for (token(&diff); len(diff);) { /* [ 32 /space 65 /A /B ] */
        const Span t = token(&diff);
        if (!len(t)) break;
        if (digit(*t.p)) c = (uint32_t)num(t);
        else if (*t.p == '/' && c < 256) f->plain[c++] = by_name((Span){ t.p + 1, t.e });
    }
    Span wide = get(d, dict, "Widths");
    const uint32_t first = (uint32_t)num(get(d, dict, "FirstChar")) & 0xFF;
    if (is(token(&wide), "[")) {
        for (uint32_t i = first; i < 256; i++) {
            const Span w = value(&wide);
            if (!len(w) || is(w, "]")) break;
            add_wide(f, i, i, num(follow(d, w)));
        }
        f->other = num(get(d, get(d, dict, "FontDescriptor"), "MissingWidth"));
    } else {
        const bool even = find(face, "Courier", &at);
        for (uint32_t i = 0; i < 95; i++) add_wide(f, 32 + i, 32 + i, even ? 600 : HELV[i]);
        f->other = even ? 600 : 556;
    }
}

static void font_wide(Pdf *d, Span dict, Font *f) {
    const Span enc = get(d, dict, "Encoding"), own = item(d, get(d, dict, "DescendantFonts"), 0);
    const Byte *at;
    f->two = true;
    f->ucs = find(enc, "UCS2", &at) || find(enc, "UTF16", &at);
    const Span other = get(d, own, "DW");
    f->other = len(other) ? num(other) : 1000;
    Span w = get(d, own, "W");
    for (token(&w); len(w);) { /* [ 3 [ 278 556 ] 20 30 600 ] */
        const uint32_t lo = (uint32_t)num(token(&w));
        Span next = value(&w);
        if (!len(next) || is(next, "]")) break;
        next = follow(d, next);
        if (!len(next)) continue; /* there is no such object */
        if (*next.p != '[') { const uint32_t hi = (uint32_t)num(next); add_wide(f, lo, hi, num(value(&w))); continue; }
        token(&next);
        for (uint32_t c = lo; len(next); c++) {
            const Span v = token(&next);
            if (!len(v) || is(v, "]")) break;
            add_wide(f, c, c, num(v));
        }
    }
    if (f->wide.p) qsort(f->wide.p, ITEMS(Wide, f->wide), sizeof(Wide), by_lo);
}

static Font *font(Pdf *d, Span dict) {
    for (size_t i = 0; i < d->n_fonts; i++) if (d->fonts[i]->id == dict.p) return d->fonts[i];
    if (!len(dict) || d->n_fonts == sizeof(d->fonts) / sizeof(d->fonts[0])) return NULL;
    Font *f = (Font *)calloc(1, sizeof(*f));
    if (!f) return NULL;
    d->fonts[d->n_fonts++] = f;
    f->id = dict.p;
    f->unit = 0.001;
    const Span kind = get(d, dict, "Subtype"), map = get(d, dict, "ToUnicode");
    if (is(kind, "/Type3")) f->unit = fabs(num(item(d, get(d, dict, "FontMatrix"), 0)));
    if (is(kind, "/Type0")) font_wide(d, dict, f); else font_plain(d, dict, f);
    FdStr cmap = { 0 };
    if (len(map) && *map.p == '<' && stream(d, map, &cmap)) read_map(&cmap, f);
    free(cmap.p);
    return f;
}

/* What a code stands for; 0 = nobody knows. */
static int letters(const Font *f, uint32_t code, uint32_t to[16]) {
    size_t lo = 0, hi = ITEMS(Map, f->map);
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (ITEM(Map, f->map, mid).lo <= code) lo = mid + 1; else hi = mid;
    }
    for (size_t i = lo; i > 0 && i + 4 > lo; i--) {
        const Map *m = &ITEM(Map, f->map, i - 1);
        if (code > m->hi) continue;
        memcpy(to, &ITEM(uint32_t, f->text, m->at), (size_t)m->n * sizeof(*to));
        to[m->n - 1] += code - m->lo;
        return m->n;
    }
    to[0] = !f->two ? f->plain[code & 255] : f->ucs ? code : 0;
    return to[0] != 0;
}

static double width(const Font *f, uint32_t code) {
    size_t lo = 0, hi = ITEMS(Wide, f->wide);
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (ITEM(Wide, f->wide, mid).lo <= code) lo = mid + 1; else hi = mid;
    }
    return (lo && ITEM(Wide, f->wide, lo - 1).hi >= code ? ITEM(Wide, f->wide, lo - 1).w : f->other) * f->unit;
}

/* ------------------------------ on the page ---------------------------- */

typedef struct {
    Mat ctm;
    Font *font;
    double size, gap, word, wide, lead, rise;
} Gs;

static const Mat UNIT = { 1, 0, 0, 1, 0, 0 };

static Mat mul(Mat m, Mat n) {
    return (Mat){ m.a * n.a + m.b * n.c, m.a * n.b + m.b * n.d, m.c * n.a + m.d * n.c, m.c * n.b + m.d * n.d,
                  m.e * n.a + m.f * n.c + n.e, m.e * n.b + m.f * n.d + n.f };
}

static Mat matrix(Pdf *d, Span list) {
    double v[6];
    for (int i = 0; i < 6; i++) {
        const Span t = item(d, list, i);
        if (!len(t)) return UNIT;
        v[i] = num(t);
    }
    return (Mat){ v[0], v[1], v[2], v[3], v[4], v[5] };
}

/* One letter, at the place where it lands. It goes on with what was written
 * before it, or begins something new. */
static void glyph(Pdf *d, Mat m, double w, double size, const uint32_t *c, int n) {
    const bool up = fabs(m.b) > fabs(m.a);
    const Byte turn = up ? (m.b > 0 ? 1 : 3) : m.a < 0 ? 2 : 0; /* text can run upwards */
    const float x = (float)(turn == 0 ? m.e : turn == 1 ? m.f : turn == 2 ? -m.e : -m.f);
    const float y = (float)(turn == 0 ? m.f : turn == 1 ? -m.e : turn == 2 ? -m.f : m.e);
    const float x1 = x + (float)(w * hypot(m.a, m.b)), high = (float)(hypot(m.c, m.d) * fabs(size));
    Seg *s = d->segs.n ? &ITEM(Seg, d->segs, ITEMS(Seg, d->segs) - 1) : NULL;
    if (!(fabsf(x) < 1e6f && fabsf(y) < 1e6f && fabsf(x1 - x) < 1e5f && high > 0.01f && high < 1e5f)) return;
    if (s && (s->turn != turn || fabsf(y - s->y) > 0.15f * high || x < s->x1 - 0.3f * high || x > s->x1 + high)) s = NULL;
    if (n == 1 && (c[0] == ' ' || c[0] == 0xA0)) {
        if (s) { ITEM(Glyph, d->glyphs, ITEMS(Glyph, d->glyphs) - 1).gap = true; s->x1 = x1 > s->x1 ? x1 : s->x1; }
        return;
    }
    if (ITEMS(Glyph, d->glyphs) > 400000) return;
    d->seen++;
    d->lost += n == 0;
    if (d->jump && ITEMS(Edge, d->edges) < 60000) { /* where cells begin and end, also without lines around them */
        const Edge at[2] = { { x, y - 0.1f * high, y + 0.8f * high, 0, TEXT }, { d->end[0], d->end[1], d->end[2], 0, TEXT } };
        str_addn(&d->edges, (const char *)at, sizeof(at));
    }
    d->jump = false;
    d->end[0] = x1;
    d->end[1] = y - 0.1f * high;
    d->end[2] = y + 0.8f * high;
    const Glyph g = { x, x1, (uint32_t)ITEMS(uint32_t, d->text), (Byte)(n ? n : 1), false };
    if (!s) {
        const Seg one = { x, x1, y, high, (uint32_t)ITEMS(Glyph, d->glyphs), 0, turn };
        str_addn(&d->segs, (const char *)&one, sizeof(one));
        if (d->segs.oom) return;
        s = &ITEM(Seg, d->segs, ITEMS(Seg, d->segs) - 1);
    }
    s->n++;
    s->x1 = x1 > s->x1 ? x1 : s->x1;
    str_addn(&d->glyphs, (const char *)&g, sizeof(g));
    str_addn(&d->text, n ? (const char *)c : (const char *)&(uint32_t){ 0xFFFD }, (size_t)g.n * sizeof(*c));
}

static void along(Mat *tm, double x, double y) {
    tm->e += x * tm->a + y * tm->c;
    tm->f += x * tm->b + y * tm->d;
}

static void draw(Pdf *d, const Gs *g, Mat *tm, Span v, FdStr *b) {
    b->n = 0;
    str_bytes(v, b);
    const size_t step = g->font && g->font->two ? 2 : 1;
    for (size_t i = 0; g->font && i + step <= b->n; i += step) {
        const uint32_t code = step == 2 ? (uint32_t)(Byte)b->p[i] << 8 | (Byte)b->p[i + 1] : (Byte)b->p[i];
        uint32_t to[16];
        const int n = letters(g->font, code, to);
        const double w = width(g->font, code) * g->size;
        Mat at = *tm;
        along(&at, 0, g->rise);
        glyph(d, mul(at, g->ctm), (w + (g->gap > 0 ? g->gap : 0)) * g->wide, g->size, to, n);
        along(tm, (w + g->gap + (code == 32 && step == 1 ? g->word : 0)) * g->wide, 0);
    }
}

static void edge(Pdf *d, Mat m, const double at[4]) { /* straight up or straight across, else it is no table's */
    const float x = (float)(at[0] * m.a + at[1] * m.c + m.e), y = (float)(at[0] * m.b + at[1] * m.d + m.f);
    const float x1 = (float)(at[2] * m.a + at[3] * m.c + m.e), y1 = (float)(at[2] * m.b + at[3] * m.d + m.f);
    const bool flat = fabsf(y - y1) < 0.5f;
    if (flat == (fabsf(x - x1) < 0.5f) || ITEMS(Edge, d->edges) > 60000) return;
    const Edge e = flat ? (Edge){ y, fminf(x, x1), fmaxf(x, x1), 0, FLAT } : (Edge){ x, fminf(y, y1), fmaxf(y, y1), 0, UP };
    str_addn(&d->edges, (const char *)&e, sizeof(e));
}

static void run(Pdf *d, Span s, Span res, const Gs *start, int deep) {
    Gs g = *start, kept[28];
    Mat tm = UNIT, line = UNIT;
    Span arg[6];
    struct { Span name; Font *font; } had[8] = { 0 };
    size_t n_had = 0;
    double pen[2] = { 0, 0 };
    int n = 0, n_kept = 0;
    bool ends = true; /* there is an EI ahead */
    FdStr b = { 0 };
#define NUM(i) num(arg[n - (i)]) /* the i-th from the end */
    while (s.p < s.e && !d->text.oom && !late()) {
        const Span v = value(&s);
        if (!len(v)) break;
        if (digit(*v.p) || strchr("+-./(<[", *v.p)) {
            if (n == 6) memmove(arg, arg + 1, sizeof(arg) - sizeof(arg[0]));
            arg[n < 6 ? n++ : 5] = v;
            continue;
        }
        if (is(v, "q")) { if (n_kept < 28) kept[n_kept] = g; n_kept++; }
        else if (is(v, "Q")) { if (n_kept && --n_kept < 28) g = kept[n_kept]; }
        else if (is(v, "cm") && n == 6) g.ctm = mul((Mat){ NUM(6), NUM(5), NUM(4), NUM(3), NUM(2), NUM(1) }, g.ctm);
        else if (is(v, "BT")) { tm = line = UNIT; d->jump = true; }
        else if (is(v, "Tm") && n == 6) {
            tm = line = (Mat){ NUM(6), NUM(5), NUM(4), NUM(3), NUM(2), NUM(1) };
            d->jump = true;
        }
        else if ((is(v, "Td") || is(v, "TD")) && n >= 2) {
            along(&line, NUM(2), NUM(1));
            tm = line;
            d->jump = true;
            if (is(v, "TD")) g.lead = -NUM(1);
        } else if (is(v, "Tf") && n >= 2) {
            const Span want = arg[n - 2];
            size_t k = 0;
            while (k < 8 && !(len(had[k].name) == len(want) && memcmp(had[k].name.p, want.p, len(want)) == 0)) k++;
            if (k == 8) { /* text changes its font all the time: looked up once */
                char name[100];
                snprintf(name, sizeof(name), "%.*s", len(want) < 99 ? (int)len(want) - 1 : 98, (const char *)want.p + 1);
                k = n_had++ % 8;
                had[k].font = font(d, get(d, get(d, res, "Font"), name));
                had[k].name = want;
            }
            g.font = had[k].font;
            g.size = NUM(1);
        } else if (is(v, "Tc") && n) g.gap = NUM(1);
        else if (is(v, "Tw") && n) g.word = NUM(1);
        else if (is(v, "Tz") && n) g.wide = NUM(1) / 100;
        else if (is(v, "TL") && n) g.lead = NUM(1);
        else if (is(v, "Ts") && n) g.rise = NUM(1);
        else if (is(v, "Tj") && n) draw(d, &g, &tm, arg[n - 1], &b);
        else if (is(v, "TJ") && n) {
            Span list = arg[n - 1];
            for (token(&list); len(list);) {
                const Span t = token(&list);
                if (!len(t)) break;
                if (*t.p == '(' || *t.p == '<') draw(d, &g, &tm, t, &b);
                else if (*t.p != ']') along(&tm, -num(t) / 1000 * g.size * g.wide, 0);
            }
        } else if (is(v, "T*") || is(v, "'") || is(v, "\"")) {
            along(&line, 0, -g.lead);
            tm = line;
            if (is(v, "\"") && n >= 3) { g.word = NUM(3); g.gap = NUM(2); }
            if (!is(v, "T*") && n) draw(d, &g, &tm, arg[n - 1], &b);
        } else if (is(v, "re") && n >= 4) {
            const double x = NUM(4), y = NUM(3), x1 = x + NUM(2), y1 = y + NUM(1);
            const double at[4][4] = { { x, y, x, y1 }, { x1, y, x1, y1 }, { x, y, x1, y }, { x, y1, x1, y1 } };
            for (int i = 0; i < 4; i++) edge(d, g.ctm, at[i]);
        } else if (is(v, "m") && n >= 2) { pen[0] = NUM(2); pen[1] = NUM(1); }
        else if (is(v, "l") && n >= 2) {
            const double at[4] = { pen[0], pen[1], NUM(2), NUM(1) };
            edge(d, g.ctm, at);
            pen[0] = at[2];
            pen[1] = at[3];
        } else if (is(v, "BI")) { /* a picture in the middle of it all */
            d->pictures += fabs(g.ctm.a * g.ctm.d - g.ctm.b * g.ctm.c);
            for (const Byte *at; ends && (ends = find(s, "EI", &at));) {
                s.p = at + 2;
                if (blank(at[-1]) && (s.p >= s.e || blank(*s.p))) break;
            }
        } else if (is(v, "Do") && n && deep < 8) {
            char name[100];
            snprintf(name, sizeof(name), "%.*s", len(arg[n - 1]) < 99 ? (int)len(arg[n - 1]) - 1 : 98, (const char *)arg[n - 1].p + 1);
            const Span form = get(d, get(d, res, "XObject"), name), own = get(d, form, "Resources");
            FdStr part = { 0 };
            Gs in = g;
            in.ctm = mul(matrix(d, get(d, form, "Matrix")), g.ctm);
            if (is(get(d, form, "Subtype"), "/Image")) d->pictures += fabs(g.ctm.a * g.ctm.d - g.ctm.b * g.ctm.c);
            d->work -= d->work < 2000 ? d->work : 2000; /* forms can call each other */
            if (d->work && is(get(d, form, "Subtype"), "/Form") && stream(d, form, &part))
                run(d, span(part.p, part.p + part.n), len(own) ? own : res, &in, deep + 1);
            free(part.p);
        }
        n = 0;
    }
#undef NUM
    free(b.p);
}

static void text_of(const Pdf *d, Span v, FdStr *out) { /* a string outside of the page's text, as UTF-8 */
    FdStr b = { 0 };
    str_bytes(v, &b);
    if (b.p && d->nkey) { b.n = unlock(d, d->lock_text, place(d, v.p), (Byte *)b.p, b.n); b.p[b.n] = '\0'; }
    const Byte *p = (const Byte *)b.p;
    if (b.n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
        Font f = { 0 };
        for (size_t i = 2; i + 1 < b.n; i += 2) { /* two at a time: a pair of them can be one letter */
            const bool pair = (p[i] & 0xFC) == 0xD8 && i + 3 < b.n;
            const FdStr one = { .p = b.p + i, .n = pair ? 4 : 2 };
            f.text.n = 0;
            add_map(&f, 0, 0, &one);
            if (f.text.p) put(out, *(const uint32_t *)(const void *)f.text.p);
            i += pair ? 2 : 0;
        }
        free(f.map.p);
        free(f.text.p);
    } else if (b.n >= 3 && memcmp(p, "\xEF\xBB\xBF", 3) == 0) for (const char *q = b.p + 3; *q;) put(out, fd_utf8(&q));
    else for (size_t i = 0; i < b.n; i++) put(out, p[i] >= 128 && p[i] < 160 ? CP1252[p[i] - 128] : p[i] == '\r' ? '\n' : p[i]);
    free(b.p);
}

/* What somebody filled in or typed onto the page lies beside the page's own text. */
static void filled(Pdf *d, Span page) {
    Span list = get(d, page, "Annots");
    for (token(&list); len(list);) {
        const Span ref = value(&list);
        if (!len(ref) || is(ref, "]")) break;
        const Span a = follow(d, ref), kind = get(d, a, "Subtype"), up = get(d, a, "Parent"), box = get(d, a, "Rect");
        Span type = get(d, a, "FT"), v = get(d, a, "V");
        FdStr t = { 0 };
        if (is(kind, "/Link") || is(kind, "/Popup") || !len(box)) continue;
        if (!len(type)) type = get(d, up, "FT");
        if (!len(v)) v = get(d, up, "V");
        if (is(type, "/Btn")) {
            const Span on = get(d, a, "AS");
            if (len(on)) str_add(&t, is(on, "/Off") ? "[ ]" : "[x]");
        } else {
            if (!is(kind, "/Widget")) v = get(d, a, "Contents");
            if (len(v) && (*v.p == '(' || *v.p == '<') && !is(token(&(Span){ v.p, v.e }), "<<")) text_of(d, v, &t);
        }
        const double x = fmin(num(item(d, box, 0)), num(item(d, box, 2))), top = fmax(num(item(d, box, 1)), num(item(d, box, 3)));
        const double high = fabs(num(item(d, box, 3)) - num(item(d, box, 1))), size = fmin(10, fmax(high * 0.7, 1));
        Mat m = { 1, 0, 0, 1, x + 1, high < 25 ? top - high / 2 - size * 0.35 : top - size };
        for (const char *p = t.p; p && *p;) {
            const uint32_t c = fd_utf8(&p);
            if (c == '\n') { m.e = x + 1; m.f -= size * 1.2; continue; }
            glyph(d, m, size * 0.5, size, &c, 1);
            m.e += size * 0.5;
        }
        free(t.p);
    }
}

/* ------------------------------- lines --------------------------------- */

static int by_place(const void *a, const void *b) { /* from top to bottom */
    const Seg *s = (const Seg *)a, *t = (const Seg *)b;
    return s->turn != t->turn ? (int)s->turn - t->turn : s->y > t->y ? -1 : s->y < t->y ? 1
           : s->x < t->x ? -1 : s->x > t->x ? 1 : (s->from > t->from) - (s->from < t->from);
}

static int by_x(const void *a, const void *b) {
    const Seg *s = (const Seg *)a, *t = (const Seg *)b;
    return s->x < t->x ? -1 : s->x > t->x ? 1 : (s->from > t->from) - (s->from < t->from);
}

static bool twice(const Pdf *d, const Seg *s, const Seg *t) { /* printed again a little beside: bold */
    if (s->n != t->n || fabsf(s->x - t->x) > 0.2f * s->size) return false;
    for (uint32_t i = 0; i < s->n; i++)
        if (ITEM(uint32_t, d->text, ITEM(Glyph, d->glyphs, s->from + i).at) !=
            ITEM(uint32_t, d->text, ITEM(Glyph, d->glyphs, t->from + i).at)) return false;
    return true;
}

static int by_edge(const void *a, const void *b) {
    const Edge *x = (const Edge *)a, *y = (const Edge *)b;
    return x->kind != y->kind ? (int)x->kind - y->kind : x->x < y->x ? -1 : x->x > y->x ? 1 : (x->y0 > y->y0) - (x->y0 < y->y0);
}

static int by_height(const void *a, const void *b) {
    const Edge *x = (const Edge *)a, *y = (const Edge *)b;
    return (x->y0 > y->y0) - (x->y0 < y->y0);
}

/* Edges one above the other are the side of a column: all = how high it is. */
static void edges_sort(Pdf *d) {
    const size_t n = ITEMS(Edge, d->edges);
    Edge *const e = (Edge *)(void *)d->edges.p;
    if (n) qsort(e, n, sizeof(*e), by_edge);
    for (size_t i = 0, k; i < n; i = k) {
        const float x = e[i].x, gap = e[i].kind == TEXT ? 0.3f : 0.6f;
        for (k = i + 1; k < n && e[k].kind == e[i].kind && e[k].x - x < gap; k++) e[k].x = x;
        qsort(e + i, k - i, sizeof(*e), by_height);
        for (size_t from = i, to; from < k; from = to) {
            float all = e[from].y1 - e[from].y0;
            /* text must stand in line after line there, by chance it often does in one or two */
            for (to = from + 1; to < k && (e[to].kind != TEXT || e[to].y0 - e[to - 1].y1 < 1.5f * (e[to].y1 - e[to].y0)); to++)
                if (e[to].y0 - e[to - 1].y0 > 1) all += e[to].y1 - e[to].y0; /* not the same once more */
            for (size_t q = from; q < to; q++) e[q].all = all;
        }
    }
}

/* Does the side of a column stand between two letters of a line? Its height must be that
 * of a few lines: a box around one word in a sentence is none. */
static bool side(const Pdf *d, Byte kind, float a, float b, float y, float high) {
    const Edge *const e = (const Edge *)(const void *)d->edges.p;
    const size_t n = late() ? 0 : ITEMS(Edge, d->edges);
    size_t lo = 0, hi = n;
    while (lo < hi) {
        const size_t m = (lo + hi) / 2;
        if (e[m].kind < kind || (e[m].kind == kind && e[m].x < a)) lo = m + 1; else hi = m;
    }
    for (; lo < n && e[lo].kind == kind && e[lo].x <= b; lo++)
        if (e[lo].y0 <= y && e[lo].y1 >= y && e[lo].all > 2.5f * high) return true;
    return false;
}

static bool walled(const Pdf *d, const Seg *s, uint32_t k, const Glyph *last, const Glyph *g) { /* g is its letter k */
    const float a = last->x1 - 0.1f * s->size, b = g->x + 0.1f * s->size, y = s->y + 0.3f * s->size;
    if (!last->gap && g->x - last->x1 > 0.35f * s->size && side(d, TEXT, a, b, y, s->size)) return true;
    if (!last->gap && g->x - last->x1 > 0.35f * s->size && digit((int)ITEM(uint32_t, d->text, g->at))) { /* amounts end at one line */
        const Glyph *e = g;
        while (++k < s->n && !e->gap && e[1].x - e->x1 < 0.3f * s->size) e++;
        if (side(d, TEXT, e->x1 - 0.1f * s->size, e->x1 + 0.1f * s->size, y, s->size)) return true;
    }
    const bool back = s->turn > 1; /* see glyph() for how it was turned */
    return side(d, s->turn & 1 ? FLAT : UP, back ? -b : a, back ? -a : b, s->turn == 1 || s->turn == 2 ? -y : y, s->size);
}

/* A line: its parts from left to right, | where there is a wide gap or a wall. */
static void line_out(const Pdf *d, const Seg *s, size_t n, bool from_right, FdStr *out) {
    FdStr seen = { 0 }, cells = { 0 }; /* letters as on the page; where each cell begins */
    const Glyph *last = NULL;
    size_t at = 0;
    str_addn(&cells, (const char *)&at, sizeof(at));
    for (size_t i = 0; i < n; i++) {
        if (i && twice(d, &s[i - 1], &s[i])) continue;
        for (uint32_t k = 0; k < s[i].n; k++) {
            const Glyph *const g = &ITEM(Glyph, d->glyphs, s[i].from + k);
            const float gap = last ? g->x - last->x1 : 0;
            at = ITEMS(uint32_t, seen);
            if (gap > (last && last->gap ? 1.6f : 0.9f) * s[i].size ||
                (last && (last->gap || gap > 0.05f * s[i].size) && walled(d, &s[i], k, last, g))) str_addn(&cells, (const char *)&at, sizeof(at));
            else if (last && (last->gap || gap > 0.17f * s[i].size)) str_addn(&seen, (const char *)&(uint32_t){ ' ' }, sizeof(uint32_t));
            const uint32_t *const c = &ITEM(uint32_t, d->text, g->at);
            const bool turned = fd_is_arabic(c[0]); /* melted ones are written the right way round: not on the page */
            for (Byte j = 0; j < g->n; j++) str_addn(&seen, (const char *)&c[turned ? g->n - 1 - j : j], sizeof(*c));
            last = g;
        }
    }
    at = ITEMS(uint32_t, seen);
    str_addn(&cells, (const char *)&at, sizeof(at));
    uint32_t *const typed = (uint32_t *)malloc((2 * at + 1) * sizeof(*typed));
    const size_t m = cells.oom || seen.oom || !typed || !at ? 0 : ITEMS(size_t, cells) - 1;
    for (size_t i = 0; i < m; i++) {
        const size_t k = from_right ? m - 1 - i : i, from = ITEM(size_t, cells, k), to = ITEM(size_t, cells, k + 1);
        const size_t l = fd_as_typed(&ITEM(uint32_t, seen, from), to - from, typed);
        if (i) str_add(out, " | ");
        for (size_t j = 0; j < l; j++) put(out, typed[j]);
    }
    if (m) str_add(out, "\n");
    free(typed);
    free(seen.p);
    free(cells.p);
}

/* Where a column that has others beside it, or the right one of two columns of running text begins, 0 = there are none;
 * and how high up and how far down they go. Running text fills its column; a table
 * holds short pieces and lines of all lengths, and its rows must stay together.
 * What is beside it can hold columns again. */
static float columns(const Seg *s, size_t n, float *top, float *end) {
    float best = 0;
    size_t most = 7;
    for (size_t i = 0, tried = 0; i < n && tried < 300; i++) {
        if (s[i].n < 25) continue;
        const float x = s[i].x, em = s[i].size;
        size_t same = 0, side[2] = { 0, 0 }, full = 0, few = 0, over = 0;
        float y0 = -1e9f, y1 = 1e9f, widest[2] = { 0, 0 };
        tried++;
        for (size_t k = 0; k < n; k++) {
            if (s[k].n < 25 || fabsf(s[k].x - x) >= 0.5f * em) continue;
            same++;
            y0 = fmaxf(y0, s[k].y + em);
            y1 = fminf(y1, s[k].y - em);
        }
        if (same <= most) continue;
        for (int round = 0; round < 2; round++)
            for (size_t k = 0; k < n; k++) { /* what is above or below does not count */
                if (s[k].y > y0 || s[k].y < y1) continue;
                const bool right = s[k].x >= x - em;
                const float w = s[k].x1 - s[k].x;
                if (!right && s[k].x1 >= x) over += (size_t)round;
                else if (!round) widest[right] = fmaxf(widest[right], w);
                else if (s[k].n < 25) few++;
                else { side[right]++; full += w > 0.7f * widest[right]; }
            }
        const size_t all = side[0] + side[1];
        if (side[0] > 7 && over * 4 < all && few * 4 < all && full * 5 > all * 3) {
            most = same;
            best = x - 0.4f * em;
            *top = y0;
            *end = y1;
        }
    }
    return best;
}

static void lay(const Pdf *d, Seg *s, size_t n, bool rtl, int deep, FdStr *out);

static void both_out(const Pdf *d, FdStr part[2], bool rtl, int deep, FdStr *out) {
    for (int i = 0; i < 2; i++) {
        FdStr *const b = &part[i ^ rtl]; /* Arabic begins on the right */
        lay(d, (Seg *)(void *)b->p, ITEMS(Seg, *b), rtl, deep + 1, out);
        b->n = 0;
    }
}

/* Pieces of text, all turned the same way, as lines. */
static void lay(const Pdf *d, Seg *s, size_t n, bool rtl, int deep, FdStr *out) {
    FdStr part[2] = { { 0 }, { 0 } }, joined = { 0 };
    if (!n) return;
    qsort(s, n, sizeof(*s), by_place);
    /* first the rows: all of one get the same y, and what stands close together becomes one piece */
    for (size_t i = 0, k; i < n; i = k) {
        float y = s[i].y, size = s[i].size;
        for (k = i + 1; k < n && y - s[k].y < 0.45f * fmaxf(size, s[k].size); k++)
            if (s[k].size > size) { size = s[k].size; y = s[k].y; } /* it began with a small raised one */
        qsort(s + i, k - i, sizeof(*s), by_x);
        Seg one = s[i];
        for (size_t j = i; j < k; j++) {
            s[j].y = one.y = y;
            if (j == i) continue;
            if (s[j].x - one.x1 < size) { one.x1 = fmaxf(one.x1, s[j].x1); one.n += s[j].n; continue; }
            str_addn(&joined, (const char *)&one, sizeof(one));
            one = s[j];
        }
        str_addn(&joined, (const char *)&one, sizeof(one));
    }
    float top = 0, end = 0;
    const float at = joined.oom || deep > 5 ? 0 : columns((const Seg *)(void *)joined.p, ITEMS(Seg, joined), &top, &end);
    free(joined.p);
    float above = -1e9f; /* the last line in columns: one of them can be a few lines longer */
    for (size_t i = 0, k; i < n; i = k) {
        const float y = s[i].y;
        for (k = i + 1; k < n && s[k].y >= y && s[k].y <= y; k++) {}
        size_t mid = i;
        bool over = at <= 0 || y > top || (y < end && above - y > 1.8f * s[i].size);
        for (; !over && mid < k && s[mid].x < at; mid++) over = s[mid].x1 > at + 2 * s[mid].size;
        if (over) {
            both_out(d, part, rtl, deep, out);
            line_out(d, s + i, k - i, rtl, out);
            continue;
        }
        above = y;
        str_addn(&part[0], (const char *)(s + i), (mid - i) * sizeof(*s));
        str_addn(&part[1], (const char *)(s + mid), (k - mid) * sizeof(*s));
    }
    both_out(d, part, rtl, deep, out);
    free(part[0].p);
    free(part[1].p);
}

static void page_out(Pdf *d) {
    Seg *const s = (Seg *)(void *)d->segs.p;
    const size_t n = ITEMS(Seg, d->segs);
    long arabic = 0;
    for (size_t i = 0; i < ITEMS(uint32_t, d->text); i++) {
        const uint32_t c = ITEM(uint32_t, d->text, i);
        arabic += fd_is_arabic(c) ? 1 : (c | 32) >= 'a' && (c | 32) <= 'z' ? -1 : 0;
    }
    edges_sort(d);
    if (n) qsort(s, n, sizeof(*s), by_place);
    for (size_t from = 0, to; from < n; from = to) {
        for (to = from; to < n && s[to].turn == s[from].turn; to++) {}
        lay(d, s + from, to - from, arabic > 0 /* for the whole page: the rows of a table must agree */, 0, d->out);
    }
}

/* Words that were recognised, set as if the page had been written with them. */
static void words_in(Pdf *d, const FdSheet *sh) {
    const FdWord *const w = (const FdWord *)(const void *)sh->words.p;
    const size_t n = ITEMS(FdWord, sh->words);
    d->segs.n = d->glyphs.n = d->text.n = d->edges.n = 0;
    for (size_t i = 0, k; i < n; i = k) {
        float mid = 0, high = 0;
        for (k = i; k < n && w[k].line == w[i].line; k++) { mid += w[k].y + w[k].h / 2; high = fmaxf(high, w[k].h); }
        mid /= (float)(k - i);
        for (size_t j = i; j < k; j++) {
            uint32_t c[100], seen[200];
            size_t m = 0;
            for (const char *p = w[j].text; *p && m < 100;) c[m++] = fd_utf8(&p);
            m = fd_as_typed(c, m, seen); /* turned round it is as on the page */
            const double x = (double)w[j].x, wide = (double)w[j].w, one = wide / (double)(m ? m : 1);
            for (size_t q = 0; q < m; q++)
                glyph(d, (Mat){ 1, 0, 0, 1, x + one * (double)q, sh->h - mid }, one, high, &seen[q], 1);
            glyph(d, (Mat){ 1, 0, 0, 1, x + wide, sh->h - mid }, 0, high, &(uint32_t){ ' ' }, 1);
        }
    }
}

static FdSheet *sheet_no(const FdStr *all, int no) {
    for (size_t i = 0; all && i < ITEMS(FdSheet, *all); i++) if (ITEM(FdSheet, *all, i).no == no) return &ITEM(FdSheet, *all, i);
    return NULL;
}

static void sheet_out(Pdf *d, const FdSheet *sh) {
    char b[120];
    snprintf(b, sizeof(b), sh->seen.n ? "== page %d, written down by a model that looked at it: words can be wrong ==\n"
             : "== page %d, read from a picture: single letters and numbers can be wrong ==\n", sh->no);
    str_add(d->out, b);
    if (sh->seen.n) {
        str_addn(d->out, sh->seen.p, sh->seen.n);
        str_add(d->out, "\n");
        return;
    }
    if (sh->hand) str_add(d->out, "(It hardly makes sense: handwriting, or another language. Do not rely on it, and tell the user)\n");
    words_in(d, sh);
    if (d->segs.n) page_out(d); else str_add(d->out, "(a picture without writing that could be read)\n");
}

static void page(Pdf *d, Span dict, Span res, Span box) {
    const Span what = get(d, dict, "Contents");
    const Gs g = { .ctm = UNIT, .wide = 1 };
    FdStr all = { 0 };
    char b[40];
    if (len(what) && *what.p == '[') {
        Span list = what;
        for (token(&list); len(list);) {
            const Span one = value(&list);
            if (!len(one) || is(one, "]")) break;
            (void)stream(d, follow(d, one), &all);
            str_add(&all, "\n");
        }
    } else (void)stream(d, what, &all);
    d->segs.n = d->glyphs.n = d->text.n = d->edges.n = 0;
    d->pictures = 0;
    const size_t seen = d->seen, lost = d->lost, much = all.n;
    run(d, span(all.p, all.p + all.n), res, &g, 0);
    free(all.p);
    filled(d, dict);
    d->page++;
    /* A scan, also one with a stamp or a line of text on it; letters that are drawn as
     * lines or that nobody can name. */
    const size_t here = d->seen - seen, bad = d->lost - lost;
    double paper = fabs((num(item(d, box, 2)) - num(item(d, box, 0))) * (num(item(d, box, 3)) - num(item(d, box, 1))));
    if (paper < 100) paper = 612 * 792;
    const bool picture = here ? bad * 2 >= here || (here < 200 && d->pictures > 0.4 * paper) : d->pictures > 0 || much > 300;
    if (picture && d->sheets) {
        const FdSheet *const sh = sheet_no(d->sheets, d->page);
        if (!sh) str_addn(d->sheets, (const char *)&(FdSheet){ .no = d->page }, sizeof(FdSheet));
        else if (sh->done && (ITEMS(FdWord, sh->words) > 0 || here == bad)) {
            const size_t n = ITEMS(FdWord, sh->words);
            if (n * 3 >= here - bad) { sheet_out(d, sh); return; } /* else the page's own text says more */
        }
    }
    snprintf(b, sizeof(b), "== page %d ==\n", d->page);
    str_add(d->out, b);
    if (d->segs.n) page_out(d);
    else str_add(d->out, picture ? "(a picture, not read)\n" : "(empty)\n");
}

static void pages(Pdf *d, Span node, Span res, Span box, int deep) {
    const Span own = get(d, node, "Resources"), kids = get(d, node, "Kids"), size = get(d, node, "MediaBox");
    if (len(own)) res = own;
    if (len(size)) box = size;
    if (!len(node) || deep > 40 || d->visits++ > 50000 || d->out->n > MOST_TEXT || !d->work || late()) return;
    d->work -= d->work < 500 ? d->work : 500; /* a page can be listed again and again */
    if (!len(kids)) { page(d, node, res, box); return; }
    Span list = kids;
    for (token(&list); len(list);) {
        const Span one = value(&list);
        if (!len(one) || is(one, "]")) break;
        pages(d, follow(d, one), res, box, deep + 1);
    }
}

static bool pdf(Span file, const char *password, FdStr *sheets, FdStr *out, size_t *work, char *why, size_t cap) {
    Pdf *d = (Pdf *)calloc(1, sizeof(*d));
    if (!d) return false;
    d->file = file;
    d->work = *work;
    d->out = out;
    d->sheets = sheets;
    scan(d);
    if (d->objs.p) qsort(d->objs.p, ITEMS(Obj, d->objs), sizeof(Obj), by_no);
    const bool opened = open_up(d, password, why, cap);
    for (size_t i = 0; opened && i < ITEMS(Place, d->places); i++) {
        const Span dict = ITEM(Place, d->places, i).pack;
        if (len(dict)) add_packed(d, (uint32_t)i, dict);
    }
    if (d->n_bufs) qsort(d->objs.p, ITEMS(Obj, d->objs), sizeof(Obj), by_no);
    for (size_t i = ITEMS(Obj, d->objs); opened && i-- > 0 && !d->page;) {
        Span s = ITEM(Obj, d->objs, i).s;
        const Span v = value(&s);
        if (is(get(d, v, "Type"), "/Catalog")) pages(d, get(d, v, "Pages"), NONE, NONE, 0);
    }
    for (size_t i = 0; opened && !d->page && i < ITEMS(Obj, d->objs); i++) { /* no list of pages: as they come */
        Span s = ITEM(Obj, d->objs, i).s;
        const Span v = value(&s);
        if (is(get(d, v, "Type"), "/Page")) page(d, v, get(d, v, "Resources"), get(d, v, "MediaBox"));
    }
    const bool ok = opened && d->page > 0;
    *work = tired(d) ? 0 : d->work;
    if (opened && !ok) snprintf(why, cap, "it is damaged: no page was found");
    for (size_t i = 0; i < d->n_bufs; i++) free(d->bufs[i].p);
    for (size_t i = 0; i < d->n_fonts; i++) {
        free(d->fonts[i]->map.p); free(d->fonts[i]->wide.p); free(d->fonts[i]->text.p);
        free(d->fonts[i]);
    }
    free(d->objs.p); free(d->places.p); free(d->edges.p); free(d->glyphs.p); free(d->segs.p); free(d->text.p);
    free(d);
    return ok;
}
