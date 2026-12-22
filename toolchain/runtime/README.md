# The runtime

What a native Haard program stands on, where the C++ path has libc (record 0084). It is
moving to Haard, a part at a time: the `.hd` files here are a package of their own, which
`hdc` compiles with the program, and `x86_64_linux.s` is what is still assembly, which
`hasm` takes with what `hdc` writes:

```
hdc --runtime toolchain/runtime --emit-asm program.hd > program.s
hasm x86_64_linux.s program.s -o program
```

**The Haard half.** Its modules are under a root named `runtime`, which sees only itself:
no `std` and no prelude, since the runtime is below them. Nothing imports it. A free
function named `__` something keeps that name as its label, which is how the call a
program makes to a native finds it, and every such function goes in, as `main` does.
The functions of `runtime.native` are natives, as those of `std.low_io` are (record
0030): what the Haard half stands on in assembly, `__syscall`. `hdc --runtime <dir> --emit-asm` with no input file writes the Haard half
alone, without `__before_main` and `__after_main`, for the tests below. Today it is
`memory.hd`, with `__copy`; `allocator.hd`, with `__alloc` and `__free`; `files.hd`,
with the `__io_` natives and the console; `file_system.hd`, with the `__fs_` natives
(record 0085); and `stops.hd`, with `__abort`, `__abort_with`, `__index_failed` and their
messages. Its globals start zeroed and nothing gives them a
value before `main`: what has to be set up, the console, is set up by `__open_console`,
which `_start` calls first.

Nothing but the kernel is below it: no libc, and system calls directly.

## What a program has to define

| label | given | gives |
|---|---|---|
| `main` | `rdi` the count of arguments, `rsi` their table | the exit code in `rax` |
| `__before_main` | | what the IR's initialisers are |
| `__after_main` | | what its finalisers are |

The calling convention is record 0084's: whole numbers and pointers in `rdi`, `rsi`,
`rdx`, `rcx`, `r8`, `r9`, floats in `xmm0` on, the result in `rax` or `xmm0`, and only
`rsp` and `rbp` are kept. Every label shares one namespace, `.L` ones too, and this file's
start with `.Lrt` or `__`.

## What it gives

`__io_open_read`, `__io_open_write`, `__io_read`, `__io_at_end`, `__io_write`,
`__io_close`, `__io_flush`, `__io_stdin`, `__io_stdout`, `__io_stderr`, `__fs_stat`,
`__fs_open_directory`, `__fs_next_entry`, `__fs_close_directory`, `__fs_current_directory`,
`__abort`, `__alloc`, and `__free`, as `std.low_io` and the IR name them; `__abort_with`, for a
message then a stop; `__index_failed`, for an index out of range; `__copy`, for a copy that
may overlap; and `__syscall`, for the Haard half. All of it but `_start` and `__syscall`
is Haard. A float's `//` needs nothing here: it is the IR's `ffloor` instruction, and its
`**` calls the `__pow` of the support package inside `hdc` (record 0084), which every
program is compiled with on all three paths.

**Output follows C's stdio**, since the C++ path is its oracle. `stdout` goes by the
block, or by the line on a terminal; `stderr` looks unbuffered, and is held only to the
end of a line, or until anything else would go out or wait, which costs a system call a
line and not one a byte. Everything open is flushed at the end of a program. `__abort` lets
out only the console and raises `SIGABRT` as C's `abort()` does: put back to its default
and unblocked first, since a program may be started with it ignored or blocked.

**The allocator** has size classes, powers of two from 32 bytes to 1 MB, each with a free
list, carved from chunks of 4 MB. With memory already mapped each call takes a bounded
time, which the WCET report needs. A larger block is a mapping of its own, given back when
freed. A freed small block never goes back to the kernel. Running out stops with a message.

## The tests

`tests/run.sh` runs programs written by hand, assembled with both halves (the Haard one
written alone by `hdc` first), and `as` and `ld` judge the runtime's bytes as an oracle. Each program runs under a time limit and a file size limit: a wrong one tends
to loop writing, and would otherwise fill the disk.

**Not proven by a case**: going on after a partial write, and trying a read or a write
again after a signal (EINTR), which nothing simple provokes; that closing a file gives
its descriptor and its memory back, which nothing a program sees shows; and the exit
`__abort` makes after its signal, which nothing reaches once the signal is let through.
