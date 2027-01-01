; os_abi.inc - Win64 / Linux x86-64 ABI unification and OS wrappers for dentasm.
;
; Internal convention on both OSes: args rdi, rsi, rdx, rcx, r8, r9; result rax (2nd: rdx);
; rbx, rbp, r12-r15 survive calls; every other GPR and all xmm/ymm are clobbered by any call.
; rsp is 16-byte aligned at every call site and only plain call/ret pairs are used (CET shadow
; stack safe). External code (kernel32, libdl, the CUDA driver) is only reached via CALL_ABI.
; Windows never sees a raw syscall; Linux uses raw syscalls for file I/O and exit.

%ifdef WIN64
  %define ABI_NREG    4
  %define ABI_SHADOW  32
  %define ABI_A1      rcx
  %define ABI_A2      rdx
  %define ABI_A3      r8
  %define ABI_A4      r9
  %define SEC_RODATA  section .rdata rdata align=64
  %define RODATA_NAME .rdata
  %define SEC_BSS     section .bss bss align=4096
%elifdef LINUX64
  %define ABI_NREG    6
  %define ABI_SHADOW  0
  %define ABI_A1      rdi
  %define ABI_A2      rsi
  %define ABI_A3      rdx
  %define ABI_A4      rcx
  %define ABI_A5      r8
  %define ABI_A6      r9
  %define SEC_RODATA  section .rodata align=64
  %define RODATA_NAME .rodata
  %define SEC_BSS     section .bss nobits alloc noexec write align=4096
  section .note.GNU-stack noalloc noexec nowrite progbits
%else
  %error "assemble with -DWIN64 or -DLINUX64"
%endif

%define __REG_rax
%define __REG_rbx
%define __REG_rcx
%define __REG_rdx
%define __REG_rsi
%define __REG_rdi
%define __REG_rbp
%define __REG_rsp
%define __REG_r8
%define __REG_r9
%define __REG_r10
%define __REG_r11
%define __REG_r12
%define __REG_r13
%define __REG_r14
%define __REG_r15

; ABI_LOAD reg, operand: number/%define/expression -> mov imm, register -> mov, label -> lea [rel],
; [memory] -> 64-bit load.
%macro ABI_LOAD 2
  %ifnum %2
    mov %1, %2
  %elifid %2
    %ifdef __REG_%2
      mov %1, %2
    %else
      lea %1, [rel %2]
    %endif
  %else
    mov %1, %2
  %endif
%endmacro

; CALL_ABI target, arg1..arg11
; Win64: rcx rdx r8 r9, then stack after the 32-byte shadow space. SysV: rdi rsi rdx rcx r8 r9, then
; stack. rsp must be 16-byte aligned on entry; the frame is rounded to 16 and released after the call.
; Operands must not be rsp-relative nor an argument register (rdi rsi rdx rcx r8 r9) of the target
; ABI; rax is a valid operand only when every argument goes in a register.
%macro CALL_ABI 1-12
  %assign %%n %0-1
  %assign %%ns 0
  %if %%n > ABI_NREG
    %assign %%ns %%n-ABI_NREG
  %endif
  %assign %%fr ((ABI_SHADOW + 8*%%ns + 15) / 16) * 16
  %if %%fr
    sub rsp, %%fr
  %endif
  %rotate 1
  %assign %%i 0
  %rep %%n
    %if %%i >= ABI_NREG
      ABI_LOAD rax, %1
      mov [rsp + ABI_SHADOW + 8*(%%i-ABI_NREG)], rax
    %endif
    %rotate 1
    %assign %%i %%i+1
  %endrep
  %rotate 1
  %assign %%i 0
  %rep %%n
    %if %%i == 0
      ABI_LOAD ABI_A1, %1
    %elif %%i == 1
      ABI_LOAD ABI_A2, %1
    %elif %%i == 2
      ABI_LOAD ABI_A3, %1
    %elif %%i == 3
      ABI_LOAD ABI_A4, %1
    %elif %%i == 4 && ABI_NREG > 4
      ABI_LOAD ABI_A5, %1
    %elif %%i == 5 && ABI_NREG > 5
      ABI_LOAD ABI_A6, %1
    %endif
    %rotate 1
    %assign %%i %%i+1
  %endrep
  call %1
  %if %%fr
    add rsp, %%fr
  %endif
%endmacro

%ifdef LINUX64
; SYS nr, args...: raw Linux syscall (rdi rsi rdx r10 r8 r9); same operand rules as CALL_ABI
%macro SYS 1-7
  %if %0 > 1
    ABI_LOAD rdi, %2
  %endif
  %if %0 > 2
    ABI_LOAD rsi, %3
  %endif
  %if %0 > 3
    ABI_LOAD rdx, %4
  %endif
  %if %0 > 4
    ABI_LOAD r10, %5
  %endif
  %if %0 > 5
    ABI_LOAD r8, %6
  %endif
  %if %0 > 6
    ABI_LOAD r9, %7
  %endif
  mov eax, %1
  syscall
%endmacro
%endif

; OS_MMAP_RO path -> rax = read-only view (0 = failure), rdx = size in bytes
%macro OS_MMAP_RO 1
  ABI_LOAD rdi, %1
  call os_mmap_ro
%endmacro

; OS_LOAD_CUDA -> rax = vendor-signed driver library handle (0 = not installed)
%macro OS_LOAD_CUDA 0
  lea rdi, [rel s_cuda_lib]
  call os_dlopen
%endmacro

%ifdef WIN64
extern __imp_LoadLibraryA, __imp_GetProcAddress, __imp_CreateFileA, __imp_GetFileSizeEx
extern __imp_CreateFileMappingA, __imp_MapViewOfFile, __imp_UnmapViewOfFile, __imp_GetStdHandle
extern __imp_ReadFile, __imp_WriteFile, __imp_CloseHandle, __imp_ExitProcess
%else
extern dlopen, dlsym
%endif

SEC_RODATA
%ifdef WIN64
s_cuda_lib:     db "nvcuda.dll", 0
s_kernel32:     db "kernel32.dll", 0
s_getcmdline:   db "GetCommandLineA", 0
s_qpc:          db "QueryPerformanceCounter", 0
s_qpf:          db "QueryPerformanceFrequency", 0
s_modname:      db "GetModuleFileNameA", 0
s_getenv:       db "GetEnvironmentVariableA", 0
%else
s_cuda_lib:     db "libcuda.so.1", 0
s_proc_exe:     db "/proc/self/exe", 0
%endif

SEC_BSS
g_argc:         resq 1
g_argv:         resq 1                  ; char **
g_exit_code:    resq 1
%ifdef WIN64
g_hstd:         resq 3                  ; stdin, stdout, stderr
g_iobytes:      resq 1                  ; ReadFile/WriteFile count, GetFileSizeEx result
g_qpc_fn:       resq 1
g_qpc_freq:     resq 1
g_qpc_now:      resq 1
g_argvbuf:      resq MAX_ARGS
g_cmdbuf:       resb 32768 + MAX_ARGS + 16
%else
g_stat:         resb 144                ; struct stat (st_size at +48)
g_envp:         resq 1                  ; char **
%endif

section .text

; os_init(rdi = initial rsp on Linux): standard handles (Win64) and argc/argv
os_init:
%ifdef WIN64
    push rbx
    push r12
    push r13
    CALL_ABI [rel __imp_GetStdHandle], -10
    mov [rel g_hstd], rax
    CALL_ABI [rel __imp_GetStdHandle], -11
    mov [rel g_hstd + 8], rax
    CALL_ABI [rel __imp_GetStdHandle], -12
    mov [rel g_hstd + 16], rax
    lea rbx, [rel g_argvbuf]
    xor r12d, r12d
    lea rdi, [rel s_getcmdline]
    call os_k32sym
    test rax, rax
    jz .done
    CALL_ABI rax
    ; split: blanks separate arguments, double quotes group (no backslash escapes)
    mov rsi, rax
    lea rdi, [rel g_cmdbuf]
.next:
    mov al, [rsi]
    cmp al, ' '
    je .blank
    cmp al, 9
    je .blank
    test al, al
    jz .done
    cmp r12d, MAX_ARGS
    jae .done
    mov [rbx + r12*8], rdi
    inc r12d
    xor edx, edx                        ; inside quotes
.char:
    mov al, [rsi]
    test al, al
    jz .arg_end
    inc rsi
    cmp al, '"'
    jne .plain
    xor edx, 1
    jmp .char
.plain:
    test edx, edx
    jnz .put
    cmp al, ' '
    je .arg_end
    cmp al, 9
    je .arg_end
.put:
    mov [rdi], al
    inc rdi
    jmp .char
.arg_end:
    mov byte [rdi], 0
    inc rdi
    jmp .next
.blank:
    inc rsi
    jmp .next
.done:
    mov [rel g_argc], r12
    mov [rel g_argv], rbx
    pop r13
    pop r12
    pop rbx
    ret
%else
    mov rax, [rdi]
    mov [rel g_argc], rax
    lea rcx, [rdi + 8]
    mov [rel g_argv], rcx
    lea rcx, [rcx + rax*8 + 8]          ; envp follows argv's NULL
    mov [rel g_envp], rcx
    ret
%endif

; os_getenv(rdi = name, rsi = buffer, rdx = size) -> rax = value length in the NUL-terminated buffer,
; 0 when unset, empty or too long
os_getenv:
    mov byte [rsi], 0
%ifdef WIN64
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12, rsi
    mov r13, rdx
    lea rdi, [rel s_getenv]
    call os_k32sym
    test rax, rax
    jz .none
    CALL_ABI rax, rbx, r12, r13
    mov eax, eax                        ; DWORD; >= size means it did not fit
    cmp rax, r13
    jb .ret
.none:
    mov byte [r12], 0
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret
%else
    mov r8, [rel g_envp]
.var:
    mov r9, [r8]
    test r9, r9
    jz .none
    add r8, 8
    mov r10, rdi
.cmp:
    mov al, [r10]
    test al, al
    jz .name
    cmp al, [r9]
    jne .var
    inc r10
    inc r9
    jmp .cmp
.name:
    cmp byte [r9], '='
    jne .var
    inc r9
    xor eax, eax
.copy:
    mov cl, [r9 + rax]
    test cl, cl
    jz .end
    lea r10, [rax + 1]
    cmp r10, rdx
    jae .none
    mov [rsi + rax], cl
    inc rax
    jmp .copy
.end:
    mov byte [rsi + rax], 0
    ret
.none:
    mov byte [rsi], 0
    xor eax, eax
    ret
%endif

; os_write(edi = 1 stdout | 2 stderr, rsi = buf, rdx = len) -> rax = 0 ok, -1 error
os_write:
    push rbx
    push r12
    push r13
    mov r12, rsi
    mov r13, rdx
%ifdef WIN64
    mov eax, edi
    lea rbx, [rel g_hstd]
    mov rbx, [rbx + rax*8]
.loop:
    test r13, r13
    jz .ok
    CALL_ABI [rel __imp_WriteFile], rbx, r12, r13, g_iobytes, 0
    test eax, eax
    jz .err
    mov eax, [rel g_iobytes]
    test eax, eax
    jz .err
%else
    mov ebx, edi
.loop:
    test r13, r13
    jz .ok
    SYS 1, rbx, r12, r13
    cmp rax, -4                         ; EINTR
    je .loop
    test rax, rax
    jle .err
%endif
    add r12, rax
    sub r13, rax
    jmp .loop
.ok:
    xor eax, eax
    jmp .ret
.err:
    mov rax, -1
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; os_read(rdi = buf, rsi = max) -> rax = bytes read from stdin (0 = end of input or error)
os_read:
    push rbx
    push r12
    push r13
    mov r12, rdi
    mov r13, rsi
%ifdef WIN64
    mov rbx, [rel g_hstd]
    CALL_ABI [rel __imp_ReadFile], rbx, r12, r13, g_iobytes, 0
    test eax, eax
    jz .eof                             ; ERROR_BROKEN_PIPE ends a pipe
    mov eax, [rel g_iobytes]
    jmp .ret
%else
.again:
    SYS 0, 0, r12, r13
    cmp rax, -4
    je .again
    test rax, rax
    jns .ret
%endif
.eof:
    xor eax, eax
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; os_mmap_ro(rdi = path) -> rax = read-only view (0 = failure), rdx = size
os_mmap_ro:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov rbx, rdi
%ifdef WIN64
    CALL_ABI [rel __imp_CreateFileA], rbx, 0x80000000, 1, 0, 3, 0x80, 0   ; GENERIC_READ, SHARE_READ, OPEN_EXISTING
    cmp rax, -1
    je .fail
    mov r12, rax
    xor r14d, r14d
    CALL_ABI [rel __imp_GetFileSizeEx], r12, g_iobytes
    mov r13, [rel g_iobytes]
    test eax, eax
    jz .close
    test r13, r13
    jz .close
    CALL_ABI [rel __imp_CreateFileMappingA], r12, 0, 2, 0, 0, 0             ; PAGE_READONLY
    test rax, rax
    jz .close
    mov r15, rax
    CALL_ABI [rel __imp_MapViewOfFile], r15, 4, 0, 0, 0                     ; FILE_MAP_READ
    mov r14, rax
    CALL_ABI [rel __imp_CloseHandle], r15                                  ; the view keeps it alive
.close:
    CALL_ABI [rel __imp_CloseHandle], r12
    test r14, r14
    jz .fail
%else
    SYS 2, rbx, 0, 0                    ; open(path, O_RDONLY)
    test rax, rax
    js .fail
    mov r12, rax
    mov r14, -1
    SYS 5, r12, g_stat                  ; fstat
    mov r13, [rel g_stat + 48]
    test rax, rax
    jnz .close
    test r13, r13
    jle .close
    SYS 9, 0, r13, 1, 2, r12, 0         ; mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0)
    mov r14, rax
.close:
    SYS 3, r12                          ; close(fd): the mapping stays valid
    cmp r14, -4095
    jae .fail                           ; -1 sentinel or -errno
%endif
    mov rax, r14
    mov rdx, r13
    jmp .ret
.fail:
    xor eax, eax
    xor edx, edx
.ret:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; os_exe_path(rdi = buf, rsi = size) -> rax = length of this executable's full path in buf (no NUL),
; 0 if unknown or it does not fit
os_exe_path:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12, rsi
%ifdef WIN64
    lea rdi, [rel s_modname]
    call os_k32sym
    test rax, rax
    jz .none
    CALL_ABI rax, 0, rbx, r12           ; GetModuleFileNameA(NULL = this exe, buf, size)
    mov eax, eax                        ; DWORD
%else
    SYS 89, s_proc_exe, rbx, r12        ; readlink
%endif
    test rax, rax
    jle .none
    cmp rax, r12
    jb .ret                             ; length == size: truncated
.none:
    xor eax, eax
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; os_write_file(rdi = path, rsi = buf, rdx = len) -> eax = 0 ok, -1 error (creates or truncates)
os_write_file:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov rbx, rdi
    mov r12, rsi
    mov r13, rdx
    xor r15d, r15d
%ifdef WIN64
    CALL_ABI [rel __imp_CreateFileA], rbx, 0x40000000, 0, 0, 2, 0x80, 0    ; GENERIC_WRITE, CREATE_ALWAYS
    cmp rax, -1
    je .fail
    mov r14, rax
.write:
    test r13, r13
    jz .close
    CALL_ABI [rel __imp_WriteFile], r14, r12, r13, g_iobytes, 0
    test eax, eax
    jz .werr
    mov eax, [rel g_iobytes]
    test eax, eax
    jz .werr
    add r12, rax
    sub r13, rax
    jmp .write
.werr:
    mov r15d, -1
.close:
    CALL_ABI [rel __imp_CloseHandle], r14
%else
    SYS 2, rbx, 0x241, 420              ; open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644)
    test rax, rax
    js .fail
    mov r14, rax
.write:
    test r13, r13
    jz .close
    SYS 1, r14, r12, r13
    cmp rax, -4
    je .write
    test rax, rax
    jle .werr
    add r12, rax
    sub r13, rax
    jmp .write
.werr:
    mov r15d, -1
.close:
    SYS 3, r14
%endif
    mov eax, r15d
    jmp .ret
.fail:
    mov eax, -1
.ret:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; os_unmap(rdi = view, rsi = size)
os_unmap:
    sub rsp, 8
%ifdef WIN64
    CALL_ABI [rel __imp_UnmapViewOfFile], rdi
%else
    SYS 11, rdi, rsi
%endif
    add rsp, 8
    ret

; os_dlopen(rdi = library name) -> rax = handle
os_dlopen:
    sub rsp, 8
%ifdef WIN64
    CALL_ABI [rel __imp_LoadLibraryA], rdi
%else
    CALL_ABI dlopen wrt ..plt, rdi, 2   ; RTLD_NOW
%endif
    add rsp, 8
    ret

; os_dlsym(rdi = handle, rsi = symbol name) -> rax = address
os_dlsym:
    sub rsp, 8
%ifdef WIN64
    CALL_ABI [rel __imp_GetProcAddress], rdi, rsi
%else
    CALL_ABI dlsym wrt ..plt, rdi, rsi
%endif
    add rsp, 8
    ret

%ifdef WIN64
; os_k32sym(rdi = export name) -> rax = kernel32 function or 0. Extra kernel32 functions are resolved
; at run time so the static IAT stays at the 12 audited imports.
os_k32sym:
    push rbx
    mov rbx, rdi
    CALL_ABI [rel __imp_LoadLibraryA], s_kernel32
    test rax, rax
    jz .ret
    CALL_ABI [rel __imp_GetProcAddress], rax, rbx
.ret:
    pop rbx
    ret
%endif

; os_ticks_us -> rax = monotonic microseconds (0 if no clock)
os_ticks_us:
%ifdef WIN64
    sub rsp, 8
    mov rax, [rel g_qpc_fn]
    test rax, rax
    jnz .count
    lea rdi, [rel s_qpf]
    call os_k32sym
    test rax, rax
    jz .zero
    CALL_ABI rax, g_qpc_freq
    lea rdi, [rel s_qpc]
    call os_k32sym
    mov [rel g_qpc_fn], rax
    test rax, rax
    jz .zero
.count:
    cmp qword [rel g_qpc_freq], 0
    je .zero
    CALL_ABI rax, g_qpc_now
    mov rax, [rel g_qpc_now]
    mov ecx, 1000000
    mul rcx
    div qword [rel g_qpc_freq]
    add rsp, 8
    ret
.zero:
    xor eax, eax
    add rsp, 8
    ret
%else
    sub rsp, 24
    SYS 228, 1, rsp                     ; clock_gettime(CLOCK_MONOTONIC, rsp)
    mov rax, [rsp + 8]
    xor edx, edx
    mov ecx, 1000
    div rcx
    mov rcx, [rsp]
    imul rcx, rcx, 1000000
    add rax, rcx
    add rsp, 24
    ret
%endif

; os_exit(edi = status): restores the terminal if the TUI owns it, then exits; does not return
os_exit:
    sub rsp, 8
    mov [rel g_exit_code], edi
    cmp byte [rel g_tui], 0
    je .bye
    call tui_leave
    cmp dword [rel g_exit_code], 0
    je .bye
    lea rdi, [rel g_msg]                ; keep the reason visible after leaving the alternate screen
    call out_str
    mov edi, 10
    call out_chr
    mov edi, 2
    call out_flush
.bye:
    mov edi, [rel g_exit_code]
%ifdef WIN64
    CALL_ABI [rel __imp_ExitProcess], rdi
%else
    SYS 231, rdi                        ; exit_group
%endif
    ud2                                 ; unreachable
