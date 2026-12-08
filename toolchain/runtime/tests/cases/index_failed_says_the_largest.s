# Each digit in its place, and a length that is not a round number.
main:
    mov rdi, 9223372036854775807
    mov esi, 1203
    call __index_failed
    ud2
