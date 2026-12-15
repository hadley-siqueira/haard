# Files closed in any order leave the list of what is open whole: of three, the middle
# one and then the oldest are closed, and a fourth is given the oldest's memory. The
# end of the program writes the two left open, once each, and ends.
#   [rbp - 8] the oldest, [rbp - 16] the middle, [rbp - 24] the newest,
#   [rbp - 32] the fourth
main:
    push rbp
    mov rbp, rsp
    sub rsp, 32
    lea rdi, [rip + oldest]
    call __io_open_write
    mov qword ptr [rbp - 8], rax
    lea rdi, [rip + middle]
    call __io_open_write
    mov qword ptr [rbp - 16], rax
    lea rdi, [rip + newest]
    call __io_open_write
    mov qword ptr [rbp - 24], rax
    mov rdi, qword ptr [rbp - 16]
    call __io_close
    mov rdi, qword ptr [rbp - 8]
    call __io_close
    lea rdi, [rip + fourth]
    call __io_open_write
    mov qword ptr [rbp - 32], rax
    mov rdi, qword ptr [rbp - 24]
    lea rsi, [rip + text_newest]
    call print
    mov rdi, qword ptr [rbp - 32]
    lea rsi, [rip + text_fourth]
    call print
    xor eax, eax
    leave
    ret
.section .rodata
oldest:
    .asciz "oldest.txt"
middle:
    .asciz "middle.txt"
newest:
    .asciz "out.txt"
fourth:
    .asciz "out2.txt"
text_newest:
    .asciz "the newest\n"
text_fourth:
    .asciz "the fourth\n"
