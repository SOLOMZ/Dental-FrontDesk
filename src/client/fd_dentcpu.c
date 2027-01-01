/* fd_dentcpu.c - see fd_dentcpu.h.
 *
 * Mirrors dentharness/src/agent.asm + dicom.asm and the reference model in
 * dentharness/tools/train_export_dnet.py. Activations are HWC float32; one
 * ROI is processed at a time, so memory stays flat.
 */
#define _POSIX_C_SOURCE 200809L

#include "fd_dentcpu.h"
#include "fd_sha256.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* From dentharness/config.inc via the Makefile, as dentasm compiles them in. */
#ifndef FD_DNET_UNTRAINED
#define FD_DNET_UNTRAINED 1
#endif

#define COARSE_RES 256
#define FINE_RES 224
#define GRID 16
#define MAX_ROI 8
#define MAX_PIXELS (32u * 1024u * 1024u)
#define MAX_FILE (96L * 1024L * 1024L)

/* ------------------------------- input -------------------------------- */

static unsigned char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    unsigned char *b = NULL;
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) sz = ftell(f);
    if (sz > 0 && sz <= MAX_FILE && fseek(f, 0, SEEK_SET) == 0) {
        b = malloc((size_t)sz);
        if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) {
            free(b);
            b = NULL;
        }
    }
    fclose(f);
    *n = b ? (size_t)sz : 0;
    return b;
}

static uint32_t le16(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}
static uint32_t le32(const unsigned char *p) {
    return le16(p) | le16(p + 2) << 16;
}

/* The file is untrusted: every length is checked, nesting is capped, and only
 * top-level attributes count (an icon's Rows or pixels cannot leak in). */
#define UNDEF 0xFFFFFFFFu
#define DEPTH_MAX 12
typedef const unsigned char *Ptr;
typedef struct {
    double slope, icpt, wc, ww;
    bool has_wc, has_ww, voi_lut, mod_lut, encaps, lut_desc;
    uint32_t rows, cols, spp, ba, bs, hb, pr;
    double frames;
    uint32_t lut_n, lut_first, lut_bits;
    size_t lut_len, pix_len;
    Ptr lut, pix;
    char ts[68], photo[20], fn[20];
    bool in_voi; /* inside the first VOI LUT Sequence item */
} Dcm;

static void dcm_text(char *dst, size_t cap, Ptr v, size_t n) {
    while (n && *v == ' ') { v++; n--; }
    if (n > cap - 1) n = cap - 1;
    while (n && (v[n - 1] == ' ' || v[n - 1] == 0)) n--;
    memcpy(dst, v, n);
    dst[n] = 0;
    for (char *p = dst; *p; p++) if (*p < 32 || *p > 126) *p = '?';
}

/* First value of a DS / IS attribute. */
static bool dcm_num(Ptr v, size_t n, double *out) {
    char b[40];
    size_t m = 0;
    while (n && *v == ' ') { v++; n--; }
    while (m < n && m < sizeof(b) - 1 && v[m] != '\\' && v[m] != 0) {
        /* strtod alone would also take "inf", "nan" and hex */
        if (!strchr("0123456789+-.eE ", v[m])) return false;
        b[m] = (char)v[m];
        m++;
    }
    b[m] = 0;
    char *end;
    *out = strtod(b, &end);
    while (*end == ' ') end++;
    return end != b && !*end && isfinite(*out);
}

static bool dcm_take(Dcm *d, uint32_t tag, Ptr v, size_t n) {
    uint32_t *us = NULL;
    double *ds = NULL;
    switch (tag) {
        case 0x00280010: us = &d->rows; break;
        case 0x00280011: us = &d->cols; break;
        case 0x00280002: us = &d->spp; break;
        case 0x00280100: us = &d->ba; break;
        case 0x00280101: us = &d->bs; break;
        case 0x00280102: us = &d->hb; break;
        case 0x00280103: us = &d->pr; break;
        case 0x00280008: ds = &d->frames; break;
        case 0x00281050: ds = &d->wc; d->has_wc = true; break;
        case 0x00281051: ds = &d->ww; d->has_ww = true; break;
        case 0x00281052: ds = &d->icpt; break;
        case 0x00281053: ds = &d->slope; break;
        case 0x00280004: dcm_text(d->photo, sizeof(d->photo), v, n); break;
        case 0x00281056: dcm_text(d->fn, sizeof(d->fn), v, n); break;
        case 0x7FE00010: d->pix = v; d->pix_len = n; break;
        default: break;
    }
    if (us) {
        if (n < 2) return false;
        *us = le16(v);
    }
    return !ds || dcm_num(v, n, ds);
}

static bool dcm_take_lut(Dcm *d, uint32_t tag, Ptr v, size_t n) {
    if (tag == 0x00283002 && !d->lut_desc) {
        if (n < 6) return false;
        d->lut_n = le16(v) ? le16(v) : 65536;
        d->lut_first = le16(v + 2);
        d->lut_bits = le16(v + 4);
        d->lut_desc = true;
    } else if (tag == 0x00283006 && !d->lut) {
        d->lut = v;
        d->lut_len = n;
    }
    return true;
}

/* One element header; returns the value position or NULL. */
static Ptr dcm_header(Ptr p, Ptr end, bool expl, uint32_t *tag, uint32_t *len, bool *un) {
    if (end - p < 8) return NULL;
    *tag = le16(p) << 16 | le16(p + 2);
    *un = false;
    if (!expl || *tag >> 16 == 0xFFFE) {
        *len = le32(p + 4);
        return p + 8;
    }
    static const char LONG[] = "OBOWSQUNUTODOFOLOVSVUCURUV";
    *un = p[4] == 'U' && p[5] == 'N';
    for (const char *l = LONG; *l; l += 2) {
        if (p[4] == (unsigned char)l[0] && p[5] == (unsigned char)l[1]) {
            if (end - p < 12) return NULL;
            *len = le32(p + 8);
            return p + 12;
        }
    }
    *len = le16(p + 6);
    return p + 8;
}

static Ptr dcm_seq(Dcm *d, Ptr p, Ptr end, int depth, bool expl, bool sized, bool voi, bool opaque);

/* Elements until `end`, or until an Item Delimitation (*closed = true).
 * Returns the position after them, NULL when malformed. */
static Ptr dcm_walk(Dcm *d, Ptr p, Ptr end, int depth, bool expl, bool *closed) {
    *closed = false;
    if (depth > DEPTH_MAX) return NULL;
    while (p < end) {
        uint32_t tag, len;
        bool un;
        Ptr v = dcm_header(p, end, expl, &tag, &len, &un);
        if (!v) return NULL;
        if (tag == 0xFFFEE00D) {
            if (depth == 0) return NULL;
            *closed = true;
            return v;
        }
        if (tag >> 16 == 0xFFFE) return NULL;
        const bool top = depth == 0;
        const bool voi = top && tag == 0x00283010;
        if (top && tag == 0x00283000) d->mod_lut = true;
        if (voi) d->voi_lut = true;
        const bool sub = expl && !un; /* UN content is Implicit VR */
        if (len == UNDEF) {
            const bool pix = tag == 0x7FE00010;
            if (pix && top) {
                d->encaps = true; /* compressed: refused by the caller */
                return end;
            }
            p = dcm_seq(d, v, end, depth + 1, sub, false, voi, pix);
            if (!p) return NULL;
            continue;
        }
        if ((size_t)(end - v) < len) return NULL;
        if (top && !dcm_take(d, tag, v, len)) return NULL;
        if (!top && d->in_voi && !dcm_take_lut(d, tag, v, len)) return NULL;
        if (voi && !dcm_seq(d, v, v + len, 1, sub, true, true, false)) return NULL;
        p = v + len;
    }
    return p;
}

static Ptr dcm_seq(Dcm *d, Ptr p, Ptr end, int depth, bool expl, bool sized, bool voi, bool opaque) {
    if (depth > DEPTH_MAX) return NULL;
    for (bool first = true; p < end; first = false) {
        if (end - p < 8) return NULL;
        uint32_t tag = le16(p) << 16 | le16(p + 2), len = le32(p + 4);
        p += 8;
        if (tag == 0xFFFEE0DD) return sized ? NULL : p;
        if (tag != 0xFFFEE000) return NULL;
        if (len == UNDEF && opaque) return NULL;
        if (len != UNDEF && (size_t)(end - p) < len) return NULL;
        Ptr stop = len == UNDEF ? end : p + len;
        if (!opaque) {
            bool closed;
            d->in_voi = voi && first;
            Ptr q = dcm_walk(d, p, stop, depth, expl, &closed);
            d->in_voi = false;
            if (!q || closed != (len == UNDEF)) return NULL;
            stop = q;
        }
        p = stop;
    }
    return sized ? p : NULL;
}

/* Presentation value 0..1 of modality value m (VOI LUT excluded). */
static double dcm_window(const Dcm *d, int fn, double m) {
    const double c = d->wc, w = d->ww;
    if (fn == 0) {
        double t = c - 0.5, h = (w - 1.0) / 2.0;
        return m <= t - h ? 0.0 : m > t + h ? 1.0 : (m - t) / (w - 1.0) + 0.5;
    }
    if (fn == 1)
        return m <= c - w / 2.0 ? 0.0 : m > c + w / 2.0 ? 1.0 : (m - c) / w + 0.5;
    return 1.0 / (1.0 + exp(fmin(fmax((m - c) * -4.0 / w, -700.0), 700.0)));
}

static const char *dcm_decode(Ptr file, size_t n, uint16_t **out, int *w, int *h) {
    Dcm d;
    memset(&d, 0, sizeof(d));
    d.slope = 1.0;
    d.spp = 1;
    d.frames = 1.0;
    Ptr p = file + 132, end = file + n;
    while (end - p >= 8 && le16(p) == 2) { /* meta group: always explicit */
        uint32_t tag, len;
        bool un;
        Ptr v = dcm_header(p, end, true, &tag, &len, &un);
        if (!v || len == UNDEF || (size_t)(end - v) < len) return "DICOM_MALFORMED";
        if (tag == 0x00020010) dcm_text(d.ts, sizeof(d.ts), v, len);
        p = v + len;
    }
    const bool expl = strcmp(d.ts, "1.2.840.10008.1.2.1") == 0;
    static const char TS[] = "DICOM_TRANSFER_SYNTAX (compressed or unusual; "
                             "decompress first, e.g. gdcmconv --raw)";
    if (!expl && strcmp(d.ts, "1.2.840.10008.1.2") != 0) return TS;
    bool closed;
    if (!dcm_walk(&d, p, end, 0, expl, &closed)) return "DICOM_MALFORMED";
    if (d.encaps) return TS;
    if (!d.pix) return "DICOM_NO_PIXEL_DATA";
    if (d.mod_lut) return "DICOM_MODALITY_LUT_SEQUENCE unsupported";
    const bool mono1 = strcmp(d.photo, "MONOCHROME1") == 0;
    if (d.spp != 1 || (!mono1 && strcmp(d.photo, "MONOCHROME2") != 0))
        return "DICOM_NOT_GRAYSCALE";
    if (d.frames < 1.0 || d.frames >= 2.0) return "DICOM_MULTIFRAME";
    if ((d.ba != 8 && d.ba != 16) || d.bs < 1 || d.bs > d.ba ||
        d.hb != d.bs - 1 || d.pr > 1) return "DICOM_BITS";
    const size_t px = (size_t)d.rows * d.cols;
    if (d.rows < 2 || d.cols < 2 || px > MAX_PIXELS) return "DICOM_SIZE";
    if (px * (d.ba / 8) > d.pix_len) return "DICOM_TRUNCATED_PIXEL_DATA";

    int fn = 0;
    const bool win = d.has_wc && d.has_ww;
    if (win) {
        if (!d.fn[0] || strcmp(d.fn, "LINEAR") == 0) fn = 0;
        else if (strcmp(d.fn, "LINEAR_EXACT") == 0) fn = 1;
        else if (strcmp(d.fn, "SIGMOID") == 0) fn = 2;
        else return "DICOM_VOI";
        if (fn == 0 ? d.ww < 1.0 : d.ww <= 0.0) return "DICOM_VOI";
    } else if (d.voi_lut) {
        if (!d.lut_desc || !d.lut || d.lut_bits < 8 || d.lut_bits > 16 ||
            (size_t)d.lut_n * 2 > d.lut_len) return "DICOM_VOI";
    }

    uint16_t *img = malloc(px * 2), *lut = malloc(65536 * 2);
    if (!img || !lut) {
        free(img);
        free(lut);
        return "OUT_OF_MEMORY";
    }
    const uint32_t mask = (1u << d.bs) - 1, sign = d.pr ? 1u << (d.bs - 1) : 0;
    uint32_t lo = 65535, hi = 0;
    for (size_t i = 0; i < px; i++) {
        uint32_t s = d.ba == 16 ? le16(d.pix + 2 * i) : d.pix[i];
        s = (s & mask) ^ sign;
        img[i] = (uint16_t)s;
        if (s < lo) lo = s;
        if (s > hi) hi = s;
    }
    double a = ((double)lo - sign) * d.slope + d.icpt;
    double b = ((double)hi - sign) * d.slope + d.icpt;
    if (a > b) { double t = a; a = b; b = t; }
    double first = d.lut_first;
    if (d.pr && first >= 32768.0) first -= 65536.0;
    for (uint32_t i = 0; i <= mask; i++) {
        double m = ((double)i - sign) * d.slope + d.icpt, y;
        if (win) {
            y = dcm_window(&d, fn, m);
        } else if (d.voi_lut) {
            double k = fmin(fmax(rint(m) - first, 0.0), d.lut_n - 1.0);
            y = le16(d.lut + 2 * (size_t)k) / (double)((1u << d.lut_bits) - 1);
        } else {
            y = b > a ? (m - a) / (b - a) : 0.0;
        }
        if (mono1) y = 1.0 - y;
        lut[i] = (uint16_t)rint(fmin(fmax(y, 0.0), 1.0) * 65535.0);
    }
    for (size_t i = 0; i < px; i++) img[i] = lut[img[i]];
    free(lut);
    *out = img;
    *w = (int)d.cols;
    *h = (int)d.rows;
    return NULL;
}

uint16_t *fd_dentcpu_load(const char *path, int *w, int *h, FILE *out) {
    size_t n;
    unsigned char *f = read_file(path, &n);
    uint16_t *img = NULL;
    const char *err = NULL;
    if (!f) {
        err = "IMAGE_UNREADABLE (missing, empty or over 96 MB)";
    } else if (n > 132 && memcmp(f + 128, "DICM", 4) == 0) {
        err = dcm_decode(f, n, &img, w, h);
    } else if (*w < 2 || *h < 2 || (size_t)*w * (size_t)*h > MAX_PIXELS || (size_t)*w * (size_t)*h * 2 != n) {
        err = "IMAGE_SIZE (not DICOM, and not a square 16-bit raw image)";
    } else {
        img = malloc(n);
        for (size_t i = 0; img && i < n / 2; i++) img[i] = (uint16_t)le16(f + 2 * i);
        if (!img) err = "OUT_OF_MEMORY";
    }
    free(f);
    if (err) fprintf(out, "# ERR: %s\n", err);
    return img;
}

/* --------------------------- preprocessing ---------------------------- */

static void axis(int n, int *i0, float *fr) {
    const float scale = (float)n / 256.0f;
    for (int i = 0; i < COARSE_RES; i++) {
        float s = ((float)i + 0.5f) * scale - 0.5f;
        s = fminf(fmaxf(s, 0.0f), (float)(n - 1));
        int k = (int)s < n - 2 ? (int)s : n - 2;
        i0[i] = k;
        fr[i] = s - (float)k;
    }
}

static float norm16(float v) { return v * (2.0f / 65535.0f) - 1.0f; }

static void downsample(const uint16_t *img, int w, int h, float *out) {
    int x0[COARSE_RES], y0[COARSE_RES];
    float fx[COARSE_RES], fy[COARSE_RES];
    axis(w, x0, fx);
    axis(h, y0, fy);
    for (int y = 0; y < COARSE_RES; y++) {
        const uint16_t *a = img + (size_t)y0[y] * (size_t)w, *b = a + w;
        for (int x = 0; x < COARSE_RES; x++) {
            int k = x0[x];
            float p = a[k], q = b[k];
            float t = p + fx[x] * ((float)a[k + 1] - p);
            float u = q + fx[x] * ((float)b[k + 1] - q);
            *out++ = norm16(rintf(t + fy[y] * (u - t)));
        }
    }
}

/* 224x224 window centred on (cx, cy), then contrast-limited equalisation. */
static void crop_clahe(const uint16_t *img, int w, int h, float cx, float cy, float *out) {
    int x0 = (int)(cx * (float)w) - FINE_RES / 2;
    int y0 = (int)(cy * (float)h) - FINE_RES / 2;
    if (x0 > w - FINE_RES) x0 = w - FINE_RES;
    if (y0 > h - FINE_RES) y0 = h - FINE_RES;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    enum { N = FINE_RES * FINE_RES, CLIP = 4 * N / 256 };
    uint32_t hist[256] = { 0 }, excess = 0, cdf = 0;
    float lut[256];
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < FINE_RES; y++) {
            for (int x = 0; x < FINE_RES; x++) {
                int sx = x0 + x, sy = y0 + y;
                int v = sx < w && sy < h ? img[(size_t)sy * (size_t)w + (size_t)sx] >> 8 : 0;
                if (pass) out[y * FINE_RES + x] = lut[v];
                else hist[v]++;
            }
        }
        if (pass) break;
        for (int i = 0; i < 256; i++) {
            if (hist[i] > CLIP) {
                excess += hist[i] - CLIP;
                hist[i] = CLIP;
            }
        }
        for (uint32_t i = 0; i < 256; i++) {
            cdf += hist[i] + excess / 256 + (i < excess % 256);
            lut[i] = norm16((float)((uint64_t)cdf * 65535 / N));
        }
    }
}

/* ------------------------------ network ------------------------------- */

typedef struct { const float *v; int d[4]; } Ten;
typedef struct { Ten *t; int n, i; bool bad; float *buf[4]; } Net;

static float half(uint32_t h) {
    uint32_t e = h >> 10 & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? (m ? NAN : INFINITY)
                        : ldexpf((float)(m | 1024), (int)e - 25);
    return h >> 15 ? -v : v;
}

static const float *next(Net *n, int a, int b, int c, int d) {
    static const float zero[1];
    if (n->bad || n->i >= n->n) { n->bad = true; return zero; }
    const Ten *t = &n->t[n->i++];
    if (t->d[0] != a || t->d[1] != b || t->d[2] != c || t->d[3] != d) n->bad = true;
    return t->v;
}

static int up8(int v) { return (v + 7) & ~7; }

static float hswish(float x) {
    return x * fminf(fmaxf(x + 3.0f, 0.0f), 6.0f) * (1.0f / 6.0f);
}
static float sigmoid(float x) { return 1.0f / (1.0f + expf(-x)); }

/* Nearest fp16 value of v in [0, 1]. The GPU engine keeps the proposal grid in
 * fp16, and which of several near-equal proposals wins depends on it. */
static float to_half(float v) {
    int e;
    frexpf(v, &e);
    if (e < -13) e = -13;
    return ldexpf(rintf(ldexpf(v, 11 - e)), e - 11);
}

/* 1x1 convolution. The weight block is transposed first so the inner loop is
 * y[] += a * w[], which any compiler vectorises without -ffast-math. */
static void conv1x1(Net *n, const float *x, int px, int c, int k, bool act, const float *res, float *y) {
    const int c8 = up8(c), k8 = up8(k);
    const float *w = next(n, k8, 1, 1, c8), *b = next(n, k8, 0, 0, 0);
    if (n->bad) return;
    float *wt = n->buf[3];
    for (int i = 0; i < k; i++)
        for (int j = 0; j < c; j++) wt[j * k + i] = w[i * c8 + j];
    for (int p = 0; p < px; p++, x += c, y += k) {
        float *restrict o = y;
        for (int i = 0; i < k; i++) o[i] = b[i];
        for (int j = 0; j < c; j += 4) { /* channel counts are multiples of 4 */
            const float *restrict q = wt + j * k;
            const float x0 = x[j], x1 = x[j + 1], x2 = x[j + 2], x3 = x[j + 3];
            for (int i = 0; i < k; i++)
                o[i] += x0 * q[i] + x1 * q[k + i] + x2 * q[2 * k + i] +
                        x3 * q[3 * k + i];
        }
        if (act) for (int i = 0; i < k; i++) o[i] = hswish(o[i]);
        if (res) for (int i = 0; i < k; i++) o[i] += res[p * k + i];
    }
}

static void dwconv(Net *n, const float *x, int r, int c, int stride, float *y) {
    const float *w = next(n, 3, 3, c, 0), *b = next(n, c, 0, 0, 0);
    if (n->bad) return;
    for (int i = 0; i < r; i += stride) {
        for (int j = 0; j < r; j += stride, y += c) {
            float *restrict o = y;
            for (int k = 0; k < c; k++) o[k] = b[k];
            for (int u = 0; u < 3; u++) {
                for (int v = 0; v < 3; v++) {
                    int yy = i + u - 1, xx = j + v - 1;
                    if (yy < 0 || yy >= r || xx < 0 || xx >= r) continue;
                    const float *restrict s = x + (yy * r + xx) * c;
                    const float *restrict q = w + (u * 3 + v) * c;
                    for (int k = 0; k < c; k++) o[k] += s[k] * q[k];
                }
            }
            for (int k = 0; k < c; k++) o[k] = hswish(o[k]);
        }
    }
}

/* Runs the backbone on n->buf[0] (res x res x 1). Returns the features. */
static const float *backbone(Net *n, int res, int stem, const int (*st)[3], int *side) {
    float *x = n->buf[0], *y = n->buf[1];
    const float *w = next(n, stem, 3, 3, 8), *b = next(n, stem, 0, 0, 0);
    if (n->bad) return x;
    int r = res / 2;
    for (int i = 0; i < r; i++) {
        for (int j = 0; j < r; j++) {
            for (int k = 0; k < stem; k++) {
                float s = b[k];
                for (int u = 0; u < 3; u++) {
                    for (int v = 0; v < 3; v++) {
                        int yy = 2 * i + u - 1, xx = 2 * j + v - 1;
                        if (yy >= 0 && yy < res && xx >= 0 && xx < res)
                            s += x[yy * res + xx] * w[(k * 9 + u * 3 + v) * 8];
                    }
                }
                y[(i * r + j) * stem + k] = hswish(s);
            }
        }
    }
    float *t = x; x = y; y = t;
    for (int s = 0; s < 3; s++) {
        for (int i = 0; i < st[s][2] && !n->bad; i++) {
            const int c = i ? st[s][1] : st[s][0], o = st[s][1], stride = i ? 1 : 2;
            float *e = n->buf[2]; /* expand output, then depthwise after it */
            conv1x1(n, x, r * r, c, 4 * c, true, NULL, e);
            float *d = e + (size_t)r * (size_t)r * 4 * (size_t)c;
            dwconv(n, e, r, 4 * c, stride, d);
            r /= stride;
            conv1x1(n, d, r * r, 4 * c, o, false, i ? x : NULL, y);
            t = x; x = y; y = t;
        }
    }
    *side = r;
    return x;
}

static void fc(Net *n, const float *g, int c, int k, bool soft, float *out) {
    const float *w = next(n, k, c, 0, 0), *b = next(n, k, 0, 0, 0);
    if (n->bad) return;
    float top = -INFINITY, sum = 0.0f;
    for (int i = 0; i < k; i++) {
        out[i] = b[i];
        for (int j = 0; j < c; j++) out[i] += g[j] * w[i * c + j];
        if (out[i] > top) top = out[i];
    }
    for (int i = 0; i < k; i++) {
        out[i] = soft ? expf(out[i] - top) : sigmoid(out[i]);
        sum += out[i];
    }
    if (soft) for (int i = 0; i < k; i++) out[i] /= sum;
}

static void pool(const float *x, int side, int c, float *g) {
    memset(g, 0, (size_t)c * sizeof(*g));
    for (int p = 0; p < side * side; p++)
        for (int j = 0; j < c; j++) g[j] += x[p * c + j];
    for (int j = 0; j < c; j++) g[j] /= (float)(side * side);
}

/* ------------------------------- agent -------------------------------- */

static const char *const MODALITY[4] = { "Invalid", "Periapical", "Bitewing",
                                         "Panoramic_OPG" };

/* Row order = pathology head output; same table as dict_dental.inc. */
static const char *const PATHO[32][2] = {
    { "K02.51", "Dental caries on pit and fissure surface limited to enamel" },
    { "K02.52", "Dental caries on pit and fissure surface penetrating into dentin" },
    { "K02.53", "Dental caries on pit and fissure surface penetrating into pulp" },
    { "K02.61", "Dental caries on smooth surface limited to enamel" },
    { "K02.62", "Dental caries on smooth surface penetrating into dentin" },
    { "K02.63", "Dental caries on smooth surface penetrating into pulp" },
    { "K02.7", "Dental root caries" },
    { "K02.3", "Arrested dental caries" },
    { "K03.0", "Excessive attrition of teeth" },
    { "K03.3", "Pathological resorption of teeth" },
    { "K03.4", "Hypercementosis" },
    { "K03.5", "Ankylosis of teeth" },
    { "K03.81", "Cracked tooth" },
    { "K04.1", "Necrosis of pulp" },
    { "K04.2", "Pulp degeneration" },
    { "K04.3", "Abnormal hard tissue formation in pulp" },
    { "K04.4", "Acute apical periodontitis of pulpal origin" },
    { "K04.5", "Chronic apical periodontitis" },
    { "K04.6", "Periapical abscess with sinus" },
    { "K04.7", "Periapical abscess without sinus" },
    { "K04.8", "Radicular cyst" },
    { "K05.30", "Chronic periodontitis, unspecified" },
    { "K08.3", "Retained dental root" },
    { "K01.0", "Embedded teeth" },
    { "K01.1", "Impacted teeth" },
    { "K00.1", "Supernumerary teeth" },
    { "K00.2", "Abnormalities of size and form of teeth" },
    { "K09.0", "Developmental odontogenic cysts" },
    { "M27.40", "Unspecified cyst of jaw" },
    { "M27.52", "Endodontic overfill" },
    { "M27.53", "Endodontic underfill" },
    { "S02.5XXA",
      "Fracture of tooth (traumatic), initial encounter for closed fracture" },
};

static int fdi_code(int i) { /* 11-18 .. 41-48, then 51-55 .. 81-85 */
    return i < 32 ? (i / 8 + 1) * 10 + i % 8 + 1 : ((i - 32) / 5 + 5) * 10 + (i - 32) % 5 + 1;
}

typedef struct { float obj, x1, y1, x2, y2, cx, cy, quad, area; } Roi;

/* Greedy NMS over the 16x16 proposal grid (sigmoid values, 8 per cell). */
static int select_rois(const float *g, Roi *pick) {
    static Roi all[GRID * GRID];
    for (int i = 0; i < GRID * GRID; i++, g += 8) {
        Roi *r = &all[i];
        r->obj = g[0] >= 0.35f ? g[0] : -1.0f;
        r->cx = ((float)(i % GRID) + g[1]) / (float)GRID;
        r->cy = ((float)(i / GRID) + g[2]) / (float)GRID;
        r->x1 = r->cx - g[3] * 0.5f;
        r->x2 = r->cx + g[3] * 0.5f;
        r->y1 = r->cy - g[4] * 0.5f;
        r->y2 = r->cy + g[4] * 0.5f;
        r->quad = g[5];
        r->area = (r->x2 - r->x1) * (r->y2 - r->y1);
    }
    int n = 0;
    while (n < MAX_ROI) {
        int best = 0;
        for (int i = 1; i < GRID * GRID; i++)
            if (all[i].obj > all[best].obj) best = i;
        if (all[best].obj < 0.0f) break;
        const Roi p = pick[n++] = all[best];
        all[best].obj = -1.0f;
        for (int i = 0; i < GRID * GRID; i++) {
            Roi *r = &all[i];
            float iw = fmaxf(fminf(r->x2, p.x2) - fmaxf(r->x1, p.x1), 0.0f);
            float ih = fmaxf(fminf(r->y2, p.y2) - fmaxf(r->y1, p.y1), 0.0f);
            if (iw * ih > 0.45f * (p.area + r->area - iw * ih)) r->obj = -1.0f;
        }
    }
    return n;
}

/* Weights file: 64-byte header, 32-byte descriptors, fp16 payload. */
static int load_weights(const char *path, Net *n) {
    size_t sz;
    unsigned char *f = read_file(path, &sz);
    int rc = 0xE0;
    if (!f) return rc;
    if (sz < 64 || le32(f) != 0x54454E44u || le32(f + 4) != 1) goto done;
    uint8_t sha[32];
    fd_sha256(f + 64, sz - 64, sha);
#ifdef FD_DNET_SHA256
    static const uint8_t WANT[32] = { FD_DNET_SHA256 };
#else
    const unsigned char *WANT = f + 16;
#endif
    if (memcmp(sha, WANT, 32) != 0) { rc = 0xE1; goto done; }
    const size_t cnt = le32(f + 8);
    if (cnt == 0 || cnt > 1024 || 64 + cnt * 32 > sz) goto done;
    float *v = malloc(sz / 2 * sizeof(*v)); /* one float per half */
    n->t = calloc(cnt, sizeof(*n->t));
    n->n = (int)cnt;
    if (!v || !n->t) { free(v); rc = 0xE5; goto done; }
    n->buf[0] = v; /* owned by the caller through t[0].v */
    size_t used = 0;
    for (size_t i = 0; i < cnt; i++) {
        const unsigned char *d = f + 64 + i * 32;
        uint64_t off = (uint64_t)le32(d + 4) << 32 | le32(d), len = 1;
        n->t[i].v = v + used;
        for (int k = 0; k < 4; k++) {
            uint32_t e = le32(d + 8 + 4 * k);
            if (e > 65536) goto done;
            n->t[i].d[k] = (int)e;
            if (e) len *= e;
            if (len > sz) goto done;
        }
        if (off > sz || len * 2 > sz - off || used + len > sz / 2) goto done;
        for (uint64_t k = 0; k < len; k++) v[used++] = half(le16(f + off + 2 * k));
    }
    rc = 0;
done:
    free(f);
    return rc;
}

static void put_roi(FILE *out, const Roi *r, int k, int w, int h, int fdi, float fp) {
    float l = fmaxf(r->x1, 0.0f), t = fmaxf(r->y1, 0.0f);
    int q = (int)(r->quad * 4.0f);
    fprintf(out, "%d\t%d\t%d\t%d\t%d\t%d\t%d\t%.3f\t", k + 1, (int)(l * (float)w),
            (int)(t * (float)h), (int)((fminf(r->x2, 1.0f) - l) * (float)w),
            (int)((fminf(r->y2, 1.0f) - t) * (float)h), (q > 3 ? 3 : q) + 1, fdi, (double)fp);
}

int fd_dentcpu_run(const char *image, int w, int h, const char *weights, FILE *out) {
    static const int COARSE[3][3] = { { 16, 32, 2 }, { 32, 64, 3 }, { 64, 128, 3 } };
    static const int FINE[3][3] = { { 32, 64, 2 }, { 64, 128, 3 }, { 128, 256, 3 } };
    Net n;
    memset(&n, 0, sizeof(n));
    uint16_t *img = NULL;
    int rc = load_weights(weights, &n);
    float *pool_mem = n.buf[0], *work = NULL;
    if (rc) goto done;
    img = fd_dentcpu_load(image, &w, &h, out);
    if (!img) { rc = 2; goto done; }

    /* stage 1 of the fine net is the largest: 112x112x32 in, x128 expanded
     * (plus its 56x56x128 depthwise output), 1024x256 weights */
    const size_t A = 112 * 112 * 32, E = 112 * 112 * 128 + 56 * 56 * 256;
    const size_t C = 128 * 128 * 64 + 64 * 64 * 128; /* coarse stage 1 */
    const size_t XY = A > 128 * 128 * 16 ? A : 128 * 128 * 16;
    const size_t EE = E > C ? E : C;
    work = malloc((2 * XY + EE + 1024 * 256) * sizeof(*work));
    if (!work) { rc = 0xE5; goto done; }
    n.buf[0] = work;
    n.buf[1] = work + XY;
    n.buf[2] = work + 2 * XY;
    n.buf[3] = work + 2 * XY + EE;

    int side;
    float g[256], mod[4], fdi[52], path[32];
    static float grid[GRID * GRID * 8];
    downsample(img, w, h, n.buf[0]);
    const float *x = backbone(&n, COARSE_RES, 16, COARSE, &side);
    if (n.bad) { rc = 0xE0; goto done; }
    pool(x, side, 128, g);
    fc(&n, g, 128, 4, true, mod);
    conv1x1(&n, x, side * side, 128, 8, false, NULL, grid);
    if (n.bad) { rc = 0xE0; goto done; }
    for (int i = 0; i < GRID * GRID * 8; i++) grid[i] = to_half(sigmoid(grid[i]));

    int m = 0;
    for (int i = 1; i < 4; i++) if (mod[i] > mod[m]) m = i;
    if (m == 0 || !(mod[m] >= 0.70f)) {
        fputs("# ERR: UNREADABLE_RADIOGRAPH\n", out);
        rc = 1;
        goto done;
    }
    fputs("# FrontDesk CPU engine, DentNet-Micro-v1 | research prototype, not a "
          "medical device: findings need clinician review\n", out);
    if (FD_DNET_UNTRAINED)
        fputs("# WARNING: untrained pipeline-test weights - findings are meaningless\n", out);
    fprintf(out, "# modality\t%s\t%.3f\nroi\tx\ty\tw\th\tquadrant\tfdi\tfdi_p\t"
            "code\tfinding\tp\n", MODALITY[m], (double)mod[m]);

    Roi roi[MAX_ROI];
    const int nroi = select_rois(grid, roi), start = n.i;
    for (int k = 0; k < nroi; k++) {
        n.i = start;
        crop_clahe(img, w, h, roi[k].cx, roi[k].cy, n.buf[0]);
        x = backbone(&n, FINE_RES, 32, FINE, &side);
        if (n.bad) { rc = 0xE0; goto done; }
        pool(x, side, 256, g);
        fc(&n, g, 256, 52, true, fdi);
        fc(&n, g, 256, 32, false, path);
        if (n.bad) { rc = 0xE0; goto done; }
        int f = 0, rows = 0;
        for (int i = 1; i < 52; i++) if (fdi[i] > fdi[f]) f = i;
        for (int i = 0; i < 32; i++) {
            if (path[i] < 0.5f) continue;
            put_roi(out, &roi[k], k, w, h, fdi_code(f), fdi[f]);
            fprintf(out, "%s\t%s\t%.3f\n", PATHO[i][0], PATHO[i][1], (double)path[i]);
            rows++;
        }
        if (!rows) {
            put_roi(out, &roi[k], k, w, h, fdi_code(f), fdi[f]);
            fputs("-\t-\t-\n", out);
        }
    }
done:
    free(work);
    free(pool_mem);
    free(n.t);
    free(img);
    fflush(out);
    return rc;
}
