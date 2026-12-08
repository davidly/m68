#!/bin/bash
set -euo pipefail
# Ubuntu/Debian prerequisites: build-essential curl xz-utils bison flex
# libgmp-dev libmpfr-dev libmpc-dev zlib1g-dev
[ "$(uname -s)" = Linux ] || { echo 'This builder requires Linux' >&2; exit 1; }
# GCC's build makes wrapper programs such as "as" in its build directory, so a
# "." or empty PATH entry would make the host compiler run the cross tools.
PATH=$(printf '%s' "$PATH" | tr ':' '\n' | grep -v -x -e '' -e '\.' | paste -sd:)
root=$(cd -- "$(dirname -- "$0")" && pwd)
work=${BUILD_DIR:-${TMPDIR:-/tmp}/m68-gcc-16.2.0-build}
prefix=${PREFIX:-$root/gcc-16.2.0-linux}
jobs=${JOBS:-4}
mkdir -p "$work" "$prefix"
work=$(cd "$work" && pwd)
prefix=$(cd "$prefix" && pwd)
mkdir -p "$work/downloads" "$work/logs" "$prefix"
exec > >(tee -a "$work/build-console.log") 2>&1
cd "$work/downloads"
fetch() { [ -f "$1" ] || curl -fLsS --retry 3 "$2" -o "$1"; }
fetch gcc-16.2.0.tar.xz https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz
fetch binutils-2.47.tar.xz https://ftp.gnu.org/gnu/binutils/binutils-2.47.tar.xz
fetch newlib-4.6.0.20260123.tar.xz https://archive.ubuntu.com/ubuntu/pool/universe/n/newlib/newlib_4.6.0.20260123.orig.tar.xz
sha256sum -c <<'CHECKSUMS'
e6738e29597f733270731aa90600f37ffdc045079dfc27ec7e8192cc81085c3e  gcc-16.2.0.tar.xz
154ab23b60070e8f27013c22977f1129425d67d1e8acd6e13010e617811e4cff  binutils-2.47.tar.xz
a6b78ce7b9a3ac1da104b039f8456ed3277c97d10f3872996e3f63ffa5e85bf9  newlib-4.6.0.20260123.tar.xz
CHECKSUMS
sha256sum gcc-16.2.0.tar.xz binutils-2.47.tar.xz newlib-4.6.0.20260123.tar.xz > "$work/source-sha256.txt"
cd "$work"
for archive in gcc-16.2.0.tar.xz binutils-2.47.tar.xz newlib-4.6.0.20260123.tar.xz; do
 dir=${archive%%.tar.*}
 [ -d "$dir" ] || tar -xf "downloads/$archive"
done
export PATH="$prefix/bin:$PATH"
stage() {
 local name=$1;shift
 if [ -f "$work/$name.done" ]; then echo "Already completed $name";return;fi
 echo "$(date -Is): Building $name"
 "$@" > "$work/logs/$name.log" 2>&1
 touch "$work/$name.done"
 echo "$(date -Is): Finished $name"
}
binutils() (
 mkdir -p "$work/binutils-build";cd "$work/binutils-build"
 [ -f Makefile ] || "$work/binutils-2.47/configure" --target=m68k-elf --prefix="$prefix" --disable-nls --disable-werror --disable-gdb --disable-sim --disable-gprofng --disable-plugins --disable-shared
 make -j"$jobs" MAKEINFO=true all-binutils all-gas all-ld
 make MAKEINFO=true install-binutils install-gas install-ld
)
compiler() (
 mkdir -p "$work/gcc-build";cd "$work/gcc-build"
 [ -f Makefile ] || "$work/gcc-16.2.0/configure" --target=m68k-elf --prefix="$prefix" --enable-languages=c,c++ --with-newlib --without-headers --with-cpu=m68000 --disable-multilib --disable-bootstrap --disable-nls --disable-libssp --disable-libgomp --disable-libquadmath --disable-libsanitizer --disable-libstdcxx-pch --disable-threads --disable-lto --disable-analyzer --disable-werror
 make -j"$jobs" MAKEINFO=true all-gcc
 make MAKEINFO=true install-gcc
)
newlib() (
 mkdir -p "$work/newlib-build";cd "$work/newlib-build"
 [ -f Makefile ] || "$work/newlib-4.6.0.20260123/configure" --target=m68k-elf --prefix="$prefix" --disable-multilib --disable-libgloss --disable-newlib-multithread --disable-newlib-supplied-syscalls --enable-lite-exit --enable-newlib-io-c99-formats --enable-newlib-io-long-long --enable-newlib-io-long-double --with-cpu=m68000
 make -j"$jobs" MAKEINFO=true CFLAGS_FOR_TARGET='-O2 -mcpu=68000 -std=gnu17'
 make MAKEINFO=true install
)
runtimes() (
 cd "$work/gcc-build"
 make -j"$jobs" MAKEINFO=true all-target-libgcc all-target-libstdc++-v3
 make MAKEINFO=true install-target-libgcc install-target-libstdc++-v3
)
stage binutils binutils
stage compiler compiler
stage newlib newlib
stage runtimes runtimes
"$prefix/bin/m68k-elf-g++" --version | head -1
echo "Installed modern m68000 toolchain in $prefix"
# Keep provenance/logs; sources and intermediate objects can be removed after verification.
cp "$work/source-sha256.txt" "$prefix/source-sha256.txt"
echo "Build files: $work (remove this directory after verifying the installed tools)"
