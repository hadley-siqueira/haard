# A size below the top that no machine can map either: the kernel refuses it, with an
# error number where an address would be, and that stops with a message, rather than
# be given out as a block.
main:
    mov rdi, 0x3000000000000000
    call __alloc
    mov eax, 1
    ret
