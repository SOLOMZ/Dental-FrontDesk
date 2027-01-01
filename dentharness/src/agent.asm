; agent.asm - deterministic 5-state FSM on the host CPU, driving the sm_86 engine in cuda_drv.asm:
;   S0 verify + init    mmap weights, SHA-256 against the compiled-in digest, driver/arena/JIT, async upload
;   S1 ingest + gate    raw u16 image, AVX2 bilinear 256x256, DentNet-Coarse, modality confidence gate
;   S2 roi + clahe      NMS over the 16x16 proposal grid, 224x224 full-resolution crops, AVX2 CLAHE
;   S3 fine             one DMA + DentNet-Fine on the K-patch batch
;   S4 emit             fixed dictionary lookups only, TSV on stdout (progress lines go to stderr)
; Each float step mirrors tools/train_export_dnet.py (same op order, no FMA) so training sees the same inputs.

%define PATCH_PIX   (FINE_RES * FINE_RES)
%define CLIP_COUNT  (CLAHE_CLIP * PATCH_PIX / 256)
%defstr S_OBJ       OBJ_THRESH
%defstr S_IOU       NMS_IOU
%assign ARENA_MIB   VRAM_ARENA_BYTES / 1048576
%defstr S_ARENA     ARENA_MIB

SEC_RODATA
align 32
v_mask16:       times 8 dd 0xFFFF
f_half:         dd 0.5
f_256:          dd 256.0
f_1000:         dd 1000.0
f_16th:         dd 0.0625
f_4:            dd 4.0
f_one:          dd 1.0
f_minus1:       dd -1.0
f_conf:         dd MODALITY_MIN_CONF
f_obj:          dd OBJ_THRESH
f_iou:          dd NMS_IOU
f_path:         dd PATH_THRESH
s_s0a:          db "[S0] verify+init   weights ", 0
s_s0b:          db " B, sha256 ok | VRAM arena ", S_ARENA, " MiB | staging ", 0
s_pinned:       db "pinned", 10, 0
s_pageable:     db "pageable", 10, 0
s_s1a:          db "[S1] ingest+gate   ", 0
s_s1b:          db " -> 256x256 | modality ", 0
s_s1c:          db " p=", 0
s_s2a:          db "[S2] roi+clahe     ", 0
s_s2b:          db " ROI (obj>=", S_OBJ, ", NMS IoU>", S_IOU, ") | 224x224 CLAHE patches", 10, 0
s_s3a:          db "[S3] fine          batch ", 0
s_s3b:          db " on sm_86 tensor cores", 10, 0
s_s4a:          db "[S4] emit          ", 0
s_s4b:          db " TSV rows -> stdout", 10, 0
s_err_unread:   db "# ERR: UNREADABLE_RADIOGRAPH", 10, 0
s_tsv_banner:   db "# dentasm DentNet-Micro-v1 | research prototype, not a medical device: findings need clinician review", 10, 0
s_tsv_untrained: db "# WARNING: untrained pipeline-test weights - findings are meaningless", 10, 0
s_tsv_mod:      db "# modality", 9, 0
s_tsv_cols:     db "roi", 9, "x", 9, "y", 9, "w", 9, "h", 9, "quadrant", 9, "fdi", 9, "fdi_p", 9, "code", 9, "finding", 9, "p", 10, 0
s_tsv_none:     db "-", 9, "-", 9, "-", 10, 0

SEC_BSS
alignb 32
tab_x0:         resd COARSE_RES
tab_fx:         resd COARSE_RES
tab_y0:         resd COARSE_RES
tab_fy:         resd COARSE_RES
g_grid:         resd 256 * 8            ; ROI grid as f32: obj dx dy dw dh quadrant pad pad
g_box:          resd 256 * 8            ; x1 y1 x2 y2 cx cy quadrant area (normalised)
g_score:        resd 256
g_hist:         resd 256
g_lut:          resd 256
g_roi:          resd MAX_ROI            ; selected cells
g_nroi:         resd 1
g_modality:     resd 1
g_conf:         resd 1
g_rows:         resd 1
g_fdi_code:     resd 1
g_fdi_p:        resd 1
g_bx:           resd 5                  ; x y w h quadrant of the current row
alignb 32
g_preview:      resw COARSE_RES * COARSE_RES ; 256x256 view of the last image (TUI preview)

section .text

; ---- FSM states (shared by the CLI driver below and the TUI in tui.asm)

; stage0 -> eax = 0, or an exit status: verify weights, bind the driver, arena + JIT, async weight upload
stage0:
    sub rsp, 8
    call verify_weights
    test eax, eax
    jnz .ret
    call cuda_load
    test eax, eax
    jnz .ret
    call cuda_init
    call cuda_upload_weights
    xor eax, eax
.ret:
    add rsp, 8
    ret

; stage1 -> eax = 0 gate passed, 1 unreadable radiograph (gate failed), 2 input error (message buffered)
stage1:
    sub rsp, 8
    mov dword [rel g_nroi], 0
    cmp qword [rel g_img_mapped], 0     ; a TUI re-run replaces the previous image
    je .read
    mov rdi, [rel g_mptr]
    mov rsi, [rel g_msize]
    call os_unmap
    mov qword [rel g_img_mapped], 0
.read:
    call read_input
    test eax, eax
    jnz .ret
    call downsample256
    lea rsi, [rel g_stage]              ; keep the 256x256 view for the TUI preview
    lea rdi, [rel g_preview]
    mov ecx, COARSE_RES * COARSE_RES * 2
    rep movsb
    call run_coarse
    call modality_gate
    xor eax, 1
.ret:
    add rsp, 8
    ret

; stage2: NMS over the proposal grid, full-resolution crops + CLAHE into the staging buffer
stage2:
    push rbx
    call nms_select
    xor ebx, ebx
.crop:
    cmp ebx, [rel g_nroi]
    jae .done
    mov edi, ebx
    call crop_patch
    imul rdi, rbx, PATCH_PIX * 2
    lea rax, [rel g_stage]
    add rdi, rax
    call clahe_patch
    inc ebx
    jmp .crop
.done:
    pop rbx
    ret

; stage3: DentNet-Fine on the K patches (one DMA, one batch)
stage3:
    sub rsp, 8
    mov edi, [rel g_nroi]
    test edi, edi
    jz .ret
    call run_fine
.ret:
    add rsp, 8
    ret

; agent_run (CLI) -> eax = process exit status
agent_run:
    push rbx
    push r12
    push r13
    ; ---- S0
    call stage0
    test eax, eax
    jnz .ret
    lea rdi, [rel s_s0a]
    call out_str
    mov edi, [rel g_wsize]
    call out_u32
    lea rdi, [rel s_s0b]
    call out_str
    lea rdi, [rel s_pinned]
    lea rax, [rel s_pageable]
    cmp byte [rel g_pinned], 0
    cmove rdi, rax
    call out_str
    mov edi, 2
    call out_flush
    ; ---- S1
    call stage1
    cmp eax, 2
    je .ret
    mov ebx, eax
    lea rdi, [rel s_s1a]
    call out_str
    call dcm_tag
    mov edi, [rel g_iw]
    call out_u32
    mov edi, 'x'
    call out_chr
    mov edi, [rel g_ih]
    call out_u32
    lea rdi, [rel s_s1b]
    call out_str
    mov eax, [rel g_modality]
    shl eax, 4
    lea rdi, [rel modality_names]
    add rdi, rax
    call out_str
    lea rdi, [rel s_s1c]
    call out_str
    movss xmm0, [rel g_conf]
    call out_f3
    call dcm_short_warnings
    mov edi, 10
    call out_chr
    mov edi, 2
    call out_flush
    test ebx, ebx
    jz .s2
    lea rdi, [rel s_err_unread]
    call out_str
    mov edi, 1
    call out_flush
    mov byte [rel g_have], 1            ; -q answers: the gate refused the image
    call chat_cli
    call cuda_shutdown
    mov eax, 1
    jmp .ret
.s2:
    ; ---- S2
    call stage2
    lea rdi, [rel s_s2a]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_s2b]
    call out_str
    mov edi, 2
    call out_flush
    ; ---- S3
    call stage3
    lea rdi, [rel s_s3a]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_s3b]
    call out_str
    mov edi, 2
    call out_flush
    ; ---- S4
    call emit_tsv
    mov edi, 1
    call out_flush
    lea rdi, [rel s_s4a]
    call out_str
    mov edi, [rel g_rows]
    call out_u32
    lea rdi, [rel s_s4b]
    call out_str
    mov edi, 2
    call out_flush
    mov byte [rel g_have], 2            ; -q answers from these results
    call chat_cli
    call cuda_shutdown
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; modality_gate -> eax = 1 if class != Invalid and softmax confidence >= MODALITY_MIN_CONF
modality_gate:
    lea rax, [rel g_stage + STAGE_DOWN + OUT_MOD]
    xor ecx, ecx
    movss xmm0, [rax]
    mov edx, 1
.arg:
    movss xmm1, [rax + rdx*4]
    comiss xmm1, xmm0
    jbe .not
    movss xmm0, xmm1
    mov ecx, edx
.not:
    inc edx
    cmp edx, 4
    jb .arg
    mov [rel g_modality], ecx
    movss [rel g_conf], xmm0
    xor eax, eax
    test ecx, ecx
    jz .ret
    comiss xmm0, [rel f_conf]
    setae al
.ret:
    ret

; ds_axis(edi = source extent n, rsi = int32 left index table, rdx = f32 weight table)
; s = clamp((i + 0.5) * (n / 256) - 0.5, 0, n - 1); left = min(int(s), n - 2); weight = s - left
ds_axis:
    cvtsi2ss xmm0, edi
    divss xmm0, [rel f_256]
    lea eax, [rdi - 1]
    cvtsi2ss xmm1, eax
    lea r8d, [rdi - 2]
    xorps xmm5, xmm5
    movss xmm6, [rel f_half]
    xor ecx, ecx
.i:
    cvtsi2ss xmm2, ecx
    addss xmm2, xmm6
    mulss xmm2, xmm0
    subss xmm2, xmm6
    maxss xmm2, xmm5
    minss xmm2, xmm1
    cvttss2si eax, xmm2
    cmp eax, r8d
    cmovg eax, r8d
    cvtsi2ss xmm3, eax
    movaps xmm4, xmm2
    subss xmm4, xmm3
    mov [rsi + rcx*4], eax
    movss [rdx + rcx*4], xmm4
    inc ecx
    cmp ecx, COARSE_RES
    jb .i
    ret

; downsample256: g_iptr (g_iw x g_ih u16) -> g_stage (256 x 256 u16); 8 pixels per step:
; one vpgatherdd per source row fetches each (left, right) neighbour pair as a single dword
downsample256:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov edi, [rel g_iw]
    lea rsi, [rel tab_x0]
    lea rdx, [rel tab_fx]
    call ds_axis
    mov edi, [rel g_ih]
    lea rsi, [rel tab_y0]
    lea rdx, [rel tab_fy]
    call ds_axis
    mov rbx, [rel g_iptr]
    mov r12d, [rel g_iw]
    add r12, r12                        ; row pitch (bytes)
    lea r13, [rel g_stage]
    xor r14d, r14d
    vmovdqa ymm15, [rel v_mask16]
    lea r8, [rel tab_x0]
    lea r9, [rel tab_fx]
    lea r10, [rel tab_y0]
    lea r11, [rel tab_fy]
.row:
    mov eax, [r10 + r14*4]
    imul rax, r12
    lea rsi, [rbx + rax]                ; source row y0
    lea rdi, [rsi + r12]                ; source row y0 + 1
    vbroadcastss ymm14, [r11 + r14*4]
    xor ecx, ecx
.col:
    vmovdqu ymm0, [r8 + rcx*4]
    vpcmpeqd ymm1, ymm1, ymm1
    vpgatherdd ymm2, [rsi + ymm0*2], ymm1
    vpcmpeqd ymm1, ymm1, ymm1
    vpgatherdd ymm3, [rdi + ymm0*2], ymm1
    vpand ymm4, ymm2, ymm15             ; p00
    vpsrld ymm5, ymm2, 16               ; p01
    vpand ymm6, ymm3, ymm15             ; p10
    vpsrld ymm7, ymm3, 16               ; p11
    vcvtdq2ps ymm4, ymm4
    vcvtdq2ps ymm5, ymm5
    vcvtdq2ps ymm6, ymm6
    vcvtdq2ps ymm7, ymm7
    vmovups ymm8, [r9 + rcx*4]
    vsubps ymm5, ymm5, ymm4
    vmulps ymm5, ymm5, ymm8
    vaddps ymm5, ymm5, ymm4             ; top = p00 + fx (p01 - p00)
    vsubps ymm7, ymm7, ymm6
    vmulps ymm7, ymm7, ymm8
    vaddps ymm7, ymm7, ymm6             ; bottom
    vsubps ymm7, ymm7, ymm5
    vmulps ymm7, ymm7, ymm14
    vaddps ymm7, ymm7, ymm5             ; top + fy (bottom - top)
    vcvtps2dq ymm7, ymm7                ; round half to even
    vextracti128 xmm8, ymm7, 1
    vpackusdw xmm7, xmm7, xmm8
    vmovdqu [r13], xmm7
    add r13, 16
    add ecx, 8
    cmp ecx, COARSE_RES
    jb .col
    inc r14d
    cmp r14d, COARSE_RES
    jb .row
    vzeroupper
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; nms_select: fp16 16x16x8 ROI grid -> g_roi[0 .. g_nroi): greedy NMS on objectness
; box: cx = (j + dx) / 16, cy = (i + dy) / 16, w = dw, h = dh (fractions of the image)
nms_select:
    push rbx
    push r12
    push r13
    lea rsi, [rel g_stage + STAGE_DOWN + OUT_ROI]
    lea rdi, [rel g_grid]
    xor ecx, ecx
.cvt:
    vcvtph2ps ymm0, [rsi + rcx*2]       ; F16C: 8 halves = one cell
    vmovups [rdi + rcx*4], ymm0
    add ecx, 8
    cmp ecx, 256 * 8
    jb .cvt
    vzeroupper
    lea rsi, [rel g_grid]
    lea rdi, [rel g_box]
    lea rdx, [rel g_score]
    movss xmm7, [rel f_16th]
    movss xmm6, [rel f_half]
    xor ecx, ecx
.decode:
    mov eax, ecx
    and eax, 15
    cvtsi2ss xmm0, eax
    addss xmm0, [rsi + 4]
    mulss xmm0, xmm7                    ; cx
    mov eax, ecx
    shr eax, 4
    cvtsi2ss xmm1, eax
    addss xmm1, [rsi + 8]
    mulss xmm1, xmm7                    ; cy
    movss xmm2, [rsi + 12]
    mulss xmm2, xmm6                    ; w / 2
    movss xmm3, [rsi + 16]
    mulss xmm3, xmm6                    ; h / 2
    movaps xmm4, xmm0
    subss xmm4, xmm2                    ; x1
    movaps xmm5, xmm1
    subss xmm5, xmm3                    ; y1
    addss xmm2, xmm0                    ; x2
    addss xmm3, xmm1                    ; y2
    movss [rdi], xmm4
    movss [rdi + 4], xmm5
    movss [rdi + 8], xmm2
    movss [rdi + 12], xmm3
    movss [rdi + 16], xmm0
    movss [rdi + 20], xmm1
    movss xmm0, [rsi + 20]
    movss [rdi + 24], xmm0              ; quadrant
    subss xmm2, xmm4
    subss xmm3, xmm5
    mulss xmm2, xmm3
    movss [rdi + 28], xmm2              ; area
    movss xmm0, [rsi]                   ; objectness gate
    comiss xmm0, [rel f_obj]
    jae .cand
    movss xmm0, [rel f_minus1]
.cand:
    movss [rdx + rcx*4], xmm0
    add rsi, 32
    add rdi, 32
    inc ecx
    cmp ecx, 256
    jb .decode
    xor r12d, r12d
    lea rbx, [rel g_score]
    lea r13, [rel g_box]
.pick:
    cmp r12d, MAX_ROI
    jae .done
    xor eax, eax                        ; first argmax of the remaining scores
    movss xmm0, [rbx]
    mov ecx, 1
.max:
    movss xmm1, [rbx + rcx*4]
    comiss xmm1, xmm0
    jbe .max_next
    movss xmm0, xmm1
    mov eax, ecx
.max_next:
    inc ecx
    cmp ecx, 256
    jb .max
    xorps xmm1, xmm1
    comiss xmm0, xmm1
    jb .done
    lea rdx, [rel g_roi]
    mov [rdx + r12*4], eax
    inc r12d
    movss xmm1, [rel f_minus1]
    movss [rbx + rax*4], xmm1
    mov edx, eax
    shl rdx, 5
    add rdx, r13
    movss xmm8, [rdx]                   ; picked x1 y1 x2 y2 area
    movss xmm9, [rdx + 4]
    movss xmm10, [rdx + 8]
    movss xmm11, [rdx + 12]
    movss xmm12, [rdx + 28]
    movss xmm13, [rel f_iou]
    xorps xmm14, xmm14
    mov rsi, r13
    xor ecx, ecx
.sup:
    movss xmm0, [rbx + rcx*4]
    comiss xmm0, xmm14
    jb .sup_next
    movss xmm0, [rsi + 8]
    minss xmm0, xmm10
    movss xmm1, [rsi]
    maxss xmm1, xmm8
    subss xmm0, xmm1
    maxss xmm0, xmm14                   ; overlap width
    movss xmm2, [rsi + 12]
    minss xmm2, xmm11
    movss xmm3, [rsi + 4]
    maxss xmm3, xmm9
    subss xmm2, xmm3
    maxss xmm2, xmm14                   ; overlap height
    mulss xmm0, xmm2                    ; intersection
    movaps xmm4, xmm12
    addss xmm4, [rsi + 28]
    subss xmm4, xmm0                    ; union
    mulss xmm4, xmm13
    comiss xmm0, xmm4                   ; IoU > NMS_IOU  <=>  inter > NMS_IOU * union
    jbe .sup_next
    movss xmm1, [rel f_minus1]
    movss [rbx + rcx*4], xmm1
.sup_next:
    add rsi, 32
    inc ecx
    cmp ecx, 256
    jb .sup
    jmp .pick
.done:
    mov [rel g_nroi], r12d
    pop r13
    pop r12
    pop rbx
    ret

; crop_patch(edi = roi k): full-resolution 224x224 window centred on the ROI, shifted inside the
; image (zero padded when the image is smaller) -> g_stage + k * 224 * 224 * 2
crop_patch:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov edi, edi
    imul r15, rdi, PATCH_PIX * 2
    lea rax, [rel g_stage]
    add r15, rax
    lea rdx, [rel g_roi]
    mov eax, [rdx + rdi*4]
    shl rax, 5
    lea rdx, [rel g_box]
    add rdx, rax
    mov r12d, [rel g_iw]
    mov r13d, [rel g_ih]
    cvtsi2ss xmm0, r12d
    mulss xmm0, [rdx + 16]
    cvttss2si eax, xmm0
    sub eax, FINE_RES / 2
    lea ecx, [r12 - FINE_RES]
    cmp eax, ecx
    cmovg eax, ecx
    xor ecx, ecx
    test eax, eax
    cmovs eax, ecx
    mov ebx, eax                        ; x0
    cvtsi2ss xmm0, r13d
    mulss xmm0, [rdx + 20]
    cvttss2si eax, xmm0
    sub eax, FINE_RES / 2
    lea ecx, [r13 - FINE_RES]
    cmp eax, ecx
    cmovg eax, ecx
    xor ecx, ecx
    test eax, eax
    cmovs eax, ecx
    mov r14d, eax                       ; y0
    mov r8d, r12d
    sub r8d, ebx
    cmp r8d, FINE_RES
    jbe .wide
    mov r8d, FINE_RES                   ; pixels copied per row
.wide:
    xor r9d, r9d
.prow:
    mov rdi, r15
    lea eax, [r14 + r9]
    cmp eax, r13d
    jae .zero_row
    imul rax, r12
    add rax, rbx
    add rax, rax
    mov rsi, [rel g_iptr]
    add rsi, rax
    mov ecx, r8d
    rep movsw
    mov ecx, FINE_RES
    sub ecx, r8d
    xor eax, eax
    rep stosw
    jmp .prow_next
.zero_row:
    mov ecx, FINE_RES
    xor eax, eax
    rep stosw
.prow_next:
    add r15, FINE_RES * 2
    inc r9d
    cmp r9d, FINE_RES
    jb .prow
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; clahe_patch(rdi = 224x224 u16 patch): contrast-limited histogram equalisation in place
; 256 bins on the top byte, clip CLAHE_CLIP x mean bin, excess spread evenly (remainder to the
; lowest bins), LUT = cdf * 65535 / pixels, applied 8 pixels at a time with vpgatherdd
clahe_patch:
    push rbx
    mov rbx, rdi
    lea rdi, [rel g_hist]
    mov r8, rdi
    xor eax, eax
    mov ecx, 256
    rep stosd
    xor ecx, ecx
.hist:
    movzx eax, word [rbx + rcx*2]
    shr eax, 8
    inc dword [r8 + rax*4]
    inc ecx
    cmp ecx, PATCH_PIX
    jb .hist
    xor edx, edx                        ; clipped excess
    xor ecx, ecx
.clip:
    mov eax, [r8 + rcx*4]
    sub eax, CLIP_COUNT
    jbe .clip_next
    add edx, eax
    mov dword [r8 + rcx*4], CLIP_COUNT
.clip_next:
    inc ecx
    cmp ecx, 256
    jb .clip
    mov r9d, edx
    shr r9d, 8                          ; per-bin share
    and edx, 255
    mov esi, edx                        ; bins 0 .. remainder-1 get one more
    lea r10, [rel g_lut]
    xor r11d, r11d                      ; cdf
    mov edi, PATCH_PIX
    xor ecx, ecx
.lut:
    mov eax, [r8 + rcx*4]
    add eax, r9d
    cmp ecx, esi
    adc eax, 0
    add r11d, eax
    mov eax, r11d
    imul rax, rax, 65535
    xor edx, edx
    div rdi
    mov [r10 + rcx*4], eax
    inc ecx
    cmp ecx, 256
    jb .lut
    xor ecx, ecx
.map:
    vpmovzxwd ymm0, [rbx + rcx*2]
    vpsrld ymm0, ymm0, 8
    vpcmpeqd ymm2, ymm2, ymm2
    vpgatherdd ymm1, [r10 + ymm0*4], ymm2
    vextracti128 xmm3, ymm1, 1
    vpackusdw xmm1, xmm1, xmm3
    vmovdqu [rbx + rcx*2], xmm1
    add ecx, 8
    cmp ecx, PATCH_PIX
    jb .map
    vzeroupper
    pop rbx
    ret

; fdi_best(edi = roi k) -> eax = FDI tooth code, xmm0 = its softmax probability (first maximum)
fdi_best:
    lea rdx, [rel g_stage + STAGE_DOWN + OUT_FDI]
    imul eax, edi, 52 * 4
    add rdx, rax
    xor r8d, r8d
    movss xmm0, [rdx]
    mov ecx, 1
.arg:
    movss xmm1, [rdx + rcx*4]
    comiss xmm1, xmm0
    jbe .next
    movss xmm0, xmm1
    mov r8d, ecx
.next:
    inc ecx
    cmp ecx, 52
    jb .arg
    lea rax, [rel fdi_lut]
    movzx eax, byte [rax + r8]
    ret

; roi_box(edi = roi k) -> g_bx = x, y, w, h (source pixels), quadrant 1..4; rax = &g_box[cell]
roi_box:
    lea rdx, [rel g_roi]
    mov eax, edi
    mov eax, [rdx + rax*4]
    shl rax, 5
    lea rdx, [rel g_box]
    add rdx, rax
    xorps xmm5, xmm5
    movss xmm6, [rel f_one]
    cvtsi2ss xmm7, dword [rel g_iw]
    cvtsi2ss xmm8, dword [rel g_ih]
    movss xmm0, [rdx]
    maxss xmm0, xmm5                    ; left = max(x1, 0)
    movss xmm1, [rdx + 4]
    maxss xmm1, xmm5                    ; top = max(y1, 0)
    movss xmm2, [rdx + 8]
    minss xmm2, xmm6
    subss xmm2, xmm0
    mulss xmm2, xmm7
    cvttss2si eax, xmm2
    mov [rel g_bx + 8], eax             ; w = (min(x2, 1) - left) * W
    movss xmm3, [rdx + 12]
    minss xmm3, xmm6
    subss xmm3, xmm1
    mulss xmm3, xmm8
    cvttss2si eax, xmm3
    mov [rel g_bx + 12], eax            ; h
    mulss xmm0, xmm7
    cvttss2si eax, xmm0
    mov [rel g_bx], eax                 ; x
    mulss xmm1, xmm8
    cvttss2si eax, xmm1
    mov [rel g_bx + 4], eax             ; y
    movss xmm0, [rdx + 24]
    mulss xmm0, [rel f_4]
    cvttss2si eax, xmm0
    mov ecx, 3
    cmp eax, ecx
    cmovg eax, ecx
    inc eax
    mov [rel g_bx + 16], eax            ; quadrant 1..4
    mov rax, rdx
    ret

; emit_prefix(edi = roi k): "k+1  x  y  w  h  quadrant  fdi  fdi_p  " (box in source pixels)
emit_prefix:
    push rbx
    push r12
    push r13
    mov ebx, edi
    lea edi, [rbx + 1]
    call out_u32
    mov edi, 9
    call out_chr
    mov edi, ebx
    call roi_box
    xor r13d, r13d
.field:
    lea rax, [rel g_bx]
    mov edi, [rax + r13*4]
    call out_u32
    mov edi, 9
    call out_chr
    inc r13d
    cmp r13d, 5
    jb .field
    mov edi, [rel g_fdi_code]
    call out_u32
    mov edi, 9
    call out_chr
    movss xmm0, [rel g_fdi_p]
    call out_f3
    mov edi, 9
    call out_chr
    pop r13
    pop r12
    pop rbx
    ret

; emit_tsv: S4 - only fixed .rodata dictionary strings and numbers, into the output buffer (the caller flushes it
; to stdout, or the TUI's /tsv writes it to a file)
emit_tsv:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    lea rdi, [rel s_tsv_banner]
    call out_str
%if DNET_UNTRAINED
    lea rdi, [rel s_tsv_untrained]
    call out_str
%endif
    lea rdi, [rel s_tsv_mod]
    call out_str
    mov eax, [rel g_modality]
    shl eax, 4
    lea rdi, [rel modality_names]
    add rdi, rax
    call out_str
    mov edi, 9
    call out_chr
    movss xmm0, [rel g_conf]
    call out_f3
    mov edi, 10
    call out_chr
    call dcm_report
    lea rdi, [rel s_tsv_cols]
    call out_str
    mov dword [rel g_rows], 0
    xor r12d, r12d
.roi:
    cmp r12d, [rel g_nroi]
    jae .end
    mov edi, r12d
    call fdi_best
    mov [rel g_fdi_code], eax
    movss [rel g_fdi_p], xmm0
    lea rbp, [rel g_stage + STAGE_DOWN + OUT_PATH]
    mov eax, r12d
    shl eax, 7
    add rbp, rax                        ; 32 pathology probabilities of roi k
    xor r14d, r14d
    xor r15d, r15d
.path:
    movss xmm0, [rbp + r14*4]
    comiss xmm0, [rel f_path]
    jb .path_next
    mov edi, r12d
    call emit_prefix
    imul rbx, r14, PATHO_STRIDE
    lea rax, [rel path_lut]
    add rbx, rax
    mov rdi, rbx
    call out_str                        ; ICD-10-CM code
    mov edi, 9
    call out_chr
    lea rdi, [rbx + 12]
    call out_str                        ; dictionary description
    mov edi, 9
    call out_chr
    movss xmm0, [rbp + r14*4]
    call out_f3
    mov edi, 10
    call out_chr
    inc r15d
    inc dword [rel g_rows]
.path_next:
    inc r14d
    cmp r14d, 32
    jb .path
    test r15d, r15d
    jnz .roi_next
    mov edi, r12d                       ; ROI without a finding above threshold
    call emit_prefix
    lea rdi, [rel s_tsv_none]
    call out_str
    inc dword [rel g_rows]
.roi_next:
    inc r12d
    jmp .roi
.end:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
