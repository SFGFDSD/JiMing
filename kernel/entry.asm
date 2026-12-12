bits 64
default rel
extern bss_start,bss_end,kmain,trap
section .entry
global start
start:
    cld
    xor eax,eax
    lea rdi,[bss_start]
    lea rcx,[bss_end]
    sub rcx,rdi
    shr rcx,3
    rep stosq
    lea rsp,[kstacktop]
    xor ebp,ebp
    fninit
    call kmain
    ud2
section .bss
alignb 4096
kstack: resb 131072
global kstacktop
kstacktop:
usp: resq 1
section .rodata
global vectors
vectors:
%assign v 0
%rep 48
    dq int%+v
%assign v v+1
%endrep
section .text
%assign v 0
%rep 48
int%+v:
%if v!=8 && (v<10 || v>14) && v!=17 && v!=21 && v!=29 && v!=30
    push qword 0
%endif
    push qword v
    jmp dispatch
%assign v v+1
%endrep
global sysentry
sysentry:
    mov [usp],rsp
    lea rsp,[kstacktop]
    push qword 0x1b
    push qword [usp]
    push r11
    push qword 0x23
    push rcx
    push qword 0
    push qword 128
dispatch:
    cld
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi,rsp
    and rsp,-16
    call trap
    mov rdi,rax
global resume
resume:
    mov rsp,rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp,16
    iretq
section .note.GNU-stack noalloc noexec nowrite progbits
