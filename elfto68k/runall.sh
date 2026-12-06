#!/bin/bash
set -e
cd "$(dirname "$0")"

if [ "$1" = "nested" ]; then
    _m68runcmd="../m68 -h:180 ../c_tests/m68.elf"
fi

if [ "$1" = "nested68k" ]; then
    _m68runcmd="../m68 -h:180 M68.68K"
fi

if [ "$1" = "armos" ]; then
    _m68runcmd="../../ArmOS/armos -h:180 ../../ArmOS/bin/m68"
fi

if [ "$1" = "sparcos" ]; then
    _m68runcmd="../../sparcos/sparcos -h:180 ../../sparcos/bin/m68"
fi

if [ "$1" = "rvos" ]; then
    _m68runcmd="../../rvos/rvos -h:180 ../../rvos/bin/m68.elf"
fi

if [ "$1" = "normal" ]; then
    _m68runcmd="../m68"
fi

if [ "$_m68runcmd" = "" ]; then
    _m68runcmd="../m68"
fi

if [ "$2" == "" ]; then
    optflags="1"
else
    optflags=$2
fi

if [ "$3" == "" ]; then
    gccver="${M68_GCC_VERSION:-}"
else
    gccver=$3
fi

source ./toolchain.sh

# Some guest tests deliberately return nonzero (hidave returns 37).
# Compare their output below, while still treating launch errors as fatal.
run_guest() {
    local status=0
    $_m68runcmd "$@" || status=$?
    if [ "$status" -eq 126 ] || [ "$status" -eq 127 ]; then
        return "$status"
    fi
    return 0
}

outputfile="test_elfto68k.txt"
date_time=$(date)
echo "$date_time" >$outputfile

mkdir -p sys
cp ../c_tests/sys/* sys

echo building elfto68k
echo building elfto68k >>$outputfile
./m.sh >>$outputfile

echo building m68
echo building m68 >>$outputfile
./mm68.sh $optflags $gccver >>$outputfile

for arg in hidave tprintf tm tmuldiv ttt sieve e tstr targs tbits t tao \
           tcmp ttypes tarray trw trw2 terrno mm_old fileops tpi \
           t_setjmp td tf tap tphi mm ts glob nantst pis tfo \
           nqueens nq1d fopentst lenum tex trename termiosf
do
  echo building $arg
  echo building $arg >>$outputfile
  cp ../c_tests/$arg.c . >/dev/null
  # GCC 8.2's xfgnulib converts LDBL_MIN to 2 when comparing long doubles.
  # At -O1 ttypes reaches that broken runtime path; -O2 inlines it away.
  app_optflags=$optflags
  if [ "$arg" = "ttypes" ] && [ "$gccver" = "8.2.0" ] && [ "$optflags" = "1" ]; then
    app_optflags=2
  fi
  ./mt.sh $arg $app_optflags $gccver >>$outputfile
  echo running $arg
  echo running $arg >>$outputfile
  argu=$(tr '[a-z]' '[A-Z]' <<< $arg)
  run_guest $argu.68K >>$outputfile

  if [ "$argu" = "TRW" ]; then
    echo running trw in m68.68k
    echo running trw in m68.68k >>$outputfile
    run_guest -h:120 M68.68K -h:4 TRW.68K >>$outputfile
  fi

  rm -f $arg.s 2>/dev/null
  rm -f $arg.c 2>/dev/null
  rm -f $argu.68K 2>/dev/null
done

echo building na
echo building na >>$outputfile
cp ../c_tests/na.c . >/dev/null
./mt.sh na $optflags $gccver >>$outputfile
rm -f na.s 2>/dev/null
rm -f na.c 2>/dev/null
#rm NA.68K 2>/dev/null

echo building ba
echo building ba >>$outputfile
cp ../c_tests/ba.c . >/dev/null
./mt.sh ba $optflags $gccver >>$outputfile
echo running ba
echo running ba >>$outputfile
run_guest BA.68K TP.BAS >>$outputfile
rm -f ba.s 2>/dev/null
rm -f ba.c 2>/dev/null
rm -f BA.68K 2>/dev/null

echo building an
echo building an >>$outputfile
cp ../c_tests/an.c . >/dev/null
./mt.sh an $optflags $gccver >>$outputfile
echo running an
echo running an >>$outputfile
run_guest AN.68K david lee >>$outputfile
rm -f an.s 2>/dev/null
rm -f an.c 2>/dev/null
rm -f AN.68K 2>/dev/null

echo building ff
echo building ff >>$outputfile
cp ../c_tests/ff.c . >/dev/null
cp ../c_tests/fnmatch.c . >/dev/null
./mt.sh ff $optflags $gccver >>$outputfile
echo running ff
echo running ff >>$outputfile
run_guest FF.68K -i "M*.68K" >>$outputfile
rm -f ff.s 2>/dev/null
rm -f ff.c 2>/dev/null
rm -f realpath.s 2>/dev/null
rm -f realpath.c 2>/dev/null
rm -f fnmatch.s 2>/dev/null
rm -f fnmatch.c 2>/dev/null
rm -f FF.68K 2>/dev/null

date_time=$(date)
echo "$date_time" >>$outputfile

# The baseline was captured on Windows. Compare program output, excluding
# run timestamps, MSVC's source-name banner and the elapsed-time measurement.
comparison_output() {
    sed -E \
        -e '/^(Mon|Tue|Wed|Thu|Fri|Sat|Sun) ([[:alpha:]]{3} +[0-9]|[0-9]{2}\/[0-9]{2}\/[0-9]{4})/d' \
        -e '/^elfto68k\.cxx[[:space:]]*$/d' \
        -e '/^[0-9,]+ ms for [0-9]+ iterations[[:space:]]*$/d' "$1"
}
if [ "${EMULATOR_RUNALL_CHILD:-}" != "1" ]; then
    diff --ignore-all-space <(comparison_output "baseline_$outputfile") <(comparison_output "$outputfile")
fi
