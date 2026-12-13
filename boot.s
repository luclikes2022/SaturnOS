.set MB2_MAGIC,    0xE85250D6
.set MB2_ARCH,     0                        # 0 = 32-bit protected mode i386
.set MB2_LENGTH,   mb2_header_end - mb2_header_start
.set MB2_CHECKSUM, -(MB2_MAGIC + MB2_ARCH + MB2_LENGTH)

.section .multiboot
.align 8
mb2_header_start:
    .long MB2_MAGIC
    .long MB2_ARCH
    .long MB2_LENGTH
    .long MB2_CHECKSUM

    # Framebuffer Tag (Type 5) - Requests a graphics framebuffer from GRUB/UEFI
    .align 8
    .short 5                                # Type = 5 (Framebuffer)
    .short 0                                # Flags = 0 (Required)
    .long 20                                # Size of this tag = 20 bytes
    .long 1024                              # Preferred width
    .long 768                               # Preferred height
    .long 32                                # Preferred depth (32 bpp)

    # End Tag (Type 0) - Required to close the Multiboot 2 header
    .align 8
    .short 0                                # Type = 0
    .short 0                                # Flags = 0
    .long 8                                 # Size = 8 bytes
mb2_header_end:

.section .bss
.align 16
stack_bottom:
.skip 16384
stack_top:

.section .text
.global _start
.type _start, @function
_start:
    mov $stack_top, %esp

    push %ebx                               # 2nd parameter: mb2_addr
    push %eax                               # 1st parameter: magic (0x36D76289)
    call kernel_main

    cli
1:  hlt
    jmp 1b
