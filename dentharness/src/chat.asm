; chat.asm - the chat of dentasm (the TUI chat box and -q): every answer comes from the harness's database.
; No language model and no free text. A question becomes a tooth set (FDI ISO 3950 numbers, or names such as
; "lower left first molar") and a finding set (dict_dental.inc rows, by ICD-10-CM code prefix or by words of
; their official titles plus a few lay synonyms); the answer is built only from those dictionary rows and the
; current image's results (fdi_best and the pathology probabilities: the numbers the TSV prints). Words that
; match nothing are reported as ignored, never guessed. All the words of a question narrow it (chronic apical
; periodontitis = K04.5); when nothing has them all, the clauses split by and / or / , add up instead.

%define QMAX        LINE_MAX            ; question bytes considered
%define LST_MAX     200                 ; echoed word lists
%define QF_TW       1                   ; parse flags: tooth word
%define QF_TN       2                   ; FDI number
%define QF_CW       4                   ; title word
%define QF_CC       8                   ; ICD-10-CM code
%define QF_HELP     16
%define QF_CODES    32
%define QF_BADNUM   64                  ; a number that is no FDI tooth
%define QF_SUM      128                 ; summary: every ROI, every finding
%define TP_ALL      0x0000FF00
%define TD_ALL      0x001F0000

%macro TOOTHW 2                         ; 16-byte row: word, mask (FDI quadrants 1-8 in bits 0-7, permanent
  %%w: db %1                            ; positions 1-8 in bits 8-15, primary positions 1-5 in bits 16-20)
  times 12 - ($ - %%w) db 0
  dd %2
%endmacro
%macro SYNW 2                           ; 32-byte row: lay word, the word of the official titles it means
  %%a: db %1
  times 16 - ($ - %%a) db 0
  %%b: db %2
  times 16 - ($ - %%b) db 0
%endmacro
%macro TTYPE 1
  %%t: db %1
  times 16 - ($ - %%t) db 0
%endmacro

SEC_RODATA
align 16
tooth_words:                            ; several words = the AND of their masks
  TOOTHW "upper",      0x33 | TP_ALL | TD_ALL
  TOOTHW "maxillary",  0x33 | TP_ALL | TD_ALL
  TOOTHW "maxilla",    0x33 | TP_ALL | TD_ALL
  TOOTHW "lower",      0xCC | TP_ALL | TD_ALL
  TOOTHW "mandibular", 0xCC | TP_ALL | TD_ALL
  TOOTHW "mandible",   0xCC | TP_ALL | TD_ALL
  TOOTHW "right",      0x99 | TP_ALL | TD_ALL
  TOOTHW "left",       0x66 | TP_ALL | TD_ALL
  TOOTHW "permanent",  0x0F | TP_ALL | TD_ALL
  TOOTHW "adult",      0x0F | TP_ALL | TD_ALL
  TOOTHW "primary",    0xF0 | TP_ALL | TD_ALL
  TOOTHW "deciduous",  0xF0 | TP_ALL | TD_ALL
  TOOTHW "baby",       0xF0 | TP_ALL | TD_ALL
  TOOTHW "milk",       0xF0 | TP_ALL | TD_ALL
  TOOTHW "central",    0xFF | 0x0100 | 0x010000
  TOOTHW "lateral",    0xFF | 0x0200 | 0x020000
  TOOTHW "incisor",    0xFF | 0x0300 | 0x030000
  TOOTHW "canine",     0xFF | 0x0400 | 0x040000
  TOOTHW "cuspid",     0xFF | 0x0400 | 0x040000
  TOOTHW "eye",        0xFF | 0x0400 | 0x040000
  TOOTHW "premolar",   0xFF | 0x1800
  TOOTHW "bicuspid",   0xFF | 0x1800
  TOOTHW "molar",      0xFF | 0xE000 | 0x180000
  TOOTHW "first",      0xFF | 0x2800 | 0x080000
  TOOTHW "1st",        0xFF | 0x2800 | 0x080000
  TOOTHW "second",     0xFF | 0x5000 | 0x100000
  TOOTHW "2nd",        0xFF | 0x5000 | 0x100000
  TOOTHW "third",      0xFF | 0x8000
  TOOTHW "3rd",        0xFF | 0x8000
  TOOTHW "wisdom",     0xFF | 0x8000
  TOOTHW "anterior",   0xFF | 0x0700 | 0x070000
  TOOTHW "front",      0xFF | 0x0700 | 0x070000
  TOOTHW "posterior",  0xFF | 0xF800 | 0x180000
  TOOTHW "back",       0xFF | 0xF800 | 0x180000
tooth_words_end:
syn_words:
  SYNW "cavity",      "caries"
  SYNW "cavities",    "caries"
  SYNW "decay",       "caries"
  SYNW "decayed",     "caries"
  SYNW "carious",     "caries"
  SYNW "nerve",       "pulp"
  SYNW "dead",        "necrosis"
  SYNW "necrotic",    "necrosis"
  SYNW "broken",      "fracture"
  SYNW "cracks",      "cracked"
  SYNW "impaction",   "impacted"
  SYNW "ankylosed",   "ankylosis"
  SYNW "resorbed",    "resorption"
  SYNW "extra",       "supernumerary"
  SYNW "periodontal", "periodontitis"
syn_words_end:
tooth_types:                            ; permanent positions 1-8, then primary positions 1-5
  TTYPE "central incisor"
  TTYPE "lateral incisor"
  TTYPE "canine"
  TTYPE "first premolar"
  TTYPE "second premolar"
  TTYPE "first molar"
  TTYPE "second molar"
  TTYPE "third molar"
  TTYPE "central incisor"
  TTYPE "lateral incisor"
  TTYPE "canine"
  TTYPE "first molar"
  TTYPE "second molar"
stop_words:                             ; carry nothing to look up ("summary" & co: nothing left = the summary)
  db "the",0,"of",0,"on",0,"in",0,"into",0,"at",0,"to",0,"for",0,"with",0,"from",0,"by",0,"is",0,"are",0
  db "was",0,"were",0,"be",0,"been",0,"am",0,"an",0,"any",0,"anything",0,"some",0,"there",0,"here",0,"my",0
  db "me",0,"you",0,"your",0,"it",0,"its",0,"this",0,"that",0,"these",0,"those",0,"what",0,"whats",0
  db "which",0,"where",0,"who",0,"how",0,"many",0,"much",0,"why",0,"when",0,"do",0,"does",0,"did",0
  db "have",0,"has",0,"had",0,"can",0,"could",0,"would",0,"should",0,"will",0,"show",0,"list",0,"find",0
  db "found",0,"see",0,"seen",0,"tell",0,"give",0,"get",0,"look",0,"check",0,"please",0,"about",0,"all",0
  db "every",0,"each",0,"only",0,"also",0,"just",0,"if",0,"so",0,"not",0,"no",0,"yes",0,"tooth",0,"teeth",0
  db "dental",0,"dentition",0,"jaw",0,"jaws",0,"mouth",0,"oral",0,"side",0,"arch",0,"quadrant",0,"region",0
  db "area",0,"image",0,"radiograph",0,"xray",0,"ray",0,"film",0,"scan",0,"picture",0,"view",0,"type",0
  db "kind",0,"modality",0,"finding",0,"findings",0,"lesion",0,"lesions",0,"pathology",0,"pathologies",0
  db "disease",0,"diseases",0,"condition",0,"conditions",0,"problem",0,"problems",0,"issue",0,"issues",0
  db "sign",0,"signs",0,"evidence",0,"detected",0,"detect",0,"present",0,"diagnosis",0,"code",0,"icd10",0
  db "fdi",0,"number",0,"mean",0,"means",0,"meaning",0,"define",0,"definition",0,"explain",0,"describe",0
  db "summary",0,"summarize",0,"summarise",0,"overview",0,"report",0,"result",0,"results",0,"everything",0
  db "wrong",0,"status",0,"hi",0,"hello",0,"initial",0,"encounter",0,"closed",0,0
w_breaks:       db "and", 0, "or", 0, "plus", 0, 0
w_codes:        db "codes", 0, "dictionary", 0, "glossary", 0, 0
w_help:         db "help", 0
w_icd:          db "icd", 0
w_root:         db "root", 0
w_canal:        db "canal", 0
w_endo:         db "endodontic", 0
s_apfx:         db "# A ", 0
s_qpfx:         db "# Q ", 0
s_2sp:          db "  ", 0
s_perm:         db "permanent ", 0
s_prim:         db "primary ", 0
s_max:          db "maxillary ", 0
s_mand:         db "mandibular ", 0
s_right:        db "right ", 0
s_left:         db "left ", 0
s_a_ign:        db "Not in the database, ignored: ", 0
s_a_fdi:        db "FDI (ISO 3950) teeth are 11-18 21-28 31-38 41-48 (permanent) and 51-55 61-65 71-75 81-85 (primary).", 0
s_a_guide:      db "Nothing to look up. Ask about a tooth (36, lower left first molar), a finding (caries, abscess, cyst)"
                db " or a code (K04.7); help explains, summary lists every ROI.", 0
s_a_noteeth:    db "No tooth of the FDI chart is all of: ", 0
s_a_noterm:     db "No entry of the dictionary matches all of: ", 0
s_a_teeth:      db "FDI teeth:", 0
s_a_fdi_pfx:    db "FDI ", 0
s_a_noimg:      db "No analysed image, so no findings: only the dictionary was consulted.", 0
s_a_gate:       db "No findings: UNREADABLE_RADIOGRAPH (modality ", 0
s_a_gate2:      db "; the gate needs a radiograph class with p >= ", 0
s_a_mod:        db "Modality ", 0
s_a_p0:         db " p ", 0
s_a_nroi:       db "; ROI: ", 0
s_a_thr:        db "; findings reported at p >= ", 0
%if DNET_UNTRAINED
s_a_untrained:  db "Untrained pipeline-test weights: these probabilities are meaningless.", 0
s_a_untr_llm:   db "An image was analysed, but DentNet runs untrained pipeline-test weights: its tooth numbers and "
                db "findings are noise and are withheld. Use no tooth, finding or probability from the image.", 0
%else                                   ; what tools/train_dentex.py measured: after a new training, these too
s_a_tested:     db "Hints, no diagnosis. On 74 films it had never seen it found 72% of the impacted teeth and was right in 74% "
                db "of its alarms; dentin caries 41% and 33%; caries into pulp 29% and 35%; apical periodontitis 27% (11 cases). "
                db "Tooth numbers were right in 79%. p is a score, no probability.", 0
%endif
s_a_noroi:      db "No ROI above the objectness threshold (p >= ", 0
s_a_noroi2:     db ") in this image.", 0
s_a_roi:        db "ROI ", 0
s_a_roi2:       db ": FDI ", 0
s_a_p:          db " (p ", 0
s_a_none:       db "  none >= ", 0
s_a_high:       db "; highest ", 0
s_a_notooth:    db "No ROI of this image was assigned to these teeth (", 0
s_a_analysed:   db " analysed).", 0
s_a_notrep:     db "Not reported (p >= ", 0
s_a_notrep2:    db ") in any ROI (", 0
s_a_notrep3:    db " analysed); highest ", 0
s_a_atroi:      db " at ROI ", 0
s_a_dict:       db "Dictionary: the 32 ICD-10-CM (FY2027) codes of the DentNet-Fine pathology head.", 0
s_a_help:
    db "Ask in plain words; answers quote only the dictionary and this image's results (nothing is generated).", 10
    db "  teeth     FDI numbers (36, 46) or names: lower left first molar, upper wisdom teeth, primary canines", 10
    db "  findings  words of the 32 ICD-10-CM titles (caries, pulp, abscess, cyst, impacted, overfill ...)", 10
    db "            or lay terms: cavity, decay, nerve, dead, broken, extra, root canal", 10
    db "  codes     K04.7, or a prefix such as K02 for every K02.x", 10
    db "  combine   caries on 36 / abscess lower right / caries or abscess", 10
    db "  summary   every ROI with its findings;  codes: the whole dictionary", 0
s_a_help_tui:
    db "  commands  /help lists them (/open, /roi, /summary ...);  ? shows the keyboard shortcuts", 0

SEC_BSS
g_cpfx:         resq 1                  ; answer line prefix: "# A " for -q, none in the TUI
g_tn:           resq 1                  ; FDI numbers asked (fdi_lut bits)
g_tu:           resq 1                  ; union of the clauses' teeth
g_tt:           resq 1                  ; the asked teeth
g_ta:           resd 1                  ; AND of every tooth word (tooth_words masks)
g_tc:           resd 1                  ; AND of this clause's tooth words
g_cc:           resd 1                  ; codes asked (path_lut bits)
g_ca:           resd 1                  ; AND of every title word
g_ccl:          resd 1                  ; AND of this clause's title words
g_cu:           resd 1                  ; union of the clauses' findings
g_cset:         resd 1                  ; the asked findings
g_qn:           resd 1
g_bestp:        resd 1                  ; most probable asked finding over the asked ROIs
g_bestc:        resd 1
g_bestk:        resd 1
g_roi1:         resd 1                  ; chat_roi: 1 + the only ROI a_results lists, 0 = all
g_qf:           resb 1
g_clf:          resb 1                  ; this clause has: 1 title words, 2 tooth words
alignb 4
g_ign:          resd 1                  ; word lists: dword length + text
                resb LST_MAX
g_twl:          resd 1
                resb LST_MAX
g_cwl:          resd 1
                resb LST_MAX
g_qbuf:         resb QMAX + 16

section .text

; chat_cli: every -q question, answered on stdout as "# Q ..." / "# A ..." comment lines (after the TSV)
chat_cli:
    push rbx
    push r12
    push r13
    lea rax, [rel s_apfx]
    mov [rel g_cpfx], rax
    xor ebx, ebx
.q:
    cmp ebx, [rel g_nq]
    jae .ret
    lea rax, [rel g_qv]
    mov r12, [rax + rbx*8]
    xor r13d, r13d
.len:
    cmp r13d, QMAX
    jae .echo
    movzx eax, byte [r12 + r13]
    test eax, eax
    jz .echo
    cmp eax, 32
    jae .ok
    mov byte [r12 + r13], ' '           ; a control byte would break the comment line
.ok:
    inc r13d
    jmp .len
.echo:
    lea rdi, [rel s_qpfx]
    call out_str
    mov rdi, r12
    mov esi, r13d
    call out_mem
    mov edi, 10
    call out_chr
    mov rdi, r12
    mov esi, r13d
    cmp byte [rel g_brain], 0
    jne .llm
    call chat_answer
    mov rdi, r12
    mov esi, r13d
    call rf_check
    jmp .flush
.llm:
    call brain_answer
.flush:
    mov edi, 1
    call out_flush
    inc ebx
    jmp .q
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; chat_answer(rdi = question, esi = length): the answer lines, appended to the output buffer
chat_answer:
    push rbx
    sub rsp, 16
    call q_norm
    call q_parse
    cmp dword [rel g_ign], 0
    je .what
    lea rdi, [rel s_a_ign]
    lea rsi, [rel g_ign]
    call a_list_line
    test byte [rel g_qf], QF_BADNUM
    jz .what
    lea rdi, [rel s_a_fdi]
    call a_text
.what:
    movzx ebx, byte [rel g_qf]
    test ebx, QF_TW | QF_TN | QF_CW | QF_CC
    jnz .asked
    test ebx, QF_HELP
    jnz .help
    test ebx, QF_CODES
    jnz .codes
    lea rdi, [rel s_a_guide]
    cmp dword [rel g_ign], 0
    jne .text
    mov qword [rel g_tt], -1            ; nothing specific: the summary, every ROI and finding
    mov dword [rel g_cset], -1
    mov byte [rel g_qf], QF_SUM
    jmp .results
.help:
    lea rdi, [rel s_a_help]
    call a_text
    lea rdi, [rel s_a_help_tui]
    cmp byte [rel g_tui], 0
    jne .text
    jmp .ret
.codes:
    lea rdi, [rel s_a_dict]
    call a_text
    mov edi, -1
    call a_terms
    jmp .ret
.text:
    call a_text
    jmp .ret
.asked:
    test ebx, QF_TW | QF_TN
    jz .terms
    cmp qword [rel g_tt], 0
    je .ret                             ; q_flush said why
.terms:
    test ebx, QF_CW | QF_CC
    jz .teeth
    mov edi, [rel g_cset]
    test edi, edi
    jz .ret
    call a_terms
.teeth:
    test ebx, QF_TW | QF_TN
    jz .results
    call a_teeth
.results:
    call a_results
.ret:
    add rsp, 16
    pop rbx
    ret

; ---------------------------------------------------------------- question -> tooth set + finding set

; q_norm(rdi = question, esi = length): g_qbuf = lower-case letters and digits, '.' inside a code or a
; number, '|' for , ; / & + (clause breaks), blanks for everything else; g_qn = length
q_norm:
    cmp esi, QMAX
    jbe .len
    mov esi, QMAX
.len:
    mov [rel g_qn], esi
    lea rdx, [rel g_qbuf]
    xor ecx, ecx
.c:
    cmp ecx, esi
    jae .dots
    movzx eax, byte [rdi + rcx]
    lea r8d, [rax - 'A']
    cmp r8d, 25
    ja .lower
    add eax, 32
.lower:
    lea r8d, [rax - 'a']
    cmp r8d, 25
    jbe .put
    lea r8d, [rax - '0']
    cmp r8d, 9
    jbe .put
    cmp eax, '.'
    je .put
    mov r8d, eax
    mov eax, '|'
    cmp r8d, ','
    je .put
    cmp r8d, ';'
    je .put
    cmp r8d, '/'
    je .put
    cmp r8d, '&'
    je .put
    cmp r8d, '+'
    je .put
    mov eax, ' '
.put:
    mov [rdx + rcx], al
    inc ecx
    jmp .c
.dots:
    mov byte [rdx + rcx], ' '           ; sentinel
    xor ecx, ecx
.d:
    cmp ecx, esi
    jae .ret
    cmp byte [rdx + rcx], '.'
    jne .dn
    test ecx, ecx
    jz .blank
    movzx eax, byte [rdx + rcx - 1]     ; a '.' survives between two alphanumerics only (the buffer
    cmp eax, '0'                        ; holds a-z 0-9 . | and blanks: alphanumeric = '0'..'z')
    jb .blank
    cmp eax, 'z'
    ja .blank
    movzx eax, byte [rdx + rcx + 1]
    cmp eax, '0'
    jb .blank
    cmp eax, 'z'
    jbe .dn
.blank:
    mov byte [rdx + rcx], ' '
.dn:
    inc ecx
    jmp .d
.ret:
    ret

; q_tok(ecx = position in g_qbuf) -> eax = token start, edx = token length (0 at the end), ecx = after it;
; a '|' is a token of its own
q_tok:
    lea r8, [rel g_qbuf]
    mov r9d, [rel g_qn]
.skip:
    cmp ecx, r9d
    jae .end
    cmp byte [r8 + rcx], ' '
    jne .start
    inc ecx
    jmp .skip
.start:
    mov eax, ecx
    inc ecx
    cmp byte [r8 + rax], '|'
    je .got
.run:
    cmp ecx, r9d
    jae .got
    movzx edx, byte [r8 + rcx]
    cmp edx, ' '
    je .got
    cmp edx, '|'
    je .got
    inc ecx
    jmp .run
.got:
    mov edx, ecx
    sub edx, eax
    ret
.end:
    xor edx, edx
    ret

; q_is(rdi = token, esi = length, rdx = NUL-terminated word) -> eax = 1 when equal (rdi, rsi, rdx kept)
q_is:
    xor ecx, ecx
.c:
    movzx r8d, byte [rdx + rcx]
    cmp ecx, esi
    jae .end
    cmp r8b, [rdi + rcx]
    jne .no
    inc ecx
    jmp .c
.end:
    xor eax, eax
    test r8d, r8d
    sete al
    ret
.no:
    xor eax, eax
    ret

; q_isp: q_is, or the token is the word + "s"
q_isp:
    call q_is
    test eax, eax
    jnz .ret
    cmp esi, 3
    jbe .ret
    cmp byte [rdi + rsi - 1], 's'
    jne .ret
    dec esi
    call q_is
    inc esi
.ret:
    ret

; q_inlist(rdi = token, esi = length, rdx = NUL-separated words ending with an empty one) -> eax = 1 if listed
q_inlist:
.w:
    cmp byte [rdx], 0
    je .no
    call q_is
    test eax, eax
    jnz .ret
.skip:
    inc rdx
    cmp byte [rdx - 1], 0
    jne .skip
    jmp .w
.no:
    xor eax, eax
.ret:
    ret

; lst_add(rdi = word list, rsi = word, edx = length): append ", word" (dropped when the list is full)
lst_add:
    mov eax, [rdi]
    lea ecx, [rax + rdx + 2]
    cmp ecx, LST_MAX
    ja .ret
    lea r8, [rdi + rax + 4]
    test eax, eax
    jz .copy
    mov word [r8], 0x202C               ; ", "
    add r8, 2
    add eax, 2
.copy:
    add eax, edx
    mov [rdi], eax
    xor ecx, ecx
.c:
    cmp ecx, edx
    jae .ret
    mov al, [rsi + rcx]
    mov [r8 + rcx], al
    inc ecx
    jmp .c
.ret:
    ret

; title_mask(rdi = word, esi = length) -> eax = bit i set when a word of path_lut row i's official title
; matches: the shorter of the two (>= 3 letters) starts the other and they differ by <= 2 letters
; (cyst/cysts, pulp/pulpal, crack/cracked, abscess/abscesses, dentin/dentine; never with/without)
title_mask:
    push rbx
    xor eax, eax
    xor r8d, r8d                        ; row
    lea r9, [rel path_lut + 12]
.row:
    mov r10, r9
.skip:
    movzx ecx, byte [r10]
    test ecx, ecx
    jz .next_row
    or ecx, 0x20
    sub ecx, 'a'
    cmp ecx, 25
    jbe .word
    inc r10
    jmp .skip
.word:
    mov r11, r10                        ; title word = [r11, r10)
.wend:
    inc r10
    movzx ecx, byte [r10]
    or ecx, 0x20
    sub ecx, 'a'
    cmp ecx, 25
    jbe .wend
    mov rcx, r10
    sub rcx, r11
    mov edx, esi
    cmp ecx, edx
    cmovb edx, ecx                      ; the shorter length
    cmp edx, 3
    jb .skip
    mov ebx, ecx
    sub ebx, esi
    jns .diff
    neg ebx
.diff:
    cmp ebx, 2
    ja .skip
    xor ecx, ecx
.cmp:
    cmp ecx, edx
    jae .hit
    movzx ebx, byte [r11 + rcx]
    or ebx, 0x20
    cmp bl, [rdi + rcx]
    jne .skip
    inc ecx
    jmp .cmp
.hit:
    bts eax, r8d
.next_row:
    add r9, PATHO_STRIDE
    inc r8d
    cmp r8d, 32
    jb .row
    pop rbx
    ret

; code_mask(rdi = token, esi = length) -> eax = bit i set when the token starts path_lut row i's code,
; ignoring case and '.' (k04.7; K02 = every K02.x; k0252; s02.5xxa)
code_mask:
    xor eax, eax
    xor r8d, r8d
    lea r9, [rel path_lut]
.row:
    xor ecx, ecx                        ; token position
    xor edx, edx                        ; code position
.next:
    cmp ecx, esi
    jae .hit                            ; the whole token matched
    movzx r10d, byte [rdi + rcx]
    inc ecx
    cmp r10d, '.'
    je .next
.code:
    movzx r11d, byte [r9 + rdx]
    inc edx
    cmp r11d, '.'
    je .code
    test r11d, r11d
    jz .row_next
    or r11d, 0x20
    cmp r11d, r10d
    je .next
    jmp .row_next
.hit:
    bts eax, r8d
.row_next:
    add r9, PATHO_STRIDE
    inc r8d
    cmp r8d, 32
    jb .row
    ret

; fdi_index(edi = FDI code) -> eax = its fdi_lut index, or -1
fdi_index:
    lea rdx, [rel fdi_lut]
    xor eax, eax
.f:
    cmp [rdx + rax], dil
    je .ret
    inc eax
    cmp eax, 52
    jb .f
    mov eax, -1
.ret:
    ret

; tooth_expand(edi = tooth_words mask) -> rax = the fdi_lut indices it allows
tooth_expand:
    xor eax, eax
    xor ecx, ecx
    lea rdx, [rel fdi_lut]
.t:
    movzx r8d, byte [rdx + rcx]
    imul r9d, r8d, 205
    shr r9d, 11                         ; quadrant = code / 10
    lea r10d, [r9 + r9*4]
    add r10d, r10d
    mov r11d, r8d
    sub r11d, r10d                      ; position = code % 10
    lea r10d, [r9 - 1]
    bt edi, r10d
    jnc .next
    lea r10d, [r11 + 7]                 ; permanent position bit
    cmp r9d, 4
    jbe .pos
    lea r10d, [r11 + 15]                ; primary position bit
.pos:
    bt edi, r10d
    jnc .next
    bts rax, rcx
.next:
    inc ecx
    cmp ecx, 52
    jb .t
    ret

; q_parse: g_qbuf -> g_qf, the asked teeth g_tt, the asked findings g_cset and the ignored words g_ign
q_parse:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    xor eax, eax
    mov [rel g_qf], al
    mov [rel g_clf], al
    mov [rel g_ign], eax
    mov [rel g_twl], eax
    mov [rel g_cwl], eax
    mov [rel g_tn], rax
    mov [rel g_tu], rax
    mov [rel g_cc], eax
    mov [rel g_cu], eax
    dec eax
    mov [rel g_ta], eax
    mov [rel g_tc], eax
    mov [rel g_ca], eax
    mov [rel g_ccl], eax
    xor r12d, r12d
.next:
    mov ecx, r12d
    call q_tok
    test edx, edx
    jz .end
    mov r12d, ecx
    lea rbx, [rel g_qbuf]
    add rbx, rax                        ; token = rbx, ebp bytes
    mov ebp, edx
    cmp byte [rbx], '|'
    je .brk
    mov rdi, rbx
    mov esi, ebp
    lea rdx, [rel w_breaks]
    call q_inlist
    test eax, eax
    jnz .brk
    cmp ebp, 1                          ; single letters carry nothing (a, the s of what's, x-ray)
    jne .icd
    cmp byte [rbx], '9'
    ja .next
.icd:
    lea rdx, [rel w_icd]                ; "icd 10" names the classification, not tooth 10
    call q_is
    test eax, eax
    jz .root
    mov ecx, r12d
    call q_tok
    test edx, edx
    jz .next
    lea r8, [rel g_qbuf]
    movzx eax, byte [r8 + rax]
    sub eax, '0'
    cmp eax, 9
    ja .next
    mov r12d, ecx
    jmp .next
.root:
    lea rdx, [rel w_root]               ; "root canal" = endodontic
    call q_is
    test eax, eax
    jz .stop
    mov ecx, r12d
    call q_tok
    test edx, edx
    jz .stop
    lea rdi, [rel g_qbuf]
    add rdi, rax
    mov esi, edx
    mov r13d, ecx
    lea rdx, [rel w_canal]
    call q_isp
    test eax, eax
    jz .stop
    mov r12d, r13d
    lea rbx, [rel w_endo]
    mov ebp, 10
    jmp .title
.stop:
    mov rdi, rbx
    mov esi, ebp
    lea rdx, [rel stop_words]
    call q_inlist
    test eax, eax
    jnz .next
    lea rdx, [rel w_help]
    call q_is
    test eax, eax
    jz .codes
    or byte [rel g_qf], QF_HELP
    jmp .next
.codes:
    lea rdx, [rel w_codes]
    call q_inlist
    test eax, eax
    jz .tooth
    or byte [rel g_qf], QF_CODES
    jmp .next
.tooth:
    lea r13, [rel tooth_words]
.tw:
    lea rax, [rel tooth_words_end]
    cmp r13, rax
    jae .number
    mov rdi, rbx
    mov esi, ebp
    mov rdx, r13
    call q_isp
    test eax, eax
    jnz .tw_hit
    add r13, 16
    jmp .tw
.tw_hit:
    mov eax, [r13 + 12]
    and [rel g_ta], eax
    and [rel g_tc], eax
    or byte [rel g_qf], QF_TW
    or byte [rel g_clf], 2
    lea rdi, [rel g_twl]
    mov rsi, rbx
    mov edx, ebp
    call lst_add
    jmp .next
.number:
    xor ecx, ecx
    xor eax, eax
.digit:
    movzx edx, byte [rbx + rcx]
    sub edx, '0'
    cmp edx, 9
    ja .code
    imul eax, eax, 10
    add eax, edx
    inc ecx
    cmp ecx, ebp
    jb .digit
    cmp ebp, 2
    ja .badnum
    mov edi, eax
    call fdi_index
    test eax, eax
    js .badnum
    mov rcx, [rel g_tn]
    bts rcx, rax
    mov [rel g_tn], rcx
    or byte [rel g_qf], QF_TN
    jmp .next
.badnum:
    or byte [rel g_qf], QF_BADNUM
    jmp .ignore
.code:
    movzx eax, byte [rbx]               ; a letter, then a digit: an ICD-10-CM code (prefix)
    sub eax, 'a'
    cmp eax, 25
    ja .syn
    movzx eax, byte [rbx + 1]
    sub eax, '0'
    cmp eax, 9
    ja .syn
    mov rdi, rbx
    mov esi, ebp
    call code_mask
    test eax, eax
    jz .ignore
    or [rel g_cc], eax
    or byte [rel g_qf], QF_CC
    jmp .next
.syn:
    lea r13, [rel syn_words]
.sy:
    lea rax, [rel syn_words_end]
    cmp r13, rax
    jae .title
    mov rdi, rbx
    mov esi, ebp
    mov rdx, r13
    call q_isp
    test eax, eax
    jnz .sy_hit
    add r13, 32
    jmp .sy
.sy_hit:
    lea rbx, [r13 + 16]
    xor ebp, ebp
.sylen:
    cmp byte [rbx + rbp], 0
    je .title
    inc ebp
    jmp .sylen
.title:
    mov rdi, rbx
    mov esi, ebp
    call title_mask
    test eax, eax
    jz .ignore
    and [rel g_ca], eax
    and [rel g_ccl], eax
    or byte [rel g_qf], QF_CW
    or byte [rel g_clf], 1
    lea rdi, [rel g_cwl]
    mov rsi, rbx
    mov edx, ebp
    call lst_add
    jmp .next
.ignore:
    lea rdi, [rel g_ign]
    mov rsi, rbx
    mov edx, ebp
    call lst_add
    jmp .next
.brk:
    call q_flush
    jmp .next
.end:
    call q_flush
    mov r13, [rel g_tn]                 ; teeth = numbers + (teeth with every tooth word, else the clauses' union)
    test byte [rel g_qf], QF_TW
    jz .tset
    mov edi, [rel g_ta]
    call tooth_expand
    test rax, rax
    jnz .tall
    mov rax, [rel g_tu]
.tall:
    or r13, rax
.tset:
    mov [rel g_tt], r13
    mov eax, -1                         ; findings: all when none is asked, else codes + (rows with every
    test byte [rel g_qf], QF_CW | QF_CC ; title word, else the clauses' union)
    jz .cset
    mov eax, [rel g_cc]
    test byte [rel g_qf], QF_CW
    jz .cset
    mov ecx, [rel g_ca]
    test ecx, ecx
    jnz .call
    mov ecx, [rel g_cu]
.call:
    or eax, ecx
.cset:
    mov [rel g_cset], eax
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; q_flush: end of a clause - its teeth / findings join the unions, or the answer says that nothing has all
; of its words
q_flush:
    push rbx
    test byte [rel g_clf], 2
    jz .terms
    mov edi, [rel g_tc]
    call tooth_expand
    test rax, rax
    jnz .teeth
    lea rdi, [rel s_a_noteeth]
    lea rsi, [rel g_twl]
    call a_list_line
    xor eax, eax
.teeth:
    or [rel g_tu], rax
.terms:
    test byte [rel g_clf], 1
    jz .reset
    mov ebx, [rel g_ccl]
    test ebx, ebx
    jnz .found
    lea rdi, [rel s_a_noterm]
    lea rsi, [rel g_cwl]
    call a_list_line
.found:
    or [rel g_cu], ebx
.reset:
    xor eax, eax
    mov [rel g_clf], al
    mov [rel g_twl], eax
    mov [rel g_cwl], eax
    dec eax
    mov [rel g_tc], eax
    mov [rel g_ccl], eax
    pop rbx
    ret

; ---------------------------------------------------------------- answer lines

; a_line: start an answer line (the -q prefix); a_end: finish it
a_line:
    mov rdi, [rel g_cpfx]
    test rdi, rdi
    jnz out_str
    ret
a_end:
    mov edi, 10
    jmp out_chr

; a_text(rdi = lines separated by '\n', NUL-terminated)
a_text:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
.line:
    mov r12, rbx
.eol:
    cmp byte [r12], 0
    je .got
    cmp byte [r12], 10
    je .got
    inc r12
    jmp .eol
.got:
    call a_line
    mov rdi, rbx
    mov rsi, r12
    sub rsi, rbx
    call out_mem
    call a_end
    lea rbx, [r12 + 1]
    cmp byte [r12], 0
    jne .line
    add rsp, 8
    pop r12
    pop rbx
    ret

; a_list_line(rdi = label, rsi = word list): "label w1, w2"
a_list_line:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rdi
    mov r12, rsi
    call a_line
    mov rdi, rbx
    call out_str
    lea rdi, [r12 + 4]
    mov esi, [r12]
    call out_mem
    call a_end
    add rsp, 8
    pop r12
    pop rbx
    ret

; a_code(edi = dictionary row): its code in 10 columns; a_code_s: just the code
a_code:
    imul rdi, rdi, PATHO_STRIDE
    lea rax, [rel path_lut]
    add rdi, rax
    mov esi, 10
    jmp t_pad
a_code_s:
    imul rdi, rdi, PATHO_STRIDE
    lea rax, [rel path_lut]
    add rdi, rax
    jmp out_str

; a_terms(edi = row mask): "code      official title" per row
a_terms:
    push rbx
    push r12
    sub rsp, 8
    mov r12d, edi
    xor ebx, ebx
.r:
    bt r12d, ebx
    jnc .n
    call a_line
    mov edi, ebx
    call a_code
    imul rdi, rbx, PATHO_STRIDE
    lea rax, [rel path_lut + 12]
    add rdi, rax
    call out_str
    call a_end
.n:
    inc ebx
    cmp ebx, 32
    jb .r
    add rsp, 8
    pop r12
    pop rbx
    ret

; fdi_name(edi = FDI code): "permanent mandibular left first molar"
fdi_name:
    push rbx
    push r12
    sub rsp, 8
    imul ebx, edi, 205
    shr ebx, 11                         ; quadrant
    lea eax, [rbx + rbx*4]
    add eax, eax
    mov r12d, edi
    sub r12d, eax                       ; position
    lea rdi, [rel s_perm]
    lea rax, [rel s_prim]
    cmp ebx, 4
    cmova rdi, rax
    call out_str
    lea ecx, [rbx - 1]
    mov eax, 0x33                       ; quadrants 1 2 5 6: maxillary
    lea rdi, [rel s_max]
    lea rdx, [rel s_mand]
    bt eax, ecx
    cmovnc rdi, rdx
    call out_str
    lea ecx, [rbx - 1]
    mov eax, 0x99                       ; quadrants 1 4 5 8: right
    lea rdi, [rel s_right]
    lea rdx, [rel s_left]
    bt eax, ecx
    cmovnc rdi, rdx
    call out_str
    lea eax, [r12 - 1]
    cmp ebx, 4
    jbe .type
    add eax, 8
.type:
    shl eax, 4
    lea rdi, [rel tooth_types]
    add rdi, rax
    call out_str
    add rsp, 8
    pop r12
    pop rbx
    ret

; a_teeth: the asked teeth, named when one or two, else listed
a_teeth:
    push rbx
    push r12
    sub rsp, 8
    mov r12, [rel g_tt]
    popcnt rax, r12
    cmp eax, 2
    jbe .named
    call a_line
    lea rdi, [rel s_a_teeth]
    call out_str
    xor ebx, ebx
.l:
    bt r12, rbx
    jnc .ln
    mov edi, ' '
    call out_chr
    lea rax, [rel fdi_lut]
    movzx edi, byte [rax + rbx]
    call out_u32
.ln:
    inc ebx
    cmp ebx, 52
    jb .l
    call a_end
    jmp .ret
.named:
    xor ebx, ebx
.m:
    bt r12, rbx
    jnc .mn
    call a_line
    lea rdi, [rel s_a_fdi_pfx]
    call out_str
    lea rax, [rel fdi_lut]
    movzx edi, byte [rax + rbx]
    call out_u32
    lea rdi, [rel s_2sp]
    call out_str
    lea rax, [rel fdi_lut]
    movzx edi, byte [rax + rbx]
    call fdi_name
    call a_end
.mn:
    inc ebx
    cmp ebx, 52
    jb .m
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; a_modality: "<class> p <confidence>"
a_modality:
    sub rsp, 8
    mov eax, [rel g_modality]
    shl eax, 4
    lea rdi, [rel modality_names]
    add rdi, rax
    call out_str
    lea rdi, [rel s_a_p0]
    call out_str
    movss xmm0, [rel g_conf]
    call out_f3
    add rsp, 8
    ret

; top_code(rdi = 32 probabilities, esi = candidate rows) -> eax = the most probable candidate (first maximum)
; or -1, xmm0 = its probability
top_code:
    mov eax, -1
    xor ecx, ecx
.c:
    bt esi, ecx
    jnc .n
    movss xmm1, [rdi + rcx*4]
    cmp eax, -1
    je .take
    comiss xmm1, xmm0
    jbe .n
.take:
    movss xmm0, xmm1
    mov eax, ecx
.n:
    inc ecx
    cmp ecx, 32
    jb .c
    ret

; chat_topic(rdi = question, esi = length) -> rax = what DentLM should write about, edx = its length: the official
; title of the first finding the question asked for, else the question itself. Uses the parse of chat_answer, so it
; runs right after chat_answer on the same question.
chat_topic:
    test byte [rel g_qf], QF_CW | QF_CC
    jz .question
    mov eax, [rel g_cset]
    test eax, eax
    jz .question
    cmp eax, -1
    je .question
    bsf eax, eax
    imul rax, rax, PATHO_STRIDE
    lea rdx, [rel path_lut + 12]
    add rax, rdx
    xor edx, edx
.len:
    cmp byte [rax + rdx], 0
    je .ret
    inc edx
    jmp .len
.question:
    mov rax, rdi
    mov edx, esi
.ret:
    ret

; chat_roi(edi = roi): that ROI's block as a_results prints it for a tooth question (the TUI's ROI browser)
chat_roi:
    sub rsp, 8
    inc edi
    mov [rel g_roi1], edi
    mov byte [rel g_qf], QF_TN
    mov qword [rel g_tt], -1
    mov dword [rel g_cset], -1
    call a_results
    mov dword [rel g_roi1], 0
    add rsp, 8
    ret

; a_results: the image's results for the question - every ROI assigned an asked tooth (QF_TW / QF_TN), or the
; ROIs reporting an asked finding; QF_SUM: a modality line, then every ROI with all its findings. Findings are
; listed from the most probable down to PATH_THRESH, exactly the values (and threshold) the TSV uses.
a_results:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    movzx r15d, byte [rel g_qf]
    cmp byte [rel g_have], 2
    je .have
    cmp byte [rel g_have], 1
    je .gate
    lea rdi, [rel s_a_noimg]
    call a_text
    jmp .ret
.gate:
    call a_line
    lea rdi, [rel s_a_gate]
    call out_str
    call a_modality
    lea rdi, [rel s_a_gate2]
    call out_str
    movss xmm0, [rel f_conf]
    call out_f3
    mov edi, ')'
    call out_chr
    call a_end
    jmp .ret
.have:
%if DNET_UNTRAINED
    cmp byte [rel g_inllm], 0           ; untrained weights: no ROI tooth or finding reaches the LLM
    je .human
    lea rdi, [rel s_a_untr_llm]
    call a_text
    jmp .ret
.human:
%endif
    test r15d, QF_SUM
    jz .any
    call a_line
    lea rdi, [rel s_a_mod]
    call out_str
    call a_modality
    lea rdi, [rel s_a_nroi]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_a_thr]
    call out_str
    movss xmm0, [rel f_path]
    call out_f3
    call dcm_short_warnings
    call a_end
%if DNET_UNTRAINED
    lea rdi, [rel s_a_untrained]
%else
    lea rdi, [rel s_a_tested]
%endif
    call a_text
.any:
    cmp dword [rel g_nroi], 0
    jne .list
    call a_line
    lea rdi, [rel s_a_noroi]
    call out_str
    movss xmm0, [rel f_obj]
    call out_f3
    lea rdi, [rel s_a_noroi2]
    call out_str
    call a_end
    jmp .ret
.list:
    xor r12d, r12d                      ; ROI k
    xor r14d, r14d                      ; ROIs shown
    mov dword [rel g_bestk], -1
.roi:
    cmp r12d, [rel g_nroi]
    jae .listed
    mov eax, [rel g_roi1]
    test eax, eax
    jz .every
    dec eax
    cmp eax, r12d
    jne .roi_next
.every:
    mov edi, r12d
    call fdi_best
    mov r13d, eax
    movss [rel g_fdi_p], xmm0
    test r15d, QF_TW | QF_TN | QF_SUM
    jz .probs
    mov edi, r13d
    call fdi_index
    mov rcx, [rel g_tt]
    bt rcx, rax
    jnc .roi_next
.probs:
    lea rbp, [rel g_stage + STAGE_DOWN + OUT_PATH]
    mov eax, r12d
    shl eax, 7
    add rbp, rax                        ; the 32 pathology probabilities of ROI k
    mov rdi, rbp
    mov esi, [rel g_cset]
    call top_code
    cmp dword [rel g_bestk], -1
    je .best
    comiss xmm0, [rel g_bestp]
    jbe .filter
.best:
    movss [rel g_bestp], xmm0
    mov [rel g_bestc], eax
    mov [rel g_bestk], r12d
.filter:
    test r15d, QF_TW | QF_TN | QF_SUM
    jnz .show
    comiss xmm0, [rel f_path]
    jb .roi_next                        ; findings asked: only ROIs reporting one
.show:
    inc r14d
    call a_line
    lea rdi, [rel s_a_roi]
    call out_str
    lea edi, [r12 + 1]
    call out_u32
    lea rdi, [rel s_a_roi2]
    call out_str
    mov edi, r13d
    call out_u32
    mov edi, ' '
    call out_chr
    mov edi, r13d
    call fdi_name
    lea rdi, [rel s_a_p]
    call out_str
    movss xmm0, [rel g_fdi_p]
    call out_f3
    mov edi, ')'
    call out_chr
    call a_end
    xor ebx, ebx                        ; rows listed so far
.find:
    mov esi, ebx
    not esi
    and esi, [rel g_cset]
    mov rdi, rbp
    call top_code
    test eax, eax
    js .found
    comiss xmm0, [rel f_path]
    jb .found
    bts ebx, eax
    mov r13d, eax
    call a_line
    lea rdi, [rel s_2sp]
    call out_str
    mov edi, r13d
    call a_code
    movss xmm0, [rbp + r13*4]
    call out_f3
    lea rdi, [rel s_2sp]
    call out_str
    imul rdi, r13, PATHO_STRIDE
    lea rax, [rel path_lut + 12]
    add rdi, rax
    call out_str
    call a_end
    jmp .find
.found:
    test ebx, ebx
    jnz .roi_next
    call a_line                         ; nothing reported: name the most probable asked finding
    lea rdi, [rel s_a_none]
    call out_str
    movss xmm0, [rel f_path]
    call out_f3
    lea rdi, [rel s_a_high]
    call out_str
    mov rdi, rbp
    mov esi, [rel g_cset]
    call top_code
    movss [rsp], xmm0
    mov edi, eax
    call a_code_s
    mov edi, ' '
    call out_chr
    movss xmm0, [rsp]
    call out_f3
    call a_end
.roi_next:
    inc r12d
    jmp .roi
.listed:
    test r14d, r14d
    jnz .ret
    call a_line
    test r15d, QF_TW | QF_TN
    jz .notrep
    lea rdi, [rel s_a_notooth]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_a_analysed]
    call out_str
    call a_end
    jmp .ret
.notrep:
    lea rdi, [rel s_a_notrep]
    call out_str
    movss xmm0, [rel f_path]
    call out_f3
    lea rdi, [rel s_a_notrep2]
    call out_str
    mov edi, [rel g_nroi]
    call out_u32
    lea rdi, [rel s_a_notrep3]
    call out_str
    mov edi, [rel g_bestc]
    call a_code_s
    mov edi, ' '
    call out_chr
    movss xmm0, [rel g_bestp]
    call out_f3
    lea rdi, [rel s_a_atroi]
    call out_str
    mov edi, [rel g_bestk]
    inc edi
    call out_u32
    mov edi, '.'
    call out_chr
    call a_end
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
