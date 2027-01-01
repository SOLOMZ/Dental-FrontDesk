; llm.asm - DentLM: dentasm's own language model. tools/dentlm.py trains it from scratch (no downloaded weights) on
; abstracts from the MEDLINE dental journals; this runs the exported .dlm on the sm_86 engine with kernels_llm.ptx.
; The file is mmap'd, checked against the SHA-256 compiled into config.inc and uploaded whole into one VRAM arena
; (a tensor's device address = arena + its file offset), followed by the KV cache and the activation buffers.
; Tokenizer: dentlm.py's PRE split, then byte-level BPE through the merge hash table. Generation: batched prefill,
; then greedy decoding with a repetition penalty (once per distinct token of the last LM_WIN). The prose it writes
; is literature-style, never a verified fact: the TUI labels it and keeps the dictionary answer above it.

%define DLM_MAGIC   0x314D4C44
%define LM_TMAX     64                  ; tokens per forward pass (prefill chunks)
%define LM_IDS      4096                ; prompt + generated ids kept
%define LM_VMAX     65536               ; largest vocabulary
%define LM_WIN      64                  ; repetition-penalty window
%define LM_PIECE    256                 ; bytes of one pre-token
%define L_SLOTS     13                  ; tensor table entries per layer (see dentlm.py export)
%define LM_TITLE    1024                ; prompt title bytes
%define LM_GEN      160                 ; tokens DentLM writes at most

SEC_RODATA
llm_ptx:        incbin "src/kernels_llm.ptx"
                db 0
dlm_sha256:     db DLM_SHA256
s_default_lm:   db "dentlm_v1.dlm", 0
lm_knames:      db "k_lm_qmm", 0, "k_lm_q8mv", 0, "k_lm_embed", 0, "k_lm_rmsnorm", 0, "k_lm_rope", 0
                db "k_lm_attn", 0, "k_lm_swiglu", 0, 0
s_lm_err:       db "# ERR: DENTLM_UNREADABLE ", 0
s_lm_sha:       db "# ERR: DENTLM_SHA256_MISMATCH (export it again with tools/dentlm.py, then rebuild)", 10, 0
s_lm_tok:       db "# T", 0
s_lm_gen:       db "# DentLM ", 0
s_lm_ids:       db "# ids", 0
align 4
f_pen:          dd 1.3                  ; repetition penalty

SEC_BSS
alignb 8
lm_ptr:         resq 1                  ; the mmap'd .dlm
lm_size:        resq 1
lm_path:        resq 1
lm_tab:         resq 1                  ; host pointers into the mapping
lm_voff:        resq 1
lm_vbytes:      resq 1
lm_bid:         resq 1
lm_merges:      resq 1
lm_rope_off:    resq 1
lm_mod:         resq 1
lm_fn:          resq 7                  ; qmm q8mv embed rmsnorm rope attn swiglu
lm_arena:       resq 1                  ; device: the file | KV cache | activations
lm_dkv:         resq 1
lm_dx:          resq 1
lm_dxn:         resq 1
lm_dqkv:        resq 1
lm_dao:         resq 1
lm_dgu:         resq 1
lm_dhb:         resq 1
lm_dlog:        resq 1
lm_dids:        resq 1
lm_kvl:         resq 1                  ; KV cache bytes per layer
lm_cb:          resq 1                  ; llm_generate calls it with each new token (edi = id); 0 = none
lm_L:           resd 1
lm_d:           resd 1
lm_h:           resd 1
lm_kv:          resd 1
lm_hd:          resd 1
lm_ff:          resd 1
lm_V:           resd 1
lm_ctx:         resd 1
lm_eps:         resd 1
lm_eot:         resd 1
lm_slots:       resd 1
lm_params:      resd 1
lm_docs:        resd 1
lm_T:           resd 1                  ; tokens of the forward pass in flight
lm_n:           resd 1                  ; ids in g_lm_ids
lm_state:       resb 1                  ; 0 not loaded, 1 verified, 2 resident on the GPU
alignb 16
g_lm_digest:    resb 32
g_lm_ids:       resd LM_IDS
g_lm_logits:    resd LM_VMAX
g_lm_seen:      resb LM_VMAX / 8
g_lm_piece:     resd LM_PIECE
g_lm_buf:       resb EXE_PATH_MAX + 64
g_lm_text:      resb LM_TITLE + 16

section .text

; llm_open -> eax = 0, 0xE5 (no / not a DentLM file) or 0xE6 (SHA-256 mismatch): map and verify (no GPU yet).
; The default model is dentlm_v1.dlm in the working directory, else in the directory above the executable.
llm_open:
    push rbx
    push r12
    sub rsp, 8
    cmp byte [rel lm_state], 0
    jne .ok
    lea rax, [rel s_default_lm]
    mov [rel lm_path], rax
    OS_MMAP_RO rax
    test rax, rax
    jnz .mapped
    lea rdi, [rel s_default_lm]
    lea rsi, [rel g_lm_buf]
    call exe_sibling
    test eax, eax
    jz .bad
    lea rax, [rel g_lm_buf]
    mov [rel lm_path], rax
    OS_MMAP_RO rax
    test rax, rax
    jz .bad
.mapped:
    mov rbx, rax
    mov r12, rdx
    mov [rel lm_ptr], rax
    mov [rel lm_size], rdx
    cmp r12, 4096
    jb .bad
    cmp dword [rbx], DLM_MAGIC
    jne .bad
    cmp dword [rbx + 4], 1
    jne .bad
    cmp [rbx + 112], r12                ; the size the exporter wrote
    jne .bad
    lea rdi, [rbx + 256]                ; SHA-256(256..EOF) vs. the digest compiled in
    lea rsi, [r12 - 256]
    lea rdx, [rel g_lm_digest]
    call sha256
    lea rsi, [rel g_lm_digest]
    lea rdi, [rel dlm_sha256]
    mov ecx, 32
    repe cmpsb
    jne .sha
    mov eax, [rbx + 8]
    mov [rel lm_L], eax
    mov eax, [rbx + 12]
    mov [rel lm_d], eax
    mov eax, [rbx + 16]
    mov [rel lm_h], eax
    mov eax, [rbx + 20]
    mov [rel lm_kv], eax
    mov eax, [rbx + 24]
    mov [rel lm_hd], eax
    mov eax, [rbx + 28]
    mov [rel lm_ff], eax
    mov eax, [rbx + 32]
    mov [rel lm_V], eax
    mov eax, [rbx + 36]
    mov [rel lm_ctx], eax
    mov eax, [rbx + 40]
    mov [rel lm_eps], eax
    mov eax, [rbx + 44]
    mov [rel lm_eot], eax
    mov eax, [rbx + 52]
    mov [rel lm_slots], eax
    mov eax, [rbx + 56]
    mov [rel lm_params], eax
    mov eax, [rbx + 60]
    mov [rel lm_docs], eax
    mov eax, [rel lm_d]                 ; the kernels' shape limits
    or eax, [rel lm_ff]
    test eax, 63
    jnz .bad
    mov eax, [rel lm_h]
    imul eax, [rel lm_hd]
    test eax, 63
    jnz .bad
    cmp dword [rel lm_d], 8192
    ja .bad
    mov eax, [rel lm_hd]
    test eax, 7
    jnz .bad
    cmp eax, 256
    ja .bad
    cmp dword [rel lm_V], LM_VMAX
    ja .bad
    cmp dword [rel lm_ctx], 4096
    ja .bad
    mov eax, [rel lm_h]
    xor edx, edx
    div dword [rel lm_kv]
    test edx, edx
    jnz .bad
    mov rax, [rbx + 64]
    add rax, rbx
    mov [rel lm_tab], rax
    mov rax, [rbx + 72]
    mov [rel lm_rope_off], rax
    mov rax, [rbx + 80]
    add rax, rbx
    mov [rel lm_voff], rax
    mov rax, [rbx + 88]
    add rax, rbx
    mov [rel lm_vbytes], rax
    mov rax, [rbx + 96]
    add rax, rbx
    mov [rel lm_bid], rax
    mov rax, [rbx + 104]
    add rax, rbx
    mov [rel lm_merges], rax
    mov byte [rel lm_state], 1
.ok:
    xor eax, eax
    jmp .ret
.sha:
    lea rdi, [rel s_lm_sha]
    call out_str
    mov edi, 1
    call out_flush
    mov eax, 0xE6
    jmp .ret
.bad:
    lea rdi, [rel s_lm_err]
    call out_str
    mov rdi, [rel lm_path]
    call out_str
    mov edi, 10
    call out_chr
    mov edi, 1
    call out_flush
    mov eax, 0xE5
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; lm_take(rdi = bytes) -> rax = the arena offset reserved for them (256-aligned); r15 = running total
lm_take:
    mov rax, r15
    lea r15, [r15 + rdi + 255]
    and r15, -256
    ret

; llm_gpu: the kernels module, one arena (the file, then the KV cache and activations) and the upload; after
; cuda_init. A CUDA error exits through cuda_fail like every other driver call.
llm_gpu:
    push rbx
    push r12
    push r13
    push r14
    push r15
    cmp byte [rel lm_state], 2
    je .ret
    CUCALL cuModuleLoadData, lm_mod, llm_ptx
    lea rbx, [rel lm_knames]
    lea r12, [rel lm_fn]
.fn:
    mov r13, [rel lm_mod]
    CUCALL cuModuleGetFunction, r12, r13, rbx
    add r12, 8
.skip:
    inc rbx
    cmp byte [rbx - 1], 0
    jne .skip
    cmp byte [rbx], 0
    jne .fn
    xor r15d, r15d
    mov rdi, [rel lm_size]
    call lm_take                        ; the file at offset 0
    mov eax, [rel lm_ctx]               ; KV per layer: K and V planes of ctx x kv x hd f16
    imul eax, [rel lm_kv]
    imul eax, [rel lm_hd]
    shl rax, 2
    mov [rel lm_kvl], rax
    mov ecx, [rel lm_L]
    imul rax, rcx
    mov rdi, rax
    call lm_take
    mov [rel lm_dkv], rax
    mov edi, [rel lm_d]                 ; x, xn: TMAX x d f32
    imul edi, edi, LM_TMAX * 4
    call lm_take
    mov [rel lm_dx], rax
    mov edi, [rel lm_d]
    imul edi, edi, LM_TMAX * 4
    call lm_take
    mov [rel lm_dxn], rax
    mov edi, [rel lm_kv]                ; qkv: TMAX x (h + 2 kv) hd
    shl edi, 1
    add edi, [rel lm_h]
    imul edi, [rel lm_hd]
    imul edi, edi, LM_TMAX * 4
    call lm_take
    mov [rel lm_dqkv], rax
    mov edi, [rel lm_h]                 ; attention out: TMAX x h hd
    imul edi, [rel lm_hd]
    imul edi, edi, LM_TMAX * 4
    call lm_take
    mov [rel lm_dao], rax
    mov edi, [rel lm_ff]                ; gate | up: TMAX x 2 ff
    imul edi, edi, LM_TMAX * 8
    call lm_take
    mov [rel lm_dgu], rax
    mov edi, [rel lm_ff]
    imul edi, edi, LM_TMAX * 4
    call lm_take
    mov [rel lm_dhb], rax
    mov edi, [rel lm_V]                 ; logits
    shl edi, 2
    call lm_take
    mov [rel lm_dlog], rax
    mov edi, LM_TMAX * 4
    call lm_take
    mov [rel lm_dids], rax
    CUCALL cuMemAlloc_v2, lm_arena, r15
    mov rax, [rel lm_arena]             ; offsets -> device addresses
    add [rel lm_dkv], rax
    add [rel lm_dx], rax
    add [rel lm_dxn], rax
    add [rel lm_dqkv], rax
    add [rel lm_dao], rax
    add [rel lm_dgu], rax
    add [rel lm_dhb], rax
    add [rel lm_dlog], rax
    add [rel lm_dids], rax
    CUCALL cuMemcpyHtoDAsync_v2, [rel lm_arena], [rel lm_ptr], [rel lm_size], [rel cu_s_xfer]
    CUCALL cuStreamSynchronize, [rel cu_s_xfer]
    mov byte [rel lm_state], 2
.ret:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; lm_dev(edi = tensor table slot) -> rax = its device address, 0 when the slot is empty
lm_dev:
    mov rax, [rel lm_tab]
    mov edi, edi
    mov rax, [rax + rdi*8]
    test rax, rax
    jz .ret
    add rax, [rel lm_arena]
.ret:
    ret

; lm_qmm(rdi = X, rsi = Y, edx = slot of the int4 weights (their scales are the next slot), ecx = K, r8d = M,
; r9d = 1 to add into Y): Y = X W^T for lm_T tokens
lm_qmm:
    push rbx
    push r12
    sub rsp, 8
    mov [rel kp_in], rdi
    mov [rel kp_out], rsi
    mov ebx, edx
    mov [rel kp_c], ecx
    mov [rel kp_k], r8d
    mov [rel kp_act], r9d
    mov r12d, r8d
    mov edi, ebx
    call lm_dev
    mov [rel kp_w], rax
    lea edi, [rbx + 1]
    call lm_dev
    mov [rel kp_res], rax
    mov qword [rel kp_b], 0
    mov eax, [rel lm_T]
    mov [rel kp_n], eax
    lea esi, [r12 + 15]
    shr esi, 4
    mov edx, [rel lm_T]
    add edx, 7
    shr edx, 3
    mov rdi, [rel lm_fn]
    mov ecx, 1
    mov r8d, 256
    call launch
    add rsp, 8
    pop r12
    pop rbx
    ret

; lm_norm(rdi = X, rsi = Y, edx = weight slot, ecx = rows): RMSNorm of d-wide rows
lm_norm:
    push rbx
    push r12
    sub rsp, 8
    mov [rel kp_in], rdi
    mov [rel kp_out], rsi
    mov r12d, ecx
    mov edi, edx
    call lm_dev
    mov [rel kp_w], rax
    mov eax, [rel lm_d]
    mov [rel kp_c], eax
    mov eax, [rel lm_eps]
    mov [rel kp_s], eax
    mov rdi, [rel lm_fn + 24]
    mov esi, r12d
    mov edx, 1
    mov ecx, 1
    mov r8d, 256
    call launch
    add rsp, 8
    pop r12
    pop rbx
    ret

; lm_heads(edi = position of the first token): the attention kernels' shape parameters
lm_heads:
    mov [rel kp_p], edi
    mov eax, [rel lm_T]
    mov [rel kp_n], eax
    mov eax, [rel lm_h]
    mov [rel kp_h], eax
    mov eax, [rel lm_kv]
    mov [rel kp_wd], eax
    mov eax, [rel lm_hd]
    mov [rel kp_c], eax
    mov eax, [rel lm_ctx]
    mov [rel kp_q], eax
    mov eax, [rel lm_eps]
    mov [rel kp_s], eax
    mov eax, [rel lm_kv]
    shl eax, 1
    add eax, [rel lm_h]
    imul eax, [rel lm_hd]
    mov [rel kp_r], eax                 ; fused projection row width
    ret

; lm_forward(edi = T, esi = position of the first): tokens g_lm_ids[pos .. pos + T) through every layer (their K and
; V join the cache) -> the logits of the last one in g_lm_logits
lm_forward:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov [rel lm_T], edi
    mov r13d, esi
    lea rbx, [rel g_lm_ids]
    lea rbx, [rbx + r13*4]
    mov r12d, edi
    shl r12d, 2
    CUCALL cuMemcpyHtoDAsync_v2, [rel lm_dids], rbx, r12, [rel cu_s_comp]
    mov r15d, [rel lm_L]
    imul r15d, r15d, L_SLOTS            ; first global slot: final norm, embedding, its scales, head, scales
    mov rax, [rel lm_dids]
    mov [rel kp_in], rax
    lea edi, [r15 + 1]
    call lm_dev
    mov [rel kp_w], rax
    lea edi, [r15 + 2]
    call lm_dev
    mov [rel kp_res], rax
    mov rax, [rel lm_dx]
    mov [rel kp_out], rax
    mov eax, [rel lm_d]
    mov [rel kp_c], eax
    mov rdi, [rel lm_fn + 16]           ; k_lm_embed
    mov esi, [rel lm_T]
    mov edx, 1
    mov ecx, 1
    mov r8d, 256
    call launch
    xor r14d, r14d                      ; layer
.layer:
    cmp r14d, [rel lm_L]
    jae .head
    imul ebp, r14d, L_SLOTS
    mov rdi, [rel lm_dx]                ; attention: x += o(attn(rope(qkv(norm x))))
    mov rsi, [rel lm_dxn]
    mov edx, ebp
    mov ecx, [rel lm_T]
    call lm_norm
    mov rdi, [rel lm_dxn]
    mov rsi, [rel lm_dqkv]
    lea edx, [rbp + 1]
    mov ecx, [rel lm_d]
    mov r8d, [rel lm_kv]
    shl r8d, 1
    add r8d, [rel lm_h]
    imul r8d, [rel lm_hd]
    xor r9d, r9d
    call lm_qmm
    mov rax, [rel lm_kvl]               ; this layer's KV cache
    mov ecx, r14d
    imul rax, rcx
    add rax, [rel lm_dkv]
    mov rbx, rax
    mov edi, r13d
    call lm_heads
    mov rax, [rel lm_dqkv]
    mov [rel kp_in], rax
    mov rax, [rel lm_arena]
    add rax, [rel lm_rope_off]
    mov [rel kp_w], rax
    lea edi, [rbp + 4]
    call lm_dev
    mov [rel kp_b], rax
    lea edi, [rbp + 5]
    call lm_dev
    mov [rel kp_res], rax
    mov [rel kp_out], rbx
    mov rdi, [rel lm_fn + 32]           ; k_lm_rope
    mov esi, [rel lm_T]
    mov edx, [rel lm_h]
    add edx, [rel lm_kv]
    mov ecx, 1
    mov r8d, 128
    call launch
    mov rax, [rel lm_dqkv]
    mov [rel kp_in], rax
    mov [rel kp_w], rbx
    mov rax, [rel lm_dao]
    mov [rel kp_out], rax
    mov rdi, [rel lm_fn + 40]           ; k_lm_attn
    mov esi, [rel lm_T]
    mov edx, [rel lm_h]
    mov ecx, 1
    mov r8d, 128
    call launch
    mov rdi, [rel lm_dao]
    mov rsi, [rel lm_dx]
    lea edx, [rbp + 6]
    mov ecx, [rel lm_h]
    imul ecx, [rel lm_hd]
    mov r8d, [rel lm_d]
    mov r9d, 1
    call lm_qmm
    mov rdi, [rel lm_dx]                ; MLP: x += down(silu(gate) * up)
    mov rsi, [rel lm_dxn]
    lea edx, [rbp + 8]
    mov ecx, [rel lm_T]
    call lm_norm
    mov rdi, [rel lm_dxn]
    mov rsi, [rel lm_dgu]
    lea edx, [rbp + 9]
    mov ecx, [rel lm_d]
    mov r8d, [rel lm_ff]
    shl r8d, 1
    xor r9d, r9d
    call lm_qmm
    mov rax, [rel lm_dgu]
    mov [rel kp_in], rax
    mov rax, [rel lm_dhb]
    mov [rel kp_out], rax
    mov eax, [rel lm_T]
    mov [rel kp_n], eax
    mov ecx, [rel lm_ff]
    mov [rel kp_c], ecx
    imul eax, ecx
    add eax, 255
    shr eax, 8
    mov esi, eax
    mov rdi, [rel lm_fn + 48]           ; k_lm_swiglu
    mov edx, 1
    mov ecx, 1
    mov r8d, 256
    call launch
    mov rdi, [rel lm_dhb]
    mov rsi, [rel lm_dx]
    lea edx, [rbp + 11]
    mov ecx, [rel lm_ff]
    mov r8d, [rel lm_d]
    mov r9d, 1
    call lm_qmm
    inc r14d
    jmp .layer
.head:
    mov eax, [rel lm_T]                 ; final norm of the last token, int8 head -> logits
    dec eax
    imul eax, [rel lm_d]
    shl rax, 2
    add rax, [rel lm_dx]
    mov rdi, rax
    mov rsi, [rel lm_dxn]
    mov edx, r15d
    mov ecx, 1
    call lm_norm
    mov rax, [rel lm_dxn]
    mov [rel kp_in], rax
    lea edi, [r15 + 3]
    call lm_dev
    mov [rel kp_w], rax
    lea edi, [r15 + 4]
    call lm_dev
    mov [rel kp_res], rax
    mov rax, [rel lm_dlog]
    mov [rel kp_out], rax
    mov eax, [rel lm_d]
    mov [rel kp_c], eax
    mov eax, [rel lm_V]
    mov [rel kp_k], eax
    add eax, 31
    shr eax, 5
    mov esi, eax
    mov rdi, [rel lm_fn + 8]            ; k_lm_q8mv
    mov edx, 1
    mov ecx, 1
    mov r8d, 256
    call launch
    mov r12d, [rel lm_V]
    shl r12d, 2
    lea rbx, [rel g_lm_logits]
    CUCALL cuMemcpyDtoHAsync_v2, rbx, [rel lm_dlog], r12, [rel cu_s_comp]
    CUCALL cuStreamSynchronize, [rel cu_s_comp]
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; ---------------------------------------------------------------- tokenizer

; lm_cls(edi = byte) -> eax = 0 blank (space, \t..\r), 1 letter, 2 digit, 3 anything else (bytes >= 0x80 too)
lm_cls:
    cmp edi, ' '
    je .blank
    lea eax, [rdi - 9]
    cmp eax, 4
    jbe .blank
    lea eax, [rdi - '0']
    cmp eax, 9
    jbe .digit
    mov eax, edi
    or eax, 0x20
    sub eax, 'a'
    cmp eax, 25
    jbe .letter
    mov eax, 3
    ret
.blank:
    xor eax, eax
    ret
.digit:
    mov eax, 2
    ret
.letter:
    mov eax, 1
    ret

; lm_merge(edi = left id, esi = right id) -> eax = the merge's rank (-1 when the pair never merges), edx = merged id
lm_merge:
    imul eax, edi, 0x9E3779B1
    imul ecx, esi, 0x85EBCA77
    xor eax, ecx
    mov ecx, [rel lm_slots]
    dec ecx
    and eax, ecx
    mov r8, [rel lm_merges]
.probe:
    mov r9d, eax
    shl r9, 4
    mov r10d, [r8 + r9]
    cmp r10d, -1
    je .none
    cmp r10d, edi
    jne .next
    cmp [r8 + r9 + 4], esi
    jne .next
    mov edx, [r8 + r9 + 12]
    mov eax, [r8 + r9 + 8]
    ret
.next:
    inc eax
    and eax, ecx
    jmp .probe
.none:
    mov eax, -1
    ret

; lm_bpe(rdi = piece, esi = length): its byte-level BPE ids appended to g_lm_ids (the lowest-ranked adjacent pair
; merges first, the leftmost on a tie - as the tokenizers library does)
lm_bpe:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov r12, rdi
    mov r13d, esi
    mov eax, LM_PIECE
    cmp r13d, eax
    cmova r13d, eax
    lea r14, [rel g_lm_piece]
    mov rdx, [rel lm_bid]
    xor ecx, ecx
.init:
    cmp ecx, r13d
    jae .merge
    movzx eax, byte [r12 + rcx]
    mov eax, [rdx + rax*4]
    mov [r14 + rcx*4], eax
    inc ecx
    jmp .init
.merge:
    mov ebx, -1                         ; best rank
    mov ebp, -1                         ; its position
    xor r12d, r12d
.pair:
    lea eax, [r12 + 1]
    cmp eax, r13d
    jae .best
    mov edi, [r14 + r12*4]
    mov esi, [r14 + r12*4 + 4]
    call lm_merge
    cmp eax, ebx
    jae .pnext
    mov ebx, eax
    mov ebp, r12d
    mov r15d, edx
.pnext:
    inc r12d
    jmp .pair
.best:
    cmp ebp, -1
    je .emit
    mov [r14 + rbp*4], r15d             ; the pair becomes one token, the rest moves left
    lea ecx, [rbp + 1]
.shift:
    lea eax, [rcx + 1]
    cmp eax, r13d
    jae .shifted
    mov eax, [r14 + rcx*4 + 4]
    mov [r14 + rcx*4], eax
    inc ecx
    jmp .shift
.shifted:
    dec r13d
    jmp .merge
.emit:
    xor ecx, ecx
    lea rdx, [rel g_lm_ids]
.e:
    cmp ecx, r13d
    jae .ret
    mov eax, [rel lm_n]
    cmp eax, LM_IDS
    jae .ret
    mov r8d, [r14 + rcx*4]
    mov [rdx + rax*4], r8d
    inc dword [rel lm_n]
    inc ecx
    jmp .e
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; llm_encode(rdi = text, esi = length): its tokens appended to g_lm_ids. The split is dentlm.py's PRE: a word, one
; digit or a run of symbols, each with an optional leading blank; a blank run keeps its last blank for the next word.
llm_encode:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov r12, rdi
    mov r13d, esi
    xor r14d, r14d                      ; position
.piece:
    cmp r14d, r13d
    jae .ret
    mov ebx, r14d                       ; this piece's start
    movzx edi, byte [r12 + r14]
    call lm_cls
    test eax, eax
    jnz .word
    cmp byte [r12 + r14], ' '           ; " " and a word / digit / symbols: one piece
    jne .blanks
    lea ecx, [r14 + 1]
    cmp ecx, r13d
    jae .blanks
    movzx edi, byte [r12 + rcx]
    call lm_cls
    test eax, eax
    jz .blanks
    inc r14d
    jmp .word
.blanks:
    mov ebp, r14d
.br:
    inc ebp
    cmp ebp, r13d
    jae .bend
    movzx edi, byte [r12 + rbp]
    call lm_cls
    test eax, eax
    jz .br
    lea eax, [rbp - 1]                  ; a non-blank follows: the run's last blank goes with it
    cmp eax, ebx
    cmova ebp, eax
.bend:
    mov r14d, ebp
    jmp .bpe
.word:                                  ; eax = 1 letters, 2 one digit, 3 symbols
    mov r15d, eax
    inc r14d
    cmp r15d, 2
    je .bpe
.wr:
    cmp r14d, r13d
    jae .bpe
    movzx edi, byte [r12 + r14]
    call lm_cls
    cmp eax, r15d
    jne .bpe
    inc r14d
    jmp .wr
.bpe:
    lea rdi, [r12 + rbx]
    mov esi, r14d
    sub esi, ebx
    call lm_bpe
    jmp .piece
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; llm_piece(edi = token) -> rax = its bytes, edx = how many
llm_piece:
    mov rcx, [rel lm_voff]
    mov eax, edi
    mov r8d, [rcx + rax*4]
    mov edx, [rcx + rax*4 + 4]
    sub edx, r8d
    mov rax, [rel lm_vbytes]
    add rax, r8
    ret

; llm_prompt(rdi = title, esi = length): g_lm_ids = <|endoftext|> and the tokens of "title\n" (a document's start)
llm_prompt:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12d, esi
    mov eax, LM_TITLE
    cmp r12d, eax
    cmova r12d, eax
    mov eax, [rel lm_eot]
    mov [rel g_lm_ids], eax
    mov dword [rel lm_n], 1
    lea rdi, [rel g_lm_text]
    mov rsi, rbx
    mov ecx, r12d
    rep movsb
    mov byte [rdi], 10
    lea rdi, [rel g_lm_text]
    lea esi, [r12 + 1]
    call llm_encode
    add rsp, 8
    pop r12
    pop rbx
    ret

; ---------------------------------------------------------------- generation

; lm_pick -> eax = the next token: the argmax (first on a tie) after the repetition penalty - a logit is divided by
; 1.3 when positive, multiplied when negative, once per distinct token among the last LM_WIN ids
lm_pick:
    lea rdi, [rel g_lm_seen]
    mov ecx, [rel lm_V]
    add ecx, 7
    shr ecx, 3
    xor eax, eax
    rep stosb
    mov ecx, [rel lm_n]
    lea edx, [rcx - LM_WIN]
    xor eax, eax
    cmp ecx, LM_WIN
    cmovb edx, eax
    movss xmm1, [rel f_pen]
    xorps xmm2, xmm2
    lea r8, [rel g_lm_ids]
    lea r9, [rel g_lm_logits]
    lea r10, [rel g_lm_seen]
.pen:
    cmp edx, ecx
    jae .argmax
    mov eax, [r8 + rdx*4]
    bts [r10], eax
    jc .next
    movss xmm0, [r9 + rax*4]
    comiss xmm0, xmm2
    jbe .neg
    divss xmm0, xmm1
    jmp .store
.neg:
    mulss xmm0, xmm1
.store:
    movss [r9 + rax*4], xmm0
.next:
    inc edx
    jmp .pen
.argmax:
    xor eax, eax
    movss xmm0, [r9]
    mov ecx, 1
.a:
    cmp ecx, [rel lm_V]
    jae .ret
    movss xmm1, [r9 + rcx*4]
    comiss xmm1, xmm0
    jbe .an
    movss xmm0, xmm1
    mov eax, ecx
.an:
    inc ecx
    jmp .a
.ret:
    ret

; llm_generate(edi = most new tokens) -> eax = tokens generated: the prompt in g_lm_ids is prefilled, then decoding
; runs until <|endoftext|>, the limit or the context's end; each new token is appended and handed to [lm_cb]
llm_generate:
    push rbx
    push r12
    push r13
    mov r12d, edi
    xor r13d, r13d                      ; generated
    xor ebx, ebx                        ; prefilled
.prefill:
    mov eax, [rel lm_n]
    sub eax, ebx
    jz .decode
    mov ecx, LM_TMAX
    cmp eax, ecx
    cmova eax, ecx
    mov edi, eax
    mov esi, ebx
    add ebx, eax
    call lm_forward
    jmp .prefill
.decode:
    cmp r13d, r12d
    jae .ret
    mov eax, [rel lm_n]
    cmp eax, [rel lm_ctx]
    jae .ret
    cmp eax, LM_IDS
    jae .ret
    call lm_pick
    cmp eax, [rel lm_eot]
    je .ret
    mov ecx, [rel lm_n]
    lea rdx, [rel g_lm_ids]
    mov [rdx + rcx*4], eax
    inc dword [rel lm_n]
    inc r13d
    mov rcx, [rel lm_cb]
    test rcx, rcx
    jz .fwd
    mov edi, eax
    call rcx
.fwd:
    mov edi, 1
    mov esi, [rel lm_n]
    dec esi
    call lm_forward
    jmp .decode
.ret:
    mov eax, r13d
    pop r13
    pop r12
    pop rbx
    ret

; ---------------------------------------------------------------- command line (checked by the selftest)

; lm_out_ids(edi = first index): " id id ..." of g_lm_ids[first .. lm_n), then a line break
lm_out_ids:
    push rbx
    mov ebx, edi
.id:
    cmp ebx, [rel lm_n]
    jae .done
    mov edi, ' '
    call out_chr
    lea rax, [rel g_lm_ids]
    mov edi, [rax + rbx*4]
    call out_u32
    inc ebx
    jmp .id
.done:
    mov edi, 10
    call out_chr
    pop rbx
    ret

; llm_cli_tokens(rdi = text) -> eax = exit status: "# T id id ..." on stdout - dentlm.py's tokenizer, in assembly
llm_cli_tokens:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    call llm_open
    test eax, eax
    jnz .ret
    mov dword [rel lm_n], 0
    mov rdi, rbx
    call str_len
    mov esi, eax
    mov rdi, rbx
    call llm_encode
    lea rdi, [rel s_lm_tok]
    call out_str
    xor edi, edi
    call lm_out_ids
    mov edi, 1
    call out_flush
    xor eax, eax
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; llm_cli_generate(rdi = title) -> eax = exit status: DentLM's continuation of the title on stdout - "# DentLM title",
; the generated text, "# ids" and the generated token ids
llm_cli_generate:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    call stage0
    test eax, eax
    jnz .ret
    call llm_open
    test eax, eax
    jnz .ret
    call llm_gpu
    mov rdi, rbx
    call str_len
    mov esi, eax
    mov rdi, rbx
    call llm_prompt
    mov r12d, [rel lm_n]
    mov qword [rel lm_cb], 0
    mov edi, LM_GEN
    call llm_generate
    lea rdi, [rel s_lm_gen]
    call out_str
    mov rdi, rbx
    call out_str
    mov edi, 10
    call out_chr
    mov r13d, r12d
.txt:
    cmp r13d, [rel lm_n]
    jae .ids
    lea rax, [rel g_lm_ids]
    mov edi, [rax + r13*4]
    call llm_piece
    mov rdi, rax
    mov esi, edx
    call out_mem
    inc r13d
    jmp .txt
.ids:
    mov edi, 10
    call out_chr
    lea rdi, [rel s_lm_ids]
    call out_str
    mov edi, r12d
    call lm_out_ids
    mov edi, 1
    call out_flush
    call cuda_shutdown
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret
