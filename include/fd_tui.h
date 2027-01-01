#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    VIEW_TODAY_BOARD = 0,
    VIEW_MORNING_EXCEPTIONS,
    VIEW_CALENDAR,        /* [F3]/[w]: the month; Enter shows a day by room */
    VIEW_REFERRALS,
    VIEW_OUTBOX_WORKERS,
    VIEW_DIAGNOSIS,       /* [F6]/[d]: GPU radiograph findings (dentasm bridge) */
    VIEW_CHAT,            /* [F7]/[c]: LLM agent that runs the clinic */
    VIEW_ASCII_COMPANION, /* [F8]/[g]: 3D companion */
    VIEW_PERIO,           /* [F9]/[p]: periodontal chart */
    VIEW_STOCK,           /* [F10]/[s]: supplies, what to order */
    VIEW_SETTINGS,        /* [F11]/[o]: all that can be set, colours too */
    VIEW_COUNT
} TuiView;

typedef enum {
    MODAL_NONE = 0,
    MODAL_OMNI_SEARCH,     /* [/] filter of the list on screen */
    MODAL_FORM,            /* every dialog that takes text */
    MODAL_MENU,            /* pick one, type to narrow */
    MODAL_TABLE,           /* lists, the patient page, help */
    MODAL_LLM_CONFIG,      /* [o] in the chat tab: provider, key, autopilot */
    MODAL_LLM_OPTS,        /* from there: temperature and the like */
    MODAL_LOCK_SCREEN      /* patient data hidden until somebody signs in */
} TuiModal;

/* One cell of the terminal, 12 bytes without a gap: whole lines are compared at once. */
typedef struct {
    uint32_t codepoint : 24;
    uint32_t attrs : 8;    /* ATTR_BOLD | ATTR_DIM */
    uint32_t fg_rgb;       /* 0xFFRRGGBB */
    uint32_t bg_rgb;
} TuiCell;

typedef struct {
    int      rows, cols;
    TuiCell *front;        /* what the terminal shows */
    TuiCell *back;         /* the next frame */
    bool     full_redraw;  /* at the start, after a new size or a sign-in */
} TuiRenderer;

typedef struct {
    /* Navigation & stable selection */
    TuiView  active_view;
    TuiModal active_modal;
    int64_t  selected_appt_id;
    size_t   scroll_offset;

    /* Live header telemetry */
    uint32_t unverified_cnt;
    uint32_t preauth_cnt;
    uint32_t referral_alert_cnt;
    uint32_t stock_alert_cnt;
    int      staff;        /* sign-ins on file; 0 = anyone can unlock */

    /* Security & UX timers */
    int64_t  last_input_ms;
    char     toast_msg[256];
    int64_t  toast_expires_ms;

    /* I/O & renderer handles */
    int         sig_pipe_rd;
    void       *store;       /* FdStore* when running embedded (single-process) */
    TuiRenderer renderer;
    bool        dirty;
    bool        running;
} TuiApp;
