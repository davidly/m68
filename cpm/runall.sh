#!/bin/bash

if [ "$1" = "nested" ]; then
    _m68runcmd="../m68 -h:100 ../c_tests/m68.elf"
fi

if [ "$1" = "armos" ]; then
    _m68runcmd="../../ArmOS/armos -h:100 ../../ArmOS/bin/m68"
fi

if [ "$1" = "rvos" ]; then
    _m68runcmd="../../rvos/rvos -h:100 ../../rvos/bin/m68.elf"
fi

if [ "$_m68runcmd" = "" ]; then
    _m68runcmd="../m68"
fi

# compile and run a basic app
$_m68runcmd -h:1 ../c_tests/ba -x -a:c -q ../c_tests/tp.bas
cp ../c_tests/tp.s TP.S
unix2dos TP.S
ma.sh TP
$_m68runcmd -h:1 TP.68K

for arg in E SIEVE TTT TM FILEOPS TPI TTT68U T_SETJMP TMULDIV TCHK TMOVEP MM \
           E68 SIEVE68 TEA TBCD TADDSUBM TSHIFT FOPENTST NQUEENS NQ1D CPMENUMD FLOATA \
           MANDLE TAP TPHI TS PRIMES TF PIS TARGS NQ68 NQ681D TRW TRW2 TBIG \
           TEST TEST2 PRTFTEST STJPTST STREAMIO
do
  echo running $arg
  $_m68runcmd -h:1 $arg.68K
done
rm -f ZBR*.* ZBL*.* ZBC*.* ZAL*.* ZAR*.* ZAC*.* # STREAMIO's data files

# Digital Research utilities built from source
echo running dump
$_m68runcmd -h:1 DUMP.68K TGETS.TXT
echo running find
$_m68runcmd -h:1 FIND.68K cry TGETS.TXT
echo running reloc, then the relocated sieve
$_m68runcmd -h:1 RELOC.68K SIEVE.68K SIEVER.68K
$_m68runcmd -h:1 SIEVER.68K
rm -f SIEVER.68K

# run app with redirected input
echo running tgets with redirected stdin
$_m68runcmd TGETS.68K <TGETS.TXT

export _m68runcmd
"${PYTHON:-python3}" test_ddt.py

