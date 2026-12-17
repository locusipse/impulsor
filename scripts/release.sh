#!/bin/sh
# Builds the release archive for this machine's platform: dist/impulsor_<version>_<os>_<arch>.tar.gz, with
# bin/impulsor, the licence, the README and the third-party licence notices (licenses/<package>/), and its line in
# dist/checksums.txt. On macOS the archive also carries this LLVM's libc++, libc++abi and libunwind in lib/, found
# through @executable_path/../lib, since a static C++ runtime clashes with the system's (cmake/llvm-toolchain.cmake).
# The archive's impulsor is run before the archive is written.
# Usage: scripts/release.sh [tag]
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"
say() { echo "release: $*" >&2; }

VERSION=$(sed -n '/^project(impulsor/,/)/s/.*VERSION[[:space:]]\{1,\}\([0-9][0-9.]*\).*/\1/p' CMakeLists.txt | head -n 1)
[ -n "$VERSION" ] || { say "cannot read the version from CMakeLists.txt"; exit 1; }
if [ $# -gt 0 ] && [ "$1" != "v$VERSION" ]; then say "tag $1 is not v$VERSION"; exit 1; fi
case "$(uname -s)" in Darwin) OS=darwin ;; Linux) OS=linux ;; *) say "unsupported OS $(uname -s)"; exit 1 ;; esac
case "$(uname -m)" in x86_64|amd64) ARCH=amd64 ;; aarch64|arm64) ARCH=arm64 ;; *) say "unsupported arch $(uname -m)"; exit 1 ;; esac
NAME="impulsor_${VERSION}_${OS}_${ARCH}"

cmake --preset dist >/dev/null
cmake --build --preset dist --target impulsor >/dev/null

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/$NAME/bin"
cp build/dist/bin/impulsor "$STAGE/$NAME/bin/impulsor"
cp LICENSE README.md "$STAGE/$NAME/"
# The licence notices of every third-party package linked into the binary, under licenses/<package>/.
cmake --install build/dist --prefix "$STAGE/$NAME" --component terminal-licenses >/dev/null
cmake --install build/dist --prefix "$STAGE/$NAME" --component third-party-licenses >/dev/null
# The generic session scenarios ship with the binary, for tools that supervise sessions through impulsor.
mkdir -p "$STAGE/$NAME/scenarios"
cp -R scenarios/session "$STAGE/$NAME/scenarios/session"
BIN="$STAGE/$NAME/bin/impulsor"

if [ "$OS" = darwin ]; then
  mkdir -p "$STAGE/$NAME/lib"
  LIBCXX_DIR=""
  # Every non-system library the binary loads, by its recorded path.
  for dep in $(otool -L "$BIN" | awk 'NR > 1 { print $1 }' | grep -v -e '^/usr/lib/' -e '^/System/'); do
    base=$(basename "$dep")
    cp "$dep" "$STAGE/$NAME/lib/$base"
    install_name_tool -change "$dep" "@rpath/$base" "$BIN"
    [ "$base" = libc++.1.dylib ] && LIBCXX_DIR=$(dirname "$dep")
  done
  # libc++ loads libc++abi and libunwind through @rpath: ship them too, from beside it (Homebrew keeps libunwind in
  # ../unwind).
  [ -n "$LIBCXX_DIR" ] || { say "the binary doesn't load libc++.1.dylib"; exit 1; }
  for dep in libc++abi.1.dylib libunwind.1.dylib; do
    if [ ! -f "$STAGE/$NAME/lib/$dep" ]; then
      for dir in "$LIBCXX_DIR" "$LIBCXX_DIR/../unwind"; do
        if [ -f "$dir/$dep" ]; then cp "$dir/$dep" "$STAGE/$NAME/lib/$dep"; break; fi
      done
    fi
    [ -f "$STAGE/$NAME/lib/$dep" ] || { say "cannot find $dep beside $LIBCXX_DIR"; exit 1; }
  done
  chmod u+w "$STAGE/$NAME/lib/"*.dylib
  for lib in "$STAGE/$NAME/lib/"*.dylib; do
    install_name_tool -id "@rpath/$(basename "$lib")" "$lib" 2>/dev/null
  done
  # Drop the build's rpaths to this machine's LLVM, and look beside the binary instead.
  for rpath in $(otool -l "$BIN" | awk '/cmd LC_RPATH/ { getline; getline; print $2 }'); do
    install_name_tool -delete_rpath "$rpath" "$BIN"
  done
  install_name_tool -add_rpath "@executable_path/../lib" "$BIN"
  codesign --force --sign - "$STAGE/$NAME/lib/"*.dylib "$BIN" 2>/dev/null
  if otool -L "$BIN" "$STAGE/$NAME/lib/"*.dylib | grep -q -e '/opt/homebrew' -e '/usr/local/opt'; then
    say "the archive still points into this machine's LLVM:"; otool -L "$BIN" "$STAGE/$NAME/lib/"*.dylib >&2; exit 1
  fi
fi

# The archive's own impulsor must run, with nothing from this machine's LLVM on the library path.
env -u DYLD_LIBRARY_PATH -u LD_LIBRARY_PATH "$BIN" version >/dev/null || { say "the staged impulsor doesn't run"; exit 1; }

mkdir -p dist
tar -czf "dist/${NAME}.tar.gz" -C "$STAGE" "$NAME"
if command -v sha256sum >/dev/null 2>&1; then SUM=$(sha256sum "dist/${NAME}.tar.gz" | awk '{ print $1 }')
else SUM=$(shasum -a 256 "dist/${NAME}.tar.gz" | awk '{ print $1 }'); fi
touch dist/checksums.txt
grep -v "  ${NAME}.tar.gz\$" dist/checksums.txt > dist/checksums.txt.new || true
echo "${SUM}  ${NAME}.tar.gz" >> dist/checksums.txt.new
sort -k 2 dist/checksums.txt.new > dist/checksums.txt && rm dist/checksums.txt.new
say "dist/${NAME}.tar.gz ($SUM)"
