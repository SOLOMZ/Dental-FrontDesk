; cuda_drv.asm - dynamic nvcuda.dll / libcuda.so.1 binding (14 driver symbols), one 64 MiB VRAM arena,
; two streams (stream_xfer for H2D DMA, stream_compute for kernels + D2H), launch helpers and the
; DentNet-Coarse / DentNet-Fine runners. Every kernel takes the same parameter block (kp_*).

%define STAGE_BYTES     0x100000        ; pinned host staging: uploads at +0 (<= 8 x 224 x 224 u16)
%define STAGE_DOWN      0xE0000         ; downloads (the BUF_OUT region) at +STAGE_DOWN
%define OUT_ROI         0               ; BUF_OUT layout: 16x16x8 fp16 roi grid
%define OUT_MOD         4096            ;   4 f32 modality softmax
%define OUT_FDI         4352            ;   N x 52 f32 FDI softmax
%define OUT_PATH        6144            ;   N x 32 f32 pathology sigmoid

; CUCALL fn, args...: driver call; a failing CUresult prints "# ERR: CUDA <fn> failed (<code>)", exit 0xE3
%macro CUCALL 2-12
  CALL_ABI [rel pfn_%1], %{2:-1}
  test eax, eax
  jz %%ok
  %defstr CUCALL_NAME %1
  [section RODATA_NAME]
  %%name: db CUCALL_NAME, 0
  __?SECT?__
  lea rdi, [rel %%name]
  mov esi, eax
  call cuda_fail
%%ok:
%endmacro

SEC_RODATA
cu_names:                               ; resolved in this order into pfn_cuInit..pfn_cuCtxDestroy_v2
    db "cuInit", 0
    db "cuDeviceGet", 0
    db "cuCtxCreate_v2", 0
    db "cuStreamCreate", 0
    db "cuMemAlloc_v2", 0
    db "cuMemHostRegister_v2", 0
    db "cuMemcpyHtoDAsync_v2", 0
    db "cuMemcpyDtoHAsync_v2", 0
    db "cuModuleLoadData", 0
    db "cuModuleGetFunction", 0
    db "cuLaunchKernel", 0
    db "cuStreamSynchronize", 0
    db "cuMemFree_v2", 0
    db "cuCtxDestroy_v2", 0
    db 0
k_names:                                ; resolved in this order into cu_k_gemm..cu_k_prep
    db "k_im2col_gemm_mma_f16", 0
    db "k_dwconv3x3_f16", 0
    db "k_gap_fc_f16", 0
    db "k_clahe_roi_prep", 0
    db 0
s_err_nodrv:    db "# ERR: CUDA_DRIVER_NOT_FOUND ", 0
s_err_nosym:    db "# ERR: CUDA_SYMBOL_MISSING ", 0
s_cuerr1:       db "# ERR: CUDA ", 0
s_cuerr2:       db " failed (", 0
s_cuerr3:       db ")", 10, 0
align 4
; backbone tables: input resolution, stem channels, stage count, then (cin, cout, blocks) per stage
net_coarse:     dd COARSE_RES, 16, 3,   16, 32, 2,   32, 64, 3,   64, 128, 3
net_fine:       dd FINE_RES, 32, 3,     32, 64, 2,   64, 128, 3,  128, 256, 3

section .data
align 8
kp_ptrs:        dq kp_in, kp_w, kp_b, kp_res, kp_out
                dq kp_n, kp_h, kp_wd, kp_c, kp_k, kp_p, kp_q, kp_r, kp_s, kp_pad, kp_act

SEC_BSS
alignb 4096
g_stage:        resb STAGE_BYTES        ; page aligned, cuMemHostRegister'd -> DMA without bounce copies
alignb 8
pfn_cuInit:                 resq 1
pfn_cuDeviceGet:            resq 1
pfn_cuCtxCreate_v2:         resq 1
pfn_cuStreamCreate:         resq 1
pfn_cuMemAlloc_v2:          resq 1
pfn_cuMemHostRegister_v2:   resq 1
pfn_cuMemcpyHtoDAsync_v2:   resq 1
pfn_cuMemcpyDtoHAsync_v2:   resq 1
pfn_cuModuleLoadData:       resq 1
pfn_cuModuleGetFunction:    resq 1
pfn_cuLaunchKernel:         resq 1
pfn_cuStreamSynchronize:    resq 1
pfn_cuMemFree_v2:           resq 1
pfn_cuCtxDestroy_v2:        resq 1
cu_k_gemm:      resq 1
cu_k_dw:        resq 1
cu_k_gap:       resq 1
cu_k_prep:      resq 1
cu_dev:         resq 1
cu_ctx:         resq 1
cu_s_comp:      resq 1
cu_s_xfer:      resq 1
cu_mod:         resq 1
cu_arena:       resq 1
d_X:            resq 1                  ; block in/out ping-pong
d_Y:            resq 1
d_E:            resq 1                  ; expand output; raw u16 input before the prep kernel
d_D:            resq 1                  ; depthwise output; 8-channel stem input
d_OUT:          resq 1
g_pinned:       resq 1
kp_in:          resq 1                  ; shared kernel parameter block
kp_w:           resq 1
kp_b:           resq 1
kp_res:         resq 1
kp_out:         resq 1
kp_n:           resd 1
kp_h:           resd 1
kp_wd:          resd 1
kp_c:           resd 1
kp_k:           resd 1
kp_p:           resd 1
kp_q:           resd 1
kp_r:           resd 1
kp_s:           resd 1
kp_pad:         resd 1
kp_act:         resd 1
nb_stages:      resd 1                  ; run_backbone loop state
nb_block:       resd 1
nb_ci:          resd 1
nb_stride:      resd 1

section .text

; cuda_fail(rdi = driver function name, esi = CUresult): does not return
cuda_fail:
    sub rsp, 8
    mov r12, rdi
    mov ebx, esi
    lea rdi, [rel s_cuerr1]
    call out_str
    mov rdi, r12
    call out_str
    lea rdi, [rel s_cuerr2]
    call out_str
    mov edi, ebx
    call out_u32
    lea rdi, [rel s_cuerr3]
    call out_str
    mov edi, 1
    call out_flush
    mov edi, 0xE3
    call os_exit

; cuda_load -> eax = 0, or 0xE2 when the driver library or one of the 14 symbols is missing
cuda_load:
    push rbx
    push r12
    push r13
    OS_LOAD_CUDA
    test rax, rax
    jz .nolib
    mov rbx, rax
    lea r12, [rel cu_names]
    lea r13, [rel pfn_cuInit]
.sym:
    cmp byte [r12], 0
    je .ok
    mov rdi, rbx
    mov rsi, r12
    call os_dlsym
    test rax, rax
    jz .nosym
    mov [r13], rax
    add r13, 8
.skip:
    inc r12
    cmp byte [r12 - 1], 0
    jne .skip
    jmp .sym
.ok:
    xor eax, eax
    jmp .ret
.nolib:
    lea rdi, [rel s_err_nodrv]
    call out_str
    lea rdi, [rel s_cuda_lib]
    call out_str
    jmp .fail
.nosym:
    lea rdi, [rel s_err_nosym]
    call out_str
    mov rdi, r12
    call out_str
.fail:
    mov edi, 10
    call out_chr
    mov edi, 1
    call out_flush
    mov eax, 0xE2
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; cuda_init: context, two streams, VRAM arena + buffer plan, PTX JIT, kernels, pinned staging buffer
cuda_init:
    push rbx
    push r12
    push r13
    CUCALL cuInit, 0
    CUCALL cuDeviceGet, cu_dev, 0
    mov r10d, [rel cu_dev]
    CUCALL cuCtxCreate_v2, cu_ctx, 0, r10
    CUCALL cuStreamCreate, cu_s_comp, 1                 ; CU_STREAM_NON_BLOCKING
    CUCALL cuStreamCreate, cu_s_xfer, 1
    CUCALL cuMemAlloc_v2, cu_arena, VRAM_ARENA_BYTES
    CUCALL cuModuleLoadData, cu_mod, ptx_src             ; driver JIT: PTX 7.8 -> sm_86 SASS
    lea rbx, [rel k_names]
    lea r12, [rel cu_k_gemm]
.fn:
    mov r13, [rel cu_mod]
    CUCALL cuModuleGetFunction, r12, r13, rbx
    add r12, 8
.skip:
    inc rbx
    cmp byte [rbx - 1], 0
    jne .skip
    cmp byte [rbx], 0
    jne .fn
    mov rax, [rel g_wsize]                              ; activations follow the weights in the arena
    add rax, 255
    and rax, -256
    add rax, [rel cu_arena]
    mov [rel d_X], rax
    add rax, BUF_XY_BYTES
    mov [rel d_Y], rax
    add rax, BUF_XY_BYTES
    mov [rel d_E], rax
    add rax, BUF_E_BYTES
    mov [rel d_D], rax
    add rax, BUF_D_BYTES
    mov [rel d_OUT], rax
    ; pin the staging buffer (best effort: pageable copies still work, just without zero-copy DMA)
    CALL_ABI [rel pfn_cuMemHostRegister_v2], g_stage, STAGE_BYTES, 0
    test eax, eax
    sete byte [rel g_pinned]
    pop r13
    pop r12
    pop rbx
    ret

; cuda_upload_weights: whole .dnet file -> arena base, async on stream_xfer (overlaps S1 CPU work)
cuda_upload_weights:
    sub rsp, 8
    CUCALL cuMemcpyHtoDAsync_v2, [rel cu_arena], [rel g_wptr], [rel g_wsize], [rel cu_s_xfer]
    add rsp, 8
    ret

; cuda_shutdown: release the arena and the context (errors ignored)
cuda_shutdown:
    sub rsp, 8
    CALL_ABI [rel pfn_cuMemFree_v2], [rel cu_arena]
    CALL_ABI [rel pfn_cuCtxDestroy_v2], [rel cu_ctx]
    add rsp, 8
    ret

; launch(rdi = kernel, esi = grid x, edx = grid y, ecx = grid z, r8d = block x) on stream_compute
launch:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov rbx, rdi
    mov r12d, esi
    mov r13d, edx
    mov r14d, ecx
    mov r15d, r8d
    CUCALL cuLaunchKernel, rbx, r12, r13, r14, r15, 1, 1, 0, [rel cu_s_comp], kp_ptrs, 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; set_wb(edi = tensor index): kp_w / kp_b = device addresses of tensors edi and edi + 1
set_wb:
    mov rax, [rel g_wptr]
    mov rcx, [rel cu_arena]
    mov edi, edi
    shl rdi, 5
    add rdi, rax
    mov rdx, [rdi + 64]                 ; TensorDesc.offset (file offset == arena offset)
    add rdx, rcx
    mov [rel kp_w], rdx
    mov rdx, [rdi + 96]
    add rdx, rcx
    mov [rel kp_b], rdx
    ret

; conv_launch: implicit-GEMM conv; caller sets kp_in/w/b/res/out, n, h, c, k, r, s, pad, act
conv_launch:
    sub rsp, 8
    mov eax, [rel kp_h]
    mov [rel kp_wd], eax
    add eax, [rel kp_pad]
    add eax, [rel kp_pad]
    sub eax, [rel kp_r]
    xor edx, edx
    div dword [rel kp_s]
    inc eax                             ; P = (H + 2 pad - R) / s + 1
    mov [rel kp_p], eax
    mov [rel kp_q], eax
    imul eax, eax
    imul eax, [rel kp_n]
    add eax, 63
    shr eax, 6                          ; ceil(M / 64)
    mov esi, eax
    mov edx, [rel kp_k]
    add edx, 63
    shr edx, 6                          ; ceil(K / 64)
    mov rdi, [rel cu_k_gemm]
    mov ecx, 1
    mov r8d, 128
    call launch
    add rsp, 8
    ret

; dw_launch: depthwise 3x3; caller sets kp_in/w/b/out, n, h, c, s
dw_launch:
    sub rsp, 8
    mov eax, [rel kp_h]
    mov [rel kp_wd], eax
    dec eax
    xor edx, edx
    div dword [rel kp_s]
    inc eax                             ; P = (H - 1) / s + 1
    mov [rel kp_p], eax
    mov [rel kp_q], eax
    add eax, 7
    shr eax, 3
    mov esi, eax
    mov edx, eax
    mov ecx, [rel kp_c]
    shr ecx, 5
    imul ecx, [rel kp_n]                ; N * C / 32 channel groups
    mov rdi, [rel cu_k_dw]
    mov r8d, 256
    call launch
    add rsp, 8
    ret

; gap_launch: GAP + Linear + softmax/sigmoid; caller sets kp_in/w/b/out, n, h, c, k (= outputs), act
gap_launch:
    sub rsp, 8
    mov eax, [rel kp_h]
    mov [rel kp_wd], eax
    mov rdi, [rel cu_k_gap]
    mov esi, [rel kp_n]
    mov edx, 1
    mov ecx, 1
    mov r8d, 256
    call launch
    add rsp, 8
    ret

; prep_launch: u16 -> fp16 x8 channels; caller sets kp_in, kp_out, n, h
prep_launch:
    sub rsp, 8
    mov eax, [rel kp_h]
    mov [rel kp_wd], eax
    imul eax, eax
    imul eax, [rel kp_n]
    add eax, 255
    shr eax, 8
    mov esi, eax
    mov rdi, [rel cu_k_prep]
    mov edx, 1
    mov ecx, 1
    mov r8d, 256
    call launch
    add rsp, 8
    ret

; run_backbone(rdi = net table, esi = batch, edx = first tensor index); raw u16 input must be in d_E.
; -> rax = final feature map, edx = next tensor index, ecx = final spatial size
run_backbone:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov rbx, rdi
    mov r12d, edx
    mov [rel kp_n], esi
    mov ebp, [rbx]
    mov rax, [rel d_E]                  ; k_clahe_roi_prep: d_E (u16) -> d_D (fp16, C = 8)
    mov [rel kp_in], rax
    mov rax, [rel d_D]
    mov [rel kp_out], rax
    mov [rel kp_h], ebp
    call prep_launch
    mov rax, [rel d_D]                  ; stem: 3x3 s2 conv 8 -> stem channels + HardSwish
    mov [rel kp_in], rax
    mov rax, [rel d_X]
    mov [rel kp_out], rax
    mov qword [rel kp_res], 0
    mov dword [rel kp_c], 8
    mov eax, [rbx + 4]
    mov [rel kp_k], eax
    mov dword [rel kp_r], 3
    mov dword [rel kp_s], 2
    mov dword [rel kp_pad], 1
    mov dword [rel kp_act], 1
    mov edi, r12d
    call set_wb
    add r12d, 2
    call conv_launch
    mov ebp, [rel kp_p]
    mov r13, [rel d_X]                  ; current activation
    mov r14, [rel d_Y]                  ; ping-pong partner
    lea r15, [rbx + 12]                 ; stage (cin, cout, blocks)
    mov eax, [rbx + 8]
    mov [rel nb_stages], eax
.stage:
    mov dword [rel nb_block], 0
.block:
    mov eax, [r15]                      ; first block: cin, stride 2; later blocks: cout, stride 1
    mov ecx, 2
    cmp dword [rel nb_block], 0
    je .first
    mov eax, [r15 + 4]
    mov ecx, 1
.first:
    mov [rel nb_ci], eax
    mov [rel nb_stride], ecx
    mov [rel kp_in], r13                ; expand 1x1 (ci -> 4 ci) + HardSwish -> d_E
    mov rax, [rel d_E]
    mov [rel kp_out], rax
    mov qword [rel kp_res], 0
    mov [rel kp_h], ebp
    mov eax, [rel nb_ci]
    mov [rel kp_c], eax
    shl eax, 2
    mov [rel kp_k], eax
    mov dword [rel kp_r], 1
    mov dword [rel kp_s], 1
    mov dword [rel kp_pad], 0
    mov dword [rel kp_act], 1
    mov edi, r12d
    call set_wb
    add r12d, 2
    call conv_launch
    mov rax, [rel d_E]                  ; depthwise 3x3 (stride) + HardSwish -> d_D
    mov [rel kp_in], rax
    mov rax, [rel d_D]
    mov [rel kp_out], rax
    mov eax, [rel kp_k]
    mov [rel kp_c], eax
    mov eax, [rel nb_stride]
    mov [rel kp_s], eax
    mov edi, r12d
    call set_wb
    add r12d, 2
    call dw_launch
    mov ebp, [rel kp_p]
    mov rax, [rel d_D]                  ; project 1x1 (hidden -> cout), linear, + residual -> partner
    mov [rel kp_in], rax
    mov [rel kp_out], r14
    mov [rel kp_h], ebp
    mov eax, [r15 + 4]
    mov [rel kp_k], eax
    mov dword [rel kp_s], 1
    mov dword [rel kp_act], 0
    xor eax, eax
    mov ecx, [rel nb_ci]
    cmp ecx, [r15 + 4]
    jne .nores
    cmp dword [rel nb_stride], 1
    jne .nores
    mov rax, r13
.nores:
    mov [rel kp_res], rax
    mov edi, r12d
    call set_wb
    add r12d, 2
    call conv_launch
    xchg r13, r14
    inc dword [rel nb_block]
    mov eax, [rel nb_block]
    cmp eax, [r15 + 8]
    jb .block
    add r15, 12
    dec dword [rel nb_stages]
    jnz .stage
    mov rax, r13
    mov edx, r12d
    mov ecx, ebp
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; fetch_results: BUF_OUT -> g_stage + STAGE_DOWN on stream_compute, then wait for it
fetch_results:
    push rbx
    lea rbx, [rel g_stage + STAGE_DOWN]
    CUCALL cuMemcpyDtoHAsync_v2, rbx, [rel d_OUT], BUF_OUT_BYTES, [rel cu_s_comp]
    CUCALL cuStreamSynchronize, [rel cu_s_comp]
    pop rbx
    ret

; run_coarse: g_stage (256x256 u16) -> modality softmax + 16x16 ROI grid, downloaded to the staging area
run_coarse:
    push rbx
    push r12
    push r13
    CUCALL cuStreamSynchronize, [rel cu_s_xfer]         ; weights resident
    lea r12, [rel g_stage]
    CUCALL cuMemcpyHtoDAsync_v2, [rel d_E], r12, COARSE_RES*COARSE_RES*2, [rel cu_s_xfer]
    CUCALL cuStreamSynchronize, [rel cu_s_xfer]
    lea rdi, [rel net_coarse]
    mov esi, 1
    xor edx, edx
    call run_backbone
    mov rbx, rax
    mov r12d, edx
    mov r13d, ecx
    mov [rel kp_in], rbx                ; modality head: GAP + Linear(128 -> 4) + softmax
    mov rax, [rel d_OUT]
    add rax, OUT_MOD
    mov [rel kp_out], rax
    mov [rel kp_h], r13d
    mov dword [rel kp_c], 128
    mov dword [rel kp_k], 4
    mov dword [rel kp_act], 0
    mov edi, r12d
    call set_wb
    call gap_launch
    mov [rel kp_in], rbx                ; ROI head: 1x1 conv 128 -> 8 (6 used) + sigmoid
    mov rax, [rel d_OUT]
    add rax, OUT_ROI
    mov [rel kp_out], rax
    mov qword [rel kp_res], 0
    mov [rel kp_h], r13d
    mov dword [rel kp_c], 128
    mov dword [rel kp_k], 8
    mov dword [rel kp_r], 1
    mov dword [rel kp_s], 1
    mov dword [rel kp_pad], 0
    mov dword [rel kp_act], 2
    lea edi, [r12 + 2]
    call set_wb
    call conv_launch
    call fetch_results
    pop r13
    pop r12
    pop rbx
    ret

; run_fine(edi = K patches in g_stage): one DMA, DentNet-Fine on the batch -> FDI softmax + pathology sigmoid
run_fine:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r15d, edi
    lea r12, [rel g_stage]
    imul r13d, r15d, FINE_RES*FINE_RES*2
    CUCALL cuMemcpyHtoDAsync_v2, [rel d_E], r12, r13, [rel cu_s_xfer]
    CUCALL cuStreamSynchronize, [rel cu_s_xfer]
    lea rdi, [rel net_fine]
    mov esi, r15d
    mov edx, DNET_NUM_TENSORS / 2
    call run_backbone
    mov rbx, rax
    mov r12d, edx
    mov r13d, ecx
    mov [rel kp_in], rbx                ; FDI head: GAP + Linear(256 -> 52) + softmax
    mov rax, [rel d_OUT]
    add rax, OUT_FDI
    mov [rel kp_out], rax
    mov [rel kp_h], r13d
    mov dword [rel kp_c], 256
    mov dword [rel kp_k], 52
    mov dword [rel kp_act], 0
    mov edi, r12d
    call set_wb
    call gap_launch
    mov rax, [rel d_OUT]                ; pathology head: GAP + Linear(256 -> 32) + sigmoid
    add rax, OUT_PATH
    mov [rel kp_out], rax
    mov dword [rel kp_k], 32
    mov dword [rel kp_act], 1
    lea edi, [r12 + 2]
    call set_wb
    call gap_launch
    call fetch_results
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
