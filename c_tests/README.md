# Building and checking the ELF tests

From the repository root, build the standard C/C++ and assembly tests plus
the nested emulator with:

```sh
./c_tests/mall.sh 2 8.2.0
```

The build scripts use the shared `elfto68k/toolchain.sh` discovery, including
`~/outrun/8.2.0` on macOS. Set `GCCPATH` to select another installation prefix.
Static linking here targets 68000 ELF, not macOS. The native parent emulator
can be built with `./mmac.sh` on macOS.

Run individual tests from the repository root, for example:

```sh
./m68 c_tests/tarray.elf
./m68 c_tests/tgets.elf < tgets.txt
./m68 -h:120 c_tests/m68 c_tests/ttt.elf 1
```

The root `runall.sh` contains the standard ELF regression invocation list and
also runs other compiler suites. Some guest tests deliberately return nonzero
exit statuses; for example, `hidave` returns 37. Compare their expected output.
`na` and `termiosf` need an actual terminal or a pseudo-terminal. The editor
exits with Ctrl-Z; `wumpus -c` runs an automated game.

When comparing against `baseline_test_m68.txt`, account for current dates,
benchmark timings, installation paths and associated auxiliary-vector string
addresses. Terminal runs can emit ANSI display sequences that redirected
baseline output does not contain.
