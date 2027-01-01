/* fd_lang.c - Arabic texts, letters and lines. See fd_lang.h. */
#include "fd_lang.h"

#include <stdio.h>
#include <string.h>

#include "fd_lang_ar.h"

bool fd_arabic;

#define N_AR (sizeof(AR) / sizeof(AR[0]))
#define SLOTS 4096u /* over twice the texts */
_Static_assert(N_AR < SLOTS / 2, "make SLOTS larger");

static const char *find(const char *en) {
    static uint16_t slot[SLOTS]; /* 1 + place in AR */
    static bool built;
    uint32_t h;
#define HASH(s) h = 5381; for (const char *p_ = (s); *p_; p_++) h = h * 33 + (unsigned char)*p_
    if (!built) {
        for (size_t i = 0; i < N_AR; i++) {
            HASH(AR[i][0]);
            while (slot[h % SLOTS]) h++;
            slot[h % SLOTS] = (uint16_t)(i + 1);
        }
        built = true;
    }
    HASH(en);
    for (; slot[h % SLOTS]; h++)
        if (strcmp(AR[slot[h % SLOTS] - 1][0], en) == 0) return AR[slot[h % SLOTS] - 1][1];
#undef HASH
    return NULL;
}

const char *T(const char *en) {
    if (!fd_arabic || !en[0]) return en;
    const char *ar = find(en);
    return ar ? ar : en;
}

/* ------------------------- filled-in messages -------------------------- */

enum { CAPS = 8 };
typedef struct { const char *p; size_t n; } Cap;

/* Length of the conversion at a '%', its letter in *conv. */
static size_t spec(const char *f, char *conv) {
    const size_t n = 1 + strcspn(f + 1, "diuxcsfg%");
    *conv = f[n];
    return n + (f[n] != '\0');
}

/* Does s look as if printf had made it from f? */
static bool match(const char *f, const char *s, Cap *cap, int n) {
    for (; *f && *f != '%'; f++, s++) if (*f != *s) return false;
    if (!*f) return !*s;
    char conv;
    f += spec(f, &conv);
    if (conv == '%') return *s == '%' && match(f, s + 1, cap, n);
    if (n == CAPS) return false;
    size_t most = strlen(s);
    if (conv != 's') most = conv == 'c' ? most > 0 : strspn(s, "-+.0123456789");
    if (conv != 's' && !most) return false;
    for (size_t k = conv == 's' ? 0 : most; k <= most; k++) {
        cap[n] = (Cap){ s, k };
        if (match(f, s + k, cap, n + 1)) return true;
    }
    return false;
}

const char *fd_say(const char *msg, char *out, size_t cap) {
    if (!fd_arabic || !msg[0]) return msg;
    const char *ar = find(msg);
    if (ar) return ar;
    if (strncmp(msg, "REFUSED: ", 9) == 0) { /* the forms show what follows alone: it has a pattern of its own */
        char why[300];
        snprintf(out, cap, T("REFUSED: %s"), fd_say(msg + 9, why, sizeof(why)));
        return out;
    }
    Cap best[CAPS], c[CAPS];
    bool semis = false;
    size_t most = 3; /* letters of the pattern itself; fewer would fit anything */
    for (size_t i = 0; i < N_AR; i++) {
        size_t own = 0;
        if ((AR[i][0][0] != msg[0] && AR[i][0][0] != '%') || !match(AR[i][0], msg, c, 0)) continue;
        for (const char *f = AR[i][0]; *f; own++) {
            char conv;
            if (*f != '%') { f++; continue; }
            f += spec(f, &conv);
            own--;
        }
        if (own <= most || own == strlen(AR[i][0])) continue;
        most = own;
        ar = AR[i][1];
        semis = strstr(AR[i][0], "; ") != NULL;
        memcpy(best, c, sizeof(best));
    }
    size_t n = 0;
    int k = 0;
    const char *semi = strstr(msg, "; ");
    if (semi && !semis) { /* a list of messages */
        char part[200], b[300];
        if ((size_t)(semi - msg) >= sizeof(part)) return msg;
        snprintf(part, sizeof(part), "%.*s", (int)(semi - msg), msg);
        snprintf(out, cap, "%s؛ ", fd_say(part, b, sizeof(b)));
        n = strlen(out);
        const char *rest = fd_say(semi + 2, b, sizeof(b));
        snprintf(out + n, cap - n, "%s", rest);
        return out;
    }
    if (!ar) return msg;
    while (*ar && n + 1 < cap) {
        if (*ar != '%') { out[n++] = *ar++; continue; }
        char conv, part[200], b[256];
        ar += spec(ar, &conv);
        if (conv == '%') { out[n++] = '%'; continue; }
        snprintf(part, sizeof(part), "%.*s", (int)(best[k].n < 199 ? best[k].n : 199), best[k].p);
        const char *in = conv == 's' && best[k].n < 199 ? fd_say(part, b, sizeof(b)) : part;
        const int w = snprintf(out + n, cap - n, "%s", in);
        n = w < 0 || (size_t)w >= cap - n ? cap - 1 : n + (size_t)w;
        k++;
    }
    while (n && ((unsigned char)out[n - 1] & 0xC0) == 0x80 && n + 1 >= cap) n--; /* whole letters */
    out[n] = '\0';
    return out;
}

/* ------------------------------ letters -------------------------------- */

uint32_t fd_utf8(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    const int n = s[0] >= 0xF0 ? 3 : s[0] >= 0xE0 ? 2 : s[0] >= 0xC0 ? 1 : 0;
    uint32_t c = n == 3 ? s[0] & 7u : n == 2 ? s[0] & 15u : n ? s[0] & 31u : s[0];
    for (int i = 1; i <= n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *p += 1; return s[0]; }
        c = c << 6 | (s[i] & 0x3Fu);
    }
    *p += n + 1;
    return c;
}

/* U+0621..064A: the first of its joined forms, of which there are 1, 2 or 4
 * (alone, at the end, at the start, in the middle). */
static const struct { uint16_t form; uint8_t n; } LETTER[] = {
    { 0xFE80, 1 }, { 0xFE81, 2 }, { 0xFE83, 2 }, { 0xFE85, 2 }, { 0xFE87, 2 }, { 0xFE89, 4 },
    { 0xFE8D, 2 }, { 0xFE8F, 4 }, { 0xFE93, 2 }, { 0xFE95, 4 }, { 0xFE99, 4 }, { 0xFE9D, 4 },
    { 0xFEA1, 4 }, { 0xFEA5, 4 }, { 0xFEA9, 2 }, { 0xFEAB, 2 }, { 0xFEAD, 2 }, { 0xFEAF, 2 },
    { 0xFEB1, 4 }, { 0xFEB5, 4 }, { 0xFEB9, 4 }, { 0xFEBD, 4 }, { 0xFEC1, 4 }, { 0xFEC5, 4 },
    { 0xFEC9, 4 }, { 0xFECD, 4 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 },
    { 0, 5 } /* the stretching line joins on both sides */, { 0xFED1, 4 }, { 0xFED5, 4 },
    { 0xFED9, 4 }, { 0xFEDD, 4 }, { 0xFEE1, 4 }, { 0xFEE5, 4 }, { 0xFEE9, 4 }, { 0xFEED, 2 },
    { 0xFEEF, 2 }, { 0xFEF1, 4 } };
static const struct { uint16_t cp, form; uint8_t n; } MORE[] = { /* Persian, Kurdish, Urdu */
    { 0x067E, 0xFB56, 4 }, { 0x0686, 0xFB7A, 4 }, { 0x0698, 0xFB8A, 2 }, { 0x06A9, 0xFB8E, 4 },
    { 0x06AF, 0xFB92, 4 }, { 0x06CC, 0xFBFC, 4 }, { 0x06A4, 0xFB6A, 4 } };

static int forms(uint32_t c, uint32_t *form) {
    if (c >= 0x621 && c <= 0x64A) { *form = LETTER[c - 0x621].form; return LETTER[c - 0x621].n; }
    for (size_t i = 0; c >= 0x67E && c <= 0x6CC && i < sizeof(MORE) / sizeof(MORE[0]); i++)
        if (MORE[i].cp == c) { *form = MORE[i].form; return MORE[i].n; }
    return 0;
}

/* Vowel signs, accents apart from their letter and the like take no cell of their
 * own. ponytail: they are left out; a cell holds one character, and names and notes
 * are written without them */
static bool is_mark(uint32_t c) {
    if (c < 0x300 || (c >= 0x621 && c <= 0x64A)) return false; /* most are */
    return c <= 0x36F || (c >= 0x591 && c <= 0x5BD) || (c >= 0x64B && c <= 0x65F) || c == 0x670 ||
           (c >= 0x610 && c <= 0x61A) || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) ||
           (c >= 0x2060 && c <= 0x2069) || (c >= 0x20D0 && c <= 0x20FF) || (c >= 0xFE00 && c <= 0xFE0F) ||
           (c >= 0xFE20 && c <= 0xFE2F) || c == 0xFEFF || (c >= 0x1F3FB && c <= 0x1F3FF) || c >= 0xE0000;
}

/* What terminals draw over two cells: Unicode 16, East Asian Width W and F. */
static const uint32_t WIDE[][2] = {
    { 0x1100, 0x115F }, { 0x231A, 0x231B }, { 0x2329, 0x232A }, { 0x23E9, 0x23EC }, { 0x23F0, 0x23F0 },
    { 0x23F3, 0x23F3 }, { 0x25FD, 0x25FE }, { 0x2614, 0x2615 }, { 0x2630, 0x2637 }, { 0x2648, 0x2653 },
    { 0x267F, 0x267F }, { 0x268A, 0x268F }, { 0x2693, 0x2693 }, { 0x26A1, 0x26A1 }, { 0x26AA, 0x26AB },
    { 0x26BD, 0x26BE }, { 0x26C4, 0x26C5 }, { 0x26CE, 0x26CE }, { 0x26D4, 0x26D4 }, { 0x26EA, 0x26EA },
    { 0x26F2, 0x26F3 }, { 0x26F5, 0x26F5 }, { 0x26FA, 0x26FA }, { 0x26FD, 0x26FD }, { 0x2705, 0x2705 },
    { 0x270A, 0x270B }, { 0x2728, 0x2728 }, { 0x274C, 0x274C }, { 0x274E, 0x274E }, { 0x2753, 0x2755 },
    { 0x2757, 0x2757 }, { 0x2795, 0x2797 }, { 0x27B0, 0x27B0 }, { 0x27BF, 0x27BF }, { 0x2B1B, 0x2B1C },
    { 0x2B50, 0x2B50 }, { 0x2B55, 0x2B55 }, { 0x2E80, 0x303E }, { 0x3041, 0x3247 }, { 0x3250, 0xA4C6 },
    { 0xA960, 0xA97C }, { 0xAC00, 0xD7A3 }, { 0xF900, 0xFAFF }, { 0xFE10, 0xFE19 }, { 0xFE30, 0xFE6B },
    { 0xFF01, 0xFF60 }, { 0xFFE0, 0xFFE6 }, { 0x16FE0, 0x1B2FB }, { 0x1D300, 0x1D376 },
    { 0x1F004, 0x1F004 }, { 0x1F0CF, 0x1F0CF }, { 0x1F18E, 0x1F18E }, { 0x1F191, 0x1F19A },
    { 0x1F200, 0x1F320 }, { 0x1F32D, 0x1F335 }, { 0x1F337, 0x1F37C }, { 0x1F37E, 0x1F393 },
    { 0x1F3A0, 0x1F3CA }, { 0x1F3CF, 0x1F3D3 }, { 0x1F3E0, 0x1F3F0 }, { 0x1F3F4, 0x1F3F4 },
    { 0x1F3F8, 0x1F43E }, { 0x1F440, 0x1F440 }, { 0x1F442, 0x1F4FC }, { 0x1F4FF, 0x1F53D },
    { 0x1F54B, 0x1F54E }, { 0x1F550, 0x1F567 }, { 0x1F57A, 0x1F57A }, { 0x1F595, 0x1F596 },
    { 0x1F5A4, 0x1F5A4 }, { 0x1F5FB, 0x1F64F }, { 0x1F680, 0x1F6C5 }, { 0x1F6CC, 0x1F6CC },
    { 0x1F6D0, 0x1F6D2 }, { 0x1F6D5, 0x1F6DF }, { 0x1F6EB, 0x1F6EC }, { 0x1F6F4, 0x1F6FC },
    { 0x1F7E0, 0x1F7F0 }, { 0x1F90C, 0x1F93A }, { 0x1F93C, 0x1F945 }, { 0x1F947, 0x1F9FF },
    { 0x1FA70, 0x1FAF8 }, { 0x20000, 0x3FFFD } };

int fd_width_of(uint32_t c) {
    if (is_mark(c)) return 0;
    if (c < WIDE[0][0] || (c >= 0xFE70 && c < 0xFF01)) return 1; /* most are */
    for (size_t i = 0; i < sizeof(WIDE) / sizeof(WIDE[0]) && c >= WIDE[i][0]; i++)
        if (c <= WIDE[i][1]) return 2;
    return 1;
}

static int lam_alef(uint32_t alef) { /* the four letters that melt into one */
    return alef == 0x622 ? 0xFEF5 : alef == 0x623 ? 0xFEF7 : alef == 0x625 ? 0xFEF9
           : alef == 0x627 ? 0xFEFB : 0;
}

static size_t shape(uint32_t *c, size_t n) {
    size_t out = 0;
    bool before = false; /* the letter before reaches out to this one */
    for (size_t i = 0; i < n; i++) {
        uint32_t f = 0, g = 0;
        const int k = forms(c[i], &f);
        const int melt = c[i] == 0x644 && i + 1 < n ? lam_alef(c[i + 1]) : 0;
        if (melt) {
            c[out++] = (uint32_t)melt + before;
            before = false;
            i++;
            continue;
        }
        const bool after = k >= 4 && i + 1 < n && forms(c[i + 1], &g) >= 2;
        c[out++] = k == 0 || k == 5 ? c[i]
                   : f + (k == 1 ? 0u : before && after ? 3u : after ? 2u : before ? 1u : 0u);
        before = k >= 4;
    }
    return out;
}

/* -------------------------------- lines -------------------------------- */

typedef enum { TY_NONE, TY_L, TY_R, TY_D } Ty;

static Ty type(uint32_t c) {
    if (c < 0x80) return c >= '0' && c <= '9' ? TY_D : (c | 32) >= 'a' && (c | 32) <= 'z' ? TY_L : TY_NONE;
    if (c >= 0xFE80 && c <= 0xFEFC) return TY_R; /* most are: joined letters */
    if ((c >= 0x660 && c <= 0x669) || (c >= 0x6F0 && c <= 0x6F9)) return TY_D;
    if (c == 0x60C || c == 0x61B || c == 0x61F || c == 0x66A) return TY_NONE; /* , ; ? % */
    if ((c >= 0x590 && c < 0x900) || (c >= 0xFB1D && c < 0xFE00) || (c >= 0xFE70 && c < 0xFEFF)) return TY_R;
    if (c < 0xC0 || c == 0xD7 || c == 0xF7 || (c >= 0x2000 && c < 0x2C00) ||
        (c >= 0x3000 && c < 0x3040) || c >= 0x1F000) return TY_NONE;
    return TY_L;
}

static uint32_t turned(uint32_t c) {
    static const uint32_t P[][2] = { { '(', ')' }, { '[', ']' }, { '{', '}' }, { '<', '>' },
        { 0xAB, 0xBB }, { 0x2039, 0x203A }, { 0x256D, 0x256E }, { 0x2570, 0x256F },
        { 0x258C, 0x2590 }, { 0x258F, 0x2595 } };
    if (c == ' ' || (c > 0xBB && c < 0x2039) || c > 0x2595) return c; /* most are */
    for (size_t i = 0; i < sizeof(P) / sizeof(P[0]); i++) {
        if (c == P[i][0]) return P[i][1];
        if (c == P[i][1]) return P[i][0];
    }
    return c == 0x258E ? 0x2595 : c; /* there is no quarter block for the right */
}

/* The end of the number that starts at i: 12:30, 2026-12-25, 1,250.50, 45%,
 * and a phone number with its blanks. */
static size_t number(const uint32_t *c, size_t i, size_t n) {
    const bool phone = c[i] == '+' || c[i] == '0';
    bool clock = false;
    if (type(c[i]) != TY_D) i++; /* its sign */
    for (; i < n; i++) {
        if (type(c[i]) == TY_D) continue;
        if (i + 1 >= n || type(c[i + 1]) != TY_D || c[i] > 0x7F) break;
        clock = clock || c[i] == ':';
        if (!strchr(".,:/-", (int)c[i]) && !(c[i] == ' ' && phone && !clock)) break;
    }
    return i < n && c[i] == '%' ? i + 1 : i;
}

static bool is_num(const uint32_t *c, size_t i, size_t n) {
    return type(c[i]) == TY_D || (c[i] < 0x80 && c[i] && strchr("+-$#", (int)c[i]) && i + 1 < n &&
                                  type(c[i + 1]) == TY_D);
}

/* One stretch of text: which way each cell runs. Even = from the left. A short
 * form of the Unicode rules (UAX 9) that keeps dates and phone numbers whole. */
static void levels(const uint32_t *c, uint8_t *lev, size_t n, bool rtl) {
    size_t i = 0, r = 0, l = 0;
    bool first_r = false;
    for (; i < n; i++) {
        const Ty t = type(c[i]);
        if (t == TY_R && !l && !r) first_r = true;
        r += t == TY_R;
        l += t == TY_L || t == TY_D;
    }
    if (!r) { /* English, a number, or only signs */
        memset(lev, l ? (rtl ? 2 : 0) : rtl, n);
        return;
    }
    const bool para = rtl || first_r;
    memset(lev, para, n);
    for (i = 0; i < n;) {
        const Ty t = type(c[i]);
        if (t == TY_R && !para) { /* up to its last letter or number */
            size_t e = i + 1;
            for (size_t k = e; k < n && type(c[k]) != TY_L; k++) if (type(c[k]) != TY_NONE) e = k + 1;
            if (e < n && c[e] == '%') e++;
            memset(lev + i, 1, e - i);
            for (; i < e;) {
                const size_t k = is_num(c, i, e) ? number(c, i, e) : i;
                if (k > i) memset(lev + i, 2, k - i);
                i = k > i ? k : i + 1;
            }
            continue;
        }
        size_t e = i;
        if (is_num(c, i, n)) e = number(c, i, n);
        const uint32_t next = i + 1 < n ? c[i + 1] : 0;
        if (para && (t == TY_L || (e > i && e < n && type(c[e]) == TY_L) ||
                     (c[i] == '/' && type(next) == TY_L))) { /* a path, a command */
            int open = 0;
            for (size_t k = i; k < n && type(c[k]) != TY_R; k++) {
                open += c[k] == '(' || c[k] == '[';
                if (type(c[k]) == TY_L) e = k + 1;
                else if (is_num(c, k, n)) k = (e = number(c, k, n)) - 1;
                else if (c[k] == ')' || c[k] == ']') {
                    if (open-- <= 0) break; /* it closes a bracket of the Arabic text */
                    e = k + 1;
                }
            }
        }
        if (para && e > i) memset(lev + i, 2, e - i);
        i = e > i ? e : i + 1;
    }
}

static void reverse(uint32_t *c, size_t n) {
    for (size_t i = 0; i < n / 2; i++) {
        const uint32_t t = c[i];
        c[i] = c[n - 1 - i];
        c[n - 1 - i] = t;
    }
}

/* Puts a line with right-to-left letters in it in the order in which its cells stand. */
static void order(uint32_t *c, size_t n, bool mirror) {
    uint8_t lev[FD_CELLS];
    for (size_t i = 0; i < n;) { /* columns are kept apart by two blanks or more */
        size_t e = i, gap;
        for (gap = 0; e < n && gap < 2; e++) gap = c[e] == ' ' ? gap + 1 : 0;
        e -= gap;
        size_t b = i;
        while (b < e && c[b] == ' ') b++;
        memset(lev + i, mirror, b - i);
        levels(c + b, lev + b, e - b, mirror);
        for (i = e; i < n && c[i] == ' '; i++) lev[i] = mirror;
    }
    for (size_t i = 0; i < n; i++) if (lev[i] == 1) c[i] = turned(c[i]);
    for (int l = 2; l > (mirror ? 1 : 0); l--)
        for (size_t i = 0, e; i < n; i = e + 1) {
            for (e = i; e < n && lev[e] >= l; e++) {}
            reverse(c + i, e - i);
        }
}

size_t fd_cells(const char *s, uint32_t c[FD_CELLS], size_t w, bool mirror) {
    size_t n = 0, twice = 0;
    bool rtl = mirror; /* most lines of an English screen have nothing to join or to order */
    if (w > FD_CELLS) w = FD_CELLS;
    if ((unsigned char)s[0] == 0xE2 && s[1] && s[2] && !s[3]) { /* one sign of a frame, as most calls are */
        const char *p = s;
        const uint32_t u = fd_utf8(&p);
        if (u >= 0x2500 && u < 0x25FD) {
            c[0] = mirror ? turned(u) : u;
            return w > 0;
        }
    }
    while (*s && n < FD_CELLS) {
        const uint32_t u = (unsigned char)*s < 0x80 ? (unsigned char)*s++ : fd_utf8(&s);
        const int cw = fd_width(u);
        if (!cw) continue;
        twice += cw == 2;
        rtl = rtl || (u >= 0x590u && u < 0x900u) || (u >= 0xFB1Du && u < 0xFF00u);
        /* Stored or model text must not reach the terminal as a control. */
        c[n++] = u < 0x20u || (u >= 0x7Fu && u < 0xA0u) || (u >= 0xD800u && u < 0xE000u) || u > 0x10FFFFu ? '?' : u;
    }
    if (rtl) n = shape(c, n);
    if (twice) { /* the last ones that find room, with the mark of a cut */
        size_t cols = 0, k = 0;
        while (k < n && cols + (size_t)fd_width(c[k]) <= w) cols += (size_t)fd_width(c[k++]);
        if (k < n) {
            while (k && cols == w) cols -= (size_t)fd_width(c[--k]);
            if (w) c[k++] = 0x2026u;
            n = k;
        }
    } else if (n > w) {
        size_t k = w;
        while (k < n && c[k] == ' ') k++;
        if (w && k < n) c[w - 1] = 0x2026u; /* blanks alone are no loss */
        n = w;
    }
    if (rtl) order(c, n, mirror);
    if (!twice) return n;
    size_t all = 0;
    for (size_t i = 0; i < n; i++) all += (size_t)fd_width(c[i]);
    for (size_t i = n, to = all; i-- > 0;) { /* from the end: nothing is written over */
        const uint32_t u = c[i];
        if (fd_width(u) == 2) c[--to] = FD_HALF;
        c[--to] = u;
    }
    return all;
}

size_t fd_cols(const char *s) {
    size_t n = 0;
    uint32_t was = 0;
    while (*s) {
        const uint32_t c = fd_utf8(&s);
        const int cw = fd_width(c);
        if (!cw) continue;
        n += was == 0x644 && lam_alef(c) ? 0u : (size_t)cw;
        was = c;
    }
    return n;
}

void fd_unbidi(const uint32_t *c, uint16_t *to, size_t n) {
    for (size_t i = 0; i < n; i++) to[i] = (uint16_t)i;
    for (size_t i = 0; i < n; i++) {
        if (type(c[i]) != TY_R) continue;
        size_t e = i + 1; /* to the last such letter before a Latin one */
        for (size_t k = e; k < n && type(c[k]) != TY_L; k++) if (type(c[k]) == TY_R) e = k + 1;
        for (size_t k = i; k < e; k++) to[k] = (uint16_t)(i + e - 1 - k);
        for (size_t k = i; k < e;) { /* it turns the numbers in between back */
            size_t d = k;
            while (d < e && (type(c[to[d]]) == TY_D ||
                             (d > k && d + 1 < e && type(c[to[d + 1]]) == TY_D && c[to[d]] < 0x80 &&
                              strchr(".,:/", (int)c[to[d]])))) d++;
            for (size_t a = k, b = d; a + 1 < b; a++) {
                const uint16_t t = to[a];
                to[a] = to[--b];
                to[b] = t;
            }
            k = d > k ? d : k + 1;
        }
        i = e - 1;
    }
}

/* ------------------------------- keyboard ------------------------------ */

int fd_key_latin(uint32_t cp) {
    static const struct { uint16_t cp; char k; } K[] = {
        { 0x636, 'q' }, { 0x635, 'w' }, { 0x62B, 'e' }, { 0x642, 'r' }, { 0x641, 't' }, { 0x63A, 'y' },
        { 0x639, 'u' }, { 0x647, 'i' }, { 0x62E, 'o' }, { 0x62D, 'p' }, { 0x62C, '[' }, { 0x62F, ']' },
        { 0x634, 'a' }, { 0x633, 's' }, { 0x64A, 'd' }, { 0x628, 'f' }, { 0x644, 'g' }, { 0x627, 'h' },
        { 0x62A, 'j' }, { 0x646, 'k' }, { 0x645, 'l' }, { 0x643, ';' }, { 0x626, 'z' }, { 0x621, 'x' },
        { 0x624, 'c' }, { 0x631, 'v' }, { 0xFEFB, 'b' }, { 0x649, 'n' }, { 0x629, 'm' }, { 0x648, ',' },
        { 0x632, '.' }, { 0x638, '/' }, { 0x61F, '?' } };
    if (cp >= 0x660 && cp <= 0x669) return '0' + (int)(cp - 0x660);
    if (cp >= 0x6F0 && cp <= 0x6F9) return '0' + (int)(cp - 0x6F0);
    for (size_t i = 0; i < sizeof(K) / sizeof(K[0]); i++) if (K[i].cp == cp) return K[i].k;
    return 0;
}

/* ------------------------------ from paper ----------------------------- */

bool fd_is_arabic(uint32_t c) { return type(c) == TY_R; }

/* A joined form as the plain letter; two for lam and alef in one. */
static uint32_t plain(uint32_t c, uint32_t *second) {
    *second = 0;
    if (c >= 0xFEF5 && c <= 0xFEFC) {
        *second = (const uint32_t[]){ 0x622, 0x623, 0x625, 0x627 }[(c - 0xFEF5) / 2];
        return 0x644;
    }
    if (c == 0x6BE || (c >= 0xFBAA && c <= 0xFBAD)) return 0x647; /* a heh of Urdu: the same shape */
    if (c < 0xFB50 || c > 0xFEFC) return c;
    for (size_t i = 0; i < sizeof(LETTER) / sizeof(LETTER[0]); i++)
        if (LETTER[i].form && c >= LETTER[i].form && c < (uint32_t)LETTER[i].form + LETTER[i].n) return (uint32_t)(0x621 + i);
    for (size_t i = 0; i < sizeof(MORE) / sizeof(MORE[0]); i++)
        if (c >= MORE[i].form && c < (uint32_t)MORE[i].form + MORE[i].n) return MORE[i].cp;
    return c;
}

/* Turns a stretch round, but not the words and numbers in it that run from the
 * left: "12/05", "D0120", "Dr. Kim". */
static void turn_round(uint32_t *c, size_t n) {
    reverse(c, n);
    for (size_t i = 0; i < n; i++) if (type(c[i]) == TY_NONE) c[i] = turned(c[i]);
    for (size_t i = 0; i < n; i++) {
        if (type(c[i]) != TY_L && type(c[i]) != TY_D) continue;
        bool word = type(c[i]) == TY_L;
        size_t last = i;
        for (size_t k = i + 1; k < n && type(c[k]) != TY_R; k++) {
            const Ty t = type(c[k]);
            if (t == TY_NONE) continue;
            if (k - last > 1 && !word && t != TY_L && !(k - last == 2 && c[k - 1] < 0x80 && strchr(".,:/-", (int)c[k - 1]))) break;
            word = word || t == TY_L;
            last = k;
        }
        reverse(c + i, last + 1 - i);
        for (; i <= last; i++) if (type(c[i]) == TY_NONE) c[i] = turned(c[i]); /* as it was */
    }
}

/* ponytail: vowel signs are dropped: where they stand on paper does not say after which letter */
size_t fd_as_typed(const uint32_t *seen, size_t n, uint32_t *out) {
    size_t m = 0, r = 0, l = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t second;
        const uint32_t c = plain(seen[i], &second);
        if (is_mark(c)) continue;
        if (second) out[m++] = second;
        out[m++] = c;
        /* Inside a word these two look like the Persian ones, and many programs write
         * those down. ponytail: Persian and Urdu text gets Arabic letters, too */
        if (m > 1 && forms(out[m - 2], &second) && (c == 0x6CC || c == 0x6A9)) out[m - 1] = c == 0x6CC ? 0x64A : 0x643;
        r += type(c) == TY_R;
        l += type(c) == TY_L;
    }
    if (r > l) turn_round(out, m);
    else for (size_t i = 0; r && i < m; i++) { /* Arabic words in a line that runs from the left */
        size_t last = i;
        if (type(out[i]) != TY_R) continue;
        for (size_t k = i + 1; k < m && type(out[k]) != TY_L; k++) if (type(out[k]) == TY_R) last = k;
        turn_round(out + i, last + 1 - i);
        i = last;
    }
    return m;
}
