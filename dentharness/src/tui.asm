; tui.asm - dentasm's interactive terminal UI: dentasm -i [image], or dentasm alone on a terminal.
; Agentic-CLI style: the conversation is printed inline and stays in the terminal's own scrollback (select, copy
; and scroll it natively); only the live region at the bottom is redrawn: a spinner while an FSM stage runs, the
; rounded input box (multi-line, emacs keys, history, ctrl+r search, bracketed paste) and below it the slash-
; command / file-path completion menu, the shortcuts panel or the footer. Shift+tab or /roi turns the live region
; into an ROI browser (half-block truecolor preview with the selected outline, the ROI's findings with bars).
; Answers come from chat.asm (dictionary + this image's results; nothing is generated).
; Frame: the cursor rests at the top-left of the live region, so a redraw is CR, erase-down, the transcript
; entries not printed yet, the live rows (never wider than the terminal, autowrap off), then cursor-up back to
; their top. A resize that reflows the live rows is erased by the next frame.
; ponytail: no resize events or timers - the size is re-read and the spinner steps at every frame.

%define KEY_UP          0x101
%define KEY_DOWN        0x102
%define KEY_LEFT        0x103
%define KEY_RIGHT       0x104
%define KEY_HOME        0x105
%define KEY_END         0x106
%define KEY_DEL         0x107
%define KEY_PGUP        0x108
%define KEY_PGDN        0x109
%define KEY_WLEFT       0x10A           ; ctrl/alt + left, alt+b
%define KEY_WRIGHT      0x10B           ; ctrl/alt + right, alt+f
%define KEY_STAB        0x10C           ; shift+tab
%define KEY_NL          0x10D           ; newline in the input: alt+enter, ctrl+j, a pasted line break
%define KEY_WDEL        0x10E           ; alt+d
%define KEY_WBS         0x10F           ; alt+backspace
%define KEY_ENTER       13
%define KEY_ESC         27
%define KEY_TAB         9
%define KEY_BS          127
%define MODE_PROMPT     0
%define MODE_ROI        1
%define MODE_SEARCH     2
%define KBUF            256
%define LINE_MAX        2048            ; input bytes (also a chat question / transcript entry)
%define TR_SIZE         65536           ; transcript store (the oldest entries go)
%define HIST_SIZE       16384           ; input history, NUL-separated, oldest first
%define MENU_MAX        64              ; completion candidates kept
%define MENU_ROWS       8               ; shown at once
%define NAME_MAX        96              ; one file name in the path menu
%define INPUT_ROWS      8               ; input box rows shown at most
%define SQ_MAX          60              ; history search query
%define RGB_ROI         0xFFB000        ; ROI outline (amber)
%define RGB_SEL         0x00E5FF        ; selected ROI outline (cyan)
%define CF_ARG          1               ; needs an argument: Enter in the menu completes instead of running
%define CF_PATH         2               ; the first argument is a file path (completion menu)
%define CF_CHOICE       4               ; the first argument is picked from menu_models (/model)
%define CF_DECIDE       8               ; the first argument is a decision table (/decide)
%define CMD_STRIDE      96
%defstr S_MODC          MODALITY_MIN_CONF
%defstr S_PTH           PATH_THRESH
%defstr S_CLIP          CLAHE_CLIP
%ifdef WIN64
  %define PATH_SEP      '\'
%else
  %define PATH_SEP      '/'
%endif

%macro CMD 5                            ; 96-byte row: name, argument hint, description, handler, flags
  %%n: db %1
  times 12 - ($ - %%n) db 0
  %%a: db %2
  times 20 - ($ - %%a) db 0
  %%d: db %3
  times 56 - ($ - %%d) db 0
  dd %4 - cmd_base
  dd %5
%endmacro
%macro KIND 4                           ; transcript entry style: kind, flags (1 blank line before,
  db %1, %2                             ; 2 highlight codes and probabilities), prefix, text colour
  dw %3 - kstr, %4 - kstr
%endmacro

SEC_RODATA
%ifdef WIN64
s_gcm:          db "GetConsoleMode", 0
s_scm:          db "SetConsoleMode", 0
s_gcsbi:        db "GetConsoleScreenBufferInfo", 0
s_gocp:         db "GetConsoleOutputCP", 0
s_socp:         db "SetConsoleOutputCP", 0
s_ffirst:       db "FindFirstFileA", 0
s_fnext:        db "FindNextFileA", 0
s_fclose:       db "FindClose", 0
s_gcwd:         db "GetCurrentDirectoryA", 0
%endif
vt_enter:       db 27, "[?25l", 27, "[?7l", 27, "[?2004h", 0     ; hidden cursor, no autowrap, bracketed paste
vt_leave:       db 13, 27, "[J", 27, "[0m", 27, "[?2004l", 27, "[?7h", 27, "[?25h", 0
vt_sync:        db 27, "[?2026h", 0
vt_unsync:      db 27, "[0m", 27, "[?2026l", 0
vt_erase:       db 13, 27, "[J", 0
vt_cls:         db 27, "[H", 27, "[2J", 0
vt_cls_all:     db 27, "[H", 27, "[2J", 27, "[3J", 0
vt_nl:          db 27, "[0m", 13, 10, 0
sgr_reset:      db 27, "[0m", 0
sgr_bold:       db 27, "[0;1m", 0
sgr_dim:        db 27, "[0;38;2;138;143;152m", 0
sgr_acc:        db 27, "[0;38;2;79;209;197m", 0
sgr_accb:       db 27, "[0;1;38;2;79;209;197m", 0
sgr_good:       db 27, "[0;38;2;126;198;153m", 0
sgr_warn:       db 27, "[0;38;2;229;192;123m", 0
sgr_bad:        db 27, "[0;38;2;224;108;117m", 0
sgr_inv:        db 27, "[7m", 0
sgr_noinv:      db 27, "[27m", 0
s_fg:           db "38;2;", 0
s_bg:           db ";48;2;", 0
s_lblfg:        db 27, "[38;2;0;0;0", 0
u_space:        db " ", 0
u_hline:        db "─", 0
u_vline:        db "│", 0
u_tl:           db "╭", 0
u_tr:           db "╮", 0
u_bl:           db "╰", 0
u_br:           db "╯", 0
u_half:         db "▀", 0
u_full:         db "█", 0
u_light:        db "░", 0
u_times:        db "×", 0
u_dot:          db " · ", 0
u_ell:          db "…", 0
u_ptr:          db "❯ ", 0
u_star:         db "✻", 0
align 4
spin:           db "·", 0, 0                ; 4-byte frames
                db "✢", 0, "✳", 0, "✶", 0, "✻", 0, "✽", 0
hexd:           db "0123456789abcdef"

kstr:                                   ; transcript prefixes and text colours (offsets from here)
k_user:         db 27, "[0;38;2;138;143;152m> ", 0
k_ind2:         db "  ", 0
k_bul:          db 27, "[0;97m", "● ", 0
k_tool:         db 27, "[0;38;2;126;198;153m", "● ", 0
k_res:          db 27, "[0;38;2;138;143;152m", "  ⎿  ", 0
k_ind5:         db "     ", 0
k_warn:         db 27, "[0;38;2;229;192;123m", "  ! ", 0
k_ind4:         db "    ", 0
t_norm:         db 27, "[0m", 0
t_bold:         db 27, "[0;1m", 0
t_dim:          db 27, "[0;38;2;138;143;152m", 0
t_bad:          db 27, "[0;38;2;224;108;117m", 0
t_warn:         db 27, "[0;38;2;229;192;123m", 0
kind_tab:
  KIND 'U', 1, k_user, t_norm           ; the user's input, 'u' its further lines
  KIND 'u', 0, k_ind2, t_norm
  KIND 'A', 3, k_bul,  t_norm           ; an answer, 'a' its further lines
  KIND 'a', 2, k_ind2, t_norm
  KIND 'T', 1, k_tool, t_bold           ; a tool step header (Analyze, Initialize)
  KIND 'R', 2, k_res,  t_norm           ; its result, 'r' further lines
  KIND 'r', 2, k_ind5, t_norm
  KIND 'E', 0, k_res,  t_bad            ; an error
  KIND 'e', 0, k_ind5, t_bad
  KIND 'S', 0, k_res,  t_dim            ; a system note
  KIND 's', 0, k_ind5, t_dim
  KIND 'W', 0, k_warn, t_warn           ; a warning
  KIND 'w', 0, k_ind4, t_warn
  KIND 'H', 0, k_ind2, t_dim            ; a hint
  KIND 'h', 0, k_ind2, t_dim
  db 0

align 16
cmd_tab:
  CMD "/help",    "",             "Commands and keyboard shortcuts",            cmd_help,    0
  CMD "/open",    "<path> [WxH]", "Analyze a radiograph: DICOM or 16-bit raw",  cmd_open,    CF_ARG | CF_PATH
  CMD "/rerun",   "",             "Analyze the current image again",            cmd_rerun,   0
  CMD "/roi",     "[n]",          "Browse the regions: preview and findings",   cmd_roi,     0
  CMD "/summary", "",             "Every region with its findings",             cmd_summary, 0
  CMD "/codes",   "",             "The 32 ICD-10-CM codes the model reports",   cmd_codes,   0
  CMD "/status",  "",             "Engine, weights, thresholds and terminal",   cmd_status,  0
  CMD "/model",   "[name|url|off]", "LLM for the chat: local server or API",     cmd_model,   CF_CHOICE
  CMD "/key",     "<api key>",    "API key for this session (never saved)",     cmd_key,     CF_ARG
  CMD "/decide",  "[table|stop]", "Decision table: pulp perio caries urgent mronj implant", cmd_decide, CF_DECIDE
  CMD "/choose",  "<q | a | b ...>", "DentLM ranks your options (local model)",   cmd_choose,  CF_ARG
  CMD "/bank",    "<query>",      "Search DentBank, the preloaded reference bank", cmd_bank,    CF_ARG
  CMD "/dicom",   "",             "DICOM provenance of the current image",      cmd_dicom,   0
  CMD "/tsv",     "[file]",       "Write the findings as TSV",                  cmd_tsv,     CF_PATH
  CMD "/export",  "[file]",       "Write this conversation to a text file",     cmd_export,  CF_PATH
  CMD "/clear",   "",             "Clear the screen and the conversation",      cmd_clear,   0
  CMD "/quit",    "",             "Exit (also /exit, ctrl+d)",                  cmd_quit,    0
cmd_tab_end:
cmd_alias:      db "/q", 0, "/quit", 0, "/exit", 0, "/quit", 0, "/h", 0, "/help", 0, "/?", 0, "/help", 0
                db "/o", 0, "/open", 0, "/r", 0, "/rerun", 0, 0
keys_tab:                               ; key, what it does (shortcuts panel and /help)
  db "/", 0, "commands", 0,                 "enter", 0, "send", 0,              "ctrl+r", 0, "search history", 0
  db "@", 0, "file paths", 0,               "alt+enter", 0, "newline", 0,       "ctrl+l", 0, "clear screen", 0
  db "tab", 0, "complete", 0,               "↑ ↓", 0, "history", 0,             "ctrl+u/k", 0, "kill to start/end", 0
  db "shift+tab", 0, "ROI browser", 0,      "ctrl+← →", 0, "word jump", 0,      "ctrl+w", 0, "kill word", 0
  db "esc", 0, "clear input", 0,            "ctrl+c ×2", 0, "exit", 0,          "ctrl+y", 0, "yank", 0
  db 0

s_welcome:      db "Welcome to dentasm", 0
s_bn_engine:    db "DentNet-Micro-v1 · hand-written sm_86 PTX · ", 0
s_bn_help:      db "/help for commands · ? for shortcuts", 0
s_bn_cwd:       db "cwd: ", 0
s_tip1:         db "Tips: /open a radiograph (DICOM or 16-bit raw) or paste its path, then ask about a tooth (36),", 0
s_tip2:         db "a finding (caries) or a code (K04.7). Answers quote the dictionary and the image's results only.", 0
%if DNET_UNTRAINED
s_caution:    db "untrained pipeline-test weights: findings are meaningless", 0
%else
s_caution:    db "hints, no diagnosis: 3 of 4 are right about impacted teeth, 1 of 3 about caries", 0
%endif
s_t_init:       db "Initialize GPU engine", 0
s_b_verify:     db "Verifying weights (SHA-256)", 0
s_b_jit:        db "Loading the CUDA driver, JIT-compiling PTX for sm_86", 0
s_r_weights:    db "weights ", 0
s_r_bytes:      db " B · sha256 ", 0
s_r_ok:         db "… ok · ", 0
s_r_engine:     db " · 2 streams · ", S_ARENA, " MiB VRAM arena · PTX JIT ok · staging ", 0
s_pinned_t:     db "pinned · ", 0
s_pageable_t:   db "pageable · ", 0
s_offline:      db "GPU engine offline: the chat still answers from the dictionary; /status shows why", 0
s_t_analyze:    db "Analyze(", 0
s_b_s1:         db "Ingesting, modality gate", 0
s_b_s2:         db "ROI proposals, NMS, CLAHE", 0
s_b_s3:         db "DentNet-Fine on sm_86 tensor cores", 0
s_raw:          db "raw ", 0
s_r_s1:         db "→ 256×256 · ", 0
s_r_p:          db " p=", 0
s_r_s2:         db " ROI (objectness ≥ ", S_OBJ, ", NMS IoU > ", S_IOU, ") · 224×224 CLAHE patches · ", 0
s_r_s3a:        db "DentNet-Fine batch ", 0
s_r_s3b:        db " on sm_86 tensor cores · ", 0
s_gate_e:       db "UNREADABLE_RADIOGRAPH: the gate needs a radiograph class with p ≥ ", S_MODC, 0
s_noroi_r:      db "No ROI above the objectness threshold (p ≥ ", S_OBJ, ")", 0
s_tab_fdi:      db "  FDI ", 0
s_tab_p:        db "  p ", 0
s_tab_n:        db " findings ≥ ", 0
s_tab_top:      db ", top ", 0
s_tab_none:     db "no finding ≥ ", 0
s_tab_high:     db ", highest ", 0
s_hint_roi:     db "shift+tab or /roi browses the regions · /summary lists every finding · ask about a tooth, finding or code", 0
s_e_offline:    db "GPU engine offline (exit 0x", 0
s_e_offline2:   db "): only the dictionary chat works", 0
s_e_noimg:      db "No image yet: /open <path> [WxH]", 0
s_e_nores:      db "No ROI results yet: /open an image first", 0
s_e_open:       db "Usage: /open <path> [WxH] (DICOM, or 16-bit little-endian raw; square raws need no WxH)", 0
s_e_unknown:    db "Unknown command ", 0
s_e_unknown2:   db " · /help lists them", 0
s_e_write:      db "Cannot write ", 0
s_s_wrote:      db "Wrote ", 0
s_s_tsvrows:    db " TSV rows to ", 0
s_s_export:     db "Exported the conversation to ", 0
s_s_notdcm:     db "The current image is a raw input, not DICOM", 0
s_s_cleared:    db "Conversation cleared", 0
s_def_tsv:      db "dentasm_findings.tsv", 0
s_def_export:   db "dentasm_session.txt", 0
s_x_preview:    db "     [radiograph preview]", 0
s_x_banner:     db "dentasm session", 0
s_ph:           db 'Try "caries on 36", "what is K04.7", /open <image> · ? for shortcuts', 0
s_f_keys:       db "? for shortcuts", 0
s_f_armed:      db "Press Ctrl-C again to exit", 0
s_f_ready:      db " DentNet-Micro-v1 · sm_86", 0
u_bullet:       db "●", 0
s_f_offline:    db "○ engine offline (/status)", 0
s_f_roi:        db " ROI · ", 0
s_search:       db "(reverse-i-search)`", 0
s_search_fail:  db "(failed reverse-i-search)`", 0
s_search2:      db "': enter accepts · esc cancels", 0
s_roi_hint:     db "↑↓ select · 1-8 jump · enter prints the details · esc back", 0
s_roi_of:       db "ROI ", 0
s_roi_q:        db "  quadrant ", 0
s_roi_x:        db "x ", 0
s_roi_y:        db "  y ", 0
s_roi_w:        db "  w ", 0
s_roi_h:        db "  h ", 0
s_bye:          db "dentasm · images ", 0
s_bye_img:      db " · questions ", 0
s_bye_q:        db " · ", 0
s_min:          db "m ", 0
s_sec:          db "s", 0
s_help_cmds:    db "Commands", 0
s_help_keys:    db "Keys", 0
s_help_ask:     db "Questions in plain words: help for the syntax, summary for every finding", 0
s_st_eng:       db "engine     ", 0
s_st_ok:        db "ready · DentNet-Micro-v1 · PTX JIT for sm_86 · ", 0
s_st_off:       db "offline, exit 0x", 0
s_st_w:         db "weights    ", 0
s_st_t:         db "timings    verify ", 0
s_st_t2:        db " · driver+JIT ", 0
s_st_t3:        db " · last analysis ", 0
s_st_img:       db "image      ", 0
s_st_none:      db "none", 0
s_st_thr:       db "thresholds modality ≥ ", S_MODC, " · objectness ≥ ", S_OBJ, " · NMS IoU > ", S_IOU
                db " · finding ≥ ", S_PTH, " · CLAHE clip ", S_CLIP, 0
s_st_term:      db "terminal   ", 0
s_st_vt:        db " · VT keys · session ", 0
s_st_pipe:      db " · piped input · session ", 0
s_q_summary:    db "summary", 0
s_roi_n:        db " ROI", 0
align 4
f_10:           dd 10.0

SEC_BSS
g_tui:          resb 1                  ; the TUI owns the terminal (out_flush -> tui_capture)
g_tui_req:      resb 1                  ; -i
g_have:         resb 1                  ; 0 nothing, 1 image decoded (gate refused it), 2 ROI results
g_eng:          resb 1                  ; the GPU engine is ready (S0 passed)
g_isterm:       resb 1                  ; stdin is a console / tty
g_paste:        resb 1                  ; inside a bracketed paste
g_mode:         resb 1                  ; MODE_*
g_panel:        resb 1                  ; shortcuts panel shown
g_armed:        resb 1                  ; ctrl+c pressed once on an empty input
g_quit:         resb 1
g_menu:         resb 1                  ; 0 none, 1 commands, 2 paths
g_nomenu:       resb 1                  ; esc closed the menu until the next edit
g_clr:          resb 1                  ; 1 clear the screen, 2 + the scrollback, at the next frame
g_final:        resb 1                  ; last frame: no live region
g_tmp1:         resb 1
alignb 8
g_eng_err:      resd 1                  ; S0 exit status while the engine is offline
g_tcols:        resd 1
g_trows:        resd 1
g_lim:          resd 1                  ; columns a line may use
g_col:          resd 1                  ; column of the line being written
g_lh:           resd 1                  ; live rows written this frame
g_spin:         resd 1
g_sel:          resd 1                  ; ROI browser selection
g_hl:           resd 1                  ; highlighted ROI outline (-1 none)
g_pw:           resd 1                  ; preview pixels (1 per cell across, 2 per cell down)
g_ph:           resd 1
g_prow:         resd 1
g_lastfg:       resd 1
g_lastbg:       resd 1
g_pmin:         resd 1
g_prange:       resd 1
g_thr:          resd 1                  ; PATH_THRESH x 1000
g_llen:         resd 1                  ; input bytes
g_cur:          resd 1                  ; input cursor
g_kpos:         resd 1
g_klen:         resd 1
g_kesc:         resd 1
g_killn:        resd 1
g_trlen:        resd 1
g_trshown:      resd 1                  ; transcript bytes already printed
g_histn:        resd 1
g_hpos:         resd 1                  ; history entry shown, -1 = the draft
g_draftn:       resd 1
g_mn:           resd 1                  ; menu candidates
g_msel:         resd 1
g_mword:        resd 1                  ; path menu: where the typed path starts
g_mdirn:        resd 1                  ;   its directory part (kept by a completion)
g_mpren:        resd 1                  ;   the name prefix being completed
g_sqn:          resd 1                  ; history search query length
g_shit:         resd 1                  ; matched history entry, -1 none
g_nimg:         resd 1
g_nask:         resd 1
g_inlen:        resd 1                  ; what lv_input shows: length, cursor
g_incur:        resd 1
g_inptr:        resq 1
g_mpre:         resq 1                  ; name prefix pointer
g_flash:        resq 1                  ; footer message until the next key
g_busy:         resq 1                  ; spinner label while a stage runs, 0 idle
g_t0:           resq 1                  ; session start
g_us_ver:       resq 1
g_us_jit:       resq 1
g_us_run:       resq 1
g_pbox:         resd MAX_ROI * 4        ; ROI outlines in preview pixels: x1 y1 x2 y2
g_order:        resd 32                 ; the selected ROI's findings, most probable first
g_mitem:        resd MENU_MAX
g_msg:          resb 256
g_cwd:          resb 512
g_dirpat:       resb 512
g_rbuf:         resb 512
g_sq:           resb SQ_MAX + 4
g_kbuf:         resb KBUF
g_line:         resb LINE_MAX + 16
g_sub:          resb LINE_MAX + 16
g_kill:         resb LINE_MAX
g_draft:        resb LINE_MAX
g_pathbuf:      resb LINE_MAX + 16
g_mnames:       resb MENU_MAX * NAME_MAX
alignb 8
g_dirent:       resb 4096               ; WIN32_FIND_DATAA / linux_dirent64 records
g_hbuf:         resb HIST_SIZE
g_tr:           resb TR_SIZE
%ifdef WIN64
g_k_gcm:        resq 1
g_k_scm:        resq 1
g_k_gcsbi:      resq 1
g_k_socp:       resq 1
g_k_ffirst:     resq 1
g_k_fnext:      resq 1
g_k_fclose:     resq 1
g_mode_in:      resq 1
g_mode_out:     resq 1
g_cp_saved:     resq 1
g_csbi:         resb 24
g_con_in:       resb 1
g_con_out:      resb 1
%else
g_tio_old:      resb 64                 ; kernel struct termios
g_tio_new:      resb 64
g_ws:           resb 8                  ; struct winsize
g_tty:          resb 1
%endif

section .text
; ---------------------------------------------------------------- terminal

; tui_enter: UTF-8 output, raw keys (console VT input / termios), hidden cursor, no autowrap, bracketed paste;
; best effort when stdin or stdout is not a terminal (pipes still work)
tui_enter:
    push rbx
%ifdef WIN64
    lea rdi, [rel s_gcm]
    call os_k32sym
    mov [rel g_k_gcm], rax
    lea rdi, [rel s_scm]
    call os_k32sym
    mov [rel g_k_scm], rax
    lea rdi, [rel s_gcsbi]
    call os_k32sym
    mov [rel g_k_gcsbi], rax
    lea rdi, [rel s_socp]
    call os_k32sym
    mov [rel g_k_socp], rax
    lea rdi, [rel s_ffirst]
    call os_k32sym
    mov [rel g_k_ffirst], rax
    lea rdi, [rel s_fnext]
    call os_k32sym
    mov [rel g_k_fnext], rax
    lea rdi, [rel s_fclose]
    call os_k32sym
    mov [rel g_k_fclose], rax
    lea rdi, [rel s_gcwd]
    call os_k32sym
    test rax, rax
    jz .cp
    CALL_ABI rax, 511, g_cwd            ; GetCurrentDirectoryA(size, buffer)
.cp:
    lea rdi, [rel s_gocp]
    call os_k32sym
    test rax, rax
    jz .modes
    CALL_ABI rax
    mov [rel g_cp_saved], eax
    cmp qword [rel g_k_socp], 0
    je .modes
    CALL_ABI [rel g_k_socp], 65001
.modes:
    cmp qword [rel g_k_gcm], 0
    je .done
    cmp qword [rel g_k_scm], 0
    je .done
    mov rbx, [rel g_hstd]
    CALL_ABI [rel g_k_gcm], rbx, g_mode_in
    test eax, eax
    jz .output
    mov byte [rel g_con_in], 1
    mov byte [rel g_isterm], 1
    CALL_ABI [rel g_k_scm], rbx, 0x200  ; VT input only: no line editing, echo or ctrl+c processing
    test eax, eax
    jnz .output
    CALL_ABI [rel g_k_scm], rbx, 0      ; pre-VT console: raw keys, no arrows
.output:
    mov rbx, [rel g_hstd + 8]
    CALL_ABI [rel g_k_gcm], rbx, g_mode_out
    test eax, eax
    jz .done
    mov byte [rel g_con_out], 1
    mov r10d, [rel g_mode_out]
    or r10d, 5                          ; PROCESSED_OUTPUT | VIRTUAL_TERMINAL_PROCESSING
    CALL_ABI [rel g_k_scm], rbx, r10
.done:
%else
    SYS 79, g_cwd, 511                  ; getcwd
    SYS 16, 0, 0x5401, g_tio_old        ; ioctl(stdin, TCGETS)
    test rax, rax
    jnz .done
    lea rsi, [rel g_tio_old]
    lea rdi, [rel g_tio_new]
    mov ecx, 64
    rep movsb
    and dword [rel g_tio_new], ~0x532   ; iflag: BRKINT INPCK ISTRIP ICRNL IXON
    and dword [rel g_tio_new + 12], ~0x800B ; lflag: ISIG ICANON ECHO IEXTEN
    mov byte [rel g_tio_new + 22], 0    ; VTIME
    mov byte [rel g_tio_new + 23], 1    ; VMIN
    SYS 16, 0, 0x5402, g_tio_new        ; TCSETS
    mov byte [rel g_tty], 1
    mov byte [rel g_isterm], 1
.done:
%endif
    mov byte [rel g_tui], 1
    mov qword [rel g_opos], 0
    lea rdi, [rel vt_enter]
    call out_str
    call tui_present
    pop rbx
    ret

; tui_leave: erase the live region; restore the cursor, autowrap, paste mode, console modes / termios, code page
tui_leave:
    push rbx
    cmp byte [rel g_tui], 0
    je .ret
    mov qword [rel g_opos], 0
    lea rdi, [rel vt_leave]
    call out_str
    call tui_present
    mov byte [rel g_tui], 0
%ifdef WIN64
    cmp byte [rel g_con_in], 0
    je .out
    mov rbx, [rel g_hstd]
    mov r10, [rel g_mode_in]
    CALL_ABI [rel g_k_scm], rbx, r10
.out:
    cmp byte [rel g_con_out], 0
    je .cp
    mov rbx, [rel g_hstd + 8]
    mov r10, [rel g_mode_out]
    CALL_ABI [rel g_k_scm], rbx, r10
.cp:
    mov r10, [rel g_cp_saved]
    test r10, r10
    jz .ret
    cmp qword [rel g_k_socp], 0
    je .ret
    CALL_ABI [rel g_k_socp], r10
%else
    cmp byte [rel g_tty], 0
    je .ret
    SYS 16, 0, 0x5402, g_tio_old
%endif
.ret:
    pop rbx
    ret

; tui_is_term -> eax = 1 when stdin and stdout are both a console / tty (dentasm alone starts the TUI)
tui_is_term:
    push rbx
    push r12
    sub rsp, 8
    xor r12d, r12d
%ifdef WIN64
    lea rdi, [rel s_gcm]
    call os_k32sym
    test rax, rax
    jz .ret
    mov rbx, rax
    mov r10, [rel g_hstd]
    CALL_ABI rbx, r10, g_mode_in
    test eax, eax
    jz .ret
    mov r10, [rel g_hstd + 8]
    CALL_ABI rbx, r10, g_mode_in
    test eax, eax
    jz .ret
%else
    SYS 16, 0, 0x5401, g_tio_new        ; TCGETS on stdin, then stdout
    test rax, rax
    jnz .ret
    SYS 16, 1, 0x5401, g_tio_new
    test rax, rax
    jnz .ret
%endif
    inc r12d
.ret:
    mov eax, r12d
    add rsp, 8
    pop r12
    pop rbx
    ret

; tui_present: write the buffered frame straight to the terminal
tui_present:
    sub rsp, 8
    mov edi, 1
    lea rsi, [rel g_obuf]
    mov rdx, [rel g_opos]
    call os_write
    mov qword [rel g_opos], 0
    add rsp, 8
    ret

; tui_capture: out_flush while the TUI is active - the buffered text becomes a transcript entry ('E' for
; "ERR: ...", 'W' for "WARNING ...", else 'S') and g_msg, which os_exit prints after leaving
tui_capture:
    lea rsi, [rel g_obuf]
    mov rcx, [rel g_opos]
    lea rdi, [rel g_msg]
    cmp rcx, 2
    jb .clip
    cmp word [rsi], 0x2023              ; drop a leading "# "
    jne .clip
    add rsi, 2
    sub rcx, 2
.clip:
    cmp rcx, 255
    jbe .copy
    mov ecx, 255
.copy:
    xor edx, edx
.c:
    cmp rdx, rcx
    jae .trim
    mov al, [rsi + rdx]
    cmp al, 32
    jae .put
    mov al, ' '
.put:
    mov [rdi + rdx], al
    inc rdx
    jmp .c
.trim:
    test rdx, rdx
    jz .end
    cmp byte [rdi + rdx - 1], ' '
    jne .end
    dec rdx
    jmp .trim
.end:
    mov byte [rdi + rdx], 0
    mov qword [rel g_opos], 0
    test edx, edx
    jz .ret
    sub rsp, 8
    mov edi, 'S'
    cmp dword [rel g_msg], 'ERR:'
    jne .warn
    mov edi, 'E'
.warn:
    cmp dword [rel g_msg], 'WARN'
    jne .add
    mov edi, 'W'
.add:
    lea rsi, [rel g_msg]
    call tr_add
    add rsp, 8
.ret:
    ret

; tui_size: g_tcols x g_trows of the visible window (120x40 when unknown, e.g. pipes); g_lim = columns a line
; may use (one less: the last column is never written)
tui_size:
    push rbx
    mov dword [rel g_tcols], 120
    mov dword [rel g_trows], 40
%ifdef WIN64
    cmp qword [rel g_k_gcsbi], 0
    je .clamp
    mov rbx, [rel g_hstd + 8]
    CALL_ABI [rel g_k_gcsbi], rbx, g_csbi
    test eax, eax
    jz .clamp
    movsx eax, word [rel g_csbi + 14]   ; srWindow.Right - Left + 1
    movsx ecx, word [rel g_csbi + 10]
    sub eax, ecx
    inc eax
    mov [rel g_tcols], eax
    movsx eax, word [rel g_csbi + 16]   ; srWindow.Bottom - Top + 1
    movsx ecx, word [rel g_csbi + 12]
    sub eax, ecx
    inc eax
    mov [rel g_trows], eax
%else
    SYS 16, 1, 0x5413, g_ws             ; ioctl(stdout, TIOCGWINSZ)
    test rax, rax
    jnz .clamp
    movzx eax, word [rel g_ws]
    movzx ecx, word [rel g_ws + 2]
    test eax, eax
    jz .clamp
    test ecx, ecx
    jz .clamp
    mov [rel g_trows], eax
    mov [rel g_tcols], ecx
%endif
.clamp:
    mov eax, [rel g_tcols]
    mov ecx, 400
    cmp eax, ecx
    cmovg eax, ecx
    mov ecx, 24
    cmp eax, ecx
    cmovl eax, ecx
    mov [rel g_tcols], eax
    dec eax
    mov [rel g_lim], eax
    mov eax, [rel g_trows]
    mov ecx, 200
    cmp eax, ecx
    cmovg eax, ecx
    mov ecx, 8
    cmp eax, ecx
    cmovl eax, ecx
    mov [rel g_trows], eax
    pop rbx
    ret

; tui_key -> eax = key: printable ASCII, a control byte (1..31), KEY_*; 0 = nothing (an unknown or cut
; sequence, a byte outside ASCII), -1 = end of input. Inside a bracketed paste every byte is text.
tui_key:
    sub rsp, 8
    mov eax, [rel g_kpos]
    cmp eax, [rel g_klen]
    jb .have
    lea rdi, [rel g_kbuf]
    mov esi, KBUF
    call os_read
    test eax, eax
    jz .eof
    mov [rel g_klen], eax
    mov dword [rel g_kpos], 0
.have:
    lea rdx, [rel g_kbuf]
    mov ecx, [rel g_kpos]
    mov [rel g_kesc], ecx               ; where a sequence would start (key_refill keeps it)
    movzx eax, byte [rdx + rcx]
    inc ecx
    mov [rel g_kpos], ecx
    cmp byte [rel g_paste], 0
    jne .paste
    cmp eax, 27
    je .esc
    cmp eax, 8
    je .bs
    cmp eax, 10
    je .lf
    cmp eax, 127
    jb .ret                             ; ASCII and control bytes as they are (13 = KEY_ENTER, 9 = KEY_TAB)
    je .bs
    xor eax, eax                        ; UTF-8 bytes are not typed: questions and paths are ASCII
    jmp .ret
.bs:
    mov eax, KEY_BS
    jmp .ret
.lf:
    mov eax, KEY_NL                     ; ctrl+j on a terminal; a pipe's line feed ends a line
    cmp byte [rel g_isterm], 0
    jne .ret
    mov eax, KEY_ENTER
    jmp .ret
.esc:
    cmp ecx, [rel g_klen]
    jae .lone_more
    movzx r9d, byte [rdx + rcx]
    cmp r9d, '['
    je .csi
    cmp r9d, 'O'
    je .ss3
    cmp r9d, 27
    je .lone
    inc ecx                             ; alt + key
    mov [rel g_kpos], ecx
    mov eax, KEY_NL
    cmp r9d, 13
    je .ret
    cmp r9d, 10
    je .ret
    mov eax, KEY_WBS
    cmp r9d, 127
    je .ret
    cmp r9d, 8
    je .ret
    mov eax, KEY_WLEFT
    cmp r9d, 'b'
    je .ret
    mov eax, KEY_WRIGHT
    cmp r9d, 'f'
    je .ret
    mov eax, KEY_WDEL
    cmp r9d, 'd'
    je .ret
    xor eax, eax
    jmp .ret
.lone:
    mov eax, KEY_ESC
    jmp .ret
.ss3:
    add ecx, 2                          ; ESC O x
    cmp ecx, [rel g_klen]
    ja .cut_more
    mov [rel g_kpos], ecx
    movzx eax, byte [rdx + rcx - 1]
    xor r10d, r10d
    xor r11d, r11d
    jmp .final
.csi:
    inc ecx
    xor r10d, r10d                      ; first number
    xor r11d, r11d                      ; second (xterm modifier: 1 + shift 1, alt 2, ctrl 4)
    xor r8d, r8d                        ; separators seen
.param:
    cmp ecx, [rel g_klen]
    jae .cut_more
    movzx eax, byte [rdx + rcx]
    inc ecx
    cmp eax, 0x40
    jae .csi_end
    lea r9d, [rax - '0']
    cmp r9d, 9
    ja .sep
    test r8d, r8d
    jnz .p2
    imul r10d, r10d, 10
    add r10d, r9d
    jmp .param
.p2:
    cmp r8d, 1
    jne .param
    imul r11d, r11d, 10
    add r11d, r9d
    jmp .param
.sep:
    cmp eax, ';'
    jne .param
    inc r8d
    jmp .param
.csi_end:
    mov [rel g_kpos], ecx
.final:
    xor r9d, r9d                        ; r9d: alt or ctrl held
    test r11d, r11d
    jz .key
    lea r9d, [r11 - 1]
    and r9d, 6
.key:
    cmp eax, 'A'
    je .up
    cmp eax, 'B'
    je .down
    cmp eax, 'C'
    je .right
    cmp eax, 'D'
    je .left
    cmp eax, 'H'
    je .home
    cmp eax, 'F'
    je .end
    cmp eax, 'Z'
    je .stab
    cmp eax, '~'
    jne .none
    cmp r10d, 200
    je .paste_on
    cmp r10d, 3
    je .del
    cmp r10d, 5
    je .pgup
    cmp r10d, 6
    je .pgdn
    cmp r10d, 1
    je .home
    cmp r10d, 7
    je .home
    cmp r10d, 4
    je .end
    cmp r10d, 8
    je .end
.none:
    xor eax, eax
    jmp .ret
.up:
    mov eax, KEY_UP
    jmp .ret
.down:
    mov eax, KEY_DOWN
    jmp .ret
.right:
    mov eax, KEY_RIGHT
    test r9d, r9d
    jz .ret
    mov eax, KEY_WRIGHT
    jmp .ret
.left:
    mov eax, KEY_LEFT
    test r9d, r9d
    jz .ret
    mov eax, KEY_WLEFT
    jmp .ret
.home:
    mov eax, KEY_HOME
    jmp .ret
.end:
    mov eax, KEY_END
    jmp .ret
.stab:
    mov eax, KEY_STAB
    jmp .ret
.del:
    mov eax, KEY_DEL
    jmp .ret
.pgup:
    mov eax, KEY_PGUP
    jmp .ret
.pgdn:
    mov eax, KEY_PGDN
    jmp .ret
.paste_on:
    mov byte [rel g_paste], 1
    xor eax, eax
    jmp .ret
.cut:
    mov [rel g_kpos], ecx               ; a sequence cut by the read: swallow what arrived
    xor eax, eax
    jmp .ret
.paste:
    cmp eax, 27
    jne .pbyte
    lea r8d, [rcx + 5]                  ; ESC [201~ ends the paste
    cmp r8d, [rel g_klen]
    ja .paste_more
    cmp dword [rdx + rcx], '[201'
    jne .pnone
    cmp byte [rdx + rcx + 4], '~'
    jne .pnone
    mov [rel g_kpos], r8d
    mov byte [rel g_paste], 0
.pnone:
    xor eax, eax
    jmp .ret
.pbyte:
    cmp eax, 13
    je .pcr
    cmp eax, 10
    je .pnl
    cmp eax, 9
    je .ptab
    cmp eax, 32
    jb .pnone
    cmp eax, 127
    jae .pnone
    jmp .ret
.pcr:
    cmp ecx, [rel g_klen]               ; CR LF is one line break
    jae .pnl
    cmp byte [rdx + rcx], 10
    jne .pnl
    inc ecx
    mov [rel g_kpos], ecx
.pnl:
    mov eax, KEY_NL
    jmp .ret
.ptab:
    mov eax, ' '
    jmp .ret
.lone_more:                             ; ESC ended the read: more may be on its way (a long paste, a pipe)
    call key_refill
    test eax, eax
    jnz .have
    mov eax, KEY_ESC
    jmp .ret
.cut_more:
.paste_more:
    call key_refill
    test eax, eax
    jnz .have
    xor eax, eax
    jmp .ret
.eof:
    mov eax, -1
.ret:
    add rsp, 8
    ret

; key_refill -> eax = 1 when more input followed a sequence cut by the end of g_kbuf (its bytes from g_kesc move
; to the start, then the read appends); a terminal's short read is complete as it stands, so a lone Esc is a key
key_refill:
    push rbx
    xor eax, eax
    cmp byte [rel g_isterm], 0
    je .go
    cmp dword [rel g_klen], KBUF
    jb .ret
.go:
    mov ecx, [rel g_kesc]
    mov ebx, [rel g_klen]
    sub ebx, ecx                        ; bytes kept
    lea rdi, [rel g_kbuf]
    lea rsi, [rdi + rcx]
    mov ecx, ebx
    rep movsb
    lea rdi, [rel g_kbuf]
    add rdi, rbx
    mov esi, KBUF
    sub esi, ebx
    call os_read
    test eax, eax
    jz .none
    add eax, ebx
    mov [rel g_klen], eax
    mov dword [rel g_kpos], 0
    mov eax, 1
    jmp .ret
.none:
    mov [rel g_klen], ebx               ; end of input: what is left is consumed as it is
    mov [rel g_kpos], ebx
    xor eax, eax
.ret:
    pop rbx
    ret

; ---------------------------------------------------------------- line writer
; Screen lines are written through w_*: g_col counts the line's columns (one per UTF-8 code point - every glyph
; used is single-width) and nothing is written at or past g_lim, so a line never wraps. Transcript text is built
; with the plain out_* functions instead (no clipping).

; w_nl: end a static line (colours reset first, so a scrolled-in line is not painted)
w_nl:
    sub rsp, 8
    lea rdi, [rel vt_nl]
    call out_str
    mov dword [rel g_col], 0
    add rsp, 8
    ret

; lv_line: start a live row (a line break before every row but the first); rows past the screen are dropped
lv_line:
    sub rsp, 8
    mov eax, [rel g_lh]
    mov ecx, [rel g_trows]
    dec ecx
    cmp eax, ecx
    jae .full
    test eax, eax
    jz .first
    lea rdi, [rel vt_nl]
    call out_str
.first:
    inc dword [rel g_lh]
    mov dword [rel g_col], 0
    add rsp, 8
    ret
.full:
    mov eax, [rel g_lim]                ; no room: whatever follows on this row is clipped away
    mov [rel g_col], eax
    add rsp, 8
    ret

; w_mem(rdi = bytes, esi = length): as many leading code points as fit
w_mem:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    mov ecx, [rel g_lim]
    sub ecx, [rel g_col]                ; columns left
    xor edx, edx                        ; bytes taken
    xor r8d, r8d                        ; columns taken
.c:
    cmp edx, r12d
    jae .emit
    movzx eax, byte [rbx + rdx]
    and eax, 0xC0
    cmp eax, 0x80
    je .cont                            ; a continuation byte: no column
    cmp r8d, ecx
    jge .emit
    inc r8d
.cont:
    inc edx
    jmp .c
.emit:
    add [rel g_col], r8d
    mov rdi, rbx
    mov esi, edx
    call out_mem
    add rsp, 8
    pop r12
    pop rbx
    ret

; w_str(rdi = NUL-terminated string)
w_str:
    mov rsi, rdi
.l:
    cmp byte [rsi], 0
    je .go
    inc rsi
    jmp .l
.go:
    sub rsi, rdi
    jmp w_mem

; w_ch(edi = ASCII byte)
w_ch:
    mov eax, [rel g_col]
    cmp eax, [rel g_lim]
    jge .ret
    inc eax
    mov [rel g_col], eax
    jmp out_chr
.ret:
    ret

; w_rep(rdi = one-column glyph, esi = count)
w_rep:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, [rel g_lim]
    sub r12d, [rel g_col]
    cmp r12d, esi
    cmovg r12d, esi
.l:
    test r12d, r12d
    jle .done
    mov rdi, rbx
    call out_str
    inc dword [rel g_col]
    dec r12d
    jmp .l
.done:
    add rsp, 8
    pop r12
    pop rbx
    ret

; w_pad(edi = column): blanks up to that column
w_pad:
    mov esi, edi
    sub esi, [rel g_col]
    lea rdi, [rel u_space]
    jmp w_rep

; w_u32(edi = value)
w_u32:
    sub rsp, 24
    mov eax, edi
    lea rsi, [rsp + 16]
    mov ecx, 10
.d:
    xor edx, edx
    div ecx
    add dl, '0'
    dec rsi
    mov [rsi], dl
    test eax, eax
    jnz .d
    mov rdi, rsi
    lea rdx, [rsp + 16]
    sub rdx, rsi
    mov esi, edx
    call w_mem
    add rsp, 24
    ret

; w_f3(xmm0 = value in [0, 10)): "0.123", when 5 columns are left
w_f3:
    mov eax, [rel g_lim]
    sub eax, [rel g_col]
    cmp eax, 5
    jl .ret
    add dword [rel g_col], 5
    jmp out_f3
.ret:
    ret

; vis_width(rdi = NUL-terminated) -> eax = columns (escape sequences take none)
vis_width:
    mov rsi, rdi
.l:
    cmp byte [rsi], 0
    je vis_range
    inc rsi
    jmp .l

; vis_range(rdi = start, rsi = end) -> eax = columns
vis_range:
    xor eax, eax
.c:
    cmp rdi, rsi
    jae .ret
    movzx ecx, byte [rdi]
    inc rdi
    cmp ecx, 27
    je .esc
    and ecx, 0xC0
    cmp ecx, 0x80
    je .c
    inc eax
    jmp .c
.esc:
    cmp rdi, rsi
    jae .ret
    cmp byte [rdi], '['
    jne .c
    inc rdi
.e:
    cmp rdi, rsi
    jae .ret
    movzx ecx, byte [rdi]
    inc rdi
    cmp ecx, 0x40
    jb .e
    jmp .c
.ret:
    ret

; w_right(rdi = function writing text through out_*): that text right-aligned on the current line (dropped
; when it does not fit)
w_right:
    push rbx
    push r12
    push r13
    mov rbx, [rel g_opos]
    call rdi
    mov r12, [rel g_opos]
    mov [rel g_opos], rbx
    mov r13, r12
    sub r13, rbx                        ; bytes
    cmp r13, 512
    ja .ret
    lea rdi, [rel g_obuf]
    lea rsi, [rdi + r12]
    add rdi, rbx
    call vis_range
    mov ecx, [rel g_lim]
    sub ecx, [rel g_col]
    cmp eax, ecx
    jg .ret
    mov r12d, eax                       ; columns
    lea rsi, [rel g_obuf]
    add rsi, rbx
    lea rdi, [rel g_rbuf]
    mov rcx, r13
    rep movsb
    mov edi, [rel g_lim]
    sub edi, r12d
    call w_pad
    lea rdi, [rel g_rbuf]
    mov rsi, r13
    call out_mem
    add [rel g_col], r12d
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; out_hex(rdi = bytes, esi = count): lower-case hex digits
out_hex:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12d, esi
.b:
    test r12d, r12d
    jz .ret
    movzx r13d, byte [rbx]
    mov eax, r13d
    shr eax, 4
    lea rdx, [rel hexd]
    movzx edi, byte [rdx + rax]
    call out_chr
    and r13d, 15
    lea rdx, [rel hexd]
    movzx edi, byte [rdx + r13]
    call out_chr
    inc rbx
    dec r12d
    jmp .b
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; t_pad(rdi = ASCII string, esi = width): exactly `width` columns, truncated or blank padded (unclipped)
t_pad:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    xor ecx, ecx
.len:
    cmp byte [rbx + rcx], 0
    je .got
    inc ecx
    jmp .len
.got:
    test r12d, r12d
    jle .done
    cmp ecx, r12d
    jbe .fits
    mov ecx, r12d
.fits:
    sub r12d, ecx
    mov rdi, rbx
    mov esi, ecx
    call out_mem
.blank:
    test r12d, r12d
    jle .done
    mov edi, ' '
    call out_chr
    dec r12d
    jmp .blank
.done:
    add rsp, 8
    pop r12
    pop rbx
    ret

; t_tail(rdi = ASCII string, esi = width): the string, or "..." + its last width-3 characters (unclipped;
; for a path the file name matters most)
t_tail:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    xor ecx, ecx
.len:
    cmp byte [rbx + rcx], 0
    je .got
    inc ecx
    jmp .len
.got:
    cmp ecx, r12d
    jbe .whole
    sub ecx, r12d
    add ecx, 3
    add rbx, rcx
    mov edi, '.'
    call out_chr
    mov edi, '.'
    call out_chr
    mov edi, '.'
    call out_chr
.whole:
    mov rdi, rbx
    call out_str
    add rsp, 8
    pop r12
    pop rbx
    ret

; t_ms(rdi = microseconds): "12.3ms" (unclipped)
t_ms:
    push rbx
    mov rax, rdi
    xor edx, edx
    mov ecx, 100
    div rcx
    xor edx, edx
    mov ecx, 10
    div rcx
    mov ebx, edx
    mov edi, eax
    call out_u32
    mov edi, '.'
    call out_chr
    lea edi, [rbx + '0']
    call out_chr
    mov edi, 'm'
    call out_chr
    mov edi, 's'
    call out_chr
    pop rbx
    ret

; ---------------------------------------------------------------- radiograph preview

; t_rgb(edi = 0xRRGGBB, rsi = prefix): prefix "R;G;B"
t_rgb:
    push rbx
    mov ebx, edi
    mov rdi, rsi
    call out_str
    mov edi, ebx
    shr edi, 16
    call out_u32
    mov edi, ';'
    call out_chr
    movzx edi, bh
    call out_u32
    mov edi, ';'
    call out_chr
    movzx edi, bl
    call out_u32
    pop rbx
    ret

; t_cell(edi = top colour, esi = bottom colour): one half-block cell (clipped), SGR only on a colour change
t_cell:
    mov eax, [rel g_col]
    cmp eax, [rel g_lim]
    jge .ret
    inc eax
    mov [rel g_col], eax
    push rbx
    push r12
    sub rsp, 8
    mov ebx, edi
    mov r12d, esi
    cmp ebx, [rel g_lastfg]
    jne .sgr
    cmp r12d, [rel g_lastbg]
    je .glyph
.sgr:
    mov edi, 27
    call out_chr
    mov edi, '['
    call out_chr
    mov edi, ebx
    lea rsi, [rel s_fg]
    call t_rgb
    mov edi, r12d
    lea rsi, [rel s_bg]
    call t_rgb
    mov edi, 'm'
    call out_chr
    mov [rel g_lastfg], ebx
    mov [rel g_lastbg], r12d
.glyph:
    lea rdi, [rel u_half]
    call out_str
    add rsp, 8
    pop r12
    pop rbx
.ret:
    ret

; t_pixel(edi = x, esi = y in preview pixels) -> eax = 0xRRGGBB: an ROI outline (g_hl's in cyan) or the
; contrast-stretched radiograph sampled from the 256x256 view at the image's true aspect ratio
t_pixel:
    cmp byte [rel g_have], 2
    jne .gray
    mov r9d, -1
    lea r8, [rel g_pbox]
    xor ecx, ecx
.box:
    cmp ecx, [rel g_nroi]
    jae .boxes
    mov r10d, ecx
    shl r10d, 4
    cmp esi, [r8 + r10 + 4]
    jl .next
    cmp esi, [r8 + r10 + 12]
    jg .next
    cmp edi, [r8 + r10]
    jl .next
    cmp edi, [r8 + r10 + 8]
    jg .next
    cmp edi, [r8 + r10]
    je .hit
    cmp edi, [r8 + r10 + 8]
    je .hit
    cmp esi, [r8 + r10 + 4]
    je .hit
    cmp esi, [r8 + r10 + 12]
    jne .next
.hit:
    mov r9d, RGB_ROI
    cmp ecx, [rel g_hl]
    jne .next
    mov eax, RGB_SEL
    ret
.next:
    inc ecx
    jmp .box
.boxes:
    cmp r9d, -1
    je .gray
    mov eax, r9d
    ret
.gray:
    mov r8d, esi
    mov eax, edi
    shl eax, 8
    xor edx, edx
    div dword [rel g_pw]
    mov r10d, eax                       ; source column
    mov eax, r8d
    shl eax, 8
    xor edx, edx
    div dword [rel g_ph]
    shl eax, 8
    add eax, r10d
    lea rdx, [rel g_preview]
    movzx eax, word [rdx + rax*2]
    sub eax, [rel g_pmin]
    imul eax, eax, 255
    xor edx, edx
    div dword [rel g_prange]
    imul eax, eax, 0x010101
    ret

; t_boxes: ROI rectangles in preview pixels (normalised box clamped to the image)
t_boxes:
    cvtsi2ss xmm6, dword [rel g_pw]
    cvtsi2ss xmm7, dword [rel g_ph]
    xorps xmm4, xmm4
    movss xmm5, [rel f_one]
    mov r8d, [rel g_pw]
    dec r8d
    mov r9d, [rel g_ph]
    dec r9d
    lea r10, [rel g_pbox]
    lea r11, [rel g_roi]
    xor ecx, ecx
.k:
    cmp ecx, [rel g_nroi]
    jae .ret
    mov eax, [r11 + rcx*4]
    shl rax, 5
    lea rdx, [rel g_box]
    add rdx, rax
    xor eax, eax
.c:                                     ; x1 y1 x2 y2: x by the width, y by the height
    movss xmm0, [rdx + rax*4]
    maxss xmm0, xmm4
    minss xmm0, xmm5
    test eax, 1
    jnz .y
    mulss xmm0, xmm6
    cvttss2si r11d, xmm0
    cmp r11d, r8d
    cmovg r11d, r8d
    jmp .put
.y:
    mulss xmm0, xmm7
    cvttss2si r11d, xmm0
    cmp r11d, r9d
    cmovg r11d, r9d
.put:
    mov [r10 + rax*4], r11d
    inc eax
    cmp eax, 4
    jb .c
    lea r11, [rel g_roi]
    add r10, 16
    inc ecx
    jmp .k
.ret:
    ret

; preview_stats: contrast stretch range of the 256x256 view
preview_stats:
    lea rsi, [rel g_preview]
    mov eax, 65535
    xor edx, edx
    xor ecx, ecx
.l:
    movzx r8d, word [rsi + rcx*2]
    cmp r8d, eax
    cmovb eax, r8d
    cmp r8d, edx
    cmova edx, r8d
    inc ecx
    cmp ecx, COARSE_RES * COARSE_RES
    jb .l
    mov [rel g_pmin], eax
    sub edx, eax
    jnz .r
    mov edx, 1
.r:
    mov [rel g_prange], edx
    ret

; pv_fit(edi = cells across, esi = cell rows at most): preview pixels at the image's aspect ratio
pv_fit:
    lea r9d, [rsi + rsi]                ; pixel rows available
    mov r10d, edi
    mov eax, 2
    cmp r10d, eax
    cmovl r10d, eax
    cmp r9d, eax
    cmovl r9d, eax
    mov eax, r9d                        ; full height: pw = ph * W / H
    mov ecx, [rel g_iw]
    imul rax, rcx
    mov ecx, [rel g_ih]
    xor edx, edx
    div rcx
    test rax, rax
    jnz .nz
    mov eax, 1
.nz:
    cmp rax, r10
    jbe .fit_h
    mov eax, r10d                       ; width-limited: ph = pw * H / W
    mov [rel g_pw], eax
    mov ecx, [rel g_ih]
    imul rax, rcx
    mov ecx, [rel g_iw]
    xor edx, edx
    div rcx
    mov ecx, 2
    cmp rax, rcx
    cmovl eax, ecx
    cmp eax, r9d
    cmova eax, r9d
    mov [rel g_ph], eax
    jmp .rows
.fit_h:
    mov [rel g_pw], eax
    mov [rel g_ph], r9d
.rows:
    mov eax, [rel g_ph]
    inc eax
    shr eax, 1
    mov [rel g_prow], eax
    ret

; pv_row(edi = cell row): one row of the preview (two pixel rows); ROI numbers sit on their outlines' corners
pv_row:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    sub rsp, 16
    mov r12d, edi
    xor r13d, r13d                      ; cell column
.col:
    cmp r13d, [rel g_pw]
    jae .done
    cmp byte [rel g_have], 2
    jne .px
    xor ebx, ebx
.lbl:
    cmp ebx, [rel g_nroi]
    jae .px
    mov eax, ebx
    shl eax, 4
    lea rdx, [rel g_pbox]
    cmp r13d, [rdx + rax]
    jne .lnext
    mov ecx, [rdx + rax + 4]
    shr ecx, 1
    cmp ecx, r12d
    je .label
.lnext:
    inc ebx
    jmp .lbl
.label:
    mov eax, [rel g_col]
    cmp eax, [rel g_lim]
    jge .cnext
    inc eax
    mov [rel g_col], eax
    lea rdi, [rel s_lblfg]              ; black digit on the outline colour
    call out_str
    mov edi, RGB_ROI
    cmp ebx, [rel g_hl]
    jne .lc
    mov edi, RGB_SEL
.lc:
    lea rsi, [rel s_bg]
    call t_rgb
    mov edi, 'm'
    call out_chr
    lea edi, [rbx + '1']
    call out_chr
    mov dword [rel g_lastfg], -1
    mov dword [rel g_lastbg], -1
    jmp .cnext
.px:
    lea r14d, [r12 + r12]
    mov edi, r13d
    mov esi, r14d
    call t_pixel
    mov ebp, eax
    xor ebx, ebx
    inc r14d
    cmp r14d, [rel g_ph]
    jae .cell
    mov edi, r13d
    mov esi, r14d
    call t_pixel
    mov ebx, eax
.cell:
    mov edi, ebp
    mov esi, ebx
    call t_cell
.cnext:
    inc r13d
    jmp .col
.done:
    lea rdi, [rel sgr_reset]
    call out_str
    mov dword [rel g_lastfg], -1
    mov dword [rel g_lastbg], -1
    add rsp, 16
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; ---------------------------------------------------------------- transcript
; g_tr holds entries of kind byte + text + '\n' (see kind_tab; 'B' banner, 'P' preview of the current image and
; 'X' blank line are drawn specially). Entries are printed once, by the next frame, into the scrollback; the
; store also feeds /export.

; tr_add(edi = kind, rsi = text, edx = length): append an entry (control bytes become blanks, LINE_MAX bytes at
; most); when the store is full the oldest entries go
tr_add:
    push rbx
    push r12
    push r13
    mov ebx, edi
    mov r12, rsi
    mov r13d, edx
    cmp r13d, LINE_MAX
    jbe .room
    mov r13d, LINE_MAX
.room:
    mov eax, [rel g_trlen]
    lea ecx, [rax + r13 + 2]
    cmp ecx, TR_SIZE
    jbe .append
    lea rsi, [rel g_tr]                 ; drop the oldest entry
    xor ecx, ecx
.nl:
    cmp byte [rsi + rcx], 10
    je .cut
    inc ecx
    jmp .nl
.cut:
    inc ecx
    mov edx, [rel g_trshown]            ; the printed mark moves down with the store
    sub edx, ecx
    jnc .shown
    xor edx, edx
.shown:
    mov [rel g_trshown], edx
    lea rdi, [rel g_tr]
    lea rsi, [rdi + rcx]
    sub eax, ecx
    mov [rel g_trlen], eax
    mov ecx, eax
    rep movsb                           ; forward copy, the destination is lower
    jmp .room
.append:
    lea rdi, [rel g_tr]
    add rdi, rax
    mov [rdi], bl
    inc rdi
    xor ecx, ecx
.c:
    cmp ecx, r13d
    jae .end
    movzx eax, byte [r12 + rcx]
    cmp eax, 32
    jae .put
    mov eax, ' '
.put:
    mov [rdi + rcx], al
    inc ecx
    jmp .c
.end:
    mov byte [rdi + rcx], 10
    add ecx, 2
    add [rel g_trlen], ecx
    pop r13
    pop r12
    pop rbx
    ret

; tr_put(edi = kind, rsi = NUL-terminated text)
tr_put:
    xor edx, edx
.l:
    cmp byte [rsi + rdx], 0
    je tr_add
    inc edx
    jmp .l

; tr_ingest(edi = kind): the output buffer's lines become entries - the first of that kind, the others of its
; continuation kind (lower case); a leading "# " goes
tr_ingest:
    push rbx
    push r12
    push r13
    push r14
    sub rsp, 8
    mov r14d, edi
    lea r12, [rel g_obuf]
    mov r13, [rel g_opos]
    add r13, r12
.line:
    cmp r12, r13
    jae .done
    mov rbx, r12
.scan:
    cmp rbx, r13
    jae .emit
    cmp byte [rbx], 10
    je .emit
    inc rbx
    jmp .scan
.emit:
    mov rsi, r12
    mov rdx, rbx
    sub rdx, r12
    cmp rdx, 2
    jb .add
    cmp word [rsi], 0x2023
    jne .add
    add rsi, 2
    sub rdx, 2
.add:
    mov edi, r14d
    call tr_add
    or r14d, 0x20
    lea r12, [rbx + 1]
    jmp .line
.done:
    mov qword [rel g_opos], 0
    add rsp, 8
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; tr_render_pending: print the entries not printed yet (static lines above the live region)
tr_render_pending:
    push rbx
    push r12
    push r13
    mov r12d, [rel g_trshown]
    mov r13d, [rel g_trlen]
.e:
    cmp r12d, r13d
    jae .done
    lea rsi, [rel g_tr]
    add rsi, r12
    movzx edi, byte [rsi]
    inc rsi
    xor edx, edx
.eol:
    cmp byte [rsi + rdx], 10
    je .got
    inc edx
    jmp .eol
.got:
    lea r12d, [r12 + rdx + 2]
    call tr_render_entry
    jmp .e
.done:
    mov [rel g_trshown], r13d
    pop r13
    pop r12
    pop rbx
    ret

; tr_render_entry(edi = kind, rsi = text, edx = length)
tr_render_entry:
    push rbx
    push r12
    push r13
    mov ebx, edi
    mov r12, rsi
    mov r13d, edx
    cmp ebx, 'B'
    je .banner
    cmp ebx, 'P'
    je .preview
    cmp ebx, 'X'
    je .blank
    lea r8, [rel kind_tab]
.find:
    movzx eax, byte [r8]
    test eax, eax
    jz .ret                             ; unknown kind: not shown
    cmp eax, ebx
    je .found
    add r8, 6
    jmp .find
.found:
    mov rbx, r8
    test byte [rbx + 1], 1
    jz .styled
    call w_nl                           ; a blank line opens a new block
.styled:
    lea rdx, [rel kstr]
    movzx eax, word [rbx + 2]
    lea rdi, [rdx + rax]
    movzx eax, word [rbx + 4]
    lea r8, [rdx + rax]
    movzx ecx, byte [rbx + 1]
    mov rsi, r12
    mov edx, r13d
    call st_wrap
    jmp .ret
.blank:
    call w_nl
    jmp .ret
.banner:
    call r_banner
    jmp .ret
.preview:
    call r_preview
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; st_wrap(rdi = prefix, rsi = text, edx = length, ecx = flags, r8 = text colour): one entry, word-wrapped at
; the terminal width; further rows are indented by the prefix's width
st_wrap:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 24
    mov [rsp], rdi                      ; prefix
    mov r12, rsi                        ; text
    mov r13d, edx                       ; length
    mov [rsp + 8], ecx                  ; flags
    mov r14, r8                         ; text colour
    call vis_width
    mov [rsp + 12], eax                 ; indent
    mov rdi, [rsp]
    call out_str
    mov eax, [rsp + 12]
    mov [rel g_col], eax
    xor ebx, ebx                        ; position
.seg:
    mov ecx, [rel g_lim]
    sub ecx, [rel g_col]
    cmp ecx, 1
    jge .scan
    mov ecx, 1
.scan:                                  ; ebp = end of the longest piece of <= ecx code points
    mov ebp, ebx
    xor edx, edx
.sc:
    cmp ebp, r13d
    jae .all
    movzx eax, byte [r12 + rbp]
    and eax, 0xC0
    cmp eax, 0x80
    je .scont
    cmp edx, ecx
    je .brk
    inc edx
.scont:
    inc ebp
    jmp .sc
.all:
    mov r15d, r13d                      ; next = the end
    jmp .emit
.brk:                                   ; break at the last blank in (ebx, ebp]
    mov eax, ebp
.bl:
    cmp byte [r12 + rax], ' '
    je .blank
    dec eax
    cmp eax, ebx
    ja .bl
    mov r15d, ebp                       ; no blank: the word is cut
    jmp .emit
.blank:
    mov ebp, eax
    lea r15d, [rax + 1]
.emit:
    mov rdi, r14
    call out_str
    lea rdi, [r12 + rbx]
    mov esi, ebp
    sub esi, ebx
    mov edx, [rsp + 8]
    mov rcx, r14
    call emit_hl
    mov ebx, r15d
    call w_nl
    cmp ebx, r13d
    jae .ret
    lea rdi, [rel u_space]
    mov esi, [rsp + 12]
    call w_rep
    jmp .seg
.ret:
    add rsp, 24
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; emit_hl(rdi = text, esi = length, edx = flags, rcx = text colour): flags bit 1 colours ICD-10-CM codes (accent)
; and 3-decimal probabilities (green at / above PATH_THRESH, dim below)
emit_hl:
    test edx, 2
    jnz .hl
    jmp out_mem
.hl:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov r12, rdi
    mov r13d, esi
    mov r14, rcx
    xor ebx, ebx
.w:
    cmp ebx, r13d
    jae .ret
    cmp byte [r12 + rbx], ' '
    jne .word
    mov edi, ' '
    call out_chr
    inc ebx
    jmp .w
.word:
    mov ebp, ebx                        ; ebp = the word's end
.we:
    inc ebp
    cmp ebp, r13d
    jae .core
    cmp byte [r12 + rbp], ' '
    jne .we
.core:                                  ; r15d = its leading run of letters, digits and dots
    xor r15d, r15d
.cc:
    lea eax, [rbx + r15]
    cmp eax, ebp
    jae .class
    movzx eax, byte [r12 + rax]
    cmp eax, '.'
    je .cin
    lea ecx, [rax - '0']
    cmp ecx, 9
    jbe .cin
    or eax, 0x20
    sub eax, 'a'
    cmp eax, 25
    ja .class
.cin:
    inc r15d
    jmp .cc
.class:
    lea rdi, [r12 + rbx]
    mov esi, r15d
    call hl_class
    test rax, rax
    jz .plain
    mov rdi, rax
    call out_str
    lea rdi, [r12 + rbx]
    mov esi, r15d
    call out_mem
    mov rdi, r14
    call out_str
    add ebx, r15d
.plain:
    lea rdi, [r12 + rbx]
    mov esi, ebp
    sub esi, ebx
    call out_mem
    mov ebx, ebp
    jmp .w
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; hl_class(rdi = word, esi = length) -> rax = its colour, 0 = plain: a letter + 2 digits (K04.7, S02.5XXA,
; K02) is a code; d.ddd is a probability
hl_class:
    cmp esi, 3
    jb .no
    movzx eax, byte [rdi]
    sub eax, 'A'
    cmp eax, 25
    ja .prob
    movzx eax, byte [rdi + 1]
    sub eax, '0'
    cmp eax, 9
    ja .no
    movzx eax, byte [rdi + 2]
    sub eax, '0'
    cmp eax, 9
    ja .no
    lea rax, [rel sgr_acc]
    ret
.prob:
    cmp esi, 5
    jne .no
    cmp byte [rdi + 1], '.'
    jne .no
    xor eax, eax
    xor ecx, ecx
.d:
    cmp ecx, 5
    jae .val
    cmp ecx, 1
    je .dn
    movzx edx, byte [rdi + rcx]
    sub edx, '0'
    cmp edx, 9
    ja .no
    imul eax, eax, 10
    add eax, edx
.dn:
    inc ecx
    jmp .d
.val:
    cmp eax, [rel g_thr]
    lea rax, [rel sgr_good]
    jae .ret
    lea rax, [rel sgr_dim]
.ret:
    ret
.no:
    xor eax, eax
    ret

; w_tail(rdi = ASCII string): as much of its end as fits on the line ("..." + the tail)
w_tail:
    push rbx
    mov rbx, rdi
    mov esi, [rel g_lim]
    sub esi, [rel g_col]
    cmp esi, 4
    jl .ret
    xor ecx, ecx
.len:
    cmp byte [rbx + rcx], 0
    je .got
    inc ecx
    jmp .len
.got:
    cmp ecx, esi
    cmova ecx, esi
    add [rel g_col], ecx
    mov rdi, rbx
    call t_tail
.ret:
    pop rbx
    ret

; r_banner: the welcome box (accent border, 66 columns at most)
r_banner:
    push rbx
    push r12
    sub rsp, 8
    mov r12d, [rel g_lim]
    mov ebx, r12d
    mov eax, 66
    cmp ebx, eax
    cmova ebx, eax                      ; box width
    xor edi, edi
    call .rule
    call .left
    lea rdi, [rel sgr_acc]
    call out_str
    lea rdi, [rel u_star]
    call w_str
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_bold]
    call out_str
    lea rdi, [rel s_welcome]
    call w_str
    call .right
    call .left
    call .right
    call .left
    lea rdi, [rel s_bn_engine]
    call w_str
    lea rdi, [rel s_cuda_lib]
    call w_str
    call .right
    call .left
    lea rdi, [rel s_bn_help]
    call w_str
    call .right
    call .left
    call .right
    call .left
    lea rdi, [rel s_bn_cwd]
    call w_str
    lea rdi, [rel g_cwd]
    call w_tail
    call .right
    mov edi, 1
    call .rule
    add rsp, 8
    pop r12
    pop rbx
    ret
.rule:                                  ; edi = 0 the top rule, 1 the bottom one
    push r13
    mov r13d, edi
    lea rdi, [rel sgr_acc]
    call out_str
    mov dword [rel g_col], 0
    lea rdi, [rel u_tl]
    cmp r13d, 1
    jne .r1
    lea rdi, [rel u_bl]
.r1:
    mov esi, 1
    call w_rep
    lea rdi, [rel u_hline]
    lea esi, [rbx - 2]
    call w_rep
    lea rdi, [rel u_tr]
    cmp r13d, 1
    jne .r2
    lea rdi, [rel u_br]
.r2:
    mov esi, 1
    call w_rep
    call w_nl
    pop r13
    ret
.left:                                  ; "│  " and the content clipped inside the box
    sub rsp, 8
    lea rdi, [rel sgr_acc]
    call out_str
    mov dword [rel g_col], 0
    lea rdi, [rel u_vline]
    call w_str
    lea rdi, [rel sgr_dim]
    call out_str
    mov edi, ' '
    call w_ch
    mov edi, ' '
    call w_ch
    lea eax, [rbx - 2]
    mov [rel g_lim], eax
    add rsp, 8
    ret
.right:
    sub rsp, 8
    mov [rel g_lim], r12d
    lea edi, [rbx - 1]
    call w_pad
    lea rdi, [rel sgr_acc]
    call out_str
    lea rdi, [rel u_vline]
    call w_str
    call w_nl
    add rsp, 8
    ret

; r_preview: the analysed image with every ROI outline and number, indented under its step
r_preview:
    push rbx
    push r12
    sub rsp, 8
    cmp byte [rel g_have], 0
    je .ret
    mov edi, [rel g_lim]
    sub edi, 7
    mov eax, 72
    cmp edi, eax
    cmovg edi, eax
    mov esi, 16
    call pv_fit
    cmp byte [rel g_have], 2
    jne .rows
    call t_boxes
.rows:
    mov dword [rel g_hl], -1
    mov dword [rel g_lastfg], -1
    mov dword [rel g_lastbg], -1
    xor ebx, ebx
.r:
    cmp ebx, [rel g_prow]
    jae .ret
    mov dword [rel g_col], 0
    lea rdi, [rel u_space]
    mov esi, 5
    call w_rep
    mov edi, ebx
    call pv_row
    call w_nl
    inc ebx
    jmp .r
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; ---------------------------------------------------------------- live region

; w_inv(edi = ASCII byte): the byte in inverse video (the input cursor)
w_inv:
    push rbx
    mov ebx, edi
    lea rdi, [rel sgr_inv]
    call out_str
    mov edi, ebx
    call w_ch
    lea rdi, [rel sgr_noinv]
    call out_str
    pop rbx
    ret

; w_emit(rdi = function writing ASCII through out_*, esi = its edi argument): its text, cut to the line
w_emit:
    push rbx
    push r12
    push r13
    mov rbx, [rel g_opos]
    mov rax, rdi
    mov edi, esi
    call rax
    mov rcx, [rel g_opos]
    sub rcx, rbx                        ; bytes = columns (ASCII)
    mov eax, [rel g_lim]
    sub eax, [rel g_col]
    jge .room
    xor eax, eax
.room:
    cmp rcx, rax
    jbe .fits
    mov rcx, rax
    lea rdx, [rbx + rcx]
    mov [rel g_opos], rdx               ; what does not fit goes
.fits:
    add [rel g_col], ecx
    pop r13
    pop r12
    pop rbx
    ret

; lv_spinner: "✻ <stage>…" while an FSM stage runs (the glyph steps at every frame), then a blank row
lv_spinner:
    sub rsp, 8
    call lv_stream                      ; an LLM answer streaming in: its last rows above the spinner
    call lv_line
    lea rdi, [rel sgr_accb]
    call out_str
    mov eax, [rel g_spin]
    xor edx, edx
    mov ecx, 6
    div ecx
    lea rdi, [rel spin]
    lea rdi, [rdi + rdx*4]
    call w_str
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_acc]
    call out_str
    mov rdi, [rel g_busy]
    call w_str
    lea rdi, [rel u_ell]
    call w_str
    call lv_line
    add rsp, 8
    ret

; lv_input: the rounded input box showing g_inptr / g_inlen / g_incur - a "> " prompt, the text hard-wrapped at
; the box width (INPUT_ROWS rows at most, scrolled to the cursor), an inverse block cursor and a dim placeholder
; when empty; no cursor while busy
lv_input:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 40
    ; [rsp] text width, [rsp+4] cursor row, [rsp+8] first row shown, [rsp+12] pass, [rsp+16] row,
    ; [rsp+20] rows shown at most, [rsp+24] saved g_lim
    mov eax, [rel g_lim]
    sub eax, 6
    mov ecx, 4
    cmp eax, ecx
    cmovl eax, ecx
    mov [rsp], eax
    mov eax, [rel g_trows]
    sub eax, 8
    mov ecx, INPUT_ROWS
    cmp eax, ecx
    cmovg eax, ecx
    mov ecx, 1
    cmp eax, ecx
    cmovl eax, ecx
    mov [rsp + 20], eax
    mov dword [rsp + 4], 0
    call lv_line
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel u_tl]
    mov esi, 1
    call w_rep
    lea rdi, [rel u_hline]
    mov esi, [rel g_lim]
    sub esi, 2
    call w_rep
    lea rdi, [rel u_tr]
    mov esi, 1
    call w_rep
    mov dword [rsp + 8], 0
    mov dword [rsp + 12], 0             ; pass 0 finds the cursor's row, pass 1 draws the window
.pass:
    mov dword [rsp + 16], 0
    mov r12, [rel g_inptr]
    mov r13d, [rel g_inlen]
    xor r14d, r14d                      ; row start
.lline:
    mov ebp, r14d                       ; ebp = end of this logical line
.le:
    cmp ebp, r13d
    jae .chunk
    cmp byte [r12 + rbp], 10
    je .chunk
    inc ebp
    jmp .le
.chunk:
    mov r15d, r14d                      ; row = [r14, r15)
    add r15d, [rsp]
    cmp r15d, ebp
    cmova r15d, ebp
    cmp dword [rsp + 12], 0
    jne .draw
    mov eax, [rel g_incur]              ; pass 0: the cursor in this row, or at its line's end after it
    cmp eax, r14d
    jb .advance
    cmp eax, r15d
    jb .cur
    jne .advance
    cmp r15d, ebp
    jne .advance
.cur:
    mov eax, [rsp + 16]
    mov [rsp + 4], eax
    jmp .advance
.draw:
    mov eax, [rsp + 16]
    sub eax, [rsp + 8]
    cmp eax, [rsp + 20]
    jae .advance
    call lv_line
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel u_vline]
    call w_str
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_accb]
    call out_str
    mov edi, '>'
    cmp dword [rsp + 16], 0
    je .prompt
    mov edi, ' '
.prompt:
    call w_ch
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_reset]
    call out_str
    mov ebx, r14d
.ch:
    cmp ebx, r15d
    jae .chend
    movzx edi, byte [r12 + rbx]
    cmp ebx, 5                          ; "/key <api key>": the key shows as stars while typed
    jb .shown
    cmp dword [r12], '/key'
    jne .shown
    cmp byte [r12 + 4], ' '
    jne .shown
    mov edi, '*'
.shown:
    cmp ebx, [rel g_incur]
    jne .plain
    cmp qword [rel g_busy], 0
    jne .plain
    call w_inv
    jmp .chnext
.plain:
    call w_ch
.chnext:
    inc ebx
    jmp .ch
.chend:
    mov eax, [rel g_incur]              ; the cursor after the last character of its line
    cmp eax, r15d
    jne .ph
    cmp r15d, ebp
    jne .ph
    cmp qword [rel g_busy], 0
    jne .ph
    mov edi, ' '
    call w_inv
.ph:
    cmp dword [rel g_inlen], 0
    jne .pad
    cmp qword [rel g_busy], 0
    jne .pad
    mov eax, [rel g_lim]
    mov [rsp + 24], eax
    sub eax, 2
    mov [rel g_lim], eax
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel s_ph]
    call w_str
    mov eax, [rsp + 24]
    mov [rel g_lim], eax
.pad:
    mov edi, [rel g_lim]
    dec edi
    call w_pad
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel u_vline]
    call w_str
.advance:
    inc dword [rsp + 16]
    mov r14d, r15d
    cmp r14d, ebp
    jb .chunk
    cmp ebp, r13d
    jae .lines_done
    lea r14d, [rbp + 1]
    jmp .lline
.lines_done:
    cmp dword [rsp + 12], 0
    jne .bottom
    mov eax, [rsp + 4]                  ; the window ends at the cursor's row when it is further down
    sub eax, [rsp + 20]
    inc eax
    xor ecx, ecx
    cmp eax, ecx
    cmovl eax, ecx
    mov [rsp + 8], eax
    mov dword [rsp + 12], 1
    jmp .pass
.bottom:
    call lv_line
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel u_bl]
    mov esi, 1
    call w_rep
    lea rdi, [rel u_hline]
    mov esi, [rel g_lim]
    sub esi, 2
    call w_rep
    lea rdi, [rel u_br]
    mov esi, 1
    call w_rep
    add rsp, 40
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; lv_menu: the completion candidates below the box (MENU_ROWS at most, scrolled to the selection)
lv_menu:
    push rbx
    push r12
    push r13
    mov r12d, [rel g_mn]
    mov eax, MENU_ROWS
    cmp r12d, eax
    cmova r12d, eax
    mov ebx, [rel g_msel]
    sub ebx, r12d
    inc ebx
    xor eax, eax
    cmp ebx, eax
    cmovl ebx, eax                      ; first shown
    lea r13d, [rbx + r12]
.i:
    cmp ebx, r13d
    jae .ret
    call lv_line
    mov edi, ebx
    call lv_item
    inc ebx
    jmp .i
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; lv_item(edi = candidate): "❯ " on the selection; a command with its argument hint and description, or a file
; name (directories in the accent colour)
lv_item:
    push rbx
    push r12
    sub rsp, 8
    mov ebx, edi
    mov edi, ' '
    call w_ch
    cmp ebx, [rel g_msel]
    jne .sp
    lea rdi, [rel sgr_accb]
    call out_str
    lea rdi, [rel u_ptr]
    call w_str
    jmp .item
.sp:
    mov edi, ' '
    call w_ch
    mov edi, ' '
    call w_ch
.item:
    lea rax, [rel g_mitem]
    mov r12d, [rax + rbx*4]
    cmp byte [rel g_menu], 1
    jne .path
    imul r12, r12, CMD_STRIDE
    lea rax, [rel cmd_tab]
    add r12, rax
    lea rdi, [rel sgr_bold]
    lea rax, [rel sgr_accb]
    cmp ebx, [rel g_msel]
    cmove rdi, rax
    call out_str
    mov rdi, r12
    call w_str
    lea rdi, [rel sgr_dim]
    call out_str
    mov edi, ' '
    call w_ch
    lea rdi, [r12 + 12]
    call w_str
    mov edi, 25
    call w_pad
    lea rdi, [r12 + 32]
    call w_str
    jmp .ret
.path:
    imul r12, r12, NAME_MAX
    lea rax, [rel g_mnames]
    add r12, rax
    xor ecx, ecx
.len:
    cmp byte [r12 + rcx], 0
    je .got
    inc ecx
    jmp .len
.got:
    lea rdi, [rel sgr_reset]
    cmp ebx, [rel g_msel]
    jne .dir
    lea rdi, [rel sgr_bold]
.dir:
    cmp byte [r12 + rcx - 1], PATH_SEP
    jne .col
    lea rdi, [rel sgr_acc]
.col:
    call out_str
    mov rdi, r12
    call w_str
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; lv_panel: the keyboard shortcuts in three columns (shown by '?' on an empty input)
lv_panel:
    push rbx
    push r12
    push r13
    push r14
    sub rsp, 8
    mov eax, [rel g_lim]
    sub eax, 2
    xor edx, edx
    mov ecx, 3
    div ecx
    mov r14d, eax                       ; cell width
    lea rbx, [rel keys_tab]
.row:
    cmp byte [rbx], 0
    je .ret
    call lv_line
    xor r12d, r12d
.cell:
    cmp r12d, 3
    jae .row
    cmp byte [rbx], 0
    je .ret
    mov eax, r14d
    imul eax, r12d
    add eax, 2
    mov r13d, eax
    mov edi, eax
    call w_pad
    lea rdi, [rel sgr_acc]
    call out_str
    mov rdi, rbx
    call w_str
    call .skip
    lea edi, [r13 + 11]
    call w_pad
    lea rdi, [rel sgr_dim]
    call out_str
    mov rdi, rbx
    call w_str
    call .skip
    inc r12d
    jmp .cell
.ret:
    add rsp, 8
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
.skip:                                  ; rbx past the next NUL
    inc rbx
    cmp byte [rbx - 1], 0
    jne .skip
    ret

; lv_footer: "? for shortcuts" (or the ctrl+c / flash message) on the left, the image and engine on the right
lv_footer:
    sub rsp, 8
    call lv_line
    mov edi, ' '
    call w_ch
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_warn]
    call out_str
    lea rdi, [rel s_f_armed]
    cmp byte [rel g_armed], 0
    jne .left
    mov rdi, [rel g_flash]
    test rdi, rdi
    jnz .left
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel s_f_keys]
.left:
    call w_str
    mov edi, ' '
    call w_ch
    lea rdi, [rel ft_status]
    call w_right
    add rsp, 8
    ret

; ft_status: the footer's right side, an emitter for w_right: image · ROI · time · engine
ft_status:
    sub rsp, 8
    lea rdi, [rel sgr_dim]
    call out_str
    cmp byte [rel g_have], 0
    je .eng
    mov rdi, [rel g_img_path]
    test rdi, rdi
    jz .eng
    mov esi, 28
    call t_tail
    cmp byte [rel g_have], 2
    jne .sep
    lea rdi, [rel u_dot]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_f_roi]
    call out_str
    mov rdi, [rel g_us_run]
    call t_ms
.sep:
    lea rdi, [rel u_dot]
    call out_str
.eng:
    cmp byte [rel g_eng], 0
    jne .ok
    lea rdi, [rel sgr_bad]
    call out_str
    lea rdi, [rel s_f_offline]
    call out_str
    jmp .ret
.ok:
    lea rdi, [rel sgr_good]
    call out_str
    lea rdi, [rel u_bullet]
    call out_str
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel s_f_ready]
    call out_str
.ret:
    add rsp, 8
    ret

; lv_search: the ctrl+r bar below the box
lv_search:
    sub rsp, 8
    call lv_line
    mov edi, ' '
    call w_ch
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_acc]
    call out_str
    lea rdi, [rel s_search]
    cmp dword [rel g_shit], -1
    jne .s
    cmp dword [rel g_sqn], 0
    je .s
    lea rdi, [rel s_search_fail]
.s:
    call w_str
    lea rdi, [rel sgr_bold]
    call out_str
    lea rdi, [rel g_sq]
    mov esi, [rel g_sqn]
    call w_mem
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel s_search2]
    call w_str
    add rsp, 8
    ret

; roi_order: g_order = the selected ROI's 32 findings, most probable first
roi_order:
    push rbx
    push r12
    push r13
    lea r12, [rel g_stage + STAGE_DOWN + OUT_PATH]
    mov eax, [rel g_sel]
    shl eax, 7
    add r12, rax
    xor ebx, ebx                        ; taken
    xor r13d, r13d
.n:
    cmp r13d, 32
    jae .ret
    mov rdi, r12
    mov esi, ebx
    not esi
    call top_code
    bts ebx, eax
    lea rcx, [rel g_order]
    mov [rcx + r13*4], eax
    inc r13d
    jmp .n
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; lv_roi: the ROI browser - the preview with the selected outline in cyan beside the ROI's details and its
; findings (most probable first, with bars), a key hint below
lv_roi:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 24
    cmp byte [rel g_have], 2
    jne .none
    cmp dword [rel g_nroi], 0
    je .none
    mov edi, [rel g_lim]
    sub edi, 50
    mov eax, 96
    cmp edi, eax
    cmovg edi, eax
    mov esi, [rel g_trows]
    sub esi, 3
    mov eax, 24
    cmp esi, eax
    cmovg esi, eax
    call pv_fit
    call t_boxes
    mov eax, [rel g_sel]
    mov [rel g_hl], eax
    mov dword [rel g_lastfg], -1
    mov dword [rel g_lastbg], -1
    call roi_order
    mov r12d, [rel g_prow]              ; rows: the preview's, at least 8, within the screen
    mov eax, 8
    cmp r12d, eax
    cmovl r12d, eax
    mov eax, [rel g_trows]
    sub eax, 3
    cmp r12d, eax
    cmovg r12d, eax
    mov eax, [rel g_pw]
    add eax, 4
    mov [rsp], eax                      ; the panel's first column
    xor ebx, ebx
.row:
    cmp ebx, r12d
    jae .hint
    call lv_line
    mov edi, ' '
    call w_ch
    mov edi, ' '
    call w_ch
    cmp ebx, [rel g_prow]
    jae .nopv
    mov edi, ebx
    call pv_row
.nopv:
    mov edi, [rsp]
    call w_pad
    mov edi, ebx
    call roi_info
    inc ebx
    jmp .row
.hint:
    call lv_line
    mov edi, ' '
    call w_ch
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel s_roi_hint]
    call w_str
    jmp .ret
.none:
    call lv_line
    lea rdi, [rel sgr_warn]
    call out_str
    lea rdi, [rel s_e_nores]
    call w_str
.ret:
    add rsp, 24
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; roi_info(edi = row): the browser panel - ROI k/n, FDI and p; the tooth's name; the box; a blank row; then
; one finding per row: code, p, a 10-cell bar, title (green / normal at or above PATH_THRESH, dim below)
roi_info:
    push rbx
    push r12
    push r13
    sub rsp, 16
    mov ebx, edi
    mov r12d, [rel g_sel]
    test ebx, ebx
    jnz .r1
    lea rdi, [rel sgr_bold]
    call out_str
    lea rdi, [rel s_roi_of]
    call w_str
    lea edi, [r12 + 1]
    call w_u32
    mov edi, '/'
    call w_ch
    mov edi, [rel g_nroi]
    call w_u32
    lea rdi, [rel sgr_acc]
    call out_str
    lea rdi, [rel s_tab_fdi]
    call w_str
    mov edi, r12d
    call fdi_best
    movss [rsp], xmm0
    mov edi, eax
    call w_u32
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel s_tab_p]
    call w_str
    movss xmm0, [rsp]
    call w_f3
    jmp .ret
.r1:
    cmp ebx, 1
    jne .r2
    mov edi, r12d
    call fdi_best
    mov esi, eax
    lea rdi, [rel fdi_name]
    call w_emit
    jmp .ret
.r2:
    cmp ebx, 2
    jne .r3
    mov edi, r12d
    call roi_box
    lea rdi, [rel sgr_dim]
    call out_str
    lea rdi, [rel s_roi_x]
    call w_str
    mov edi, [rel g_bx]
    call w_u32
    lea rdi, [rel s_roi_y]
    call w_str
    mov edi, [rel g_bx + 4]
    call w_u32
    lea rdi, [rel s_roi_w]
    call w_str
    mov edi, [rel g_bx + 8]
    call w_u32
    lea rdi, [rel s_roi_h]
    call w_str
    mov edi, [rel g_bx + 12]
    call w_u32
    lea rdi, [rel s_roi_q]
    call w_str
    mov edi, [rel g_bx + 16]
    call w_u32
    jmp .ret
.r3:
    lea eax, [rbx - 4]
    cmp eax, 32
    jae .ret                            ; row 3 (blank) and rows past the last finding
    lea rcx, [rel g_order]
    mov r13d, [rcx + rax*4]             ; the finding
    lea rax, [rel g_stage + STAGE_DOWN + OUT_PATH]
    mov ecx, r12d
    shl ecx, 7
    add rax, rcx
    movss xmm0, [rax + r13*4]
    movss [rsp], xmm0
    mov eax, [rel g_col]
    mov [rsp + 4], eax                  ; the row's first column
    lea rdi, [rel sgr_acc]
    call out_str
    imul rdi, r13, PATHO_STRIDE
    lea rax, [rel path_lut]
    add rdi, rax
    call w_str
    mov edi, [rsp + 4]
    add edi, 9
    call w_pad
    movss xmm0, [rsp]
    mulss xmm0, [rel f_1000]
    cvttss2si eax, xmm0
    lea rdi, [rel sgr_good]
    lea rcx, [rel sgr_dim]
    cmp eax, [rel g_thr]
    cmovl rdi, rcx
    mov [rsp + 8], eax
    call out_str
    movss xmm0, [rsp]
    call w_f3
    mov edi, ' '
    call w_ch
    movss xmm0, [rsp]                   ; bar: round(p * 10) of 10 cells
    mulss xmm0, [rel f_10]
    addss xmm0, [rel f_half]
    cvttss2si ebx, xmm0
    mov eax, 10
    cmp ebx, eax
    cmovg ebx, eax
    xor eax, eax
    cmp ebx, eax
    cmovl ebx, eax
    lea rdi, [rel u_full]
    mov esi, ebx
    call w_rep
    lea rdi, [rel u_light]
    mov esi, 10
    sub esi, ebx
    call w_rep
    mov edi, ' '
    call w_ch
    lea rdi, [rel sgr_reset]
    lea rcx, [rel sgr_dim]
    mov eax, [rsp + 8]
    cmp eax, [rel g_thr]
    cmovl rdi, rcx
    call out_str
    imul rdi, r13, PATHO_STRIDE
    lea rax, [rel path_lut + 12]
    add rdi, rax
    call w_str
.ret:
    add rsp, 16
    pop r13
    pop r12
    pop rbx
    ret

; tui_frame: print the pending transcript entries, then the live region, and park the cursor at its top-left
tui_frame:
    push rbx
    call tui_size
    mov qword [rel g_opos], 0
    lea rdi, [rel vt_sync]
    call out_str
    movzx eax, byte [rel g_clr]
    lea rdi, [rel vt_erase]
    lea rcx, [rel vt_cls]
    cmp eax, 1
    cmove rdi, rcx
    lea rcx, [rel vt_cls_all]
    cmp eax, 2
    cmove rdi, rcx
    call out_str
    mov byte [rel g_clr], 0
    mov dword [rel g_col], 0
    call tr_render_pending
    mov dword [rel g_lh], 0
    inc dword [rel g_spin]
    cmp byte [rel g_final], 0
    jne .park
    cmp byte [rel g_mode], MODE_ROI
    jne .prompt
    call lv_roi
    jmp .park
.prompt:
    cmp qword [rel g_busy], 0
    je .box
    call lv_spinner
.box:
    lea rax, [rel g_line]               ; the box shows the input, or the history match while searching
    mov [rel g_inptr], rax
    mov eax, [rel g_llen]
    mov [rel g_inlen], eax
    mov eax, [rel g_cur]
    mov [rel g_incur], eax
    cmp byte [rel g_mode], MODE_SEARCH
    jne .draw
    call search_show
.draw:
    call lv_input
    cmp qword [rel g_busy], 0
    jne .park
    cmp byte [rel g_mode], MODE_SEARCH
    jne .menu
    call lv_search
    jmp .park
.menu:
    cmp byte [rel g_menu], 0
    je .panel
    call lv_menu
    jmp .park
.panel:
    cmp byte [rel g_panel], 0
    je .footer
    call lv_panel
    jmp .park
.footer:
    call lv_footer
.park:
    mov ebx, [rel g_lh]
    cmp ebx, 1
    jbe .top
    mov edi, 27
    call out_chr
    mov edi, '['
    call out_chr
    lea edi, [rbx - 1]
    call out_u32
    mov edi, 'A'
    call out_chr
.top:
    mov edi, 13
    call out_chr
    lea rdi, [rel vt_unsync]
    call out_str
    call tui_present
    pop rbx
    ret

; tui_busy(rdi = spinner label, 0 = idle): show it now
tui_busy:
    sub rsp, 8
    mov [rel g_busy], rdi
    call tui_frame
    add rsp, 8
    ret

; ---------------------------------------------------------------- input editing

; str_len(rdi = NUL-terminated) -> eax (rdi kept)
str_len:
    xor eax, eax
.l:
    cmp byte [rdi + rax], 0
    je .ret
    inc eax
    jmp .l
.ret:
    ret

; ed_replace(edi = from, esi = to, rdx = text, ecx = length): g_line[from, to) = text (clipped to LINE_MAX);
; the cursor goes after it
ed_replace:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov ebx, edi
    mov r12d, esi
    mov r13, rdx
    mov r14d, ecx
    mov r15d, [rel g_llen]
    sub r15d, r12d                      ; the tail after `to`
    mov eax, LINE_MAX
    sub eax, ebx
    sub eax, r15d
    cmp r14d, eax
    cmova r14d, eax
    lea rdx, [rel g_line]
    lea rsi, [rdx + r12]
    lea rdi, [rdx + rbx]
    add rdi, r14
    mov ecx, r15d
    cmp rdi, rsi
    jbe .fwd
    lea rsi, [rsi + rcx - 1]            ; the tail moves right: copy it backwards
    lea rdi, [rdi + rcx - 1]
    std
    rep movsb
    cld
    jmp .copy
.fwd:
    rep movsb
.copy:
    lea rdi, [rel g_line]
    add rdi, rbx
    mov rsi, r13
    mov ecx, r14d
    rep movsb
    lea eax, [rbx + r14]
    mov [rel g_cur], eax
    add eax, r15d
    mov [rel g_llen], eax
    lea rdx, [rel g_line]
    mov byte [rdx + rax], 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; ed_set(rdi = text, esi = length): the whole input
ed_set:
    mov rdx, rdi
    mov ecx, esi
    xor edi, edi
    mov esi, [rel g_llen]
    jmp ed_replace

; ed_ins(edi = byte) at the cursor
ed_ins:
    sub rsp, 8
    mov [rel g_tmp1], dil
    mov edi, [rel g_cur]
    mov esi, edi
    lea rdx, [rel g_tmp1]
    mov ecx, 1
    call ed_replace
    add rsp, 8
    ret

; ed_kill(edi = from, esi = to): the range goes to the kill buffer (ctrl+y yanks it back)
ed_kill:
    cmp edi, esi
    jae .ret
    push rbx
    push r12
    sub rsp, 8
    mov ebx, edi
    mov r12d, esi
    lea rsi, [rel g_line]
    add rsi, rbx
    lea rdi, [rel g_kill]
    mov ecx, r12d
    sub ecx, ebx
    mov [rel g_killn], ecx
    rep movsb
    mov edi, ebx
    mov esi, r12d
    xor ecx, ecx
    call ed_replace
    add rsp, 8
    pop r12
    pop rbx
.ret:
    ret

; ed_wleft(edi = position) -> eax = start of the word before it (blanks, then a word)
ed_wleft:
    lea rdx, [rel g_line]
    mov eax, edi
.sp:
    test eax, eax
    jz .ret
    movzx ecx, byte [rdx + rax - 1]
    cmp ecx, ' '
    je .back
    cmp ecx, 10
    jne .word
.back:
    dec eax
    jmp .sp
.word:
    test eax, eax
    jz .ret
    movzx ecx, byte [rdx + rax - 1]
    cmp ecx, ' '
    je .ret
    cmp ecx, 10
    je .ret
    dec eax
    jmp .word
.ret:
    ret

; ed_wright(edi = position) -> eax = end of the word after it (blanks, then a word)
ed_wright:
    lea rdx, [rel g_line]
    mov eax, edi
    mov r8d, [rel g_llen]
.sp:
    cmp eax, r8d
    jae .ret
    movzx ecx, byte [rdx + rax]
    cmp ecx, ' '
    je .fwd
    cmp ecx, 10
    jne .word
.fwd:
    inc eax
    jmp .sp
.word:
    cmp eax, r8d
    jae .ret
    movzx ecx, byte [rdx + rax]
    cmp ecx, ' '
    je .ret
    cmp ecx, 10
    je .ret
    inc eax
    jmp .word
.ret:
    ret

; ed_wstart(edi = position) -> eax = start of the blank-delimited word that ends there
ed_wstart:
    lea rdx, [rel g_line]
    mov eax, edi
.l:
    test eax, eax
    jz .ret
    movzx ecx, byte [rdx + rax - 1]
    cmp ecx, ' '
    je .ret
    cmp ecx, 10
    je .ret
    dec eax
    jmp .l
.ret:
    ret

; ed_lstart(edi = position) -> eax = start of its line; ed_lend -> eax = its end
ed_lstart:
    lea rdx, [rel g_line]
    mov eax, edi
.l:
    test eax, eax
    jz .ret
    cmp byte [rdx + rax - 1], 10
    je .ret
    dec eax
    jmp .l
.ret:
    ret

ed_lend:
    lea rdx, [rel g_line]
    mov eax, edi
    mov ecx, [rel g_llen]
.l:
    cmp eax, ecx
    jae .ret
    cmp byte [rdx + rax], 10
    je .ret
    inc eax
    jmp .l
.ret:
    ret

; ed_vert(edi = -1 up / 1 down) -> eax = 1 when the cursor moved to another line of the input, 0 at its edge
ed_vert:
    push rbx
    push r12
    push r13
    mov r13d, edi
    mov edi, [rel g_cur]
    call ed_lstart
    mov ebx, eax                        ; this line's start
    mov r12d, [rel g_cur]
    sub r12d, ebx                       ; the column
    test r13d, r13d
    js .up
    mov edi, [rel g_cur]
    call ed_lend
    cmp eax, [rel g_llen]
    jae .edge
    lea ebx, [rax + 1]                  ; the next line
    jmp .place
.up:
    test ebx, ebx
    jz .edge
    lea edi, [rbx - 1]
    call ed_lstart
    mov ebx, eax                        ; the previous line
.place:
    mov edi, ebx
    call ed_lend
    sub eax, ebx
    cmp r12d, eax
    cmova r12d, eax
    add ebx, r12d
    mov [rel g_cur], ebx
    mov eax, 1
    jmp .ret
.edge:
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; ---------------------------------------------------------------- history (NUL-separated, oldest first)

; hist_before(edi = entry offset; g_histn = past the newest) -> eax = the entry before it, -1 if none
hist_before:
    mov eax, edi
    test eax, eax
    jz .none
    dec eax
    lea rdx, [rel g_hbuf]
.back:
    test eax, eax
    jz .ret
    cmp byte [rdx + rax - 1], 0
    je .ret
    dec eax
    jmp .back
.none:
    mov eax, -1
.ret:
    ret

; hist_after(edi = entry offset) -> eax = the entry after it, -1 if none
hist_after:
    lea rdx, [rel g_hbuf]
    mov eax, edi
.f:
    cmp byte [rdx + rax], 0
    je .end
    inc eax
    jmp .f
.end:
    inc eax
    cmp eax, [rel g_histn]
    jb .ret
    mov eax, -1
.ret:
    ret

; hist_add(rdi = text, esi = length): remember an input (not a repeat of the newest; the oldest go when full)
hist_add:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12d, esi
    test r12d, r12d
    jz .ret
    cmp r12d, HIST_SIZE / 4
    jae .ret
    mov edi, [rel g_histn]
    call hist_before
    test eax, eax
    js .room
    lea rdi, [rel g_hbuf]
    add rdi, rax
    xor ecx, ecx
.cmp:
    cmp ecx, r12d
    jae .same
    movzx edx, byte [rbx + rcx]
    cmp dl, [rdi + rcx]
    jne .room
    inc ecx
    jmp .cmp
.same:
    cmp byte [rdi + rcx], 0
    je .ret
.room:
    mov eax, [rel g_histn]
    lea ecx, [rax + r12 + 1]
    cmp ecx, HIST_SIZE
    jbe .append
    lea rsi, [rel g_hbuf]               ; drop the oldest entry
    xor ecx, ecx
.z:
    cmp byte [rsi + rcx], 0
    je .cut
    inc ecx
    jmp .z
.cut:
    inc ecx
    lea rdi, [rel g_hbuf]
    lea rsi, [rdi + rcx]
    mov eax, [rel g_histn]
    sub eax, ecx
    mov [rel g_histn], eax
    mov ecx, eax
    rep movsb
    jmp .room
.append:
    lea rdi, [rel g_hbuf]
    add rdi, rax
    mov rsi, rbx
    mov ecx, r12d
    rep movsb
    mov byte [rdi], 0
    lea eax, [rax + r12 + 1]
    mov [rel g_histn], eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; hist_load(edi = entry offset): the entry becomes the input
hist_load:
    lea rax, [rel g_hbuf]
    mov edi, edi
    add rdi, rax
    xor esi, esi
.l:
    cmp byte [rdi + rsi], 0
    je ed_set
    inc esi
    jmp .l

; hist_prev: the older entry into the input (the draft is kept for hist_next)
hist_prev:
    push rbx
    mov edi, [rel g_hpos]
    cmp edi, -1
    jne .older
    mov edi, [rel g_histn]
    call hist_before
    test eax, eax
    js .ret
    mov ebx, eax
    lea rsi, [rel g_line]
    lea rdi, [rel g_draft]
    mov ecx, [rel g_llen]
    mov [rel g_draftn], ecx
    rep movsb
    jmp .load
.older:
    call hist_before
    test eax, eax
    js .ret
    mov ebx, eax
.load:
    mov [rel g_hpos], ebx
    mov edi, ebx
    call hist_load
.ret:
    pop rbx
    ret

; hist_next: the newer entry, or back to the draft
hist_next:
    sub rsp, 8
    mov edi, [rel g_hpos]
    cmp edi, -1
    je .ret
    call hist_after
    mov [rel g_hpos], eax
    cmp eax, -1
    je .draft
    mov edi, eax
    call hist_load
    jmp .ret
.draft:
    lea rdi, [rel g_draft]
    mov esi, [rel g_draftn]
    call ed_set
.ret:
    add rsp, 8
    ret

; hist_find(edi = search older than this entry offset) -> g_shit = the newest such entry containing g_sq, or -1
hist_find:
    push rbx
    push r12
    sub rsp, 8
    mov ebx, edi
.prev:
    mov edi, ebx
    call hist_before
    mov ebx, eax
    mov [rel g_shit], eax
    cmp eax, -1
    je .ret
    lea rdi, [rel g_hbuf]
    add rdi, rbx
    call has_query
    test eax, eax
    jz .prev
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; has_query(rdi = NUL-terminated text) -> eax = 1 when g_sq occurs in it (letters in any case)
has_query:
    mov r8d, [rel g_sqn]
    lea r9, [rel g_sq]
.start:
    xor ecx, ecx
.c:
    cmp ecx, r8d
    jae .yes
    movzx eax, byte [rdi + rcx]
    test eax, eax
    jz .no
    movzx edx, byte [r9 + rcx]
    or eax, 0x20
    or edx, 0x20
    cmp eax, edx
    jne .next
    inc ecx
    jmp .c
.next:
    cmp byte [rdi], 0
    je .no
    inc rdi
    jmp .start
.yes:
    mov eax, 1
    ret
.no:
    xor eax, eax
    ret

; search_show: while searching, the box shows the matched entry
search_show:
    mov eax, [rel g_shit]
    cmp eax, -1
    je .ret
    lea rdi, [rel g_hbuf]
    add rdi, rax
    mov [rel g_inptr], rdi
    call str_len
    mov [rel g_inlen], eax
    mov [rel g_incur], eax
.ret:
    ret

; ---------------------------------------------------------------- completion menus

; cmd_find(rdi = word, esi = length) -> rax = its cmd_tab row (aliases resolved), 0 if none
cmd_find:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12d, esi
    lea r13, [rel cmd_alias]
.alias:
    cmp byte [r13], 0
    je .table
    mov rdi, rbx
    mov esi, r12d
    mov rdx, r13
    call q_is
    call .skip                          ; r13 = the alias's target
    test eax, eax
    jnz .target
    call .skip
    jmp .alias
.target:
    mov rbx, r13
    mov rdi, r13
    call str_len
    mov r12d, eax
.table:
    lea r13, [rel cmd_tab]
.row:
    lea rax, [rel cmd_tab_end]
    cmp r13, rax
    jae .none
    mov rdi, rbx
    mov esi, r12d
    mov rdx, r13
    call q_is
    test eax, eax
    jnz .found
    add r13, CMD_STRIDE
    jmp .row
.found:
    mov rax, r13
    jmp .ret
.none:
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret
.skip:
    inc r13
    cmp byte [r13 - 1], 0
    jne .skip
    ret

; menu_update: the command menu while the first word after '/' is typed; the path menu in a path command's first
; argument or an @word; none after esc until the next edit
menu_update:
    push rbx
    push r12
    push r13
    mov byte [rel g_menu], 0
    cmp byte [rel g_nomenu], 0
    jne .ret
    cmp byte [rel g_mode], MODE_PROMPT
    jne .ret
    mov r12d, [rel g_llen]
    test r12d, r12d
    jz .ret
    lea rbx, [rel g_line]
    cmp byte [rbx], '/'
    jne .at
    xor r13d, r13d                      ; the first word's end
.w:
    cmp r13d, r12d
    jae .wend
    cmp byte [rbx + r13], ' '
    je .wend
    cmp byte [rbx + r13], 10
    je .wend
    inc r13d
    jmp .w
.wend:
    cmp [rel g_cur], r13d
    ja .arg
    mov rdi, rbx
    mov esi, [rel g_cur]
    call menu_cmds
    jmp .ret
.arg:
    mov rdi, rbx
    mov esi, r13d
    call cmd_find
    test rax, rax
    jz .ret
    mov r8d, [rax + 92]
    test r8d, CF_PATH | CF_CHOICE | CF_DECIDE
    jz .ret
    lea eax, [r13 + 1]                  ; the argument starts after the blanks
    mov r13d, r8d                       ; the command's flags
.blank:
    cmp eax, r12d
    jae .argw
    cmp byte [rbx + rax], ' '
    jne .argw
    inc eax
    jmp .blank
.argw:
    mov ecx, [rel g_cur]                ; only while the cursor is in that first argument
    cmp ecx, eax
    jb .ret
    mov edx, eax
.inarg:
    cmp edx, ecx
    jae .paths
    cmp byte [rbx + rdx], ' '
    je .ret
    inc edx
    jmp .inarg
.paths:
    mov edi, eax
    test r13d, CF_CHOICE
    jnz .choices
    test r13d, CF_DECIDE
    jnz .decide
    call menu_paths
    jmp .ret
.decide:
    call menu_fws
    jmp .ret
.choices:
    call menu_models
    jmp .ret
.at:
    cmp byte [rel g_dfw], 0             ; a /decide session: the current question's keywords
    je .at2
    xor edi, edi
    call menu_dec
    jmp .ret
.at2:
    mov edi, [rel g_cur]
    call ed_wstart
    cmp eax, [rel g_cur]
    jae .ret
    cmp byte [rbx + rax], '@'
    jne .ret
    lea edi, [rax + 1]
    call menu_paths
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; menu_cmds(rdi = typed text, esi = length): the commands that begin with it
menu_cmds:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12d, esi
    xor r13d, r13d
    mov dword [rel g_mn], 0
.row:
    cmp r13d, (cmd_tab_end - cmd_tab) / CMD_STRIDE
    jae .done
    imul rdx, r13, CMD_STRIDE
    lea rax, [rel cmd_tab]
    add rdx, rax
    xor ecx, ecx
.c:
    cmp ecx, r12d
    jae .hit
    movzx eax, byte [rdx + rcx]
    test eax, eax
    jz .next
    cmp al, [rbx + rcx]
    jne .next
    inc ecx
    jmp .c
.hit:
    mov eax, [rel g_mn]
    lea rcx, [rel g_mitem]
    mov [rcx + rax*4], r13d
    inc dword [rel g_mn]
.next:
    inc r13d
    jmp .row
.done:
    mov edi, 1
    call menu_show
    pop r13
    pop r12
    pop rbx
    ret

; menu_show(edi = menu kind): open it when it has candidates, keeping a valid selection
menu_show:
    mov byte [rel g_menu], 0
    mov eax, [rel g_mn]
    test eax, eax
    jz .ret
    mov [rel g_menu], dil
    cmp [rel g_msel], eax
    jb .ret
    mov dword [rel g_msel], 0
.ret:
    ret

; menu_paths(edi = where the typed path starts; it ends at the cursor): the entries of its directory that begin
; with the typed name (any case; dot-files only when asked for), sorted
menu_paths:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    lea rbx, [rel g_line]
    mov r12d, edi
    cmp r12d, [rel g_cur]
    ja .ret
    cmp byte [rbx + r12], '"'           ; a quoted path
    jne .q
    cmp r12d, [rel g_cur]
    jae .q
    inc r12d
.q:
    mov [rel g_mword], r12d
    mov r13d, [rel g_cur]
    mov ebp, r13d                       ; the name starts after the last separator
.sep:
    cmp ebp, r12d
    jbe .split
    movzx eax, byte [rbx + rbp - 1]
    cmp eax, '/'
    je .split
%ifdef WIN64
    cmp eax, '\'
    je .split
    cmp eax, ':'
    je .split
%endif
    dec ebp
    jmp .sep
.split:
    mov eax, ebp
    sub eax, r12d
    mov [rel g_mdirn], eax
    cmp eax, 400
    ja .ret
    lea rax, [rbx + rbp]
    mov [rel g_mpre], rax
    mov eax, r13d
    sub eax, ebp
    mov [rel g_mpren], eax
    lea rsi, [rbx + r12]                ; the directory, NUL-terminated (+ "*" for FindFirstFileA)
    lea rdi, [rel g_dirpat]
    mov ecx, [rel g_mdirn]
    rep movsb
%ifdef WIN64
    mov byte [rdi], '*'
    inc rdi
%else
    cmp dword [rel g_mdirn], 0
    jne .z
    mov byte [rdi], '.'
    inc rdi
.z:
%endif
    mov byte [rdi], 0
    mov dword [rel g_mn], 0
%ifdef WIN64
    cmp qword [rel g_k_ffirst], 0
    je .sort
    CALL_ABI [rel g_k_ffirst], g_dirpat, g_dirent
    cmp rax, -1
    je .sort
    mov r14, rax
.entry:
    lea rdi, [rel g_dirent + 44]        ; cFileName
    mov esi, [rel g_dirent]             ; dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY
    and esi, 0x10
    call menu_add
    CALL_ABI [rel g_k_fnext], r14, g_dirent
    test eax, eax
    jnz .entry
    CALL_ABI [rel g_k_fclose], r14
%else
    SYS 2, g_dirpat, 0x10000, 0         ; open(dir, O_RDONLY | O_DIRECTORY)
    test rax, rax
    js .sort
    mov r14, rax
.read:
    SYS 217, r14, g_dirent, 4096        ; getdents64
    test rax, rax
    jle .close
    mov r15, rax
    xor ebp, ebp
.rec:
    cmp rbp, r15
    jae .read
    lea rdx, [rel g_dirent]
    lea rdi, [rdx + rbp + 19]           ; d_name
    xor esi, esi
    cmp byte [rdx + rbp + 18], 4        ; d_type == DT_DIR
    sete sil
    movzx eax, word [rdx + rbp + 16]    ; d_reclen
    add rbp, rax
    call menu_add
    jmp .rec
.close:
    SYS 3, r14
%endif
.sort:
    call menu_sort
    mov edi, 2
    call menu_show
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; menu_add(rdi = file name, esi = nonzero for a directory): a candidate when it begins with the typed name
menu_add:
    mov eax, [rel g_mn]
    cmp eax, MENU_MAX
    jae .ret
    cmp byte [rdi], '.'                 ; . .. and dot-files only when the typed name starts with '.'
    jne .match
    mov ecx, [rel g_mpren]
    test ecx, ecx
    jz .ret
    mov rdx, [rel g_mpre]
    cmp byte [rdx], '.'
    jne .ret
    cmp byte [rdi + 1], 0
    je .ret
    cmp word [rdi + 1], '.'
    je .ret
.match:
    mov rdx, [rel g_mpre]
    mov r8d, [rel g_mpren]
    xor ecx, ecx
.c:
    cmp ecx, r8d
    jae .take
    movzx eax, byte [rdi + rcx]
    test eax, eax
    jz .ret
    movzx r9d, byte [rdx + rcx]
    or eax, 0x20
    or r9d, 0x20
    cmp eax, r9d
    jne .ret
    inc ecx
    jmp .c
.take:
    mov eax, [rel g_mn]
    imul r8, rax, NAME_MAX
    lea r9, [rel g_mnames]
    add r8, r9
    xor ecx, ecx
.cp:
    cmp ecx, NAME_MAX - 2
    jae .end
    movzx r9d, byte [rdi + rcx]
    test r9d, r9d
    jz .end
    mov [r8 + rcx], r9b
    inc ecx
    jmp .cp
.end:
    test esi, esi
    jz .nul
    mov byte [r8 + rcx], PATH_SEP
    inc ecx
.nul:
    mov byte [r8 + rcx], 0
    lea r9, [rel g_mitem]
    mov [r9 + rax*4], eax
    inc dword [rel g_mn]
.ret:
    ret

; menu_sort: candidates by name, any case (insertion sort, MENU_MAX at most)
menu_sort:
    push rbx
    push r12
    push r13
    mov ebx, 1
.i:
    cmp ebx, [rel g_mn]
    jae .ret
    lea rax, [rel g_mitem]
    mov r12d, [rax + rbx*4]             ; the key
    lea r13, [rbx - 1]
.j:
    test r13, r13
    js .put
    lea rax, [rel g_mitem]
    mov edi, [rax + r13*4]
    mov esi, r12d
    call name_cmp
    test eax, eax
    jle .put
    lea rax, [rel g_mitem]
    mov ecx, [rax + r13*4]
    mov [rax + r13*4 + 4], ecx
    dec r13
    jmp .j
.put:
    lea rax, [rel g_mitem]
    mov [rax + r13*4 + 4], r12d
    inc ebx
    jmp .i
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; name_cmp(edi, esi = candidate indices) -> eax < 0, 0, > 0: their names compared in any case
name_cmp:
    lea rdx, [rel g_mnames]
    imul rdi, rdi, NAME_MAX
    add rdi, rdx
    imul rsi, rsi, NAME_MAX
    add rsi, rdx
.c:
    movzx eax, byte [rdi]
    movzx ecx, byte [rsi]
    lea edx, [rax - 'A']
    cmp edx, 25
    ja .a
    add eax, 32
.a:
    lea edx, [rcx - 'A']
    cmp edx, 25
    ja .b
    add ecx, 32
.b:
    sub eax, ecx
    jnz .ret
    test ecx, ecx
    jz .ret
    inc rdi
    inc rsi
    jmp .c
.ret:
    ret

; menu_accept: the selected candidate replaces what it completes - a command (+ a blank when it takes an
; argument) or a file name (+ a blank; a directory keeps the menu open on its entries)
menu_accept:
    push rbx
    push r12
    sub rsp, 8
    mov eax, [rel g_msel]
    lea rcx, [rel g_mitem]
    mov ebx, [rcx + rax*4]
    cmp byte [rel g_menu], 1
    jne .path
    imul rbx, rbx, CMD_STRIDE
    lea rax, [rel cmd_tab]
    add rbx, rax
    mov rdi, rbx
    call str_len
    mov r12d, eax
    xor edi, edi
    call ed_wright                      ; the first word's end
    mov esi, eax
    xor edi, edi
    mov rdx, rbx
    mov ecx, r12d
    call ed_replace
    cmp byte [rbx + 12], 0              ; no argument hint: done
    je .ret
    mov eax, [rel g_cur]
    cmp eax, [rel g_llen]
    jae .blank
    lea rcx, [rel g_line]
    cmp byte [rcx + rax], ' '
    jne .blank
    inc dword [rel g_cur]
    jmp .ret
.path:
    imul rbx, rbx, NAME_MAX
    lea rax, [rel g_mnames]
    add rbx, rax
    mov rdi, rbx
    call str_len
    mov r12d, eax
    mov edi, [rel g_mword]
    add edi, [rel g_mdirn]
    mov esi, [rel g_cur]
    mov rdx, rbx
    mov ecx, r12d
    call ed_replace
    cmp byte [rbx + r12 - 1], PATH_SEP
    je .ret                             ; a directory: keep completing inside it
    mov eax, [rel g_mword]              ; a file: close its quote, then a blank
    test eax, eax
    jz .blank
    lea rcx, [rel g_line]
    cmp byte [rcx + rax - 1], '"'
    jne .blank
    mov edi, '"'
    call ed_ins
.blank:
    mov edi, ' '
    call ed_ins
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; menu_enter -> eax = 1 when the line should be submitted now: a command without a required argument runs (its
; name completed first); a file name typed in full submits; anything else is completed
menu_enter:
    push rbx
    push r12
    push r13
    mov eax, [rel g_msel]
    lea rcx, [rel g_mitem]
    mov ebx, [rcx + rax*4]
    cmp byte [rel g_menu], 1
    jne .path
    imul rbx, rbx, CMD_STRIDE
    lea rax, [rel cmd_tab]
    add rbx, rax
    call menu_accept
    xor eax, eax
    test dword [rbx + 92], CF_ARG
    setz al
    jmp .ret
.path:
    imul rbx, rbx, NAME_MAX
    lea rax, [rel g_mnames]
    add rbx, rax
    mov r12d, [rel g_mword]
    add r12d, [rel g_mdirn]             ; the typed name: [r12, cursor)
    mov r13d, [rel g_cur]
    sub r13d, r12d
    lea rdx, [rel g_line]
    add rdx, r12
    xor ecx, ecx
.c:
    cmp ecx, r13d
    jae .end
    movzx eax, byte [rbx + rcx]
    movzx r8d, byte [rdx + rcx]
    or eax, 0x20
    or r8d, 0x20
    cmp eax, r8d
    jne .complete
    inc ecx
    jmp .c
.end:
    cmp byte [rbx + rcx], 0             ; typed in full (a directory is entered instead)
    jne .complete
    mov eax, 1
    jmp .ret
.complete:
    call menu_accept
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; ---------------------------------------------------------------- engine and analysis

; tr_mark(edi = kind): an entry without text ('B' banner, 'P' preview, 'X' blank line)
tr_mark:
    xor edx, edx
    jmp tr_add

; tui_engine: S0 in two steps with a spinner - the weights' SHA-256, then the CUDA driver, context, arena, PTX JIT
; and the async weight upload; a failure leaves the engine offline (the dictionary chat still works)
tui_engine:
    push rbx
    push r12
    sub rsp, 8
    lea rsi, [rel s_t_init]
    mov edi, 'T'
    call tr_put
    lea rdi, [rel s_b_verify]
    call tui_busy
    call os_ticks_us
    mov r12, rax
    call verify_weights                 ; an error is flushed into an 'E' entry by tui_capture
    mov ebx, eax
    call os_ticks_us
    sub rax, r12
    mov [rel g_us_ver], rax
    test ebx, ebx
    jnz .offline
    mov qword [rel g_opos], 0
    lea rdi, [rel s_r_weights]
    call out_str
    mov rdi, [rel g_model_path]
    mov esi, 60
    call t_tail
    lea rdi, [rel u_dot]
    call out_str
    mov edi, [rel g_wsize]
    call out_u32
    lea rdi, [rel s_r_bytes]
    call out_str
    lea rdi, [rel g_digest]
    mov esi, 4
    call out_hex
    lea rdi, [rel s_r_ok]
    call out_str
    mov rdi, [rel g_us_ver]
    call t_ms
    mov edi, 'R'
    call tr_ingest
    lea rdi, [rel s_b_jit]
    call tui_busy
    call os_ticks_us
    mov r12, rax
    call cuda_load
    mov ebx, eax
    test ebx, ebx
    jnz .offline
    call cuda_init                      ; a CUDA error exits through os_exit (0xE3)
    call cuda_upload_weights
    call os_ticks_us
    sub rax, r12
    mov [rel g_us_jit], rax
    mov qword [rel g_opos], 0
    lea rdi, [rel s_cuda_lib]
    call out_str
    lea rdi, [rel s_r_engine]
    call out_str
    lea rdi, [rel s_pinned_t]
    lea rax, [rel s_pageable_t]
    cmp byte [rel g_pinned], 0
    cmove rdi, rax
    call out_str
    mov rdi, [rel g_us_jit]
    call t_ms
    mov edi, 'r'
    call tr_ingest
    mov byte [rel g_eng], 1
    jmp .ret
.offline:
    mov [rel g_eng_err], ebx
    lea rsi, [rel s_offline]
    mov edi, 'H'
    call tr_put
.ret:
    mov qword [rel g_busy], 0
    add rsp, 8
    pop r12
    pop rbx
    ret

; tui_analyze: S1-S3 on g_img_path, a spinner per stage; each stage's result, the preview with every ROI and one
; line per ROI go to the transcript
tui_analyze:
    push rbx
    push r12
    push r13
    cmp byte [rel g_eng], 0
    jne .go
    mov qword [rel g_opos], 0
    lea rdi, [rel s_e_offline]
    call out_str
    lea rdi, [rel g_eng_err]
    mov esi, 1
    call out_hex
    lea rdi, [rel s_e_offline2]
    call out_str
    mov edi, 'E'
    call tr_ingest
    jmp .ret
.go:
    mov qword [rel g_opos], 0
    lea rdi, [rel s_t_analyze]
    call out_str
    mov rdi, [rel g_img_path]
    mov esi, 64
    call t_tail                         ; long paths keep their file name
    mov edi, ')'
    call out_chr
    mov edi, 'T'
    call tr_ingest
    mov dword [rel g_sel], 0
    mov byte [rel g_have], 0
    mov byte [rel g_mode], MODE_PROMPT
    xor r13d, r13d                      ; S1-S3 time
    lea rdi, [rel s_b_s1]
    call tui_busy
    call os_ticks_us
    mov r12, rax
    call stage1
    mov ebx, eax
    call os_ticks_us
    sub rax, r12
    mov r12, rax
    add r13, rax
    cmp ebx, 2
    je .done                            ; input error: already an 'E' entry
    mov byte [rel g_have], 1
    call preview_stats
    mov qword [rel g_opos], 0           ; "<W>×<H> <DICOM tag | raw> → 256×256 · <modality> p=<p> · <ms>"
    mov edi, [rel g_iw]
    call out_u32
    lea rdi, [rel u_times]
    call out_str
    mov edi, [rel g_ih]
    call out_u32
    mov edi, ' '
    call out_chr
    cmp byte [rel g_dcm], 0
    je .raw
    call dcm_tag
    jmp .tagged
.raw:
    lea rdi, [rel s_raw]
    call out_str
.tagged:
    lea rdi, [rel s_r_s1]
    call out_str
    mov eax, [rel g_modality]
    shl eax, 4
    lea rdi, [rel modality_names]
    add rdi, rax
    call out_str
    lea rdi, [rel s_r_p]
    call out_str
    movss xmm0, [rel g_conf]
    call out_f3
    lea rdi, [rel u_dot]
    call out_str
    mov rdi, r12
    call t_ms
    call dcm_short_warnings
    mov edi, 'R'
    call tr_ingest
    test ebx, ebx
    jz .s2
    lea rsi, [rel s_gate_e]             ; the modality gate refused the image
    mov edi, 'E'
    call tr_put
    mov edi, 'P'
    call tr_mark
    jmp .done
.s2:
    lea rdi, [rel s_b_s2]
    call tui_busy
    call os_ticks_us
    mov r12, rax
    call stage2
    call os_ticks_us
    sub rax, r12
    mov r12, rax
    add r13, rax
    mov qword [rel g_opos], 0           ; "<n> ROI (objectness ≥ ..) · 224×224 CLAHE patches · <ms>"
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_r_s2]
    call out_str
    mov rdi, r12
    call t_ms
    mov edi, 'r'
    call tr_ingest
    lea rdi, [rel s_b_s3]
    call tui_busy
    call os_ticks_us
    mov r12, rax
    call stage3
    call os_ticks_us
    sub rax, r12
    mov r12, rax
    add r13, rax
    mov [rel g_us_run], r13
    mov qword [rel g_opos], 0           ; "DentNet-Fine batch <n> on sm_86 tensor cores · <ms>"
    lea rdi, [rel s_r_s3a]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_r_s3b]
    call out_str
    mov rdi, r12
    call t_ms
    mov edi, 'r'
    call tr_ingest
    mov byte [rel g_have], 2
    inc dword [rel g_nimg]
    mov edi, 'P'
    call tr_mark
    call roi_table
    lea rsi, [rel s_caution]
    mov edi, 'W'
    call tr_put
    lea rsi, [rel s_hint_roi]
    mov edi, 'H'
    call tr_put
.done:
    mov qword [rel g_busy], 0
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; roi_table: one line per ROI - "#k  FDI nn <tooth>  p x.xxx · n findings ≥ t, top CODE p"
roi_table:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    sub rsp, 16
    mov qword [rel g_opos], 0
    cmp dword [rel g_nroi], 0
    jne .rows
    lea rdi, [rel s_noroi_r]
    call out_str
    jmp .ingest
.rows:
    xor ebx, ebx
.k:
    cmp ebx, [rel g_nroi]
    jae .ingest
    mov edi, '#'
    call out_chr
    lea edi, [rbx + 1]
    call out_u32
    lea rdi, [rel s_tab_fdi]
    call out_str
    mov edi, ebx
    call fdi_best
    movss [rsp], xmm0
    mov r12d, eax
    mov edi, eax
    call out_u32
    mov edi, ' '
    call out_chr
    mov edi, r12d
    call fdi_name
    lea rdi, [rel s_tab_p]
    call out_str
    movss xmm0, [rsp]
    call out_f3
    lea rbp, [rel g_stage + STAGE_DOWN + OUT_PATH]
    mov eax, ebx
    shl eax, 7
    add rbp, rax                        ; its 32 probabilities
    xor r13d, r13d                      ; how many reach PATH_THRESH
    xor ecx, ecx
.cnt:
    movss xmm0, [rbp + rcx*4]
    comiss xmm0, [rel f_path]
    jb .cn
    inc r13d
.cn:
    inc ecx
    cmp ecx, 32
    jb .cnt
    mov rdi, rbp
    mov esi, -1
    call top_code
    movss [rsp + 4], xmm0
    mov r14d, eax
    lea rdi, [rel u_dot]
    call out_str
    test r13d, r13d
    jz .none
    mov edi, r13d
    call out_u32
    lea rdi, [rel s_tab_n]
    call out_str
    movss xmm0, [rel f_path]
    call out_f3
    lea rdi, [rel s_tab_top]
    jmp .top
.none:
    lea rdi, [rel s_tab_none]
    call out_str
    movss xmm0, [rel f_path]
    call out_f3
    lea rdi, [rel s_tab_high]
.top:
    call out_str
    mov edi, r14d
    call a_code_s
    mov edi, ' '
    call out_chr
    movss xmm0, [rsp + 4]
    call out_f3
    mov edi, 10
    call out_chr
    inc ebx
    jmp .k
.ingest:
    mov edi, 'r'
    call tr_ingest
    add rsp, 16
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; roi_detail(edi = roi): its findings block, worded like a chat answer
roi_detail:
    sub rsp, 8
    mov qword [rel g_opos], 0
    call chat_roi
    mov edi, 'A'
    call tr_ingest
    add rsp, 8
    ret

; tui_ask_typed: a typed question - through the external LLM with -L (blocks until it answers), else tui_ask
tui_ask_typed:
    cmp byte [rel g_brain], 0
    jne .llm
    push rbx                            ; the dictionary answer, then related DentBank passages if any score high
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    mov qword [rel g_opos], 0
    call chat_answer
    mov rdi, rbx
    mov esi, r12d
    call rf_check
    mov rdi, rbx
    mov esi, r12d
    mov edx, 2
    mov ecx, 400
    call bank_context
    mov edi, 'A'
    call tr_ingest
    add rsp, 8
    pop r12
    pop rbx
    ret
.llm:
    sub rsp, 8
    mov qword [rel g_opos], 0
    call brain_answer
    jmp tui_ask.ingest

; tui_ask(rdi = question, esi = length): its answer as an 'A' block
tui_ask:
    sub rsp, 8
    mov qword [rel g_opos], 0
    call chat_answer
.ingest:
    mov edi, 'A'
    call tr_ingest
    add rsp, 8
    ret

; parse_open_line: g_line = path [WxH] (surrounding quotes allowed) -> g_img_path, g_W / g_H;
; eax = 1 when a path is present
parse_open_line:
    lea rsi, [rel g_line]
    mov ecx, [rel g_llen]
.trim:
    test ecx, ecx
    jz .empty
    cmp byte [rsi + rcx - 1], ' '
    jne .trimmed
    dec ecx
    jmp .trim
.trimmed:
    mov byte [rsi + rcx], 0
    mov dword [rel g_W], 0
    mov dword [rel g_H], 0
    mov edx, ecx                        ; last blank-separated token "WxH"?
.space:
    dec edx
    js .path
    cmp byte [rsi + rdx], ' '
    jne .space
    lea r8, [rsi + rdx + 1]
    xor eax, eax
    xor r9d, r9d
.wdig:
    movzx r10d, byte [r8]
    sub r10d, '0'
    cmp r10d, 9
    ja .wend
    imul eax, eax, 10
    add eax, r10d
    cmp eax, 1000000
    ja .path
    inc r8
    inc r9d
    jmp .wdig
.wend:
    test r9d, r9d
    jz .path
    movzx r10d, byte [r8]
    or r10d, 0x20
    cmp r10d, 'x'
    jne .path
    inc r8
    xor r11d, r11d
    xor r9d, r9d
.hdig:
    movzx r10d, byte [r8]
    test r10d, r10d
    jz .hend
    sub r10d, '0'
    cmp r10d, 9
    ja .path
    imul r11d, r11d, 10
    add r11d, r10d
    cmp r11d, 1000000
    ja .path
    inc r8
    inc r9d
    jmp .hdig
.hend:
    test r9d, r9d
    jz .path
    test eax, eax
    jz .path
    test r11d, r11d
    jz .path
    mov [rel g_W], eax
    mov [rel g_H], r11d
    mov ecx, edx
.trim2:
    test ecx, ecx
    jz .empty
    cmp byte [rsi + rcx - 1], ' '
    jne .path
    dec ecx
    jmp .trim2
.path:
    mov byte [rsi + rcx], 0
    cmp byte [rsi], '"'
    jne .copy
    inc rsi
    dec ecx
    jz .empty
    cmp byte [rsi + rcx - 1], '"'
    jne .copy
    dec ecx
.copy:
    test ecx, ecx
    jz .empty
    lea rdi, [rel g_pathbuf]
    mov [rel g_img_path], rdi
    rep movsb
    mov byte [rdi], 0
    mov eax, 1
    ret
.empty:
    xor eax, eax
    ret

; arg_path(rdi = argument, esi = length) -> rax = it NUL-terminated in g_dirpat (surrounding quotes dropped)
arg_path:
    cmp esi, 500
    jbe .len
    mov esi, 500
.len:
    cmp esi, 2
    jb .copy
    cmp byte [rdi], '"'
    jne .copy
    cmp byte [rdi + rsi - 1], '"'
    jne .copy
    inc rdi
    sub esi, 2
.copy:
    mov ecx, esi
    mov rsi, rdi
    lea rdi, [rel g_dirpat]
    rep movsb
    mov byte [rdi], 0
    lea rax, [rel g_dirpat]
    ret

; probe_path(rdi = text, esi = length) -> eax = 1 when it names an existing file (a pasted or dropped path:
; quoted, or one word with a dot or a separator)
probe_path:
    push rbx
    xor ebx, ebx
    cmp esi, 2
    jb .ret
    cmp byte [rdi], '"'
    je .try
    xor ecx, ecx
    xor edx, edx
.c:
    cmp ecx, esi
    jae .look
    movzx eax, byte [rdi + rcx]
    cmp eax, ' '
    je .ret
    cmp eax, 10
    je .ret
    cmp eax, '.'
    je .mark
    cmp eax, '/'
    je .mark
    cmp eax, '\'
    jne .n
.mark:
    mov edx, 1
.n:
    inc ecx
    jmp .c
.look:
    test edx, edx
    jz .ret
.try:
    call arg_path
    mov rdi, rax
    call os_mmap_ro
    test rax, rax
    jz .ret
    mov rdi, rax
    mov rsi, rdx
    call os_unmap
    mov ebx, 1
.ret:
    mov eax, ebx
    pop rbx
    ret

; out_session: the session's length, "12m 3s"
out_session:
    push rbx
    call os_ticks_us
    sub rax, [rel g_t0]
    xor edx, edx
    mov ecx, 1000000
    div rcx
    xor edx, edx
    mov ecx, 60
    div rcx
    mov ebx, edx
    mov edi, eax
    call out_u32
    lea rdi, [rel s_min]
    call out_str
    mov edi, ebx
    call out_u32
    lea rdi, [rel s_sec]
    call out_str
    pop rbx
    ret

; u_pad(rdi = string, esi = columns): the string, then blanks to that width (unclipped, UTF-8 aware)
u_pad:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    call vis_width
    sub r12d, eax
    mov rdi, rbx
    call out_str
.b:
    test r12d, r12d
    jle .ret
    mov edi, ' '
    call out_chr
    dec r12d
    jmp .b
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; exp_prefix(edi = kind): an exported entry's plain prefix (kind_tab's without its colours; a blank line before
; a new block)
exp_prefix:
    push rbx
    cmp edi, 'P'
    je .pv
    cmp edi, 'B'
    je .bn
    lea rbx, [rel kind_tab]
.find:
    movzx eax, byte [rbx]
    test eax, eax
    jz .ret
    cmp eax, edi
    je .found
    add rbx, 6
    jmp .find
.found:
    test byte [rbx + 1], 1
    jz .pfx
    mov edi, 10
    call out_chr
.pfx:
    lea rdx, [rel kstr]
    movzx eax, word [rbx + 2]
    lea rdi, [rdx + rax]
    cmp byte [rdi], 27
    jne .out
.sgr:
    inc rdi
    cmp byte [rdi - 1], 'm'
    jne .sgr
.out:
    call out_str
    jmp .ret
.pv:
    lea rdi, [rel s_x_preview]
    call out_str
    jmp .ret
.bn:
    lea rdi, [rel s_x_banner]
    call out_str
.ret:
    pop rbx
    ret

; ---------------------------------------------------------------- commands: rdi = argument, esi = its length
cmd_base:

cmd_help:
    push rbx
    push r12
    sub rsp, 8
    mov qword [rel g_opos], 0
    lea rdi, [rel s_help_cmds]
    call out_str
    mov edi, 10
    call out_chr
    lea rbx, [rel cmd_tab]
.c:
    lea rax, [rel cmd_tab_end]
    cmp rbx, rax
    jae .keys
    lea rdi, [rel s_2sp]
    call out_str
    mov rdi, rbx
    mov esi, 10
    call t_pad
    lea rdi, [rbx + 12]
    mov esi, 15
    call t_pad
    lea rdi, [rbx + 32]
    call out_str
    mov edi, 10
    call out_chr
    add rbx, CMD_STRIDE
    jmp .c
.keys:
    lea rdi, [rel s_help_keys]
    call out_str
    mov edi, 10
    call out_chr
    lea rbx, [rel keys_tab]
    xor r12d, r12d
.k:
    cmp byte [rbx], 0
    je .ask
    lea rdi, [rel s_2sp]
    call out_str
    mov rdi, rbx
    mov esi, 11
    call u_pad
    call .skip
    mov rdi, rbx
    mov esi, 22
    call u_pad
    call .skip
    inc r12d
    test r12d, 1
    jnz .k
    mov edi, 10
    call out_chr
    jmp .k
.ask:
    test r12d, 1
    jz .q
    mov edi, 10
    call out_chr
.q:
    lea rdi, [rel s_help_ask]
    call out_str
    mov edi, 'A'
    call tr_ingest
    add rsp, 8
    pop r12
    pop rbx
    ret
.skip:
    inc rbx
    cmp byte [rbx - 1], 0
    jne .skip
    ret

cmd_open:
    sub rsp, 8
    test esi, esi
    jz .usage
    mov ecx, esi
    mov [rel g_llen], ecx
    mov rsi, rdi
    lea rdi, [rel g_line]
    rep movsb
    mov byte [rdi], 0
    call parse_open_line
    mov dword [rel g_llen], 0
    mov dword [rel g_cur], 0
    mov byte [rel g_line], 0
    test eax, eax
    jz .usage
    call tui_analyze
    jmp .ret
.usage:
    lea rsi, [rel s_e_open]
    mov edi, 'E'
    call tr_put
.ret:
    add rsp, 8
    ret

cmd_rerun:
    sub rsp, 8
    cmp qword [rel g_img_path], 0
    je .none
    call tui_analyze
    jmp .ret
.none:
    lea rsi, [rel s_e_noimg]
    mov edi, 'E'
    call tr_put
.ret:
    add rsp, 8
    ret

cmd_roi:
    sub rsp, 8
    cmp byte [rel g_have], 2
    jne .nores
    cmp dword [rel g_nroi], 0
    je .nores
    xor eax, eax                        ; an ROI number 1..n selects it
    xor ecx, ecx
.d:
    cmp ecx, esi
    jae .num
    movzx edx, byte [rdi + rcx]
    sub edx, '0'
    cmp edx, 9
    ja .open
    imul eax, eax, 10
    add eax, edx
    cmp eax, 1000
    ja .open
    inc ecx
    jmp .d
.num:
    test eax, eax
    jz .open
    cmp eax, [rel g_nroi]
    ja .open
    dec eax
    mov [rel g_sel], eax
.open:
    mov byte [rel g_mode], MODE_ROI
    jmp .ret
.nores:
    lea rsi, [rel s_e_nores]
    mov edi, 'E'
    call tr_put
.ret:
    add rsp, 8
    ret

cmd_summary:
    lea rdi, [rel s_q_summary]
    mov esi, 7
    jmp tui_ask

cmd_codes:
    lea rdi, [rel w_codes]
    mov esi, 5
    jmp tui_ask

cmd_status:
    push rbx
    mov qword [rel g_opos], 0
    lea rdi, [rel s_st_eng]
    call out_str
    cmp byte [rel g_eng], 0
    je .off
    lea rdi, [rel s_st_ok]
    call out_str
    lea rdi, [rel s_cuda_lib]
    call out_str
    jmp .w
.off:
    lea rdi, [rel s_st_off]
    call out_str
    lea rdi, [rel g_eng_err]
    mov esi, 1
    call out_hex
.w:
    mov edi, 10
    call out_chr
    lea rdi, [rel s_st_w]
    call out_str
    mov rdi, [rel g_model_path]
    mov esi, 70
    call t_tail
    cmp qword [rel g_wsize], 0
    je .t
    lea rdi, [rel u_dot]
    call out_str
    mov edi, [rel g_wsize]
    call out_u32
    lea rdi, [rel s_r_bytes]
    call out_str
    lea rdi, [rel g_digest]
    mov esi, 8
    call out_hex
    lea rdi, [rel u_ell]
    call out_str
.t:
    mov edi, 10
    call out_chr
    lea rdi, [rel s_st_t]
    call out_str
    mov rdi, [rel g_us_ver]
    call t_ms
    lea rdi, [rel s_st_t2]
    call out_str
    mov rdi, [rel g_us_jit]
    call t_ms
    lea rdi, [rel s_st_t3]
    call out_str
    mov rdi, [rel g_us_run]
    call t_ms
    mov edi, 10
    call out_chr
    lea rdi, [rel s_st_img]
    call out_str
    cmp byte [rel g_have], 0
    jne .img
    lea rdi, [rel s_st_none]
    call out_str
    jmp .thr
.img:
    mov rdi, [rel g_img_path]
    mov esi, 60
    call t_tail
    lea rdi, [rel u_dot]
    call out_str
    mov edi, [rel g_iw]
    call out_u32
    lea rdi, [rel u_times]
    call out_str
    mov edi, [rel g_ih]
    call out_u32
    lea rdi, [rel u_dot]
    call out_str
    mov eax, [rel g_modality]
    shl eax, 4
    lea rdi, [rel modality_names]
    add rdi, rax
    call out_str
    lea rdi, [rel s_r_p]
    call out_str
    movss xmm0, [rel g_conf]
    call out_f3
    cmp byte [rel g_have], 2
    jne .thr
    lea rdi, [rel u_dot]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_roi_n]
    call out_str
.thr:
    mov edi, 10
    call out_chr
    lea rdi, [rel s_st_thr]
    call out_str
    mov edi, 10
    call out_chr
    lea rdi, [rel s_st_term]
    call out_str
    mov edi, [rel g_tcols]
    call out_u32
    lea rdi, [rel u_times]
    call out_str
    mov edi, [rel g_trows]
    call out_u32
    lea rdi, [rel s_st_vt]
    cmp byte [rel g_isterm], 0
    jne .vt
    lea rdi, [rel s_st_pipe]
.vt:
    call out_str
    call out_session
    mov edi, 'A'
    call tr_ingest
    pop rbx
    ret

cmd_dicom:
    sub rsp, 8
    cmp byte [rel g_have], 0
    jne .chk
    lea rsi, [rel s_e_noimg]
    mov edi, 'E'
    call tr_put
    jmp .ret
.chk:
    cmp byte [rel g_dcm], 0
    jne .rep
    lea rsi, [rel s_s_notdcm]
    mov edi, 'S'
    call tr_put
    jmp .ret
.rep:
    mov qword [rel g_opos], 0
    call dcm_report
    mov edi, 'A'
    call tr_ingest
.ret:
    add rsp, 8
    ret

cmd_tsv:
    push rbx
    cmp byte [rel g_have], 2
    jne .nores
    lea rbx, [rel s_def_tsv]
    test esi, esi
    jz .write
    call arg_path
    mov rbx, rax
.write:
    mov qword [rel g_opos], 0
    call emit_tsv
    mov rdi, rbx
    lea rsi, [rel g_obuf]
    mov rdx, [rel g_opos]
    call os_write_file
    mov qword [rel g_opos], 0
    test eax, eax
    jnz .fail
    lea rdi, [rel s_s_wrote]
    call out_str
    mov edi, [rel g_rows]
    call out_u32
    lea rdi, [rel s_s_tsvrows]
    call out_str
    mov rdi, rbx
    call out_str
    mov edi, 'S'
    call tr_ingest
    jmp .ret
.fail:
    lea rdi, [rel s_e_write]
    call out_str
    mov rdi, rbx
    call out_str
    mov edi, 'E'
    call tr_ingest
    jmp .ret
.nores:
    lea rsi, [rel s_e_nores]
    mov edi, 'E'
    call tr_put
.ret:
    pop rbx
    ret

cmd_export:
    push rbx
    push r12
    push r13
    lea rbx, [rel s_def_export]
    test esi, esi
    jz .build
    call arg_path
    mov rbx, rax
.build:
    mov qword [rel g_opos], 0
    lea r12, [rel g_tr]
    mov r13d, [rel g_trlen]
    add r13, r12
.e:
    cmp r12, r13
    jae .write
    movzx edi, byte [r12]
    inc r12
    call exp_prefix
    mov rdi, r12
    xor esi, esi
.eol:
    cmp byte [rdi + rsi], 10
    je .text
    inc esi
    jmp .eol
.text:
    lea r12, [rdi + rsi + 1]
    call out_mem
    mov edi, 10
    call out_chr
    jmp .e
.write:
    mov rdi, rbx
    lea rsi, [rel g_obuf]
    mov rdx, [rel g_opos]
    call os_write_file
    mov qword [rel g_opos], 0
    lea rdi, [rel s_s_export]
    mov r12d, 'S'
    test eax, eax
    jz .msg
    lea rdi, [rel s_e_write]
    mov r12d, 'E'
.msg:
    call out_str
    mov rdi, rbx
    call out_str
    mov edi, r12d
    call tr_ingest
    pop r13
    pop r12
    pop rbx
    ret

cmd_clear:
    sub rsp, 8
    mov dword [rel g_trlen], 0
    mov dword [rel g_trshown], 0
    mov byte [rel g_clr], 2
    mov edi, 'B'
    call tr_mark
    lea rsi, [rel s_s_cleared]
    mov edi, 'S'
    call tr_put
    add rsp, 8
    ret

cmd_quit:
    mov byte [rel g_quit], 1
    ret

; ---------------------------------------------------------------- input dispatch

; tui_submit: the input is echoed and remembered, then run as a command, opened as an image (@path, or a pasted /
; dropped existing file) or asked
tui_submit:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    sub rsp, 16
    lea rbx, [rel g_line]
    xor r12d, r12d
    mov r13d, [rel g_llen]
.lead:
    cmp r12d, r13d
    jae .empty
    movzx eax, byte [rbx + r12]
    cmp eax, ' '
    je .l1
    cmp eax, 10
    jne .trail
.l1:
    inc r12d
    jmp .lead
.trail:
    movzx eax, byte [rbx + r13 - 1]
    cmp eax, ' '
    je .t1
    cmp eax, 10
    jne .copy
.t1:
    dec r13d
    jmp .trail
.copy:
    lea rsi, [rbx + r12]
    lea rdi, [rel g_sub]
    mov ecx, r13d
    sub ecx, r12d
    mov r14d, ecx
    rep movsb
    mov byte [rdi], 0
    mov dword [rel g_llen], 0           ; a fresh input
    mov dword [rel g_cur], 0
    mov byte [rel g_line], 0
    mov dword [rel g_hpos], -1
    mov byte [rel g_menu], 0
    mov byte [rel g_nomenu], 0
    cmp dword [rel g_sub], '/key'       ; an API key stays out of the history and the transcript
    jne .hist
    cmp r14d, 4
    je .key
    cmp byte [rel g_sub + 4], ' '
    jne .hist
.key:
    lea rsi, [rel s_key_echo]
    mov edi, 'U'
    call tr_put
    lea rdi, [rel g_sub + 4]
    lea esi, [r14 - 4]
    call cmd_key
    jmp .ret
.hist:
    lea rdi, [rel g_sub]
    mov esi, r14d
    call hist_add
    lea rbx, [rel g_sub]                ; echo: 'U', then 'u' for further lines
    xor r12d, r12d
    mov ebp, 'U'
.echo:
    mov r13d, r12d
.eol:
    cmp r13d, r14d
    jae .eline
    cmp byte [rbx + r13], 10
    je .eline
    inc r13d
    jmp .eol
.eline:
    mov edi, ebp
    lea rsi, [rbx + r12]
    mov edx, r13d
    sub edx, r12d
    call tr_add
    mov ebp, 'u'
    lea r12d, [r13 + 1]
    cmp r12d, r14d
    jb .echo
    movzx eax, byte [rbx]
    cmp eax, '/'
    je .cmd
    cmp byte [rel g_dfw], 0             ; a /decide session takes the line as its answer
    je .nodec
    mov rdi, rbx
    mov esi, r14d
    call dec_typed
    jmp .ret
.nodec:
    movzx eax, byte [rbx]
    cmp eax, '@'
    je .at
    mov rdi, rbx
    mov esi, r14d
    call probe_path
    test eax, eax
    jnz .open_all
    inc dword [rel g_nask]
    mov rdi, rbx
    mov esi, r14d
    call tui_ask_typed
    jmp .ret
.at:
    lea rdi, [rbx + 1]
    lea esi, [r14 - 1]
    call cmd_open
    jmp .ret
.open_all:
    mov rdi, rbx
    mov esi, r14d
    call cmd_open
    jmp .ret
.cmd:
    xor r12d, r12d                      ; the command word
.cw:
    cmp r12d, r14d
    jae .cfind
    movzx eax, byte [rbx + r12]
    cmp eax, ' '
    je .cfind
    cmp eax, 10
    je .cfind
    inc r12d
    jmp .cw
.cfind:
    mov rdi, rbx
    mov esi, r12d
    call cmd_find
    test rax, rax
    jz .unknown
    mov r13, rax
    mov eax, r12d                       ; its argument starts after the blanks
.ab:
    cmp eax, r14d
    jae .run
    movzx ecx, byte [rbx + rax]
    cmp ecx, ' '
    je .ab1
    cmp ecx, 10
    jne .run
.ab1:
    inc eax
    jmp .ab
.run:
    lea rdi, [rbx + rax]
    mov esi, r14d
    sub esi, eax
    lea rcx, [rel cmd_base]
    mov eax, [r13 + 88]
    add rax, rcx
    call rax
    jmp .ret
.unknown:
    mov rdi, rbx                        ; an absolute Linux path is no command
    mov esi, r14d
    call probe_path
    test eax, eax
    jnz .open_all
    mov qword [rel g_opos], 0
    lea rdi, [rel s_e_unknown]
    call out_str
    mov rdi, rbx
    mov esi, r12d
    call out_mem
    lea rdi, [rel s_e_unknown2]
    call out_str
    mov edi, 'E'
    call tr_ingest
    jmp .ret
.empty:
    mov dword [rel g_llen], 0
    mov dword [rel g_cur], 0
.ret:
    add rsp, 16
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; prompt_key(edi = key): the input box's keys
prompt_key:
    push rbx
    push r12
    sub rsp, 8
    mov ebx, edi
    mov qword [rel g_flash], 0
    cmp ebx, 3
    je .ctrlc
    mov byte [rel g_armed], 0
    cmp byte [rel g_panel], 0
    je .keys
    mov byte [rel g_panel], 0           ; any key closes the panel; esc and ? only that
    cmp ebx, KEY_ESC
    je .ret
    cmp ebx, '?'
    je .ret
.keys:
    cmp ebx, KEY_ENTER
    je .enter
    cmp ebx, KEY_NL
    je .nl
    cmp ebx, KEY_TAB
    je .tab
    cmp ebx, KEY_STAB
    je .browser
    cmp ebx, KEY_UP
    je .up
    cmp ebx, KEY_DOWN
    je .down
    cmp ebx, 16                         ; ctrl+p
    je .hprev
    cmp ebx, 14                         ; ctrl+n
    je .hnext
    cmp ebx, KEY_LEFT
    je .left
    cmp ebx, 2                          ; ctrl+b
    je .left
    cmp ebx, KEY_RIGHT
    je .right
    cmp ebx, 6                          ; ctrl+f
    je .right
    cmp ebx, KEY_HOME
    je .home
    cmp ebx, 1                          ; ctrl+a
    je .home
    cmp ebx, KEY_END
    je .end
    cmp ebx, 5                          ; ctrl+e
    je .end
    cmp ebx, KEY_WLEFT
    je .wleft
    cmp ebx, KEY_WRIGHT
    je .wright
    cmp ebx, KEY_BS
    je .bs
    cmp ebx, KEY_DEL
    je .del
    cmp ebx, 4                          ; ctrl+d
    je .ctrld
    cmp ebx, 23                         ; ctrl+w
    je .wbs
    cmp ebx, KEY_WBS
    je .wbs
    cmp ebx, KEY_WDEL
    je .wdel
    cmp ebx, 21                         ; ctrl+u
    je .kstart
    cmp ebx, 11                         ; ctrl+k
    je .kend
    cmp ebx, 25                         ; ctrl+y
    je .yank
    cmp ebx, 12                         ; ctrl+l
    je .cls
    cmp ebx, 18                         ; ctrl+r
    je .search
    cmp ebx, KEY_ESC
    je .esc
    cmp ebx, '?'
    jne .print
    cmp dword [rel g_llen], 0
    jne .print
    cmp byte [rel g_dfw], 0             ; in a /decide session '?' is an answer (unknown)
    jne .print
    mov byte [rel g_panel], 1
    jmp .ret
.print:
    cmp ebx, 32
    jb .ret
    cmp ebx, 126
    ja .ret
    mov edi, ebx
    call ed_ins
    jmp .edited
.ctrlc:
    cmp dword [rel g_llen], 0
    je .arm
    mov byte [rel g_armed], 0
    xor esi, esi
    call ed_set
    jmp .edited
.arm:
    cmp byte [rel g_armed], 0
    jne .quit
    mov byte [rel g_armed], 1
    jmp .ret
.ctrld:
    cmp dword [rel g_llen], 0
    jne .del
.quit:
    mov byte [rel g_quit], 1
    jmp .ret
.enter:
    cmp byte [rel g_menu], 0
    je .enter2
    call menu_enter
    test eax, eax
    jz .edited
    jmp .submit
.enter2:
    mov eax, [rel g_cur]                ; "\" + enter at the end of a question: a line break
    test eax, eax
    jz .submit
    cmp eax, [rel g_llen]
    jne .submit
    lea rcx, [rel g_line]
    cmp byte [rcx], '/'
    je .submit
    cmp byte [rcx + rax - 1], '\'
    jne .submit
    lea edi, [rax - 1]
    mov esi, eax
    mov byte [rel g_tmp1], 10
    lea rdx, [rel g_tmp1]
    mov ecx, 1
    call ed_replace
    jmp .edited
.submit:
    call tui_submit
    jmp .edited
.nl:
    mov edi, 10
    call ed_ins
    jmp .edited
.tab:
    cmp byte [rel g_menu], 0
    jne .accept
    mov byte [rel g_nomenu], 0
    call menu_update
    cmp byte [rel g_menu], 0
    je .ret
    cmp dword [rel g_mn], 1
    jne .ret
.accept:
    call menu_accept
    jmp .edited
.browser:
    cmp byte [rel g_have], 2
    jne .nobrowser
    cmp dword [rel g_nroi], 0
    je .nobrowser
    mov byte [rel g_mode], MODE_ROI
    jmp .ret
.nobrowser:
    lea rax, [rel s_e_nores]
    mov [rel g_flash], rax
    jmp .ret
.up:
    cmp byte [rel g_menu], 0
    je .up2
    mov eax, [rel g_msel]
    test eax, eax
    jnz .u1
    mov eax, [rel g_mn]
.u1:
    dec eax
    mov [rel g_msel], eax
    jmp .ret
.up2:
    mov edi, -1
    call ed_vert
    test eax, eax
    jnz .moved
.hprev:
    call hist_prev
    mov byte [rel g_nomenu], 1
    jmp .moved
.down:
    cmp byte [rel g_menu], 0
    je .down2
    mov eax, [rel g_msel]
    inc eax
    cmp eax, [rel g_mn]
    jb .d1
    xor eax, eax
.d1:
    mov [rel g_msel], eax
    jmp .ret
.down2:
    mov edi, 1
    call ed_vert
    test eax, eax
    jnz .moved
.hnext:
    call hist_next
    mov byte [rel g_nomenu], 1
    jmp .moved
.left:
    cmp dword [rel g_cur], 0
    je .ret
    dec dword [rel g_cur]
    jmp .moved
.right:
    mov eax, [rel g_cur]
    cmp eax, [rel g_llen]
    jae .ret
    inc dword [rel g_cur]
    jmp .moved
.home:
    mov edi, [rel g_cur]
    call ed_lstart
    mov [rel g_cur], eax
    jmp .moved
.end:
    mov edi, [rel g_cur]
    call ed_lend
    mov [rel g_cur], eax
    jmp .moved
.wleft:
    mov edi, [rel g_cur]
    call ed_wleft
    mov [rel g_cur], eax
    jmp .moved
.wright:
    mov edi, [rel g_cur]
    call ed_wright
    mov [rel g_cur], eax
    jmp .moved
.bs:
    mov eax, [rel g_cur]
    test eax, eax
    jz .ret
    lea edi, [rax - 1]
    mov esi, eax
    xor ecx, ecx
    call ed_replace
    jmp .edited
.del:
    mov eax, [rel g_cur]
    cmp eax, [rel g_llen]
    jae .ret
    mov edi, eax
    lea esi, [rax + 1]
    xor ecx, ecx
    call ed_replace
    jmp .edited
.wbs:
    mov edi, [rel g_cur]
    call ed_wleft
    mov edi, eax
    mov esi, [rel g_cur]
    call ed_kill
    jmp .edited
.wdel:
    mov edi, [rel g_cur]
    call ed_wright
    mov esi, eax
    mov edi, [rel g_cur]
    call ed_kill
    jmp .edited
.kstart:
    mov edi, [rel g_cur]
    call ed_lstart
    mov edi, eax
    mov esi, [rel g_cur]
    call ed_kill
    jmp .edited
.kend:
    mov edi, [rel g_cur]
    call ed_lend
    mov esi, eax
    cmp eax, [rel g_cur]                ; at a line's end: the line break goes
    jne .kend2
    cmp eax, [rel g_llen]
    jae .kend2
    inc esi
.kend2:
    mov edi, [rel g_cur]
    call ed_kill
    jmp .edited
.yank:
    mov edi, [rel g_cur]
    mov esi, edi
    lea rdx, [rel g_kill]
    mov ecx, [rel g_killn]
    call ed_replace
    jmp .edited
.cls:
    mov byte [rel g_clr], 1
    jmp .ret
.search:
    mov byte [rel g_mode], MODE_SEARCH
    mov dword [rel g_sqn], 0
    mov edi, [rel g_histn]
    call hist_find
    jmp .ret
.esc:
    cmp byte [rel g_menu], 0
    je .esc2
    mov byte [rel g_nomenu], 1
    mov byte [rel g_menu], 0
    jmp .ret
.esc2:
    cmp dword [rel g_llen], 0
    je .ret
    xor esi, esi
    call ed_set
.edited:
    mov byte [rel g_nomenu], 0
.moved:
    call menu_update
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; roi_key(edi = key): the ROI browser's keys
roi_key:
    push rbx
    mov ebx, edi
    mov eax, [rel g_sel]
    cmp ebx, KEY_UP
    je .prev
    cmp ebx, KEY_LEFT
    je .prev
    cmp ebx, 'k'
    je .prev
    cmp ebx, 'h'
    je .prev
    cmp ebx, 16
    je .prev
    cmp ebx, KEY_DOWN
    je .next
    cmp ebx, KEY_RIGHT
    je .next
    cmp ebx, 'j'
    je .next
    cmp ebx, 'l'
    je .next
    cmp ebx, 14
    je .next
    cmp ebx, KEY_TAB
    je .next
    cmp ebx, KEY_HOME
    je .first
    cmp ebx, KEY_END
    je .last
    cmp ebx, KEY_ENTER
    je .print
    cmp ebx, KEY_ESC
    je .close
    cmp ebx, 'q'
    je .close
    cmp ebx, KEY_STAB
    je .close
    cmp ebx, 3
    je .close
    lea ecx, [rbx - '1']                ; 1..n: that ROI
    cmp ecx, [rel g_nroi]
    jae .ret
    mov [rel g_sel], ecx
    jmp .ret
.prev:
    test eax, eax
    jz .ret
    dec eax
    mov [rel g_sel], eax
    jmp .ret
.next:
    inc eax
    cmp eax, [rel g_nroi]
    jae .ret
    mov [rel g_sel], eax
    jmp .ret
.first:
    mov dword [rel g_sel], 0
    jmp .ret
.last:
    mov eax, [rel g_nroi]
    dec eax
    mov [rel g_sel], eax
    jmp .ret
.print:
    mov byte [rel g_mode], MODE_PROMPT
    mov edi, [rel g_sel]
    call roi_detail
    jmp .ret
.close:
    mov byte [rel g_mode], MODE_PROMPT
.ret:
    pop rbx
    ret

; search_key(edi = key): ctrl+r history search - typing narrows it, ctrl+r goes older, enter or a movement key
; takes the match into the input, esc / ctrl+g / ctrl+c cancel
search_key:
    push rbx
    mov ebx, edi
    cmp ebx, 18
    je .older
    cmp ebx, KEY_BS
    je .bs
    cmp ebx, KEY_ESC
    je .cancel
    cmp ebx, 7
    je .cancel
    cmp ebx, 3
    je .cancel
    cmp ebx, 32
    jb .accept
    cmp ebx, 126
    ja .accept
    mov eax, [rel g_sqn]
    cmp eax, SQ_MAX
    jae .ret
    lea rcx, [rel g_sq]
    mov [rcx + rax], bl
    inc dword [rel g_sqn]
    mov edi, [rel g_histn]
    call hist_find
    jmp .ret
.bs:
    cmp dword [rel g_sqn], 0
    je .ret
    dec dword [rel g_sqn]
    mov edi, [rel g_histn]
    call hist_find
    jmp .ret
.older:
    mov edi, [rel g_shit]
    cmp edi, -1
    je .ret
    mov ebx, edi
    call hist_find
    cmp dword [rel g_shit], -1
    jne .ret
    mov [rel g_shit], ebx               ; nothing older: stay on this one
    jmp .ret
.accept:
    mov edi, [rel g_shit]
    cmp edi, -1
    je .cancel
    mov dword [rel g_hpos], -1
    call hist_load
    mov byte [rel g_nomenu], 1
.cancel:
    mov byte [rel g_mode], MODE_PROMPT
.ret:
    pop rbx
    ret

; tui_main -> eax = exit status: 0, or S0's when the engine stayed offline
tui_main:
    push rbx
    push r12
    push r13
    call os_ticks_us
    mov [rel g_t0], rax
    mov dword [rel g_hpos], -1
    mov dword [rel g_shit], -1
    mov dword [rel g_hl], -1
    movss xmm0, [rel f_path]            ; PATH_THRESH x 1000 for the highlighter
    mulss xmm0, [rel f_1000]
    cvtss2si eax, xmm0
    mov [rel g_thr], eax
    call tui_enter
    mov edi, 'B'
    call tr_mark
    lea rsi, [rel s_tip1]
    mov edi, 'H'
    call tr_put
    lea rsi, [rel s_tip2]
    mov edi, 'h'
    call tr_put
    call llm_tui_start
    lea rsi, [rel s_caution]
    mov edi, 'W'
    call tr_put
    call tui_engine
    cmp qword [rel g_img_path], 0
    je .loop
    cmp byte [rel g_eng], 0
    je .loop
    call tui_analyze
.loop:
    cmp byte [rel g_quit], 0
    jne .quit
    call tui_frame
    call tui_key
    cmp eax, -1
    je .quit
    test eax, eax
    jz .loop
    mov edi, eax
    movzx eax, byte [rel g_mode]
    cmp eax, MODE_ROI
    je .roi
    cmp eax, MODE_SEARCH
    je .search
    call prompt_key
    jmp .loop
.roi:
    call roi_key
    jmp .loop
.search:
    call search_key
    jmp .loop
.quit:
    cmp byte [rel g_eng], 0
    je .bye
    call cuda_shutdown
.bye:
    mov edi, 'X'
    call tr_mark
    mov qword [rel g_opos], 0           ; "dentasm · 2 images analysed · 5 questions · 3m 12s"
    lea rdi, [rel s_bye]
    call out_str
    mov edi, [rel g_nimg]
    call out_u32
    lea rdi, [rel s_bye_img]
    call out_str
    mov edi, [rel g_nask]
    call out_u32
    lea rdi, [rel s_bye_q]
    call out_str
    call out_session
    mov edi, 'H'
    call tr_ingest
    mov byte [rel g_final], 1
    mov byte [rel g_mode], MODE_PROMPT
    call tui_frame
    call tui_leave
    mov eax, [rel g_eng_err]
    pop r13
    pop r12
    pop rbx
    ret
