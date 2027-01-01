; sha256_avx2.asm - FIPS 180-4 SHA-256 used to verify the mmap'd weights before any VRAM upload.
; Scalar rounds with the AVX2-generation BMI1/BMI2 ops (rorx, andn); cpu_check guarantees them.
; sha256(rdi = data, rsi = length, rdx = 32-byte digest out)

SEC_RODATA
align 64
sha_k:
    dd 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5
    dd 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174
    dd 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da
    dd 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967
    dd 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85
    dd 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070
    dd 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3
    dd 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
sha_h0:
    dd 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19

SEC_BSS
alignb 64
sha_state:      resd 8
sha_w:          resd 64
sha_tail:       resb 128

section .text

sha256:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r12, rdi
    mov r13, rsi
    mov r14, rdx
    lea rdi, [rel sha_state]
    lea rsi, [rel sha_h0]
    mov ecx, 8
    rep movsd
    mov r15, r13
.full:
    cmp r15, 64
    jb .tail
    mov rdi, r12
    call sha256_block
    add r12, 64
    sub r15, 64
    jmp .full
.tail:                                  ; last partial block + 0x80 + zero pad + bit length (big endian)
    lea rbx, [rel sha_tail]
    mov rdi, rbx
    xor eax, eax
    mov ecx, 128
    rep stosb
    mov rdi, rbx
    mov rsi, r12
    mov rcx, r15
    rep movsb
    mov byte [rbx + r15], 0x80
    mov rax, r13
    shl rax, 3
    bswap rax
    cmp r15, 56
    jae .two
    mov [rbx + 56], rax
    mov rdi, rbx
    call sha256_block
    jmp .out
.two:
    mov [rbx + 120], rax
    mov rdi, rbx
    call sha256_block
    lea rdi, [rbx + 64]
    call sha256_block
.out:
    lea rsi, [rel sha_state]
    xor ecx, ecx
.word:
    mov eax, [rsi + rcx*4]
    bswap eax
    mov [r14 + rcx*4], eax
    inc ecx
    cmp ecx, 8
    jb .word
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; sha256_block(rdi = 64-byte block): compress into sha_state
sha256_block:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    lea rsi, [rel sha_w]
    xor ecx, ecx
.load:                                  ; W[0..15]: big-endian message words
    mov eax, [rdi + rcx*4]
    bswap eax
    mov [rsi + rcx*4], eax
    inc ecx
    cmp ecx, 16
    jb .load
.expand:                                ; W[t] = s1(W[t-2]) + W[t-7] + s0(W[t-15]) + W[t-16]
    mov eax, [rsi + rcx*4 - 60]
    rorx ebx, eax, 7
    rorx edx, eax, 18
    xor ebx, edx
    shr eax, 3
    xor ebx, eax
    mov eax, [rsi + rcx*4 - 8]
    rorx edx, eax, 17
    rorx r8d, eax, 19
    xor edx, r8d
    shr eax, 10
    xor edx, eax
    add ebx, edx
    add ebx, [rsi + rcx*4 - 64]
    add ebx, [rsi + rcx*4 - 28]
    mov [rsi + rcx*4], ebx
    inc ecx
    cmp ecx, 64
    jb .expand
    lea rbp, [rel sha_state]
    mov r8d, [rbp]                      ; a..h = r8d..r15d
    mov r9d, [rbp + 4]
    mov r10d, [rbp + 8]
    mov r11d, [rbp + 12]
    mov r12d, [rbp + 16]
    mov r13d, [rbp + 20]
    mov r14d, [rbp + 24]
    mov r15d, [rbp + 28]
    lea rdi, [rel sha_k]
    xor ecx, ecx
.round:
    rorx eax, r12d, 6
    rorx ebx, r12d, 11
    xor eax, ebx
    rorx ebx, r12d, 25
    xor eax, ebx                        ; S1(e)
    mov ebx, r12d
    and ebx, r13d
    andn edx, r12d, r14d
    xor ebx, edx                        ; Ch(e, f, g)
    add eax, ebx
    add eax, r15d
    add eax, [rdi + rcx*4]
    add eax, [rsi + rcx*4]              ; T1
    rorx ebx, r8d, 2
    rorx edx, r8d, 13
    xor ebx, edx
    rorx edx, r8d, 22
    xor ebx, edx                        ; S0(a)
    mov edx, r8d
    or edx, r9d
    and edx, r10d
    mov r15d, r8d                       ; h is dead: reuse as temp
    and r15d, r9d
    or edx, r15d                        ; Maj(a, b, c)
    add ebx, edx                        ; T2
    mov r15d, r14d
    mov r14d, r13d
    mov r13d, r12d
    lea r12d, [r11 + rax]
    mov r11d, r10d
    mov r10d, r9d
    mov r9d, r8d
    lea r8d, [rax + rbx]
    inc ecx
    cmp ecx, 64
    jb .round
    add [rbp], r8d
    add [rbp + 4], r9d
    add [rbp + 8], r10d
    add [rbp + 12], r11d
    add [rbp + 16], r12d
    add [rbp + 20], r13d
    add [rbp + 24], r14d
    add [rbp + 28], r15d
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
