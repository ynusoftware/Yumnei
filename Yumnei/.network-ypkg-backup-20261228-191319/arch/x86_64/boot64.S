/* Temporary Multiboot2-to-long-mode bootstrap used by the x86-64 smoke target. */
.set MB2_MAGIC, 0xe85250d6
.set MB2_ARCH, 0
.set MB2_LENGTH, mb2_header_end - mb2_header_start
.set MB2_CHECKSUM, -(MB2_MAGIC + MB2_ARCH + MB2_LENGTH)

.section .multiboot,"a"
.align 8
mb2_header_start:
    .long MB2_MAGIC
    .long MB2_ARCH
    .long MB2_LENGTH
    .long MB2_CHECKSUM
    .short 0
    .short 0
    .long 8
mb2_header_end:

.section .text
.code32
.global _start64
.extern kernel64_main

_start64:
    cli
    cld
    movl %eax, boot_magic
    movl %ebx, boot_info
    movl $boot_stack_top, %esp

    /* Confirm extended CPUID leaf and long-mode support. */
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb boot_fail
    movl $0x80000001, %eax
    cpuid
    btl $29, %edx
    jnc boot_fail

    /* Build a 1 GiB identity map using 2 MiB pages. */
    movl $(boot_pdpt + 3), %eax
    movl %eax, boot_pml4
    movl $0, boot_pml4 + 4
    movl $(boot_pd + 3), %eax
    movl %eax, boot_pdpt
    movl $0, boot_pdpt + 4

    movl $boot_pd, %edi
    movl $0x83, %eax
    movl $512, %ecx
1:
    movl %eax, (%edi)
    movl $0, 4(%edi)
    addl $0x200000, %eax
    addl $8, %edi
    loop 1b

    /* Enable PAE, load CR3, set EFER.LME, then enable paging. */
    movl %cr4, %eax
    /* Long-mode paging uses 2 MiB PDEs; enable both PAE and PSE. */
    orl $0x30, %eax
    movl %eax, %cr4
    movl $boot_pml4, %eax
    movl %eax, %cr3

    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr

    lgdt boot_gdt_pointer
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0
    ljmp $0x08, $long_mode_entry

boot_fail:
    movw $0x3f8, %dx
    movb $'E', %al
    outb %al, %dx
2:
    cli
    hlt
    jmp 2b

.code64
long_mode_entry:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs
    leaq boot_stack_top(%rip), %rsp
    andq $-16, %rsp

    movl boot_magic(%rip), %edi
    movl boot_info(%rip), %esi
    call kernel64_main
3:
    cli
    hlt
    jmp 3b

 .align 8
.global boot_gdt
boot_gdt:
    .quad 0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
    .quad 0x00CFF2000000FFFF
    .quad 0x00AFFA000000FFFF
    .quad 0
    .quad 0
.global boot_gdt_end
boot_gdt_end:
boot_gdt_pointer:
    .word boot_gdt_end - boot_gdt - 1
    .long boot_gdt

.section .bss
.align 4096
 .global boot_pml4
boot_pml4:
    .skip 4096
.align 4096
.global boot_pdpt
boot_pdpt:
    .skip 4096
.align 4096
boot_pd:
    .skip 4096
.align 16
boot_magic:
    .long 0
boot_info:
    .long 0
.align 16
boot_stack:
    .skip 65536
boot_stack_top:

