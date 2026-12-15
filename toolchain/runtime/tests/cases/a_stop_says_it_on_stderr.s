# The message of a stop goes to stderr: with stdout closed, it is still read.
main:
    call __io_stdout
    mov rdi, rax
    call __io_close
    lea rdi, [rip + message]
    call __abort_with
    ud2
.section .rodata
message:
    .asciz "division by zero"
