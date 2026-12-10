# Building and testing on Linux

There is no hosted CI, so Linux is checked locally in Docker. The
[Dockerfile](Dockerfile) holds the toolchain the build expects
([cmake/llvm-toolchain.cmake](../../cmake/llvm-toolchain.cmake)):

- LLVM 23 from [apt.llvm.org](https://apt.llvm.org): clang, libc++ with its
  `std` module, clang-format and clang-tidy, all from `/usr/lib/llvm-23`,
  which `LLVM_ROOT` points the toolchain file at;
- CMake 4.5.1 from Kitware's release archive, checked against its SHA-256
  list (Debian's CMake is older than the presets need);
- Ninja, Make, and Debian's Doxygen (1.9.8, which ignores `HIDE_UNDOC_NAMESPACES`)
  with Graphviz: without `dot` it crashes.

The image is Debian trixie, for the host's architecture (arm64 under Docker
Desktop on Apple silicon).

## What it checks

`IMPULSOR_VT` is OFF on Linux ([ADR 0009](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0009-session-interface-and-local-backend.md),
[docs/toolchain.md](../../docs/toolchain.md)): the image has no Zig, and the
pseudo-terminal, libghostty-vt, recorder and local-host layers are built only
on macOS for now. This run builds and tests everything else, and verifies
nothing of step 2's local backend until Linux follows.

## Running

```sh
scripts/linux/run.sh                      # make test-all && make test PRESET=asan
scripts/linux/run.sh make test            # any command, from the checkout's root
scripts/linux/run.sh bash                 # a shell
```

[run.sh](run.sh) builds the image when it changed, mounts the checkout at
`/src`, and puts a Docker volume (`impulsor-linux-build`) over
`build/`, so the Linux trees never mix with the host's `build/<preset>`.
Remove the volume to start clean: `docker volume rm impulsor-linux-build`.

The command runs as an unprivileged user (`builder`, uid 1000) started from a
root shell. The process table then holds another user's processes, as on a
developer's machine, which the Linux process-table tests rely on
([machine.t.cpp](../../src/host/machine/machine.t.cpp)).

Format sources on the host (`make fmt`): files written from the container
would belong to the container's user.
