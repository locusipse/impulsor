# vendor/

Third-party source trees, committed so the project configures and builds
offline once the toolchain is installed. CPM uses this directory as
`CPM_SOURCE_CACHE` and reads pinned declarations from
[cmake/dependencies.cmake](../cmake/dependencies.cmake). The rules are
centurion-engine's (its `vendor/README.md`): every tree is byte-for-byte its
pinned archive, and nothing here is ever modified.

| Directory | Package | Licence | Source archive |
|---|---|---|---|
| `glaze/30c4/` | Glaze 9.1.0 | MIT | `https://codeload.github.com/stephenberry/glaze/tar.gz/refs/tags/v9.1.0` |
| `catch2/2535/` | Catch2 3.16.1 (tests only) | BSL-1.0 | `https://codeload.github.com/catchorg/Catch2/tar.gz/refs/tags/v3.16.1` |
| `zstd/fb4c/` | Zstandard 1.6.0 | BSD-3-Clause or GPL-2.0 | `https://github.com/facebook/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz` |
| `ftxui/9266/` | FTXUI 7.0.3 | MIT | `https://codeload.github.com/ArthurSonzogni/FTXUI/tar.gz/refs/tags/v7.0.3` |
| `ghostty_vt/f52a/` | libghostty-vt 1.0.2, source | MIT | `https://release.files.ghostty.org/libghostty-vt/1.0.2/libghostty-vt-1.0.2.tar.gz` |
| `ghostty_vt_deps/f7d9/` | libghostty-vt 1.0.2, the dependency packages its Zig build reads with `--system` | See [libghostty-vt](#libghostty-vt) | `https://release.files.ghostty.org/libghostty-vt/1.0.2/libghostty-vt-1.0.2-deps.tar.gz` |

## Licence notices in release archives

`bin/impulsor` links these packages and, through the engine submodule
(`extern/centurion-engine/vendor/`), Lua (MIT), SQLite (public domain), RE2
(BSD-3-Clause), Abseil (Apache-2.0), Botan (BSD-2-Clause), Quill (MIT), CLI11
(BSD-3-Clause) and uuidv7-h (Apache-2.0). Catch2 is linked into the tests
only. `scripts/release.sh` installs every linked package's notices into the
archive under `licenses/<package>/`: the install component
`third-party-licenses` ([cmake/licenses.cmake](../cmake/licenses.cmake)) for
the packages above and `terminal-licenses` for libghostty-vt, its
dependencies and Zig, whose standard library is compiled into it
([cmake/zig-license.cmake](../cmake/zig-license.cmake)). On macOS
`third-party-licenses` also holds LLVM's licence, for the runtime libraries in
`lib/`. Configure fails when a notice file is missing. List what a
release carries with:

```sh
cmake --install build/<preset> --prefix /tmp/notices --component third-party-licenses
cmake --install build/<preset> --prefix /tmp/notices --component terminal-licenses
```

Check a tree with:

```sh
scripts/verify-vendor.sh <archive-url> <sha256> vendor/<name>/<hash>
```

Some packages carry a `.gitattributes` (Glaze, zstd) that would rewrite line
endings on `git add`; stage those files' exact bytes with
`git hash-object -w --no-filters` and `git update-index --cacheinfo`, as
`verify-vendor.sh` reports. Stage a symlink from its link text
(`printf '%s' "$(readlink <link>)" | git hash-object -w --stdin`), never with
`hash-object <link>`, which reads the target's contents.

zstd's `.gitattributes` forces `eol=crlf` on its Visual Studio files, so
`git status` lists those files as modified although the committed bytes are
the archive's. A root `.gitattributes` can't override a nested one, so the
rule `vendor/** -text` goes in each clone's `.git/info/attributes`.
`make configure`, and any target that configures first, adds it through
[scripts/git-vendor-attributes.sh](../scripts/git-vendor-attributes.sh); run
`make git-setup` to add it without configuring.

## libghostty-vt

Both trees are release archives, never GitHub's tag archive (it lacks
`LIB_VERSION`). They are declared `DOWNLOAD_ONLY` and never `add_subdirectory`'d:
[cmake/dependencies.cmake](../cmake/dependencies.cmake) builds the static
library with Zig 0.17.1 into `build/<preset>/_deps/ghostty-vt/`
([docs/toolchain.md](../docs/toolchain.md)). The archives' own `.gitignore`
files hide `.zig-cache/` and `zig-out/`, so check that a build wrote nothing
here with `git status --porcelain --ignored vendor/`; only the ignored CPM `*.lock`
files may show. Verify the trees with:

```sh
scripts/verify-vendor.sh https://release.files.ghostty.org/libghostty-vt/1.0.2/libghostty-vt-1.0.2.tar.gz \
  1dcafa8a3357f3a6bbf4f2696e61de611400c5469518716793dfffd35f008b3e vendor/ghostty_vt/f52a
scripts/verify-vendor.sh https://release.files.ghostty.org/libghostty-vt/1.0.2/libghostty-vt-1.0.2-deps.tar.gz \
  c56156dbea82fdf71f13bf0d704cdf4393b6a04208d7f9691e0d7f60c7f9ca4d vendor/ghostty_vt_deps/f7d9
```

Provenance, checked on 2026-12-07 with each archive in its own empty
directory:

- The SHA256 of each archive equals the value pinned above and the line in the
  release's `SHA256SUMS`.
- `minisign` was not installed. The signatures of `SHA256SUMS` and of both
  archives (`.minisig`, prehashed `ED` algorithm) were verified with OpenSSL's
  Ed25519 against the release key
  `RWQlAjJC23149WL2sEpT/l0QKy7hMIFhYdQOFy0Z7z7PbneUgvlsnYcV`, including the
  trusted-comment signature: all three verified, and a signature checked
  against the wrong file failed. `minisign -V` would be the independent
  confirmation.

Licences: libghostty-vt is MIT. `deps/libghostty-vt-third-party.json` in the
source tree lists the rest: highway (Apache-2.0 OR BSD-3-Clause), simdutf
(Apache-2.0 OR MIT), uucode (MIT AND Unicode-3.0), wuffs (Apache-2.0 OR MIT) and
translate_c (MIT) are marked linked; aro (MIT AND Unicode-3.0) is used at build
time only. A release archive that links the library has to ship these notices;
`scripts/release.sh` installs them ([docs/toolchain.md](../docs/toolchain.md)).
The uucode package omits two notices listed in its licence. The release
bundles those files from the corresponding [upstream
revision](https://github.com/jacobsandlund/uucode/tree/1fb73433bba5d93366c57f23ff2e9d7939746500/licenses).

## Recorded modifications

None.
