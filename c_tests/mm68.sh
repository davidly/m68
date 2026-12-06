#!/bin/bash
set -e
cd "$(dirname "$0")"

if [ "$1" == "" ]; then
    optflags="3"
else
    optflags="$1"
fi

if [ "$2" == "" ]; then
    gccver="${M68_GCC_VERSION:-}"
else
    gccver=$2
fi

. ../elfto68k/toolchain.sh

inc1=$gccinclude
inc2=$gccpath/m68k-elf/include
inc3=..
incpaths=(-I. -I./bits "-I$inc1" "-I$inc2" "-I$inc3")

# M68 means we're building the m68 binary (vs another emulator)
defines="-DTARGET_BIG_ENDIAN -DM68 -DNDEBUG"
gccflags="-mcpu=68000 -x c++ -fno-use-cxa-atexit -O$optflags -ffunction-sections -fdata-sections"
ldflags="-Wl,--section-start=.init=0x4000 -Wl,--gc-sections"

# generate .s files for debugging
"$gcccmd" "${incpaths[@]}" $gccflags $defines ../m68.cxx -S -fverbose-asm -o m68.s
"$gcccmd" "${incpaths[@]}" $gccflags $defines ../m68000.cxx -S -fverbose-asm -o m68000.s
"$gcccmd" "${incpaths[@]}" $gccflags $defines newlib68.c -S -fverbose-asm -o newlib68.s

# build the assembly portion with _start and syscalls
"$gccpath/bin/m68k-elf-as" -mcpu=68000 m68start.s -o m68start.o

"$gcccmd" $defines "${incpaths[@]}" $gccflags ../m68.cxx ../m68000.cxx newlib68.c -l:m68start.o -L./ -static-libgcc -l:libm.a -l:libstdc++.a -static -o m68 $ldflags "${gcc_compat_source[@]}" "${gcc_compat_flags[@]}"

mkdir -p ../bin
cp m68 ../bin

