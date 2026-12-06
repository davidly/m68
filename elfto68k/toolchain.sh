# Shared by Bash cross-build scripts. Explicit versions and GCCPATH win.
_m68_tc_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "$(uname -s)" = Darwin ]; then
    _m68_platform=macos
    _m68_legacy_platform=mac
else
    _m68_platform=linux
    _m68_legacy_platform=linux
fi
if [ -z "${gccver:-}" ]; then
    gccver=${M68_GCC_VERSION:-}
fi
if [ -z "${gccver:-}" ]; then
    for _m68_version in 16.2.0 8.2.0; do
        for _m68_candidate in "$_m68_tc_root/gcc-$_m68_version-$_m68_platform" \
                "$_m68_tc_root/gcc-$_m68_version-$_m68_legacy_platform" "$HOME/outrun/$_m68_version" "$HOME/outrun/gcc-$_m68_version"; do
            if [ -x "$_m68_candidate/bin/m68k-elf-gcc" ]; then
                gccver=$_m68_version
                break 2
            fi
        done
    done
    gccver=${gccver:-16.2.0}
fi
if [ -n "${GCCPATH:-}" ]; then
    gccpath=$GCCPATH
else
    gccpath=
    for candidate in "$_m68_tc_root/gcc-$gccver-$_m68_platform" \
                     "$_m68_tc_root/gcc-$gccver-$_m68_legacy_platform" "$HOME/outrun/$gccver" "$HOME/outrun/gcc-$gccver"; do
        if [ -x "$candidate/bin/m68k-elf-gcc" ]; then gccpath=$candidate; break; fi
    done
    if [ -z "$gccpath" ] && command -v m68k-elf-gcc >/dev/null 2>&1; then
        candidate=$(dirname "$(dirname "$(command -v m68k-elf-gcc)")")
        # An explicit version must not silently select a different compiler from PATH.
        if [ "$("$candidate/bin/m68k-elf-gcc" -dumpfullversion -dumpversion)" = "$gccver" ]; then gccpath=$candidate; fi
    fi
fi
if [ -z "$gccpath" ] || [ ! -x "$gccpath/bin/m68k-elf-gcc" ] || [ ! -x "$gccpath/bin/m68k-elf-as" ]; then
    echo "No m68k-elf toolchain found at ${gccpath:-the default locations}. Run buildgcc-linux.sh (Linux), see README.md for macOS, or set GCCPATH." >&2
    exit 77
fi
gcccmd=$gccpath/bin/m68k-elf-gcc
gccver=$("$gcccmd" -dumpfullversion -dumpversion)
gccinclude=$("$gcccmd" -print-file-name=include)
gcc_compat_source=()
gcc_compat_flags=()
if [ "${gccver%%.*}" -lt 14 ] && [ "${M68_IEEE_COMPAT:-1}" != 0 ]; then
    gcc_compat_source=("$_m68_tc_root/c_tests/m68_ieee_compat.c")
    gcc_compat_flags=(-Wl,--wrap=__divdf3,--wrap=__extendsfdf2,--wrap=__divsf3,--wrap=__truncdfsf2,--wrap=__addsf3,--wrap=__subsf3)
fi
