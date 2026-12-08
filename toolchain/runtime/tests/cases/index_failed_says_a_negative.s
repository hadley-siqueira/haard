# What was printed goes first, then the message, then the signal.
main:
    lea rdi, [rip + printed]
    call print_out
    mov rdi, -1
    mov esi, 4
    call __index_failed
    ud2
.section .rodata
printed:
    .asciz "printed\n"
