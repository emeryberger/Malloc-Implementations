#!/usr/bin/env bash
# Builds one allocator and tests it as a replacement for the system allocator.
#
#   ci/test.sh jemalloc
#
# Submodules must already be checked out. Build output goes to build-ci/.

set -euo pipefail

name=${1:?usage: ci/test.sh allocator}
root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/build-ci/$name
mkdir -p "$out"

if [ "$(uname)" = Darwin ]; then
  ext=dylib preload=DYLD_INSERT_LIBRARIES jobs=$(sysctl -n hw.ncpu)
else
  ext=so preload=LD_PRELOAD jobs=$(nproc)
fi

cmake_build() { # source-directory [cmake options]
  local source=$1
  shift
  cmake -S "$root/allocators/$source" -B "$out" -DCMAKE_BUILD_TYPE=Release "$@"
  cmake --build "$out" -j "$jobs"
}

options=() # passed to test-allocator, to work around known bugs
linked=    # set if the library cannot be preloaded, and must be linked in

case $name in
jemalloc)
  # jemalloc's configure script cannot build elsewhere before autogen.sh.
  (cd "$root/allocators/jemalloc" && ./autogen.sh && make -j "$jobs" build_lib_shared)
  library=$root/allocators/jemalloc/lib/libjemalloc.$ext
  ;;
mimalloc)
  cmake_build mimalloc -DMI_BUILD_TESTS=OFF
  library=$out/libmimalloc.$ext
  ;;
snmalloc)
  cmake_build snmalloc -DSNMALLOC_BUILD_TESTING=OFF
  library=$out/libsnmallocshim.$ext
  # On macOS it defines malloc but does not interpose it.
  [ $ext = so ] || linked=1
  ;;
Hoard)
  cmake_build Hoard
  library=$out/libhoard.$ext
  ;;
DieHard)
  cmake_build DieHard
  library=$out/libdiehard.$ext
  # Known bug: larger alignments are not honored.
  options+=(--max-align=4096)
  # Known bug: the Linux library does not define aligned_alloc.
  [ $ext = dylib ] || options+=(--no-aligned-alloc)
  ;;
mesh)
  cmake_build mesh
  library=$out/lib/libmesh.$ext
  # Known bug: malloc(SIZE_MAX / 2) crashes instead of returning NULL.
  options+=(--no-huge)
  ;;
TLSF)
  cmake_build TLSF/TLSF-2.4.6
  ctest --test-dir "$out" --output-on-failure
  library=$out/libtlsf.$ext
  ;;
dlmalloc)
  cmake_build dlmalloc/dlmalloc286
  library=$out/libdlmalloc.$ext
  # It predates aligned_alloc, and does not protect its locks across fork.
  options+=(--no-aligned-alloc --no-fork)
  [ $ext = so ] || linked=1
  ;;
*)
  echo "unknown allocator: $name" >&2
  exit 2
  ;;
esac

# Use the real file name: that is what the loader reports.
library=$(python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$library")
[ -f "$library" ]

tester=$out/test-allocator
compile=("${CXX:-c++}" -std=c++17 -O1 -g -Wall "$root/ci/test-allocator.cpp" -o "$tester" -pthread)
if [ -n "$linked" ]; then
  # Have the tester find the library where it was built.
  install_name_tool -id "$library" "$library"
  codesign -f -s - "$library"
  "${compile[@]}" "$library"
else
  "${compile[@]}" -ldl
fi

preloaded() { # command...
  if [ -n "$linked" ]; then "$@"; else env "$preload=$library" "$@"; fi
}

echo "== $name: $library"
preloaded "$tester" "$library" ${options[@]+"${options[@]}"}

# Real programs. (macOS strips DYLD_INSERT_LIBRARIES from system binaries.)
if [ $ext = so ]; then
  preloaded python3 -c '
import json, threading
def work():
    data = [{str(i): list(range(i % 50))} for i in range(20000)]
    assert json.loads(json.dumps(data)) == data
threads = [threading.Thread(target=work) for _ in range(4)]
for t in threads: t.start()
for t in threads: t.join()'
  echo "python: ok"
  preloaded "${CXX:-c++}" -std=c++17 -O1 -c "$root/ci/test-allocator.cpp" -o "$out/compiled.o"
  echo "compiler: ok"
fi
echo "== $name passed"
