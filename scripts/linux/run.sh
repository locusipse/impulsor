#!/usr/bin/env bash
# Builds and tests planar-impulsor on Linux in Docker (scripts/linux/Dockerfile).
#
# The checkout is mounted at /src. Its build/ folder is replaced by a Docker volume, so the Linux build never
# touches the host's build/<preset> trees. The commands run as an unprivileged user, started from a root shell,
# so the process table holds another user's processes, as on a developer's machine.
#
# Usage: scripts/linux/run.sh [command...]
#   default command: make test-all && make test PRESET=asan
#   e.g. scripts/linux/run.sh make test
#        scripts/linux/run.sh bash      (an interactive shell as the build user)
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
image="${PLANAR_IMPULSOR_LINUX_IMAGE:-planar-impulsor-linux}"
volume="${PLANAR_IMPULSOR_LINUX_BUILD_VOLUME:-planar-impulsor-linux-build}"

docker build --quiet --tag "${image}" "${root}/scripts/linux" >/dev/null

if [[ $# -eq 0 ]]; then
  set -- bash -c 'make test-all && make test PRESET=asan'
fi

tty=()
[[ -t 0 && -t 1 ]] && tty=(--interactive --tty)

# ASan's leak checker needs ptrace; the container's default seccomp profile allows it from kernel 4.8 on.
docker run --rm ${tty[@]+"${tty[@]}"} \
  --volume "${root}:/src" \
  --volume "${volume}:/src/build" \
  --workdir /src \
  "${image}" \
  bash -c 'chown builder:builder /src/build && exec runuser -u builder -- "$@"' run "$@"
