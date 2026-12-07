#!/usr/bin/env bash
# Build and run Impulsor's external CMake consumer. Pass an engine source
# path to check the consumer in a project that already adds centurion-engine.
set -euo pipefail

if [[ $# -gt 1 ]]; then
  printf 'usage: %s [centurion-engine-source]\n' "$0" >&2
  exit 2
fi

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
cmake_options=(-DBUILD_TESTING=OFF)
if [[ $# -eq 1 ]]; then
  engine="$(cd "$1" && pwd -P)"
  cmake_options=(-DBUILD_TESTING=ON "-DSESSION_TEST_ENGINE_SOURCE=$engine")
fi
scratch="$(mktemp -d "${TMPDIR:-/tmp}/impulsor-session-consumer.XXXXXX")"
trap 'rm -rf -- "$scratch"' EXIT

cp "$root/scripts/testdata/session-consumer/"{CMakeLists.txt,main.cpp} "$scratch/"
build="$scratch/build"
cmake -S "$scratch" -B "$build" -G Ninja \
  "-DCMAKE_TOOLCHAIN_FILE=$root/cmake/llvm-toolchain.cmake" \
  -DCMAKE_BUILD_TYPE=Debug "-DSESSION_TEST_IMPULSOR_SOURCE=$root" "${cmake_options[@]}"
graph="$(ninja -C "$build" -t query session_consumer)"
if [[ "$graph" == *libcenturion_engine_* ]]; then
  printf 'session consumer unexpectedly links centurion-engine\n%s\n' "$graph" >&2
  exit 1
fi
cmake --build "$build" --target session_consumer
ctest --test-dir "$build" --output-on-failure
