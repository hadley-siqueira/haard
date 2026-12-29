# 0084 — The native back ends

Status: **decided**, 2026-11-04, with the spelling of a label's root still open
(below). Hadley answered questions 71-77 of `notes/ir-questions.md`, then ten more
questions one at a time; the table is his. **Steps 1 and 2 of the order below are built, in
`toolchain/`, 2026-11-05, step 3 is built, 2026-12-08, `__pow` last, 2026-12-18, and step 4, the bootstrap's steps 2
and 3, 2026-12-21.** The reasoning behind the first seven is in
`notes/ir-questions-explained.md`.

| | |
|---|---|
| An assembler and a linker of our own, **written in Haard**, the first version going through the C++ path | **decided**, 71 |
| `as` and `ld` are not a supported route; `as` may be an **oracle in the test suite**, and nothing else | **decided**, 71 |
| The processor has no assembler; this one will be it, in Haard | **decided**, 72 |
| Linux only in the first version | **decided**, 73 |
| No interoperating with C, unless it becomes extremely necessary | **decided**, 74 |
| Direct system calls, no libc | **decided**, 75 |
| Debug information is generated, and the tools may work closely with the compiler; no `as`/`ld` legacy to keep | **decided**, 76 |
| A fixed address first, with the code already position independent; **PIE the default on Linux before a public version** | **decided**, 77, option (c) |
| **x86-64 is the first target**: every step runs here at once, where ARM64 needs an emulator in the suite and the processor's ISA is still moving | **decided**, Hadley, 2026-11-04 |
| **Two steps for now**: `hdc` writes text and a `Makefile` runs the tool, as with g++ today. When `hdc` is in Haard, the tool goes inside it, **if that still makes sense then**. A separate driver, as `go build`, can come later without touching either | **decided**, Hadley, 2026-11-04 |
| **The text is Intel order, one instruction per line, a subset `as` reads** given `.intel_syntax noprefix`. What is only ours is a directive of ours, stripped for `as` in the tests. This is no promise of compatibility: it may diverge if the oracle stops being useful | **decided**, Hadley, 2026-11-04 |
| **A branch on x86-64 always takes the long form**, four bytes of distance, with no relaxation: every size is known in one pass, which WCET wants. Measured on `hdc` built by g++ with no `-O`: 3.6% more code. `as` chooses the short form by itself, so the tests' filter adds `{disp32}`, which was tried and forces the long one. Choosing the short form can be added later | **decided**, Hadley, 2026-11-04 |
| **A conditional branch on ARM64 follows a rule per function**: up to 1 MB, always `b.cond`; larger, always the inverted branch over a `b`. Every instruction is 4 bytes, so counting them gives the size in one pass, with no relaxation. To be reviewed if ARM64 shows otherwise. The largest of `hdc`'s 8,065 functions on x86-64 is 17,077 bytes | **decided**, Hadley, 2026-11-04 |
| **The calling convention is our own**, free of the C ABI, in System V's register order: whole numbers and pointers in `rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9`, floats in `xmm0`-`xmm7`, the rest on the stack, the result in `rax` or `xmm0`. A struct or class by value always goes through a hidden pointer, the result too. No varargs and no red zone. Only `rsp` and `rbp` are preserved for now, and `rbp` is always the frame pointer. A program compiled whole may change this at any time | **decided**, Hadley, 2026-11-04 |
| **No register allocation at first**: every value in its slot, as the IR's memory form has them (record 0077). **A global allocator, over SSA and linear scan, once `tests/emitter` passes natively**, and the plain path stays to compare against. Nothing per block in between | **decided**, Hadley, 2026-11-04 |
| **Sizes and addresses are in the ELF symbol table now**, with each label's name, address and size, which gdb, `readelf` and `objdump` read. **A map only when WCET needs one**, and it may never be needed once the tool lives inside `hdc`. `hdc` does not compute sizes itself, which would duplicate the encoder | **decided**, Hadley, 2026-11-04 |
| **Debug information is DWARF, written by our tools, in parts**: `.debug_line` early, since it helps debug the back end itself, reaching the tool through a directive of ours; `.debug_info` later. The symbol table comes first (above). **A format and a debugger of our own would be interesting in the future**, since they could know everything about Haard, enums and generics included | **decided**, Hadley, 2026-11-04 |
| **`floor` is an IR instruction, `ffloor`** (`roundsd`, which needs SSE4.1, on x86-64, `frintm` on ARM64). Its result is exact, so no implementation can disagree | **decided**, Hadley, 2026-11-04 |
| **`pow` is written in software, in Haard, in `std`, of good quality**: an algorithm such as fdlibm's, using the machine's ordinary float operations, the same on every target and on all three paths. A crude `exp(y * log(x))` measured a worst of 102 ulp against libm and 7.3 on average, and would change programs' results when improved. It may come last in the back end; until then the C++ path keeps libm's | **decided**, Hadley, 2026-11-04 |
| **How `pow` is written** (Hadley, 2026-12-18, three questions, each the recommendation): **in a support package of Haard that `hdc` compiles with every program on all three paths**, as the runtime is on the native one, so `**` needs no import and gives the same bits everywhere, and the trimmed copies of `std/` in the tests do not change; **a port of fdlibm's `e_pow.c`**, under 1 ulp, constants and no tables, keeping Sun's notice; and **the bits of a float through intrinsics the compiler knows**, such as `bits_of(x : f64) -> u64` and `f64_of_bits(b : u64) -> f64`, a `bitcast` instruction in the IR and `memcpy` on the C++ path, where a pointer cast would break strict aliasing. **The support package is inside `hdc`**: its Haard source is built into the binary, as the emitter carries its C++ helpers' text, so no flag is given and nothing is searched (record 0010), and only what a program reaches of it is written; the `hdc` of the bootstrap will need a way to carry it too | **decided**, Hadley, 2026-12-18 |
| **The first goal of the back end is a correct result, not speed.** If need be, the worst case can go entirely to software, with no help from the hardware | **decided**, Hadley, 2026-11-04: *"o objetivo inicial é garantir que o backend produza resultado correto e não velocidade de execução"* |
| Labels keep their readable names, `"std.io.print(i32)"`, natively, with parallel builds to `.o` in mind | **asked**, Hadley; two points are open, under *Names* |

## The shape

```
hdc  -->  text  -->  assembler and linker, in Haard  -->  a static ELF
```

`hdc` writes text and a separate tool encodes it. This is what makes it a
simplification: the compiler keeps the small part (about 300 to 400 lines per target,
an estimate), and x86-64, ARM64 and the processor share one way out. When `hdc` itself
is in Haard, the tool can become a library inside it, with no process and no text.

## The bootstrap

1. `hasm.hd` through `hdc`, C++ and g++ gives a working assembler. **Measured**, see below.
2. With a native back end, `hdc` compiles `hasm.hd` to text, and that assembler makes a
   native one.
3. The native one assembles itself, and the result has to be identical byte for byte.
4. When `hdc` is in Haard, the tool can move inside it.

Steps 2 and 3 are built (2026-12-21, *What the bootstrap's steps 2 and 3 built*, below);
step 4 waits on `hdc` in Haard. The C++ path is what lets the
whole chain be rebuilt from nothing, with no binary kept in the repository, so **it
stays**, as the bootstrap and as an oracle.

## What was measured

A probe of 287 lines of Haard, 2026-11-04, not kept in the repository: a few x86-64
forms, quoted labels and a static ELF.

- Through Haard, C++ and g++, it built a program that ran with no `as`, `ld` or libc.
- On a generated file of a million lines, its bytes were identical to `as`'s, in 0.64 s
  and 40 MB against 0.97 s and 20 MB. It knows far fewer forms than `as`, so this shows
  that Haard is not too slow for the job, not that it is faster.
- `mov edi, eax`, a form it did not know, became garbage in silence. The million lines
  did not have that form, and a small program found it. So **the real one refuses
  whatever it does not know**, and being an oracle is what `as` is for.
- `ld` took `"std.io.print(i32)"` with nothing mangled. Mangling never was the linker's
  demand beyond a unique name.
- One program of 138 bytes, the same instructions, read the same address on six runs
  at a fixed address and six different ones as PIE.

## Names

The label is the full name, readable, in the text and in the symbol table. A program
compiled whole needs nothing more. Parallel builds to `.o` would need two more things,
and it is cheaper to leave room for them now than to rename later:

- **The root or version**: record 0010 allows two versions of one library in one
  program, so `"std.io.print(i32)"` alone is not unique. Something like
  `"std@1.2:std.io.print(i32)"`, spelling open.
- **A generic instantiated twice**: two `.o` may both make `Array<i32>`. The linker
  needs a rule, keeping one, and in a format of our own that can be part of the format.

The `.o` format and the full linker come with parallel builds. The first version writes
only a static ELF.

## What has to be written that libc gave

- **`_start`**: reads `argc` and `argv` from the stack, runs what comes before `main`,
  and exits through the system call.
- **An allocator** behind `__alloc` and `__free`, over `mmap`. Its behaviour matters to
  the WCET report and has to fail with a message.
- **The natives of `std.low_io`**: `__io_open_read`, `__io_open_write`, `__io_read`,
  `__io_at_end`, `__io_write`, `__io_close`, `__io_flush`, `__io_stdout`, `__io_stdin`,
  `__io_stderr` and `__abort`. Today they lean on C's `FILE`, whose **buffer** is what
  makes one character at a time cheap. A system call per character would not be, so the
  buffer has to be written, and flushed at exit and before stopping.
- **`__check_index`** is no native here: the IR already has it as an instruction.
- **Making a file executable**, a native Haard does not have and the tool needs. The
  probe used `chmod` from the shell.

## What stays as it is

- **The layout** still follows the Itanium ABI (record 0077), although no C or C++ is
  called. `tests/ir_layout` checks it against g++, and the C++ path needs it while it
  is an oracle. Whether to leave it, later, is its own question.
- **Questions 25-70** concern the processor and do not block x86-64.

## What step 1 built

`toolchain/hasm/`, a project of its own: `hasm <input.s> -o <output>` makes a
static ELF. `toolchain/hasm/README.md` lists what it reads. Its tests hold three things against
`as` and `ld`: every form it knows, byte for byte; every instruction against every shape
of operand, where whatever it does not refuse has to come out the same; and the
addresses, sections, symbols and entry.

The choices the table above left open, each easy to change:

- **Every symbol is `STB_LOCAL`.** A program is compiled whole, so nothing is left for a
  global to mean. `.globl` is refused, and the tests' filter adds it for `ld`.
- **`.balign` is refused in `.text`**, where `as` fills with its own table of long nops.
  Nothing needs a function aligned while the goal is a correct result.
- **A memory operand has one spelling**, `[base + index*scale + disp]` or `[rip + label]`,
  with no offset after a label. An absolute address is refused.
- **`.ascii` knows `\n`, `\t`, `\\` and `\"`.** Other bytes are `.byte`, because `as` reads
  `\x` with as many digits as follow, where record 0082 reads two.
- **The output is not marked executable**: Haard has no way to yet (below), so the caller
  runs `chmod +x`.
- **Not yet there, added when the back end asks**: `rep movs`, and the memory form of the
  SSE bitwise operations.

## What step 2 built

`toolchain/runtime/x86_64_linux.s`, in assembly, which `hasm` takes with what `hdc` writes,
since it now reads several files as one program. `toolchain/runtime/README.md` says what it
gives and what a program has to define. What the back end has to know:

- **`hdc` writes `__before_main` and `__after_main`**, which call the IR's initialisers and
  finalisers, and `main` takes the count and the table of arguments, as the IR's does.
- **`__abort_with(message)`** is how an instruction that stops says why. A failed
  `check_index` has its own, `__index_failed(index, length)`, since its message writes two
  numbers; it came with step 3's part 2, with `__copy`.
- **`__pow` was not there**, as the table above allowed, until the support package
  (2026-12-18); `__floor` was, until `ffloor` (2026-12-18).

Output follows C's stdio, the C++ path being its oracle. The one difference is held on
purpose and cannot be told from outside but in time: `stderr` is held to the end of a line,
or until anything else would go out or wait. A byte at a time, as C's, made a system call a
byte, and `hasm` took 4.5 s of system time to report 240,000 refusals that way.

**The runtime moves to Haard after step 3** (Hadley, 2026-11-05: *"depois vamos fazer sim a
reescrita para haard o que for possível e manter em assembly apenas o essencial, como o
syscall"*). The allocator and the files become Haard over one `__syscall` native, leaving
`_start`, that native and the system call numbers per target; ARM64 shares them, and the
processor the allocator's logic, its start-up and any OS being open in questions 32-45. Not
before: while the back end can still be wrong, a runtime independent of it says whose bug
it is. The allocator cannot use `new`, and nothing there may depend on a global built before
`main`.

**How it moves** (Hadley, 2026-12-08, four questions, each the recommendation):

- **The runtime is a Haard package**, `toolchain/runtime`, which `hdc --emit-asm` compiles
  with the program, as it does `std`: a program is compiled whole, so there is no library
  to link apart. What stays in assembly is `_start` and `__syscall`, per target.
- **A function of that package named `__` something is written under its bare name**, so
  the call the IR makes to the native `__alloc` reaches it in `hasm`. It is record 0030's
  rule again, by name and only inside one package; the C++ path and the interpreter keep
  their own natives and do not see the package.
- **`as` converts between a pointer and `usize` or `isize`**: `reinterpret_cast` on the
  C++ path, `ptrtoint` and `inttoptr` in the IR. What `mmap` gives back is a number, and an
  allocator has to make it a pointer. Record 0049 already allowed it, with `i64` and `u64`
  too, and that list is kept: only the lowering was missing.
  **Built** 2026-12-08: the lowerer makes `ptrtoint` and `inttoptr`, the writer writes
  `inttoptr` as it does `ptrtoint` (64 bits either side), case
  `tests/native/cases/pointers_and_numbers_either_way`, four sabotages red.
- **Everything but `_start` and `__syscall` moves**, in parts, each proven by sabotage:
  the allocator; the files and their buffers; `__abort`, `__abort_with`, `__index_failed`
  and their messages; `__copy`; `__floor`; and last `__pow`, the one program left.
  **All of it is built** (2026-12-18): `x86_64_linux.s` is `_start` and `__syscall`.

**What the delivery built** (2026-12-09). `hdc --runtime <dir>` opens a root named
`runtime` on that directory and interns its every module after the program's, so module 0
is still the program's; the root sees only itself and gets no prelude. The lowerer takes
every `__` function of it as a root, as it takes `main`, and writes it under its bare name;
`runtime.native`'s functions are natives, and the statement checker lets their `pass`
bodies be, as it does `std.low_io`'s, only in the runtime's root. With no input file,
`hdc` writes the runtime alone, without `__before_main` and `__after_main`, which the
runtime's own tests assemble with programs written by hand. `--runtime` goes with
`--emit-asm` alone. The first function moved is `__copy`, in `toolchain/runtime/memory.hd`.
Four cases in `tests/compilation` (the order of the modules, no prelude, the runtime alone,
a runtime with no module, and a program's own module named `runtime.native`, which is not
one), and the driver's refusal checked in `tests/native`. Twelve sabotages, all red. It
found a bug of the lowering that had been waiting: five functions held a reference into
the list of signatures across a call that may add one, and declaring the runtime first made
the list grow there. They hold a copy now.

**What the allocator built** (2026-12-15). `__alloc` and `__free` are Haard, in
`toolchain/runtime/allocator.hd`, the same design the assembly had: size classes from 32
bytes to 1 MB over chunks of 4 MB, a free list a class, a larger block its own mapping.
Its globals start zeroed and are never given a value before `main`, so a program written
by hand, with no initialiser, has them right. `runtime.native` declares `__syscall`, a
number and six arguments, and for now `__abort_with`, which stays assembly until the stops
move; `__syscall` itself is eleven lines of `x86_64_linux.s` moving our convention's
registers, and the seventh argument from the stack, to Linux's. Three cases were added to
the runtime's tests: the sixth argument of a system call reaches the kernel (an offset
that is not a page is refused), a freed block is given out once, and the kernel's own
refusal of a mapping stops with *out of memory*; the last two were holes the assembly had
too. Eighteen sabotages, all red, the natives of `runtime.native` taken as functions among
them. Writing it found that `-1` given to an `i64` parameter is refused
(`docs/PENDING.md`).

**What the files built** (2026-12-15). The `__io_` natives, `__flush_file` and
`__flush_all` are Haard, in `toolchain/runtime/files.hd`, with C's stdio kept as it was.
A `File` is a struct of the module, and one a program opens shares a block with its
buffer. The console's three files and buffers are zeroed globals, which
`__open_console`, the first thing `_start` calls, gives their descriptors and modes,
TCGETS included: the zeroed-globals rule holds and nothing waits on `__before_main`. What
stays in assembly reaches the console through `__io_stdout` and `__io_stderr`, by a
`__write_byte` of its own, until the stops move. Four cases were added: a file does only
what it was opened for (a read of one opened to write, a write and a flush of one opened
to read), files closed in any order leave the list whole, closing `stdout` does not lose
the files a program opened, and a stop's message goes to `stderr` (with `stdout` closed);
all four were holes in the tests of the assembly too, found by sabotages that stayed
green. Twenty-eight sabotages, all red; not proven are trying again after EINTR, going on
after a partial write, and the `close` and `__free` of a closed file, which no case sees.

**What the stops built** (2026-12-18). `__abort`, `__abort_with` and `__index_failed` are
Haard, in `toolchain/runtime/stops.hd`, with the messages they write to `stderr` through
`__io_write`: the text, a signed number, and the digits of a `u64`, which hold the
magnitude of the smallest `i64` since `0 - (n as u64)` wraps. `runtime.native` keeps
`__syscall` alone, and the allocator imports `runtime.stops`, a cycle with
`runtime.files` the module loop takes. `__abort` is C's `abort()` more closely than the
assembly was: `SIGABRT` is put back to its default and unblocked before it is raised, so
a program started with it ignored or blocked, which it inherits, still dies of it. One
case was added, `abort_is_a_signal`: a child with `SIGABRT` ignored and blocked calls
`__abort`, and its parent says the signal that ended it; it closed a hole of the
assembly's too, where raising no signal at all was green, since a shell reads the exit
after it as the same 134. Twenty-six sabotages, all red but one: the exit after the
signal, which nothing reaches. `x86_64_linux.s` is `_start`, `__syscall` and `__floor`.

**What `ffloor` built** (2026-12-18). A float's `//` lowers to `fdiv` and then `ffloor`, an
instruction of the IR on either float, where it called the native `__floor`: the
interpreter computes it with C's `floor`, the x86-64 writer with `roundsd` (or `roundss`)
in mode 9, towards minus infinity with the inexact exception held back, and the C++ path
keeps its helper over `std::floor`. All three give the same bits, since the answer is
exact. `__floor` left `x86_64_linux.s`, which is `_start` and `__syscall` now, and its
case in the runtime's tests went with it: what it proved is in `tests/native`'s
`floats_floor_divide`, three ways live (down for a negative, a zero's sign, a NaN, an
infinity, a number too large for a fraction, an `f32`'s quotient taken wide, either side
of a whole number). `tests/ir` prints it and refuses it on a whole number. Eight
sabotages, all red; the narrow branch is not reached from Haard, which always floors an
`f64`, and only `tests/ir` prints it.

**What `pow` built** (2026-12-18). A float's `**` calls `__pow`, which is Haard on all three
paths: the C++ path's `__power_f` calls it instead of `std::pow`, the IR calls it instead of
a native, and the interpreter has no `__pow` of its own any more. It lives in the **support
package**, `src/haard/support/math.hd`, which `compilation.cpp` carries by `#embed` (so the
suites that build the compiler by hand need nothing more, and `-MMD` sees the file), and
which every compilation adds as the module `support.math`, under a root `support` with no
directory, seeing only itself, with no prelude, after everything the program reached, so no
module's index moved. The IR lowers only what is reached, and the C++ path writes the
package only when a float's `**` was written, its prototypes above the helpers and its
bodies below them, so no golden of `tests/emitter` changed. Its `__` names keep their bare
form, as the runtime's do.

The `hdc` of the bootstrap carries it too (2026-12-29), as a module that is its text, a
literal per line, written by a script from the same file and checked against it by the
suite: Haard has no `#embed`, and nothing is searched there either.

`__pow`, `sqrt` and `scalbn` are fdlibm's (`e_pow.c` 1.5, `e_sqrt.c` 1.3, `s_scalbn.c` 1.3,
from netlib), line by line, Sun's notices kept, with FreeBSD's and musl's two changes for
C99: `1 ** y` is 1 for a NaN `y`, and `(-1) ** +-inf` is 1. That is what the C++ path gave
before, through glibc. `sqrt` is ported rather than made an instruction: IEEE's square root
is correctly rounded, so any correct one gives the same bits, and an `fsqrt` can come later
as speed alone. A float's words come from two **intrinsics** declared in the package with a
`pass` body, `bits_of(x : f64) -> u64` and `f64_of_bits(bits : u64) -> f64`: the statement
checker lets the body be, the lowerer writes a `bitcast`, and the C++ path a `memcpy`
(`<cstring>` only then). The f32 pair waits for something to need it.

**`bitcast`** is a new instruction: a whole number and a float of one width, either way,
which the interpreter and the x86-64 writer move as they are, since a slot holds a float's
bits as a whole number's. The verifier's width of an `f32` is 32 now; it was 64, read only
by the widening checks, where no float goes.

Measured against glibc on the C++ path, 8 million random pairs: the special values agree
but for the last bit of 11 of 625 (glibc's is correctly rounded, fdlibm's nearly), `sqrt`
agrees on every bit of 2 million, and fdlibm's answer is not glibc's in the last bit for
8.5% of the pairs. The worst is 694 ulp, at `|y| > 2 ** 31` with `x` within `2 ** -20` of
one, the one branch that computes `log2(x)` by a short series: there `ivln2_h * t` has 54
significant bits and is rounded, an error `y` multiplies. fdlibm's own C (netlib's `e_pow.c`
with C99's two cases, compiled apart) gives the same bits as the port on 10 million pairs,
the worst point among them: the 694 ulp are fdlibm's, not the port's. One case, `tests/native/cases/floats_raise_to_a_power`,
asks exact answers three ways live (C99's cases, a square root, a negative base, zeros and
infinities of either sign, too large and too small, a subnormal answer, an `f32`), and gives
glibc's exit code too; `floats_raise_and_floor` in `tests/lowering` prints the package's IR.
`tests/native` writes every program now, and its count of what is not written lost its
`__pow`. Of 27 sabotages, 11 came back red at first, and none of the 16 in `math.hd` but
one: three paths that call one `pow` agree when it is wrong, and the case's exit code was
asked of none of them. So a case of `tests/native` may hold a file `expected` with how all
three have to end, and the case asks `0.5 ** 0.25`, where fdlibm's last bit is not glibc's
(the C++ path calling libm again ends 251, not 255); 13 went red. The three left wanted an
input only their branch sees, found by running `math.hd` with the branch taken out:
`3.6957580921872104 ** 2`, a bit below `x * x` the general way; `(-1) ** 2097153`, odd by
its low word; and `1.0e300 ** 4`, a finite answer with no overflow check. All 27 red. The suites that print every module (`compilation`, `type_table`,
`resolution_table`) leave the package out, and `tests/compilation` says only if it is not
last or does not build.

## How step 3 goes

`src/haard/backend/x86_64_writer.cpp`, by `hdc --emit-asm`, judged by `tests/native`. The order,
each with programs running:

1. **Built.** Whole numbers, locals, `if`, loops, calls.
2. **Built.** Memory: slots, fields, indexes, structs by value, `copy`, `size`, `ptrtoint`,
   `check_index`.
3. **Built.** Globals, text, `new` and `delete`: the first `println`. Finalisers run last
   built first, across modules too, which `globals_end_last_built_first` checks.
4. **Built.** Classes, vtables, enums, tuples, closures, function values.
5. **Built.** Floats and conversions.
6. **Built.** All of `tests/emitter` and `tests/programs`, `__pow` last (2026-12-18).

**Every value lives in eight bytes of the frame, zero extended from its width**, as the
interpreter holds it, and an instruction works in 64 bits and cuts the result to its width.
So the rules of each width are the interpreter's, and x86-64's partial registers never come
up. An instruction no program can reach yet is refused by name, not written and left unproven:
today `smulhi`, `umulhi`, `abort` (the lowerer makes none: a program stops
through a call), a block taking arguments, an `index` or a `check_index` narrower than
64 bits, which the IR allows and the lowerer never makes (it widens every index first), and
a `downcast` that moves the pointer (the lowerer casts down only between classes, and a
class is at offset 0 of the class deriving from it).

**What part 2 built.** A struct passes through a hidden pointer already in the IR, so by value
needs nothing of the writer. `copy` calls the runtime's `__copy`, a byte at a time and in the
direction an overlap needs, as `memmove`; `check_index` compares unsigned, so a negative index
is a very large one, and calls `__index_failed`, which writes the C++ path's message. 14 cases
in `tests/native/cases` and 5 in the runtime's. Of 30 sabotages, 27 came back red; two were
the widenings of a narrower index, which no program reaches, and became the refusals above;
the third, a copy of nothing upwards, has a case now.

**What part 3 built.** `addr` is a `lea` of the object's label. A datum goes to `.rodata`
when it is read only, to `.bss` when it starts zeroed and to `.data` otherwise, aligned as
its type asks, its bytes written as they are, and a relocation as a `.quad` of the label it
names. `new` and `delete` were calls to `__alloc` and `__free` already. Three cases in
`tests/native/cases`, and nine programs of `tests/emitter` run natively now. Ten
sabotages were run, six red. Three things no program can show on x86-64 were not tried: a
text in `.data` rather than `.rodata` (only writing to a literal shows it, which is
undefined on the C++ path), zeroed data in `.data`, and an alignment, which x86-64
forgives. Of the four green, the `abort` no program reaches was removed, as was a branch
for a zeroed datum with an address in it, which the lowerer never makes. **Two stay green until part 4**: a
relocation written as zero, or eight bytes read as four. Relocations are only in vtables
and descriptors, which only `vcall` reads; run them again there. (Part 4 did: both red.)

**What part 4 built.** `vcall` reads the vtable at the receiver's offset 0, the first
argument, and calls its slot; `call_indirect` calls the value. Both find the callee in
`r11` after every argument is in place, the stack's included. `upcast` adds the offsets of
the bases between the two classes, which is not 0 only past a class over a struct (record
0065), where the vtable pointer comes first. Enums, tuples and closures needed nothing
more. 137 programs run natively, and the 13 left are all floats. Two cases in
`tests/native/cases`. Of ten sabotages, two were a downcast that moves, whose code became
the refusal above; the upcast's three were run again on the new code, and all came back
red but one, an upcast subtracting instead of adding, until two objects side by side
showed it, since a wrong offset written and read the same way cancels out. The case found a bug of the IR path, not of the
back end: a class's pointer given where its struct base's is asked was not moved, but for
a method's receiver. Fixed the same day in the lowerer, case
`tests/emitter/cases/a_class_is_given_as_its_struct_base`.

**What part 5 built.** A float is its bits in the frame like any value, moved into `xmm0`
and `xmm1` to work and back into `rax` after (`movd` for an f32, `movq` for an f64), and
computed in its own width (`addss` or `addsd`). A comparison asks `ucomiss` or `ucomisd`,
and the parity flag says a NaN was in it: `==` needs it clear, `!=` takes it set, and `<`
and `<=` ask the other way round so that a NaN is false. `fneg` flips the sign bit. A
whole number becomes a float through `cvtsi2ss` or `cvtsi2sd`, widened first; an unsigned
one of 64 bits past the top bit is halved keeping the dropped bit, converted and doubled,
so it rounds as the other two paths do. A float becomes a whole number in doubles, an f32
widened first: below one less than the lowest or above one more than the highest, a NaN
too, it jumps to the C++ path's message and stops; an unsigned one of 64 bits past 2^63 has
2^63 taken off first and its bit put back. A float parameter, argument or result takes
`xmm0` to `xmm7` with its own count, apart from the whole numbers', and the rest goes on
the stack in order. Six cases in `tests/native/cases`; 154 programs ran natively, and
the one left is `__pow`, which waits for `pow` written in Haard. Of 31 sabotages, 27
came back red at first. Three greens got a case each (`f32s_compare_and_convert_in_their_own_width`:
an f32 compared or converted as a double; `a_float_too_small_stops`: no check below the
lowest) and went red. **The fourth cannot be red**: an f32 taken out of `xmm0` with `movq`
rather than `movd` leaves the upper half of a double in its slot's high bytes, but
nothing reads them: a store writes four bytes, and `to_xmm` reads four.

## What the bootstrap's steps 2 and 3 built

Nothing in the compiler, 2026-12-21. Once step 3 ran every program natively, `hasm` was
one more: `hdc --pkg haard.pkg --runtime toolchain/runtime --emit-asm hasm.hd` writes it as
56 thousand lines of text (1.6 MB), the `hasm` of the C++ path assembles that with the
runtime into a native `hasm`, and the native one assembles the same text into the same
bytes, so the third time is the second. The native one also passes `hasm`'s own suite,
every form and case judged by `as` and `ld`, so it is not only able to make itself.

`toolchain/hasm/tests/bootstrap.sh` runs the chain in `make check` (about 12 seconds, most
of it the suite). `tests/run.sh` judges `build/hasm` unless `HASM` names another. The
shell makes the native one executable, since Haard cannot yet.

Assembling the 1.6 MB, the native one takes 1.04 s and 3 MB, the C++ path's at `-O2` 0.15 s
and 6 MB: the back end has no register allocation, as decided, and the first goal is a
correct result.

**What it does not see.** Of six sabotages of `x86_64_writer.cpp`, three came back red
here (a signed comparison made unsigned, twice, and `<=` made `<` on unsigned numbers):
two made the native one fail on its own text, one made it pass its own text and fail the
suite, which is why the suite is part of the check. Three stayed green, `sar` written as
`shr`, `cqo` written as `xor edx, edx` and a byte widened with `movzx` for `movsx`:
`hasm` never shifts, divides or widens a negative number. All six are red in
`tests/native`, so this check sits beside that suite and does not replace it.
Script: `~/.local/share/haard-sabotage/hasm_bootstrap.py`.

## The order

1. **Built.** The assembler in Haard for x86-64, refusing what it does not know, with `as`
   as the oracle in its tests.
2. **Built.** The natives and `_start`, with a small program running with no C.
3. **Built** (`__pow` last, 2026-12-18). The back end in `hdc`, running `tests/emitter` natively as a
   third path beside C++ and the IR, which are its oracle.
4. **Built** (2026-12-21). The bootstrap's steps 2 and 3: `hasm` made by `hasm`.
   `hdc` in Haard is built the same way since 2026-12-29, and writes itself as C++; it
   does not write assembly yet.
5. ARM64, then the processor, through the same tool.
6. Debug information, then PIE as the default before a public version.
