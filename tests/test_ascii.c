/* test_ascii.c - headless checks for the 3D terminal companion. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fd_ascii.h"

static int fails;

#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } \
} while (0)

static size_t count_ink(const FdAsciiEngine *e) {
    const FdAsciiCell *f = fd_ascii_frame(e);
    size_t n = 0;
    int cells = fd_ascii_cols(e) * fd_ascii_rows(e);
    for (int i = 0; i < cells; i++)
        if (f[i].cp != ' ' || f[i].bg != FD_ASCII_BG) n++;
    return n;
}

static int frame_diff(const FdAsciiEngine *a, const FdAsciiCell *snap,
                      int cells) {
    const FdAsciiCell *f = fd_ascii_frame(a);
    int d = 0;
    for (int i = 0; i < cells; i++)
        if (memcmp(&f[i], &snap[i], sizeof(f[i])) != 0) d++;
    return d;
}

int test_ascii(void);
int test_ascii(void) {
    FdAsciiEngine *e = fd_ascii_new(120, 60);
    CHECK(e != NULL, "engine alloc");
    if (!e) return 1;
    CHECK(fd_ascii_cols(e) == 120 && fd_ascii_rows(e) == 60, "resolution");
    CHECK(count_ink(e) > 400, "neutral frame renders the figure");

    /* drawn with block and line glyphs in many tones; hair and cloth are 0 and 1, no other ASCII */
    const FdAsciiCell *f = fd_ascii_frame(e);
    int ascii = 0, digits = 0, dots = 0, line = 0, colours = 0;
    for (int i = 0; i < 120 * 60; i++) {
        if (f[i].cp == '0' || f[i].cp == '1') digits++;
        else if (f[i].cp != ' ' && f[i].cp < 0x80) ascii++;
        if (f[i].cp == 0x2591) dots++;
        if (f[i].cp >= 0x2500 && f[i].cp < 0x2580) line++;
        if (i && f[i].bg != f[i - 1].bg) colours++;
    }
    CHECK(ascii == 0, "no ASCII glyphs but the digits");
    CHECK(digits > 200 && dots > 3, "digits in hair and cloth, dots on shaded skin");
    CHECK(line > 50 && colours > 500, "line work and shading present");

    /* rotation changes the projection */
    int cells = 120 * 60;
    FdAsciiCell *snap = malloc((size_t)cells * sizeof(*snap));
    CHECK(snap != NULL, "snapshot alloc");
    if (!snap) { fd_ascii_free(e); return 1; }
    memcpy(snap, f, (size_t)cells * sizeof(*snap));
    fd_ascii_rotate(e, 1.5707963f, 0.0f);
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) > 200, "yaw 90 changes the frame");
    CHECK(count_ink(e) > 100, "side view still shows the body");

    fd_ascii_rotate(e, 0.0f, 0.6f);
    fd_ascii_render(e);
    CHECK(count_ink(e) > 100, "pitched view still shows the body");
    fd_ascii_reset_view(e);
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) == 0, "reset restores the neutral frame");

    /* cloth sim advances and stays bounded */
    memcpy(snap, fd_ascii_frame(e), (size_t)cells * sizeof(*snap));
    for (int i = 0; i < 600; i++) fd_ascii_tick(e, 1.0f / 60.0f);
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) > 20, "cloth moves over 10 s");
    for (int i = 0; i < 6000; i++) fd_ascii_tick(e, 1.0f / 60.0f);
    fd_ascii_render(e);
    CHECK(count_ink(e) > 400, "cloth stable after 100 s (no explosion)");

    /* physics toggle + pause */
    fd_ascii_set_physics(e, false);
    fd_ascii_render(e);
    memcpy(snap, fd_ascii_frame(e), (size_t)cells * sizeof(*snap));
    fd_ascii_set_physics(e, true);
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) > 100, "the tunic hem is drawn");
    fd_ascii_set_paused(e, true);
    memcpy(snap, fd_ascii_frame(e), (size_t)cells * sizeof(*snap));
    fd_ascii_tick(e, 1.0f / 60.0f);
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) == 0, "pause freezes the sim");
    fd_ascii_set_paused(e, false);

    /* other colours, and the first ones again */
    const FdAsciiLook first = { 0x24262C, 0x2A2C33, 0x2A2C33, 0xF4F3F0, 0x3A3D45, FD_ASCII_BG },
                      other = { 0x3B2A20, 0xE4E8EC, 0x39506B, 0xE0B08C, 0x6B7A8A, 0xFAFBFC };
    fd_ascii_render(e);
    memcpy(snap, fd_ascii_frame(e), (size_t)cells * sizeof(*snap));
    fd_ascii_set_look(e, &other);
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) > 400 && fd_ascii_frame(e)[0].bg == 0xFAFBFC, "another look, on another ground");
    fd_ascii_set_look(e, &first);
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) == 0, "the first look is what she has until one is chosen");

    /* dynamic resolution */
    CHECK(fd_ascii_resize(e, 80, 40), "resize down");
    fd_ascii_render(e);
    CHECK(count_ink(e) > 100, "renders at 80x40");
    CHECK(fd_ascii_resize(e, 200, 100), "resize up");
    fd_ascii_render(e);
    CHECK(count_ink(e) > 400, "renders at 200x100");
    CHECK(fd_ascii_resize(e, 5, 5), "tiny resize clamps");
    CHECK(fd_ascii_cols(e) >= 12 && fd_ascii_rows(e) >= 8, "clamped bounds");

    /* keybinds */
    float yaw = fd_ascii_yaw(e);
    CHECK(!fd_ascii_key(e, 'd'), "d does not quit");
    CHECK(fd_ascii_yaw(e) > yaw, "d yaws right");
    CHECK(!fd_ascii_key(e, 'p'), "p toggles cloth");
    CHECK(!fd_ascii_physics(e), "p turned cloth off");
    fd_ascii_key(e, 'p');
    CHECK(fd_ascii_key(e, 'q'), "q quits");

    /* NULL safety */
    fd_ascii_tick(NULL, 0.016f);
    fd_ascii_render(NULL);
    fd_ascii_rotate(NULL, 1.0f, 1.0f);
    CHECK(fd_ascii_frame(NULL) == NULL, "null frame");
    fd_ascii_free(NULL);

    /* moods: move without cloth, NONE returns to the rest pose */
    CHECK(fd_ascii_resize(e, 120, 60), "resize back");
    fd_ascii_reset_view(e);
    fd_ascii_set_paused(e, false);
    fd_ascii_set_physics(e, false);
    fd_ascii_render(e);
    memcpy(snap, fd_ascii_frame(e), (size_t)cells * sizeof(*snap));
    for (int m = FD_MOOD_IDLE; m <= FD_MOOD_ALERT; m++) {
        FdAsciiCell *a = malloc((size_t)cells * sizeof(*a));
        if (!a) return 1;
        fd_ascii_set_mood(e, (FdAsciiMood)m);
        fd_ascii_tick(e, 0.1f);
        fd_ascii_render(e);
        memcpy(a, fd_ascii_frame(e), (size_t)cells * sizeof(*a));
        for (int i = 0; i < 3; i++) fd_ascii_tick(e, 0.1f);
        fd_ascii_render(e);
        CHECK(frame_diff(e, a, cells) > 0 && count_ink(e) > 400,
              "mood animates the body");
        free(a);
    }
    /* she blinks: never longer than a moment, 6 to 20 times in half a minute, and it shows */
    fd_ascii_reset_view(e);
    fd_ascii_set_mood(e, FD_MOOD_IDLE);
    int blinks = 0, run = 0, longest = 0;
    bool seen = false;
    for (int i = 0; i < 30 * 60; i++) {
        fd_ascii_tick(e, 1.0f / 60.0f);
        run = fd_ascii_blinks(e) ? run + 1 : 0;
        blinks += run == 1;
        if (run > longest) longest = run;
        if (run != 9 || seen) continue; /* lids down */
        fd_ascii_set_closeup(e, true);
        fd_ascii_render(e);
        FdAsciiCell *a = malloc((size_t)cells * sizeof(*a));
        if (!a) return 1;
        memcpy(a, fd_ascii_frame(e), (size_t)cells * sizeof(*a));
        for (int k = 0; k < 10; k++) fd_ascii_tick(e, 1.0f / 60.0f);
        fd_ascii_render(e);
        seen = !fd_ascii_blinks(e) && frame_diff(e, a, cells) > 10;
        fd_ascii_set_closeup(e, false);
        free(a);
    }
    CHECK(blinks >= 6 && blinks <= 20 && longest <= 20 && seen, "she blinks");
    fd_ascii_set_mood(e, FD_MOOD_NONE);
    for (int i = 0; i < 50; i++) fd_ascii_tick(e, 0.1f); /* arms ease back */
    fd_ascii_render(e);
    CHECK(frame_diff(e, snap, cells) < 20, "no mood returns to the rest pose");

    free(snap);
    fd_ascii_free(e);
    if (fails) {
        printf("test_ascii: %d failure(s)\n", fails);
        return 1;
    }
    printf("test_ascii: OK (3D figure, rotation, Verlet cloth, resize, keys)\n");
    return 0;
}