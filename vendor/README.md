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

Check a tree with:

```sh
scripts/verify-vendor.sh <archive-url> <sha256> vendor/<name>/<hash>
```

Some packages carry a `.gitattributes` (Glaze, zstd) that would rewrite line
endings on `git add`; stage those files' exact bytes with
`git hash-object -w --no-filters` and `git update-index --cacheinfo`, as
`verify-vendor.sh` reports.

## Recorded modifications

None.
