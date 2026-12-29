#!/usr/bin/env bash
# The bootstrap, judged by the C++ compiler's own goldens.
#
#   tests/run.sh      build it and run every case of each suite it has a twin of
#
# There is nothing to update here and no expected/ of its own: the answer to
# every case is already written down, by the C++ phase each tool is the twin
# of. A case passes when the two outputs are the same byte for byte.
#
#   tests/scanner   build/dump_tokens      the token stream, diagnostics first
#   tests/parser    build/parse_and_print  the diagnostics, the source printed
#                                          back, the tree, and the round trip
#   tests/ast_query      build/query_declarations  what a file declares
#   tests/module_finder  build/find_modules        what an import resolves to
#   tests/compilation    build/build_modules       the module graph
#   tests/symbol_table   build/collect_symbols     the scopes and their names
#   tests/string_table   build/check_strings       the interned names; it has no
#                                                  goldens, so the two programs
#                                                  are run and compared
#   tests/sugar          build/show_sugar          the sugar taken apart
#   tests/type_table     build/show_types          the type of every declaration
#   tests/use_resolver, tests/statement_checker and tests/override_checker
#                        build/check_program       what the checks say
#   lower_sugar.cpp      build/lower_sugar         the same with no phase after
#                                                  it, over every source of the
#                                                  repository
#   collect_types.cpp    build/collect_types       what each declaration wrote
#                                                  as its type, over every
#                                                  program of the suites
#   type_expressions.cpp build/type_expressions    the same programs after
#                                                  every phase: the tree, each
#                                                  expression's type and what
#                                                  each name in it means
#   emit_programs.cpp    build/emit_programs       the same programs as C++,
#                                                  which tests/emitter builds
#                                                  and runs
#
# Each suite runs from its own directory and names a case 'cases/<name>.hd',
# or 'cases/<name>' where a case is a directory, because that is how its
# goldens were written: a diagnostic quotes the path it was given.
#
# Exits 0 if everything passed, 1 otherwise.
set -u

cd "$(dirname "$0")/.."

bootstrap=$(pwd)
build=${TMPDIR:-/tmp}/haard-bootstrap-tests

if [ -t 1 ] && [ -z "${NO_COLOR:-}" ]; then
    green=$'\033[32m'
    red=$'\033[31m'
    dim=$'\033[2m'
    reset=$'\033[0m'
else
    green=''
    red=''
    dim=''
    reset=''
fi

indented() {
    sed -n '1,20p' | sed "s/^/        ${dim}/;s/\$/${reset}/"
}

# the manifest and the roots table are two spellings of one build, so they
# must give the same programs before either is worth testing
if ! out=$(make -s table 2>&1); then
    printf '%sFAIL%s  haard.pkg and roots.tbl build different programs\n' \
        "$red" "$reset"
    printf '%s\n' "$out" | indented
    exit 1
fi

# the support package is carried as the text of a module, which is written by
# a script and kept in the repository
if ! difference=$(diff -u support/math_text.hd \
        <(support/write_math_text.sh)); then
    printf '%sFAIL%s  support/math_text.hd is not what write_math_text.sh writes\n' \
        "$red" "$reset"
    printf '%s\n' "$difference" | indented
    exit 1
fi

if ! out=$(make -s -j4 2>&1); then
    printf '%sFAIL%s  the bootstrap does not build\n' "$red" "$reset"
    printf '%s\n' "$out" | indented
    exit 1
fi

mkdir -p "$build"

passed=0
failed=0

# suite <name> <tool> <file, reprint or directory>
#
#   file        a case is a .hd, and the tool is given it
#   reprint     and a path to write the printed source to
#   directory   a case is a directory
suite() {
    local name=$1
    local tool=$bootstrap/build/$2
    local shape=$3
    local oracle=$bootstrap/../tests/$name
    local cases=("$oracle"/cases/*.hd)

    if [ "$shape" = directory ]; then
        cases=("$oracle"/cases/*/)
    fi

    local total=${#cases[@]}
    local done=0

    echo
    echo "$name, against tests/$name/expected"

    cd "$oracle" || exit 1

    for case in "${cases[@]}"; do
        local case_name
        local got
        local status
        local difference

        case_name=$(basename "$case" .hd)
        done=$((done + 1))

        if [ "$shape" = directory ]; then
            got=$(timeout 5 "$tool" "cases/$case_name" 2>&1)
        elif [ "$shape" = reprint ]; then
            got=$(timeout 5 "$tool" "cases/$case_name.hd" \
                  "$build/$case_name.reprint.hd" 2>&1)
        else
            got=$(timeout 5 "$tool" "cases/$case_name.hd" 2>&1)
        fi

        status=$?

        if [ $status -eq 124 ]; then
            printf '[%3d/%d] %sFAIL%s  %s (timed out after 5s)\n' \
                "$done" "$total" "$red" "$reset" "$case_name"
            failed=$((failed + 1))
            continue
        fi

        if ! difference=$(diff -u "expected/$case_name.txt" \
                <(printf '%s\n' "$got")); then
            printf '[%3d/%d] %sFAIL%s  %s\n' "$done" "$total" "$red" "$reset" \
                "$case_name"
            printf '%s\n' "$difference" | indented
            failed=$((failed + 1))
            continue
        fi

        printf '[%3d/%d] %sPASS%s  %s\n' "$done" "$total" "$green" "$reset" \
            "$case_name"
        passed=$((passed + 1))
    done

    cd "$bootstrap" || exit 1
}

suite scanner dump_tokens file
suite parser parse_and_print reprint
suite ast_query query_declarations file
suite module_finder find_modules directory
suite compilation build_modules directory
suite symbol_table collect_symbols file
suite sugar show_sugar directory
suite type_table show_types directory
suite use_resolver check_program directory
suite statement_checker check_program directory
suite override_checker check_program directory

echo
echo "string_table, against what tests/string_table prints"

oracle=$bootstrap/..

if ! out=$(g++ -std=c++20 -I"$oracle/src" -o "$build/test_string_table" \
        "$oracle/tests/string_table/test_string_table.cpp" \
        "$oracle/src/haard/string_table/string_table.cpp" 2>&1 \
        && "$build/test_string_table"); then
    printf '%sFAIL%s  the C++ one does not build or does not pass\n' "$red" "$reset"
    printf '%s\n' "$out" | indented
    failed=$((failed + 1))
elif ! difference=$(diff -u <(printf '%s\n' "$out") \
                         <(timeout 5 "$bootstrap/build/check_strings" 2>&1)); then
    printf '%sFAIL%s  the two print different checks\n' "$red" "$reset"
    printf '%s\n' "$difference" | indented
    failed=$((failed + 1))
else
    printf '[  1/1] %sPASS%s  every check\n' "$green" "$reset"
    passed=$((passed + 1))
fi

echo
echo "lower_sugar, against the C++ pass on every source of the repository"

sources=()

for one in token/token token_stream/token_stream ast/ast ast/ast_builder \
        ast/ast_node ast_query/ast_query source_file/source_file log/log \
        scanner/scanner parser/parser module/module type_table/type_table \
        resolution_table/resolution_table string_table/string_table \
        symbol_table/symbol_table pretty_printer/pretty_printer \
        sugar/sugar_lowerer; do
    sources+=("$oracle/src/haard/$one.cpp")
done

. "$oracle/tests/objects.sh"

mapfile -t everything < <(find "$oracle/src/haard" -name '*.cpp')

if ! haard_objects "$oracle" "${sources[@]}" \
        || ! g++ -std=c++20 -I"$oracle/src" -o "$build/lower_sugar" \
            tests/lower_sugar.cpp "${HAARD_OBJECTS[@]}"; then
    printf '%sFAIL%s  the C++ one does not build\n' "$red" "$reset"
    failed=$((failed + 1))
else
    (cd "$oracle" && find bootstrap examples std tests toolchain \
        -name '*.hd' | sort) > "$build/sources"

    (cd "$oracle" && xargs "$build/lower_sugar" < "$build/sources") \
        > "$build/lower_sugar.cpp.txt" 2>&1
    want=$?
    (cd "$oracle" && timeout 60 xargs "$bootstrap/build/lower_sugar" \
        < "$build/sources") > "$build/lower_sugar.hd.txt" 2>&1
    got=$?

    if [ $want -ne 0 ] || [ $got -ne 0 ] || ! difference=$(diff -u \
            "$build/lower_sugar.cpp.txt" "$build/lower_sugar.hd.txt"); then
        printf '%sFAIL%s  the two differ (exits %d and %d)\n' "$red" "$reset" \
            "$want" "$got"
        printf '%s\n' "${difference:-}" | indented
        failed=$((failed + 1))
    else
        printf '[  1/1] %sPASS%s  %d sources\n' "$green" "$reset" \
            "$(wc -l < "$build/sources")"
        passed=$((passed + 1))
    fi
fi

echo
echo "collect_types, against the C++ phase on every program of the suites"

# a case is a table, or none, and the file its 'entry' names; the bootstrap's
# own tools are the largest programs there are, and read their manifest
(cd "$oracle" && {
    find tests -name entry | sort | while read -r entry; do
        case=$(dirname "$entry")
        table=$case/table.tbl

        [ -f "$table" ] || table=-
        echo "$table $case/$(cat "$entry")"
    done

    for tool in bootstrap/tools/*.hd; do
        echo "bootstrap/haard.pkg $tool"
    done
}) > "$build/programs"

# programs <tool> <a source of the compiler the C++ one stands in for>...
programs() {
    local tool=$1
    local objects=()
    local want
    local got
    local one

    shift

    for one in "${everything[@]}"; do
        [[ " $* " == *" $(basename "$one") "* ]] || objects+=("$one")
    done

    if ! haard_objects "$oracle" "${objects[@]}" \
            || ! g++ -std=c++20 -I"$oracle/src" -o "$build/$tool" \
                "tests/$tool.cpp" "${HAARD_OBJECTS[@]}"; then
        printf '%sFAIL%s  the C++ one does not build\n' "$red" "$reset"
        failed=$((failed + 1))
        return
    fi

    (cd "$oracle" && xargs "$build/$tool" < "$build/programs") \
        > "$build/$tool.cpp.txt" 2>&1
    want=$?
    (cd "$oracle" && timeout 60 xargs "$bootstrap/build/$tool" \
        < "$build/programs") > "$build/$tool.hd.txt" 2>&1
    got=$?

    # cmp first: what they print is large, and a diff of it is only wanted
    # when there is one
    if [ $want -ne 0 ] || [ $got -ne 0 ] || ! cmp -s \
            "$build/$tool.cpp.txt" "$build/$tool.hd.txt"; then
        printf '%sFAIL%s  the two differ (exits %d and %d)\n' "$red" "$reset" \
            "$want" "$got"
        diff -u "$build/$tool.cpp.txt" "$build/$tool.hd.txt" \
            | head -40 | indented
        failed=$((failed + 1))
        return
    fi

    printf '[  1/1] %sPASS%s  %d programs\n' "$green" "$reset" \
        "$(wc -l < "$build/programs")"
    passed=$((passed + 1))
}

programs collect_types

echo
echo "type_expressions, against the C++ phase on every program of the suites"

programs type_expressions

echo
echo "emit_programs, against the C++ emitter on every program of the suites"

programs emit_programs

echo

total=$((passed + failed))

if [ $failed -gt 0 ]; then
    printf '%s%d of %d passed, %d failed%s\n' "$red" "$passed" "$total" \
        "$failed" "$reset"
    exit 1
fi

printf '%s%d of %d passed%s\n' "$green" "$passed" "$total" "$reset"
