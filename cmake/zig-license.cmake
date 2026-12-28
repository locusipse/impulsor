# Zig's licence. libghostty-vt is built with Zig, so parts of Zig's standard library and compiler runtime are compiled
# into it, under Zig's MIT licence.

include_guard(GLOBAL)

# Sets `out` to the licence file of the Zig installation that holds the program `zig`. Zig's own archives keep LICENSE
# beside the program; Homebrew keeps it one directory above bin/. IMPULSOR_ZIG_LICENSE names it for any other layout.
function(impulsor_find_zig_license out zig)
  if(IMPULSOR_ZIG_LICENSE)
    set(_candidates "${IMPULSOR_ZIG_LICENSE}")
  else()
    file(REAL_PATH "${zig}" _real)
    cmake_path(GET _real PARENT_PATH _bin)
    cmake_path(GET _bin PARENT_PATH _prefix)
    set(_candidates "${_bin}/LICENSE" "${_prefix}/LICENSE")
  endif()
  foreach(_candidate IN LISTS _candidates)
    if(EXISTS "${_candidate}" AND NOT IS_DIRECTORY "${_candidate}")
      set(${out} "${_candidate}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  message(FATAL_ERROR "Licence notice missing for Zig: none of ${_candidates}. Set IMPULSOR_ZIG_LICENSE to its file.")
endfunction()
