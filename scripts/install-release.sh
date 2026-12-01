#!/bin/sh
# Installs the release binary for this platform into the plugin's bin/ (and lib/ on macOS): the herdr plugin's
# [[build]] step (herdr-plugin.toml). It downloads the archive for herdr-plugin.toml's version and checks it against
# the release's checksums.txt; on any failure the previous install stays.
# Adapted from aorumbayev/herdr-workflows' scripts/install-release.sh (MIT).
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"
say() { echo "herdr-prompter install-release: $*" >&2; }

VERSION=$(sed -n 's/^version[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' herdr-plugin.toml | head -n 1)
[ -n "$VERSION" ] || { say "version missing from herdr-plugin.toml"; exit 1; }

case "$(uname -s | tr '[:upper:]' '[:lower:]')" in
  linux) OS=linux ;;
  darwin) OS=darwin ;;
  *) say "unsupported OS $(uname -s) (linux and darwin only)"; exit 1 ;;
esac
case "$(uname -m)" in
  x86_64|amd64) ARCH=amd64 ;;
  aarch64|arm64) ARCH=arm64 ;;
  *) say "unsupported architecture $(uname -m) (amd64 and arm64 only)"; exit 1 ;;
esac

NAME="herdr-prompter_${VERSION}_${OS}_${ARCH}"
ARCHIVE="${NAME}.tar.gz"
BASE_URL=${PROMPTER_RELEASE_BASE_URL:-"https://github.com/rdrsss/herdr-prompter/releases/download/v${VERSION}"}
command -v curl >/dev/null 2>&1 || { say "curl is required"; exit 1; }

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
curl -fsSL "${BASE_URL}/checksums.txt" -o "${WORK}/checksums.txt"
curl -fsSL "${BASE_URL}/${ARCHIVE}" -o "${WORK}/${ARCHIVE}"

WANT=$(awk -v f="$ARCHIVE" '$2 == f || $2 == ("*" f) { print tolower($1); exit }' "${WORK}/checksums.txt")
[ -n "$WANT" ] || { say "checksums.txt has no entry for ${ARCHIVE}"; exit 1; }
if command -v sha256sum >/dev/null 2>&1; then
  GOT=$(sha256sum "${WORK}/${ARCHIVE}" | awk '{ print tolower($1) }')
else
  GOT=$(shasum -a 256 "${WORK}/${ARCHIVE}" | awk '{ print tolower($1) }')
fi
[ "$GOT" = "$WANT" ] || { say "checksum mismatch for ${ARCHIVE}"; exit 1; }

tar -xzf "${WORK}/${ARCHIVE}" -C "$WORK"
[ -x "${WORK}/${NAME}/bin/prompter" ] || { say "${ARCHIVE} has no bin/prompter"; exit 1; }
"${WORK}/${NAME}/bin/prompter" version >/dev/null || { say "the downloaded prompter doesn't run here"; exit 1; }

# Replace bin/ and lib/ only once the new ones are known to work.
mkdir -p bin
if [ -d "${WORK}/${NAME}/lib" ]; then
  rm -rf lib.new && cp -R "${WORK}/${NAME}/lib" lib.new && rm -rf lib && mv lib.new lib
fi
cp "${WORK}/${NAME}/bin/prompter" "bin/.prompter.$$.tmp"
chmod 755 "bin/.prompter.$$.tmp"
mv -f "bin/.prompter.$$.tmp" bin/prompter
say "installed prompter ${VERSION} (${OS} ${ARCH})"
