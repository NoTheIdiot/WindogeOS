[BITS 64]
section .text

extern sched_on_timer_tick
extern apic_eoi

global irq0_timer_stub
global elf_read_cr3
global elf_write_cr3
global elf_invlpg
global elf_cli
global elf_sti
global elf_hlt
global elf_trigger_timer_irq

irq0_timer_stub:
    push qword 0
    push qword 32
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

    mov rdi, rsp
    call sched_on_timer_tick
    mov rsp, rax

    call apic_eoi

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
    add rsp, 16
    iretq

elf_read_cr3:
    mov rax, cr3
    ret

elf_write_cr3:
    mov cr3, rdi
    ret

elf_invlpg:
    invlpg [rdi]
    ret

elf_cli:
    cli
    ret

elf_sti:
    sti
    ret

elf_hlt:
    hlt
    ret

elf_trigger_timer_irq:
    int 32
    ret