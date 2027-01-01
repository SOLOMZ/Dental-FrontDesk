/*
 * fd_ascii.h - 3D companion (a dental assistant in black scrubs, inked like
 * a model sheet) for terminals.
 *
 * A software renderer in plain C: 32 samples per character cell, matched to
 * Unicode block and line glyphs with two 24-bit colours each. Any size, no
 * GPU, no curses. (The name is historical: the first version drew ASCII.)
 * Hosts blit fd_ascii_frame() into their own cell buffers; the standalone
 * build (-DFD_ASCII_MAIN) draws to the terminal itself.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FD_ASCII_BG 0x11161Cu /* backdrop, for hosts that blend it in */
#define FD_ASCII_MAX_COLS 400
#define FD_ASCII_MAX_ROWS 200

typedef struct {
    uint32_t cp;     /* Unicode glyph, ' ' = plain background */
    uint32_t fg, bg; /* 0xRRGGBB */
} FdAsciiCell;

typedef struct FdAsciiEngine FdAsciiEngine;

/* Her colours, 0xRRGGBB, and what she stands before. Ink, dots and digits follow from them, so
 * she can be made out in all. Until set: those of the model sheet. */
typedef struct { uint32_t hair, top, trousers, skin, band, backdrop; } FdAsciiLook;

/* Allocates at cols x rows (clamped to sane bounds). NULL on OOM. */
FdAsciiEngine *fd_ascii_new(int cols, int rows);
void fd_ascii_free(FdAsciiEngine *e);
bool fd_ascii_resize(FdAsciiEngine *e, int cols, int rows);
void fd_ascii_set_look(FdAsciiEngine *e, const FdAsciiLook *look);

/* Camera: yaw/pitch in radians; zoom factor > 1 moves away. */
void fd_ascii_rotate(FdAsciiEngine *e, float dyaw, float dpitch);
void fd_ascii_zoom(FdAsciiEngine *e, float factor);
void fd_ascii_reset_view(FdAsciiEngine *e);
float fd_ascii_yaw(const FdAsciiEngine *e);
float fd_ascii_pitch(const FdAsciiEngine *e);

void fd_ascii_set_physics(FdAsciiEngine *e, bool on);
bool fd_ascii_physics(const FdAsciiEngine *e);
void fd_ascii_set_paused(FdAsciiEngine *e, bool paused);
void fd_ascii_set_closeup(FdAsciiEngine *e, bool on); /* head to waist */

/* What the assistant is doing, acted out by the whole body. */
typedef enum {
    FD_MOOD_NONE = 0, /* stands still                    */
    FD_MOOD_IDLE,     /* breathes, looks around          */
    FD_MOOD_THINK,    /* hand to the chin, looking up    */
    FD_MOOD_WORK,     /* types                           */
    FD_MOOD_TALK,     /* talks with one hand             */
    FD_MOOD_HAPPY,    /* hops, arms up                   */
    FD_MOOD_ALERT     /* hand up: needs a person, or failed */
} FdAsciiMood;
void fd_ascii_set_mood(FdAsciiEngine *e, FdAsciiMood mood);

/* Advance cloth sim by dt seconds (clamped internally). */
void fd_ascii_tick(FdAsciiEngine *e, float dt);
/* Rasterize model + cloth into the framebuffer. */
void fd_ascii_render(FdAsciiEngine *e);

/* rows x cols row-major framebuffer, valid after fd_ascii_render(). */
const FdAsciiCell *fd_ascii_frame(const FdAsciiEngine *e);
bool fd_ascii_blinks(const FdAsciiEngine *e); /* at this moment: do not stop the picture here */
int fd_ascii_cols(const FdAsciiEngine *e);
int fd_ascii_rows(const FdAsciiEngine *e);

/* Keybinds (shared by standalone and hosts):
 *   a/d or arrows left/right : yaw      w/s or arrows up/down : pitch
 *   z/x or -/+               : zoom     p : cloth on/off
 *   space                    : pause    r : reset view
 * Returns true when the engine should quit ('q'). */
bool fd_ascii_key(FdAsciiEngine *e, int ch);

/* Sheet vector, for inspectors. */
#define FD_ASCII_WIND_X (-0.5f)
#define FD_ASCII_GRAV_Y (-9.8f)

#ifdef __cplusplus
}
#endif
