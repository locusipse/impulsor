# Central third-party package declarations. Vendored packages are pinned by
# archive URL and SHA256 and committed under vendor/ (see vendor/README.md).
# The policy is centurion-engine's: release archives only, never
# find_package, submodules or git sources, and never a modified vendored tree.
# The one exception is centurion-engine itself, a git submodule added in the
# top-level CMakeLists.txt until both repositories are public (docs/engine.md).

include_guard(GLOBAL)

set(CPM_SOURCE_CACHE "${PROJECT_SOURCE_DIR}/vendor" CACHE PATH "Committed third-party source cache")
# Never substitute an ambient installation for a pinned package.
set(CPM_USE_LOCAL_PACKAGES OFF CACHE BOOL "" FORCE)
set(CPM_LOCAL_PACKAGES_ONLY OFF CACHE BOOL "" FORCE)

# CPM.cmake v0.43.2, from
# https://github.com/cpm-cmake/CPM.cmake/releases/download/v0.43.2/CPM.cmake
# SHA256 49a3bef91ceb65bb66d57255e12d1ffd22abc2f6408fa9fe4534c544a2f232aa
include("${CMAKE_CURRENT_LIST_DIR}/CPM.cmake")

# Glaze: JSON parsing for the host readers. Header-only; included only in
# implementation units. The same version centurion-engine pins.
CPMAddPackage(
  NAME glaze
  VERSION 9.1.0
  URL "https://codeload.github.com/stephenberry/glaze/tar.gz/refs/tags/v9.1.0"
  URL_HASH "SHA256=55f8a675397c505f9bee6c160e1c26b0085868f185d04d7a7727531fdbff4bd4"
  SYSTEM YES
  OPTIONS
    "glaze_INSTALL OFF"
    "glaze_DEVELOPER_MODE OFF"
    "glaze_BUILD_EXAMPLES OFF")
if(NOT TARGET glaze::glaze)
  message(FATAL_ERROR "glaze::glaze was not provided by vendor/.")
endif()

# Zstandard 1.6.0: decompression of `.jsonl.zst` rollouts, which Codex writes
# once a session is old (validation report §7.5). https://github.com/facebook/zstd.
# 1.6.0 fixes CVE-2026-124851 in streaming decompression, the path used here.
# zstd's own CMake lives in build/cmake and builds the compressor, the CLI and
# threading too, so the release is vendored DOWNLOAD_ONLY and only its
# decompression sources (lib/common and lib/decompress, less the pool and
# threading units the decoder doesn't use) are compiled here as C. The x86-64
# assembly Huffman decoder is disabled so one source list serves every target;
# the legacy formats (pre-0.8 frames) are off, as they are upstream since 1.6.0.
# Upgrading zstd means checking that list again.
CPMAddPackage(
  NAME zstd
  VERSION 1.6.0
  URL "https://github.com/facebook/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz"
  URL_HASH "SHA256=2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8"
  DOWNLOAD_ONLY YES
  EXCLUDE_FROM_ALL YES
  SYSTEM YES)
if(zstd_ADDED)
  set(_hp_zstd_sources
      common/debug.c common/entropy_common.c common/error_private.c common/fse_decompress.c common/xxhash.c
      common/zstd_common.c decompress/huf_decompress.c decompress/zstd_ddict.c decompress/zstd_decompress.c
      decompress/zstd_decompress_block.c)
  list(TRANSFORM _hp_zstd_sources PREPEND "${zstd_SOURCE_DIR}/lib/")
  add_library(planar_impulsor_zstd STATIC ${_hp_zstd_sources})
  set_target_properties(planar_impulsor_zstd PROPERTIES C_STANDARD 11 C_EXTENSIONS OFF)
  target_compile_definitions(planar_impulsor_zstd PRIVATE ZSTD_DISABLE_ASM=1 ZSTD_LEGACY_SUPPORT=0 XXH_NAMESPACE=ZSTD_)
  # Third-party code: its warnings are upstream's to fix.
  target_compile_options(planar_impulsor_zstd PRIVATE -w)
  target_include_directories(planar_impulsor_zstd SYSTEM PUBLIC "${zstd_SOURCE_DIR}/lib")
  add_library(zstd::zstd ALIAS planar_impulsor_zstd)
endif()
if(NOT TARGET zstd::zstd)
  message(FATAL_ERROR "zstd::zstd was not provided by vendor/.")
endif()

# FTXUI: the terminal UI of `impulsor view` (design 3.10; the owner chose FTXUI over a Rust viewer).
CPMAddPackage(
  NAME ftxui
  VERSION 7.0.3
  URL "https://codeload.github.com/ArthurSonzogni/FTXUI/tar.gz/refs/tags/v7.0.3"
  URL_HASH "SHA256=e7c62ffe19009759821b4f0f8df7f2a6fb83784c3a9f1477d81f56d3ee723c88"
  EXCLUDE_FROM_ALL YES
  SYSTEM YES
  OPTIONS
    "FTXUI_ENABLE_INSTALL OFF"
    "FTXUI_QUIET ON"
    "FTXUI_BUILD_EXAMPLES OFF"
    "FTXUI_BUILD_TESTS OFF"
    "FTXUI_BUILD_DOCS OFF")
if(NOT TARGET ftxui::component)
  message(FATAL_ERROR "ftxui::component was not provided by vendor/.")
endif()

if(BUILD_TESTING)
  CPMAddPackage(
    NAME Catch2
    VERSION 3.16.1
    URL "https://codeload.github.com/catchorg/Catch2/tar.gz/refs/tags/v3.16.1"
    URL_HASH "SHA256=d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d"
    SYSTEM YES
    OPTIONS
      "CATCH_INSTALL_DOCS OFF"
      "CATCH_INSTALL_EXTRAS OFF"
      "CATCH_DEVELOPMENT_BUILD OFF")
  if(NOT TARGET Catch2::Catch2WithMain)
    message(FATAL_ERROR "BUILD_TESTING is ON but Catch2::Catch2WithMain was not provided by vendor/.")
  endif()
  list(APPEND CMAKE_MODULE_PATH "${Catch2_SOURCE_DIR}/extras")
  include(Catch)
endif()
