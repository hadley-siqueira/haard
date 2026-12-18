# The runtime of a native Haard program on x86-64 Linux: what libc gave the C++ path
# (record 0084). Nothing but the kernel is below it.
#
#   _start                  opens the console, calls __before_main, main,
#                           __after_main, flushes, exits
#   __syscall               what the Haard half stands on
#   __floor                 until the IR has its ffloor instruction
#
# The rest is Haard, in the .hd files next to this one: the allocator, the files and
# the console, and the stops and their messages.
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

# __abort, __abort_with, __index_failed and their messages are Haard now, in stops.hd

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
