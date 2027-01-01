; dicom.asm - DICOM Part 10 ingestion with the DICOM grayscale pipeline (PS3.3 C.7.6.3.1, C.11.1-2):
;   stored value (masked to Bits Stored; two's complement when Pixel Representation = 1)
;   -> Modality LUT (Rescale Slope / Intercept)
;   -> VOI: Window Center / Width (LINEAR, LINEAR_EXACT, SIGMOID), else the first VOI LUT Sequence item,
;      else the image's own min..max
;   -> MONOCHROME1 inverted so bright means dense, as in MONOCHROME2
;   -> 16-bit presentation values for the model. tools/train_export_dnet.py implements the same pipeline
;      (float64, same operation order) so training and inference see identical pixels.
; Native (uncompressed) Implicit / Explicit VR Little Endian only. Compressed, big-endian, deflated,
; multi-frame, colour or otherwise unsupported images are refused with the reason - never guessed.
; The file is untrusted: every length is bounds-checked, nesting is capped, and image attributes are only
; taken from the top-level dataset (an Icon Image Sequence's Rows / Pixel Data cannot leak in).

%define DCM_MAX_DEPTH   12
%define UNDEF           0xFFFFFFFF
%define DF_WC           1               ; d_flags
%define DF_WW           2
%define DF_RESCALE      4
%define DF_VOILUT       8
%define DF_MODLUT       16
%define DF_ENCAPS       32
%define DF_MONO1        64
%define DF_PIXEL        128
%define DF_LUTDESC      256
%define DF_LUTDATA      512

SEC_RODATA
s_ts_explicit:  db "1.2.840.10008.1.2.1", 0
s_ts_implicit:  db "1.2.840.10008.1.2", 0
s_mono1:        db "MONOCHROME1", 0
s_mono2:        db "MONOCHROME2", 0
s_fn_linear:    db "LINEAR", 0
s_fn_exact:     db "LINEAR_EXACT", 0
s_fn_sigmoid:   db "SIGMOID", 0
s_processing:   db "FOR PROCESSING", 0
s_lossy01:      db "01", 0
s_px:           db "PX", 0
s_io:           db "IO", 0
s_de_ts:        db "# ERR: DICOM_TRANSFER_SYNTAX ", 0
s_de_ts2:       db " (only native Explicit / Implicit VR Little Endian; decompress first, e.g. gdcmconv --raw)", 10, 0
s_de_bad:       db "# ERR: DICOM_MALFORMED (truncated or invalid element structure)", 10, 0
s_de_nopix:     db "# ERR: DICOM_NO_PIXEL_DATA", 10, 0
s_de_color:     db "# ERR: DICOM_NOT_GRAYSCALE (need 1 sample, MONOCHROME1/2): ", 0
s_de_frames:    db "# ERR: DICOM_MULTIFRAME (", 0
s_de_frames2:   db " frames; export the frame to analyse)", 10, 0
s_de_bits:      db "# ERR: DICOM_BITS (Bits Allocated 8/16, 1 <= Bits Stored <= Allocated, High Bit = Stored - 1)", 10, 0
s_de_size:      db "# ERR: DICOM_SIZE (rows x columns out of range)", 10, 0
s_de_trunc:     db "# ERR: DICOM_TRUNCATED_PIXEL_DATA", 10, 0
s_de_modlut:    db "# ERR: DICOM_MODALITY_LUT_SEQUENCE unsupported (Rescale Slope / Intercept only)", 10, 0
s_de_voi:       db "# ERR: DICOM_VOI (invalid window width, VOI LUT Function or VOI LUT)", 10, 0
s_dcm_a:        db "# dicom", 9, "modality=", 0
s_dcm_photo:    db 9, "photometric=", 0
s_dcm_bits:     db 9, "bits_stored/allocated=", 0
s_dcm_signed:   db 9, "signed=", 0
s_dcm_voi:      db 9, "voi=", 0
s_dcm_window:   db "window:", 0
s_dcm_lut:      db "lut:", 0
s_dcm_minmax:   db "minmax", 0
s_dcm_rescale:  db 9, "rescale=", 0
s_dcm_spacing:  db 9, "pixel_spacing_mm=", 0
s_dcm_sop:      db 9, "sop_instance_uid=", 0
s_dcm_none:     db "-", 0
s_w_mod_a:      db "# WARNING: DICOM Modality ", 0
s_w_mod_b:      db " disagrees with the classifier (", 0
s_w_mod_c:      db ")", 10, 0
s_w_proc:       db "# WARNING: FOR PROCESSING image (unprocessed detector data); the model expects FOR PRESENTATION", 10, 0
s_w_lossy:      db "# WARNING: pixel data were lossy-compressed upstream (Lossy Image Compression 01)", 10, 0
s_ws_mod:       db "  ! DICOM ", 0
s_ws_mod2:      db " vs classifier ", 0
s_ws_proc:      db "  ! FOR PROCESSING", 0
s_ws_lossy:     db "  ! lossy upstream", 0
s_tag_dicom:    db "DICOM ", 0
s_tag_bit:      db "-bit ", 0
align 8
d_one:          dq 1.0
d_two:          dq 2.0
d_halfd:        dq 0.5
d_m4:           dq -4.0
d_65535:        dq 65535.0
d_700:          dq 700.0
d_m700:         dq -700.0
d_pow10:        dq 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11
                dq 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22

SEC_BSS
alignb 8
dcm_meta_start:
d_slope:        resq 1
d_intercept:    resq 1
d_wc:           resq 1
d_ww:           resq 1
d_lo:           resq 1                  ; min..max VOI range (modality units)
d_hi:           resq 1
d_lutmax:       resq 1                  ; 2^bits - 1 of the VOI LUT
d_tmp:          resq 1
d_pix_ptr:      resq 1
d_pix_len:      resq 1
d_lut_ptr:      resq 1
d_lut_len:      resq 1
d_flags:        resd 1
d_rows:         resd 1
d_cols:         resd 1
d_spp:          resd 1
d_ba:           resd 1
d_bs:           resd 1
d_hb:           resd 1
d_pr:           resd 1
d_frames:       resd 1
d_voifn:        resd 1                  ; 0 LINEAR, 1 LINEAR_EXACT, 2 SIGMOID, 3 unknown
d_soff:         resd 1                  ; 2^(Bits Stored - 1) for signed data
d_lut_n:        resd 1
d_lut_first:    resd 1
d_lut_bits:     resd 1
d_ctx:          resd 1                  ; 1 while reading the first VOI LUT Sequence item
d_ts:           resb 68
d_photo:        resb 20
d_modality:     resb 20
d_intent:       resb 20
d_lossy:        resb 8
d_sop:          resb 68
d_wc_s:         resb 20
d_ww_s:         resb 20
d_slope_s:      resb 20
d_icpt_s:       resb 20
d_sp_s:         resb 36
d_isp_s:        resb 36
d_fn_s:         resb 20
dcm_meta_end:
g_dcm:          resb 1
alignb 64
g_lut16:        resw 65536
alignb 64
g_pix:          resb MAX_STDIN_BYTES

section .text

; dcm_decode(rdi = file, rsi = size; "DICM" at 128 checked by the caller)
;   -> eax = 0 (g_iptr = g_pix, g_iw, g_ih, g_isize set) or 2 (reason buffered and flushed)
dcm_decode:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r12, rdi
    lea r13, [rdi + rsi]
    lea rdi, [rel dcm_meta_start]
    xor eax, eax
    mov ecx, dcm_meta_end - dcm_meta_start
    rep stosb
    mov dword [rel d_spp], 1
    mov dword [rel d_frames], 1
    mov rax, [rel d_one]
    mov [rel d_slope], rax
    lea rbx, [r12 + 132]
.meta:                                  ; File Meta Information (0002,xxxx): always Explicit VR LE
    mov rax, r13
    sub rax, rbx
    cmp rax, 8
    jb .meta_done
    cmp word [rbx], 0x0002
    jne .meta_done
    mov rdi, rbx
    mov rsi, r13
    mov ecx, 1
    call dcm_header
    test rax, rax
    jz .bad
    cmp ecx, UNDEF
    je .bad
    mov r14, rax
    mov r15d, ecx
    mov rax, r13
    sub rax, r14
    cmp rax, r15
    jb .bad
    cmp edx, 0x00020010
    jne .meta_next
    lea rdi, [rel d_ts]
    mov esi, 66
    mov rdx, r14
    mov ecx, r15d
    xor r8d, r8d
    call dcm_text
.meta_next:
    lea rbx, [r14 + r15]
    jmp .meta
.meta_done:
    lea rdi, [rel d_ts]
    lea rsi, [rel s_ts_explicit]
    call str_eq
    mov r15d, 1
    test eax, eax
    jnz .walk
    lea rdi, [rel d_ts]
    lea rsi, [rel s_ts_implicit]
    call str_eq
    xor r15d, r15d
    test eax, eax
    jz .bad_ts
.walk:
    mov rdi, rbx
    mov rsi, r13
    xor edx, edx
    mov ecx, r15d
    call dcm_walk
    cmp rax, -1
    je .bad
    mov eax, [rel d_flags]
    test eax, DF_ENCAPS
    jnz .bad_ts
    test eax, DF_PIXEL
    jz .bad_nopix
    test eax, DF_MODLUT
    jnz .bad_modlut
    cmp dword [rel d_spp], 1
    jne .bad_color
    lea rdi, [rel d_photo]
    lea rsi, [rel s_mono1]
    call str_eq
    test eax, eax
    jz .not_mono1
    or dword [rel d_flags], DF_MONO1
    jmp .photo_ok
.not_mono1:
    lea rdi, [rel d_photo]
    lea rsi, [rel s_mono2]
    call str_eq
    test eax, eax
    jz .bad_color
.photo_ok:
    cmp dword [rel d_frames], 1
    jne .bad_frames
    mov eax, [rel d_ba]
    cmp eax, 8
    je .ba_ok
    cmp eax, 16
    jne .bad_bits
.ba_ok:
    mov ecx, [rel d_bs]
    test ecx, ecx
    jz .bad_bits
    cmp ecx, eax
    ja .bad_bits
    dec ecx
    cmp ecx, [rel d_hb]
    jne .bad_bits
    cmp dword [rel d_pr], 1
    ja .bad_bits
    mov eax, [rel d_rows]
    mov ecx, [rel d_cols]
    cmp eax, 2
    jb .bad_size
    cmp ecx, 2
    jb .bad_size
    imul rax, rcx
    cmp rax, MAX_STDIN_BYTES / 2
    ja .bad_size
    mov ecx, [rel d_ba]
    shr ecx, 3
    imul rax, rcx                       ; bytes needed
    cmp rax, [rel d_pix_len]
    ja .bad_trunc
    call dcm_voi_check
    test eax, eax
    jnz .bad_voi
    call dcm_pixels
    mov byte [rel g_dcm], 1
    xor eax, eax
    jmp .ret
.bad_ts:
    lea rdi, [rel s_de_ts]
    call out_str
    lea rdi, [rel d_ts]
    call out_str
    lea rdi, [rel s_de_ts2]
    jmp .fail
.bad_color:
    lea rdi, [rel s_de_color]
    call out_str
    lea rdi, [rel d_photo]
    call out_str
    mov edi, 10
    call out_chr
    jmp .flush
.bad_frames:
    lea rdi, [rel s_de_frames]
    call out_str
    mov edi, [rel d_frames]
    call out_u32
    lea rdi, [rel s_de_frames2]
    jmp .fail
.bad_nopix:
    lea rdi, [rel s_de_nopix]
    jmp .fail
.bad_modlut:
    lea rdi, [rel s_de_modlut]
    jmp .fail
.bad_bits:
    lea rdi, [rel s_de_bits]
    jmp .fail
.bad_size:
    lea rdi, [rel s_de_size]
    jmp .fail
.bad_trunc:
    lea rdi, [rel s_de_trunc]
    jmp .fail
.bad_voi:
    lea rdi, [rel s_de_voi]
    jmp .fail
.bad:
    lea rdi, [rel s_de_bad]
.fail:
    call out_str
.flush:
    mov edi, 1
    call out_flush
    mov eax, 2
.ret:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; dcm_header(rdi = element, rsi = end, ecx = explicit) -> rax = value pointer (0 = truncated),
;   edx = tag (group << 16 | element), ecx = value length (UNDEF = undefined), r8d = VR (0 if none)
dcm_header:
    mov r10, rsi
    sub r10, rdi
    cmp r10, 8
    jb .bad
    movzx edx, word [rdi]
    shl edx, 16
    movzx r9d, word [rdi + 2]
    or edx, r9d
    mov r9d, edx
    shr r9d, 16
    cmp r9d, 0xFFFE                     ; items and delimiters carry no VR
    je .novr
    test ecx, ecx
    jz .novr
    movzx r8d, word [rdi + 4]
    cmp r8d, 'OB'
    je .long
    cmp r8d, 'OW'
    je .long
    cmp r8d, 'SQ'
    je .long
    cmp r8d, 'UN'
    je .long
    cmp r8d, 'UT'
    je .long
    cmp r8d, 'OD'
    je .long
    cmp r8d, 'OF'
    je .long
    cmp r8d, 'OL'
    je .long
    cmp r8d, 'OV'
    je .long
    cmp r8d, 'SV'
    je .long
    cmp r8d, 'UC'
    je .long
    cmp r8d, 'UR'
    je .long
    cmp r8d, 'UV'
    je .long
    movzx ecx, word [rdi + 6]
    lea rax, [rdi + 8]
    ret
.long:
    cmp r10, 12
    jb .bad
    mov ecx, [rdi + 8]
    lea rax, [rdi + 12]
    ret
.novr:
    xor r8d, r8d
    mov ecx, [rdi + 4]
    lea rax, [rdi + 8]
    ret
.bad:
    xor eax, eax
    ret

; dcm_walk(rdi = first element, rsi = end, edx = depth, ecx = explicit)
;   -> rax = position after the last element, or just after the Item Delimitation that closed an
;      undefined-length item (then edx = 1, else edx = 0); rax = -1 when malformed
dcm_walk:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 24
    mov r12, rdi
    mov r13, rsi
    mov r14d, edx
    mov r15d, ecx
    cmp r14d, DCM_MAX_DEPTH
    ja .bad
.next:
    cmp r12, r13
    jae .end
    mov rdi, r12
    mov rsi, r13
    mov ecx, r15d
    call dcm_header
    test rax, rax
    jz .bad
    mov ebx, edx                        ; tag
    mov ebp, r8d                        ; VR
    mov [rsp], rax                      ; value
    mov [rsp + 8], rcx                  ; length
    cmp ebx, 0xFFFEE00D                 ; Item Delimitation
    je .item_end
    mov eax, ebx
    shr eax, 16
    cmp eax, 0xFFFE
    je .bad
    cmp ecx, UNDEF
    je .undefined
    mov rax, r13
    sub rax, [rsp]
    cmp rax, [rsp + 8]
    jb .bad
    mov edi, ebx
    mov rsi, [rsp]
    mov edx, [rsp + 8]
    mov ecx, r14d
    call dcm_take
    test eax, eax
    jnz .bad
    test r14d, r14d
    jnz .skip
    cmp ebx, 0x00283000                 ; Modality LUT Sequence
    jne .defined_voi
    or dword [rel d_flags], DF_MODLUT
.defined_voi:
    cmp ebx, 0x00283010                 ; VOI LUT Sequence of defined length: read its first item
    jne .skip
    or dword [rel d_flags], DF_VOILUT
    mov rdi, [rsp]
    mov rsi, rdi
    add rsi, [rsp + 8]
    mov edx, 1
    mov ecx, r15d
    cmp ebp, 'UN'
    jne .dv_mode
    xor ecx, ecx
.dv_mode:
    mov r8d, 1
    mov r9d, 1
    call dcm_seq
    cmp rax, -1
    je .bad
.skip:
    mov r12, [rsp]
    add r12, [rsp + 8]
    jmp .next
.undefined:
    xor r9d, r9d                        ; item context: none
    cmp ebx, 0x7FE00010
    jne .sequence
    test r14d, r14d
    jnz .opaque
    or dword [rel d_flags], DF_ENCAPS   ; compressed top-level pixel data: stop here, refused later
    mov r12, r13
    jmp .end
.opaque:
    mov r9d, 2                          ; nested encapsulated pixel data: skip its fragments
.sequence:
    mov ecx, r15d
    cmp ebp, 'UN'                       ; UN of undefined length is Implicit VR LE inside (PS3.5 6.2.2)
    jne .seq_mode
    xor ecx, ecx
.seq_mode:
    test r14d, r14d
    jnz .seq_go
    cmp ebx, 0x00283000
    jne .seq_voi
    or dword [rel d_flags], DF_MODLUT
.seq_voi:
    cmp ebx, 0x00283010
    jne .seq_go
    or dword [rel d_flags], DF_VOILUT
    mov r9d, 1
.seq_go:
    mov rdi, [rsp]
    mov rsi, r13
    lea edx, [r14 + 1]
    xor r8d, r8d
    call dcm_seq
    cmp rax, -1
    je .bad
    mov r12, rax
    jmp .next
.item_end:
    test r14d, r14d
    jz .bad
    mov rax, [rsp]
    mov edx, 1
    jmp .ret
.end:
    mov rax, r12
    xor edx, edx
    jmp .ret
.bad:
    mov rax, -1
.ret:
    add rsp, 24
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; dcm_seq(rdi = first item, rsi = end, edx = depth of the item elements, ecx = explicit,
;         r8d = 1 defined length (rsi = sequence end) / 0 undefined (ends at a Sequence Delimitation),
;         r9d = 0 plain, 1 VOI LUT Sequence (first item is read), 2 opaque fragments)
;   -> rax = position after the sequence, -1 when malformed
dcm_seq:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 24
    mov r12, rdi
    mov r13, rsi
    mov r14d, edx
    mov r15d, ecx
    mov [rsp], r8d
    mov [rsp + 4], r9d
    mov dword [rsp + 8], 1              ; next item is the first
    cmp r14d, DCM_MAX_DEPTH
    ja .bad
.item:
    cmp r12, r13
    jae .at_end
    mov rax, r13
    sub rax, r12
    cmp rax, 8
    jb .bad
    movzx ebx, word [r12]
    shl ebx, 16
    movzx eax, word [r12 + 2]
    or ebx, eax
    mov ebp, [r12 + 4]
    cmp ebx, 0xFFFEE0DD                 ; Sequence Delimitation
    je .seq_end
    cmp ebx, 0xFFFEE000                 ; anything but an Item is malformed here
    jne .bad
    lea rdi, [r12 + 8]
    xor eax, eax
    cmp dword [rsp + 4], 1
    jne .ctx
    cmp dword [rsp + 8], 1
    jne .ctx
    mov eax, 1
.ctx:
    mov [rel d_ctx], eax
    mov dword [rsp + 8], 0
    cmp ebp, UNDEF
    je .undef_item
    mov rax, r13
    sub rax, rdi
    cmp rax, rbp
    jb .bad
    lea r12, [rdi + rbp]
    cmp dword [rsp + 4], 2
    je .item
    mov rsi, r12
    mov edx, r14d
    mov ecx, r15d
    call dcm_walk
    mov dword [rel d_ctx], 0
    cmp rax, -1
    je .bad
    test edx, edx
    jnz .bad
    jmp .item
.undef_item:
    cmp dword [rsp + 4], 2
    je .bad
    mov rsi, r13
    mov edx, r14d
    mov ecx, r15d
    call dcm_walk
    mov dword [rel d_ctx], 0
    cmp rax, -1
    je .bad
    test edx, edx
    jz .bad
    mov r12, rax
    jmp .item
.seq_end:
    cmp dword [rsp], 1
    je .bad
    lea rax, [r12 + 8]
    jmp .ret
.at_end:
    cmp dword [rsp], 1
    jne .bad
    mov rax, r12
    jmp .ret
.bad:
    mov rax, -1
.ret:
    add rsp, 24
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

%macro DCM_US 1                         ; US attribute -> dword
    cmp r13d, 2
    jb .bad
    movzx eax, word [r12]
    mov [rel %1], eax
    jmp .ok
%endmacro
%macro DCM_TEXT 2                       ; text attribute -> buffer (capacity %2), whole value
    lea rdi, [rel %1]
    mov esi, %2
    mov rdx, r12
    mov ecx, r13d
    xor r8d, r8d
    call dcm_text
    jmp .ok
%endmacro
%macro DCM_DS 3                         ; DS attribute -> double %1, first-value text %2, flag %3
    mov rdi, r12
    mov esi, r13d
    call ds_parse
    test eax, eax
    jz .bad
    movsd [rel %1], xmm0
    or dword [rel d_flags], %3
    lea rdi, [rel %2]
    mov esi, 20
    mov rdx, r12
    mov ecx, r13d
    mov r8d, 1
    call dcm_text
    jmp .ok
%endmacro

; dcm_take(edi = tag, rsi = value, edx = length, ecx = depth) -> eax = 0, or -1 for an unparseable value
dcm_take:
    push rbx
    push r12
    push r13
    mov ebx, edi
    mov r12, rsi
    mov r13d, edx
    test ecx, ecx
    jnz .nested
    cmp ebx, 0x00280010
    je .rows
    cmp ebx, 0x00280011
    je .cols
    cmp ebx, 0x00280002
    je .spp
    cmp ebx, 0x00280100
    je .ba
    cmp ebx, 0x00280101
    je .bs
    cmp ebx, 0x00280102
    je .hb
    cmp ebx, 0x00280103
    je .pr
    cmp ebx, 0x00280004
    je .photo
    cmp ebx, 0x00280008
    je .frames
    cmp ebx, 0x00281050
    je .wc
    cmp ebx, 0x00281051
    je .ww
    cmp ebx, 0x00281052
    je .intercept
    cmp ebx, 0x00281053
    je .slope
    cmp ebx, 0x00281056
    je .voifn
    cmp ebx, 0x00080060
    je .modality
    cmp ebx, 0x00080018
    je .sop
    cmp ebx, 0x00080068
    je .intent
    cmp ebx, 0x00282110
    je .lossy
    cmp ebx, 0x00280030
    je .spacing
    cmp ebx, 0x00181164
    je .imager_spacing
    cmp ebx, 0x7FE00010
    je .pixel
    jmp .ok
.nested:
    cmp dword [rel d_ctx], 1
    jne .ok
    cmp ebx, 0x00283002
    je .lutdesc
    cmp ebx, 0x00283006
    je .lutdata
    jmp .ok
.rows:
    DCM_US d_rows
.cols:
    DCM_US d_cols
.spp:
    DCM_US d_spp
.ba:
    DCM_US d_ba
.bs:
    DCM_US d_bs
.hb:
    DCM_US d_hb
.pr:
    DCM_US d_pr
.photo:
    DCM_TEXT d_photo, 20
.modality:
    DCM_TEXT d_modality, 20
.sop:
    DCM_TEXT d_sop, 68
.intent:
    DCM_TEXT d_intent, 20
.lossy:
    DCM_TEXT d_lossy, 8
.spacing:
    DCM_TEXT d_sp_s, 36
.imager_spacing:
    DCM_TEXT d_isp_s, 36
.voifn:
    DCM_TEXT d_fn_s, 20
.wc:
    DCM_DS d_wc, d_wc_s, DF_WC
.ww:
    DCM_DS d_ww, d_ww_s, DF_WW
.intercept:
    DCM_DS d_intercept, d_icpt_s, DF_RESCALE
.slope:
    DCM_DS d_slope, d_slope_s, DF_RESCALE
.frames:
    mov rdi, r12
    mov esi, r13d
    call ds_parse
    test eax, eax
    jz .bad
    cvttsd2si eax, xmm0
    mov [rel d_frames], eax
    jmp .ok
.pixel:
    mov [rel d_pix_ptr], r12
    mov eax, r13d
    mov [rel d_pix_len], rax
    or dword [rel d_flags], DF_PIXEL
    jmp .ok
.lutdesc:
    test dword [rel d_flags], DF_LUTDESC
    jnz .ok
    cmp r13d, 6
    jb .bad
    movzx eax, word [r12]
    test eax, eax
    jnz .n
    mov eax, 65536                      ; 0 entries means 2^16
.n:
    mov [rel d_lut_n], eax
    movzx eax, word [r12 + 2]
    mov [rel d_lut_first], eax          ; sign applied in dcm_voi_check (US or SS by Pixel Representation)
    movzx eax, word [r12 + 4]
    mov [rel d_lut_bits], eax
    or dword [rel d_flags], DF_LUTDESC
    jmp .ok
.lutdata:
    test dword [rel d_flags], DF_LUTDATA
    jnz .ok
    mov [rel d_lut_ptr], r12
    mov eax, r13d
    mov [rel d_lut_len], rax
    or dword [rel d_flags], DF_LUTDATA
    jmp .ok
.bad:
    mov eax, -1
    jmp .ret
.ok:
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; dcm_voi_check -> eax = 0 when the VOI settings are usable (also resolves the LUT function / sign)
dcm_voi_check:
    sub rsp, 8
    mov eax, [rel d_flags]
    and eax, DF_WC | DF_WW
    cmp eax, DF_WC | DF_WW
    jne .lut
    xor eax, eax                        ; VOI LUT Function: LINEAR (default), LINEAR_EXACT, SIGMOID
    cmp byte [rel d_fn_s], 0
    je .fn_set
    lea rdi, [rel d_fn_s]
    lea rsi, [rel s_fn_linear]
    call str_eq
    test eax, eax
    jnz .fn_linear
    lea rdi, [rel d_fn_s]
    lea rsi, [rel s_fn_exact]
    call str_eq
    mov ecx, 1
    test eax, eax
    jnz .fn_store
    lea rdi, [rel d_fn_s]
    lea rsi, [rel s_fn_sigmoid]
    call str_eq
    mov ecx, 2
    test eax, eax
    jnz .fn_store
    jmp .bad
.fn_linear:
    xor ecx, ecx
.fn_store:
    mov eax, ecx
.fn_set:
    mov [rel d_voifn], eax
    movsd xmm0, [rel d_ww]              ; LINEAR needs width >= 1, the others width > 0
    xorpd xmm1, xmm1
    test eax, eax
    jnz .w_pos
    movsd xmm1, [rel d_one]
    comisd xmm0, xmm1
    jb .bad
    jmp .ok
.w_pos:
    comisd xmm0, xmm1
    jbe .bad
    jmp .ok
.lut:
    and dword [rel d_flags], ~(DF_WC | DF_WW)   ; a lone Center or Width is ignored
    test dword [rel d_flags], DF_VOILUT
    jz .ok
    mov eax, [rel d_flags]
    and eax, DF_LUTDESC | DF_LUTDATA
    cmp eax, DF_LUTDESC | DF_LUTDATA
    jne .bad
    mov ecx, [rel d_lut_bits]
    cmp ecx, 8
    jb .bad
    cmp ecx, 16
    ja .bad
    mov eax, 1
    shl eax, cl
    dec eax
    cvtsi2sd xmm0, eax
    movsd [rel d_lutmax], xmm0
    mov eax, [rel d_lut_n]
    add rax, rax
    cmp rax, [rel d_lut_len]
    ja .bad
    cmp dword [rel d_pr], 0             ; first mapped value is SS for signed pixel data
    je .ok
    movsx eax, word [rel d_lut_first]
    mov [rel d_lut_first], eax
.ok:
    xor eax, eax
    add rsp, 8
    ret
.bad:
    mov eax, 1
    add rsp, 8
    ret

; dcm_text(rdi = dst, esi = capacity, rdx = src, ecx = length, r8d = 1 for the first value only):
; copy without leading / trailing blanks and NUL padding
dcm_text:
.lead:
    test ecx, ecx
    jz .copy
    cmp byte [rdx], ' '
    jne .copy
    inc rdx
    dec ecx
    jmp .lead
.copy:
    dec esi
    xor eax, eax
.c:
    cmp eax, ecx
    jae .end
    cmp eax, esi
    jae .end
    mov r9b, [rdx + rax]
    test r8d, r8d
    jz .store
    cmp r9b, '\'
    je .end
.store:
    mov [rdi + rax], r9b
    inc eax
    jmp .c
.end:
    test eax, eax
    jz .z
    cmp byte [rdi + rax - 1], ' '
    je .drop
    cmp byte [rdi + rax - 1], 0
    jne .z
.drop:
    dec eax
    jmp .end
.z:
    mov byte [rdi + rax], 0
    ret

; ds_parse(rdi = DS / IS text, esi = length) -> xmm0 = first value, eax = 1 if it is a number
; (exact for <= 15 significant digits and |exponent| <= 22, which covers DICOM's 16-byte DS)
ds_parse:
    xor r8, r8                          ; mantissa
    xor r9d, r9d                        ; decimal exponent
    xor r10d, r10d                      ; digits seen
    xor r11d, r11d                      ; negative
    mov ecx, esi
.lead:
    test ecx, ecx
    jz .bad
    cmp byte [rdi], ' '
    jne .sign
    inc rdi
    dec ecx
    jmp .lead
.sign:
    cmp byte [rdi], '-'
    jne .plus
    mov r11d, 1
    jmp .skip_sign
.plus:
    cmp byte [rdi], '+'
    jne .int
.skip_sign:
    inc rdi
    dec ecx
.int:
    test ecx, ecx
    jz .end
    movzx eax, byte [rdi]
    sub eax, '0'
    cmp eax, 9
    ja .dot
    inc r10d
    mov rdx, 100000000000000000
    cmp r8, rdx
    jae .int_drop
    imul r8, r8, 10
    add r8, rax
    jmp .int_next
.int_drop:
    inc r9d                             ; digit beyond precision: scale instead
.int_next:
    inc rdi
    dec ecx
    jmp .int
.dot:
    cmp byte [rdi], '.'
    jne .exp
    inc rdi
    dec ecx
.frac:
    test ecx, ecx
    jz .end
    movzx eax, byte [rdi]
    sub eax, '0'
    cmp eax, 9
    ja .exp
    inc r10d
    mov rdx, 100000000000000000
    cmp r8, rdx
    jae .frac_next
    imul r8, r8, 10
    add r8, rax
    dec r9d
.frac_next:
    inc rdi
    dec ecx
    jmp .frac
.exp:
    test ecx, ecx
    jz .end
    movzx eax, byte [rdi]
    or eax, 0x20
    cmp eax, 'e'
    jne .end
    inc rdi
    dec ecx
    xor edx, edx                        ; exponent value
    xor esi, esi                        ; exponent negative
    test ecx, ecx
    jz .bad
    cmp byte [rdi], '-'
    jne .eplus
    mov esi, 1
    jmp .eskip
.eplus:
    cmp byte [rdi], '+'
    jne .edig
.eskip:
    inc rdi
    dec ecx
.edig:
    test ecx, ecx
    jz .eend
    movzx eax, byte [rdi]
    sub eax, '0'
    cmp eax, 9
    ja .eend
    cmp edx, 1000
    jae .enext
    imul edx, edx, 10
    add edx, eax
.enext:
    inc rdi
    dec ecx
    jmp .edig
.eend:
    test esi, esi
    jz .eadd
    neg edx
.eadd:
    add r9d, edx
.end:
    test r10d, r10d
    jz .bad
    test ecx, ecx                       ; only blanks, NUL or a value separator may follow
    jz .convert
    movzx eax, byte [rdi]
    cmp eax, ' '
    je .convert
    cmp eax, '\'
    je .convert
    test eax, eax
    jnz .bad
.convert:
    cvtsi2sd xmm0, r8
    lea rdx, [rel d_pow10]
    test r9d, r9d
    js .negexp
.posexp:
    cmp r9d, 22
    jle .pos_last
    mulsd xmm0, [rdx + 22*8]
    sub r9d, 22
    jmp .posexp
.pos_last:
    mulsd xmm0, [rdx + r9*8]
    jmp .sign_apply
.negexp:
    neg r9d
.neg_loop:
    cmp r9d, 22
    jle .neg_last
    divsd xmm0, [rdx + 22*8]
    sub r9d, 22
    jmp .neg_loop
.neg_last:
    divsd xmm0, [rdx + r9*8]
.sign_apply:
    test r11d, r11d
    jz .ok
    xorpd xmm1, xmm1
    subsd xmm1, xmm0
    movapd xmm0, xmm1
.ok:
    mov eax, 1
    ret
.bad:
    xorpd xmm0, xmm0
    xor eax, eax
    ret

; str_eq(rdi, rsi = NUL-terminated strings) -> eax = 1 when equal
str_eq:
.l:
    mov al, [rdi]
    cmp al, [rsi]
    jne .no
    test al, al
    jz .yes
    inc rdi
    inc rsi
    jmp .l
.yes:
    mov eax, 1
    ret
.no:
    xor eax, eax
    ret

; dcm_modality(edi = LUT index) -> xmm0 = (stored value) * slope + intercept
dcm_modality:
    mov eax, edi
    sub eax, [rel d_soff]
    cvtsi2sd xmm0, eax
    mulsd xmm0, [rel d_slope]
    addsd xmm0, [rel d_intercept]
    ret

; dcm_lut_entry(edi = LUT index) -> eax = 16-bit presentation value
dcm_lut_entry:
    call dcm_modality                   ; m
    mov eax, [rel d_flags]
    and eax, DF_WC | DF_WW
    cmp eax, DF_WC | DF_WW
    je .window
    test dword [rel d_flags], DF_VOILUT
    jnz .lut
    movsd xmm1, [rel d_hi]              ; min..max: (m - lo) / (hi - lo)
    subsd xmm1, [rel d_lo]
    xorpd xmm2, xmm2
    comisd xmm1, xmm2
    jbe .zero
    subsd xmm0, [rel d_lo]
    divsd xmm0, xmm1
    jmp .present
.window:
    movsd xmm1, [rel d_wc]
    movsd xmm2, [rel d_ww]
    mov ecx, [rel d_voifn]
    cmp ecx, 1
    je .exact
    cmp ecx, 2
    je .sigmoid
    subsd xmm1, [rel d_halfd]           ; LINEAR (C.11.2.1.2.1): t = c - 0.5, h = (w - 1) / 2
    movapd xmm3, xmm2
    subsd xmm3, [rel d_one]
    movapd xmm4, xmm3
    divsd xmm4, [rel d_two]
    movapd xmm5, xmm1
    subsd xmm5, xmm4
    comisd xmm0, xmm5
    jbe .zero                           ; m <= t - h
    addsd xmm4, xmm1
    comisd xmm0, xmm4
    ja .one                             ; m > t + h
    subsd xmm0, xmm1
    divsd xmm0, xmm3
    addsd xmm0, [rel d_halfd]
    jmp .present
.exact:
    movapd xmm3, xmm2                   ; LINEAR_EXACT: h = w / 2
    divsd xmm3, [rel d_two]
    movapd xmm4, xmm1
    subsd xmm4, xmm3
    comisd xmm0, xmm4
    jbe .zero
    movapd xmm4, xmm1
    addsd xmm4, xmm3
    comisd xmm0, xmm4
    ja .one
    subsd xmm0, xmm1
    divsd xmm0, xmm2
    addsd xmm0, [rel d_halfd]
    jmp .present
.sigmoid:
    subsd xmm0, xmm1                    ; SIGMOID: 1 / (1 + exp(-4 (m - c) / w))
    mulsd xmm0, [rel d_m4]
    divsd xmm0, xmm2
    maxsd xmm0, [rel d_m700]
    minsd xmm0, [rel d_700]
    movsd [rel d_tmp], xmm0
    fld qword [rel d_tmp]               ; exp(x) = 2^(x log2 e) on the x87 unit
    fldl2e
    fmulp st1, st0
    fld st0
    frndint
    fsub st1, st0
    fxch st1
    f2xm1
    fld1
    faddp st1, st0
    fscale
    fstp st1
    fstp qword [rel d_tmp]
    movsd xmm0, [rel d_tmp]
    addsd xmm0, [rel d_one]
    movsd xmm1, [rel d_one]
    divsd xmm1, xmm0
    movapd xmm0, xmm1
    jmp .present
.lut:
    cvtsd2si eax, xmm0                  ; VOI LUT: entry rint(m) - first, clamped to the table
    sub eax, [rel d_lut_first]
    jns .lo_ok
    xor eax, eax
.lo_ok:
    mov ecx, [rel d_lut_n]
    dec ecx
    cmp eax, ecx
    cmovg eax, ecx
    mov rdx, [rel d_lut_ptr]
    movzx eax, word [rdx + rax*2]
    cvtsi2sd xmm0, eax
    divsd xmm0, [rel d_lutmax]
    jmp .present
.zero:
    xorpd xmm0, xmm0
    jmp .present
.one:
    movsd xmm0, [rel d_one]
.present:
    test dword [rel d_flags], DF_MONO1
    jz .clamp
    movsd xmm1, [rel d_one]
    subsd xmm1, xmm0
    movapd xmm0, xmm1
.clamp:
    xorpd xmm1, xmm1
    maxsd xmm0, xmm1
    minsd xmm0, [rel d_one]
    mulsd xmm0, [rel d_65535]
    cvtsd2si eax, xmm0                  ; round half to even
    ret

; dcm_pixels: stored values -> LUT indices -> 16-bit presentation values in g_pix
dcm_pixels:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r12d, [rel d_rows]
    imul r12d, [rel d_cols]
    mov rsi, [rel d_pix_ptr]
    lea rdi, [rel g_pix]
    mov ecx, [rel d_bs]
    mov r8d, 1
    shl r8d, cl
    dec r8d                             ; Bits Stored mask: bits above it (old overlays) are dropped
    xor r9d, r9d
    cmp dword [rel d_pr], 0
    je .sign_set
    dec ecx
    mov r9d, 1
    shl r9d, cl                         ; signed: index = stored ^ sign bit (offset binary)
.sign_set:
    mov [rel d_soff], r9d
    mov r10d, 0xFFFF
    xor r11d, r11d
    xor ecx, ecx
    cmp dword [rel d_ba], 8
    je .p8
.p16:
    cmp ecx, r12d
    jae .range
    movzx eax, word [rsi + rcx*2]
    and eax, r8d
    xor eax, r9d
    mov [rdi + rcx*2], ax
    cmp eax, r10d
    cmovb r10d, eax
    cmp eax, r11d
    cmova r11d, eax
    inc ecx
    jmp .p16
.p8:
    cmp ecx, r12d
    jae .range
    movzx eax, byte [rsi + rcx]
    and eax, r8d
    xor eax, r9d
    mov [rdi + rcx*2], ax
    cmp eax, r10d
    cmovb r10d, eax
    cmp eax, r11d
    cmova r11d, eax
    inc ecx
    jmp .p8
.range:
    mov r13d, r10d
    mov r14d, r11d
    mov edi, r13d                       ; min..max VOI range in modality units
    call dcm_modality
    movsd [rel d_lo], xmm0
    mov edi, r14d
    call dcm_modality
    movsd xmm1, [rel d_lo]
    movapd xmm2, xmm0
    minsd xmm0, xmm1
    maxsd xmm2, xmm1
    movsd [rel d_lo], xmm0
    movsd [rel d_hi], xmm2
    mov ebx, r13d
.lut:
    cmp ebx, r14d
    ja .map
    mov edi, ebx
    call dcm_lut_entry
    lea rdx, [rel g_lut16]
    mov [rdx + rbx*2], ax
    inc ebx
    jmp .lut
.map:
    lea rdi, [rel g_pix]
    lea rdx, [rel g_lut16]
    xor ecx, ecx
.m:
    cmp ecx, r12d
    jae .done
    movzx eax, word [rdi + rcx*2]
    movzx eax, word [rdx + rax*2]
    mov [rdi + rcx*2], ax
    inc ecx
    jmp .m
.done:
    lea rax, [rel g_pix]
    mov [rel g_iptr], rax
    mov eax, [rel d_cols]
    mov [rel g_iw], eax
    mov eax, [rel d_rows]
    mov [rel g_ih], eax
    mov eax, r12d
    add rax, rax
    mov [rel g_isize], rax
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; dcm_warnings -> eax = bit 0 DICOM Modality contradicts the classifier, bit 1 FOR PROCESSING,
; bit 2 lossy compression upstream (0 for raw input)
dcm_warnings:
    push rbx
    xor ebx, ebx
    cmp byte [rel g_dcm], 0
    je .ret
    lea rdi, [rel d_modality]
    lea rsi, [rel s_px]
    call str_eq
    test eax, eax
    jz .io
    cmp dword [rel g_modality], 3       ; PX must be read as Panoramic_OPG
    je .intent
    or ebx, 1
    jmp .intent
.io:
    lea rdi, [rel d_modality]
    lea rsi, [rel s_io]
    call str_eq
    test eax, eax
    jz .intent
    mov eax, [rel g_modality]           ; IO must be Periapical or Bitewing
    dec eax
    cmp eax, 1
    jbe .intent
    or ebx, 1
.intent:
    lea rdi, [rel d_intent]
    lea rsi, [rel s_processing]
    call str_eq
    test eax, eax
    jz .lossy
    or ebx, 2
.lossy:
    lea rdi, [rel d_lossy]
    lea rsi, [rel s_lossy01]
    call str_eq
    test eax, eax
    jz .ret
    or ebx, 4
.ret:
    mov eax, ebx
    pop rbx
    ret

; dcm_report: TSV header line describing the DICOM source + clinical cross-check warnings
dcm_report:
    push rbx
    cmp byte [rel g_dcm], 0
    je .ret
    lea rdi, [rel s_dcm_a]
    call out_str
    lea rdi, [rel d_modality]
    call out_or_dash
    lea rdi, [rel s_dcm_photo]
    call out_str
    lea rdi, [rel d_photo]
    call out_str
    lea rdi, [rel s_dcm_bits]
    call out_str
    mov edi, [rel d_bs]
    call out_u32
    mov edi, '/'
    call out_chr
    mov edi, [rel d_ba]
    call out_u32
    lea rdi, [rel s_dcm_signed]
    call out_str
    mov edi, [rel d_pr]
    call out_u32
    lea rdi, [rel s_dcm_rescale]
    call out_str
    test dword [rel d_flags], DF_RESCALE
    jz .no_rescale
    lea rdi, [rel d_slope_s]
    call out_or_dash
    mov edi, '/'
    call out_chr
    lea rdi, [rel d_icpt_s]
    call out_or_dash
    jmp .voi
.no_rescale:
    lea rdi, [rel s_dcm_none]
    call out_str
.voi:
    lea rdi, [rel s_dcm_voi]
    call out_str
    mov eax, [rel d_flags]
    and eax, DF_WC | DF_WW
    cmp eax, DF_WC | DF_WW
    jne .voi_lut
    lea rdi, [rel s_dcm_window]
    call out_str
    lea rdi, [rel d_wc_s]
    call out_str
    mov edi, '/'
    call out_chr
    lea rdi, [rel d_ww_s]
    call out_str
    mov edi, ':'
    call out_chr
    lea rdi, [rel s_fn_linear]
    mov eax, [rel d_voifn]
    lea rcx, [rel s_fn_exact]
    cmp eax, 1
    cmove rdi, rcx
    lea rcx, [rel s_fn_sigmoid]
    cmp eax, 2
    cmove rdi, rcx
    call out_str
    jmp .spacing
.voi_lut:
    test dword [rel d_flags], DF_VOILUT
    jz .minmax
    lea rdi, [rel s_dcm_lut]
    call out_str
    mov edi, [rel d_lut_n]
    call out_u32
    jmp .spacing
.minmax:
    lea rdi, [rel s_dcm_minmax]
    call out_str
.spacing:
    lea rdi, [rel s_dcm_spacing]
    call out_str
    lea rdi, [rel d_sp_s]
    cmp byte [rdi], 0
    jne .sp
    lea rdi, [rel d_isp_s]
.sp:
    call out_or_dash
    lea rdi, [rel s_dcm_sop]
    call out_str
    lea rdi, [rel d_sop]
    call out_or_dash
    mov edi, 10
    call out_chr
    call dcm_warnings
    mov ebx, eax
    test ebx, 1
    jz .w2
    lea rdi, [rel s_w_mod_a]
    call out_str
    lea rdi, [rel d_modality]
    call out_str
    lea rdi, [rel s_w_mod_b]
    call out_str
    mov eax, [rel g_modality]
    shl eax, 4
    lea rdi, [rel modality_names]
    add rdi, rax
    call out_str
    lea rdi, [rel s_w_mod_c]
    call out_str
.w2:
    test ebx, 2
    jz .w3
    lea rdi, [rel s_w_proc]
    call out_str
.w3:
    test ebx, 4
    jz .ret
    lea rdi, [rel s_w_lossy]
    call out_str
.ret:
    pop rbx
    ret

; dcm_short: compact DICOM tag + warnings for status lines / the TUI ("  ! DICOM PX vs classifier ...")
dcm_short_warnings:
    push rbx
    call dcm_warnings
    mov ebx, eax
    test ebx, 1
    jz .w2
    lea rdi, [rel s_ws_mod]
    call out_str
    lea rdi, [rel d_modality]
    call out_str
    lea rdi, [rel s_ws_mod2]
    call out_str
    mov eax, [rel g_modality]
    shl eax, 4
    lea rdi, [rel modality_names]
    add rdi, rax
    call out_str
.w2:
    test ebx, 2
    jz .w3
    lea rdi, [rel s_ws_proc]
    call out_str
.w3:
    test ebx, 4
    jz .ret
    lea rdi, [rel s_ws_lossy]
    call out_str
.ret:
    pop rbx
    ret

; dcm_tag: "DICOM <Modality> <photometric> <bits stored>-bit " when the input was DICOM
dcm_tag:
    sub rsp, 8
    cmp byte [rel g_dcm], 0
    je .ret
    lea rdi, [rel s_tag_dicom]
    call out_str
    lea rdi, [rel d_modality]
    call out_or_dash
    mov edi, ' '
    call out_chr
    lea rdi, [rel d_photo]
    call out_str
    mov edi, ' '
    call out_chr
    mov edi, [rel d_bs]
    call out_u32
    lea rdi, [rel s_tag_bit]
    call out_str
.ret:
    add rsp, 8
    ret

; out_or_dash(rdi = string): the string, or "-" when empty
out_or_dash:
    cmp byte [rdi], 0
    jne out_str
    lea rdi, [rel s_dcm_none]
    jmp out_str
