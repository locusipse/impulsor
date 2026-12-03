cmake_minimum_required(VERSION 4.5)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --preset debug")
endif()

# Must precede project() so the C++ compiler is detected with std-module support.
include(cmake/import-std-gate.cmake)

project(planar_impulsor
  VERSION 0.2.0
  DESCRIPTION "Scripted live chats with coding agents through herdr, on centurion-engine"
  LANGUAGES C CXX)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS PLANAR_IMPULSOR_LLVM_MIN_MAJOR)
  message(FATAL_ERROR
    "planar-impulsor requires LLVM clang ${PLANAR_IMPULSOR_LLVM_MIN_MAJOR}+ selected by cmake/llvm-toolchain.cmake; "
    "got ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}. Configure through a preset.")
endif()

# CMake 4.5 reports a toolchain that cannot provide `import std` through this message.
if(CMAKE_CXX_COMPILER_IMPORT_STD_ERROR_MESSAGE)
  message(FATAL_ERROR "${CMAKE_CXX_COMPILER} cannot provide `import std`: ${CMAKE_CXX_COMPILER_IMPORT_STD_ERROR_MESSAGE}")
endif()

include(CTest)
include(cmake/dependencies.cmake)
include(cmake/architecture.cmake)
include(cmake/targets.cmake)
include(cmake/lint.cmake)

# centurion-engine, built from the git submodule at extern/centurion-engine until both repositories are public
# (docs/engine.md). Its sanitizer follows this build's; only the engine targets linked here are built.
set(CENTURION_ENGINE_SANITIZER "${PLANAR_IMPULSOR_SANITIZER}" CACHE STRING "" FORCE)
add_subdirectory(extern/centurion-engine EXCLUDE_FROM_ALL SYSTEM)

add_subdirectory(src)

planar_impulsor_check_architecture()
planar_impulsor_write_test_manifest()
