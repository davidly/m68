#!/bin/bash
set -e
cd "$(dirname "$0")"

if [ "$1" == "" ]; then
    echo "Usage: mt.sh <sourcefile> [optlevel] [gccver]"
    echo "  optlevel: 0, 1, 2 (default), 3, fast"
    echo "  gccver: GCC version (preferred installed); GCCPATH overrides its installation prefix"
    exit 1
fi

if [ "$2" == "" ]; then
    optflags="2"
else
    optflags="$2"
fi

if [ "$3" == "" ]; then
    gccver="${M68_GCC_VERSION:-}"
else
    gccver=$3
fi

. ./toolchain.sh

inc1=$gccinclude
inc2=$gccpath/m68k-elf/include
inc3=..
incpaths=(-I. -I./bits "-I$inc1" "-I$inc2" "-I$inc3")

ldflags="-Wl,--section-start=.init=0xa000 -Wl,--gc-sections"
# building with -O2 yields 33% faster test runtimes (because compiling is faster) and smaller binaries for CP/M 68k machines
gccflags="-mcpu=68000 -x c++ -DCPM68K -fexceptions -fno-use-cxa-atexit -O$optflags -ffunction-sections -fdata-sections"

# generate .s files for debugging
#"$gcccmd" "${incpaths[@]}" $gccflags "$1.c" -S -fverbose-asm -o $1.s
#"$gcccmd" "${incpaths[@]}" $gccflags "${incpaths[@]}" nlcpm.c -S -fverbose-asm -o newlib68.s

# build the assembly portion with _start and syscalls
"$gccpath/bin/m68k-elf-as" -mcpu=68000 startcpm.s -o startcpm.o

"$gcccmd" "${incpaths[@]}" $gccflags "$1.c" nlcpm.c -l:startcpm.o -L./ -static-libgcc -l:libm.a -l:libstdc++.a -static -o "$1.elf" $ldflags "${gcc_compat_source[@]}" "${gcc_compat_flags[@]}"

./elfto68k "$1.elf"
rm "$1.elf"

