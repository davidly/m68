#!/bin/bash
#set -x

if [ "$1" = "nested" ]; then
    _m68runcmd="../m68 -h:60 ../c_tests/m68.elf"
fi

if [ "$1" = "armos" ]; then
    _m68runcmd="../../ArmOS/armos -h:60 ../../ArmOS/bin/m68"
fi

if [ "$1" = "rvos" ]; then
    _m68runcmd="../../rvos/rvos -h:60 ../../rvos/bin/m68"
fi

if [ "$_m68runcmd" = "" ]; then
    _runcmd="../m68"
fi

export _m68runcmd

for arg in e sieve ttt tm fileops tpi t_setjmp tmuldiv mm fopentst tgets \
           nqueens nq1d cpmenumd primes targs trw trw2 wumpus tbig \
           dump find reloc test test2 prtftest stjptst streamio
do
    echo building $arg
    m.sh $arg
done

for arg in floata mandle tap tphi ts tf pis
do
    echo building floating point app $arg
    mf.sh $arg
done

for arg in tchk tmovep tea tbcd taddsubm tshift
do
    echo building $arg
    ma.sh $arg
done

for arg in ttt68u e68 sieve68 nq68 nq681d
do
    echo building $arg
    maa.sh $arg
done


