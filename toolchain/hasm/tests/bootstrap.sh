#!/usr/bin/env bash
# The bootstrap's steps 2 and 3 (record 0084): hasm made by hasm.
#
#   tests/bootstrap.sh
#
#   stage 0   build/hasm, through hdc's C++ and g++, as 'make' builds it
#   stage 1   hdc --emit-asm writes hasm as text, and stage 0 assembles it with the
#             runtime: a native hasm, with no C
#   stage 2   stage 1 assembles the same text: its bytes have to be stage 1's, byte
#             for byte, since the two assemblers are one program
#
# Then stage 1 is judged by tests/run.sh, the suite stage 0 is judged by, so a native
# hasm that assembles itself but nothing else is not taken for a working one.
#
# Exits 0 if everything passed, 1 otherwise.
set -u

cd "$(dirname "$0")/.."

root=../..
hdc=$root/build/hdc
runtime=$root/toolchain/runtime
scratch=${TMPDIR:-/tmp}/haard-hasm-bootstrap

rm -rf "$scratch"
mkdir -p "$scratch"

ulimit -c 0

passed=0
failed=0

fail() {
    printf 'FAIL  %s\n' "$1"
    [ $# -ge 2 ] && printf '%s\n' "$2" | sed -n '1,20p' | sed 's/^/        /'
    failed=$((failed + 1))
}

finish() {
    printf 'hasm bootstrap: %d passed, %d failed\n' "$passed" "$failed"
    [ "$failed" -eq 0 ]
    exit
}

if ! out=$(make -s 2>&1); then
    fail 'stage 0: hasm does not build' "$out"
    finish
fi

if ! out=$("$hdc" --pkg haard.pkg --runtime "$runtime" --emit-asm hasm.hd 2>&1 > "$scratch/hasm.s"); then
    fail 'hdc does not write hasm as text' "$out"
    finish
fi

passed=$((passed + 1))

# hasm cannot make a file executable yet, so the shell does
if ! out=$(build/hasm "$runtime/x86_64_linux.s" "$scratch/hasm.s" -o "$scratch/stage1" 2>&1); then
    fail 'stage 1: stage 0 does not assemble hasm' "$out"
    finish
fi

chmod +x "$scratch/stage1"
passed=$((passed + 1))

if ! out=$("$scratch/stage1" "$runtime/x86_64_linux.s" "$scratch/hasm.s" -o "$scratch/stage2" 2>&1); then
    fail 'stage 2: the native hasm does not assemble itself' "$out"
    finish
fi

if cmp -s "$scratch/stage1" "$scratch/stage2"; then
    passed=$((passed + 1))
else
    fail 'stage 2: the native hasm assembles itself into other bytes' \
        "$(cmp "$scratch/stage1" "$scratch/stage2" 2>&1)"
fi

if out=$(HASM="$scratch/stage1" tests/run.sh 2>&1); then
    passed=$((passed + 1))
else
    fail "the native hasm fails hasm's own suite" "$(printf '%s\n' "$out" | grep -v '^PASS')"
fi

finish
