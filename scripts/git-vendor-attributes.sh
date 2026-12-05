#!/usr/bin/env bash
# Stops Git from converting line endings under vendor/ in this clone.
#
# Some vendored packages ship their own .gitattributes. zstd's sets
# `eol=crlf` on its Visual Studio files, which are already stored with CRLF,
# so `git status` lists them as modified although the committed bytes are the
# archive's. A root .gitattributes can't override a nested one, so the rule
# goes in the clone's own info/attributes, which takes precedence over every
# .gitattributes file. It is shared by all worktrees of the clone.
#
# Idempotent. Outside a Git checkout, such as a release archive, it does
# nothing. Usage: scripts/git-vendor-attributes.sh
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
rule='vendor/** -text'

common="$(git -C "${root}" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" || exit 0
attributes="${common}/info/attributes"

if [[ -f "${attributes}" ]] && grep -qxF "${rule}" "${attributes}"; then
  exit 0
fi

mkdir -p "${common}/info"
printf '%s\n' "${rule}" >> "${attributes}"
# Refresh the index so files Git flagged under the old rule show as unchanged.
# It exits non-zero when other files really are modified; that's not an error here.
git -C "${root}" update-index -q --really-refresh >/dev/null 2>&1 || true
echo "git-vendor-attributes: added '${rule}' to ${attributes}"
