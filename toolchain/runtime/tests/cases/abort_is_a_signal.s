# __abort ends a program by SIGABRT, as C's abort() does, and not by an exit with the
# code a shell would give the signal: a child started with it ignored and blocked
# calls __abort, and the parent says what ended it, the signal's number, 0 for an
# exit. The child's ignored and blocked come from its parent, as through an exec.
#   [rbp - 48] rt_sigaction's struct, [rbp - 16] the child's status
#   [rbp - 8] the blocked set, and then the text said
main:
    push rbp
    mov rbp, rsp
    sub rsp, 48

    # SIGABRT ignored: SIG_IGN is 1
    mov qword ptr [rbp - 48], 1
    mov qword ptr [rbp - 40], 0
    mov qword ptr [rbp - 32], 0
    mov qword ptr [rbp - 24], 0
    mov eax, 13
    mov edi, 6
    lea rsi, [rbp - 48]
    xor edx, edx
    mov r10d, 8
    syscall

    # and blocked: SIG_BLOCK is 0, and signal 6 is the bit 5
    mov qword ptr [rbp - 8], 32
    mov eax, 14
    xor edi, edi
    lea rsi, [rbp - 8]
    xor edx, edx
    mov r10d, 8
    syscall

    mov eax, 57
    syscall
    test rax, rax
    jne .Lparent
    call __abort
    ud2

.Lparent:
    mov rdi, rax
    mov eax, 61
    lea rsi, [rbp - 16]
    xor edx, edx
    xor r10d, r10d
    syscall

    # the low 7 bits of the status are the signal; one digit is enough
    mov eax, dword ptr [rbp - 16]
    and eax, 127
    add eax, 48
    mov byte ptr [rbp - 8], al
    mov byte ptr [rbp - 7], 10
    mov byte ptr [rbp - 6], 0
    lea rdi, [rbp - 8]
    call print_out
    xor eax, eax
    leave
    ret
