#!/bin/sh
set -e
cd "$(dirname "$0")"
git ls-files -z '*.c' '*.h' '*.b' | xargs -0 clang-format -style=file -i
