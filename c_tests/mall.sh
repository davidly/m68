#!/bin/bash
# Builds the test apps and the 68000-hosted m68 in parallel.
# Usage: mall.sh [optlevel] [gccver]; BUILD_JOBS limits concurrency.
# Omit optlevel to build all five C/C++ variants.
script_dir="$(cd -- "$(dirname -- "$0")" && pwd)" || exit 1
exec "${PYTHON:-python3}" "$script_dir/build-tests.py" "$@"
