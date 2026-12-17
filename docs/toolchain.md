# Toolchain

Validated configuration. impulsor follows
[centurion-engine's toolchain](https://github.com/locusipse/centurion-engine/blob/main/docs/toolchain.md)
(CMake, LLVM and libc++, Ninja, Doxygen) and adds Zig, which builds
libghostty-vt. Re-check the affected presets when upgrading any of them, and
record the new versions here.

| Component | Version | Validated |
|---|---|---|
| CMake | 4.5.1 | 2026-12-07, macOS 26.5 arm64 |
| LLVM / clang / libc++ | 23.1.7 (Homebrew) | 2026-12-07, macOS 26.5 arm64 |
| Ninja | 1.13.2 | 2026-12-07 |
| Doxygen | 1.18.0 | 2026-12-07 |
| Zig | 0.17.1, exactly | 2026-12-07, macOS 26.5 arm64 |

CMake 4.5 or newer, LLVM clang 23 or newer with its own libc++, Ninja and
Doxygen are required as in centurion-engine's document. There is no hosted
CI: the local gates (`make test-all`, `make test PRESET=asan`) are the check.

```sh
brew install llvm cmake ninja doxygen zig
```

Homebrew installs its current Zig, which may not be 0.17.1. Check with
`zig version`; if it differs, download the 0.17.1 archive for your platform
from [ziglang.org/download](https://ziglang.org/download/), unpack it, and
configure with `-DIMPULSOR_ZIG=/path/to/zig-0.17.1/zig`.

## Zig and libghostty-vt

impulsor's own terminal backend emulates the terminal with
[libghostty-vt](https://github.com/ghostty-org/ghostty) 1.0.2, which is written
in Zig. The source and dependency release archives are vendored
(`vendor/ghostty_vt/`, `vendor/ghostty_vt_deps/`, see
[vendor/README.md](../vendor/README.md)), and CMake builds the static library
with Zig at configure and build time. Nothing is fetched and nothing is written
under `vendor/`.

- **Zig 0.17.1, exactly.** It is the maintainers' pin, accepted on 2026-12-07.
  Configure
  fails with a message pointing here on any other version, so a Homebrew
  upgrade of Zig breaks configure until the pin (`IMPULSOR_ZIG_VERSION` in
  [cmake/dependencies.cmake](../cmake/dependencies.cmake)) is moved in a change
  of its own, with the presets re-run. Tested on macOS 26.5 arm64 only.
  `-DIMPULSOR_ZIG=/path/to/zig` selects a Zig that is not first on `PATH`.
- **`IMPULSOR_VT`** switches the backend's layers on: the pseudo-terminal, the
  libghostty-vt wrapper, the recorder and the local host. It defaults to ON on
  macOS and OFF elsewhere. Linux follows macOS later, so the Docker run
  ([scripts/linux/README.md](../scripts/linux/README.md)) builds without Zig
  and verifies none of these layers. With it OFF the local backend is not
  built.
- **Fresh cache for every build.** Zig 0.17 can crash on a reused global
  cache, so the build recreates `build/<preset>/_deps/ghostty-vt/zig-global`
  before each run of Zig and passes `--system` with the vendored dependency
  tree, so the build works offline. All build output goes to
  `build/<preset>/_deps/ghostty-vt/`.
- **Its version is passed, not detected.** Ghostty's build script otherwise
  asks git for the version of the repository around the working directory,
  which is Impulsor's, or a consumer's that has it as a submodule, and panics
  when that checkout is tagged with anything but Ghostty's own version (a
  consumer's `v0.2.0`). CMake reads `.version` from the vendored
  `build.zig.zon` and passes it as `-Dversion-string`; `LIB_VERSION` already
  fixes the library's version. `scripts/test-ghostty-vt-tagged-checkout.sh`
  (run by `make test`, about a minute) configures the build inside a checkout
  tagged `v0.2.0`.
- **Cost.** About 2 minutes cold per preset (`debug`, `asan`, `tsan` and
  `release` each build their own copy), and nothing on a rebuild that changes
  neither `build.zig` nor `LIB_VERSION`. `make clean` removes it.
- **Optimised, not instrumented.** The library is built `ReleaseFast` for the
  baseline CPU, with SIMD on (upstream's default). The sanitizers instrument
  first-party code only, so ASan and TSan do not see inside libghostty-vt.
  The archive has no undefined libc++ symbols (`nm -u` shows none of
  `__ZNSt`); if a Zig or library upgrade changes that, the recorded fallback
  is `-Dsimd=false`, with the reason written here.
- **A Ghostty.app install does not provide the library.** The application is
  not libghostty-vt, and no installed copy is ever used in place of the pinned
  one.
- **Distribution builds need Zig too.** The `dist` preset links the library
  into the release binary, so `scripts/release.sh` needs the same Zig, and the
  archive must carry the notices of the libraries linked in
  (`scripts/release.sh` installs them; [vendor/README.md](../vendor/README.md#licence-notices-in-release-archives)
  lists them).

## Building the session library in a consumer

An external CMake project can add the Impulsor source tree under its own
LLVM toolchain. Set `IMPULSOR_LIBRARY_ONLY=ON` and `IMPULSOR_VT=ON` before
adding the subdirectory, then link `impulsor::session_library`.

```cmake
set(IMPULSOR_LIBRARY_ONLY ON)
set(IMPULSOR_VT ON)
add_subdirectory(extern/impulsor EXCLUDE_FROM_ALL SYSTEM)
target_link_libraries(my_target PRIVATE impulsor::session_library)
set_target_properties(my_target PROPERTIES CXX_EXTENSIONS OFF)
```

The target exposes `impulsor.session`, `impulsor.session.local` and
`impulsor.session.recording` for macOS arm64. In this mode Impulsor skips its
engine submodule, CLI, and own test targets. The parent must provide a C++26
toolchain with `import std` and use the standard C++ dialect for its importing
target. If it already provides Glaze, its `glaze::glaze`
target must come from the matching CPM pin. With `EXCLUDE_FROM_ALL`, CMake
skips Impulsor's install rules when installing the parent. A consumer
distributing the linked library installs the notices from Impulsor's binary
directory. [CMake `EXCLUDE_FROM_ALL`](https://cmake.org/cmake/help/latest/prop_dir/EXCLUDE_FROM_ALL.html)

```sh
cmake --install build/extern/impulsor --component terminal-licenses --prefix /path/to/package
```

Run `scripts/test-session-consumer.sh` for a standalone consumer probe. Pass
a centurion-engine source path to run the probe with the engine configured
before Impulsor. Each probe starts a scripted terminal command, records its
output and replays it.

## Building

```sh
make test-all                 # debug: build, unit tests, discovery, fmt-check, doc-lint
make test PRESET=asan         # ASan + UBSan
make test PRESET=tsan         # TSan
make build PRESET=release
make help
```

Each preset configures into `build/<preset>`. Run `make configure` after
changing presets, and use a fresh build directory after switching compilers.
The configure log shows `Zig 0.17.1 (...) builds libghostty-vt`, and the
count of engine-free targets checked.
