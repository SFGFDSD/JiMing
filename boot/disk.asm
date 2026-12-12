; JiMing PC/BIOS bootstrap. Stage one and the boot information block occupy
; low memory only. The flat 64-bit kernel is copied above the ISA hole.
bits 16
org 0x7c00
start:
    cli
    xor ax,ax
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov sp,0x7400
    cld
    sti
    mov [disk],dl
    mov si,dap
    mov ah,0x42
    int 0x13
    jc failed
    jmp 0:second
failed:
    mov ax,0x0e21
    int 0x10
    cli
    hlt
    jmp failed
align 4
dap: db 16,0
cnt: dw 7
     dw 0
segm: dw 0x7e0
lba: dq 1
disk: db 0
times 446-($-$$) db 0
; System filesystem begins at 1 MiB, remaining sectors are private to JiMing.
db 0x80,0x20,0x21,0,0xda,0xfe,0xff,0xff
dd 2048, (1024*2048-2048)
times 510-($-$$) db 0
dw 0xaa55
second:
    mov word [segm],0x1000
    mov dword [lba],8
    mov cx,(KBYTES+32767)/32768
.load:
    push cx
    mov dl,[disk]
    mov word [cnt],64
    mov si,dap
    mov ah,0x42
    int 0x13
    jc failed
    add word [segm],2048
    add dword [lba],64
    pop cx
    loop .load
    ; E820 memory descriptors -> 0x5100, no assumption of contiguous RAM
    xor ebx,ebx
    mov di,0x5100
    mov dword [0x5000],0
.mem:
    mov eax,0xe820
    mov edx,0x534d4150
    mov ecx,24
    mov dword [es:di+20],1
    int 0x15
    jc .vmode
    cmp eax,0x534d4150
    jne .vmode
    add di,24
    inc dword [0x5000]
    cmp di,0x6000
    jae .vmode
    test ebx,ebx
    jnz .mem
.vmode:
    mov di,0x6000
    mov dword [es:di],'VBE2'
    mov ax,0x4f00
    int 0x10
    cmp ax,0x4f
    jne failed
    mov si,vlist
.pick:
    mov eax,[si]
    test eax,eax
    jz failed
    mov [want],eax
    add si,4
    push si
    mov si,[0x600e]
    mov ax,[0x6010]
    mov fs,ax
.next:
    mov cx,[fs:si]
    add si,2
    cmp cx,0xffff
    jne .get
    pop si
    jmp .pick
.get:
    push si
    push cx
    push fs
    mov ax,0x4f01
    mov di,0x6200
    int 0x10
    pop fs
    pop cx
    pop si
    cmp ax,0x4f
    jne .next
    test byte [0x6200],0x80
    jz .next
    cmp byte [0x6219],32
    jne .next
    mov eax,[0x6212]
    cmp eax,[want]
    jne .next
    mov bx,cx
    or bx,0x4000
    mov ax,0x4f02
    int 0x10
    cmp ax,0x4f
    jne .next
    cli
    in al,0x92
    or al,2
    out 0x92,al
    lgdt [gdtr]
    mov eax,cr0
    or eax,1
    mov cr0,eax
    jmp 0x18:pm
vlist: dw 1280,800,1280,720,1024,768,800,600,0,0
want: dd 0
align 8
gdt: dq 0,0x00af9a000000ffff,0x00cf92000000ffff,0x00cf9a000000ffff
gdtr: dw $-gdt-1
      dd gdt
bits 32
pm:
    mov ax,16
    mov ds,ax
    mov es,ax
    mov ss,ax
    xor eax,eax
    mov fs,ax
    mov gs,ax
    mov esp,0x7400
    cld
    mov esi,0x10000
    mov edi,0x100000
    mov ecx,(KBYTES+3)/4
    rep movsd
    ; PML4, low/direct PDPT, four contiguous PDs, text PDPT
    xor eax,eax
    mov edi,0x10000
    mov ecx,7*1024
    rep stosd
    mov dword [0x10000],0x11003
    mov dword [0x10800],0x11003
    mov dword [0x10ff8],0x16003
    mov dword [0x16ff0],0x12003
    mov dword [0x16ff8],0x13003
    mov edi,0x11000
    mov eax,0x12003
    mov ecx,4
.pd:
    stosd
    add edi,4
    add eax,4096
    loop .pd
    mov edi,0x12000
    mov eax,0x83
    mov ecx,2048
.pt:
    stosd
    add edi,4
    add eax,0x200000
    loop .pt
    mov eax,cr4
    or eax,0x620  ; SSE, PAE
    mov cr4,eax
    mov eax,0x10000
    mov cr3,eax
    mov ecx,0xc0000080
    rdmsr
    or eax,0x901  ; SYSCALL, LM, NX
    wrmsr
    mov eax,cr0
    and eax,0xfffffff3
    or eax,0x80010002
    mov cr0,eax
    jmp 8:lm
bits 64
lm:
    mov rax,0xffffffff80100000
    jmp rax
times 4096-($-$$) db 0
