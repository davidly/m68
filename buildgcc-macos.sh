#!/bin/bash
# Build the project's GCC 8/newlib 68000 toolchain natively on macOS.
set -euo pipefail
cd "$(dirname "$0")"
[ "$(uname -s)" = Darwin ] || { echo 'This script builds on macOS.' >&2; exit 1; }
root=$PWD
build=${BUILD_DIR:-$root/gcc-temp-macos}
prefix=${PREFIX:-$HOME/outrun/8.2.0}
jobs=${JOBS:-4}
brew_prefix=$(brew --prefix)
export CC=${CC:-$brew_prefix/bin/gcc-14}
export CXX=${CXX:-$brew_prefix/bin/g++-14}
for tool in "$CC" "$CXX" "$brew_prefix/bin/gmake"; do
    [ -x "$tool" ] || { echo "Missing $tool; install Homebrew gcc@14 and make, or set CC/CXX." >&2; exit 1; }
done
for dep in gmp mpfr libmpc; do
    [ -d "$brew_prefix/opt/$dep" ] || { echo "Missing Homebrew dependency: $dep" >&2; exit 1; }
done
host=$(uname -m)-apple-darwin$(uname -r)
[ "$(uname -m)" != arm64 ] || host=aarch64-apple-darwin$(uname -r)
mkdir -p "$build/downloads" "$build/logs" "$prefix"
export PATH="$prefix/bin:$PATH"
export SDKROOT=${SDKROOT:-$(xcrun --sdk macosx --show-sdk-path)}
export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-14.0}
export LDFLAGS=${LDFLAGS:--Wl,-syslibroot,$SDKROOT}
export CFLAGS=${CFLAGS:--O2 -isysroot $SDKROOT -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types}
export CXXFLAGS=${CXXFLAGS:--O2 -isysroot $SDKROOT -std=gnu++11}
export MAKEINFO=true
makecmd=$brew_prefix/bin/gmake

archive() {
    local name=$1 url=$2 hash=$3
    if [ ! -f "$build/downloads/$name" ]; then
        if [ -f "$root/gcc-temp/downloads/$name" ]; then
            cp "$root/gcc-temp/downloads/$name" "$build/downloads/$name"
        else
            curl --fail --location "$url" -o "$build/downloads/$name"
        fi
    fi
    echo "$hash  $build/downloads/$name" | shasum -a 256 -c -
    if [ ! -d "$build/${name%%.tar.*}" ]; then
        tar -xf "$build/downloads/$name" -C "$build"
    fi
}
archive binutils-2.32.tar.bz2 https://ftp.gnu.org/gnu/binutils/binutils-2.32.tar.bz2 de38b15c902eb2725eac6af21183a5f34ea4634cb0bcef19612b50e5ed31072d
archive gcc-8.2.0.tar.gz https://ftp.gnu.org/gnu/gcc/gcc-8.2.0/gcc-8.2.0.tar.gz 1b0f36be1045ff58cbb9c83743835367b860810f17f0195a4e093458b372020f
archive newlib-3.1.0.tar.gz https://sourceware.org/pub/newlib/newlib-3.1.0.tar.gz fb4fa1cc21e9060719208300a61420e4089d6de6ef59cf533b57fe74801d102a

# The i386-named host file only instantiates the generic Darwin PCH hooks;
# it contains no x86 instructions and works unchanged for an ARM64 host.
python3 - "$build/gcc-8.2.0/gcc/config.host" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1]);s=p.read_text()
old='  i[34567]86-*-darwin* | x86_64-*-darwin*)'
new='  aarch64-*-darwin* | i[34567]86-*-darwin* | x86_64-*-darwin*)'
if new not in s:
    if s.count(old)!=1:raise SystemExit('GCC Darwin host patch no longer matches')
    p.write_text(s.replace(old,new))
# Apple silicon uses 16 KB pages. The reserved PCH mapping must be aligned
# to the host page size; 16 KB alignment also satisfies Intel's 4 KB pages.
p=p.parent/'config/host-darwin.c';s=p.read_text()
old='__attribute__((aligned (4096)))'
new='__attribute__((aligned (16384)))'
if new not in s:
    if s.count(old)!=1:raise SystemExit('GCC Darwin page alignment patch no longer matches')
    p.write_text(s.replace(old,new))
PY

stage() {
    local name=$1; shift
    if [ -f "$build/$name.done" ]; then echo "Already completed: $name"; return; fi
    echo "Building $name; log: $build/logs/$name.log"
    ( "$@" ) >"$build/logs/$name.log" 2>&1
    touch "$build/$name.done"
}
binutils() {
    mkdir -p "$build/binutils-obj"; cd "$build/binutils-obj"
    ../binutils-2.32/configure --prefix="$prefix" --target=m68k-elf --build="$host" --host="$host" --disable-nls --disable-werror
    "$makecmd" -j"$jobs"
    "$makecmd" install
}
compiler() {
    mkdir -p "$build/gcc-obj"; cd "$build/gcc-obj"
    ../gcc-8.2.0/configure --prefix="$prefix" --target=m68k-elf --build="$host" --host="$host" \
        --with-gmp="$brew_prefix/opt/gmp" --with-mpfr="$brew_prefix/opt/mpfr" --with-mpc="$brew_prefix/opt/libmpc" \
        --enable-languages=c,c++ --with-newlib --without-headers --disable-bootstrap \
        --disable-libssp --disable-libgomp --disable-libstdcxx-pch --disable-threads \
        --disable-nls --disable-libquadmath --disable-multilib --with-cpu=m68000
    "$makecmd" -j"$jobs" all-gcc
    "$makecmd" install-gcc
}
newlib() {
    mkdir -p "$build/newlib-obj"; cd "$build/newlib-obj"
    ../newlib-3.1.0/configure --prefix="$prefix" --target=m68k-elf --build="$host" --host="$host" \
        --disable-newlib-multithread --disable-newlib-io-float --enable-lite-exit \
        --disable-newlib-supplied-syscalls --disable-multilib --with-cpu=m68000
    "$makecmd" -j"$jobs" CFLAGS_FOR_TARGET='-O2 -mcpu=68000'
    "$makecmd" install
}
runtimes() {
    cd "$build/gcc-obj"
    "$makecmd" -j"$jobs" all-target-libgcc all-target-libstdc++-v3
    "$makecmd" install-target-libgcc install-target-libstdc++-v3
}
stage binutils binutils
stage compiler compiler
stage newlib newlib
stage runtimes runtimes
"$prefix/bin/m68k-elf-gcc" --version
printf '\nInstalled in %s\nRun: GCCPATH="%s" ./elfto68k/runall.sh normal 2 8.2.0\n' "$prefix" "$prefix"
