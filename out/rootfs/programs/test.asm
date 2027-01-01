bits 64
global _start
section .text
_start:
    mov rax, 8
    mov rbx, 3
    add rax, rbx
    cmp rax, 11
    jne fail
    mov rax, 1
    mov rdi, 1
    xor rsi, rsi
    syscall
fail:
    mov rax, 1
    mov rdi, 1
    mov rsi, 7
    syscall
