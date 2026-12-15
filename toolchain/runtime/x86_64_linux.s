# The runtime of a native Haard program on x86-64 Linux: what libc gave the C++ path
# (record 0084). Nothing but the kernel is below it.
#
#   _start                  opens the console, calls __before_main, main,
#                           __after_main, flushes, exits
#   __syscall               what the Haard half stands on
#   __abort                 the native of std.low_io
#   __abort_with            a message, then __abort
#   __index_failed          the message of an index out of range, then __abort
#   __floor                 until the IR has its ffloor instruction
#
# The rest is Haard, in the .hd files next to this one: the allocator, the files and
# the console, which the stops here reach through __io_stdout and __io_stderr.
#
# Calling convention, record 0084: whole numbers and pointers in rdi, rsi, rdx, rcx,
# r8, r9; floats in xmm0-xmm7; the result in rax or xmm0; only rsp and rbp are kept.
# A file of hdc's defines 'main', '__before_main' and '__after_main'. The '.Lrt' labels
# are this file's, since every file of a program shares its labels.
#
# 'main' is given the count and the table of arguments. Its result is the exit code.

# ---- the start and the end

_start:
    xor ebp, ebp
    call __open_console
    call __before_main
    mov rdi, qword ptr [rsp]
    lea rsi, [rsp + 8]
    call main
    push rax
    call __after_main
    call __flush_all
    pop rdi
    mov eax, 231
    syscall
    ud2

# ---- stopping

# What was printed goes out, and then the signal, which is what C's abort() is: a
# shell reads it as 134. Only the console: C's abort() leaves other files unflushed
__abort:
    call __io_stdout
    mov rdi, rax
    call __flush_file
    call __io_stderr
    mov rdi, rax
    call __flush_file
    mov eax, 39
    syscall
    mov rdi, rax
    mov esi, 6
    mov eax, 62
    syscall
    mov edi, 134
    mov eax, 231
    syscall
    ud2

# rdi: the message, which ends in a zero
__abort_with:
    push rbp
    mov rbp, rsp
    sub rsp, 8
    mov qword ptr [rbp - 8], rdi
    call __io_stdout
    mov rdi, rax
    call __flush_file
    mov rdi, qword ptr [rbp - 8]
    call __write_text
    mov edi, 10
    call __write_byte
    call __abort
    ud2

# rdi: the index, as a signed number, rsi: the length
__index_failed:
    push rbp
    mov rbp, rsp
    sub rsp, 16
    mov qword ptr [rbp - 8], rdi
    mov qword ptr [rbp - 16], rsi
    call __io_stdout
    mov rdi, rax
    call __flush_file
    lea rdi, [rip + __index_text]
    call __write_text
    mov rdi, qword ptr [rbp - 8]
    call __write_number
    lea rdi, [rip + __out_of_range_text]
    call __write_text
    mov rdi, qword ptr [rbp - 16]
    call __write_number
    mov edi, 10
    call __write_byte
    call __abort
    ud2

# rdi: a text ending in a zero, to stderr
__write_text:
    push rbp
    mov rbp, rsp
    sub rsp, 8
    mov qword ptr [rbp - 8], rdi
.Lrt_write_text_next:
    mov rax, qword ptr [rbp - 8]
    movzx esi, byte ptr [rax]
    test esi, esi
    je .Lrt_write_text_end
    add rax, 1
    mov qword ptr [rbp - 8], rax
    mov edi, esi
    call __write_byte
    jmp .Lrt_write_text_next
.Lrt_write_text_end:
    leave
    ret

# dil: a byte, to stderr
__write_byte:
    push rbp
    mov rbp, rsp
    sub rsp, 8
    mov qword ptr [rbp - 8], rdi
    call __io_stderr
    mov rdi, rax
    mov rsi, qword ptr [rbp - 8]
    call __io_write
    leave
    ret

# rdi: a signed number, to stderr. Its digits are made last first, downwards from
# [rbp - 16], and 20 is the most there can be. The smallest number negates to itself,
# which is its magnitude when read as unsigned, and that is how 'div' reads it
__write_number:
    push rbp
    mov rbp, rsp
    sub rsp, 48
    mov rax, rdi
    test rax, rax
    jns .Lrt_write_number_digits
    neg rax
    mov qword ptr [rbp - 8], rax
    mov edi, 45
    call __write_byte
    mov rax, qword ptr [rbp - 8]
.Lrt_write_number_digits:
    lea rsi, [rbp - 16]
    mov ecx, 10
.Lrt_write_number_digit:
    xor edx, edx
    div rcx
    add edx, 48
    sub rsi, 1
    mov byte ptr [rsi], dl
    test rax, rax
    jne .Lrt_write_number_digit
    mov qword ptr [rbp - 8], rsi
.Lrt_write_number_next:
    mov rax, qword ptr [rbp - 8]
    lea rcx, [rbp - 16]
    cmp rax, rcx
    jae .Lrt_write_number_end
    movzx edi, byte ptr [rax]
    add rax, 1
    mov qword ptr [rbp - 8], rax
    call __write_byte
    jmp .Lrt_write_number_next
.Lrt_write_number_end:
    leave
    ret

# ---- memory

# __copy is Haard now, in memory.hd

# ---- the system calls

# What the Haard half stands on (runtime.native): the number in rdi and the six
# arguments in rsi, rdx, rcx, r8, r9 and the stack, moved to where Linux wants them.
# rax: what the kernel gave, a negative error number when it failed
__syscall:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    mov r9, qword ptr [rsp + 8]
    syscall
    ret

# __alloc and __free are Haard now, in allocator.hd

# ---- numbers

# xmm0, rounded towards minus infinity, exactly
__floor:
    roundsd xmm0, xmm0, 9
    ret

.section .rodata
__index_text:
    .asciz "index "
__out_of_range_text:
    .asciz " out of range for length "
