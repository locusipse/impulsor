#!/bin/sh
# Checks that herdr-plugin.toml's version is the project's version (CMakeLists.txt), and, given a tag, that the tag
# is v<version>. A release whose manifest names another version would install the wrong archive.
# Usage: scripts/check-manifest-version.sh [tag]
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
manifest=$(sed -n 's/^version[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$ROOT/herdr-plugin.toml" | head -n 1)
project=$(sed -n '/^project(herdr_prompter/,/)/s/.*VERSION[[:space:]]\{1,\}\([0-9][0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt" | head -n 1)
if [ -z "$manifest" ] || [ -z "$project" ]; then
  echo "manifest-version: cannot read the versions (manifest '$manifest', project '$project')" >&2
  exit 1
fi
if [ "$manifest" != "$project" ]; then
  echo "manifest-version: herdr-plugin.toml says $manifest but CMakeLists.txt says $project" >&2
  exit 1
fi
if [ $# -gt 0 ] && [ "$1" != "v$project" ]; then
  echo "manifest-version: tag $1 is not v$project" >&2
  exit 1
fi
echo "manifest-version: $manifest"
