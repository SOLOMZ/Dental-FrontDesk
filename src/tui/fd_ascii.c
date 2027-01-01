/*
 * fd_ascii.c - the 3D companion, a dental assistant in black scrubs, inked like
 * a model sheet: white paper, dotted shade, hair and cloth woven from 0 and 1.
 * Unicode line and block glyphs in 24-bit colour. No GPU, no curses.
 *
 * Model:    lofted surfaces (body, hair, posable arms) plus a Verlet cloth
 *           tunic hem, in units of 1/64 of her height; +y up, +z to the viewer.
 * Sampling: a software z-buffer with 4 x 8 samples per terminal cell, cel
 *           shading, and ink lines where surfaces meet.
 * Glyphs:   each cell's 32 samples are split into two colours, and the block
 *           or line glyph whose shape fits that split best is used. Plain
 *           cells of hair or cloth show a digit, shaded skin shows dots.
 *
 * Standalone: fd_ascii [--smoke cols rows] [--yaw deg] [--frames n]
 *                      [--mood 0-6] [--close]
 * Keys: a/d or left/right turn, w/s or up/down pitch, z/x or -/+ zoom,
 *       p cloth on/off, space pause, r reset view, q quit.
 */
/* usleep (standalone loop) is obsolescent in POSIX.1-2008 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "fd_ascii.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef FD_ASCII_MAIN
#ifdef _WIN32
#include <windows.h>
#include <conio.h>
#include <io.h>
#include <fcntl.h>
#else
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#endif
#endif

#define SX 4 /* samples per cell */
#define SY 8
#define PI2 6.2831853f

typedef struct { float x, y, z; } V3;

static V3 v3(float x, float y, float z) { V3 v = { x, y, z }; return v; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 mul(V3 a, float k) { return v3(a.x * k, a.y * k, a.z * k); }
static V3 mix(V3 a, V3 b, float t) { return add(a, mul(sub(b, a), t)); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static V3 unit(V3 a) {
    float l = sqrtf(dot(a, a));
    return l < 1e-6f ? v3(0, 0, 1) : mul(a, 1.0f / l);
}
static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

/* ------------------------------ materials ------------------------------- */

typedef enum { M_NONE, M_FLOOR, M_SKIN, M_HEAD, M_FOOT, M_HAIR, M_TOP, M_HEM,
               M_PANTS, M_BAND, M_LOCK } Mat;
enum { MATS = M_LOCK + 1 };
static const uint32_t COLOR[MATS] = { 0, 0x4A525C, 0xF4F3F0, 0xF4F3F0, 0xF4F3F0, 0x24262C,
                                  0x2A2C33, 0x2A2C33, 0x2A2C33, 0x3A3D45, 0x24262C };
#define COL_INK 0x15161Au
#define COL_CHALK 0x9BA0A8u /* ink where both sides are dark */
#define IS_PAPER(m) ((m) == M_SKIN || (m) == M_HEAD || (m) == M_FOOT)

static uint32_t shade(uint32_t c, float k) {
    uint32_t o = 0;
    for (int s = 0; s <= 16; s += 8)
        o |= (uint32_t)clampf((float)(c >> s & 255) * k, 0, 255) << s;
    return o;
}

/* ------------------------------- cloth sim ------------------------------ */

#define NC 28 /* columns around the waist */
#define NR 10 /* rows hanging down        */
#define CLOTH_ITERS 6
#define WAIST_Y 37.6f
#define LEG_X 2.6f
#define WAIST_RX 4.2f
#define WAIST_RZ 3.1f
#define DROP 1.0f
#define FLARE 0.024f
#define SIM_SCALE 3.0f
#define STEP (1.0f / 60.0f)

typedef struct { V3 p[NR][NC], prev[NR][NC]; float rest[NC]; } Cloth;

struct FdAsciiEngine {
    int cols, rows;
    FdAsciiCell *fb;
    uint32_t *px; /* sample colour  */
    float *zb;    /* sample depth   */
    uint8_t *mat; /* sample surface */
    float yaw, pitch, zoom;
    bool physics, paused, close;
    float t, acc;
    FdAsciiMood mood;
    float mt;         /* seconds in this mood */
    V3 elbow[2], hand[2];
    float tilt, nod, turn, lids;
    Cloth cloth;
    uint32_t color[MATS], bg; /* fd_ascii_set_look */
};

static void cloth_init(Cloth *c) {
    for (int r = 0; r < NR; r++) {
        for (int i = 0; i < NC; i++) {
            float th = PI2 * (float)i / NC, f = 1.0f + FLARE * (float)r;
            c->p[r][i] = v3(WAIST_RX * f * cosf(th), WAIST_Y - DROP * (float)r, WAIST_RZ * f * sinf(th));
        }
    }
    memcpy(c->prev, c->p, sizeof(c->p));
    for (int i = 0; i < NC; i++) {
        V3 d = sub(c->p[0][(i + 1) % NC], c->p[0][i]);
        c->rest[i] = sqrtf(dot(d, d));
    }
}

static void cloth_pair(Cloth *c, int r0, int i0, int r1, int i1, float rest, float stiff) {
    V3 *a = &c->p[r0][i0], *b = &c->p[r1][i1], d = sub(*b, *a);
    float l = sqrtf(dot(d, d));
    if (l < 1e-5f) return;
    d = mul(d, (l - rest) / l * 0.5f * stiff);
    if (r0) *a = add(*a, d); /* row 0 is pinned to the waist */
    if (r1) *b = sub(*b, d);
}

static void push_out(V3 *p, float cx, float rx, float rz) {
    float dx = (p->x - cx) / rx, dz = p->z / rz, d = sqrtf(dx * dx + dz * dz);
    if (d < 1.0f && d > 1e-4f) {
        p->x = cx + dx / d * rx;
        p->z = dz / d * rz;
    }
}

static void cloth_step(Cloth *c, float wind_x, float wind_z) {
    const V3 a = v3(wind_x * STEP * STEP, FD_ASCII_GRAV_Y * SIM_SCALE * STEP * STEP, wind_z * STEP * STEP);
    for (int r = 1; r < NR; r++) {
        for (int i = 0; i < NC; i++) {
            V3 p = c->p[r][i];
            c->p[r][i] = add(add(p, mul(sub(p, c->prev[r][i]), 0.985f)), a);
            c->prev[r][i] = p;
        }
    }
    for (int it = 0; it < CLOTH_ITERS; it++) {
        for (int r = 0; r < NR; r++) {
            for (int i = 0; i < NC; i++) {
                int j = (i + 1) % NC;
                float rest = c->rest[i] * (1.0f + FLARE * (float)r);
                cloth_pair(c, r, i, r, j, rest, 1.0f);
                if (r + 1 == NR) continue;
                cloth_pair(c, r, i, r + 1, i, DROP, 1.0f);
                cloth_pair(c, r, i, r + 1, j, sqrtf(rest * rest + DROP * DROP), 0.35f);
            }
        }
        for (int r = 1; r < NR; r++) {
            for (int i = 0; i < NC; i++) {
                V3 *p = &c->p[r][i];
                if (p->y > 28.0f) push_out(p, 0.0f, 5.0f, 3.8f); /* hips */
                push_out(p, -LEG_X, 2.6f, 2.8f);                  /* legs */
                push_out(p, LEG_X, 2.6f, 2.8f);
                if (p->y < 0.5f) p->y = 0.5f;
            }
        }
    }
}

/* -------------------------------- camera -------------------------------- */

typedef struct {
    float cy, sy, cp, sp, scale, W, H, target;
    float lift, stretch, sway;     /* whole-body pose */
    float ct, st, cn, sn, cu, su;  /* head tilt, nod, turn */
} Cam;

#define NECK_Y 51.5f
#define EYE_DIST 150.0f

static V3 head_rot(const Cam *c, V3 p, bool point) {
    if (point) p = v3(p.x * 0.94f, (p.y - NECK_Y) * 0.83f, p.z * 0.94f); /* the sheet's size */
    p = v3(p.x * c->cu + p.z * c->su, p.y, -p.x * c->su + p.z * c->cu);
    p = v3(p.x, p.y * c->cn - p.z * c->sn, p.y * c->sn + p.z * c->cn);
    p = v3(p.x * c->ct - p.y * c->st, p.x * c->st + p.y * c->ct, p.z);
    if (point) p.y += NECK_Y;
    return p;
}

static V3 cam_rot(const Cam *c, V3 p) {
    float x = p.x * c->cy + p.z * c->sy, z = -p.x * c->sy + p.z * c->cy;
    return v3(x, p.y * c->cp - z * c->sp, p.y * c->sp + z * c->cp);
}

/* Model -> samples; .z is the depth, larger = nearer. */
static V3 project(const Cam *c, V3 p, bool posed) {
    if (posed) { /* feet stay planted (except a hop), the head moves most */
        float h = p.y / 64.0f;
        p.x += c->sway * h * h;
        p.y += c->lift + c->stretch * h;
    }
    p.y -= c->target;
    p = cam_rot(c, p);
    float k = c->scale * EYE_DIST / fmaxf(EYE_DIST - p.z, 10.0f);
    return v3(c->W * 0.5f + p.x * k, c->H * 0.5f - p.y * k, p.z);
}

/* ------------------------------ rasterizer ------------------------------ */

typedef struct { V3 s, n, o; } Vert; /* sample position, normal, model position */

static int luma(uint32_t c) { return (int)((c >> 16 & 255) * 3 + (c >> 8 & 255) * 6 + (c & 255)) / 10; }

/* What the sheet draws on her skin; on another skin the same step away from it. */
static uint32_t tone(const FdAsciiEngine *e, uint32_t sheet, float k) {
    return e->color[M_SKIN] == COLOR[M_SKIN] ? sheet : shade(e->color[M_SKIN], k);
}
static uint32_t edge(const FdAsciiEngine *e) { return luma(e->bg) > 140 ? 0x5A6068u : COL_CHALK; } /* round all of her */

static bool near_line(float d, float half, float dot1) { return fabsf(d) < fmaxf(half, dot1); }

/* How far the lids are down, 0..1: a blink every 2 to 5 seconds, now and then two. */
static float blink(const FdAsciiEngine *e) {
    if (e->mood == FD_MOOD_NONE) return 0;
    const float slot = 3.5f, n = floorf(e->t / slot), r = fmodf(n * 0.618f + 0.3f, 1.0f);
    float u = (e->t - n * slot - 0.2f - 1.8f * r) / 0.3f;
    if (r > 0.7f && u > 1.3f) u -= 1.3f;
    return u < 0 || u > 1 ? 0 : u < 0.35f ? u / 0.35f : u < 0.55f ? 1.0f : (1.0f - u) / 0.45f;
}

/* The face at head position o: 0 = plain skin. */
static uint32_t face(const FdAsciiEngine *e, V3 o, float dot1) {
    const float ax = fabsf(o.x), k = o.x > 0 ? 1.0f : -1.0f;
    const bool smile = e->mood == FD_MOOD_HAPPY;
    const float ex = (ax - 1.72f) / 1.05f;             /* -1 inner, 1 outer corner */
    const float low = 57.2f - 0.38f * (1.0f - ex * ex), top = 57.35f + 0.72f * (1.0f - ex * ex) + 0.16f * ex;
    const float lid = top + (low - top) * e->lids, lash = fmaxf(0.2f, dot1 * 1.3f);
    if (smile) {
        if (fabsf(ex) < 1.1f && near_line(o.y - top + 0.35f, 0.2f, dot1)) return COL_INK;
    } else if (fabsf(ex) < 1.0f && o.y > low && o.y < lid) {
        const float px = o.x - 1.72f * k, py = o.y - (e->mood == FD_MOOD_THINK ? 57.75f : 57.5f);
        const float d = px * px + py * py;
        if (dot1 > 0.07f) return d < 0.42f || o.y > lid - 0.2f ? COL_INK : 0xFFFFFFu; /* small: no detail */
        if ((px + 0.18f) * (px + 0.18f) + (py - 0.2f) * (py - 0.2f) < 0.03f) return 0xFFFFFFu;
        return o.y > lid - 0.22f || d < 0.09f ? COL_INK : d < 0.36f ? 0x4B4E56u : 0xFFFFFFu;
    } else if (ex > -1.0f && ex < 1.3f && o.y >= lid - 0.05f && o.y < lid + lash) {
        return COL_INK; /* lashes, drawn out at the corner */
    } else if (fabsf(ex) < 1.0f && o.y >= lid && o.y < top) {
        return tone(e, 0xC9C8C6u, 0.82f); /* the lid on its way */
    }
    if (ax > 0.75f && ax < 2.95f && near_line(o.y - 59.05f + 0.16f * (ax - 1.9f) * (ax - 1.9f), 0.17f, dot1))
        return 0x3C3E45u; /* brows */
    if (ax < 0.55f && near_line(o.y - 55.7f, 0.12f, dot1)) return tone(e, 0x77787Bu, 0.49f); /* under the nose */
    const float mx = ax / (smile ? 1.3f : e->mood == FD_MOOD_ALERT ? 0.6f : 1.02f);
    if (mx < 1.0f) {
        const float y = o.y - 54.65f - (smile ? 0.35f * mx * mx : 0.0f), w = sqrtf(1.0f - mx * mx);
        const float gap = e->mood == FD_MOOD_TALK ? 0.45f * fabsf(sinf(e->mt * 9.0f))
                          : e->mood == FD_MOOD_ALERT ? 0.35f : 0.0f;
        if (near_line(y, gap * w, dot1 * 0.8f)) return 0x3C3E45u;
        if (y > 0 ? y < gap + 0.3f * w : y > -gap - 0.42f * w) return tone(e, 0x6C6E73u, 0.45f);
    }
    return 0;
}

/* Surface colour at model position o; false = hole. */
static bool surface(const FdAsciiEngine *e, const Cam *c, Mat m, V3 o, V3 n, uint32_t *out) {
    const float dot1 = 0.55f / c->scale; /* half a sample, in model units */
    const float ax = fabsf(o.x);
    uint32_t col = e->color[m];
    if (m == M_HAIR) {
        if (o.z > 0.4f && ax < 4.1f - 0.22f * fmaxf(58.0f - o.y, 0)) { /* the face, under a thin fringe */
            const float lock = fabsf(sinf(o.x * 1.7f + 0.5f));
            if (o.y < 61.6f - 2.3f * lock * lock - 0.13f * o.x * o.x) return false;
        }
        if (o.y < 54.0f && o.z > 0.2f) return false;            /* open in front ...  */
        const float th = atan2f(o.x, o.z);
        if (o.y < 42.4f + 3.2f * fabsf(sinf(th * 4.5f))) return false; /* ... and pointed ends */
        const float s = sinf(th * 17.0f + 0.5f * o.y);
        if (s > 0.2f && near_line(o.y - 61.6f + 0.06f * o.x * o.x - 0.6f * s, 0.9f, 0)) col = shade(col, 2.6f); /* sheen */
        else if (s > 0.7f) col = shade(col, 1.6f);
    }
    if (m == M_LOCK && sinf(o.x * 6.0f + 0.9f * o.y) > 0.6f) col = shade(col, 1.6f);
    if (m == M_HEAD && o.z > 0.0f && (*out = face(e, o, dot1)) != 0) return true;
    if (m == M_TOP) {
        const float seam = fmaxf(0.16f, dot1);
        if (o.z > 0 && o.y > 43.6f) { /* V-neck; two straps cross in it, from ring to ring */
            const float v = (o.y - 44.2f) * 0.66f - ax;
            const float rx = ax - 2.0f, ry = o.y - 47.4f, r = sqrtf(rx * rx + ry * ry);
            if (r < 0.62f + dot1) {
                *out = r > 0.3f ? 0xE9E9E6u : COL_INK;
                return true;
            }
            const float x = 2.0f - (47.4f - o.y) * 1.6f; /* at this height */
            if (v > 0 && !near_line(ax - fabsf(x), 0.42f, dot1)) return false;
            if (v < 0 && v > -0.2f - dot1) { *out = COL_CHALK; return true; } /* hemmed */
        }
        if (o.y < 39.0f) { /* belt, with a ring at her left */
            const float rx = o.x - 2.6f, ry = o.y - 38.3f, r = sqrtf(rx * rx + ry * ry);
            if (o.y > 38.8f - dot1 * 0.5f) { *out = COL_CHALK; return true; }
            col = e->color[M_BAND];
            if (o.z > 0 && r < 0.75f + dot1 && r > 0.35f) { *out = 0xE9E9E6u; return true; }
        }
        const float px = fabsf(o.x - 2.6f) - 0.95f, py = fabsf(o.y - 42.4f) - 1.2f;
        if (o.z > 0 && px < 0 && py < 0) { /* ID badge: photo and name */
            *out = o.y > 42.9f ? 0x8A8D94u : near_line(o.y - 42.0f, 0.2f, 0) ? COL_INK : 0xF4F3F0u;
            return true;
        }
        if (o.z > 0 && near_line(o.x, 0.1f, 0) && o.y < 43.6f) col = shade(col, 1.0f + seam);
    }
    if (m == M_HEM && o.y < 0.035f) { *out = COL_CHALK; return true; } /* .y = share left */
    if (m == M_PANTS && near_line(ax - LEG_X, 0.14f, dot1) && o.z > 0) col = shade(col, 1.5f); /* crease */
    if (m == M_FOOT) { /* sandals: a sole, a strap at the toes, two crossed, one round the ankle */
        const float in = ax - LEG_X;
        if (o.y < 0.8f || o.y > 2.9f || near_line(o.z - 3.6f, 0.5f, dot1) ||
            near_line(fabsf(in) - fabsf(o.z - 1.5f) * 0.9f, 0.4f, dot1)) col = e->color[M_BAND];
        else if (o.z > 4.2f && near_line(fabsf(fmodf(in + 8.0f, 0.8f) - 0.4f), 0.09f, 0)) col = tone(e, 0xA0A0A0u, 0.66f); /* toes */
    }

    static const V3 KEY = { -0.36f, 0.62f, 0.69f };
    const float l = dot(n, KEY);
    if (IS_PAPER(m) && col == e->color[m]) *out = shade(col, clampf(0.82f + 0.42f * l, 0.68f, 1.0f));
    else *out = shade(col, l > 0.55f ? 1.25f : l > 0.12f ? 1.0f : 0.75f);
    return true;
}

static void put(FdAsciiEngine *e, int x, int y, float z, uint32_t col, Mat m) {
    const int w = e->cols * SX;
    if (x < 0 || y < 0 || x >= w || y >= e->rows * SY) return;
    size_t i = (size_t)y * (size_t)w + (size_t)x;
    if (z <= e->zb[i]) return;
    e->zb[i] = z;
    e->px[i] = col;
    e->mat[i] = (uint8_t)m;
}

static void tri(FdAsciiEngine *e, const Cam *c, const Vert *a, const Vert *b, const Vert *d, Mat m) {
    if (m != M_HAIR && m != M_TOP && m != M_HEM && a->n.z < 0 && b->n.z < 0 && d->n.z < 0)
        return; /* the far side of something closed */
    const float area = (b->s.x - a->s.x) * (d->s.y - a->s.y) -
                       (b->s.y - a->s.y) * (d->s.x - a->s.x);
    if (fabsf(area) < 1e-6f) return;
    const int W = e->cols * SX, H = e->rows * SY;
    int x0 = (int)floorf(clampf(fminf(a->s.x, fminf(b->s.x, d->s.x)), 0, (float)W));
    int x1 = (int)ceilf(clampf(fmaxf(a->s.x, fmaxf(b->s.x, d->s.x)), 0, (float)W));
    int y0 = (int)floorf(clampf(fminf(a->s.y, fminf(b->s.y, d->s.y)), 0, (float)H));
    int y1 = (int)ceilf(clampf(fmaxf(a->s.y, fmaxf(b->s.y, d->s.y)), 0, (float)H));
    const float k = 1.0f / area;
    const float vx = (d->s.y - a->s.y) * k, vy = (a->s.x - d->s.x) * k;
    const float wx = (a->s.y - b->s.y) * k, wy = (b->s.x - a->s.x) * k;
    for (int y = y0; y < y1; y++) {
        const float py = (float)y + 0.5f - a->s.y;
        for (int x = x0; x < x1; x++) {
            const float px = (float)x + 0.5f - a->s.x;
            const float v = px * vx + py * vy, w = px * wx + py * wy, u = 1.0f - v - w;
            if (u < 0 || v < 0 || w < 0) continue;
            float z = u * a->s.z + v * b->s.z + w * d->s.z;
            if (z <= e->zb[(size_t)y * (size_t)W + (size_t)x]) continue;
            V3 n = unit(add(add(mul(a->n, u), mul(b->n, v)), mul(d->n, w)));
            V3 o = add(add(mul(a->o, u), mul(b->o, v)), mul(d->o, w));
            if (n.z < 0) n = mul(n, m == M_HEM ? -0.35f : -1.0f); /* inside */
            uint32_t col;
            if (surface(e, c, m, o, n, &col)) put(e, x, y, z, col, m);
        }
    }
}

/* ---------------------------- lofted surfaces --------------------------- */

#define SEG 24
#define MAX_RINGS 16
typedef struct { V3 c, u, v; } Ring; /* centre + two half axes */

static void loft(FdAsciiEngine *e, const Cam *c, const Ring *r, int n, Mat m, bool head) {
    static Vert g[MAX_RINGS][SEG + 1];
    static float cs[SEG + 1], sn[SEG + 1];
    if (cs[0] < 1.0f) for (int k = 0; k <= SEG; k++) {
        cs[k] = cosf(PI2 * (float)k / SEG);
        sn[k] = sinf(PI2 * (float)k / SEG);
    }
    for (int i = 0; i < n; i++) {
        const Ring *a = &r[i ? i - 1 : 0], *b = &r[i + 1 < n ? i + 1 : i];
        for (int k = 0; k <= SEG; k++) {
            const float co = cs[k], si = sn[k];
            V3 p = add(r[i].c, add(mul(r[i].u, co), mul(r[i].v, si)));
            V3 along = sub(add(b->c, add(mul(b->u, co), mul(b->v, si))),
                           add(a->c, add(mul(a->u, co), mul(a->v, si))));
            V3 nn = cross(sub(mul(r[i].v, co), mul(r[i].u, si)), along);
            if (dot(nn, sub(p, r[i].c)) < 0) nn = mul(nn, -1.0f);
            nn = unit(nn);
            Vert *o = &g[i][k];
            o->o = p;
            if (head) { p = head_rot(c, p, true); nn = head_rot(c, nn, false); }
            o->s = project(c, p, true);
            o->n = cam_rot(c, nn);
        }
    }
    for (int i = 0; i + 1 < n; i++) {
        for (int k = 0; k < SEG; k++) {
            tri(e, c, &g[i][k], &g[i][k + 1], &g[i + 1][k], m);
            tri(e, c, &g[i][k + 1], &g[i + 1][k + 1], &g[i + 1][k], m);
        }
    }
}

/* Upright shape from { y, half width, half depth, z offset } rows. */
static void lathe(FdAsciiEngine *e, const Cam *c, const float (*t)[4], int n, float cx, Mat m, bool head) {
    Ring r[MAX_RINGS];
    for (int i = 0; i < n; i++) {
        r[i].c = v3(cx, t[i][0], t[i][3]);
        r[i].u = v3(t[i][1], 0, 0);
        r[i].v = v3(0, 0, t[i][2]);
    }
    loft(e, c, r, n, m, head);
}

/* Rounded limb a -> b. */
static void limb(FdAsciiEngine *e, const Cam *c, V3 a, V3 b, float ra, float rb, Mat m) {
    static const float T[8][2] = { { -1, 0.05f }, { -0.7f, 0.7f }, { 0, 1 }, { 0.33f, 1 },
                                   { 0.67f, 1 }, { 1, 1 }, { 1.7f, 0.7f }, { 2, 0.05f } };
    V3 d = sub(b, a), w = unit(d);
    V3 u = unit(cross(w, fabsf(w.z) > 0.9f ? v3(1, 0, 0) : v3(0, 0, 1)));
    V3 v = cross(w, u);
    Ring r[8];
    for (int i = 0; i < 8; i++) {
        float t = clampf(T[i][0], 0, 1), rad = (ra + (rb - ra) * t) * T[i][1];
        float cap = T[i][0] < 0 ? T[i][0] * ra : T[i][0] > 1 ? (T[i][0] - 1) * rb : 0;
        r[i].c = add(add(a, mul(d, t)), mul(w, cap));
        r[i].u = mul(u, rad);
        r[i].v = mul(v, rad);
    }
    loft(e, c, r, 8, m, false);
}

static void line3(FdAsciiEngine *e, const Cam *c, V3 a, V3 b, uint32_t col) {
    V3 p = project(c, a, false), q = project(c, b, false);
    int n = (int)fmaxf(fabsf(q.x - p.x), fabsf(q.y - p.y)) + 1;
    if (n > 4096) n = 4096;
    for (int i = 0; i <= n; i++) {
        V3 s = mix(p, q, (float)i / (float)n);
        if ((i >> 2) % 3) put(e, (int)floorf(s.x), (int)floorf(s.y), s.z - 0.5f, col, M_FLOOR); /* dashed */
    }
}

static void draw_model(FdAsciiEngine *e, const Cam *c) {
    static const float HEAD[][4] = {
        { 52.8f, 0.3f, 0.3f, 2.6f }, { 53.2f, 1.0f, 1.0f, 2.4f }, { 54.2f, 1.8f, 2.1f, 1.7f },
        { 55.6f, 2.7f, 3.2f, 0.8f }, { 57.4f, 3.4f, 4.0f, 0.1f }, { 59.5f, 3.7f, 4.2f, 0 },
        { 61.8f, 3.0f, 3.5f, 0 }, { 63.2f, 1.4f, 1.7f, 0 } };
    static const float NOSE[][4] = {
        { 55.6f, 0.1f, 0.1f, 4.0f }, { 55.95f, 0.5f, 0.8f, 3.9f }, { 56.7f, 0.3f, 0.5f, 3.85f },
        { 57.9f, 0.2f, 0.2f, 3.95f } };
    static const float TORSO[][4] = {
        { 29.5f, 4.4f, 3.2f, 0 }, { 32.0f, 4.6f, 3.4f, 0 }, { 35.0f, 4.3f, 3.1f, 0 },
        { 37.6f, 4.1f, 3.0f, 0 }, { 39.0f, 4.1f, 3.0f, 0 }, { 42.0f, 4.5f, 3.2f, 0.2f },
        { 44.5f, 4.8f, 3.2f, 0.2f }, { 46.8f, 5.0f, 2.8f, 0.1f }, { 48.4f, 4.4f, 2.1f, 0 },
        { 49.5f, 2.4f, 1.6f, 0 }, { 49.9f, 1.6f, 1.5f, 0 } };
    static const float NECK[][4] = {
        { 43.6f, 3.2f, 2.6f, 0.2f }, { 47.4f, 3.4f, 2.0f, 0.1f }, { 49.2f, 1.9f, 1.6f, 0 },
        { 50.2f, 1.35f, 1.4f, 0 }, { 54.0f, 1.3f, 1.35f, 0.2f } };
    static const float CHOKER[][4] = { { 50.3f, 1.52f, 1.57f, 0 }, { 51.0f, 1.5f, 1.57f, 0 } };
    static const float DROPLET[][4] = {
        { 49.2f, 0.05f, 0.05f, 1.8f }, { 50.0f, 0.42f, 0.2f, 1.75f }, { 50.4f, 0.42f, 0.2f, 1.7f } };

    lathe(e, c, HEAD, 8, 0, M_HEAD, true);
    lathe(e, c, NOSE, 4, 0, M_HEAD, true);
    lathe(e, c, NECK, 5, 0, M_SKIN, false);
    lathe(e, c, CHOKER, 2, 0, M_BAND, false);
    lathe(e, c, DROPLET, 3, 0, M_BAND, false);
    lathe(e, c, TORSO, 11, 0, M_TOP, false);

    /* long hair: a cap, the fall down her back, a lock on each side; waves that
     * grow towards the ends and drift in the wind */
    static const float CAP[][4] = {
        { 64.5f, 0.3f, 0.3f, -0.2f }, { 64.1f, 2.4f, 2.6f, -0.2f }, { 62.7f, 4.3f, 4.5f, -0.3f },
        { 60.6f, 5.2f, 5.1f, -0.4f }, { 57.6f, 5.4f, 5.1f, -0.5f }, { 55.0f, 5.7f, 4.7f, -0.7f },
        { 52.4f, 4.8f, 4.3f, -0.8f }, { 50.0f, 5.5f, 4.2f, -0.8f }, { 47.4f, 4.7f, 3.9f, -0.9f },
        { 45.0f, 4.8f, 3.7f, -0.9f }, { 42.4f, 3.8f, 3.5f, -0.9f } };
    static const float LOCK[4][7][4] = { /* x, y, z, radius: her right over the shoulder, her left behind it, wisps */
        { { -4.2f, 59.8f, 0.6f, 0.4f }, { -4.7f, 56.8f, 0.8f, 0.9f }, { -4.2f, 53.8f, 1.4f, 1.0f },
          { -5.1f, 50.6f, 2.4f, 1.2f }, { -4.0f, 47.6f, 3.4f, 1.15f }, { -4.8f, 45.0f, 3.7f, 0.8f },
          { -3.6f, 42.4f, 3.7f, 0.06f } },
        { { 4.2f, 59.8f, 0.6f, 0.4f }, { 4.7f, 56.8f, 0.7f, 0.9f }, { 4.3f, 54.0f, 0.8f, 1.0f },
          { 5.2f, 51.4f, 0.9f, 1.1f }, { 4.7f, 49.4f, 1.0f, 0.9f }, { 5.7f, 47.4f, 1.6f, 0.5f },
          { 5.2f, 46.0f, 2.0f, 0.06f } },
        { { -4.7f, 58.4f, 0.2f, 0.2f }, { -5.9f, 56.0f, 0.4f, 0.35f }, { -5.6f, 53.4f, 0.8f, 0.35f },
          { -6.5f, 50.8f, 1.4f, 0.35f }, { -5.6f, 48.2f, 2.6f, 0.35f }, { -6.3f, 46.0f, 3.0f, 0.3f },
          { -5.6f, 44.6f, 3.2f, 0.06f } },
        { { 4.7f, 58.4f, 0.2f, 0.2f }, { 5.9f, 56.4f, 0.0f, 0.35f }, { 5.5f, 54.2f, 0.0f, 0.35f },
          { 6.5f, 52.0f, 0.0f, 0.35f }, { 6.0f, 50.4f, 0.0f, 0.35f }, { 6.9f, 48.8f, 0.0f, 0.3f },
          { 6.6f, 47.6f, 0.2f, 0.06f } } };
    Ring h[11];
    for (int i = 0; i < 11; i++) {
        const float k = i > 4 ? (float)(i - 4) * 0.2f : 0;
        const float wind = e->physics ? sinf(e->t * 2.1f - k * 1.5f) : 0;
        h[i].c = v3((-0.3f + 0.4f * wind) * k * k, CAP[i][0], CAP[i][3] - 0.3f * k * wind);
        h[i].u = v3(CAP[i][1], 0, 0);
        h[i].v = v3(0, 0, CAP[i][2]);
    }
    loft(e, c, h, 11, M_HAIR, true);
    for (int s = 0; s < 4; s++) {
        for (int i = 0; i < 7; i++) {
            const float *p = LOCK[s][i], k = (float)i / 6.0f;
            const float wind = e->physics ? 0.35f * k * sinf(e->t * 2.3f - k * 2.0f + (float)s) : 0;
            h[i].c = v3(p[0] + wind, p[1], p[2]);
            h[i].u = v3(p[3], 0, 0);
            h[i].v = v3(0, 0, p[3] * 0.7f);
        }
        loft(e, c, h, 7, M_LOCK, true);
    }

    const float flap = e->physics ? 0.4f * sinf(e->t * 1.9f) : 0; /* the belt's bow, behind her */
    for (int s = -1; s < 2; s += 2) {
        const V3 knot = v3(0, 38.4f, -3.3f);
        limb(e, c, knot, v3(1.7f * (float)s, 39.1f, -3.5f), 0.35f, 0.6f, M_BAND);
        limb(e, c, knot, v3(0.8f * (float)s + flap, 34.8f, -4.4f), 0.3f, 0.25f, M_BAND);
    }

    static const float LEG[][4] = {
        { 3.4f, 1.9f, 2.1f, 0 }, { 15.0f, 2.1f, 2.4f, 0.1f }, { 24.0f, 2.5f, 2.9f, 0 },
        { 30.0f, 2.6f, 3.1f, 0 } };
    static const float FOOT[][4] = {
        { 0.0f, 1.75f, 3.9f, 1.9f }, { 0.8f, 1.8f, 4.0f, 1.9f }, { 1.5f, 1.6f, 3.5f, 1.7f },
        { 2.5f, 1.15f, 1.9f, 0.5f }, { 3.8f, 1.05f, 1.2f, 0 } };
    for (int s = 0; s < 2; s++) {
        const float k = s ? 1.0f : -1.0f;
        lathe(e, c, LEG, 4, LEG_X * k, M_PANTS, false);
        lathe(e, c, FOOT, 5, LEG_X * k, M_FOOT, false);
        const V3 sh = v3(5.1f * k, 47.4f, 0), el = e->elbow[s], ha = e->hand[s];
        limb(e, c, sh, mix(sh, el, 0.5f), 1.6f, 1.75f, M_TOP); /* loose sleeve */
        limb(e, c, mix(sh, el, 0.3f), el, 1.2f, 1.05f, M_SKIN);
        limb(e, c, el, ha, 1.05f, 0.75f, M_SKIN);
        limb(e, c, mix(el, ha, 0.89f), mix(el, ha, 0.93f), 1.0f, 1.0f, M_BAND); /* bracelets */
        const V3 to = unit(sub(ha, el));
        limb(e, c, add(ha, mul(to, 0.4f)), add(ha, mul(to, 2.6f)), 0.95f, 0.6f, M_SKIN);
        limb(e, c, add(ha, mul(to, 0.5f)), add(ha, add(mul(to, 1.7f), v3(-0.7f * k, 0, 0.7f))), 0.4f, 0.3f, M_SKIN);
    }
}

static void draw_hem(FdAsciiEngine *e, const Cam *c) {
    static Vert g[NR][NC];
    const Cloth *k = &e->cloth;
    for (int r = 0; r < NR; r++) {
        for (int i = 0; i < NC; i++) {
            V3 du = sub(k->p[r][(i + 1) % NC], k->p[r][(i + NC - 1) % NC]);
            V3 dv = sub(k->p[r ? r - 1 : 0][i], k->p[r + 1 < NR ? r + 1 : r][i]);
            V3 n = unit(cross(dv, du));
            if (n.x * cosf(PI2 * (float)i / NC) + n.z * sinf(PI2 * (float)i / NC) < 0)
                n = mul(n, -1.0f);
            g[r][i].s = project(c, k->p[r][i], true);
            g[r][i].n = cam_rot(c, n);
            g[r][i].o = v3(0, (float)(NR - 1 - r) / (NR - 1), 0);
        }
    }
    for (int r = 0; r + 1 < NR; r++) {
        for (int i = 0; i < NC; i++) {
            int j = (i + 1) % NC;
            tri(e, c, &g[r][i], &g[r][j], &g[r + 1][i], M_HEM);
            tri(e, c, &g[r][j], &g[r + 1][j], &g[r + 1][i], M_HEM);
        }
    }
}

/* Line work: a contour against the background, and ink where one surface
 * passes in front of another; light ink where both are dark. */
static void draw_ink(FdAsciiEngine *e) {
    const int W = e->cols * SX, H = e->rows * SY;
    for (int y = 0; y + 1 < H; y++) {
        for (int x = 0; x + 1 < W; x++) {
            size_t i = (size_t)y * (size_t)W + (size_t)x;
            const size_t nb[2] = { i + 1, i + (size_t)W };
            for (int k = 0; k < 2; k++) {
                size_t j = nb[k];
                uint8_t a = e->mat[i], b = e->mat[j];
                if (a <= M_FLOOR && b <= M_FLOOR) continue;
                if (a <= M_FLOOR || b <= M_FLOOR) {
                    e->px[a <= M_FLOOR ? j : i] = edge(e);
                    continue;
                }
                if (a == M_HEM) a = M_TOP; /* one garment: no seam at the waist */
                if (b == M_HEM) b = M_TOP;
                if (a == b ? fabsf(e->zb[i] - e->zb[j]) < 1.8f : IS_PAPER(a) && IS_PAPER(b)) continue;
                e->px[e->zb[i] < e->zb[j] ? i : j] = (IS_PAPER(a) || IS_PAPER(b)) && luma(e->color[M_SKIN]) > 60 ? COL_INK : COL_CHALK;
            }
        }
    }
}

/* ------------------------------ glyph match ----------------------------- */

typedef struct { uint32_t mask, cp; } Glyph; /* bit y*4+x set = foreground */
static Glyph g_glyph[48];
static int g_nglyph;
#define N_BLOCKS 15 /* the first glyphs; the rest are lines */

static void glyph(uint32_t cp, const char *rows) { /* 8 hex digits, bit 0 = left */
    uint32_t m = 0;
    for (int y = 0; y < SY; y++) {
        char ch = rows[y];
        m |= (uint32_t)(ch <= '9' ? ch - '0' : ch - 'a' + 10) << (y * SX);
    }
    g_glyph[g_nglyph].mask = m;
    g_glyph[g_nglyph++].cp = cp;
}

static void glyphs_init(void) {
    if (g_nglyph) return;
    /* blocks: exact shapes (the match also tries them inverted) */
    glyph(0x2581, "0000000f"); glyph(0x2582, "000000ff"); glyph(0x2583, "00000fff");
    glyph(0x2584, "0000ffff"); glyph(0x2585, "000fffff"); glyph(0x2586, "00ffffff");
    glyph(0x2587, "0fffffff"); glyph(0x258E, "11111111"); glyph(0x258C, "33333333");
    glyph(0x258A, "77777777"); glyph(0x2596, "00003333"); glyph(0x2597, "0000cccc");
    glyph(0x2598, "33330000"); glyph(0x259D, "cccc0000"); glyph(0x259A, "3333cccc");
    /* lines */
    glyph(0x2500, "000f0000"); glyph(0x2500, "0000f000"); glyph(0x2501, "000ff000");
    glyph(0x2502, "22222222"); glyph(0x2502, "44444444"); glyph(0x2503, "66666666");
    glyph(0x2571, "88442211"); glyph(0x2572, "11224488");
    glyph(0x2571, "8c462311"); glyph(0x2572, "13264c88");
    glyph(0x256D, "0000c222"); glyph(0x256E, "00003444");
    glyph(0x2570, "222c0000"); glyph(0x256F, "44430000");
}

static int popcount(uint32_t v) {
    v -= v >> 1 & 0x55555555u;
    v = (v & 0x33333333u) + (v >> 2 & 0x33333333u);
    return (int)((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
}

static uint32_t mean(const uint32_t *s, uint32_t mask) {
    uint32_t r = 0, g = 0, b = 0, n = 0;
    for (int i = 0; i < SX * SY; i++) {
        if (!(mask >> i & 1)) continue;
        r += s[i] >> 16 & 255;
        g += s[i] >> 8 & 255;
        b += s[i] & 255;
        n++;
    }
    return n ? (r / n) << 16 | (g / n) << 8 | b / n : 0;
}

static void to_cells(FdAsciiEngine *e) {
    const size_t W = (size_t)e->cols * SX;
    const bool pale = luma(e->color[M_TOP]) > 120 || luma(e->color[M_PANTS]) > 120 || luma(e->color[M_HAIR]) > 120;
    for (int cy = 0; cy < e->rows; cy++) {
        for (int cx = 0; cx < e->cols; cx++) {
            uint32_t s[SX * SY];
            int lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
            bool paper = true, dark = true; /* nothing but skin; nothing but hair or cloth */
            for (int y = 0; y < SY; y++) {
                for (int x = 0; x < SX; x++) {
                    size_t i = ((size_t)cy * SY + (size_t)y) * W + (size_t)cx * SX + (size_t)x;
                    uint32_t v = s[y * SX + x] = e->mat[i] ? e->px[i] : e->bg;
                    paper &= IS_PAPER(e->mat[i]);
                    dark &= e->mat[i] >= M_HAIR;
                    for (int k = 0; k < 3; k++) {
                        int q = (int)(v >> (8 * k) & 255);
                        if (q < lo[k]) lo[k] = q;
                        if (q > hi[k]) hi[k] = q;
                    }
                }
            }
            int ch = 1;
            for (int k = 0; k < 3; k++) if (hi[k] - lo[k] > hi[ch] - lo[ch]) ch = k;
            FdAsciiCell *o = &e->fb[(size_t)cy * (size_t)e->cols + (size_t)cx];
            o->cp = ' ';
            o->fg = o->bg = mean(s, 0xFFFFFFFFu);
            if (dark && hi[ch] - lo[ch] < 48) {
                const uint32_t mixed = ((uint32_t)cx * 73856093u ^ (uint32_t)cy * 19349663u) * 2654435761u;
                o->cp = '0' + (mixed >> 29 & 1);
                o->fg = shade(o->bg, pale && luma(o->bg) > 120 ? 0.55f : 3.6f); /* on a white coat they are dark */
            }
            if (paper && hi[ch] - lo[ch] < 26 && (o->bg & 255) * 0xF0 < (e->color[M_SKIN] & 255) * 0xE6) {
                o->cp = 0x2591; /* a quarter of it is dots: the same tone as before */
                o->fg = shade(o->bg, 0.55f);
                o->bg = shade(o->bg, 1.15f);
            }
            if (hi[ch] - lo[ch] < 14 || o->cp != ' ') continue;
            uint32_t m = 0;
            for (int i = 0; i < SX * SY; i++)
                if ((int)(s[i] >> (8 * ch) & 255) * 2 > hi[ch] + lo[ch]) m |= 1u << i;
            int best = 99;
            uint32_t mask = 0;
            for (int g = 0; g < g_nglyph; g++) {
                int d = popcount(m ^ g_glyph[g].mask);
                if (d > 16) d = 32 - d; /* inverted: swaps the two colours */
                if (g >= N_BLOCKS) d += 2; /* a line must fit clearly better */
                if (d < best) {
                    best = d;
                    mask = g_glyph[g].mask;
                    o->cp = g_glyph[g].cp;
                }
            }
            o->fg = mean(s, mask);
            o->bg = mean(s, ~mask);
        }
    }
}

/* --------------------------------- pose --------------------------------- */

/* Moves the arms and head towards the mood's pose over dt seconds. */
static void pose_step(FdAsciiEngine *e, float dt) {
    const float t = e->mt, w = sinf(t * 9.0f);
    V3 el[2], ha[2]; /* [0] = her right, viewer's left */
    float tilt = 0, nod = 0, turn = 0;
    for (int s = 0; s < 2; s++) {
        float k = s ? 1.0f : -1.0f;
        el[s] = v3(6.7f * k, 38.8f, -0.6f);
        ha[s] = v3(7.2f * k, 31.4f, 1.6f);
    }
    switch (e->mood) {
        case FD_MOOD_IDLE:
            turn = 0.22f * sinf(e->t * 0.45f);
            tilt = 0.05f * sinf(e->t * 0.8f);
            break;
        case FD_MOOD_THINK: /* hand to the chin, looking up */
            el[1] = v3(6.2f, 41.0f, 4.6f);  ha[1] = v3(2.6f, 49.4f, 5.6f);
            el[0] = v3(-6.4f, 39.4f, 2.0f); ha[0] = v3(0.6f, 40.0f, 5.6f);
            tilt = 0.17f + 0.03f * sinf(t * 1.3f);
            nod = -0.10f;
            break;
        case FD_MOOD_WORK: /* typing */
            el[0] = v3(-6.5f, 39.4f, 1.6f); ha[0] = v3(-2.8f, 39.8f + 0.8f * w, 7.8f);
            el[1] = v3(6.5f, 39.4f, 1.6f);  ha[1] = v3(2.8f, 39.8f - 0.8f * w, 7.8f);
            nod = 0.16f;
            turn = 0.12f * sinf(t * 1.1f);
            break;
        case FD_MOOD_TALK: /* explaining with one hand */
            el[1] = v3(7.4f, 39.6f, 2.4f);
            ha[1] = v3(10.6f + 0.9f * sinf(t * 3.0f), 44.6f + 1.1f * sinf(t * 4.2f), 5.6f);
            nod = 0.05f * sinf(t * 5.0f);
            tilt = 0.06f * sinf(t * 2.1f);
            break;
        case FD_MOOD_HAPPY: /* both arms up */
            el[0] = v3(-9.6f, 52.6f, 1.0f); ha[0] = v3(-9.8f - w * 0.6f, 59.8f, 2.0f);
            el[1] = v3(9.6f, 52.6f, 1.0f);  ha[1] = v3(9.8f - w * 0.6f, 59.8f, 2.0f);
            tilt = 0.08f * sinf(t * 5.0f);
            break;
        case FD_MOOD_ALERT: /* hand raised */
            el[1] = v3(9.8f, 50.8f, 1.0f);
            ha[1] = v3(9.6f + 1.6f * sinf(t * 8.0f), 58.0f, 2.6f);
            break;
        case FD_MOOD_NONE:
        default: break;
    }
    const float k = dt < 0 ? 1.0f : 1.0f - expf(-9.0f * dt);
    for (int s = 0; s < 2; s++) {
        e->elbow[s] = mix(e->elbow[s], el[s], k);
        e->hand[s] = mix(e->hand[s], ha[s], k);
    }
    e->tilt += (tilt - e->tilt) * k;
    e->nod += (nod - e->nod) * k;
    e->turn += (turn - e->turn) * k;
}

/* Whole-body motion; returns the mark shown by the head ("" = none). */
static const char *mood_body(const FdAsciiEngine *e, Cam *c) {
    const float t = e->mt;
    switch (e->mood) {
        case FD_MOOD_IDLE:  c->stretch = 0.35f * sinf(e->t * 1.6f);
                            c->sway = 0.6f * sinf(e->t * 0.7f); return "";
        case FD_MOOD_THINK: c->stretch = 0.3f * sinf(t * 1.6f);
                            return (int)(t * 2.0f) & 1 ? "\xE2\x80\xA6" : "?";
        case FD_MOOD_WORK:  c->stretch = 0.25f * sinf(t * 9.0f); return "";
        case FD_MOOD_TALK:  c->stretch = 0.35f * sinf(t * 4.0f); return "";
        case FD_MOOD_HAPPY: c->lift = 2.6f * fabsf(sinf(t * 5.0f)); return "\xE2\x99\xA5";
        case FD_MOOD_ALERT: c->sway = fmodf(t, 1.6f) < 0.5f ? 0.9f * sinf(t * 25.0f) : 0;
                            return "!";
        case FD_MOOD_NONE:
        default:            return "";
    }
}

void fd_ascii_render(FdAsciiEngine *e) {
    if (!e) return;
    const size_t n = (size_t)e->cols * (size_t)e->rows * SX * SY;
    memset(e->mat, M_NONE, n);
    for (size_t i = 0; i < n; i++) e->zb[i] = -1e9f;

    Cam c;
    memset(&c, 0, sizeof(c));
    c.W = (float)(e->cols * SX);
    c.H = (float)(e->rows * SY);
    /* close up, she turns to you and the camera comes down: both eyes show */
    const float yaw = e->yaw + (e->close ? 0.22f : 0.0f), pitch = e->pitch - (e->close ? 0.2f : 0.0f);
    c.cy = cosf(yaw);      c.sy = sinf(yaw);
    c.cp = cosf(pitch);    c.sp = sinf(pitch);
    c.ct = cosf(-e->tilt); c.st = sinf(-e->tilt);
    c.cn = cosf(e->nod);   c.sn = sinf(e->nod);
    c.cu = cosf(e->turn);  c.su = sinf(e->turn);
    /* frame the whole figure, or head to waist */
    c.target = e->close ? 51.2f : 31.0f;
    c.scale = fminf(c.H / (e->close ? 24.0f : 66.0f), c.W / (e->close ? 17.0f : 28.0f)) /
              e->zoom;

    for (int k = -9; k <= 9; k += 9) { /* the tile she stands on */
        uint32_t col = shade(e->color[M_FLOOR], k ? 1.4f : 0.9f);
        line3(e, &c, v3((float)k, 0, -9), v3((float)k, 0, 9), col);
        line3(e, &c, v3(-9, 0, (float)k), v3(9, 0, (float)k), col);
    }
    e->lids = blink(e);
    const char *mark = mood_body(e, &c);
    draw_model(e, &c);
    if (e->physics) draw_hem(e, &c);
    draw_ink(e);
    to_cells(e);

    if (*mark) {
        V3 p = project(&c, v3(7.3f, 62.0f, 0), true);
        int x = (int)p.x / SX, y = (int)p.y / SY;
        if (x >= 0 && x < e->cols && y >= 0 && y < e->rows) {
            FdAsciiCell *o = &e->fb[(size_t)y * (size_t)e->cols + (size_t)x];
            const unsigned char *u = (const unsigned char *)mark;
            o->cp = u[0] < 0x80 ? u[0] : (uint32_t)(u[0] & 15) << 12 | (uint32_t)(u[1] & 63) << 6 |
                      (uint32_t)(u[2] & 63);
            o->fg = e->mood == FD_MOOD_HAPPY ? 0xFF7BA5u : 0xF2B65Cu;
            o->bg = e->bg;
        }
    }
}

/* --------------------------------- API ---------------------------------- */

static bool fb_alloc(FdAsciiEngine *e, int cols, int rows) {
    size_t n = (size_t)cols * (size_t)rows, s = n * SX * SY;
    FdAsciiCell *fb = calloc(n, sizeof(*fb));
    uint32_t *px = calloc(s, sizeof(*px));
    float *zb = calloc(s, sizeof(*zb));
    uint8_t *mat = calloc(s, 1);
    if (!fb || !px || !zb || !mat) {
        free(fb);
        free(px);
        free(zb);
        free(mat);
        return false;
    }
    free(e->fb);
    free(e->px);
    free(e->zb);
    free(e->mat);
    e->fb = fb;
    e->px = px;
    e->zb = zb;
    e->mat = mat;
    e->cols = cols;
    e->rows = rows;
    return true;
}

static void clamp_size(int *cols, int *rows) {
    if (*cols < 12) *cols = 12;
    if (*rows < 8) *rows = 8;
    if (*cols > FD_ASCII_MAX_COLS) *cols = FD_ASCII_MAX_COLS;
    if (*rows > FD_ASCII_MAX_ROWS) *rows = FD_ASCII_MAX_ROWS;
}

FdAsciiEngine *fd_ascii_new(int cols, int rows) {
    clamp_size(&cols, &rows);
    glyphs_init();
    FdAsciiEngine *e = calloc(1, sizeof(*e));
    if (!e) return NULL;
    if (!fb_alloc(e, cols, rows)) {
        free(e);
        return NULL;
    }
    fd_ascii_set_look(e, &(FdAsciiLook){ COLOR[M_HAIR], COLOR[M_TOP], COLOR[M_PANTS], COLOR[M_SKIN], COLOR[M_BAND], FD_ASCII_BG });
    e->physics = true;
    fd_ascii_reset_view(e);
    cloth_init(&e->cloth);
    for (int i = 0; i < 90; i++) cloth_step(&e->cloth, 0, 0); /* let it settle */
    pose_step(e, -1.0f);
    fd_ascii_render(e);
    return e;
}

void fd_ascii_free(FdAsciiEngine *e) {
    if (!e) return;
    free(e->fb);
    free(e->px);
    free(e->zb);
    free(e->mat);
    free(e);
}

bool fd_ascii_resize(FdAsciiEngine *e, int cols, int rows) {
    if (!e) return false;
    clamp_size(&cols, &rows);
    if (cols == e->cols && rows == e->rows) return true;
    return fb_alloc(e, cols, rows);
}

void fd_ascii_rotate(FdAsciiEngine *e, float dyaw, float dpitch) {
    if (!e) return;
    e->yaw += dyaw;
    e->pitch = clampf(e->pitch + dpitch, -0.3f, 1.2f);
    if (e->yaw > PI2 / 2) e->yaw -= PI2;
    if (e->yaw < -PI2 / 2) e->yaw += PI2;
}

void fd_ascii_zoom(FdAsciiEngine *e, float factor) {
    if (e) e->zoom = clampf(e->zoom * factor, 0.35f, 2.5f);
}

void fd_ascii_reset_view(FdAsciiEngine *e) {
    if (!e) return;
    e->yaw = -0.45f; /* the sheet's first view: front left, from above */
    e->pitch = 0.48f;
    e->zoom = 1.0f;
}

float fd_ascii_yaw(const FdAsciiEngine *e) { return e ? e->yaw : 0.0f; }
float fd_ascii_pitch(const FdAsciiEngine *e) { return e ? e->pitch : 0.0f; }

void fd_ascii_set_look(FdAsciiEngine *e, const FdAsciiLook *l) {
    if (!e) return;
    const uint32_t c[MATS] = { 0, COLOR[M_FLOOR], l->skin, l->skin, l->skin, l->hair, l->top, l->top, l->trousers, l->band, l->hair };
    memcpy(e->color, c, sizeof(c));
    e->bg = l->backdrop;
}

void fd_ascii_set_physics(FdAsciiEngine *e, bool on) {
    if (!e) return;
    e->physics = on;
    if (on) cloth_init(&e->cloth);
}

bool fd_ascii_physics(const FdAsciiEngine *e) { return e ? e->physics : false; }

void fd_ascii_set_paused(FdAsciiEngine *e, bool paused) {
    if (e) e->paused = paused;
}

void fd_ascii_set_closeup(FdAsciiEngine *e, bool on) { if (e) e->close = on; }

void fd_ascii_set_mood(FdAsciiEngine *e, FdAsciiMood mood) {
    if (!e || e->mood == mood) return;
    e->mood = mood;
    e->mt = 0.0f;
}

void fd_ascii_tick(FdAsciiEngine *e, float dt) {
    if (!e || e->paused) return;
    dt = dt <= 0.0f ? STEP : fminf(dt, 0.1f);
    e->mt += dt;
    e->t += dt;
    pose_step(e, dt);
    if (!e->physics) return;
    /* fixed steps: the cloth behaves the same at any frame rate */
    for (e->acc += dt; e->acc >= STEP; e->acc -= STEP) {
        float g = 4.0f + 3.0f * sinf(e->t * 1.7f) + 2.0f * sinf(e->t * 3.3f);
        cloth_step(&e->cloth, FD_ASCII_WIND_X * SIM_SCALE * g, 2.0f * sinf(e->t * 1.1f));
    }
}

const FdAsciiCell *fd_ascii_frame(const FdAsciiEngine *e) {
    return e ? e->fb : NULL;
}

bool fd_ascii_blinks(const FdAsciiEngine *e) { return e && blink(e) > 0; }
int fd_ascii_cols(const FdAsciiEngine *e) { return e ? e->cols : 0; }
int fd_ascii_rows(const FdAsciiEngine *e) { return e ? e->rows : 0; }

bool fd_ascii_key(FdAsciiEngine *e, int ch) {
    if (!e) return false;
    switch (ch) {
        case 'a': case 'A': fd_ascii_rotate(e, -0.09f, 0.0f); break;
        case 'd': case 'D': fd_ascii_rotate(e, 0.09f, 0.0f); break;
        case 'w': case 'W': fd_ascii_rotate(e, 0.0f, 0.06f); break;
        case 's': case 'S': fd_ascii_rotate(e, 0.0f, -0.06f); break;
        case 'z': case 'Z': case '-': fd_ascii_zoom(e, 1.1f); break;
        case 'x': case 'X': case '+': case '=': fd_ascii_zoom(e, 0.9f); break;
        case 'p': case 'P': fd_ascii_set_physics(e, !e->physics); break;
        case ' ': fd_ascii_set_paused(e, !e->paused); break;
        case 'r': case 'R': fd_ascii_reset_view(e); break;
        case 'q': case 'Q': return true;
        default: break;
    }
    return false;
}

/* ------------------------------ standalone ------------------------------ */
#ifdef FD_ASCII_MAIN

static void emit_ansi(const FdAsciiEngine *e) {
    uint32_t fg = 1u << 24, bg = 1u << 24;
    for (int y = 0; y < e->rows; y++) {
        printf("\x1b[%d;1H", y + 1); /* no newline: the last row must not scroll */
        for (int x = 0; x < e->cols; x++) {
            const FdAsciiCell *c = &e->fb[(size_t)y * (size_t)e->cols + (size_t)x];
            if (c->fg != fg && c->cp != ' ')
                printf("\x1b[38;2;%u;%u;%um", (fg = c->fg) >> 16, c->fg >> 8 & 255u, c->fg & 255u);
            if (c->bg != bg)
                printf("\x1b[48;2;%u;%u;%um", (bg = c->bg) >> 16, c->bg >> 8 & 255u, c->bg & 255u);
            if (c->cp < 0x80) putchar((int)c->cp);
            else printf("%c%c%c", (int)(0xE0 | c->cp >> 12), (int)(0x80 | (c->cp >> 6 & 63)),
                        (int)(0x80 | (c->cp & 63)));
        }
    }
    fputs("\x1b[0m", stdout);
    fflush(stdout);
}

static void term_size(int *cols, int *rows) {
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO bi;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h, &bi)) {
        *cols = bi.srWindow.Right - bi.srWindow.Left + 1;
        *rows = bi.srWindow.Bottom - bi.srWindow.Top + 1;
        return;
    }
#else
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
        return;
    }
#endif
    *cols = 120;
    *rows = 60;
}

#ifndef _WIN32
static struct termios g_old_tio;
static bool g_raw;

static void raw_enter(void) {
    if (tcgetattr(STDIN_FILENO, &g_old_tio) != 0) return;
    struct termios t = g_old_tio;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &t);
    g_raw = true;
}

static void raw_leave(void) {
    if (g_raw) tcsetattr(STDIN_FILENO, TCSANOW, &g_old_tio);
}

/* returns mapped key char, 0 when none */
static int poll_key(void) {
    unsigned char c;
    ssize_t n = read(STDIN_FILENO, &c, 1);
    if (n != 1) return 0;
    if (c != 27) return c;
    unsigned char seq[2];
    if (read(STDIN_FILENO, &seq[0], 1) != 1) return 0;
    if (seq[0] != '[' && seq[0] != 'O') return 0;
    if (read(STDIN_FILENO, &seq[1], 1) != 1) return 0;
    switch (seq[1]) {
        case 'A': return 'w';
        case 'B': return 's';
        case 'C': return 'd';
        case 'D': return 'a';
        default: return 0;
    }
}
#else
static int poll_key(void) {
    if (!_kbhit()) return 0;
    int c = _getch();
    if (c == 0 || c == 224) {
        c = _getch();
        switch (c) {
            case 72: return 'w';
            case 80: return 's';
            case 75: return 'a';
            case 77: return 'd';
            default: return 0;
        }
    }
    return c;
}
#endif

int main(int argc, char **argv) {
    int cols = 0, rows = 0, frames = 240;
    float yaw = 0.0f;
    int mood = FD_MOOD_IDLE;
    bool smoke = false, close_up = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--smoke") == 0) {
            smoke = true;
            if (i + 2 < argc) {
                cols = atoi(argv[i + 1]);
                rows = atoi(argv[i + 2]);
                i += 2;
            }
        } else if (strcmp(argv[i], "--yaw") == 0 && i + 1 < argc) {
            yaw = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--mood") == 0 && i + 1 < argc) {
            mood = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--close") == 0) {
            close_up = true;
        }
    }
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        if (GetConsoleMode(h, &mode))
            SetConsoleMode(h, mode | 0x0004); /* ENABLE_VIRTUAL_TERMINAL */
    }
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (cols <= 0 || rows <= 0) term_size(&cols, &rows);
    if (smoke && cols == 0) { cols = 120; rows = 60; }
    FdAsciiEngine *e = fd_ascii_new(cols, rows);
    if (!e) {
        fputs("fd_ascii: out of memory\n", stderr);
        return 1;
    }
    fd_ascii_set_closeup(e, close_up);
    fd_ascii_set_mood(e, mood >= FD_MOOD_NONE && mood <= FD_MOOD_ALERT ? (FdAsciiMood)mood : FD_MOOD_IDLE);
    if (yaw != 0.0f) fd_ascii_rotate(e, yaw * 0.01745329f, 0.0f);
    if (smoke) {
        for (int i = 0; i < frames; i++) fd_ascii_tick(e, 1.0f / 60.0f);
        fd_ascii_render(e);
        fputs("\x1b[2J", stdout);
        emit_ansi(e);
        fd_ascii_free(e);
        return 0;
    }
#ifndef _WIN32
    raw_enter();
#endif
    fputs("\x1b[2J\x1b[?25l", stdout);
    for (;;) {
        int nc, nr;
        term_size(&nc, &nr);
        if (nc != e->cols || nr != e->rows) {
            if (!fd_ascii_resize(e, nc, nr)) break;
            fputs("\x1b[2J", stdout);
        }
        int ch;
        while ((ch = poll_key()) != 0) {
            if (fd_ascii_key(e, ch)) goto done;
        }
        fd_ascii_tick(e, 1.0f / 30.0f);
        fd_ascii_render(e);
        emit_ansi(e);
#ifdef _WIN32
        Sleep(33);
#else
        usleep(33000);
#endif
    }
done:
    fputs("\x1b[?25h\x1b[0m\n", stdout);
#ifndef _WIN32
    raw_leave();
#endif
    fd_ascii_free(e);
    return 0;
}

#endif /* FD_ASCII_MAIN */