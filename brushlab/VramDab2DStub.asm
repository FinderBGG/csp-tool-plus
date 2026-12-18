; Phase 2.4 Mode B Direct-2D Tail-Jump Thunks for CSP 5.1.5 HookAxis & HookQuad.
; Preserves exact caller return address ([rsp] == AxisCallerReturn / QuadCallerReturn)
; on fallback so chained CSPMOD!HookAxis / CSPMOD!HookQuad eligibility checks pass 100%.

EXTERN gBrushLabOrigHookAxis:QWORD
EXTERN gBrushLabOrigHookQuad:QWORD
EXTERN BrushLabVramTryAxis2D:PROC
EXTERN BrushLabVramTryQuad2D:PROC

.code

; void HookAxis(void* ctx [rcx], double scaleX [xmm1], double scaleY [xmm2],
;               int32_t tipW [r9d], int32_t tipH [[rsp+0x28]])
BrushLabVramAxisThunk PROC PUBLIC
    ; Entry RSP is 16k + 8 (return address at [rsp]).
    ; Subtract 0x58 -> RSP is 16m (16-byte aligned for CALL).
    sub     rsp, 58h
    mov     qword ptr [rsp + 30h], rcx
    mov     qword ptr [rsp + 38h], r9
    movsd   qword ptr [rsp + 40h], xmm1
    movsd   qword ptr [rsp + 48h], xmm2
    mov     qword ptr [rsp + 50h], rdx

    ; Copy arg5 (tipH from [entry_rsp + 0x28] = [rsp + 0x80]) to [rsp + 0x20]
    mov     eax, dword ptr [rsp + 80h]
    mov     dword ptr [rsp + 20h], eax
    ; Copy arg6 (callerReturn from [entry_rsp] = [rsp + 0x58]) to [rsp + 0x28]
    mov     rax, qword ptr [rsp + 58h]
    mov     qword ptr [rsp + 28h], rax

    call    BrushLabVramTryAxis2D
    test    al, al
    jnz     handled_axis

    ; Fallback: restore exact incoming register state and tail-jump preserving [rsp]!
    mov     rcx, qword ptr [rsp + 30h]
    mov     r9,  qword ptr [rsp + 38h]
    movsd   xmm1, qword ptr [rsp + 40h]
    movsd   xmm2, qword ptr [rsp + 48h]
    mov     rdx, qword ptr [rsp + 50h]
    add     rsp, 58h
    jmp     qword ptr [gBrushLabOrigHookAxis]

handled_axis:
    add     rsp, 58h
    xor     eax, eax
    ret
BrushLabVramAxisThunk ENDP

; void HookQuad(void* ctx [rcx], const void* points [rdx], int32_t mode [r8d])
BrushLabVramQuadThunk PROC PUBLIC
    ; Entry RSP is 16k + 8. Subtract 0x48 -> RSP is 16m (16-byte aligned for CALL).
    sub     rsp, 48h
    mov     qword ptr [rsp + 20h], rcx
    mov     qword ptr [rsp + 28h], rdx
    mov     qword ptr [rsp + 30h], r8
    mov     qword ptr [rsp + 38h], r9

    ; Pass callerReturn as arg4 (r9)
    mov     r9, qword ptr [rsp + 48h]

    call    BrushLabVramTryQuad2D
    test    al, al
    jnz     handled_quad

    ; Fallback: restore exact incoming register state and tail-jump preserving [rsp]!
    mov     rcx, qword ptr [rsp + 20h]
    mov     rdx, qword ptr [rsp + 28h]
    mov     r8,  qword ptr [rsp + 30h]
    mov     r9,  qword ptr [rsp + 38h]
    add     rsp, 48h
    jmp     qword ptr [gBrushLabOrigHookQuad]

handled_quad:
    add     rsp, 48h
    xor     eax, eax
    ret
BrushLabVramQuadThunk ENDP

END
