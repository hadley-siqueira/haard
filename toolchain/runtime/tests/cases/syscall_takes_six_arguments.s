# __syscall gives each of its six arguments to the kernel where Linux wants it, the
# sixth from the stack: an anonymous mapping whose offset, the sixth, is not a whole
# page is refused with EINVAL, -22, and the same one at offset 0 is given, of the
# length asked, readable and writable. The exit code says which failed.
#   [rbp - 8] what the kernel gave
main:
    push rbp
    mov rbp, rsp
    sub rsp, 16

    # offset 1, refused
    mov eax, 1
    push rax
    mov edi, 9
    xor esi, esi
    mov edx, 8192
    mov ecx, 3
    mov r8d, 0x22
    mov r9, -1
    call __syscall
    add rsp, 8
    cmp rax, -22
    jne .Lnot_refused

    # offset 0, given
    xor eax, eax
    push rax
    mov edi, 9
    xor esi, esi
    mov edx, 8192
    mov ecx, 3
    mov r8d, 0x22
    mov r9, -1
    call __syscall
    add rsp, 8
    test rax, rax
    js .Lnot_given
    mov qword ptr [rbp - 8], rax

    # its last byte can be written and read back
    mov byte ptr [rax + 8191], 42
    cmp byte ptr [rax + 8191], 42
    jne .Lnot_given

    # and munmap, with two, gives it back
    mov edi, 11
    mov rsi, qword ptr [rbp - 8]
    mov edx, 8192
    xor ecx, ecx
    xor r8d, r8d
    xor r9d, r9d
    xor eax, eax
    push rax
    call __syscall
    add rsp, 8
    test rax, rax
    jne .Lnot_given_back
    xor eax, eax
    leave
    ret
.Lnot_refused:
    mov eax, 1
    leave
    ret
.Lnot_given:
    mov eax, 2
    leave
    ret
.Lnot_given_back:
    mov eax, 3
    leave
    ret
