# stdout closed by the program is not one of the files it opened: the list of those
# stays as it was, and the end of the program still writes the one left open.
main:
    push rbp
    mov rbp, rsp
    sub rsp, 16
    lea rdi, [rip + path]
    call __io_open_write
    mov qword ptr [rbp - 8], rax
    mov rdi, rax
    lea rsi, [rip + text]
    call print
    call __io_stdout
    mov rdi, rax
    call __io_close
    xor eax, eax
    leave
    ret
.section .rodata
path:
    .asciz "out.txt"
text:
    .asciz "still written\n"
