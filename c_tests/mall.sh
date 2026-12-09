#!/bin/bash
set -e
cd "$(dirname "$0")"

if [ "$1" == "" ]; then
    optflags="2"
else
    optflags="$1"
fi

if [ "$2" == "" ]; then
    gccver="${M68_GCC_VERSION:-}"
else
    gccver=$2
fi

source ../elfto68k/toolchain.sh

for arg in hidave tprintf tm tmuldiv ttt sieve e tstr targs tbits t tao \
           tcmp ttypes tarray trw trw2 an terrno mm_old ttime fileops tpi \
           t_setjmp ba td tf tap tphi mm ts glob nantst pis tfo sleeptm ff \
           nqueens nq1d tdir fopentst lenum tgets tex trename tmmap tenv \
           na termiosf wumpus taux
do
    echo $arg
    ./m.sh $arg $optflags $gccver
done

echo build m68
./mm68.sh $optflags $gccver

for arg in tbcd tshift taddsubm tea ttt68 ttt68u tchk tsh ttas tdivl
do
    echo $arg
    ./ma.sh $arg $optflags $gccver
done



