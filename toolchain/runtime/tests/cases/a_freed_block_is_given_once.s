# A freed block is given out again once: the two after it in the same class are
# another block each, and neither is the other.
#   [rbp - 8] the first, [rbp - 16] the second, [rbp - 24] the third
main:
    push rbp
    mov rbp, rsp
    sub rsp, 32
    mov edi, 100
    call __alloc
    mov qword ptr [rbp - 8], rax
    mov rdi, rax
    call __free
    mov edi, 100
    call __alloc
    cmp rax, qword ptr [rbp - 8]
    jne .Lnot_reused
    mov qword ptr [rbp - 16], rax
    mov edi, 100
    call __alloc
    mov qword ptr [rbp - 24], rax
    cmp rax, qword ptr [rbp - 16]
    je .Lgiven_twice
    xor eax, eax
    leave
    ret
.Lnot_reused:
    mov eax, 1
    leave
    ret
.Lgiven_twice:
    mov eax, 2
    leave
    ret
