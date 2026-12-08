# The one number that negates to itself, all 19 of its digits, and a zero length.
main:
    mov rdi, -9223372036854775808
    xor esi, esi
    call __index_failed
    ud2
