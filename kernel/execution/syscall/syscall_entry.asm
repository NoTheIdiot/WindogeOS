bits 64

global to_userland_ring3
global to_userland_ring3_args
global syscall_exit_to_launcher
global kernel_program_launcher_rsp
global kernel_program_launcher_rflags
global syscall_entry

extern bsp_cpu_data
extern syscall_handler

MSR_IA32_GS_BASE        equ 0xC0000101
MSR_IA32_KERNEL_GS_BASE equ 0xC0000102
MAX_LAUNCH_DEPTH        equ 8

section .bss
align 8
launcher_rsp_stack:
    resq MAX_LAUNCH_DEPTH
launcher_rflags_stack:
    resq MAX_LAUNCH_DEPTH
launcher_kstack_top:
    resq MAX_LAUNCH_DEPTH
launcher_depth:
    resq 1
kernel_program_launcher_rsp:
    resq 1
kernel_program_launcher_rflags:
    resq 1

section .text
to_userland_ring3:
    ; no args passed, zero argc and argv so we dont pass random register garbage
    xor edx, edx
    xor ecx, ecx

to_userland_ring3_args:
    ; rdi = entry, rsi = stack_top, rdx = argc, rcx = argv_user
    mov r8, rdi
    mov r9, rsi
    mov r10, rdx
    mov r11, rcx

    cli

    ; save callee-saved kernel regs so syscall_exit_to_launcher can return cleanly
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15

    mov rax, [rel launcher_depth]
    cmp rax, MAX_LAUNCH_DEPTH
    jae .launch_stack_full

    ; save current kernel stack and flags onto the garbage nested launcher stack
    lea rdx, [rel launcher_rsp_stack]
    mov [rdx + rax*8], rsp
    mov [rel kernel_program_launcher_rsp], rsp

    pushfq
    pop rcx
    lea rdx, [rel launcher_rflags_stack]
    mov [rdx + rax*8], rcx
    mov [rel kernel_program_launcher_rflags], rcx

    ; save parent's [gs:0] syscall stack top, then carve out an 8KB slice for the child
    mov rdx, [gs:0]
    lea rcx, [rel launcher_kstack_top]
    mov [rcx + rax*8], rdx

    sub rdx, 8192
    and rdx, -16
    mov [gs:0], rdx

    inc rax
    mov [rel launcher_depth], rax

    ; load user data segments (0x18 | RPL 3 = 0x1b)
    mov ax, 0x1b
    mov ds, ax
    mov es, ax

    swapgs

    ; build the fake iretq frame to drop to ring 3
    push qword 0x1b         ; user SS
    push r9                 ; user RSP
    push qword 0x202        ; user RFLAGS (IF=1 so interrupts work in userland)
    push qword 0x23         ; user CS (0x20 | RPL 3 = 0x23)
    push r8                 ; user RIP

    ; pass argc and argv to user _start
    mov rdi, r10            ; argc -> RDI
    mov rsi, r11            ; argv_user -> RSI

    ; wipe all general purpose registers so we dont leak kernel pointers to userland
    xor rax, rax
    xor rbx, rbx
    xor rcx, rcx
    xor rdx, rdx
    xor rbp, rbp
    xor r8, r8
    xor r9, r9
    xor r10, r10
    xor r11, r11
    xor r12, r12
    xor r13, r13
    xor r14, r14
    xor r15, r15

    iretq

.launch_stack_full:
    ; nested launch limit hit, halt before we corrupt memory
    hlt
    jmp .launch_stack_full

syscall_exit_to_launcher:
    cli

    ; restore kernel data segments
    mov ax, 0x10
    mov ds, ax
    mov es, ax

    ; reset IA32_GS_BASE and IA32_KERNEL_GS_BASE back to bsp_cpu_data in case gs got flipped
    lea rax, [rel bsp_cpu_data]
    mov rdx, rax
    shr rdx, 32
    mov ecx, MSR_IA32_GS_BASE
    wrmsr

    xor eax, eax
    xor edx, edx
    mov ecx, MSR_IA32_KERNEL_GS_BASE
    wrmsr

    mov rax, [rel launcher_depth]
    test rax, rax
    jz .no_launcher_frame

    ; pop one level off the launcher stack
    dec rax
    mov [rel launcher_depth], rax

    lea rdx, [rel launcher_kstack_top]
    mov rcx, [rdx + rax*8]
    mov [gs:0], rcx

    lea rdx, [rel launcher_rsp_stack]
    mov rsp, [rdx + rax*8]

    ; update exported launcher_rsp to parent frame (or 0 if back at root)
    test rax, rax
    jz .clear_exported_rsp
    mov rcx, [rdx + rax*8 - 8]
    mov [rel kernel_program_launcher_rsp], rcx
    jmp .restore_rflags

.clear_exported_rsp:
    mov qword [rel kernel_program_launcher_rsp], 0

.restore_rflags:
    lea rdx, [rel launcher_rflags_stack]
    mov rcx, [rdx + rax*8]
    mov [rel kernel_program_launcher_rflags], rcx
    push rcx
    popfq

    ; restore kernel callee-saved registers and return back to caller
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp

    xor eax, eax
    ret

.no_launcher_frame:
    ; nothing to return to, freeze here instead of jumping into nowhere
    mov qword [rel kernel_program_launcher_rsp], 0
    hlt
    jmp .no_launcher_frame

syscall_entry:
    ; swap user GS with kernel per-cpu GS so we can safely grab the garbage kernel stack
    swapgs

    ; Re-establish the kernel GS base after nested launches or task switches.
    ; This keeps the syscall scratch slot valid even if GS/KERNEL_GS was
    ; altered by an interrupt or context switch.
    lea rax, [rel bsp_cpu_data]
    mov rdx, rax
    shr rdx, 32
    mov ecx, MSR_IA32_GS_BASE
    wrmsr
    cld                     ; clear direction flag so userland cant make memcpy run backwards

    ; save user RSP into per-cpu scratch slot and switch to kernel stack
    mov [gs:8], rsp
    mov rsp, [gs:0]

    ; push user context onto kernel stack
    push qword [gs:8]       ; user RSP
    push rcx                ; user RIP (saved by syscall instruction)
    push r11                ; user RFLAGS (saved by syscall instruction)

    ; push all general-purpose registers (forms the struct passed to syscall_handler)
    push r15
    push r14
    push r13
    push r12
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rbx
    push rax

    ; pass pointer to saved register frame in RDI and call C handler
    mov rdi, rsp
    call syscall_handler

    ; disable interrupts while tearing down the stack frame and swapping GS back
    cli
    mov [rsp], rax          ; overwrite saved RAX with the syscall return value

    pop rax
    pop rbx
    pop rdx
    pop rsi
    pop rdi
    pop rbp
    pop r8
    pop r9
    pop r10
    pop r12
    pop r13
    pop r14
    pop r15

    ; pop user RFLAGS and sanitize so userland cant force IOPL=3 or disable interrupts
    pop r11
    or r11, 0x202           ; force IF=1
    and r11, 0x3C7FD7       ; strip IOPL, NT, RF, VM

    ; pop user RIP and check that its canonical (prevents intel sysret ring-0 #GP bug)
    pop rcx
    push rax                ; temporarily save return value while we check RCX
    mov rax, rcx
    shl rax, 16
    sar rax, 16
    cmp rax, rcx
    pop rax
    jne .bad_sysret_rip

    ; restore user stack, flip GS back to userland, and return to ring 3
    pop rsp
    swapgs
    o64 sysret

.bad_sysret_rip:
    ; user passed a non-canonical return address, kill the process safely in ring 0
    jmp syscall_exit_to_launcher
