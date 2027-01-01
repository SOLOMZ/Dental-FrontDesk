/*
 * fd_tui.c - the front desk on a terminal: this file starts it, waits for keys and ends it. The rest is
 * in parts/, included below in the order in which they use each other (one program, one compilation).
 *
 * One thread draws and changes records; others only read keys, ask the model, or copy files. Every
 * change of a record goes through fd_domain / fd_store with the version that was on the screen, so two
 * computers cannot overwrite each other unnoticed.
 *
 * --smoke draws one frame to stdout and ends: a check without a terminal.
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "fd_tui.h"
#include "fd_ascii.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>

#ifdef _WIN32
#include <windows.h>
/* Legacy conhost (PowerShell / cmd.exe) ignores ANSI/VT escape sequences
 * unless ENABLE_VIRTUAL_TERMINAL_PROCESSING (0x0004) is set on the output
 * handle; without it the TUI frames render as a blank screen. */
static void win_enable_vt(void) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h != NULL && h != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        if (GetConsoleMode(h, &mode)) SetConsoleMode(h, mode | 0x0004u);
    }
}
#else
static void win_enable_vt(void) {}
#endif

#include "fd_domain.h"
#include "fd_clinical.h"
#include "fd_files.h"
#include "fd_agent.h"
#include "fd_llm.h"
#include "fd_net.h"
#include "fd_vault.h"
#include "fd_clinic.h"
#include "fd_json.h"
#include "fd_host.h"
#include "fd_lang.h"
#include "fd_qr.h"
#include "fd_send.h"
#include <math.h>
#include "sqlite3.h"

#include "parts/state.c"           /* Everything the screens share */
#include "parts/terminal.c"        /* The terminal */
#include "parts/render.c"          /* From cells to the terminal */
#include "parts/screens.c"         /* What is drawn */
#include "parts/chat.c"            /* The agent's tab (F7): asking, and what comes back */
#include "parts/models.c"          /* Which model the agent uses */
#include "parts/chat_view.c"       /* How that tab looks */
#include "parts/voice.c"           /* Speaking instead of typing (Ctrl+R) */
#include "parts/perio.c"           /* The periodontal chart (F9) */
#include "parts/forms.c"           /* Windows over the screen */
#include "parts/tables.c"          /* Menus and lists */
#include "parts/frame.c"           /* The lock screen, and one whole frame from all that is above */
#include "parts/records.c"         /* What is done with X-rays, a patient's folder, visits, referrals and messages */
#include "parts/actions.c"         /* One's own PIN again, the list of everything that can be done (A), language, colours, folders of the agent */
#include "parts/auto.c"            /* Automated tasks: what the agent does at a set time */
#include "parts/safety.c"          /* Encryption, the second copy, the packed copy, and deleting everything */
#include "parts/saving.c"          /* What happens when a form is saved */
#include "parts/settings.c"        /* The Settings tab (F11) and what the companion wears */
#include "parts/picking.c"         /* Keys in menus and lists, and signing in */
#include "parts/keys.c"            /* Keys */
#include "parts/bench.c"           /* Runs without a person */

/* ---- the parts of a run, in their order ---- */
typedef struct {
    const char *db, *backup, *restore, *diag;
    bool smoke, bench;
    int view, iters;       /* the tab to begin with, 1-11; key presses of --bench */
} Args;

static bool args_read(int argc, char **argv, Args *a) {
    *a = (Args){ .db = "frontdesk.db", .view = VIEW_CHAT + 1, .iters = 20000 }; /* the agent comes first */
    for (int i = 1; i < argc; i++) {
        const char *const next = i + 1 < argc ? argv[i + 1] : NULL, **text = NULL;
        if (strcmp(argv[i], "--smoke") == 0) a->smoke = true;
        else if (strcmp(argv[i], "--bench") == 0) {
            a->bench = true;
            if (next && isdigit((unsigned char)next[0])) a->iters = atoi(argv[++i]);
            a->iters = a->iters < 100 ? 100 : a->iters > 100000 ? 100000 : a->iters;
        } else if (!next) return false;
        else if (strcmp(argv[i], "--view") == 0) a->view = atoi(argv[++i]);
        else if (strcmp(argv[i], "--db") == 0) text = &a->db;
        else if (strcmp(argv[i], "--backup") == 0) text = &a->backup;
        else if (strcmp(argv[i], "--restore") == 0) text = &a->restore;
        else if (strcmp(argv[i], "--diag") == 0) text = &a->diag;
        else return false;
        if (text) *text = argv[++i];
    }
    if (a->bench) a->db = ":memory:"; /* never a clinic's database */
    return true;
}

/* --host: this program becomes fd_host. The starters put --db before it. */
static int host_instead(char **argv) {
    char exe[640];
    fd_exe_dir(exe, sizeof(exe) - 20);
    strcat(exe, "/fd_host");
    execv(exe, argv);
    fprintf(stderr, "the program fd_host is missing: %s\n", exe);
    return 1;
}

static const char NOT_TAKEN[] = N_("Services, their keys and the second backup were not taken from the copy: look at the Settings tab (F11).");

static int restore_copy(const Args *a) {
    char err[1200];
    const bool ok = fd_store_restore(a->db, a->restore, err, sizeof(err)) == FD_OK;
    if (ok) printf("%s has been restored from %s\n%s\n", a->db, a->restore, T(NOT_TAKEN));
    else fprintf(stderr, "Not restored: %s\n", err);
    return ok ? 0 : 1;
}

static int backup_copy(const Args *a, FdStore *store) {
    char err[1200], made[FD_PACK_KEY] = "";
    const size_t n = strlen(a->backup);
    const char *key = getenv("FD_PACK_KEY");
    const bool packed = n > 4 && strcmp(a->backup + n - 4, ".fdz") == 0;
    if (packed && (!key || !*key)) key = fd_vault_new_key(made) ? made : "";
    const bool ok = packed ? fd_vault_pack(a->db, a->backup, key, err, sizeof(err))
                           : fd_store_backup(store, a->backup, err, sizeof(err)) == FD_OK;
    if (ok && made[0]) printf("Only this key opens it. Write it down: %s\n", made);
    if (ok) printf("%s has been saved to %s\n", a->db, a->backup);
    else fprintf(stderr, "Not saved: %s\n", err);
    return ok ? 0 : 1;
}

/* A new size of the window and the wish to end arrive through a pipe, where poll() sees them. */
static void signals_catch(void) {
    int p[2];
    g_app.sig_pipe_rd = -1;
    if (pipe(p) != 0) return;
    for (int i = 0; i < 2; i++) (void)fcntl(p[i], F_SETFL, O_NONBLOCK); /* emptying it must not wait */
    g_app.sig_pipe_rd = p[0];
    g_sig_pipe_wr = p[1];
    const struct sigaction sa = { .sa_handler = sig_handler };
    sigaction(SIGWINCH, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
}

/* The screen: the terminal's, or one of a fixed size for --smoke and --bench. */
static bool screen_open(Args *a) {
    int rows = 30, cols = 100;
    if (!a->smoke && !a->bench && (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))) {
        fprintf(stderr, "[fd_tui] stdin/stdout is not an interactive terminal; rendering one frame instead "
                "(redirect to a file, or run from an interactive terminal for the live TUI).\n");
        a->smoke = true;
    }
    if (!a->smoke && !a->bench) {
        term_size(&rows, &cols);
        atexit(term_exit_raw);
        if (!term_enter_raw()) /* rare: the picture works, keys may come line by line */
            fprintf(stderr, "[fd_tui] WARNING: cannot enter raw mode; continuing without keyboard escape handling.\n");
    } else if (a->smoke) {
        const char *l = getenv("LINES"), *c = getenv("COLUMNS");
        if (l && c && atoi(l) > 0 && atoi(l) <= 500 && atoi(c) > 0 && atoi(c) <= 1000) {
            rows = atoi(l);
            cols = atoi(c);
        }
    }
    if (!renderer_alloc(&g_app.renderer, rows, cols)) {
        fprintf(stderr, "[ERR] OOM renderer\n");
        return false;
    }
    return true;
}

/* A thread waits for keys and passes them on through a pipe: poll() of some consoles goes deaf when
 * the window loses the focus. Without it (FD_TUI_NO_THREAD) the keys are read from the terminal. */
static void keyboard_open(void) {
    struct termios raw;
    if (getenv("FD_TUI_NO_THREAD") != NULL || !input_thread_start()) return;
    g_thread_started = true;
    if (!g_raw_active || tcgetattr(STDIN_FILENO, &raw) != 0) return;
    raw.c_cc[VMIN] = 1; /* now a read may wait: only the thread reads */
    raw.c_cc[VTIME] = 0;
    (void)tcsetattr(STDIN_FILENO, TCSANOW, &raw);
}

/* Milliseconds between two pictures of the companion, 0 = it stands still: 30 a second full size, 12
 * beside the chat, never more than a tenth of a slow processor (one picture took `cost`), and none
 * when nobody has touched a key for a minute and the agent rests. */
static int companion_pace(int64_t cost) {
    int ms = g_app.active_modal != MODAL_NONE || !g_buddy_moves ? 0
             : g_app.active_view == VIEW_ASCII_COMPANION ? 33
             : g_app.active_view == VIEW_CHAT && g_buddy_chat && g_app.renderer.cols >= 100 ? 80 : 0;
    if (ms && ms < 10 * cost) ms = cost < 100 ? (int)(10 * cost) : 1000;
    if (!g_chat_busy && g_mood == FD_MOOD_IDLE && fd_now_ms() - g_app.last_input_ms > 60000 &&
        !fd_ascii_blinks(g_ascii)) ms = 0;
    return ms;
}

/* Things on screen that change by themselves: a message that goes, the time until it locks. */
static void clocks_tick(int64_t now) {
    static bool toast_up;
    static int64_t left_shown;
    const bool toast_now = g_app.toast_msg[0] && now < g_app.toast_expires_ms;
    int64_t left = (g_data.lock_ms - (now - g_app.last_input_ms) + 999) / 1000;
    if (left > 60) left = 60 + (left + 59) / 60;
    if ((toast_up && !toast_now) || (left != left_shown && g_app.active_modal != MODAL_LOCK_SCREEN)) g_app.dirty = true;
    toast_up = toast_now;
    left_shown = left;
}

/* Every 2 s: has this or another program changed the database? The lists are read again only then, and
 * once a minute for the clock and for what falls due. The day's backup: at the start, and at midnight. */
static void records_tick(int64_t now) {
    static int64_t looked, minute_seen;
    static uint64_t seen;
    static fd_utc_t backed_up;
    char err[1200], msg[200];
    if (now - looked <= 2000) return;
    looked = now;
    const uint64_t stamp = fd_store_stamp(g_app.store);
    const int64_t minute = (int64_t)time(NULL) / 60;
    if (stamp != seen || minute != minute_seen || g_data.read_failed) {
        tui_refresh(&g_app);
        seen = stamp;
        minute_seen = minute;
    }
    const fd_utc_t today = fd_local_day(g_data.now_utc, 0);
    if (today == backed_up) return;
    backed_up = today;
    if (fd_store_daily_backup(g_app.store, false, err, sizeof(err)) != FD_OK) {
        snprintf(msg, sizeof(msg), T("NO BACKUP TODAY: %.100s"), err);
        toast(&g_app, msg);
    }
    copy_start(false);
}

/* Until somebody leaves. poll() wakes at every key, signal and word of the model, so a key is on the
 * screen as soon as the frame is drawn; with nothing going on it wakes twice a second and draws nothing. */
static void live(int in) {
    const bool drain = g_raw_active && !g_thread_started; /* then look for keys at every turn */
    int64_t cost = 0, sized = 0, moved = 0;
    while (g_app.running) {
        enum { KEYS, SIGNAL, WAKE, VOICE, SOURCES };
        struct pollfd from[SOURCES] = { { in, POLLIN, 0 }, { g_app.sig_pipe_rd, POLLIN, 0 }, /* -1 = left out */
                                        { g_wake[0], POLLIN, 0 }, { g_voice.from, POLLIN, 0 } };
        if (g_app.dirty) paint(&g_app);
        const int pace = companion_pace(cost);
        const bool busy = g_chat_busy || g_voice.state || g_data.diag_running || g_mood_until ||
                          fd_now_ms() < g_app.toast_expires_ms;
        const int rc = poll(from, SOURCES, pace ? pace : busy ? 250 : 500);
        if (rc < 0 && errno != EINTR) break;
        if (rc <= 0) for (int i = 0; i < SOURCES; i++) from[i].revents = 0;
        if (from[WAKE].revents) {
            char junk[64];
            while (read(g_wake[0], junk, sizeof(junk)) > 0) {}
            g_app.dirty = true;
        }

        const int64_t now = fd_now_ms();
        if (g_app.active_modal != MODAL_LOCK_SCREEN && now - g_app.last_input_ms >= g_data.lock_ms) lock_screen(&g_app);
        if (now - sized > 500) { /* some consoles do not tell */
            sized = now;
            tui_apply_size(&g_app);
        }
        tui_poll_engine(&g_app);
        tui_poll_chat(&g_app);
        net_tick(&g_app);
        vault_tick(&g_app);
        copy_tick(&g_app);
        backup_tick(&g_app);
        pack_tick(&g_app);
        send_tick(&g_app);
        must_tick(&g_app);
        llm_tick(&g_app);
        auto_tick(&g_app);
        voice_pump(&g_app);
        if (g_voice.state) g_app.dirty = true; /* its clock */
        if (pace && g_ascii) {
            if (moved == 0) moved = now;
            if (now - moved >= pace) {
                fd_ascii_tick(g_ascii, (float)(now - moved) / 1000.0f);
                moved = now;
                paint(&g_app);
                cost = fd_now_ms() - now;
            }
        } else if (g_chat_busy && g_app.active_view == VIEW_CHAT) g_app.dirty = true; /* the seconds count on */
        clocks_tick(now);
        records_tick(now);

        if (from[KEYS].revents || drain) {
            const int64_t t0 = g_lat.enabled ? monotonic_ns() : 0;
            const ssize_t got = tui_consume_input(&g_app, in);
            if (g_lat.enabled && got > 0) {
                if (g_app.dirty) paint(&g_app);
                lat_record(&g_lat, monotonic_ns() - t0);
            }
            if (got <= 0 && from[KEYS].revents & (POLLHUP | POLLERR)) g_app.running = false; /* the keyboard is gone */
        }
        if (from[SIGNAL].revents & POLLIN) tui_handle_signal_pipe(&g_app);
    }
}

/* The threads and programs that we started end before what they use does. */
static void all_stop(void) {
    g_preload = false;
    if (g_auto.t.auto_id) fd_auto_end(g_data.store, g_auto.t.auto_id, "stopped", "");
    voice_gone(false);
    fd_llm_changed = NULL;
    fd_llm_stop();
    atomic_store(&g_chat_stop, true);
    atomic_store(&g_quit, true);
    if (g_share.to >= 0) close(g_share.to); /* it ends by itself */
    for (int i = 0; i < 300 && ((g_chat_busy && !atomic_load(&g_chat_done)) || atomic_load(&g_warming)); i++)
        usleep(10000); /* three seconds at most */
    term_exit_raw();
    if (atomic_load(&g_pack.state) != 1 || g_pack.in) return;
    printf("%s\n", T("A moment: the packed copy is being finished"));
    fflush(stdout);
    while (atomic_load(&g_pack.state) == 1) usleep(50000);
}

/* ponytail: the program ends after an import instead of opening the new clinic in place, where a dozen
 * things still point to the old one. A restart by itself would need the keyboard thread gone. */
static int import_now(const char *db, const char *who, int in) {
    char err[1200], say[1200];
    FdStore *store;
    const bool ok = fd_store_import(db, g_import, err, sizeof(err)) == FD_OK;
    if (ok && (store = fd_store_sqlite_open(db)) != NULL) {
        (void)fd_audit_append(store, "DESK", "IMPORTED", who);
        fd_store_close(store);
    }
    if (ok) printf("\n%s\n%s\n", T("The copy is the clinic now. Start FrontDesk again."), T(NOT_TAKEN));
    else printf(T("\nNot brought in, the clinic is as it was: %s\n"), fd_say(err, say, sizeof(say)));
    printf("%s\n", T("Enter closes this."));
    fflush(stdout);
    (void)poll(&(struct pollfd){ in, POLLIN, 0 }, 1, 60000); /* else the window would be gone before anybody has read it */
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    Args a;
    win_enable_vt();
    for (int i = 1; i < argc; i++) if (strcmp(argv[i], "--host") == 0) return host_instead(argv + i);
    if (!args_read(argc, argv, &a)) return usage();
    const char *colors = getenv("FD_COLORS"), *term = getenv("TERM_PROGRAM");
    g_colors_256 = colors ? atoi(colors) == 256 : term && strcmp(term, "Apple_Terminal") == 0;
    g_lat.enabled = getenv("FD_TUI_LATENCY") != NULL; /* how fast each key was, on stderr at the end */
    if (a.diag) return run_diag_headless(a.diag);
    if (a.restore) return restore_copy(&a);

    if (!a.backup && strcmp(a.db, ":memory:") != 0) fd_files_tidy_at(a.db); /* if the last time ended without its end */
    FdStore *store = fd_store_sqlite_open(a.db);
    if (!store) {
        fprintf(stderr, "[ERR] cannot open store %s\n", a.db);
        return 1;
    }
    if (strcmp(a.db, ":memory:") != 0) fd_offline_at(a.db);
    g_seal = fd_vault_on(); /* what was put there meanwhile, or not finished last time */
    g_net_off = fd_offline();
    if (a.backup) {
        const int rc = backup_copy(&a, store);
        fd_store_close(store);
        return rc;
    }

    g_app = (TuiApp){ .store = store, .running = true, .selected_appt_id = -1, .last_input_ms = fd_now_ms(),
                      .staff = fd_staff_count(store) };
    memset(&g_data, 0, sizeof(g_data));
    g_data.store = store;
    g_data.lock_ms = lock_setting();
    const bool lang_known = lang_load(store);
    look_load(store);
    signals_catch();
    if (!screen_open(&a)) return 1;
    if (a.bench) return run_bench(a.iters);

    tui_refresh(&g_app);
    signal(SIGPIPE, SIG_IGN); /* a dead curl child is an error, not our exit */
    FdAgentCfg cfg;
    fd_agent_cfg_load(store, NULL, &cfg);
    fd_agent_init(&g_agent, store, &cfg);
    if (a.view >= 1 && a.view <= VIEW_COUNT) tui_set_view(&g_app, (TuiView)(a.view - 1));
    if (a.smoke) {
        if (g_app.staff != 0) lock_screen(&g_app);
        const bool ok = paint(&g_app);
        fd_ascii_free(g_ascii);
        fd_agent_free(&g_agent);
        renderer_free(&g_app.renderer);
        fd_store_close(store);
        return ok ? 0 : 1;
    }
    if (lang_known) first_steps(&g_app);
    else { /* the very first question */
        g_first = true;
        lang_menu(&g_app);
    }

    keyboard_open();
    if (fd_pipe(g_wake)) for (int i = 0; i < 2; i++) (void)fcntl(g_wake[i], F_SETFL, O_NONBLOCK);
    fd_llm_changed = live_wake;
    g_preload = true;
    if (g_agent.cfg.share) share_start();
    if (g_app.active_view == VIEW_CHAT) llm_preload();
    const int in = g_thread_started ? g_in_pipe[0] : STDIN_FILENO;
    live(in);

    if (g_lat.enabled) {
        lat_report(stderr, "live input->frame", &g_lat);
        mem_report(stderr);
    }
    all_stop();
    if (!g_chat_busy || atomic_load(&g_chat_done)) fd_agent_free(&g_agent);
    chat_clear();
    fd_ascii_free(g_ascii);
    g_ascii = NULL;
    fd_clinical_engine_free(g_eng);
    fd_clinical_know_close(g_know);
    free(g_lat.s);
    renderer_free(&g_app.renderer);
    fd_files_tidy(store);
    char who[8];
    snprintf(who, sizeof(who), "%.7s", store->user);
    fd_store_close(store);
    return g_import ? import_now(a.db, who, in) : 0;
}
