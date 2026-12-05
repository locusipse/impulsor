# vendor/

Third-party source trees, committed so the project configures and builds
offline once the toolchain is installed. CPM uses this directory as
`CPM_SOURCE_CACHE` and reads pinned declarations from
[cmake/dependencies.cmake](../cmake/dependencies.cmake). The rules are
centurion-engine's (its `vendor/README.md`): every tree is byte-for-byte its
pinned archive, and nothing here is ever modified.

| Directory | Package | Source archive |
|---|---|---|
| `glaze/30c4/` | Glaze 9.1.0 | `https://codeload.github.com/stephenberry/glaze/tar.gz/refs/tags/v9.1.0` |
| `catch2/2535/` | Catch2 3.16.1 | `https://codeload.github.com/catchorg/Catch2/tar.gz/refs/tags/v3.16.1` |
| `zstd/fb4c/` | Zstandard 1.6.0 | `https://github.com/facebook/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz` |
| `ftxui/9266/` | FTXUI 7.0.3 (MIT) | `https://codeload.github.com/ArthurSonzogni/FTXUI/tar.gz/refs/tags/v7.0.3` |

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

## Recorded modifications

None.
