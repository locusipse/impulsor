#!/usr/bin/env bash
# Checks that libghostty-vt's build script configures inside a git checkout
# whose HEAD carries a release tag such as v0.2.0, the way a consumer's tagged
# release builds Impulsor as a submodule. Ghostty's build script detects its
# version from the enclosing repository unless the build passes
# -Dversion-string, and panics on a tag that is not its own version.
#
# It copies the vendored source into a throwaway repository tagged v0.2.0 and
# runs `zig build -l` with the options CMake gives the real build (read from
# <build>/ghostty-vt-zig-options.txt), which runs the build script's
# configuration step and nothing else. Skipped when the preset has no
# libghostty-vt (IMPULSOR_VT=OFF).
#
# Usage: scripts/test-ghostty-vt-tagged-checkout.sh <preset>
set -euo pipefail

preset="${1:?usage: test-ghostty-vt-tagged-checkout.sh <preset>}"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
options_file="${root}/build/${preset}/ghostty-vt-zig-options.txt"

if [[ ! -f "${options_file}" ]]; then
  echo "tagged-checkout: skipped, ${options_file} is missing (IMPULSOR_VT is off or the preset is not configured)"
  exit 0
fi

zig="" source="" deps="" options=()
while IFS= read -r line; do
  case "${line}" in
    zig=*) zig="${line#zig=}" ;;
    source=*) source="${line#source=}" ;;
    deps=*) deps="${line#deps=}" ;;
    -D*) options+=("${line}") ;;
  esac
done < "${options_file}"
if [[ -z "${zig}" || -z "${source}" || -z "${deps}" ]]; then
  echo "tagged-checkout: ${options_file} lacks the zig, source or deps line" >&2
  exit 1
fi
pinned="$(sed -n 's/^set(IMPULSOR_ZIG_VERSION "\([^"]*\)".*/\1/p' "${root}/cmake/dependencies.cmake")"
if [[ "$("${zig}" version)" != "${pinned}" ]]; then
  echo "tagged-checkout: skipped, ${zig} is not the pinned Zig ${pinned} (docs/toolchain.md)"
  exit 0
fi

scratch="$(mktemp -d "${TMPDIR:-/tmp}/impulsor-tagged-checkout.XXXXXX")"
trap 'rm -rf -- "${scratch}"' EXIT

git init -q "${scratch}/repo"
git -C "${scratch}/repo" -c user.name=test -c user.email=test@example.invalid \
  -c commit.gpgsign=false commit -q --allow-empty -m "release"
git -C "${scratch}/repo" -c tag.gpgsign=false tag v0.2.0
cp -R "${source}" "${scratch}/repo/ghostty-vt"

# Ghostty asks git about the repository around the working directory, not the
# one around build.zig, so the build runs from a directory inside the tagged
# repository, as the real build runs from the consumer's build directory.
mkdir -p "${scratch}/repo/build/work"
# A fresh Zig global cache, as the real build uses (docs/toolchain.md).
mkdir "${scratch}/zig-global"
if ! cd "${scratch}/repo/build/work" || ! ZIG_GLOBAL_CACHE_DIR="${scratch}/zig-global" "${zig}" build \
  --build-file "${scratch}/repo/ghostty-vt/build.zig" \
  --cache-dir "${scratch}/zig-cache" \
  --system "${deps}" \
  "${options[@]}" \
  -l > "${scratch}/out.txt" 2>&1; then
  cat "${scratch}/out.txt" >&2
  echo "tagged-checkout: libghostty-vt does not configure in a checkout tagged v0.2.0" >&2
  exit 1
fi
echo "tagged-checkout: libghostty-vt configures in a checkout tagged v0.2.0"
