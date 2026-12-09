# Building on Linux and macOS

Build the native converter with `./m.sh`. It links statically on Linux and
uses normal dynamic system linking on macOS, like the parent `m.sh`.
Set `CXX` to select another host C++ compiler.

The other scripts cross-compile **68000 CP/M executables**. Their static-link
flags are intentional on both hosts; they do not build macOS executables.
They require a native-host `m68k-elf` GCC toolchain with newlib and libstdc++.

- `./mt.sh name [optimization] [gcc-version]` builds `name.c` as `NAME.68K`.
- `./mm68.sh [optimization] [gcc-version]` builds the nested emulator `M68.68K`.
- `./runall.sh [normal|nested|nested68k|armos|sparcos|rvos] [optimization] [gcc-version]`
  builds and runs the suite using the existing parent emulator by default.

On Windows, Linux, and macOS, the suite compiles guests in parallel with up to
four workers by default. Both `runall.bat` and `runall.sh` launch the same
Python runner. Its build workers invoke GCC, the assembler, and the converter
directly; Windows does not need Bash. Application sources and executables have
private build directories. The startup assembly is built once per run, and
`nlcpm.c` plus any IEEE compatibility helpers are compiled once per distinct
set of compiler flags. Optimization levels, defines, and exception flags are
kept separate, including GCC 8.2's `ttypes` workaround and the nested emulator.
The objects are rebuilt on every run, so source and header edits cannot leave
a stale cache. Guests then run
serially in the historical order, preserving file-I/O behavior and baseline
transcript order. Temporary build directories are removed when the suite exits.

Set `BUILD_JOBS` to change the compile concurrency, including through the
parent regression runner:

```sh
BUILD_JOBS=8 ./runall.sh
BUILD_JOBS=4 ../runall.sh --suite elfto68k
BUILD_JOBS=1 ./runall.sh  # sequential builds for comparison/troubleshooting
```

On Windows, use `set BUILD_JOBS=8` followed by `runall.bat`, or pass `-j 8`
directly to either launcher. Python 3 is required; `PYTHON` overrides its
executable. The converter still builds with MSVC `cl` through `m.bat`, so use
a Visual Studio developer command prompt. Guest compilers are native Windows
tools in `../gcc-16.2.0` or `../gcc-8.2.0`, or the `GCCPATH` override.

The build scripts prefer installed GCC 16.2.0, with GCC 8.2.0 as a fallback.
`M68_GCC_VERSION` selects an explicit version when no version argument is
supplied. Discovery checks `../gcc-VERSION-linux` on Linux and
`../gcc-VERSION-macos` / `../gcc-VERSION-mac` on macOS, then
`~/outrun/VERSION` and `~/outrun/gcc-VERSION`.

Set `GCCPATH` to override discovery with the toolchain installation prefix:

```sh
./m.sh
GCCPATH="$HOME/outrun/8.2.0" ./runall.sh normal 2 8.2.0
```

The prefix must contain `bin/m68k-elf-gcc` and `bin/m68k-elf-as` runnable on
your host. GCC supplies its actual internal include directory, so a compiler
found on `PATH` does not depend on the default version argument matching it.
Build scripts stop on errors and resolve their working directory themselves;
the current directory does not need to be on `PATH`.

Run `python3 -m unittest discover -s ../tests -p test_elfto68k_builds.py -v`
to check build isolation, actual worker overlap, failure propagation, native
Windows tool selection, and the GCC 8.2 `ttypes` optimization workaround
without needing a cross-compiler.

## Building the toolchain on macOS

`../buildgcc-macos.sh` builds native macOS binutils 2.32, GCC 8.2.0,
newlib 3.1.0, libgcc and libstdc++. It requires Xcode Command Line Tools and
Homebrew `gcc@14`, `make`, `gmp`, `mpfr` and `libmpc`.

```sh
cd ..
./buildgcc-macos.sh
./elfto68k/runall.sh normal 2 8.2.0
```

Sources are SHA-256 checked, and existing archives in `gcc-temp/downloads`
are reused. Builds and logs live in `gcc-temp-macos`; the default installation
is `~/outrun/8.2.0`, discovered automatically by the scripts above. Override
`PREFIX`, `BUILD_DIR`, `JOBS`, `CC` or `CXX` if needed. Re-running resumes
completed stages. Use a separate build directory when changing the prefix,
host compilers or build flags.

The Apple-silicon host patch enables the existing generic Darwin PCH hooks
for AArch64 and aligns their reserved mapping to 16 KB for Apple-silicon
memory pages. These patches do not change GCC's 68000 target backend.
