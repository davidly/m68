#!/bin/bash
set -e
cd "$(dirname "$0")"

if [ "$1" == "" ]; then
    echo "Usage: ma.sh <sourcefile> [optlevel] [gccver]"
    echo "  optlevel: 0, 1, 2 (default), 3, fast"
    echo "  gccver: GCC version (default 8.2.0); GCCPATH overrides its installation prefix"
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

. ../elfto68k/toolchain.sh

inc1=$gccinclude
inc2=$gccpath/m68k-elf/include
inc3=..
inc4=../../djl
incpaths=(-I. -I./bits "-I$inc1" "-I$inc2" "-I$inc3" "-I$inc4")

ldflags="-Wl,--section-start=.init=0x4000 -Wl,--gc-sections -ffunction-sections -fdata-sections"
gccflags="-mcpu=68000 -x c++ -fexceptions -fno-use-cxa-atexit -O$optflags"

# build the assembly portion with _start and syscalls
"$gccpath/bin/m68k-elf-as" -mcpu=68000 m68start.s -o m68start.o

# build the app
"$gccpath/bin/m68k-elf-as" -mcpu=68000 "$1.s" -o "$1.o"

"$gcccmd" "${incpaths[@]}" $gccflags newlib68.c -l:m68start.o "-l:$1.o" -L./ -static-libgcc -l:libm.a -l:libstdc++.a -static -o "$1.elf" $ldflags "${gcc_compat_source[@]}" "${gcc_compat_flags[@]}"


