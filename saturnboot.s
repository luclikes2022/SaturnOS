.set MB2_MAGIC,    0xE85250D6
.set MB2_ARCH,     0          /* 0 = 32-bit protected mode i386 */
.set MB2_LEN,      (mb2_header_end - mb2_header_start)
.set MB2_CHECKSUM, -(MB2_MAGIC + MB2_ARCH + MB2_LEN)

.section .multiboot
.align 8
mb2_header_start:
    .long MB2_MAGIC
    .long MB2_ARCH
    .long MB2_LEN
    .long MB2_CHECKSUM

    /* Framebuffer tag (type 5) - requests 1024x768x32 */
    .align 8
    .short 5
    .short 0
    .long 20
    .long 1024
    .long 768
    .long 32

    /* End tag (type 0) */
    .align 8
    .short 0
    .short 0
    .long 8
mb2_header_end:

.section .text
.global _start
.extern saturninstall_main

_start:
    mov $stack_top, %esp
    push %ebx               /* 2nd arg: Multiboot 2 info struct pointer */
    push %eax               /* 1st arg: Multiboot 2 magic number */
    call saturninstall_main

    cli
1:  hlt
    jmp 1b

.section .bss
.align 16
stack_bottom:
    .skip 16384
stack_top:
