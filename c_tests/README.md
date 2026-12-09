# Building and checking the ELF tests

From the repository root, build the standard C/C++ and assembly tests plus
the nested emulator with:

```sh
./c_tests/mall.sh
```

Use `c_tests\mall.bat` on Windows. C/C++ executables go into `bin0`,
`bin1`, `bin2`, `bin3`, and `binfast` under `c_tests`. The assembly guests
and the traditional `c_tests/<app>.elf` files use the `-O2` build by default.
Pass one level to build just that variant, and a second argument to select
the GCC version, for example `./c_tests/mall.sh 2 8.2.0`.
The fast variant keeps IEEE floating-point behavior for `nantst`.
`ttypes` disables inlining at `-O3` and `-Ofast` to work around a GCC
68000 backend error.

The builder shares the `elfto68k` compiler discovery, including
`~/outrun/8.2.0` on macOS. Set `GCCPATH` to select another installation prefix.
Static linking here targets 68000 ELF, not macOS. The native parent emulator
can be built with `./m.sh` on macOS.

Run individual tests from the repository root, for example:

```sh
./m68 c_tests/tarray.elf
./m68 c_tests/tgets.elf < tgets.txt
./m68 -h:120 c_tests/m68 c_tests/ttt.elf 1
```

The root `runall.sh --suite c` and `runall.bat --suite c` run the ELF
matrix. Add `--opt 0`, `1`, `2`, `3`, or `fast` to select a level.
Some guest tests deliberately return nonzero
exit statuses; for example, `hidave` returns 37. Compare their expected output.
`na` and `termiosf` need an actual terminal or a pseudo-terminal. The editor
exits with Ctrl-Z; `wumpus -c` runs an automated game.

The historical `baseline_test_m68.txt` uses the `-O2` tests. When comparing
against it, account for current dates,
benchmark timings, installation paths and associated auxiliary-vector string
addresses. Terminal runs can emit ANSI display sequences that redirected
baseline output does not contain.
