cmake_minimum_required(VERSION 4.5)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --preset debug")
endif()

# Must precede project() so the C++ compiler is detected with std-module support.
include(cmake/import-std-gate.cmake)

project(herdr_prompter
  VERSION 0.1.0
  DESCRIPTION "Scripted live chats with coding agents through herdr, on centurion-engine"
  LANGUAGES C CXX)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS HERDR_PROMPTER_LLVM_MIN_MAJOR)
  message(FATAL_ERROR
    "herdr-prompter requires LLVM clang ${HERDR_PROMPTER_LLVM_MIN_MAJOR}+ selected by cmake/llvm-toolchain.cmake; "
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

add_subdirectory(src)

herdr_prompter_check_architecture()
herdr_prompter_write_test_manifest()
