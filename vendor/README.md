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

Check a tree with:

```sh
scripts/verify-vendor.sh <archive-url> <sha256> vendor/<name>/<hash>
```

## Recorded modifications

None.
