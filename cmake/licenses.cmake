# Licence notices of the third-party packages linked into bin/impulsor, other than libghostty-vt and its
# dependencies (component terminal-licenses, in dependencies.cmake). scripts/release.sh installs this component,
# third-party-licenses, into the release archive under licenses/<package>/.
#
# Each entry names a CPM package and the notice files of its pinned tree. The engine's packages are read from
# the engine submodule at its pinned commit (extern/centurion-engine/vendor/). Configure fails when a package or
# one of its notice files is missing, so a dependency update that moves a notice is caught here.
#
# Not listed: Catch2, linked into the tests only, and SQLite, whose author disclaims copyright (public domain).
# Lua keeps its licence in doc/readme.html (and src/lua.h); the readme is installed. RE2's util/rune.cc has a
# notice of its own, which RE2's LICENSE does not hold, so the file is installed.

include_guard(GLOBAL)

function(impulsor_install_third_party_licenses)
  set(_packages
    "zstd|LICENSE,COPYING"
    "ftxui|LICENSE"
    "glaze|LICENSE"
    "lua|doc/readme.html"
    "re2|LICENSE,util/rune.cc"
    "absl|LICENSE"
    "botan|license.txt"
    "quill|LICENSE"
    "CLI11|LICENSE"
    "uuidv7|LICENSE")
  foreach(_entry IN LISTS _packages)
    string(REPLACE "|" ";" _parts "${_entry}")
    list(POP_FRONT _parts _name)
    string(REPLACE "," ";" _files "${_parts}")
    set(_dir "${CPM_PACKAGE_${_name}_SOURCE_DIR}")
    if(NOT _dir OR NOT IS_DIRECTORY "${_dir}")
      message(FATAL_ERROR "No source tree for ${_name}, whose licence ships with the release binary.")
    endif()
    string(TOLOWER "${_name}" _dest)
    foreach(_file IN LISTS _files)
      if(NOT EXISTS "${_dir}/${_file}")
        message(FATAL_ERROR "The licence notice ${_dir}/${_file} of ${_name} is missing.")
      endif()
      install(FILES "${_dir}/${_file}" DESTINATION "licenses/${_dest}" COMPONENT third-party-licenses)
    endforeach()
  endforeach()

  # On macOS the release archive ships this LLVM's libc++, libc++abi and libunwind beside the programs, so it carries
  # LLVM's licence. Elsewhere they are linked statically, which LLVM's exception covers.
  if(APPLE)
    if(NOT EXISTS "${IMPULSOR_LLVM_ROOT}/LICENSE.TXT")
      message(FATAL_ERROR "Licence notice missing for LLVM: ${IMPULSOR_LLVM_ROOT}/LICENSE.TXT")
    endif()
    install(FILES "${IMPULSOR_LLVM_ROOT}/LICENSE.TXT" DESTINATION "licenses/llvm" COMPONENT third-party-licenses)
  endif()
endfunction()
