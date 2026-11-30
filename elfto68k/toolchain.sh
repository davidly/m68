# Shared by the Bash cross-build scripts after changing to this directory.
# GCCPATH overrides discovery; positional version arguments remain supported.
if [ -n "${GCCPATH:-}" ]; then
    gccpath=$GCCPATH
elif [ "$(uname -s)" = Darwin ]; then
    gccpath=
    for candidate in "../gcc-$gccver-macos" "../gcc-$gccver-mac" \
                     "$HOME/outrun/$gccver" "$HOME/outrun/gcc-$gccver" "../gcc-$gccver-linux"; do
        if [ -x "$candidate/bin/m68k-elf-gcc" ]; then
            gccpath=$candidate
            break
        fi
    done
    if [ -z "$gccpath" ] && command -v m68k-elf-gcc >/dev/null 2>&1; then
        gccpath=$(dirname "$(dirname "$(command -v m68k-elf-gcc)")")
    fi
else
    gccpath=../gcc-$gccver-linux
fi

if [ -z "$gccpath" ] || [ ! -x "$gccpath/bin/m68k-elf-gcc" ] || \
   [ ! -x "$gccpath/bin/m68k-elf-as" ]; then
    echo "Missing m68k-elf toolchain. Set GCCPATH to its installation prefix (containing bin/m68k-elf-gcc and bin/m68k-elf-as)." >&2
    exit 1
fi
gcccmd=$gccpath/bin/m68k-elf-gcc
# Use the installed version, including when selecting a toolchain from PATH.
gccinclude=$("$gcccmd" -print-file-name=include)
