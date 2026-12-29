# hdc, in Haard

The Haard compiler written in Haard. **It compiles itself**, since 2026-12-29: the
driver, the whole front end and the emitter of C++ are here. A program is
read from its table or its manifests, every module it reaches is found, scanned,
parsed, its sugar taken apart and its names collected, and every declaration and
every expression has its type, and every name the declaration it means, with its
loops and its switches taken apart, and what is wrong with it is said. Then it is
written as one C++ file, the same byte for byte as `hdc` writes, this compiler's
own programs included. It is judged by the C++ compiler's own suites and by the C++
compiler itself, 676 checks. Built with no C at all, through `--emit-asm`, `hasm` and the runtime,
it writes itself too. What it lacks to be all of `hdc` is the IR, its lowering and the
x86-64 writer: `--emit-ir` and `--emit-asm` are read and refused.

It is laid out as a real Haard project and built the way one is: a manifest
written by hand, `hdc` writing the whole program as one C++ file, and a C++
compiler turning that into a binary. Nothing here is special to the compiler
repository except where `std` and `hdc` are found.

```
make            build the tools of tools/ into build/
make test       build them and run them against the C++ compiler's goldens
make cpp        stop after the C++, to look at it
make table      build with roots.tbl as well, and check both give the same programs
make clean
```

`make HDC=/path/to/hdc` when the compiler is not at `../build/hdc`.

## The layout

Each module is the twin of a directory of `src/haard/`, and inside each one the
functions are in the C++ one's order, so that a difference between the two
dumps points at one function here and its namesake there.

| file | module | the C++ it is the twin of |
|---|---|---|
| `token/token.hd` | `hdc.token.token` | `src/haard/token/` |
| `source/source_file.hd` | `hdc.source.source_file` | `src/haard/source_file/` |
| `log/logger.hd` | `hdc.log.logger` | `src/haard/log/` |
| `module/module.hd` | `hdc.module.module` | `src/haard/module/`, only what the phases so far need |
| `scanner/scanner.hd` | `hdc.scanner.scanner` | `src/haard/scanner/` |
| `ast/ast_node.hd` | `hdc.ast.ast_node` | `src/haard/ast/ast_node.h` |
| `ast/ast.hd` | `hdc.ast.ast` | `src/haard/ast/ast.h` |
| `ast/ast_builder.hd` | `hdc.ast.ast_builder` | `src/haard/ast/ast_builder.cpp` |
| `parser/parser.hd` | `hdc.parser.parser` | `src/haard/parser/` |
| `pretty_printer/pretty_printer.hd` | `hdc.pretty_printer.pretty_printer` | `src/haard/pretty_printer/` |
| `ast_query/ast_query.hd` | `hdc.ast_query.ast_query` | `src/haard/ast_query/`, the questions asked so far |
| `module_finder/module_finder.hd` | `hdc.module_finder.module_finder` | `src/haard/module_finder/` |
| `manifest/manifest.hd` | `hdc.manifest.manifest` | `src/haard/manifest/manifest.cpp` |
| `manifest/package_loader.hd` | `hdc.manifest.package_loader` | `src/haard/manifest/package_loader.cpp` |
| `compilation/compilation.hd` | `hdc.compilation.compilation` | `src/haard/compilation/` |
| `support/math_text.hd` | `hdc.support.math_text` | the `#embed` of `src/haard/support/math.hd`; written by `support/write_math_text.sh` |
| `sugar/sugar_lowerer.hd` | `hdc.sugar.sugar_lowerer` | `src/haard/sugar/sugar_lowerer.cpp` |
| `sugar/typed_lowerer.hd` | `hdc.sugar.typed_lowerer` | what the two below and the `StatementChecker` have in common; each has its own copy there |
| `sugar/for_each_lowerer.hd` | `hdc.sugar.for_each_lowerer` | `src/haard/sugar/for_each_lowerer.cpp` |
| `sugar/switch_lowerer.hd` | `hdc.sugar.switch_lowerer` | `src/haard/sugar/switch_lowerer.cpp` |
| `string_table/string_table.hd` | `hdc.string_table.string_table` | `src/haard/string_table/` |
| `symbol_table/symbol_table.hd` | `hdc.symbol_table.symbol_table` | `src/haard/symbol_table/symbol_table.cpp` |
| `symbol_table/symbol_collector.hd` | `hdc.symbol_table.symbol_collector` | `src/haard/symbol_table/symbol_collector.cpp` |
| `symbol_table/implicit_collector.hd` | `hdc.symbol_table.implicit_collector` | `src/haard/symbol_table/implicit_collector.cpp` |
| `name_resolver/name_resolver.hd` | `hdc.name_resolver.name_resolver` | `src/haard/name_resolver/name_resolver.cpp` |
| `name_resolver/overload_resolver.hd` | `hdc.name_resolver.overload_resolver` | `src/haard/name_resolver/overload_resolver.cpp` |
| `name_resolver/use_resolver.hd` | `hdc.name_resolver.use_resolver` | `src/haard/name_resolver/use_resolver.cpp` |
| `statement_checker/statement_checker.hd` | `hdc.statement_checker.statement_checker` | `src/haard/statement_checker/` |
| `override_checker/override_checker.hd` | `hdc.override_checker.override_checker` | `src/haard/override_checker/` |
| `emitter/emitter.hd` | `hdc.emitter.emitter` | `src/haard/emitter/` |
| `emitter/cpp_text.hd` | `hdc.emitter.cpp_text` | the tables of `src/haard/emitter/emitter.cpp`, and the text of the helpers a program is given |
| `driver/driver.hd` | `hdc.driver.driver` | `src/haard/driver/`, but for the IR and the native path |
| `resolution_table/resolution_table.hd` | `hdc.resolution_table.resolution_table` | `src/haard/resolution_table/` |
| `type_table/type_table.hd` | `hdc.type_table.type_table` | `src/haard/type_table/type_table.cpp` |
| `type_table/type_builder.hd` | `hdc.type_table.type_builder` | `src/haard/type_table/type_builder.cpp` |
| `type_table/instantiator.hd` | `hdc.type_table.instantiator` | `src/haard/type_table/instantiator.cpp` |
| `type_table/coercion.hd` | `hdc.type_table.coercion` | `src/haard/type_table/coercion.cpp` |
| `type_table/type_collector.hd` | `hdc.type_table.type_collector` | `src/haard/type_table/type_collector.cpp` |
| `type_table/claims.hd` | `hdc.type_table.claims` | the `std::set`s of a module and a node its passes keep |
| `type_table/expression_typer.hd` | `hdc.type_table.expression_typer` | `src/haard/type_table/expression_typer.cpp` |
| `type_table/type_namer.hd` | `hdc.type_table.type_namer` | `ExpressionTyper::name_in`, in `src/haard/type_table/` |
| `tools/dump_tokens.hd` | `hdc.tools.dump_tokens` | `tests/scanner/dump_tokens.cpp` |
| `tools/parse_and_print.hd` | `hdc.tools.parse_and_print` | `tests/parser/parse_and_print.cpp` |
| `tools/query_declarations.hd` | `hdc.tools.query_declarations` | `tests/ast_query/query.cpp` |
| `tools/find_modules.hd` | `hdc.tools.find_modules` | `tests/module_finder/find.cpp` |
| `tools/build_modules.hd` | `hdc.tools.build_modules` | `tests/compilation/build.cpp` |
| `tools/collect_symbols.hd` | `hdc.tools.collect_symbols` | `tests/symbol_table/collect.cpp` |
| `tools/check_strings.hd` | `hdc.tools.check_strings` | `tests/string_table/test_string_table.cpp` |

| `tools/check_program.hd` | `hdc.tools.check_program` | the `check.cpp` of the three suites of the checks |
| `tools/show_sugar.hd` | `hdc.tools.show_sugar` | `tests/sugar/show.cpp` |
| `tools/lower_sugar.hd` | `hdc.tools.lower_sugar` | `tests/lower_sugar.cpp`, here |
| `tools/collect_types.hd` | `hdc.tools.collect_types` | `tests/collect_types.cpp`, here |
| `tools/type_expressions.hd` | `hdc.tools.type_expressions` | `tests/type_expressions.cpp`, here |
| `tools/emit_programs.hd` | `hdc.tools.emit_programs` | `tests/emit_programs.cpp`, here |
| `tools/hdc.hd` | `hdc.tools.hdc` | `src/main.cpp` |
| `tools/text.hd` | `hdc.tools.text` | none: what two of the tools share |

A tool is a program of its own: a file in `tools/` with a `main`. The
`Makefile` builds each one from the same modules.

`haard.pkg` is the only file written by hand to build it: `hdc` reads it, and
the one it reaches in `../std`, and builds the roots table itself (record
0044). `roots.tbl` is that same table written out, for a build that passes
`--roots`. `make table` writes the program both ways and fails if they differ,
and `make test` runs it first, so the table cannot go stale in silence.

The **support package** (record 0084) is inside `hdc`: the C++ one carries its
source by `#embed`, and this one as the text of a module, a literal per line.
`support/write_math_text.sh` writes that module from `src/haard/support/math.hd`,
`make` runs it when the package is newer, and `make test` fails if the one in the
repository is not what it writes.

Some files were **generated once** from their C++ twin and are edited by
hand since: the two enums (`TokenKind` from `token.h`, `AstNodeKind` from
`ast_node.h`) with the names the dumps print, the builder's makers, the
printer's one-line printers and its dispatch. What was generated is a table;
every function with a decision in it was translated by hand.

## The oracle is the C++ compiler's own suites

`tests/run.sh` has no `expected/` of its own. Each tool is run over every case
of the suite its twin is judged by, from that suite's directory, and compared
with the goldens that suite already holds:

| suite | tool | what a golden holds |
|---|---|---|
| `tests/scanner` (47) | `dump_tokens` | the diagnostics, then one line per token |
| `tests/parser` (411) | `parse_and_print` | the diagnostics, the source printed back, the tree, and the round trip |
| `tests/ast_query` (11) | `query_declarations` | what a file imports and declares |
| `tests/module_finder` (22) | `find_modules` | what each import resolves to |
| `tests/compilation` (19) | `build_modules` | the modules, in order, and what each depends on |
| `tests/symbol_table` (14) | `collect_symbols` | the scopes, the names in each, the candidates of each name |
| `tests/sugar` (20) | `show_sugar` | the entry module written back with its sugar taken apart |
| `tests/type_table` (70) | `show_types` | the type of every declaration, and what was said |
| `tests/use_resolver` (11), `tests/statement_checker` (27), `tests/override_checker` (16) | `check_program` | what was said about the program |
| `tests/string_table` (1) | `check_strings` | no golden: the two programs make the same checks and must print the same |

Four comparisons have no golden here. Each runs a tool and its C++ twin in
`tests/`:

- `lower_sugar` stops at the end of the sugar, on every `.hd` of the
  repository: the tree written back, each node with where its token points, and
  what the pass marks for the phases after it.
- `collect_types` stops at what a declaration **wrote**, on every program of
  the suites and on the bootstrap's own tools: each name with its type and its
  base, the clones, what a few names reach from each scope, and record 0018's
  list between the types of each module.
- `type_expressions` prints what every phase left, on the same programs: the
  whole tree with what the lowerers and the checks wrote in it, the type of
  every binding and of every expression, the declaration
  each name and each call means, what is a place and what is held in a
  temporary, and every diagnostic of it.
- `emit_programs` writes the same programs as C++. What `tests/emitter` builds and
  runs is that text, so the two being the same is all there is to ask.

`hdc` here and `hdc` in C++ are then given the same 35 command lines, and must print
the same, complain in the same words and exit alike; the status each one has to give is
written in `run.sh`. Compiling `tools/hdc.hd` is one of them, so the C++ this compiler
writes for itself is the C++ it was built from. Last, `hdc` and `emit_programs` are built
**natively** (record 0084), and write the same again.

So the answer to every case was written down before a line of this was, by
the C++ phase this one has to agree with. The round trip is the parser
suite's own: the printed source is written to a file, scanned and parsed
again, and the two trees have to be the same one -- which is the bootstrap
writing a file and reading it back through its own scanner.

It is part of `make check`, which makes it a regression test of the
**compiler** as much as of the bootstrap: it is the largest Haard program in
the repository, and a change to `hdc` that breaks a real program shows up
here. Every case also runs clean under AddressSanitizer and UBSan; that is
checked by hand, not by the suite.

## What writing it found

The scanner found four things -- three bugs in `hdc` fixed in the same
change, and one question about the language that became record 0062:

- **A class holding a `String` was copied shallow when assigned.** A `Log`
  with a `String` message, stored in an `Array<Log>`, was a double free the
  first time the Array grew. The emitter writes `m_assign` for a class that
  owns something (record 0031) and never C++'s `operator=` (record 0034), so
  a class that owns nothing itself but holds a field that does was assigned by
  C++'s implicit `=`, which copies the field's pointer. It now gets an
  `m_assign` of its own, field by field. Pinned by
  `tests/programs/cases/a_value_holding_a_string_is_copied_whole`.
- **An assignment through a reference was shallow too.** `logs[j] = logs[j -
  1]` asked whether a `Log&` owns something, and a reference owns nothing. The
  emitter reads through the reference now (record 0035). Same case.
- **`hdc --pkg haard.pkg` did not work**; `--pkg ./haard.pkg` did. The
  manifest's directory was the empty path, and a root at the empty path covers
  no file. The `Makefile` here writes the bare name, which is what keeps it
  fixed.
- **`let x = xs[i]` bound a reference**, not a copy: `operator[]` gives back a
  `T&`, and `let` took the type it was given. `let i = line_starts[low]`
  followed by `i += 1` walked the table itself forward. **Decided by Hadley
  the same day** as record 0062: a binding with nothing written is a copy, as
  C++'s `auto` is, and `let x : T& = ...` is how a reference is asked for.
  The code here writes it the plain way again.

The parser found one more bug, and two things worth knowing:

- **An enum taken by a method of a class written before it did not
  compile.** The emitter declared every class ahead of the types, and no
  enum: the order it writes the types in follows fields and bases, not
  parameters. The AstBuilder, written before `AstNodeKind`'s module was
  reached, took a kind in almost every maker. Every enum is declared with the
  classes now. Pinned by
  `tests/emitter/cases/an_enum_is_declared_before_a_class_takes_it`.
- **`"${"` cannot be written as a plain string.** It is read as a template
  string, and an unterminated one. `"\${"` prints `${`, but by accident: `\$`
  is no escape Haard has decided, and C++ is what turns it into a `$`, with a
  warning. The code here writes the two characters apart instead. An open
  question, not changed.
- **`Array` has no `pop`.** The parser's indentation stack keeps a depth of
  its own over an Array that only grows.

The module loop found one more:

- **`for x in f()` walked a value that had already ended.** The cursor points
  at what it walks, and what a call gives back by value died with the
  statement that made the cursor. `for node in query.get_imports()` read
  memory already given back, with nothing said. Record 0040, amended. Pinned
  by `tests/programs/cases/a_for_keeps_what_it_walks`.

The string table found another:

- **A `u32` beside a large decimal did not wrap.** C++ reads `2246822519` as a
  `long`, so `mixed * 2246822519` in `std.hash` was 64 bits wide, and the
  sanitizer said it overflowed. `x + 3000000000` gave a wrong answer in plain
  sight. Record 0083, amended. Pinned by
  `tests/native/cases/a_literal_past_i32_is_its_type`.

The types found seven, all in `hdc` and all fixed:

- **A clone made in the middle of an expression** left the typer, and the
  lowerer of `for x in`, in the clone's module; it had no base yet; and a type
  held while it was made dangled. Record 0039, amended.
- **Only the first `switch` of a module referred to its subject**, where it is
  written as a chain of `if`s; the others held a copy. Record 0043, amended.
- **`[x]` of a loop's `x` was an array of references.** Record 0037, amended.
- **The largest `usize` was refused as an argument**, by a table read past its
  end. Record 0018, amended.
- **`i32[0x10]` had ten elements** and `t[0xf]` was `t[0]`: both were read off
  their decimal digits. Record 0067, amended.

The two passes that take a `for x in` and a `switch` apart found seven more, by
reading them before writing them again. All fixed:

- **The body of a generic was inferred with its `T` unbound**: `let k =
  x.get()` was refused in the generic, about no program, and so was
  `switch x.get()`. Record 0039, amended.
- **A name declared by an assignment** had no type in a `let` below it, and was
  not declared in a clone made while inferring. Record 0027, amended.
- **A `default` alone, or before a `case`**, did not compile in a `switch` over
  a class or a String; two of them, and a last `case` with no block, were not
  reported. Record 0043, amended.
- **A `switch` over a `symbol`** was refused. The same record.
- **A `switch` in a clone made by the checks** was never taken apart. Record
  0039, amended.
- **One mistake in what a `switch` walks was said up to four times.** Record
  0003, amended.

The checks found one more:

- **Two classes that derive from each other hung the compiler**, once a return
  or an argument asked whether one is above the other. Every other walk up the
  bases stopped at a class it had seen, and two did not. Record 0020, amended;
  pinned by `tests/override_checker/cases/the_bases_go_round`.

The emitter found two:

- **A `struct` that holds itself crashed `hdc --emit-cpp`**, after saying so: the
  walks over what a type is made of went round for ever. Two classes that derive
  from each other did the same. It stops at the refusal now, which names the type
  and not the word `struct`. Pinned by `a_struct_that_holds_itself`,
  `what_holds_itself_has_no_size` and `classes_that_derive_from_each_other` of
  `tests/emitter`.
- **An enum's tag written as `0x20` or `1_0` was read as 0 or 1** where the
  compiler writes the number itself: how wide the tag is, and a tagged union's.
  Record 0043, amended; pinned by `tests/emitter/cases/a_tag_is_written_in_any_base`.

The driver found two:

- **`[x]`, with `x` a reference, held the address on the native path** and not what
  it names: a wrong number, with nothing said. The native `hdc` stopped at once on it.
  Record 0037, amended; pinned by `tests/emitter/cases/a_bracket_literal_holds_copies`.
- **`hdc` exited 0 when the manifest did not open**, and when `--pkg` and `--roots`
  were both given, so a `Makefile` went on. It exits 2. Pinned by the command lines of
  `tests/run.sh`.

## What is next

The IR, its lowering and the x86-64 writer, `src/haard/ir/`, `lowering/` and
`backend/`: then it compiles itself with no C++ compiler and no `hdc` in C++.

`tests/scanner/check_invariants.cpp` has no twin yet. It checks properties of
any input rather than a written answer, and the goldens already cover every
case it runs on.
