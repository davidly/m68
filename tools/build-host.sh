#!/bin/bash
# Shared host builder; m.sh and mr.sh supply the mode and checkout's default ISA.
set -eo pipefail
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"
mode=$1
default_variant=$2
shift 2
if [ "${1:-}" = --help ] || [ "${1:-}" = -h ]; then
    echo "Usage: ./m.sh [variant] [compiler arguments...]  (debug)"
    echo "       ./mr.sh [variant] [compiler arguments...] (release)"
    variants=$default_variant
    if [ "$default_variant" = x64os ]; then variants="x64os or x32os"; fi
    echo "Variant: $variants"
    echo 'Overrides: CXX, CPPFLAGS, CXXFLAGS, LDFLAGS, LDLIBS, OUTPUT; STATIC=0 for dynamic Linux linking.'
    exit 0
fi
variant=$default_variant
if [ $# -gt 0 ] && [[ $1 != -* ]]; then
    variant=$1
    shift
fi
if [ "$variant" != "$default_variant" ] && ! { [ "$default_variant" = x64os ] && [ "$variant" = x32os ]; }; then
    echo "Unsupported variant '$variant' for $default_variant" >&2
    exit 2
fi
case "$variant" in
    armos) main=armos; cpu=arm64; define=ARMOS ;;
    rvos) main=rvos; cpu=riscv; define=RVOS ;;
    sparcos) main=sparcos; cpu=sparc; define=SPARCOS ;;
    m68) main=m68; cpu=m68000; define=M68 ;;
    x64os) main=x64os; cpu=x64; define=X64OS ;;
    x32os) main=x64os; cpu=x64; define=X32OS ;;
    *) echo "Unknown variant: $variant" >&2; exit 2 ;;
esac
case "$mode" in
    debug) mode_flags=(-O0 -g3 -DDEBUG -UNDEBUG) ;;
    release) mode_flags=(-O3 -DNDEBUG -UDEBUG) ;;
    *) echo "Unknown build mode: $mode" >&2; exit 2 ;;
esac
host=$(uname -s)
case "$host" in Linux|Darwin) ;; *) echo "Unsupported host: $host" >&2; exit 2 ;; esac
cxx=${CXX:-g++}
if [ -z "${CXX:-}" ] && [ "$host" = Darwin ] && [ "$variant" = sparcos ]; then
    # GCC/libquadmath provides binary128 on Apple Silicon; Apple Clang does not.
    for candidate in g++-14 g++-15 g++-16 g++; do
        if command -v "$candidate" >/dev/null 2>&1; then cxx=$candidate; break; fi
    done
fi
# Flag overrides are whitespace-separated lists; compiler and output paths remain
# single arguments and may contain spaces. Additional CLI arguments retain quoting.
read -r -a cppflags <<< "${CPPFLAGS:-}"
read -r -a cxxflags <<< "${CXXFLAGS:-}"
read -r -a ldflags <<< "${LDFLAGS:-}"
read -r -a ldlibs <<< "${LDLIBS:-}"
platform_flags=()
if [ "$host" = Darwin ]; then
    sdk=${SDKROOT:-$(xcrun --show-sdk-path)}
    platform_flags+=(-isysroot "$sdk")
fi
# Query once with the selected SDK/flags. Clang also defines __GNUC__.
macros=$("$cxx" "${platform_flags[@]}" "${cppflags[@]}" "${cxxflags[@]}" "$@" -dM -E -x c++ /dev/null)
link_flags=()
libraries=(-lm)
if [ "$host" = Darwin ]; then
    if [[ $macros == *'__GNUC__ '* && $macros != *'__clang__ '* ]]; then
        # Older GCC infers invalid target 18.0 on newer macOS hosts.
        platform_flags+=("-mmacosx-version-min=${MACOSX_DEPLOYMENT_TARGET:-15.0}")
    fi
else
    case "${STATIC:-1}" in
        1) link_flags+=(-static) ;;
        0) ;;
        *) echo 'STATIC must be 0 or 1' >&2; exit 2 ;;
    esac
    if [ "$mode" = release ]; then
        platform_flags+=(-ffunction-sections -fdata-sections)
        link_flags+=(-Wl,--gc-sections)
    fi
    if [ "$variant" = x64os ] || [ "$variant" = x32os ]; then
        platform_flags+=(-U_FORTIFY_SOURCE)
        if [[ $macros == *'__x86_64__ '* || $macros == *'__i386__ '* ]]; then
            platform_flags+=(-fcf-protection=none)
        fi
    fi
    if [[ $macros == *'__riscv '* ]]; then libraries+=(-latomic); fi
fi
if [ "$variant" = sparcos ]; then
    if [[ $macros == *'__LDBL_MANT_DIG__ 113'* && $macros == *'__LDBL_MAX_EXP__ 16384'* ]]; then
        : # Linux ARM/RISC-V native binary128 long double uses libm.
    elif [[ $macros == *'__FLT128_MANT_DIG__ 113'* || $macros == *'__SIZEOF_FLOAT128__ '* || $macros == *'__FLOAT128__ '* ]]; then
        libraries+=(-lquadmath)
    fi
fi
output=${OUTPUT:-$variant}
echo "Building $variant ($mode) on $host with $cxx -> $output"
exec "$cxx" "${platform_flags[@]}" "${cppflags[@]}" "${cxxflags[@]}" \
    "-D$define" -fsigned-char -I . "${mode_flags[@]}" "$@" \
    "$main.cxx" "$cpu.cxx" -o "$output" \
    "${link_flags[@]}" "${ldflags[@]}" "${libraries[@]}" "${ldlibs[@]}"
