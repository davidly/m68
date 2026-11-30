#!/bin/sh
set -eu
cd "$(dirname "$0")"

# macOS has no static system libraries; Linux keeps the standalone build.
set --
if [ "$(uname -s)" != Darwin ]; then
    set -- -static
fi
"${CXX:-g++}" -DM68 -O3 -fno-builtin -I.. -I. elfto68k.cxx -o elfto68k "$@"
