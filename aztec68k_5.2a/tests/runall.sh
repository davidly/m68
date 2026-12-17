#!/bin/bash

if ! command -v ntvdm >/dev/null 2>&1; then
    echo 'Aztec tests require ntvdm on PATH. Build ntvdm and run: export PATH="$HOME/github/ntvdm:$PATH"' >&2
    exit 127
fi

#set -x

_runcmd="${_m68runcmd:-../../m68}"

outputfile="test_aztec.txt"
date_time=$(date)
echo "$date_time" >$outputfile

# build libraries
mlib.sh >>$outputfile

# build symto68k utility
msymto68k.sh >>$outputfile

# tests without floating point build with m.sh
for arg in SIEVE E TTT TARGS HI TPI MM NQ1D PRIMES NQUEENS T_SETJMP FOPENTST TRW TRW2 FILEOPS TRENAME TBDOS TPRINTF TM TBIG TLSEEK
do
    echo test $arg
    echo test $arg >>$outputfile
    m.sh $arg >>$outputfile
    $_runcmd $arg.68K >>$outputfile
    rm $arg.R
    rm $arg.SYM
    rm $arg.68K
done

# tests with floating point also build with m.sh
for arg in TPHI TAP TMULDIV TS TF PIS MANDLE
do
    echo test $arg
    echo test $arg >>$outputfile
    m.sh $arg >>$outputfile
    $_runcmd $arg.68K >>$outputfile
    rm $arg.R
    rm $arg.SYM
    rm $arg.68K
done

date_time=$(date)
echo "$date_time" >>$outputfile
if [ "${EMULATOR_RUNALL_CHILD:-}" != "1" ]; then
    diff --ignore-all-space baseline_$outputfile $outputfile
fi
