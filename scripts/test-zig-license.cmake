# Tests cmake/zig-license.cmake without a build: cmake -P scripts/test-zig-license.cmake
# Every stand-in is a new file under build/zig-license-test/; no program of the machine is linked or written.

cmake_minimum_required(VERSION 3.30)

set(_root "${CMAKE_CURRENT_LIST_DIR}/..")
set(_work "${_root}/build/zig-license-test")

# Child mode: print the licence found for CASE_ZIG, or fail as a configure would.
if(CASE_ZIG)
  include("${_root}/cmake/zig-license.cmake")
  impulsor_find_zig_license(_found "${CASE_ZIG}")
  message(STATUS "found ${_found}")
  return()
endif()

file(REMOVE_RECURSE "${_work}")

function(_case name zig license expect)
  file(WRITE "${_work}/${name}/${zig}" "stand-in\n")
  if(license)
    file(WRITE "${_work}/${name}/${license}" "MIT\n")
  endif()
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DCASE_ZIG=${_work}/${name}/${zig}" -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
                  OUTPUT_VARIABLE _out ERROR_VARIABLE _err RESULT_VARIABLE _result)
  if(expect)
    if(NOT _result EQUAL 0 OR NOT _out MATCHES "found [^\n]*${name}/${expect}")
      message(FATAL_ERROR "${name}: ${_result} ${_out} ${_err}")
    endif()
  elseif(_result EQUAL 0 OR NOT _err MATCHES "Licence notice missing for Zig")
    message(FATAL_ERROR "${name}: accepted a Zig with no licence: ${_out} ${_err}")
  endif()
endfunction()

_case(archive zig LICENSE LICENSE)
_case(homebrew bin/zig LICENSE LICENSE)
_case(none bin/zig "" "")
file(REMOVE_RECURSE "${_work}")
message(STATUS "zig-license: PASS")
