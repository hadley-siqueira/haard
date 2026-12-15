# A file does only what it was opened for, as C's: a read of one opened for writing
# gives the end's byte and has not met the end, and its writing is kept; a write to
# one opened for reading, and a flush of it, change nothing, and the next read goes
# on where it was. The exit code says which failed.
#   [rbp - 8] the file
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
    mov rdi, qword ptr [rbp - 8]
    call __io_read
    cmp al, -1
    jne .Lwriting_read
    mov rdi, qword ptr [rbp - 8]
    call __io_at_end
    test al, al
    jne .Lwriting_read
    mov rdi, qword ptr [rbp - 8]
    call __io_close

    # "ab" back, a write and a flush between the two reads
    lea rdi, [rip + path]
    call __io_open_read
    mov qword ptr [rbp - 8], rax
    mov rdi, rax
    call __io_read
    cmp al, 97
    jne .Lreading_wrote
    mov rdi, qword ptr [rbp - 8]
    mov esi, 120
    call __io_write
    mov rdi, qword ptr [rbp - 8]
    call __io_flush
    mov rdi, qword ptr [rbp - 8]
    call __io_read
    cmp al, 98
    jne .Lreading_wrote
    mov rdi, qword ptr [rbp - 8]
    call __io_close
    xor eax, eax
    leave
    ret
.Lwriting_read:
    mov eax, 1
    leave
    ret
.Lreading_wrote:
    mov eax, 2
    leave
    ret
.section .rodata
path:
    .asciz "out.txt"
text:
    .asciz "ab"
