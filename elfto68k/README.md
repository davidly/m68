# Building on Linux and macOS

Build the native converter with `./m.sh`. It links statically on Linux and
uses normal dynamic system linking on macOS, like the parent `mmac.sh`.
Set `CXX` to select another host C++ compiler.

The other scripts cross-compile **68000 CP/M executables**. Their static-link
flags are intentional on both hosts; they do not build macOS executables.
They require a native-host `m68k-elf` GCC toolchain with newlib and libstdc++.

- `./mt.sh name [optimization] [gcc-version]` builds `name.c` as `NAME.68K`.
- `./mm68.sh [optimization] [gcc-version]` builds the nested emulator `M68.68K`.
- `./runall.sh [normal|nested|nested68k|armos|sparcos|rvos] [optimization] [gcc-version]`
  builds and runs the suite using the existing parent emulator by default.

The individual build scripts default to GCC 13.2.0; the suite retains its
existing GCC 8.2.0 default. On Linux the default installation is
`../gcc-VERSION-linux`, relative to this directory. On macOS discovery checks
`../gcc-VERSION-macos`, `../gcc-VERSION-mac`, `~/outrun/VERSION`, `~/outrun/gcc-VERSION`
(the legacy parent GCC build script's installation directory),
`../gcc-VERSION-linux`, then
`m68k-elf-gcc` on `PATH`.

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
