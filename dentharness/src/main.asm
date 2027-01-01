; main.asm - dentasm entry: _start, CLI / stdin ingestion, SHA-256 weight verification, exit.
; Single translation unit:  nasm -f win64 -DWIN64 -I. -Isrc src/main.asm   (or -f elf64 -DLINUX64)
bits 64
default rel

%define OBUF_SIZE   1048576             ; one full TUI frame (truecolor preview) fits
%define MAX_ARGS    64
%define MAX_Q       16                  ; -q questions per run
%define EXE_PATH_MAX 4096               ; longest executable path used to locate the default weights

%include "config.inc"
%include "os_abi.inc"
%include "dict_dental.inc"

SEC_RODATA
ptx_src:        incbin "src/kernels_sm86.ptx"
                db 0
dnet_sha256:    db DNET_SHA256
s_default_model: db "dentnet_v1.dnet", 0
s_usage:
    db "usage: dentasm [-i] [-L] [-q question]... [-m weights.dnet] [-x out.raw] [-W width -H height] [image | -]", 10
    db "  image: DICOM (native Explicit/Implicit VR Little Endian, grayscale) or 16-bit little-endian", 10
    db "  grayscale raw, read from stdin when omitted or '-'; raw squares need no -W/-H.", 10
    db "  TSV findings -> stdout, progress -> stderr.", 10
    db "  -i: interactive UI, also started by dentasm alone on a terminal (/help and ? inside it)", 10
    db "  -q: answer a question from the dictionary and the image's findings: '# Q' / '# A' lines after", 10
    db "      the TSV (repeatable; with no image argument only the dictionary is consulted; -q help)", 10
    db "  -L: questions (-q, the TUI chat) go to an external LLM that reasons with the harness as tools.", 10
    db "      The URL picks the format: .../chat/completions (Ollama, llama.cpp, LM Studio, vLLM, OpenAI) or", 10
    db "      .../messages (Claude). Settings: /model in the TUI (saved to dentasm.llm), DENT_LLM_URL,", 10
    db "      DENT_LLM_MODEL; key: /key, ANTHROPIC_API_KEY or OPENAI_API_KEY. Questions and findings leave", 10
    db "      this machine unless the server is local.", 10
    db "  -x: write the 16-bit presentation image the model sees (after the DICOM pipeline) and exit", 10
    db "  -g: DentLM (dentasm's own model, trained on dental-journal abstracts) writes on a title and exits", 10
    db "  -t: print DentLM's token ids for a text and exit", 10
    db "  -D: a deterministic decision table and exit: -D 'pulp cold=lingering spontaneous=yes ...' (AAE pulpal +", 10
    db "      apical diagnosis) or -D 'perio cal=5+ ...' (2017 AAP/EFP stage, grade, extent); missing answers give", 10
    db "      the set of results still possible (Laya-style abstain / route review)", 10
    db "  -b: search DentBank, the preloaded dental reference bank (dentbank.dbk, built from knowledge/dentbank by", 10
    db "      tools/dentbank.py): best passages with article, section, path and review status", 10
    db "  -c: DentLM ranks options: -c 'question | option | option ...' (calibrated probabilities, set, route)", 10
    db "  exit: 0 ok, 1 unreadable radiograph, 2 usage/input, 0xE0 weights unreadable,", 10
    db "        0xE1 weights SHA-256 mismatch, 0xE2 no CUDA driver, 0xE3 CUDA error, 0xE4 CPU lacks AVX2,", 10
    db "        0xE5 DentLM model unreadable, 0xE6 DentLM SHA-256 mismatch", 10, 0
s_err_cpu:      db "# ERR: CPU_LACKS_AVX2_F16C_BMI2", 10, 0
s_err_weights:  db "# ERR: WEIGHTS_UNREADABLE ", 0
s_err_sha:      db "# ERR: WEIGHTS_SHA256_MISMATCH", 10, 0
s_err_image:    db "# ERR: IMAGE_UNREADABLE", 10, 0
s_err_size:     db "# ERR: IMAGE_SIZE (need W*H*2 bytes, W,H >= 2; pass -W/-H for non-square)", 10, 0
s_err_big:      db "# ERR: IMAGE_TOO_LARGE for stdin", 10, 0
s_err_export:   db "# ERR: EXPORT_WRITE_FAILED", 10, 0

SEC_BSS
g_obuf:         resb OBUF_SIZE          ; output buffer (stdout TSV or one stderr line at a time)
g_opos:         resq 1
g_tmp:          resb 16
g_model_path:   resq 1
g_model_buf:    resb EXE_PATH_MAX + 64  ; <dir above the executable>/dentnet_v1.dnet
g_img_path:     resq 1                  ; 0 = stdin
g_W:            resd 1                  ; -W / -H (0 = infer)
g_H:            resd 1
g_iw:           resd 1                  ; validated image size
g_ih:           resd 1
g_wptr:         resq 1                  ; mmap'd .dnet
g_wsize:        resq 1
g_iptr:         resq 1                  ; 16-bit pixels: mapped raw file, stdin buffer or decoded DICOM
g_isize:        resq 1
g_mptr:         resq 1                  ; the file mapping itself (what gets unmapped)
g_msize:        resq 1
g_img_mapped:   resq 1
g_export_path:  resq 1                  ; -x
g_gen_title:    resq 1                  ; -g
g_tok_text:     resq 1                  ; -t
g_dec_arg:      resq 1                  ; -D
g_ch_arg:       resq 1                  ; -c
g_bank_arg:     resq 1                  ; -b
g_qv:           resq MAX_Q              ; -q questions
g_nq:           resd 1
g_stdin_req:    resb 1                  ; "-" given
g_digest:       resb 32
alignb 64
g_stdin_buf:    resb MAX_STDIN_BYTES + 4096

section .text
global _start
_start:
%ifdef WIN64
    sub rsp, 8                          ; Win64 entry: rsp = 8 (mod 16)
%else
    mov rdi, rsp                        ; argc, argv[], envp[] on the initial stack; rsp = 0 (mod 16)
%endif
    call os_init
    call cpu_check
    test eax, eax
    jnz .cpu_ok
    lea rdi, [rel s_err_cpu]
    call out_str
    mov edi, 1
    call out_flush
    mov edi, 0xE4
    call os_exit
.cpu_ok:
    call parse_args
    cmp eax, -1
    jne .exit
    cmp qword [rel g_export_path], 0
    jne .export
    mov rdi, [rel g_dec_arg]
    test rdi, rdi
    jnz .decide
    mov rdi, [rel g_ch_arg]
    test rdi, rdi
    jnz .choose
    mov rdi, [rel g_bank_arg]
    test rdi, rdi
    jnz .bank
    mov rdi, [rel g_tok_text]
    test rdi, rdi
    jnz .tokens
    mov rdi, [rel g_gen_title]
    test rdi, rdi
    jnz .generate
    cmp byte [rel g_tui_req], 0
    jne .tui
    cmp qword [rel g_argc], 1           ; no arguments on a terminal: the interactive UI
    jne .args
    call tui_is_term
    test eax, eax
    jnz .tui
.args:
    cmp dword [rel g_nq], 0             ; questions and no image: dictionary answers, no stdin, no GPU
    je .run
    cmp qword [rel g_img_path], 0
    jne .run
    cmp byte [rel g_stdin_req], 0
    jne .run
    call chat_cli
    xor eax, eax
    jmp .done
.run:
    call agent_run
    jmp .done
.export:
    call export_pixels
    jmp .done
.tokens:
    call llm_cli_tokens
    jmp .done
.decide:
    call dec_cli
    jmp .done
.choose:
    call ch_cli
    jmp .done
.bank:
    call bank_cli
    jmp .done
.generate:
    call llm_cli_generate
    jmp .done
.tui:
    call tui_main
.done:
    mov ebx, eax
    call release_views
    mov eax, ebx
.exit:
    mov edi, eax
    call os_exit

; cpu_check -> eax = 1 when AVX2, F16C, BMI1/BMI2 and OS-enabled YMM state are present
cpu_check:
    push rbx
    mov eax, 1
    xor ecx, ecx
    cpuid
    and ecx, (1 << 27) | (1 << 28) | (1 << 29)          ; OSXSAVE, AVX, F16C
    cmp ecx, (1 << 27) | (1 << 28) | (1 << 29)
    jne .no
    xor ecx, ecx
    xgetbv
    and eax, 6
    cmp eax, 6                                          ; XMM + YMM state enabled by the OS
    jne .no
    mov eax, 7
    xor ecx, ecx
    cpuid
    and ebx, (1 << 3) | (1 << 5) | (1 << 8)             ; BMI1, AVX2, BMI2
    cmp ebx, (1 << 3) | (1 << 5) | (1 << 8)
    jne .no
    mov eax, 1
    pop rbx
    ret
.no:
    xor eax, eax
    pop rbx
    ret

; parse_args -> eax = -1 to run, else an exit status (0 after -h, 2 on a usage error)
parse_args:
    push rbx
    push r12
    push r13
    lea rax, [rel s_default_model]
    mov [rel g_model_path], rax
    mov rbx, [rel g_argv]
    mov r12, [rel g_argc]
    mov r13d, 1
.next:
    cmp r13, r12
    jae .run
    mov rdi, [rbx + r13*8]
    inc r13
    cmp byte [rdi], '-'
    jne .path
    movzx eax, byte [rdi + 1]
    test eax, eax
    jz .stdin                           ; "-" = stdin
    cmp byte [rdi + 2], 0
    jne .usage
    cmp eax, 'h'
    je .help
    cmp eax, 'i'
    je .interactive
    cmp eax, 'L'
    je .llm
    cmp r13, r12                        ; remaining options take a value
    jae .usage
    mov rsi, [rbx + r13*8]
    inc r13
    cmp eax, 'm'
    je .model
    cmp eax, 'x'
    je .export
    cmp eax, 'g'
    je .gen
    cmp eax, 't'
    je .tok
    cmp eax, 'D'
    je .dec
    cmp eax, 'c'
    je .ch
    cmp eax, 'b'
    je .bk
    cmp eax, 'q'
    je .query
    cmp eax, 'W'
    je .width
    cmp eax, 'H'
    jne .usage
    mov rdi, rsi
    call parse_u32
    test eax, eax
    jle .usage
    mov [rel g_H], eax
    jmp .next
.width:
    mov rdi, rsi
    call parse_u32
    test eax, eax
    jle .usage
    mov [rel g_W], eax
    jmp .next
.model:
    mov [rel g_model_path], rsi
    jmp .next
.interactive:
    mov byte [rel g_tui_req], 1
    jmp .next
.llm:
    mov byte [rel g_brain], 1
    jmp .next
.export:
    mov [rel g_export_path], rsi
    jmp .next
.gen:
    mov [rel g_gen_title], rsi
    jmp .next
.tok:
    mov [rel g_tok_text], rsi
    jmp .next
.dec:
    mov [rel g_dec_arg], rsi
    jmp .next
.ch:
    mov [rel g_ch_arg], rsi
    jmp .next
.bk:
    mov [rel g_bank_arg], rsi
    jmp .next
.query:
    mov eax, [rel g_nq]
    cmp eax, MAX_Q
    jae .usage
    lea rcx, [rel g_qv]
    mov [rcx + rax*8], rsi
    inc dword [rel g_nq]
    jmp .next
.stdin:
    mov qword [rel g_img_path], 0
    mov byte [rel g_stdin_req], 1
    jmp .next
.path:
    mov [rel g_img_path], rdi
    jmp .next
.run:
    mov eax, -1
    jmp .ret
.help:
    call print_usage
    xor eax, eax
    jmp .ret
.usage:
    call print_usage
    mov eax, 2
.ret:
    pop r13
    pop r12
    pop rbx
    ret

print_usage:
    sub rsp, 8
    lea rdi, [rel s_usage]
    call out_str
    mov edi, 2
    call out_flush
    add rsp, 8
    ret

; parse_u32(rdi = decimal string) -> eax = value (<= 1000000) or -1
parse_u32:
    xor eax, eax
    xor ecx, ecx
.digit:
    movzx edx, byte [rdi]
    test edx, edx
    jz .end
    sub edx, '0'
    cmp edx, 9
    ja .bad
    imul eax, eax, 10
    add eax, edx
    cmp eax, 1000000
    ja .bad
    inc rdi
    inc ecx
    jmp .digit
.end:
    test ecx, ecx
    jz .bad
    ret
.bad:
    mov eax, -1
    ret

; read_input -> eax = 0 (g_iptr, g_iw, g_ih valid) or 2 on an input error
read_input:
    push rbx
    push r12
    push r13
    mov byte [rel g_dcm], 0
    mov rdi, [rel g_img_path]
    test rdi, rdi
    jz .stdin
    OS_MMAP_RO rdi
    test rax, rax
    jz .unreadable
    mov [rel g_iptr], rax
    mov [rel g_isize], rdx
    mov [rel g_mptr], rax
    mov [rel g_msize], rdx
    mov qword [rel g_img_mapped], 1
    jmp .loaded
.stdin:
    lea rbx, [rel g_stdin_buf]
    xor r12d, r12d
.read:
    mov rsi, MAX_STDIN_BYTES + 4096
    sub rsi, r12
    jz .too_big
    lea rdi, [rbx + r12]
    call os_read
    test rax, rax
    jz .eof
    add r12, rax
    jmp .read
.eof:
    cmp r12, MAX_STDIN_BYTES
    ja .too_big
    mov [rel g_iptr], rbx
    mov [rel g_isize], r12
.loaded:
    mov rax, [rel g_isize]              ; DICOM Part 10 ("DICM" after the 128-byte preamble)?
    cmp rax, 132
    jb .dims
    mov rdi, [rel g_iptr]
    cmp dword [rdi + 128], 0x4D434944
    jne .dims
    mov rsi, rax
    call dcm_decode
    jmp .ret
.dims:
    mov rax, [rel g_isize]
    test al, 1
    jnz .bad_size
    shr rax, 1                          ; pixels
    jz .bad_size
    cmp rax, 0x3FFFFFFF
    ja .bad_size
    mov r12, rax
    mov ecx, [rel g_W]
    mov r8d, [rel g_H]
    test ecx, ecx
    jnz .have_w
    test r8d, r8d
    jnz .w_from_h
    cvtsi2sd xmm0, rax                  ; square: side = round(sqrt(pixels)), verified below
    sqrtsd xmm0, xmm0
    cvtsd2si rcx, xmm0
    mov r8, rcx
    jmp .check
.w_from_h:
    xor edx, edx
    div r8
    mov rcx, rax
    jmp .check
.have_w:
    test r8d, r8d
    jnz .check
    xor edx, edx
    div rcx
    mov r8, rax
.check:
    cmp rcx, 2
    jb .bad_size
    cmp r8, 2
    jb .bad_size
    mov rax, rcx
    imul rax, r8
    cmp rax, r12
    jne .bad_size
    mov [rel g_iw], ecx
    mov [rel g_ih], r8d
    xor eax, eax
    jmp .ret
.unreadable:
    lea rdi, [rel s_err_image]
    jmp .fail
.too_big:
    lea rdi, [rel s_err_big]
    jmp .fail
.bad_size:
    lea rdi, [rel s_err_size]
.fail:
    call out_str
    mov edi, 1
    call out_flush
    mov eax, 2
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; exe_sibling(rdi = file name, rsi = buffer of EXE_PATH_MAX + 64 bytes) -> eax = 1 when the buffer holds
; <directory above the executable>/name (build/dentasm[.exe] -> the repo root that holds the model files)
exe_sibling:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12, rsi
    mov rdi, rsi
    mov esi, EXE_PATH_MAX
    call os_exe_path
    mov ecx, 2                          ; cut the file name, then its directory
.up:
    dec rax
    js .no                              ; no such separator (or no executable path)
    cmp byte [r12 + rax], '/'
%ifdef WIN64
    je .sep
    cmp byte [r12 + rax], '\'
%endif
    jne .up
.sep:
    dec ecx
    jnz .up
    lea rdi, [r12 + rax + 1]
.copy:
    mov al, [rbx]
    mov [rdi], al
    inc rbx
    inc rdi
    test al, al
    jnz .copy
    mov eax, 1
    jmp .ret
.no:
    xor eax, eax
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; verify_weights -> eax = 0, 0xE0 (unreadable / not this build's .dnet layout), 0xE1 (SHA-256 mismatch)
verify_weights:
    push rbx
    push r12
    push r13
    OS_MMAP_RO [rel g_model_path]
    test rax, rax
    jnz .mapped
    lea rax, [rel s_default_model]      ; no -m and not in the working directory: try the directory above
    cmp [rel g_model_path], rax         ; the executable's (build/dentasm[.exe] -> the repo root)
    jne .unreadable
    lea rdi, [rel s_default_model]
    lea rsi, [rel g_model_buf]
    call exe_sibling
    test eax, eax
    jz .unreadable
    lea rax, [rel g_model_buf]
    mov [rel g_model_path], rax         ; errors below name the file actually tried
    OS_MMAP_RO rax
    test rax, rax
    jz .unreadable
.mapped:
    mov rbx, rax
    mov r12, rdx
    mov [rel g_wptr], rax
    mov [rel g_wsize], rdx
    cmp r12, 64 + 32 * DNET_NUM_TENSORS
    jb .unreadable
    cmp dword [rbx], 0x54454E44
    jne .unreadable
    cmp dword [rbx + 4], 1
    jne .unreadable
    cmp dword [rbx + 8], DNET_NUM_TENSORS
    jne .unreadable
    lea rax, [r12 + 255]                ; weights + activation buffers must fit the arena
    and rax, -256
    add rax, 2 * BUF_XY_BYTES + BUF_E_BYTES + BUF_D_BYTES + BUF_OUT_BYTES
    cmp rax, VRAM_ARENA_BYTES
    ja .unreadable
    lea rdi, [rbx + 64]                 ; SHA-256(offset 64..EOF) vs. the digest compiled in
    lea rsi, [r12 - 64]
    lea rdx, [rel g_digest]
    call sha256
    lea rsi, [rel g_digest]
    lea rdi, [rel dnet_sha256]
    mov ecx, 32
    repe cmpsb
    jne .mismatch
    xor eax, eax
    jmp .ret
.mismatch:
    lea rdi, [rel s_err_sha]
    call out_str
    mov edi, 1
    call out_flush
    mov eax, 0xE1
    jmp .ret
.unreadable:
    lea rdi, [rel s_err_weights]
    call out_str
    mov rdi, [rel g_model_path]
    call out_str
    mov edi, 10
    call out_chr
    mov edi, 1
    call out_flush
    mov eax, 0xE0
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; export_pixels -> eax = exit status: decode the input (raw or DICOM) and write its 16-bit presentation
; pixels (what DentNet sees before resampling) to the -x path; "W H" goes to stderr
export_pixels:
    sub rsp, 8
    call read_input
    test eax, eax
    jnz .ret
    mov rdi, [rel g_export_path]
    mov rsi, [rel g_iptr]
    mov eax, [rel g_iw]
    imul eax, [rel g_ih]
    lea rdx, [rax + rax]
    call os_write_file
    test eax, eax
    jnz .fail
    mov edi, [rel g_iw]
    call out_u32
    mov edi, ' '
    call out_chr
    mov edi, [rel g_ih]
    call out_u32
    mov edi, 10
    call out_chr
    mov edi, 2
    call out_flush
    xor eax, eax
    jmp .ret
.fail:
    lea rdi, [rel s_err_export]
    call out_str
    mov edi, 1
    call out_flush
    mov eax, 2
.ret:
    add rsp, 8
    ret

; release_views: unmap the weights and the image file (stdin data lives in .bss)
release_views:
    sub rsp, 8
    mov rdi, [rel g_wptr]
    test rdi, rdi
    jz .image
    mov rsi, [rel g_wsize]
    call os_unmap
.image:
    cmp qword [rel g_img_mapped], 0
    je .ret
    mov rdi, [rel g_mptr]
    mov rsi, [rel g_msize]
    call os_unmap
.ret:
    add rsp, 8
    ret

; ---- buffered output: build text with out_*, then out_flush(fd) writes it to stdout (1) / stderr (2)

; out_mem(rdi = ptr, rsi = len): append (silently truncates at OBUF_SIZE)
out_mem:
    mov rax, [rel g_opos]
    mov rcx, OBUF_SIZE
    sub rcx, rax
    cmp rsi, rcx
    cmova rsi, rcx
    lea rdx, [rel g_obuf]
    add rdx, rax
    add rax, rsi
    mov [rel g_opos], rax
    mov rcx, rsi
    mov rsi, rdi
    mov rdi, rdx
    rep movsb
    ret

; out_str(rdi = NUL-terminated string)
out_str:
    mov rsi, rdi
.len:
    cmp byte [rsi], 0
    je .go
    inc rsi
    jmp .len
.go:
    sub rsi, rdi
    jmp out_mem

; out_chr(edi = byte)
out_chr:
    mov rax, [rel g_opos]
    cmp rax, OBUF_SIZE
    jae .full
    lea rdx, [rel g_obuf]
    mov [rdx + rax], dil
    inc rax
    mov [rel g_opos], rax
.full:
    ret

; out_u32(edi = value): decimal
out_u32:
    sub rsp, 24
    mov eax, edi
    lea rsi, [rsp + 16]
    mov ecx, 10
.digit:
    xor edx, edx
    div ecx
    add dl, '0'
    dec rsi
    mov [rsi], dl
    test eax, eax
    jnz .digit
    mov rdi, rsi
    lea rsi, [rsp + 16]
    sub rsi, rdi
    call out_mem
    add rsp, 24
    ret

; out_f3(xmm0 = value): fixed point with 3 decimals, negatives clamp to 0.000
out_f3:
    push rbx
    xorps xmm1, xmm1
    maxss xmm0, xmm1
    mulss xmm0, [rel f_1000]
    cvtss2si eax, xmm0                  ; round half to even
    xor edx, edx
    mov ecx, 1000
    div ecx
    mov ebx, edx
    mov edi, eax
    call out_u32
    mov edi, '.'
    call out_chr
    lea r8, [rel g_tmp]
    mov eax, ebx
    mov ecx, 10
    xor edx, edx
    div ecx
    add dl, '0'
    mov [r8 + 2], dl
    xor edx, edx
    div ecx
    add dl, '0'
    mov [r8 + 1], dl
    add al, '0'
    mov [r8], al
    mov rdi, r8
    mov esi, 3
    call out_mem
    pop rbx
    ret

; out_flush(edi = 1 | 2); while the TUI owns the screen the text becomes its message line instead
out_flush:
    cmp byte [rel g_tui], 0
    jne tui_capture
    push rbx
    lea rsi, [rel g_obuf]
    mov rdx, [rel g_opos]
    call os_write
    mov qword [rel g_opos], 0
    pop rbx
    ret

%include "sha256_avx2.asm"
%include "cuda_drv.asm"
%include "llm.asm"
%include "agent.asm"
%include "dicom.asm"
%include "tui.asm"
%include "chat.asm"
%include "brain.asm"
%include "decide.asm"
%include "bank.asm"
