#!/bin/bash
# Test definitions, scheduling, and comparison live in Python.
script_dir="$(cd -- "$(dirname -- "$0")" && pwd)" || exit 1
exec "${PYTHON:-python3}" "$script_dir/runall.py"  "$@"
