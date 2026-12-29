#!/usr/bin/env bash
# Writes math_text.hd, which carries the support package inside hdc (record
# 0084): Haard has no '#embed', so the package's source is a literal per line.
#
#   support/write_math_text.sh [the package]
#
# The Makefile runs it when the package is newer, and tests/run.sh checks that
# what is in the repository is what it writes.
set -eu

package=${1:-$(dirname "$0")/../../src/haard/support/math.hd}

cat <<'HEAD'
# hdc.support.math_text -- the source of the support package, 'support.math'
# (record 0084), which hdc compiles with every program.
#
# Written by write_math_text.sh from src/haard/support/math.hd. Edit that one.

def math_text : String
    let text : String
    let lines = [
HEAD

sed 's/[\\"$]/\\&/g; s/^/        "/; s/$/"/; $!s/$/,/' "$package"

cat <<'TAIL'
    ]

    for one in lines:
        text.append(one)
        text.append('\n')

    return text
TAIL
