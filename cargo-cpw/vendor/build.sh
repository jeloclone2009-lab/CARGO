#!/bin/sh
# Build the seed compiler. Works with desktop LLVM and with Termux (shared libLLVM).
# usage: ./build.sh            -> ./truck
CXX=${CXX:-clang++}
command -v "$CXX" >/dev/null 2>&1 || CXX=g++
LLC=$(command -v llvm-config || command -v llvm-config-19 || command -v llvm-config-18 || command -v llvm-config-17)
[ -n "$LLC" ] || { echo "llvm-config not found (install LLVM 17+ dev packages)"; exit 1; }
LIBS="$($LLC --libs core support passes target native 2>/dev/null)"
SHARED=""
# Termux ships only libLLVM.so: fall back to --link-shared
$LLC --libs core >/dev/null 2>&1 || SHARED="--link-shared"
# Some containers ship gcc's libstdc++ headers that clang cannot fully use
# on its own (its <stdlib.h> chain loses stddef.h); probe the real surface
# and add the gcc include dir as a system dir when needed.
EXTRA=""
PROBE="$(mktemp).cpp"
printf '#include <algorithm>\nint main() { return 0; }\n' > "$PROBE"
if ! $CXX -std=c++17 -D_GNU_SOURCE -fsyntax-only "$PROBE" >/dev/null 2>&1; then
  for d in /usr/lib/gcc/x86_64-linux-gnu/*/include /usr/lib/gcc/*/include; do
    if [ -f "$d/stddef.h" ]; then EXTRA="-isystem $d"; break; fi
  done
fi
rm -f "$PROBE"
# System binutils cannot read some LLVM static archives (e.g. archives built
# by a different toolchain); retry through lld when that happens.
LDFLAG=""
LINK() {
  $CXX -std=c++17 -O2 truck.cpp -o truck $EXTRA $LDFLAG \
    $($LLC --cxxflags --ldflags $SHARED --libs core support passes target native --system-libs | \
      sed "s#/usr/lib/x86_64-linux-gnu/libz3.so#-lz3#g") \
    -fexceptions -frtti
}
if ! LINK; then
  LLD=$(command -v ld.lld || command -v lld || command -v ld.lld-19 || command -v ld.lld-18)
  [ -n "$LLD" ] || { echo "linking failed (install lld, e.g. apt install lld)"; exit 1; }
  echo "default linker rejected the LLVM archives, retrying with $LLD"
  LDFLAG="-fuse-ld=lld"
  LINK || exit 1
fi
