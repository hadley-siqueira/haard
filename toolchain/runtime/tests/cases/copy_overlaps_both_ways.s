# A window moved up and one moved down over the same bytes, a copy onto itself and two
# of nothing: going the wrong way, the text comes out smeared.
main:
    # "abcdef" up by two: "ababcdef"
    lea rax, [rip + up]
    lea rdi, [rax + 2]
    mov rsi, rax
    mov edx, 6
    call __copy
    lea rdi, [rip + up]
    call print_out

    # "abcdefgh" down by two: "cdefghgh"
    lea rax, [rip + down]
    mov rdi, rax
    lea rsi, [rax + 2]
    mov edx, 6
    call __copy
    lea rdi, [rip + down]
    call print_out

    # onto itself, and nothing at all, both ways: from where nothing can be read, and
    # from a byte above, which a copy of nothing must not take
    lea rax, [rip + same]
    mov rdi, rax
    mov rsi, rax
    mov edx, 5
    call __copy
    lea rdi, [rip + same]
    xor esi, esi
    xor edx, edx
    call __copy
    lea rax, [rip + same]
    mov rdi, rax
    lea rsi, [rax + 1]
    xor edx, edx
    call __copy
    lea rdi, [rip + same]
    call print_out
    xor eax, eax
    ret
.data
up:
    .asciz "abcdef  \n"
down:
    .asciz "abcdefgh\n"
same:
    .asciz "same\n"
