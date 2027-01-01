/* fd_json.c - reading JSON. See fd_json.h. */
#include <errno.h>
#include <math.h>

#include "fd_json.h"

#define JP_MAX_DEPTH 24

void jnode_free(JNode *n) {
    if (!n) return;
    free(n->s);
    for (size_t i = 0; i < n->n_items; i++) jnode_free(n->items[i]);
    free(n->items);
    for (size_t i = 0; i < n->n_keys; i++) {
        free(n->keys[i]);
        jnode_free(n->vals[i]);
    }
    free(n->keys);
    free(n->vals);
    free(n);
}

static JNode *jnode_new(JType t) {
    JNode *n = (JNode *)calloc(1, sizeof(JNode));
    if (n) n->type = t;
    return n;
}

static const char *jp_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static JNode *jp_value(const char **pp, int depth);

/* Decode one \uXXXX escape (p points at the 4 hex digits). Surrogate
 * pairs are combined here; returns the code point, advances *pp past them. */
static unsigned jp_hex4(const char *p, const char **end) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else { *end = p; return 0xFFFFFFFFu; }
    }
    *end = p + 4;
    return v;
}

size_t fd_utf8_put(unsigned cp, char *dst) {
    if (cp < 0x80u) { dst[0] = (char)cp; return 1; }
    if (cp < 0x800u) {
        dst[0] = (char)(0xC0u | (cp >> 6));
        dst[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        dst[0] = (char)(0xE0u | (cp >> 12));
        dst[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        dst[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    dst[0] = (char)(0xF0u | (cp >> 18));
    dst[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    dst[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    dst[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

static JNode *jp_string(const char **pp) {
    const char *p = *pp;          /* at opening quote */
    if (*p != '"') return NULL;
    p++;
    /* Escapes only ever shrink, so the raw length bounds the output. */
    size_t raw = 0;
    while (p[raw] && p[raw] != '"') raw += (p[raw] == '\\' && p[raw + 1]) ? 2 : 1;
    char *out = (char *)malloc(raw + 1);
    if (!out) return NULL;
    size_t on = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            char e = *p;
            if (!e) { free(out); return NULL; }
            switch (e) {
                case '"':  out[on++] = '"';  p++; break;
                case '\\': out[on++] = '\\'; p++; break;
                case '/':  out[on++] = '/';  p++; break;
                case 'b':  out[on++] = '\b'; p++; break;
                case 'f':  out[on++] = '\f'; p++; break;
                case 'n':  out[on++] = '\n'; p++; break;
                case 'r':  out[on++] = '\r'; p++; break;
                case 't':  out[on++] = '\t'; p++; break;
                case 'u': {
                    p++;
                    const char *hexend = NULL;
                    unsigned cp = jp_hex4(p, &hexend);
                    if (cp == 0xFFFFFFFFu) { free(out); return NULL; }
                    p = hexend;
                    if (cp >= 0xD800u && cp <= 0xDBFFu && p[0] == '\\' && p[1] == 'u') {
                        const char *h2 = NULL;
                        unsigned lo = jp_hex4(p + 2, &h2);
                        if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                            cp = 0x10000u + ((cp - 0xD800u) << 10) +
                                 (lo - 0xDC00u);
                            p = h2;
                        }
                    }
                    /* half of a pair, or a zero, which would end the text here */
                    if (!cp || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
                    on += fd_utf8_put(cp, out + on);
                    break;
                }
                default: free(out); return NULL;
            }
        } else {
            unsigned char c = (unsigned char)*p;
            if (c < 0x20u) { free(out); return NULL; } /* control char */
            out[on++] = *p++;
        }
    }
    (void)0;
    if (*p != '"') { free(out); return NULL; }
    p++;
    out[on] = '\0';
    *pp = p;
    JNode *n = jnode_new(JJ_STR);
    if (!n) { free(out); return NULL; }
    n->s = out;
    return n;
}

static JNode *jp_number(const char **pp) {
    const char *p = *pp;
    char *end = NULL;
    const char *d = p + (*p == '-');
    if (*d < '0' || *d > '9' || (d[1] | 32) == 'x') return NULL; /* strtod takes -inf, nan and 0x1F, too */
    errno = 0; /* a stale ERANGE must not reject this number */
    double v = strtod(p, &end);
    if (end == p || errno == ERANGE) return NULL;
    p = end;
    *pp = p;
    JNode *n = jnode_new(JJ_NUM);
    if (n) n->num = v;
    return n;
}

/* At [ or {: the list, or the object with its keys. */
static JNode *jp_many(const char **pp, int depth) {
    const bool obj = **pp == '{';
    const char end = obj ? '}' : ']';
    JNode *n = depth < JP_MAX_DEPTH ? jnode_new(obj ? JJ_OBJ : JJ_ARR) : NULL;
    if (!n) return NULL;
    size_t *count = obj ? &n->n_keys : &n->n_items;
    JNode ***list = obj ? &n->vals : &n->items;
    const char *p = jp_ws(*pp + 1);
    if (*p == end) { *pp = p + 1; return n; }
    for (;;) {
        JNode *k = obj ? jp_string(&p) : NULL, *v = NULL;
        if (k) p = jp_ws(p);
        if (!obj || (k && *p++ == ':')) v = jp_value(&p, depth + 1);
        JNode **nv = v ? (JNode **)realloc(*list, (*count + 1) * sizeof(JNode *)) : NULL;
        if (nv) *list = nv;
        char **nk = nv && obj ? (char **)realloc(n->keys, (*count + 1) * sizeof(char *)) : NULL;
        if (nk) n->keys = nk;
        if (!nv || (obj && !nk)) { jnode_free(k); jnode_free(v); break; }
        if (obj) { nk[*count] = k->s; k->s = NULL; jnode_free(k); } /* the string moves over */
        nv[(*count)++] = v;
        p = jp_ws(p);
        if (*p == end) { *pp = p + 1; return n; }
        if (*p != ',') break;
        p = jp_ws(p + 1);
    }
    jnode_free(n);
    return NULL;
}

static JNode *jp_value_at(const char **pp, int depth) {
    const char *p = jp_ws(*pp);
    *pp = p;
    if (!*p) return NULL;
    if (*p == '"') return jp_string(pp);
    if (*p == '{' || *p == '[') return jp_many(pp, depth);
    if (p[0] == 't' && p[1] == 'r' && p[2] == 'u' && p[3] == 'e') {
        *pp = p + 4;
        JNode *n = jnode_new(JJ_BOOL);
        if (n) n->b = true;
        return n;
    }
    if (p[0] == 'f' && p[1] == 'a' && p[2] == 'l' && p[3] == 's' && p[4] == 'e') {
        *pp = p + 5;
        JNode *n = jnode_new(JJ_BOOL);
        if (n) n->b = false;
        return n;
    }
    if (*p == 'n' && p[1] == 'u' && p[2] == 'l' && p[3] == 'l') {
        *pp = p + 4;
        return jnode_new(JJ_NULL);
    }
    if (*p == '-' || (*p >= '0' && *p <= '9')) return jp_number(pp);
    return NULL;
}

static JNode *jp_value(const char **pp, int depth) {
    const char *start = jp_ws(*pp);
    JNode *n = jp_value_at(pp, depth);
    if (n) {
        n->raw = start;
        n->raw_len = (size_t)(*pp - start);
    }
    return n;
}

/* Parse one JSON value at *pos; on success *pos advances past it. */
JNode *json_parse_at(const char *text, size_t *pos) {
    const char *p = text + *pos;
    JNode *n = jp_value(&p, 0);
    if (!n) return NULL;
    *pos = (size_t)(p - text);
    return n;
}

const JNode *jd_get(const JNode *o, const char *key) {
    if (!o || o->type != JJ_OBJ) return NULL;
    for (size_t i = 0; i < o->n_keys; i++) {
        if (strcmp(o->keys[i], key) == 0) return o->vals[i];
    }
    return NULL;
}

bool jd_is_str(const JNode *n) { return n && n->type == JJ_STR; }
bool jd_is_num(const JNode *n) { return n && n->type == JJ_NUM; }

/* Small models quote numbers. Plain decimals only: no hex, inf or spaces. */
bool jd_as_num(const JNode *n, double *out) {
    char *end;
    if (jd_is_num(n)) { *out = n->num; return true; }
    if (!jd_is_str(n) || !n->s[0] || n->s[strspn(n->s, "0123456789.-")] != '\0') return false;
    *out = strtod(n->s, &end);
    return end != n->s && *end == '\0' && isfinite(*out);
}

/* JSON-escape a string into a bounded buffer. Bytes >= 0x80 are validated
 * as UTF-8; anything malformed (Windows cp1252/cp850 console input, broken
 * or truncated sequences, surrogates, overlongs) is replaced with U+FFFD so
 * the request body is always valid UTF-8/JSON - strict servers reject the
 * whole body otherwise ("Invalid body: failed to parse JSON value"). */
bool chat_json_escape(const char *src, char *dst, size_t cap) {
    static const char FFFD[3] = { (char)0xEF, (char)0xBF, (char)0xBD };
    size_t o = 0;
    for (size_t i = 0; src[i]; i++) {
        unsigned char c = (unsigned char)src[i];
        char tmp[8];
        size_t tl = 0;
        if (c == '"') { tmp[tl++] = '\\'; tmp[tl++] = '"'; }
        else if (c == '\\') { tmp[tl++] = '\\'; tmp[tl++] = '\\'; }
        else if (c == '\n') { tmp[tl++] = '\\'; tmp[tl++] = 'n'; }
        else if (c == '\r') { tmp[tl++] = '\\'; tmp[tl++] = 'r'; }
        else if (c == '\t') { tmp[tl++] = '\\'; tmp[tl++] = 't'; }
        else if (c < 0x20u) {
            static const char hx[] = "0123456789abcdef";
            tmp[tl++] = '\\'; tmp[tl++] = 'u'; tmp[tl++] = '0';
            tmp[tl++] = '0'; tmp[tl++] = hx[(c >> 4) & 0xFu];
            tmp[tl++] = hx[c & 0xFu];
        }
        else if (c < 0x80u) { tmp[tl++] = (char)c; }
        else {
            /* Determine the expected sequence shape; lo/hi bound the first
             * continuation byte (excludes overlongs and UTF-16 surrogates). */
            int need;
            unsigned char lo = 0x80u, hi = 0xBFu;
            if (c >= 0xC2u && c <= 0xDFu) need = 1;
            else if (c == 0xE0u) { need = 2; lo = 0xA0u; }
            else if (c >= 0xE1u && c <= 0xECu) need = 2;
            else if (c == 0xEDu) { need = 2; hi = 0x9Fu; }
            else if (c >= 0xEEu && c <= 0xEFu) need = 2;
            else if (c == 0xF0u) { need = 3; lo = 0x90u; }
            else if (c >= 0xF1u && c <= 0xF3u) need = 3;
            else if (c == 0xF4u) { need = 3; hi = 0x8Fu; }
            else need = 0; /* 0x80-0xC1 and 0xF5-0xFF are never valid leads */
            bool ok = (need > 0);
            for (int k = 1; ok && k <= need; k++) {
                unsigned char nx = (unsigned char)src[i + (size_t)k];
                unsigned char l = (k == 1) ? lo : 0x80u;
                unsigned char h = (k == 1) ? hi : 0xBFu;
                if (nx < l || nx > h) ok = false;
            }
            if (ok) {
                for (int k = 0; k <= need; k++) tmp[tl++] = (char)src[i + (size_t)k];
                i += (size_t)need;
            } else {
                tmp[tl++] = FFFD[0]; tmp[tl++] = FFFD[1]; tmp[tl++] = FFFD[2];
                size_t j = i + 1; /* skip orphan continuations of the break */
                while ((unsigned char)src[j] >= 0x80u && (unsigned char)src[j] <= 0xBFu) j++;
                i = j - 1;
            }
        }
        if (o + tl >= cap) return false;
        memcpy(dst + o, tmp, tl);
        o += tl;
    }
    dst[o] = '\0';
    return true;
}
