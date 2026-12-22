# 0085 — The file system

Status: **decided**, 2026-12-18, Hadley, four questions, each the recommendation, and
**built** the same day. It is PENDING 6.1: the last of the five things measured on
2026-09-08 that the `hdc` written in Haard (`bootstrap/`) needed and Haard did not have
(`notes/bootstrapping-haard-in-haard.md`).

| | |
|---|---|
| **Five natives in three groups**, in `std.low_io` with record 0030's: `__fs_stat(path, size)`, what is at a path (0 nothing, 1 a file, 2 a directory, 3 something else) and a file's size; `__fs_open_directory`, `__fs_next_entry` and `__fs_close_directory`, a directory's names; and `__fs_current_directory`. Everything else is Haard above them | **decided**, Hadley, 2026-12-18 |
| **A canonical path is lexical**: absolute from the current directory, with `.` and `..` taken out of the text. A symbolic link is not resolved, so two paths to one file through a link are two modules. Resolving one can come later without changing a name | **decided**, Hadley, 2026-12-18 |
| **A path is a String**, and `std.path` takes one apart and puts one together, as Go's `path/filepath` does; there is no `Path` class | **decided**, Hadley, 2026-12-18 |
| **The C++ path writes the natives with POSIX** (`stat`, `opendir`/`readdir`, `getcwd`): the questions the native runtime asks the kernel, so the three paths answer alike. It works only on a POSIX system | **decided**, Hadley, 2026-12-18 |

## Why so little

`hdc` in C++ uses `std::filesystem` about 80 times, and nearly all of it is text: joining
two paths, a parent, a file name, an extension, a path relative to a root. What only the
system can answer is four things: what is at a path, how large a file is, what a directory
holds and where the program runs. Record 0010 keeps the compiler from searching for
anything, which is why the small end of a file system is enough.

## What it built

**`std.low_io`** has the five natives. `__fs_next_entry` gives names in no order and never
`.` or `..`; its text belongs to the handle and is good until the next call.
`__fs_current_directory` writes into a buffer it is given and says whether the path fit.

**`std.file`**, next to `open_read`, asks the disk: `exists`, `is_file`, `is_directory`,
`file_size` (0 for what is not a file), `list_directory` and `current_directory`.
`list_directory` gives the names sorted by their bytes (String's `<`), so a program sees one
list whatever the file system's order, and none for what is not a directory.

**`std.path`** works on text: `is_absolute`, `join`, `parent`, `file_name`, `extension`,
`without_extension`, `normalize`, `relative_to`, and `canonical`, which is `normalize`
after `join` from the current directory. Slashes at the end are not a name, and an
absolute path cannot climb above its root.

**On the C++ path** the emitter writes the natives' bodies with POSIX, and includes
`<sys/stat.h>`, `<dirent.h>` and `<unistd.h>` only when a program reached one of them.

**In the IR's interpreter** a run already had files of its own, starting empty. It now runs
in `/`, its only directory: a file is known by its path made absolute from there, so `a`,
`./a` and `/a` are one file, and a file can be written only in `/`, since nothing can make
a directory. `/` lists the files written so far.

**On the native path** `toolchain/runtime/file_system.hd` asks Linux: `stat` (4), reading
the mode at 24 and the size at 48 of its 144 bytes; `open` (2) with `O_DIRECTORY`, then
`getdents64` (217) into a 4 KB buffer, read again when it is used up; and `getcwd` (79).

Two cases in `tests/native` run three ways live, each against a file `expected`, and use
the `std/` at the repository's root, not a copy. `paths_as_text` asks `std.path` 46
answers. `files_and_directories` runs in the empty directory the suite gives every program.
It asks what is at a path, sizes, a listing before and after writing three files, and a
path made canonical and relative to where it runs (never printed, since it differs between
paths). It also writes 150 files with long names, more than one `getdents64` holds, and
checks they come back in order.

Of 41 sabotages, in `std.path`, `std.file`, the emitter, the interpreter and the runtime,
40 come back red. The one that does not opens a directory without `O_DIRECTORY`: a file
then opens, but its first `getdents64` fails with `ENOTDIR` and the listing is empty all the
same, which no program can tell apart. The flag stays, since it fails at the open and
allocates nothing.
