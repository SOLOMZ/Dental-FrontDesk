/* Word and Excel before 2007, files with a password, and .xlsb.
 *
 * A part of fd_doc.c, which includes it: not compiled by itself. */

/* ------------------------- Office before 2007 -------------------------- */

static uint32_t at16(Span s, size_t i) { return i + 2 <= len(s) ? le(s.p + i, 2) : 0; }
static uint32_t at32(Span s, size_t i) { return i + 4 <= len(s) ? le(s.p + i, 4) : 0; }
static Span part(Span s, size_t from, size_t n) { /* as much of it as there is */
    if (from > len(s)) from = len(s);
    if (n > len(s) - from) n = len(s) - from;
    return (Span){ s.p + from, s.p + from + n };
}
static Span all_of(const FdStr *s) { return s->p ? span(s->p, s->p + s->n) : NONE; }

/* These files are small disks: blocks, a table that says which one follows, a folder. */
typedef struct { Span file; size_t block; FdStr next, next_small, small, dir; } Ole;

static void ole_chain(const Ole *o, uint32_t at, size_t most, bool small, FdStr *out) {
    const Span from = small ? all_of(&o->small) : o->file, next = all_of(small ? &o->next_small : &o->next);
    const size_t block = small ? 64 : o->block, start = out->n;
    for (size_t steps = len(from) / block + 1; steps && at < 0xFFFFFFFA && out->n - start < most; steps--) {
        const Span b = part(from, ((size_t)at + !small) * block, block);
        if (!len(b)) break;
        str_addn(out, (const char *)b.p, len(b));
        if ((size_t)at * 4 + 4 > len(next)) break;
        at = at32(next, (size_t)at * 4);
    }
    if (out->n - start > most) out->p[out->n = start + most] = '\0';
}

static Span ole_entry(const Ole *o, size_t i) {
    const Span e = part(all_of(&o->dir), i * 128, 128);
    return len(e) == 128 ? e : NONE;
}

static bool ole_open(Ole *o, Span file) {
    const uint32_t shift = at16(file, 30);
    o->file = file;
    if (len(file) < 1024 || (shift != 9 && shift != 12)) return false;
    o->block = (size_t)1 << shift;
    FdStr list = { 0 }; /* the blocks that hold the table */
    str_addn(&list, (const char *)file.p + 76, 109 * 4);
    uint32_t at = at32(file, 68);
    for (size_t steps = len(file) / o->block; steps && at < 0xFFFFFFFA; steps--) {
        const Span b = part(file, ((size_t)at + 1) * o->block, o->block);
        if (len(b) < o->block) break;
        str_addn(&list, (const char *)b.p, o->block - 4);
        at = at32(b, o->block - 4);
    }
    for (size_t i = 0; i + 4 <= list.n && o->next.n < len(file); i += 4) {
        const uint32_t k = at32(all_of(&list), i);
        const Span b = k < 0xFFFFFFFA ? part(file, ((size_t)k + 1) * o->block, o->block) : NONE;
        if (len(b)) str_addn(&o->next, (const char *)b.p, len(b));
    }
    free(list.p);
    ole_chain(o, at32(file, 48), MOST_WORK, false, &o->dir);
    ole_chain(o, at32(file, 60), MOST_WORK, false, &o->next_small);
    const Span root = ole_entry(o, 0);
    ole_chain(o, at32(root, 116), at32(root, 120), false, &o->small);
    return len(root) > 0;
}

/* A stream of the top folder: a letter can have a whole workbook inside of it. */
static bool ole_get(const Ole *o, const char *name, FdStr *out) {
    FdStr todo = { 0 }; /* it is a tree */
    bool found = false;
    uint32_t i = at32(ole_entry(o, 0), 76);
    str_addn(&todo, (const char *)&i, sizeof(i));
    for (int steps = 5000; !found && todo.n >= sizeof(i) && steps; steps--) {
        memcpy(&i, todo.p + (todo.n -= sizeof(i)), sizeof(i));
        const Span e = i < 0xFFFFFFF0 ? ole_entry(o, i) : NONE;
        if (!len(e)) continue;
        size_t n = 0;
        while (n < 31 && name[n] && tolower((int)(at16(e, 2 * n) & 0x7F)) == tolower(name[n]) && at16(e, 2 * n) < 128) n++;
        found = !name[n] && !at16(e, 2 * n) && e.p[66] == 2;
        if (found) {
            const size_t size = at32(e, 120);
            out->n = 0;
            ole_chain(o, at32(e, 116), size, size < at32(o->file, 56), out);
        } else {
            str_addn(&todo, (const char *)e.p + 68, 4);
            str_addn(&todo, (const char *)e.p + 72, 4);
        }
    }
    free(todo.p);
    return found && out->n > 0;
}

enum { WIDE = 1200, MAC_LATIN = 10000 }; /* code pages with a name here; 0 and 1252 are Western Europe */

static void letters_of(Span s, unsigned cp, FdStr *out) {
    FdStr w = { 0 };
    if (cp && cp != WIDE && cp != 1252 && cp != MAC_LATIN && widen((const char *)s.p, len(s), cp, &w)) {
        s = all_of(&w);
        cp = WIDE;
    }
    for (size_t i = 0; i < len(s); i += cp == WIDE ? 2 : 1) {
        uint32_t c = cp == WIDE ? at16(s, i) : s.p[i];
        if (cp == WIDE && c >= 0xD800 && c < 0xDC00 && (at16(s, i + 2) & 0xFC00) == 0xDC00) {
            c = 0x10000 + ((c - 0xD800) << 10) + at16(s, i + 2) - 0xDC00;
            i += 2;
        }
        if (cp == MAC_LATIN && c >= 0x80) c = MAC[c - 0x80];
        else if (cp != WIDE && c >= 0x80 && c < 0xA0) c = CP1252[c - 0x80];
        put(out, c == '\n' || c == '\r' ? ' ' : c);
    }
    free(w.p);
}

/* ---- with a password ---- */

typedef struct { Byte base[64]; size_t n_base, n_key; bool sha; } Rc4; /* [MS-OFFCRYPTO] 2.3.6 and 2.3.5 */

static size_t rc4_key(const Rc4 *r, uint32_t block, Byte key[64]) {
    const Byte no[4] = { (Byte)block, (Byte)(block >> 8), (Byte)(block >> 16), (Byte)(block >> 24) };
    fd_hash(r->sha ? FD_SHA1 : FD_MD5, r->base, r->n_base, no, 4, NULL, 0, key);
    if (r->sha && r->n_key == 5) memset(key + 5, 0, 11);
    return r->sha && r->n_key != 5 ? r->n_key : 16;
}

static void rc4_all(const Rc4 *r, size_t block, FdStr *s) { /* it begins anew with each block */
    Byte key[64];
    for (size_t at = 0; at < s->n; at += block) {
        const size_t n = rc4_key(r, (uint32_t)(at / block), key);
        fd_rc4(key, n, (Byte *)s->p + at, s->n - at < block ? s->n - at : block);
    }
}

static void pass_wide(const char *password, FdStr *out) {
    for (const char *p = password; *p && out->n < 510;) {
        uint32_t c = fd_utf8(&p);
        if (c > 0xFFFF) { str_addn(out, (char[]){ (char)((c - 0x10000) >> 10), (char)(0xD8 | (c - 0x10000) >> 18) }, 2); c = 0xDC00 | (c & 0x3FF); }
        str_addn(out, (char[]){ (char)c, (char)(c >> 8) }, 2);
    }
}

static bool rc4_open(Rc4 *r, Span head, const char *password) { /* head: from its version on */
    FdStr pw = { 0 };
    Byte h[64], k[64], b[52];
    pass_wide(password, &pw);
    r->sha = at16(head, 2) == 2;
    if (!r->sha) { /* Office 97: 5 bytes that count, 16 times with the salt */
        if (len(head) < 52) { free(pw.p); return false; }
        Byte many[16 * 21];
        fd_hash(FD_MD5, pw.p, pw.n, NULL, 0, NULL, 0, h);
        for (size_t i = 0; i < 16; i++) { memcpy(many + 21 * i, h, 5); memcpy(many + 21 * i + 5, head.p + 4, 16); }
        fd_hash(FD_MD5, many, sizeof(many), NULL, 0, NULL, 0, r->base);
        r->n_base = 5;
        memcpy(b, head.p + 20, 32);
    } else {
        const size_t v = 12 + (size_t)at32(head, 8); /* the verifier */
        const Span s = part(head, v, 60);
        r->n_key = at32(head, 12 + 16) / 8;
        if (!r->n_key) r->n_key = 5;
        if (len(s) < 60 || at32(head, 12 + 8) != 0x6801 || r->n_key < 5 || r->n_key > 16) { free(pw.p); return false; }
        fd_hash(FD_SHA1, s.p + 4, 16, pw.p, pw.n, NULL, 0, r->base);
        r->n_base = 20;
        memcpy(b, s.p + 20, 16);
        memcpy(b + 16, s.p + 40, 20);
    }
    free(pw.p);
    const size_t n = r->sha ? 20 : 16;
    fd_rc4(k, rc4_key(r, 0, k), b, 16 + n);
    fd_hash(r->sha ? FD_SHA1 : FD_MD5, b, 16, NULL, 0, NULL, 0, h);
    return memcmp(h, b + 16, n) == 0;
}

static size_t from_64(const char *s, Byte *out, size_t cap) {
    static const char ABC[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t v = 0;
    size_t n = 0;
    int bits = 0;
    for (const char *p; *s && (p = strchr(ABC, *s)) != NULL && n < cap; s++) {
        v = v << 6 | (uint32_t)(p - ABC);
        if ((bits += 6) >= 8) out[n++] = (Byte)(v >> (bits -= 8));
    }
    return n;
}

typedef struct { Byte salt[64], in[64], hash[64], key[64]; size_t n_salt, n_key; FdHash how; unsigned long spin; } Agile;

static void agile_read(const Xml *x, Agile *a) {
    char b[200];
    attr(x, "hashAlgorithm", b, sizeof(b));
    a->how = strcmp(b, "SHA1") == 0 ? FD_SHA1 : strcmp(b, "SHA256") == 0 ? FD_SHA256 : strcmp(b, "SHA384") == 0 ? FD_SHA384 : FD_SHA512;
    a->n_salt = from_64(attr(x, "saltValue", b, sizeof(b)), a->salt, 64);
    a->n_key = strtoul(attr(x, "keyBits", b, sizeof(b)), NULL, 10) / 8;
    a->spin = strtoul(attr(x, "spinCount", b, sizeof(b)), NULL, 10);
    (void)from_64(attr(x, "encryptedVerifierHashInput", b, sizeof(b)), a->in, 64);
    (void)from_64(attr(x, "encryptedVerifierHashValue", b, sizeof(b)), a->hash, 64);
    (void)from_64(attr(x, "encryptedKeyValue", b, sizeof(b)), a->key, 64);
}

static void spin(FdHash how, const Byte *salt, size_t n_salt, const FdStr *pw, unsigned long times, Byte h[64]) {
    fd_hash(how, salt, n_salt, pw->p, pw->n, NULL, 0, h);
    for (unsigned long i = 0; i < times; i++)
        fd_hash(how, (Byte[]){ (Byte)i, (Byte)(i >> 8), (Byte)(i >> 16), (Byte)(i >> 24) }, 4, h, how, NULL, 0, h);
}

/* Before Office 97 a password only shuffled the letters. Is it this one? key: with what. */
static uint32_t turn(uint32_t v, size_t by, unsigned bits) { return (v << by | v >> (bits - by)) & ((1u << bits) - 1); }

static bool xor_key(const char *password, Span lock, size_t by, Byte key[16]) {
    static const Byte FILL[15] = { 0xBB, 0xFF, 0xFF, 0xBA, 0xFF, 0xFF, 0xB9, 0x80, 0x00, 0xBE, 0x0F, 0x00, 0xBF, 0x0F, 0x00 };
    FdStr w = { 0 };
    uint32_t base = 0x8000, end = 0xFFFF, k = 0, h;
    size_t n = 0;
    pass_wide(password, &w);
    for (size_t i = 0; i + 1 < w.n && n < 15; i += 2) key[n++] = (Byte)(w.p[i] ? w.p[i] : w.p[i + 1]);
    free(w.p);
    if (!n) return false; /* FILL has 15 */
    h = (uint32_t)n ^ 0xCE4B;
    for (size_t i = 0; i < n; i++) h ^= turn(key[i], (i + 1) % 15, 15);
    for (size_t i = n; i-- > 0;)
        for (int bit = 0; bit < 8; bit++) {
            base = turn(base, 1, 16);
            if (base & 1) base ^= 0x1020;
            if (bit < 7 && key[i] >> bit & 1) k ^= base;
            end = turn(end, 1, 16);
            if (end & 1) end ^= 0x1020;
        }
    k ^= end;
    for (size_t i = 0; i < 16; i++) key[i] = (Byte)turn((i < n ? key[i] : FILL[i - n]) ^ (i & 1 ? k >> 8 : k & 0xFF), by, 8);
    return (k == at16(lock, 0) && h == at16(lock, 2)) || (h == at16(lock, 0) && k == at16(lock, 2));
}

static void xor_word(FdStr *s, size_t from, const Byte key[16]) {
    for (size_t i = from; i < s->n; i++) {
        const Byte was = (Byte)s->p[i], c = was ^ key[i & 15];
        if (was && c) s->p[i] = (char)c;
    }
}

/* A Word or Excel file of today with a password: [MS-OFFCRYPTO] 2.3.4. */
static bool package(const Ole *o, const char *password, FdStr *out) {
    static const Byte STEP[3][8] = { { 0xFE, 0xA7, 0xD2, 0x76, 0x3B, 0x4B, 0x9E, 0x79 }, { 0xD7, 0xAA, 0x0F, 0x6D, 0x30, 0x61, 0x34, 0x4E },
                                     { 0x14, 0x6E, 0x0B, 0xE7, 0xAB, 0xAC, 0xD0, 0xD6 } };
    FdStr info = { 0 }, pw = { 0 };
    Agile data = { 0 }, a = { 0 };
    Byte h[64], k[64], iv[64];
    bool ok = false;
    const bool there = ole_get(o, "EncryptionInfo", &info) && ole_get(o, "EncryptedPackage", out) && out->n > 8;
    const Span s = all_of(&info);
    pass_wide(password, &pw);
    if (there && info.n > 8 && at16(s, 0) == 4 && at16(s, 2) == 4) {
        for (Xml x = { .p = info.p + 8 }; xml_next(&x);) {
            if (opens(&x, "keyData")) agile_read(&x, &data);
            if (opens(&x, "encryptedKey")) agile_read(&x, &a);
        }
        if (a.n_salt && data.n_salt && a.n_key >= 16 && a.n_key <= 32 && a.spin <= 2000000) {
            Byte *const box[3] = { a.in, a.hash, a.key };
            spin(a.how, a.salt, a.n_salt, &pw, a.spin, h);
            for (int i = 0; i < 3; i++) {
                memset(k, 0x36, sizeof(k));
                fd_hash(a.how, h, a.how, STEP[i], 8, NULL, 0, k);
                memset(iv, 0x36, sizeof(iv));
                memcpy(iv, a.salt, a.n_salt < 16 ? a.n_salt : 16);
                fd_aes(k, a.n_key, iv, box[i], 64, 0);
            }
            fd_hash(a.how, a.in, a.n_salt, NULL, 0, NULL, 0, h);
            ok = memcmp(h, a.hash, a.how) == 0;
        }
        for (size_t at = 8, i = 0; ok && at < out->n; at += 4096, i++) {
            fd_hash(data.how, data.salt, data.n_salt, (Byte[]){ (Byte)i, (Byte)(i >> 8), (Byte)(i >> 16), (Byte)(i >> 24) }, 4, NULL, 0, iv);
            fd_aes(a.key, a.n_key, iv, (Byte *)out->p + at, out->n - at < 4096 ? out->n - at : 4096, 0);
        }
    } else if (there && at16(s, 2) == 2) { /* 2007 */
        const Span v = part(s, 12 + (size_t)at32(s, 8), 72);
        const size_t n = at32(s, 12 + 16) / 8;
        if (len(v) == 72 && (n == 16 || n == 24 || n == 32)) {
            Byte x[2][64], both[40], b[48];
            spin(FD_SHA1, v.p + 4, 16, &pw, 50000, h);
            fd_hash(FD_SHA1, h, 20, (Byte[4]){ 0 }, 4, NULL, 0, h);
            memset(x[0], 0x36, 64);
            memset(x[1], 0x5C, 64);
            for (int i = 0; i < 2; i++) {
                for (int j = 0; j < 20; j++) x[i][j] ^= h[j];
                fd_hash(FD_SHA1, x[i], 64, NULL, 0, NULL, 0, k);
                memcpy(both + 20 * i, k, 20);
            }
            memcpy(b, v.p + 20, 16);
            memcpy(b + 16, v.p + 40, 32);
            fd_aes(both, n, NULL, b, 48, 0);
            fd_hash(FD_SHA1, b, 16, NULL, 0, NULL, 0, h);
            ok = memcmp(h, b + 16, 20) == 0;
            if (ok) fd_aes(both, n, NULL, (Byte *)out->p + 8, out->n - 8, 0);
        }
    }
    if (ok) {
        const size_t n = at32(all_of(out), 0), have = out->n - 8;
        memmove(out->p, out->p + 8, have);
        out->p[out->n = n < have ? n : have] = '\0';
    }
    free(info.p);
    free(pw.p);
    return ok;
}

/* ---- Word 97 to 2003, [MS-DOC] ---- */

typedef struct { uint32_t from; uint16_t style; Byte end_of_row, in_table, listed; } Para; /* by its place in the file */

static int by_from(const void *a, const void *b) {
    const uint32_t x = ((const Para *)a)->from, y = ((const Para *)b)->from;
    return (x > y) - (x < y);
}

static void doc_paras(Span doc, Span plan, FdStr *out) { /* plan: which pages of the file say it */
    const size_t n = len(plan) >= 12 ? (len(plan) - 4) / 8 : 0;
    for (size_t i = 0; i < n && ITEMS(Para, *out) < 1000000; i++) {
        const Span page = part(doc, (size_t)at32(plan, 4 * (n + 1) + 4 * i) * 512, 512);
        const size_t m = len(page) == 512 ? page.p[511] : 0;
        for (size_t k = 0; k < m && 4 * (m + 1) + 13 * k < 511; k++) {
            Para p = { .from = at32(page, 4 * k) };
            size_t at = 2 * (size_t)page.p[4 * (m + 1) + 13 * k], size = at && at < 511 ? page.p[at] : 0;
            if (at) { if (size) size = 2 * size - 1; else if (at < 510) { at++; size = 2 * (size_t)page.p[at]; } }
            const Span s = size >= 2 ? part(page, at + 1, size) : NONE;
            p.style = (uint16_t)at16(s, 0);
            for (size_t q = 2; q + 2 < len(s);) { /* what is set, each with a size of its own */
                const uint32_t op = at16(s, q);
                const Byte v = s.p[q + 2];
                if (op == 0x2417) p.end_of_row = v;
                if (op == 0x2416) p.in_table = v;
                if (op == 0x460B) p.listed = at16(s, q + 2) != 0;
                q += 2 + (op == 0xD608 ? 1 + at16(s, q + 2) : (size_t[]){ 1, 1, 2, 4, 2, 2, 1 + (size_t)v, 3 }[op >> 13]);
            }
            str_addn(out, (const char *)&p, sizeof(p));
        }
    }
    if (out->n) qsort(out->p, ITEMS(Para, *out), sizeof(Para), by_from);
}

static const Para *doc_para(const FdStr *all, uint32_t at) {
    size_t lo = 0, hi = ITEMS(Para, *all);
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (ITEM(Para, *all, mid).from <= at) lo = mid + 1; else hi = mid;
    }
    static const Para PLAIN = { 0 };
    return lo ? &ITEM(Para, *all, lo - 1) : &PLAIN;
}

/* Word 6 and 95. Each stretch of letters has a font, and the font says which alphabet. */
static unsigned page_of(Byte charset) {
    static const struct { Byte charset; uint16_t cp; } OF[] = { { 77, MAC_LATIN }, { 128, 932 }, { 129, 949 }, { 134, 936 }, { 136, 950 },
        { 161, 1253 }, { 162, 1254 }, { 163, 1258 }, { 177, 1255 }, { 178, 1256 }, { 186, 1257 }, { 204, 1251 }, { 222, 874 }, { 238, 1250 } };
    for (size_t i = 0; i < sizeof(OF) / sizeof(OF[0]); i++) if (OF[i].charset == charset) return OF[i].cp;
    return 1252;
}

static unsigned fonts95(Span d, FdStr *runs) { /* a list of Para, with a code page as the style */
    /* how much each setting of letters takes, from number 65 on; 9 = it says so itself, 8 = there is none */
    static const char TAKES[] = "11192412391888229908" "11111111213221212219191992922222822118";
    uint16_t cp[256] = { 0 };
    size_t fonts = 0, n = at32(d, 0xBC) >= 10 ? (at32(d, 0xBC) - 4) / 6 : 0;
    const Span list = part(d, at32(d, 0xD0), at32(d, 0xD4)), plan = part(d, at32(d, 0xB8), at32(d, 0xBC));
    for (size_t at = 2; at + 5 < len(list) && fonts < 256; at += 1 + (size_t)list.p[at]) cp[fonts++] = (uint16_t)page_of(list.p[at + 4]);
    if (!fonts) cp[0] = at16(d, 0x14) == 256 ? MAC_LATIN : 1252;
    if (n > len(d) / 512) n = len(d) / 512;
    const size_t more = at16(d, 0x18E); /* the list may be cut short: they lie one behind the other */
    for (size_t i = 0; i < (n > more ? n : more) && ITEMS(Para, *runs) < 1000000; i++) {
        const Span page = part(d, (i < n ? (size_t)at16(plan, 4 * (n + 1) + 2 * i) : at16(d, 0x18A) + i) * 512, 512);
        const size_t m = len(page) == 512 ? page.p[511] : 0;
        for (size_t k = 0; k < m && 4 * (m + 1) + k < 511; k++) {
            Para r = { .from = at32(page, 4 * k), .style = cp[0] };
            const size_t at = 2 * (size_t)page.p[4 * (m + 1) + k];
            const Span s = at ? part(page, at + 1, page.p[at]) : NONE;
            for (size_t q = 0; q < len(s);) {
                const Byte op = s.p[q];
                const int takes = op >= 65 && op < 65 + sizeof(TAKES) - 1 ? TAKES[op - 65] - '0' : 8;
                if (takes == 8) break;
                if (op == 93 && at16(s, q + 1) < fonts) r.style = cp[at16(s, q + 1)];
                q += 1 + (takes == 9 ? 1 + (size_t)(q + 1 < len(s) ? s.p[q + 1] : 0) : (size_t)takes);
            }
            str_addn(runs, (const char *)&r, sizeof(r));
        }
    }
    if (runs->n) qsort(runs->p, ITEMS(Para, *runs), sizeof(Para), by_from);
    if (at16(d, 10) & 0x1000) { /* two bytes for each letter: the alphabet is the same all through */
        const uint32_t lid = at16(d, 6) & 0x3FF;
        for (size_t i = 0; i < fonts; i++) if (cp[i] >= 932 && cp[i] <= 950) return cp[i];
        return lid == 4 ? at16(d, 6) == 0x804 ? 936 : 950 : lid == 0x12 ? 949 : 932;
    }
    if (cp[0] != 1252) return 0;
    /* A whole text in an alphabet that only its style names: then its letters lie where the
     * western ones have accents, one beside the other. */
    size_t latin = 0, other = 0;
    unsigned odd = 0;
    const Span text = part(d, at32(d, 0x18), at32(d, 0x34));
    for (size_t i = 0; i < fonts && !odd; i++) if (cp[i] != 1252) odd = cp[i];
    for (size_t i = 0; odd && i < len(text); i++) {
        const uint16_t of = doc_para(runs, at32(d, 0x18) + (uint32_t)i)->style;
        if (of == 1252 || !of) { latin += (text.p[i] | 32) >= 'a' && (text.p[i] | 32) <= 'z'; other += text.p[i] >= 0xC0; }
    }
    for (size_t i = 0; other > latin && i < ITEMS(Para, *runs); i++)
        if (ITEM(Para, *runs, i).style == 1252) ITEM(Para, *runs, i).style = (uint16_t)odd;
    return 0;
}

/* The code page of the letter c. asia: of those with two bytes, 0 = there are none */
static unsigned page_at(const FdStr *runs, size_t at, uint32_t c, unsigned asia) {
    if (!asia) return doc_para(runs, (uint32_t)at)->style;
    return c < 0x80 || c > 0xFF || (asia == 932 && c > 0xA0 && c < 0xE0) ? asia : 1252;
}

/* ponytail: headings and notes are not told apart from the rest */
static void word95(Span d, FdStr *out) {
    FdStr runs = { 0 }, some = { 0 };
    const bool two = at16(d, 10) & 0x1000, cut = at16(d, 10) & 4; /* from the Far East; saved in pieces */
    size_t all = 0, n = 1;
    const unsigned asia = fonts95(d, &runs);
    for (size_t i = 0; i < 8; i++) all += at32(d, 0x34 + 4 * i); /* notes, the top of the page and such follow */
    Span clx = cut ? part(d, at32(d, 0x160), at32(d, 0x164)) : NONE;
    while (len(clx) > 3 && clx.p[0] == 1) clx = part(clx, 3 + (size_t)at16(clx, 1), len(clx));
    clx = len(clx) > 5 && clx.p[0] == 2 ? part(clx, 5, at32(clx, 1)) : NONE;
    if (len(clx) >= 16) n = (len(clx) - 4) / 12;
    bool hides = false;
    uint32_t was = 0;
    for (size_t i = 0; i < n && out->n < MOST_TEXT && !late(); i++) {
        const size_t a = len(clx) ? at32(clx, 4 * i) : 0, b = len(clx) ? at32(clx, 4 * i + 4) : all, size = two ? 2 : 1;
        const size_t base = len(clx) ? at32(clx, 4 * (n + 1) + 8 * i + 2) : at32(d, 0x18);
        const Span s = b > a ? part(d, base, (b - a < len(d) ? b - a : len(d)) * size) : NONE;
        for (size_t k = 0; k + size <= len(s) && out->n < MOST_TEXT; k += size) {
            const uint32_t c = two ? at16(s, k) : s.p[k];
            if (c == 0x13) hides = true; /* { PAGE | 3 }: only what comes after the | is seen */
            else if (c == 0x14 || c == 0x15) hides = false;
            else if (hides && c != 13) continue;
            else if (c == 7) { strip(out, was == 7 ? " |" : " "); str_add(out, was == 7 ? "\n" : " | "); }
            else if (c == 13 || c == 12 || c == 11) { str_add(out, "\n"); hides = false; }
            else if (c == 9) str_add(out, "\t");
            else if (c == 30) str_add(out, "-");
            else if (c >= 32) {
                const unsigned cp = page_at(&runs, base + k, c, asia);
                size_t e = k;
                some.n = 0;
                for (uint32_t x = c; x >= 32 && page_at(&runs, base + e, x, asia) == cp; x = e + size <= len(s) ? two ? at16(s, e) : s.p[e] : 0) {
                    const char pair[2] = { (char)(x >> 8), (char)x };
                    str_addn(&some, pair + (x < 256), x < 256 ? 1 : 2);
                    e += size;
                }
                letters_of(all_of(&some), cp, out);
                k = e - size;
            }
            was = c;
        }
    }
    free(runs.p);
    free(some.p);
}

static bool old_word(const Ole *o, const char *password, FdStr *out, char *why, size_t cap) {
    static const struct { size_t at; const char *title; } PART[] = { { 0x4C, "" }, { 0x50, "-- footnotes --\n" }, { 0x54, "-- top and foot of the page --\n" },
        { 0x58, "" }, { 0x5C, "-- comments --\n" }, { 0x60, "-- endnotes --\n" }, { 0x64, "-- text boxes --\n" }, { 0x68, "-- text boxes at the top and foot --\n" } };
    FdStr doc = { 0 }, table = { 0 }, paras = { 0 };
    bool ok = false;
    if (!ole_get(o, "WordDocument", &doc)) return false;
    const uint32_t flags = at16(all_of(&doc), 10);
    const uint32_t kind = at16(all_of(&doc), 0);
    if (kind == 0xA5DC || (kind >= 0xA697 && kind <= 0xA699)) {
        Byte key[16];
        ok = !(flags & 0x100) || xor_key(password, part(all_of(&doc), 14, 4), 7, key);
        if (ok && flags & 0x100) xor_word(&doc, 0x34, key);
        if (ok) word95(all_of(&doc), out);
        free(doc.p);
        if (ok && !out->n) str_add(out, "(empty)\n");
        return ok;
    }
    if (at16(all_of(&doc), 0) != 0xA5EC || at16(all_of(&doc), 2) < 0xC1 || !ole_get(o, flags & 0x200 ? "1Table" : "0Table", &table)) {
        snprintf(why, cap, "it is from Word 2 or older, or damaged. The user can open it in Word and save it as .docx");
        free(doc.p);
        return false;
    }
    if (flags & 0x100) {
        Rc4 r = { 0 };
        Byte head[68], key[16];
        const bool old = (flags & 0x8000) != 0;
        if (old ? !xor_key(password, part(all_of(&doc), 14, 4), 7, key) : !rc4_open(&r, all_of(&table), password)) {
            free(doc.p); free(table.p);
            return false;
        }
        const size_t n = doc.n < 68 ? doc.n : 68; /* these stay as they are */
        memcpy(head, doc.p, n);
        if (old) { xor_word(&doc, 68, key); xor_word(&table, 0, key); }
        else { rc4_all(&r, 512, &doc); rc4_all(&r, 512, &table); }
        memcpy(doc.p, head, n);
    }
    const Span d = all_of(&doc), t = all_of(&table);
    doc_paras(d, part(t, at32(d, 0x102), at32(d, 0x106)), &paras);
    /* the text lies in pieces; before their list there can be settings */
    Span clx = part(t, at32(d, 0x1A2), at32(d, 0x1A6));
    while (len(clx) > 3 && clx.p[0] == 1) clx = part(clx, 3 + (size_t)at16(clx, 1), len(clx));
    if (len(clx) > 5 && clx.p[0] == 2) clx = part(clx, 5, at32(clx, 1)); else clx = NONE;
    const size_t n = len(clx) >= 16 ? (len(clx) - 4) / 12 : 0;
    size_t now = 0, was = 0, from = 0;
    uint32_t end = at32(d, PART[0].at);
    int field = 0; /* { PAGE | 3 }: only what comes after the | is seen */
    uint64_t hides = 0;
    bool begin = true;
    for (size_t i = 0; i < n && out->n < MOST_TEXT && !late(); i++) {
        const uint32_t a = at32(clx, 4 * i), b = at32(clx, 4 * i + 4), fc = at32(clx, 4 * (n + 1) + 8 * i + 2);
        const bool two = !(fc & 0x40000000);
        const size_t base = two ? fc : (fc & 0x3FFFFFFF) / 2;
        if (b <= a || base > len(d)) continue;
        for (uint32_t cp = a; cp < b && out->n < MOST_TEXT; cp++) {
            const size_t at = base + (size_t)(cp - a) * (two ? 2 : 1);
            if (at + (two ? 2 : 1) > len(d)) break;
            while (cp >= end && now < 7) { /* the next kind of text begins */
                if (out->p && !out->p[from + strspn(out->p + from, " \r\n|-#")]) out->p[out->n = was] = '\0';
                end += at32(d, PART[++now].at);
                was = out->n;
                str_add(out, PART[now].title);
                from = out->n;
                begin = true;
                field = 0;
            }
            if (cp >= end) break;
            uint32_t c = two ? at16(d, at) : d.p[at];
            const Para *const p = begin || c == 7 || c == 13 ? doc_para(&paras, (uint32_t)at) : NULL;
            if (begin && c != 7 && c != 13 && c != 12) {
                if (p->style >= 1 && p->style <= 9) str_add(out, &"###### "[p->style < 6 ? 6 - p->style : 0]);
                else if (p->listed) str_add(out, "- ");
            }
            begin = c == 7 || c == 13 || c == 12;
            const uint64_t bit = UINT64_C(1) << (field & 63);
            if (c == 0x13) { field++; hides |= UINT64_C(1) << (field & 63); }
            else if (c == 0x14) hides &= ~bit;
            else if (c == 0x15) { hides &= ~bit; field -= field > 0; }
            else if (hides) continue;
            else if (c == 7) { strip(out, p->end_of_row ? " |" : " "); str_add(out, p->end_of_row ? "\n" : " | "); }
            else if (c == 13) str_add(out, p->in_table ? " " : now == 2 && out->p[out->n - 1] == '\n' ? "" : "\n");
            else if (c == 11 || c == 12) str_add(out, "\n");
            else if (c == 9) str_add(out, "\t");
            else if (c == 30) str_add(out, "-");
            else if (c < 32) continue; /* a picture, a note's number */
            else if (two && c >= 0xD800 && c < 0xDC00 && at + 4 <= len(d)) { put(out, 0x10000 + ((c - 0xD800) << 10) + (at16(d, at + 2) & 0x3FF)); cp++; }
            else put(out, !two && c >= 0x80 && c < 0xA0 ? CP1252[c - 0x80] : c);
        }
    }
    if (out->p && now && !out->p[from + strspn(out->p + from, " \r\n|-#")]) out->p[out->n = was] = '\0';
    ok = n > 0;
    if (ok && !out->n) str_add(out, "(empty)\n");
    if (!ok) snprintf(why, cap, "it is damaged: its text was not found");
    free(doc.p); free(table.p); free(paras.p);
    return ok;
}

/* ---- Excel 5 to 2003, [MS-XLS] ---- */

typedef struct { Span all; size_t at; uint32_t type; Span s; } Rec;

static bool rec_next(Rec *r) {
    if (r->at + 4 > len(r->all) || late()) return false; /* each sheet can begin at the same place */
    r->type = at16(r->all, r->at);
    r->s = part(r->all, r->at + 4, at16(r->all, r->at + 2));
    r->at += 4 + len(r->s);
    return true;
}

/* A text with its length in front, of n bytes. */
static void xls_text(Span s, size_t at, size_t n, unsigned cp, FdStr *out) {
    const size_t many = n == 2 ? at16(s, at) : at < len(s) ? s.p[at] : 0;
    const bool two = !cp && at + n < len(s) && (s.p[at + n] & 1);
    letters_of(part(s, at + n + !cp, two ? 2 * many : many), two ? WIDE : cp, out);
}

/* Is there more of it? Long lists go on in the records behind. */
static bool xls_more(Rec *r, size_t *at) {
    if (*at < len(r->s)) return true;
    if (r->at + 4 > len(r->all) || at16(r->all, r->at) != 0x3C || !rec_next(r)) return false;
    *at = 0;
    return len(r->s) > 0;
}

/* The shared texts. One that is cut says anew behind the cut whether its letters
 * have one or two bytes. */
static void xls_words(Rec *r, Book *k) {
    size_t at = 8;
    const uint32_t all = at32(r->s, 4);
    for (uint32_t i = 0; i < all && k->words.n < MOST_TEXT && xls_more(r, &at); i++) {
        size_t many = at16(r->s, at), skip = 0;
        Byte how = at + 2 < len(r->s) ? r->s.p[at + 2] : 0;
        at += 3;
        if (how & 8) { skip += 4 * (size_t)at16(r->s, at); at += 2; }
        if (how & 4) { skip += at32(r->s, at); at += 4; }
        str_addn(&k->words, "", 1);
        str_addn(&k->at, (const char *)&k->words.n, sizeof(size_t));
        while (many && xls_more(r, &at)) {
            if (!at) how = r->s.p[at++];
            const size_t size = how & 1 ? 2 : 1, here = (len(r->s) - at) / size, now = many < here ? many : here;
            letters_of(part(r->s, at, now * size), how & 1 ? WIDE : 0, &k->words);
            many -= now;
            at = now ? at + now * size : len(r->s);
        }
        while (skip && xls_more(r, &at)) {
            const size_t now = skip < len(r->s) - at ? skip : len(r->s) - at;
            skip -= now;
            at += now;
        }
    }
    str_addn(&k->words, "", 1);
}

static double xls_rk(uint32_t v) { /* a number in 30 bits */
    double d;
    const uint64_t top = (uint64_t)(v & ~3u) << 32;
    if (v & 2) d = (double)((int32_t)v >> 2); else memcpy(&d, &top, sizeof(d));
    return v & 1 ? d / 100 : d;
}

static const char *xls_error(Byte v) {
    return v == 0 ? "#NULL!" : v == 7 ? "#DIV/0!" : v == 15 ? "#VALUE!" : v == 23 ? "#REF!" : v == 29 ? "#NAME?" : v == 36 ? "#NUM!" : "#N/A";
}

static void xls_sheet(Rec r, const Book *k, FdStr *out) {
    long row = 0, last = 0;
    int deep = 0;
    bool waits = false; /* the text that a formula gave comes behind it */
    while (rec_next(&r) && out->n < MOST_TEXT) {
        const Span s = r.s;
        if (r.type == 0x809) deep++; /* charts have their own */
        if (r.type == 0x0A && --deep <= 0) break;
        if (deep > 1) continue;
        if (r.type == 0x207 && waits) { xls_text(s, 0, 2, k->cp, out); waits = false; continue; }
        const bool rks = r.type == 0xBD;
        if (!(r.type == 0xFD || r.type == 0x203 || r.type == 0x27E || rks || r.type == 0x06 || r.type == 0x204 ||
              r.type == 0xD6 || r.type == 0x205) || len(s) < 8) continue;
        const bool odd = r.type == 0x06 && at16(s, 12) == 0xFFFF && len(s) >= 14; /* no number came of it */
        if (odd && s.p[6] == 3) continue; /* "" */
        const long at = (long)at16(s, 0) + 1;
        long col = (long)at16(s, 2) + 1;
        for (size_t i = 4; i < (rks ? len(s) - 2 : 5); i += 6, col++) {
            const uint32_t style = at16(s, i);
            double d = 0;
            cell_begin(out, at, &row, col, &last);
            if (r.type == 0xFD) {
                const uint32_t w = at32(s, 6);
                if (w < ITEMS(size_t, k->at)) str_add(out, k->words.p + ITEM(size_t, k->at, w));
            } else if (r.type == 0x27E || rks) show_number(xls_rk(at32(s, i + 2)), style, k, out);
            else if (r.type == 0x204 || r.type == 0xD6) xls_text(s, 6, 2, k->cp, out);
            else if (r.type == 0x205 || (odd && s.p[6])) {
                const Byte v = s.p[r.type == 0x205 ? 6 : 8];
                const bool bad = r.type == 0x205 ? s.p[7] != 0 : s.p[6] == 2;
                str_add(out, bad ? xls_error(v) : v ? "TRUE" : "FALSE");
            } else if (odd) waits = true;
            else if (len(s) >= 14) { memcpy(&d, s.p + 6, 8); show_number(d, style, k, out); }
        }
    }
    if (last) str_add(out, "\n");
}

static bool old_excel(const Ole *o, const char *password, FdStr *out, char *why, size_t cap) {
    FdStr book = { 0 }, names = { 0 };
    if (!ole_get(o, "Workbook", &book) && !ole_get(o, "Book", &book)) return false;
    Book *const k = (Book *)calloc(1, sizeof(*k));
    Rec r = { .all = all_of(&book) };
    bool ok = k != NULL;
    size_t styles = 0;
    if (k) book_kinds(k);
    while (ok && rec_next(&r) && r.type != 0x0A) {
        const Span s = r.s;
        if (r.type == 0x809) k->cp = at16(s, 0) >= 0x600 ? 0 : 1252;
        else if (r.type == 0x2F) { /* from here on it is locked, but not the kind and length of each record */
            Rc4 c = { 0 };
            Byte x[16];
            const bool old = k->cp || at16(s, 0) == 0;
            const Span lock = part(s, k->cp ? 0 : 2, len(s));
            FdStr key = { 0 };
            for (int i = 0; i < 2 && (i == 0 || !ok); i++) {
                const char *const pw = i ? password : "VelvetSweatshop"; /* Excel's own, when only changes are locked */
                ok = old ? xor_key(pw, lock, 2, x) : rc4_open(&c, lock, pw);
            }
            for (Rec q = r; ok && old && rec_next(&q);)
                for (size_t i = (size_t)(q.s.p - q.all.p), n = i + len(q.s), from = i + (q.type == 0x85 ? 4 : 0); i < n && q.type != 0x809; i++)
                    if (i >= from) book.p[i] = (char)(turn((Byte)book.p[i], 3, 8) ^ x[(i + len(q.s)) & 15]);
            if (ok && !old && str_room(&key, book.n)) {
                memset(key.p, 0, key.n = book.n);
                rc4_all(&c, 1024, &key);
                for (Rec q = r; rec_next(&q);)
                    for (size_t i = (size_t)(q.s.p - q.all.p) + (q.type == 0x85 ? 4 : 0), n = len(q.s) + (size_t)(q.s.p - q.all.p); i < n && q.type != 0x809; i++)
                        book.p[i] ^= key.p[i];
            }
            free(key.p);
        } else if (r.type == 0x42 && k->cp) k->cp = at16(s, 0) == 367 || at16(s, 0) == 0x8001 ? 1252 : at16(s, 0) == 0x8000 ? MAC_LATIN : at16(s, 0);
        else if (r.type == 0x22) k->from_1904 = at16(s, 0) == 1;
        else if (r.type == 0x41E && at16(s, 0) < FORMATS) {
            names.n = 0;
            xls_text(s, 2, k->cp ? 1 : 2, k->cp, &names);
            if (names.p) k->custom[at16(s, 0)] = (Byte)kind_of(names.p);
        } else if (r.type == 0xE0 && styles < FORMATS) k->kind[styles++] = k->custom[at16(s, 2)];
        else if (r.type == 0xFC) xls_words(&r, k);
    }
    r = (Rec){ .all = all_of(&book) };
    while (ok && rec_next(&r) && r.type != 0x0A && out->n < MOST_TEXT) {
        if (r.type != 0x85 || len(r.s) < 8) continue;
        str_add(out, out->n ? "\n== sheet " : "== sheet ");
        xls_text(r.s, 6, 1, k->cp, out);
        str_add(out, r.s.p[4] & 3 ? " (hidden) ==\n" : " ==\n");
        const size_t was = out->n;
        if (r.s.p[5] == 0) xls_sheet((Rec){ .all = r.all, .at = at32(r.s, 0) }, k, out);
        if (out->n == was) str_add(out, r.s.p[5] ? "(a chart or a program)\n" : "(empty)\n");
    }
    if (ok && !out->n) { ok = false; snprintf(why, cap, "it is damaged: it has no sheets"); }
    if (k) { free(k->words.p); free(k->at.p); }
    free(k);
    free(book.p);
    free(names.p);
    return ok;
}

/* ---- .xlsb: the same book as .xlsx, in numbers instead of XML, [MS-XLSB] ---- */

static bool bin_next(Span b, size_t *at, uint32_t *type, Span *s) {
    uint32_t v[2] = { 0 }; /* the kind of record and its length, 7 bits a byte */
    for (int i = 0; i < 2; i++)
        for (int k = 0; k < (i ? 4 : 2); k++) {
            if (*at >= len(b)) return false;
            const Byte c = b.p[(*at)++];
            v[i] |= (uint32_t)(c & 127) << 7 * k;
            if (c < 128) break;
        }
    *type = v[0];
    *s = part(b, *at, v[1]);
    *at += len(*s);
    return true;
}

static size_t bin_text(Span s, size_t at, FdStr *out) { /* returns where it ends */
    size_t n = at32(s, at);
    if (n > len(s)) n = 0; /* there is none */
    letters_of(part(s, at + 4, 2 * n), WIDE, out);
    return at + 4 + 2 * n;
}

static void bin_sheet(Span b, const Book *k, FdStr *out) {
    Span s;
    uint32_t type;
    long row = 0, now = 0, last = 0, col = 0;
    for (size_t at = 0; bin_next(b, &at, &type, &s) && out->n < MOST_TEXT;) {
        if (type == 0) { row = (long)(at32(s, 0) & 0xFFFFF) + 1; col = 0; continue; }
        const bool brief = type >= 12 && type <= 18; /* these stand right of the one before */
        if (!brief && type != 62 && !(type >= 1 && type <= 11)) continue;
        if (len(s) < (brief ? 4 : 8)) continue;
        col = brief ? col + 1 : (long)(at32(s, 0) & 0x3FFF) + 1;
        const uint32_t style = at32(s, brief ? 0 : 4) & 0xFFFFFF, kind = brief ? type - 11 : type > 7 && type < 12 ? type - 100 : type;
        const Span v = part(s, brief ? 4 : 8, len(s));
        double d;
        if (kind == 1 || !len(v)) continue; /* empty */
        cell_begin(out, row, &now, col, &last);
        if (kind == 2) show_number(xls_rk(at32(v, 0)), style, k, out);
        else if (kind == 5 || type == 9) { if (len(v) >= 8) { memcpy(&d, v.p, 8); show_number(d, style, k, out); } }
        else if (kind == 3 || type == 11) str_add(out, xls_error(v.p[0]));
        else if (kind == 4 || type == 10) str_add(out, v.p[0] ? "TRUE" : "FALSE");
        else if (kind == 7) { if (at32(v, 0) < ITEMS(size_t, k->at)) str_add(out, k->words.p + ITEM(size_t, k->at, at32(v, 0))); }
        else bin_text(v, type == 62 ? 1 : 0, out);
    }
    if (last) str_add(out, "\n");
}

static bool excel_bin(Span z, FdStr *out, size_t *work) {
    FdStr book = { 0 }, rels = { 0 }, bin = { 0 }, name = { 0 }, id = { 0 };
    Book *k = (Book *)calloc(1, sizeof(*k));
    char path[320];
    Span s;
    uint32_t type;
    const bool ok = k && zip_get(z, "xl/workbook.bin", &book, work);
    if (ok) {
        size_t styles = 0;
        bool cells = false;
        book_kinds(k);
        if (zip_get(z, "xl/styles.bin", &bin, work))
            for (size_t at = 0; bin_next(all_of(&bin), &at, &type, &s);) {
                if (type == 44 && at16(s, 0) < FORMATS) {
                    name.n = 0;
                    bin_text(s, 2, &name);
                    if (name.p) k->custom[at16(s, 0)] = (Byte)kind_of(name.p);
                } else if (type == 617 || type == 618) cells = type == 617;
                else if (type == 47 && cells && styles < FORMATS) k->kind[styles++] = k->custom[at16(s, 2)];
            }
        bin.n = 0;
        if (zip_get(z, "xl/sharedStrings.bin", &bin, work))
            for (size_t at = 0; bin_next(all_of(&bin), &at, &type, &s) && k->words.n < MOST_TEXT;)
                if (type == 19) {
                    str_addn(&k->words, "", 1);
                    str_addn(&k->at, (const char *)&k->words.n, sizeof(size_t));
                    bin_text(s, 1, &k->words);
                }
        str_addn(&k->words, "", 1);
        (void)zip_get(z, "xl/_rels/workbook.bin.rels", &rels, work);
    }
    for (size_t at = 0; ok && bin_next(all_of(&book), &at, &type, &s) && out->n < MOST_TEXT && !late();) {
        if (type == 153) k->from_1904 = at32(s, 0) & 1;
        if (type != 156) continue;
        if (*work < rels.n) { *work = 0; break; } /* a list without end */
        *work -= rels.n;
        for (size_t at2 = 8; at2 < 13; at2 += 4) { /* the first Excel with it has one number more */
            name.n = id.n = 0;
            if (bin_text(s, bin_text(s, at2, &id), &name) == len(s)) break;
        }
        rel_path(rels.p, id.p ? id.p : "", path);
        str_add(out, out->n ? "\n== sheet " : "== sheet ");
        str_add(out, name.n ? name.p : "");
        str_add(out, at32(s, 0) ? " (hidden) ==\n" : " ==\n");
        const size_t was = out->n;
        bin.n = 0;
        if (path[0] && zip_get(z, path, &bin, work)) bin_sheet(all_of(&bin), k, out);
        if (out->n == was) str_add(out, "(empty)\n");
    }
    if (k) { free(k->words.p); free(k->at.p); }
    free(k);
    free(book.p); free(rels.p); free(bin.p); free(name.p); free(id.p);
    return ok;
}

static bool old_office(Span file, const char *password, FdStr *out, size_t *work, char *why, size_t cap) {
    Ole o = { 0 };
    FdStr zip = { 0 };
    bool ok = false;
    if (!ole_open(&o, file)) snprintf(why, cap, "it is damaged");
    else {
        snprintf(why, cap, "%s", password[0] ? "the password is wrong. Ask the user" : NEEDS_PASSWORD);
        if (ole_get(&o, "EncryptionInfo", &zip)) {
            ok = package(&o, "VelvetSweatshop", &zip) || package(&o, password, &zip);
            if (ok && !(ok = word(all_of(&zip), out, work) || excel(all_of(&zip), out, work) || excel_bin(all_of(&zip), out, work)))
                snprintf(why, cap, "it is no Word or Excel file, or damaged");
        } else if (ole_get(&o, "WordDocument", &zip)) ok = old_word(&o, password, out, why, cap);
        else if (ole_get(&o, "Workbook", &zip) || ole_get(&o, "Book", &zip)) ok = old_excel(&o, password, out, why, cap);
        else snprintf(why, cap, "it is no Word or Excel file");
    }
    free(zip.p);
    free(o.next.p); free(o.next_small.p); free(o.small.p); free(o.dir.p);
    return ok;
}
