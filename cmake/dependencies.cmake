# Central third-party package declarations. Vendored packages are pinned by
# archive URL and SHA256 and committed under vendor/ (see vendor/README.md).
# The policy is centurion-engine's: release archives only, never
# find_package, submodules or git sources, and never a modified vendored tree.
# The one exception is centurion-engine itself, a git submodule added in the
# top-level CMakeLists.txt until both repositories are public (docs/engine.md).

include_guard(GLOBAL)

# Keep dependency overrides in the child scope when a consumer configures this library.
# Its CPM cache may already point at a different repository's source tree.
if(IMPULSOR_LIBRARY_ONLY)
  set(CPM_SOURCE_CACHE "${PROJECT_SOURCE_DIR}/vendor")
  set(CPM_USE_LOCAL_PACKAGES OFF)
  set(CPM_LOCAL_PACKAGES_ONLY OFF)
else()
  set(CPM_SOURCE_CACHE "${PROJECT_SOURCE_DIR}/vendor" CACHE PATH "Committed third-party source cache")
  # Never substitute an ambient installation for a pinned package.
  set(CPM_USE_LOCAL_PACKAGES OFF CACHE BOOL "" FORCE)
  set(CPM_LOCAL_PACKAGES_ONLY OFF CACHE BOOL "" FORCE)
endif()

# CPM.cmake v0.43.2, from
# https://github.com/cpm-cmake/CPM.cmake/releases/download/v0.43.2/CPM.cmake
# SHA256 49a3bef91ceb65bb66d57255e12d1ffd22abc2f6408fa9fe4534c544a2f232aa
include("${CMAKE_CURRENT_LIST_DIR}/CPM.cmake")

# Glaze: JSON parsing for the host readers. Header-only; included only in
# implementation units. The same version centurion-engine pins.
set(_impulsor_glaze_version 9.1.0)
if(IMPULSOR_LIBRARY_ONLY AND TARGET glaze::glaze)
  CPMGetPackageVersion(glaze _impulsor_existing_glaze_version)
  if(NOT "glaze" IN_LIST CPM_PACKAGES OR NOT _impulsor_existing_glaze_version STREQUAL _impulsor_glaze_version)
    message(FATAL_ERROR "The consumer's glaze::glaze must be registered with CPM at ${_impulsor_glaze_version}; "
      "got '${_impulsor_existing_glaze_version}'.")
  endif()
  get_target_property(_impulsor_reused_glaze_target glaze::glaze ALIASED_TARGET)
  if(NOT _impulsor_reused_glaze_target)
    message(FATAL_ERROR "The consumer's glaze::glaze must alias the CPM Glaze library.")
  endif()
  get_target_property(_impulsor_reused_glaze_source "${_impulsor_reused_glaze_target}" SOURCE_DIR)
  if(NOT _impulsor_reused_glaze_source STREQUAL CPM_PACKAGE_glaze_SOURCE_DIR)
    message(FATAL_ERROR "The consumer's glaze::glaze does not come from CPM's registered Glaze source.")
  endif()
else()
  CPMAddPackage(
    NAME glaze
    VERSION "${_impulsor_glaze_version}"
    URL "https://codeload.github.com/stephenberry/glaze/tar.gz/refs/tags/v9.1.0"
    URL_HASH "SHA256=55f8a675397c505f9bee6c160e1c26b0085868f185d04d7a7727531fdbff4bd4"
    SYSTEM YES
    OPTIONS
      "glaze_INSTALL OFF"
      "glaze_DEVELOPER_MODE OFF"
      "glaze_BUILD_EXAMPLES OFF")
endif()
if(NOT TARGET glaze::glaze)
  message(FATAL_ERROR "glaze::glaze was not provided by vendor/.")
endif()

if(NOT IMPULSOR_LIBRARY_ONLY)
  # Zstandard 1.6.0: decompression of `.jsonl.zst` rollouts, which Codex writes
  # once a session is old. https://github.com/facebook/zstd.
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
    add_library(impulsor_zstd STATIC ${_hp_zstd_sources})
    set_target_properties(impulsor_zstd PROPERTIES C_STANDARD 11 C_EXTENSIONS OFF)
    target_compile_definitions(impulsor_zstd PRIVATE ZSTD_DISABLE_ASM=1 ZSTD_LEGACY_SUPPORT=0 XXH_NAMESPACE=ZSTD_)
    # Third-party code: its warnings are upstream's to fix.
    target_compile_options(impulsor_zstd PRIVATE -w)
    target_include_directories(impulsor_zstd SYSTEM PUBLIC "${zstd_SOURCE_DIR}/lib")
    add_library(zstd::zstd ALIAS impulsor_zstd)
  endif()
  if(NOT TARGET zstd::zstd)
    message(FATAL_ERROR "zstd::zstd was not provided by vendor/.")
  endif()

  # FTXUI: the terminal UI of `impulsor view` (chosen over a Rust viewer).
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
endif()

# libghostty-vt 1.0.2: the terminal emulation of impulsor's own backend. It is written in Zig,
# so it is built here with the pinned Zig from two vendored release archives: the source and the dependency
# packages the build fetches (`zig build --system`). GitHub's tag archive is never used (it lacks LIB_VERSION).
# Both archives are DOWNLOAD_ONLY and never add_subdirectory'd: the custom command below builds into
# ${PROJECT_BINARY_DIR}/_deps/ghostty-vt and nothing is written under vendor/. macOS only for now: Linux follows
# (docs/toolchain.md).
if(APPLE)
  set(_hp_vt_default ON)
else()
  set(_hp_vt_default OFF)
endif()
option(IMPULSOR_VT "Build impulsor's own terminal backend on libghostty-vt (needs Zig, see docs/toolchain.md)"
  ${_hp_vt_default})
set(IMPULSOR_ZIG_VERSION "0.17.1" CACHE STRING "The exact Zig version libghostty-vt is built with")

if(IMPULSOR_LIBRARY_ONLY AND NOT IMPULSOR_VT)
  message(FATAL_ERROR "IMPULSOR_LIBRARY_ONLY requires IMPULSOR_VT=ON for the local session library.")
endif()

if(IMPULSOR_VT)
  if(TARGET ghostty::vt)
    message(FATAL_ERROR "Impulsor builds its own pinned libghostty-vt; the consumer already defines ghostty::vt.")
  endif()
  find_program(IMPULSOR_ZIG zig DOC "Zig compiler, exactly IMPULSOR_ZIG_VERSION")
  if(NOT IMPULSOR_ZIG)
    message(FATAL_ERROR
      "IMPULSOR_VT is ON but zig was not found. Install Zig ${IMPULSOR_ZIG_VERSION} (docs/toolchain.md), "
      "or configure with -DIMPULSOR_VT=OFF.")
  endif()
  execute_process(COMMAND "${IMPULSOR_ZIG}" version
    OUTPUT_VARIABLE _hp_zig_version OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _hp_zig_result)
  if(NOT _hp_zig_result EQUAL 0 OR NOT _hp_zig_version STREQUAL IMPULSOR_ZIG_VERSION)
    message(FATAL_ERROR
      "libghostty-vt is built with Zig ${IMPULSOR_ZIG_VERSION} exactly; ${IMPULSOR_ZIG} is '${_hp_zig_version}'. "
      "See docs/toolchain.md.")
  endif()
  message(STATUS "Zig ${_hp_zig_version} (${IMPULSOR_ZIG}) builds libghostty-vt")

  CPMAddPackage(
    NAME ghostty_vt
    VERSION 1.0.2
    URL "https://release.files.ghostty.org/libghostty-vt/1.0.2/libghostty-vt-1.0.2.tar.gz"
    URL_HASH "SHA256=1dcafa8a3357f3a6bbf4f2696e61de611400c5469518716793dfffd35f008b3e"
    DOWNLOAD_ONLY YES
    EXCLUDE_FROM_ALL YES
    SYSTEM YES)
  CPMAddPackage(
    NAME ghostty_vt_deps
    VERSION 1.0.2
    URL "https://release.files.ghostty.org/libghostty-vt/1.0.2/libghostty-vt-1.0.2-deps.tar.gz"
    URL_HASH "SHA256=c56156dbea82fdf71f13bf0d704cdf4393b6a04208d7f9691e0d7f60c7f9ca4d"
    DOWNLOAD_ONLY YES
    EXCLUDE_FROM_ALL YES
    SYSTEM YES)
  if(NOT ghostty_vt_SOURCE_DIR OR NOT ghostty_vt_deps_SOURCE_DIR)
    message(FATAL_ERROR "libghostty-vt was not provided by vendor/.")
  endif()

  if(IMPULSOR_LIBRARY_ONLY)
    set(_impulsor_vendor_dir "${PROJECT_SOURCE_DIR}/vendor")
    cmake_path(IS_PREFIX _impulsor_vendor_dir "${ghostty_vt_SOURCE_DIR}" NORMALIZE _impulsor_vt_vendored)
    cmake_path(IS_PREFIX _impulsor_vendor_dir "${ghostty_vt_deps_SOURCE_DIR}" NORMALIZE _impulsor_vt_deps_vendored)
    if(NOT _impulsor_vt_vendored OR NOT _impulsor_vt_deps_vendored)
      message(FATAL_ERROR "The consumer already configured Ghostty packages outside Impulsor's pinned vendor trees.")
    endif()
  endif()

  set(_hp_vt_root "${PROJECT_BINARY_DIR}/_deps/ghostty-vt")
  set(_hp_vt_lib "${_hp_vt_root}/lib/libghostty-vt.a")
  file(MAKE_DIRECTORY "${_hp_vt_root}-work")
  # Ghostty's build script detects its app version from git when -Dversion-string is absent. The vendored
  # source is no repository of its own, so git finds the enclosing one: Impulsor, or a consumer that has it as
  # a submodule. A tag on that repository's HEAD, such as the consumer's v0.2.0, then panics ("tagged releases
  # must be in vX.Y.Z format matching build.zig"). The version is therefore passed from the vendored
  # build.zig.zon, which skips git detection. The libghostty-vt version needs no option: the LIB_VERSION file in
  # the release archive is used as is, before git is asked.
  set(_hp_vt_zon "${ghostty_vt_SOURCE_DIR}/build.zig.zon")
  file(STRINGS "${_hp_vt_zon}" _hp_vt_version_line REGEX "^[ \t]*\\.version = \"[^\"]+\"" LIMIT_COUNT 1)
  if(NOT _hp_vt_version_line MATCHES "\\.version = \"([^\"]+)\"")
    message(FATAL_ERROR "No .version = \"...\" field in ${_hp_vt_zon}; libghostty-vt cannot be given its version.")
  endif()
  set(_hp_vt_version "${CMAKE_MATCH_1}")
  # The -D options of the libghostty-vt build, one place for the build below and for
  # scripts/test-ghostty-vt-tagged-checkout.sh, which reads them from the file written here.
  set(_hp_vt_zig_options -Doptimize=ReleaseFast -Dcpu=baseline "-Dversion-string=${_hp_vt_version}")
  list(JOIN _hp_vt_zig_options "\n" _hp_vt_zig_options_lines)
  file(WRITE "${PROJECT_BINARY_DIR}/ghostty-vt-zig-options.txt"
    "zig=${IMPULSOR_ZIG}\nsource=${ghostty_vt_SOURCE_DIR}\ndeps=${ghostty_vt_deps_SOURCE_DIR}\n${_hp_vt_zig_options_lines}\n")
  # Zig 0.17 can crash on a reused global cache, so the cache is recreated for every build (docs/toolchain.md).
  # SIMD stays on, upstream's default; the archive must carry no libc++ symbols (docs/toolchain.md).
  add_custom_command(
    OUTPUT "${_hp_vt_lib}"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_hp_vt_root}/zig-global"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_hp_vt_root}/zig-global"
    COMMAND "${CMAKE_COMMAND}" -E env "ZIG_GLOBAL_CACHE_DIR=${_hp_vt_root}/zig-global"
      "${IMPULSOR_ZIG}" build
      --build-file "${ghostty_vt_SOURCE_DIR}/build.zig"
      --prefix "${_hp_vt_root}"
      --cache-dir "${_hp_vt_root}/zig-cache"
      --system "${ghostty_vt_deps_SOURCE_DIR}"
      ${_hp_vt_zig_options}
    WORKING_DIRECTORY "${_hp_vt_root}-work"
    DEPENDS "${ghostty_vt_SOURCE_DIR}/build.zig" "${_hp_vt_zon}" "${ghostty_vt_SOURCE_DIR}/LIB_VERSION"
    COMMENT "Building libghostty-vt with Zig ${_hp_zig_version} (ReleaseFast)"
    VERBATIM)
  add_custom_target(impulsor_ghostty_vt_build DEPENDS "${_hp_vt_lib}")
  add_library(ghostty::vt STATIC IMPORTED GLOBAL)
  set_target_properties(ghostty::vt PROPERTIES
    IMPORTED_LOCATION "${_hp_vt_lib}"
    INTERFACE_INCLUDE_DIRECTORIES "${ghostty_vt_SOURCE_DIR}/include"
    INTERFACE_COMPILE_DEFINITIONS GHOSTTY_STATIC)
  add_dependencies(ghostty::vt impulsor_ghostty_vt_build)
  if(NOT TARGET ghostty::vt)
    message(FATAL_ERROR "ghostty::vt was not provided.")
  endif()

  # The release script installs this component alongside the statically linked emulator.
  set(_hp_vt_manifest "${ghostty_vt_SOURCE_DIR}/deps/libghostty-vt-third-party.json")
  set(_hp_vt_licenses "licenses/libghostty-vt")
  install(FILES "${ghostty_vt_SOURCE_DIR}/LICENSE" "${_hp_vt_manifest}"
    DESTINATION "${_hp_vt_licenses}" COMPONENT terminal-licenses)
  file(READ "${_hp_vt_manifest}" _hp_vt_packages)
  string(JSON _hp_vt_last LENGTH "${_hp_vt_packages}" third_party)
  math(EXPR _hp_vt_last "${_hp_vt_last} - 1")
  foreach(_hp_vt_index RANGE ${_hp_vt_last})
    string(JSON _hp_vt_package GET "${_hp_vt_packages}" third_party ${_hp_vt_index})
    string(JSON _hp_vt_name GET "${_hp_vt_package}" name)
    string(JSON _hp_vt_kind GET "${_hp_vt_package}" kind)
    if(_hp_vt_kind STREQUAL "vendored")
      string(JSON _hp_vt_path GET "${_hp_vt_package}" path)
      set(_hp_vt_dir "${ghostty_vt_SOURCE_DIR}/${_hp_vt_path}")
    else()
      string(JSON _hp_vt_hash GET "${_hp_vt_package}" hash)
      set(_hp_vt_dir "${ghostty_vt_deps_SOURCE_DIR}/${_hp_vt_hash}")
    endif()
    file(GLOB _hp_vt_notices LIST_DIRECTORIES FALSE "${_hp_vt_dir}/LICENSE*" "${_hp_vt_dir}/NOTICE*")
    if(NOT _hp_vt_notices)
      message(FATAL_ERROR "No licence notices found for the libghostty-vt dependency ${_hp_vt_name}")
    endif()
    install(FILES ${_hp_vt_notices} DESTINATION "${_hp_vt_licenses}/${_hp_vt_name}" COMPONENT terminal-licenses)
  endforeach()
  include("${CMAKE_CURRENT_LIST_DIR}/zig-license.cmake")
  impulsor_find_zig_license(_hp_zig_license "${IMPULSOR_ZIG}")
  install(FILES "${_hp_zig_license}" DESTINATION "${_hp_vt_licenses}/zig" COMPONENT terminal-licenses)
  # Ghostty's Zig package for uucode omits the notices linked by its LICENSE.md.
  install(FILES "${PROJECT_SOURCE_DIR}/scripts/release-notices/uucode/LICENSE_unicode"
    "${PROJECT_SOURCE_DIR}/scripts/release-notices/uucode/LICENSE_Bjoern_Hoehrmann"
    DESTINATION "${_hp_vt_licenses}/uucode/licenses" COMPONENT terminal-licenses)
endif()

if(BUILD_TESTING AND NOT IMPULSOR_LIBRARY_ONLY)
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
