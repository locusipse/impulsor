cmake_minimum_required(VERSION 4.5)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --preset debug")
endif()

# Must precede project() so the C++ compiler is detected with std-module support.
include(cmake/import-std-gate.cmake)

project(impulsor
  VERSION 0.2.0
  DESCRIPTION "Scripted live chats with coding agents through herdr, on centurion-engine"
  LANGUAGES C CXX)

# A parent project supplies its own toolchain and may not define our toolchain's minimum-version variable.
if(NOT DEFINED IMPULSOR_LLVM_MIN_MAJOR)
  set(IMPULSOR_LLVM_MIN_MAJOR 23)
endif()
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS IMPULSOR_LLVM_MIN_MAJOR)
  message(FATAL_ERROR
    "impulsor requires LLVM clang ${IMPULSOR_LLVM_MIN_MAJOR}+ selected by cmake/llvm-toolchain.cmake; "
    "got ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}. Configure through a preset.")
endif()

# CMake 4.5 reports a toolchain that cannot provide `import std` through this message.
if(CMAKE_CXX_COMPILER_IMPORT_STD_ERROR_MESSAGE)
  message(FATAL_ERROR "${CMAKE_CXX_COMPILER} cannot provide `import std`: ${CMAKE_CXX_COMPILER_IMPORT_STD_ERROR_MESSAGE}")
endif()

option(IMPULSOR_LIBRARY_ONLY "Configure only the engine-free local session library" OFF)
if(NOT IMPULSOR_LIBRARY_ONLY)
  include(CTest)
endif()
include(cmake/dependencies.cmake)
include(cmake/architecture.cmake)
include(cmake/targets.cmake)

if(NOT IMPULSOR_LIBRARY_ONLY)
  include(cmake/lint.cmake)
  # The CLI and scenario suite use the engine from this checkout's submodule (docs/engine.md).
  set(CENTURION_ENGINE_SANITIZER "${IMPULSOR_SANITIZER}" CACHE STRING "" FORCE)
  add_subdirectory(extern/centurion-engine EXCLUDE_FROM_ALL SYSTEM)
  # The notices of the packages linked into bin/impulsor, for the release archive.
  include(cmake/licenses.cmake)
  impulsor_install_third_party_licenses()
endif()

add_subdirectory(src)

impulsor_check_architecture()
if(NOT IMPULSOR_LIBRARY_ONLY)
  impulsor_write_test_manifest()
endif()
