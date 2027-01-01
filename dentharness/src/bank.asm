; bank.asm - DentBank, the preloaded dental reference bank: tools/dentbank.py turns knowledge/dentbank into
; dentbank.dbk, a BM25 passage index; dentasm maps it, checks its SHA-256 against config.inc and ranks passages for a
; query with no language model: same tokenizer as dentbank.py, an FNV-1a hash table of terms, precomputed posting
; weights summed in f32. Every passage shows its article, section, path and review status: DentBank articles are
; AI-drafted educational summaries, none clinician-signed-off unless the index says so.
; Used by: the TUI (/bank, and related passages after a dictionary answer), the CLI (-b), and the LLM (its system
; prompt gets the best passages for the question; the dentbank_search tool).

%define BK_MAXP     65536               ; passages the accumulator holds
%define BK_TOP      8
%define BK_AUTO     8.0                 ; least score for passages added to a chat answer unasked

SEC_RODATA
dbk_sha256:     db DBK_SHA256
s_default_bank: db "dentbank.dbk", 0
f_bk_auto:      dd BK_AUTO
s_bk_hdr1:      db "DentBank: ", 0
s_bk_hdr2:      db " articles, ", 0
s_bk_hdr3:      db " passages (", 0
s_bk_hdr4:      db ", built ", 0
s_bk_hdr5:      db "); AI-drafted educational summaries, ", 0
s_bk_hdr6:      db " clinician-signed-off: verify against each article's cited sources.", 0
s_bk_rel:       db "Related DentBank reading (AI-drafted, not clinician-reviewed):", 0
s_bk_none:      db "DentBank: nothing matches.", 0
s_bk_err:       db "DentBank unavailable: dentbank.dbk missing, not built for this dentasm (python tools/dentbank.py "
                db "build, then rebuild) or changed since", 0
s_bk_dash:      db " - ", 0
s_bk_ind:       db "    ", 0
s_bk_sc:        db "  score ", 0
s_bk_ell:       db " ...", 0
s_bk_rv:        db "unverified", 0, "source-referenced", 0, "source-linked", 0, "clinician-signed-off", 0
s_bk_semi:      db "; ", 0

SEC_BSS
bk_state:       resb 1                  ; 0 not tried, 1 ready, 2 unavailable
bk_ptr:         resq 1
bk_size:        resq 1
bk_np:          resd 1                  ; passages, slots
bk_ns:          resd 1
bk_po:          resq 1                  ; section pointers
bk_so:          resq 1
bk_to:          resq 1
bk_qo:          resq 1
bk_xo:          resq 1
bk_n:           resd 1                  ; results
bk_top:         resd BK_TOP
bk_ts:          resd BK_TOP
bk_tok:         resb 48
bk_digest:      resb 32
bk_path:        resb EXE_PATH_MAX + 64
alignb 64
bk_acc:         resd BK_MAXP

section .text

; bank_open -> eax = 0 when the index is mapped and verified (tried once)
bank_open:
    movzx eax, byte [rel bk_state]
    cmp eax, 1
    je .ok
    test eax, eax
    jnz .fail
    push rbx
    push r12
    push r13
    mov byte [rel bk_state], 2
    OS_MMAP_RO s_default_bank           ; the working directory, else beside the weights
    test rax, rax
    jnz .mapped
    lea rdi, [rel s_default_bank]
    lea rsi, [rel bk_path]
    call exe_sibling
    test eax, eax
    jz .done
    OS_MMAP_RO bk_path
    test rax, rax
    jz .done
.mapped:
    mov rbx, rax
    mov r12, rdx
    mov [rel bk_ptr], rax
    mov [rel bk_size], rdx
    cmp r12, 512
    jb .done
    cmp dword [rbx], 0x314B4244         ; "DBK1"
    jne .done
    cmp dword [rbx + 4], 1
    jne .done
    cmp [rbx + 80], r12                 ; recorded size
    jne .done
    mov eax, [rbx + 8]
    test eax, eax
    jz .done
    cmp eax, BK_MAXP
    ja .done
    mov [rel bk_np], eax
    mov eax, [rbx + 16]
    mov [rel bk_ns], eax
    lea rdi, [rbx + 256]                ; SHA-256(256..EOF) vs. the digest compiled in
    lea rsi, [r12 - 256]
    lea rdx, [rel bk_digest]
    call sha256
    lea rsi, [rel bk_digest]
    lea rdi, [rel dbk_sha256]
    mov ecx, 32
    repe cmpsb
    jne .done
    mov rax, [rbx + 40]
    add rax, rbx
    mov [rel bk_po], rax
    mov rax, [rbx + 48]
    add rax, rbx
    mov [rel bk_so], rax
    mov rax, [rbx + 56]
    add rax, rbx
    mov [rel bk_to], rax
    mov rax, [rbx + 64]
    add rax, rbx
    mov [rel bk_qo], rax
    mov rax, [rbx + 72]
    add rax, rbx
    mov [rel bk_xo], rax
    mov byte [rel bk_state], 1
.done:
    pop r13
    pop r12
    pop rbx
    movzx eax, byte [rel bk_state]
    cmp eax, 1
    jne .fail
.ok:
    xor eax, eax
    ret
.fail:
    mov eax, 1
    ret

; bk_alnum(eax = byte) -> CF... : ZF clear (jnz) when an ASCII letter or digit
bk_alnum:
    push rax
    lea ecx, [rax - '0']
    cmp ecx, 9
    jbe .yes
    or eax, 0x20
    sub eax, 'a'
    cmp eax, 25
    jbe .yes
    pop rax
    xor ecx, ecx                        ; ZF set
    ret
.yes:
    pop rax
    or ecx, 1                           ; ZF clear
    ret

; bank_search(rdi = query, esi = length) -> eax = passages found (at most BK_TOP), bk_top / bk_ts best first
bank_search:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    lea rdi, [rel bk_acc]
    xor eax, eax
    mov ecx, [rel bk_np]
    rep stosd
    xor r13d, r13d                      ; position
.scan:
    cmp r13d, r12d
    jae .rank
    movzx eax, byte [rbx + r13]
    call bk_alnum
    jnz .tok
    inc r13d
    jmp .scan
.tok:
    xor r14d, r14d                      ; token bytes (lower case) into bk_tok, at most 33 kept
    lea r15, [rel bk_tok]
.tc:
    cmp r13d, r12d
    jae .tend
    movzx eax, byte [rbx + r13]
    call bk_alnum
    jnz .take
    cmp eax, '.'                        ; '.' followed by a digit stays
    jne .tend
    lea ecx, [r13 + 1]
    cmp ecx, r12d
    jae .tend
    movzx ecx, byte [rbx + rcx]
    sub ecx, '0'
    cmp ecx, 9
    ja .tend
.take:
    lea ecx, [rax - 'A']
    cmp ecx, 25
    ja .lc
    add eax, 32
.lc:
    cmp r14d, 33
    jae .skipc
    mov [r15 + r14], al
.skipc:
    inc r14d
    inc r13d
    jmp .tc
.tend:
    cmp r14d, 33
    ja .scan                            ; too long even after the plural
    cmp r14d, 4                         ; plural: words longer than 4 ending in 's' but not 'ss'
    jbe .len
    cmp byte [r15 + r14 - 1], 's'
    jne .len
    cmp byte [r15 + r14 - 2], 's'
    je .len
    dec r14d
.len:
    cmp r14d, 32
    ja .scan                            ; over 32 bytes: not indexed
.look:
    mov edx, 0x811C9DC5                 ; FNV-1a 32
    xor ecx, ecx
.h:
    cmp ecx, r14d
    jae .hd
    movzx eax, byte [r15 + rcx]
    xor edx, eax
    imul edx, edx, 0x01000193
    inc ecx
    jmp .h
.hd:
    mov ebp, [rel bk_ns]
    dec ebp
    and edx, ebp
.probe:
    mov rax, [rel bk_so]
    mov eax, [rax + rdx*4]
    cmp eax, -1
    je .scan                            ; not in the bank
    mov r8, [rel bk_to]
    shl rax, 4
    add r8, rax                         ; term record
    cmp [r8 + 4], r14d
    jne .next
    mov r9d, [r8]
    add r9, [rel bk_xo]
    xor ecx, ecx
.cmp:
    cmp ecx, r14d
    jae .hit
    mov al, [r9 + rcx]
    cmp al, [r15 + rcx]
    jne .next
    inc ecx
    jmp .cmp
.next:
    inc edx
    and edx, ebp
    jmp .probe
.hit:
    mov ecx, [r8 + 8]                   ; postings: add each weight to its passage
    mov r9d, [r8 + 12]
    mov r10, [rel bk_qo]
    lea r10, [r10 + rcx*8]
    lea r11, [rel bk_acc]
.p:
    test r9d, r9d
    jz .scan
    mov eax, [r10]
    movss xmm0, [r11 + rax*4]
    addss xmm0, [r10 + 4]
    movss [r11 + rax*4], xmm0
    add r10, 8
    dec r9d
    jmp .p
.rank:
    xor r12d, r12d                      ; results
.pick:
    cmp r12d, BK_TOP
    jae .ret
    lea r11, [rel bk_acc]
    xorps xmm0, xmm0                    ; best so far (must be > 0)
    mov edx, -1
    xor ecx, ecx
.s:
    cmp ecx, [rel bk_np]
    jae .chosen
    movss xmm1, [r11 + rcx*4]
    comiss xmm1, xmm0
    jbe .sn                             ; strictly greater: ties keep the lower passage
    movss xmm0, xmm1
    mov edx, ecx
.sn:
    inc ecx
    jmp .s
.chosen:
    cmp edx, -1
    je .ret
    lea rax, [rel bk_top]
    mov [rax + r12*4], edx
    lea rax, [rel bk_ts]
    movss [rax + r12*4], xmm0
    mov dword [r11 + rdx*4], 0xBF800000 ; -1: taken
    inc r12d
    jmp .pick
.ret:
    mov [rel bk_n], r12d
    mov eax, r12d
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; bk_str(rdi = passage record, esi = field byte offset of (offset, length)) -> rax = text, edx = length
bk_str:
    mov eax, [rdi + rsi]
    mov edx, [rdi + rsi + 4]
    add rax, [rel bk_xo]
    ret

; bank_header: "DentBank: N articles, M passages (source, built date); ... K clinician-signed-off ..."
bank_header:
    push rbx
    mov rbx, [rel bk_ptr]
    call a_line
    lea rdi, [rel s_bk_hdr1]
    call out_str
    mov edi, [rbx + 24]
    call out_u32
    lea rdi, [rel s_bk_hdr2]
    call out_str
    mov edi, [rbx + 8]
    call out_u32
    lea rdi, [rel s_bk_hdr3]
    call out_str
    lea rdi, [rbx + 104]
    call out_str
    lea rdi, [rel s_bk_hdr4]
    call out_str
    lea rdi, [rbx + 88]
    call out_str
    lea rdi, [rel s_bk_hdr5]
    call out_str
    mov edi, [rbx + 28]
    call out_u32
    lea rdi, [rel s_bk_hdr6]
    call out_str
    call a_end
    pop rbx
    ret

; bank_print(edi = rank 0.., esi = excerpt bytes): "[n] title - section  score s", "    path; review", excerpt lines
bank_print:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov r14d, edi
    mov r15d, esi
    lea rax, [rel bk_top]
    mov eax, [rax + r14*4]
    shl rax, 5
    add rax, [rel bk_po]
    mov rbx, rax                        ; passage record
    call a_line
    mov edi, '['
    call out_chr
    lea edi, [r14 + 1]
    call out_u32
    mov edi, ']'
    call out_chr
    mov edi, ' '
    call out_chr
    mov rdi, rbx
    mov esi, 8                          ; title
    call bk_str
    mov rdi, rax
    mov esi, edx
    call out_mem
    lea rdi, [rel s_bk_dash]
    call out_str
    mov rdi, rbx
    mov esi, 16                         ; section
    call bk_str
    mov rdi, rax
    mov esi, edx
    call out_mem
    lea rdi, [rel s_bk_sc]
    call out_str
    lea rax, [rel bk_ts]
    movss xmm0, [rax + r14*4]
    call out_f3
    call a_end
    call a_line
    lea rdi, [rel s_bk_ind]
    call out_str
    mov eax, [rbx + 24]                 ; path (u16 length)
    add rax, [rel bk_xo]
    movzx esi, word [rbx + 28]
    mov rdi, rax
    call out_mem
    lea rdi, [rel s_bk_semi]
    call out_str
    lea rdi, [rel s_bk_rv]
    movzx esi, byte [rbx + 30]
    cmp esi, 3
    jbe .rv
    xor esi, esi
.rv:
    call nth
    mov rdi, rax
    call out_str
    call a_end
    mov rdi, rbx                        ; excerpt: up to r15 bytes, cut at a blank, line by line
    xor esi, esi
    call bk_str
    mov r12, rax
    mov r13d, edx
    xor ebp, ebp                        ; 1: cut short
    cmp r13d, r15d
    jbe .lines
    mov r13d, r15d
    mov ebp, 1
.back:
    cmp r13d, 1
    jbe .lines
    movzx eax, byte [r12 + r13]
    cmp eax, ' '
    je .lines
    cmp eax, 10
    je .lines
    dec r13d
    jmp .back
.lines:
    xor r14d, r14d                      ; line start
.line:
    cmp r14d, r13d
    jae .end
    mov ecx, r14d
.eol:
    cmp ecx, r13d
    jae .got
    cmp byte [r12 + rcx], 10
    je .got
    inc ecx
    jmp .eol
.got:
    mov [rsp], ecx
    cmp ecx, r14d                       ; blank lines are dropped
    je .nextl
    call a_line
    lea rdi, [rel s_bk_ind]
    call out_str
    lea rdi, [r12 + r14]
    mov esi, [rsp]
    sub esi, r14d
    call out_mem
    mov ecx, [rsp]
    cmp ecx, r13d
    jb .eolx
    test ebp, ebp
    jz .eolx
    lea rdi, [rel s_bk_ell]
    call out_str
.eolx:
    call a_end
.nextl:
    mov r14d, [rsp]
    inc r14d
    jmp .line
.end:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; bank_answer(rdi = query, esi = length, edx = passages, ecx = excerpt bytes): the header and the best passages
; (or why there are none)
bank_answer:
    push rbx
    push r12
    push r13
    push r14
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    mov r13d, edx
    mov r14d, ecx
    call bank_open
    test eax, eax
    jz .open
    lea rdi, [rel s_bk_err]
    call a_text
    jmp .ret
.open:
    call bank_header
    mov rdi, rbx
    mov esi, r12d
    call bank_search
    test eax, eax
    jnz .some
    lea rdi, [rel s_bk_none]
    call a_text
    jmp .ret
.some:
    cmp eax, r13d
    cmovb r13d, eax
    xor ebx, ebx
.p:
    cmp ebx, r13d
    jae .ret
    mov edi, ebx
    mov esi, r14d
    call bank_print
    inc ebx
    jmp .p
.ret:
    add rsp, 8
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; bank_context(rdi = question, esi = length, edx = passages, ecx = excerpt bytes): the best passages scoring at least
; BK_AUTO under a "related reading" line; nothing at all when the bank is missing or nothing scores that high
bank_context:
    push rbx
    push r12
    push r13
    push r14
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    mov r13d, edx
    mov r14d, ecx
    call bank_open
    test eax, eax
    jnz .ret
    mov rdi, rbx
    mov esi, r12d
    call bank_search
    xor ebx, ebx                        ; passages above the bar (best first, so a prefix)
.c:
    cmp ebx, eax
    jae .counted
    cmp ebx, r13d
    jae .counted
    lea rcx, [rel bk_ts]
    movss xmm0, [rcx + rbx*4]
    comiss xmm0, [rel f_bk_auto]
    jb .counted
    inc ebx
    jmp .c
.counted:
    test ebx, ebx
    jz .ret
    mov r13d, ebx
    lea rdi, [rel s_bk_rel]
    call a_text
    xor ebx, ebx
.p:
    cmp ebx, r13d
    jae .ret
    mov edi, ebx
    mov esi, r14d
    call bank_print
    inc ebx
    jmp .p
.ret:
    add rsp, 8
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; cmd_bank(rdi = query, esi = length): /bank in the TUI
cmd_bank:
    sub rsp, 8
    mov qword [rel g_opos], 0
    mov edx, 5
    mov ecx, 600
    call bank_answer
    mov edi, 'A'
    call tr_ingest
    add rsp, 8
    ret

; bank_cli(rdi = query) -> eax = exit status: -b on stdout (2 when the bank is unavailable)
bank_cli:
    push rbx
    mov qword [rel g_cpfx], 0
    mov rbx, rdi
    call str_len
    mov esi, eax
    mov rdi, rbx
    mov edx, 5
    mov ecx, 600
    call bank_answer
    mov edi, 1
    call out_flush
    movzx eax, byte [rel bk_state]
    cmp eax, 1
    setne al
    add eax, eax
    pop rbx
    ret
