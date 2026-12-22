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

if ! out=$(make -s 2>&1); then
    printf '%sFAIL%s  the bootstrap does not build\n' "$red" "$reset"
    printf '%s\n' "$out" | indented
    exit 1
fi

mkdir -p "$build"

passed=0
failed=0

# The cases of tests/compilation whose diagnostics come from a phase after the
# module loop, which is not written in Haard yet. Each is compared with its
# golden up to the diagnostics, and has to print none: the day the phase is
# written the case fails here, and its name comes off this list
later=" a_module_named_like_the_runtimes_is_not_it \
the_runtime_comes_after_the_program \
the_same_sources_checked_in_full "

golden_of() {
    if [ "$1" = compilation ] && [[ "$later" == *" $2 "* ]]; then
        sed '/^diagnostics:$/,$d' "expected/$2.txt"
    else
        cat "expected/$2.txt"
    fi
}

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

        if ! difference=$(diff -u <(golden_of "$name" "$case_name") \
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

total=$((passed + failed))

if [ $failed -gt 0 ]; then
    printf '%s%d of %d passed, %d failed%s\n' "$red" "$passed" "$total" \
        "$failed" "$reset"
    exit 1
fi

printf '%s%d of %d passed%s\n' "$green" "$passed" "$total" "$reset"
