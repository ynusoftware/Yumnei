.section .text
.global yn_enter_user
yn_enter_user:
    /* Save the kernel continuation; syscall exit returns here.
       User code may change these registers, so keep the kernel's copies. */
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, yn_user_kernel_rsp(%rip)
    xorq %rax, %rax
    movw $0x1b, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    pushq %rax
    pushq %rsi
    pushfq
    popq %rax
    andq $~0x200, %rax
    pushq %rax
    xorq %rax, %rax
    movw $0x23, %ax
    pushq %rax
    pushq %rdi
    xorq %rdi, %rdi
    xorq %rsi, %rsi
    iretq

.global yn_int80_stub
yn_int80_stub:
    cld
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, %rbx
    movq %rsp, %rdi
    andq $-16, %rsp
    call yn_user_syscall_dispatch
    movq %rbx, %rsp
    cmpb $0, yn_user_exit_requested(%rip)
    jne 1f
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    iretq
1:
yn_return_to_kernel:
    movq yn_user_kernel_rsp(%rip), %rsp
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret

/* CPU exceptions 0-31. Some push an error code; pad the others. */
.macro EXC n
exc_\n:
    .if (\n == 8) || ((\n >= 10) && (\n <= 14)) || (\n == 17) || (\n == 21) || (\n == 29) || (\n == 30)
    .else
    pushq $0
    .endif
    pushq $\n
    jmp exc_common
.endm

.altmacro
.macro EXC_PTR n
    .quad exc_\n
.endm
.noaltmacro

.set i, 0
.rept 32
    .altmacro
    EXC %i
    .noaltmacro
    .set i, i+1
.endr

exc_common:
    cld
    movq 0(%rsp), %rdi      /* vector */
    movq 24(%rsp), %rsi     /* interrupted CS */
    andq $-16, %rsp
    call yn_exception_dispatch   /* returns only for user-mode faults */
    jmp yn_return_to_kernel

.section .rodata
.align 8
.global yn_exception_stubs
yn_exception_stubs:
.set i, 0
.rept 32
    .altmacro
    EXC_PTR %i
    .noaltmacro
    .set i, i+1
.endr

.section .bss
.align 8
.global yn_user_exit_requested
yn_user_exit_requested:
    .byte 0
.align 8
.global yn_user_kernel_rsp
yn_user_kernel_rsp:
    .quad 0
