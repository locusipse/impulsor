# First-party target helpers. Every production target is created here so that
# language, module, warning and sanitizer policy is uniform and every target is
# registered with the architecture checker. Policy never reaches vendored
# targets.
#
#   impulsor_add_module(<name>
#     LAYER lib|domain
#     [DOMAIN <name>]            # required for LAYER domain
#     INTERFACES <file.cppm>...  # exported module interface units and partitions
#     [PRIVATE_INTERFACES <file.cppm>...]  # internal partitions, importable only
#                                          # by this module's own units
#     [SOURCES <file.cpp>...]    # implementation units
#     [DEPS <target>...]         # PUBLIC: imported by the interface
#     [PRIVATE_DEPS <target>...] # used only by implementation units
#     [TEST_DEPS <target>...]    # extra dependencies of the colocated tests
#     [ENGINE_FREE])             # part of the terminal library: see below
#
#   Creates the static library impulsor_<name> and the alias
#   impulsor::<name>, which is what consumers link.
#
#   ENGINE_FREE marks the module as part of the engine-free terminal library
#   (products: impulsor/architecture/architecture.md, section 5). It sets IMPULSOR_ENGINE_FREE on the
#   target and records the colocated test target in IMPULSOR_TEST_TARGET.
#   impulsor_check_architecture() then fails the configure when the module or
#   its tests link centurion-engine (directly or transitively, aliases
#   resolved), link a registered module that is not ENGINE_FREE, or when a
#   .cppm, .cpp or .t.cpp file beside the CMakeLists.txt imports, includes or
#   names centurion. Vendored third-party targets are not first-party and pass.
#
#   impulsor_add_executable(<target>
#     LAYER cmd|service|tool
#     ENTRY <main.cpp>           # excluded from the colocated test binary
#     [OUTPUT_NAME <name>]
#     [INTERFACES <file.cppm>...] # the binary's own modules (context, handlers),
#                                 # private to it and compiled into its tests
#     [SOURCES <file>...]
#     [DEPS <target>...]
#     [TEST_DEPS <target>...])
#
# Colocated tests are the *.t.cpp files in the calling directory (for an
# executable, also in its subdirectories, such as handlers/<domain>/). They build into <target>_tests and are registered per case.

include_guard(GLOBAL)

option(IMPULSOR_WARNINGS_AS_ERRORS "Treat first-party compiler warnings as errors" OFF)
set(IMPULSOR_SANITIZER "" CACHE STRING
  "Sanitizers for first-party targets and tests: empty, address+undefined, or thread")
set_property(CACHE IMPULSOR_SANITIZER PROPERTY STRINGS "" "address+undefined" "thread")

set(IMPULSOR_TEST_TIMEOUT 60 CACHE STRING "Per-case CTest timeout in seconds")

if(IMPULSOR_SANITIZER STREQUAL "address+undefined")
  set(_hp_sanitizer_flags -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
elseif(IMPULSOR_SANITIZER STREQUAL "thread")
  set(_hp_sanitizer_flags -fsanitize=thread -fno-omit-frame-pointer)
elseif(IMPULSOR_SANITIZER STREQUAL "")
  set(_hp_sanitizer_flags "")
else()
  message(FATAL_ERROR "IMPULSOR_SANITIZER='${IMPULSOR_SANITIZER}' is not one of: empty, address+undefined, thread")
endif()

function(_impulsor_apply_policy target)
  set_target_properties("${target}" PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES ON
    CXX_MODULE_STD ON)
  target_compile_options("${target}" PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wsign-conversion
    -Wnon-virtual-dtor
    -Wold-style-cast
    -Woverloaded-virtual
    -Wimplicit-fallthrough
    $<$<BOOL:${IMPULSOR_WARNINGS_AS_ERRORS}>:-Werror>)
  if(_hp_sanitizer_flags)
    # PUBLIC so that every executable linking an instrumented library links
    # the sanitizer runtime too.
    target_compile_options("${target}" PUBLIC ${_hp_sanitizer_flags})
    target_link_options("${target}" PUBLIC ${_hp_sanitizer_flags})
  endif()
endfunction()

function(_impulsor_add_colocated_tests owner)
  if(IMPULSOR_LIBRARY_ONLY)
    return()
  endif()
  cmake_parse_arguments(PARSE_ARGV 1 arg "RECURSE" "" "SOURCES;INTERFACES;LINK")
  if(arg_RECURSE)
    file(GLOB_RECURSE tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.t.cpp")
  else()
    file(GLOB tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.t.cpp")
  endif()
  if(NOT tests OR NOT BUILD_TESTING OR NOT PROJECT_IS_TOP_LEVEL)
    return()
  endif()
  if(NOT COMMAND catch_discover_tests)
    message(FATAL_ERROR "${owner} has colocated tests but Catch2 test registration is unavailable.")
  endif()

  set(test_target "${owner}_tests")
  add_executable("${test_target}" ${arg_SOURCES} ${tests})
  if(arg_INTERFACES)
    target_sources("${test_target}"
      PRIVATE
        FILE_SET CXX_MODULES
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES ${arg_INTERFACES})
  endif()
  _impulsor_apply_policy("${test_target}")
  target_link_libraries("${test_target}" PRIVATE ${arg_LINK} Catch2::Catch2WithMain)
  impulsor_register_test_target("${test_target}")
  set_property(GLOBAL APPEND PROPERTY IMPULSOR_TEST_EXECUTABLES "$<TARGET_FILE:${test_target}>")

  # PRE_TEST discovery lists cases when CTest runs, keeping builds free of
  # test execution so a no-change build does no work.
  catch_discover_tests("${test_target}"
    TEST_PREFIX "${owner}: "
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
      LABELS "unit;${owner}"
      TIMEOUT "${IMPULSOR_TEST_TIMEOUT}")
endfunction()

function(impulsor_add_module name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "ENGINE_FREE" "LAYER;DOMAIN" "INTERFACES;PRIVATE_INTERFACES;SOURCES;DEPS;PRIVATE_DEPS;TEST_DEPS")
  set(target "impulsor_${name}")
  if(NOT arg_LAYER STREQUAL "lib" AND NOT arg_LAYER STREQUAL "domain")
    message(FATAL_ERROR "impulsor_add_module(${name}): LAYER must be lib or domain")
  endif()
  if(arg_LAYER STREQUAL "domain" AND NOT arg_DOMAIN)
    message(FATAL_ERROR "impulsor_add_module(${name}): LAYER domain requires DOMAIN")
  endif()
  if(NOT arg_INTERFACES)
    message(FATAL_ERROR "impulsor_add_module(${name}): at least one INTERFACES file is required")
  endif()

  add_library("${target}" STATIC)
  add_library("impulsor::${name}" ALIAS "${target}")
  target_sources("${target}"
    PUBLIC
      FILE_SET CXX_MODULES
      BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
      FILES ${arg_INTERFACES}
    PRIVATE
      ${arg_SOURCES})
  if(arg_PRIVATE_INTERFACES)
    target_sources("${target}"
      PRIVATE
        FILE_SET internal_modules
        TYPE CXX_MODULES
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES ${arg_PRIVATE_INTERFACES})
  endif()
  _impulsor_apply_policy("${target}")
  target_link_libraries("${target}" PUBLIC ${arg_DEPS} PRIVATE ${arg_PRIVATE_DEPS})

  impulsor_register_target("${target}" "${arg_LAYER}")
  if(arg_DOMAIN)
    set_property(TARGET "${target}" PROPERTY IMPULSOR_DOMAIN "${arg_DOMAIN}")
  endif()

  _impulsor_add_colocated_tests("${target}" LINK "${target}" ${arg_TEST_DEPS})
  if(arg_ENGINE_FREE)
    set_property(TARGET "${target}" PROPERTY IMPULSOR_ENGINE_FREE TRUE)
    if(TARGET "${target}_tests")
      set_property(TARGET "${target}" PROPERTY IMPULSOR_TEST_TARGET "${target}_tests")
    endif()
  endif()
endfunction()

# One consumer-facing target for the local host and replay. The module targets remain the providers of their BMIs.
function(impulsor_add_session_library)
  add_library(impulsor_session_library INTERFACE)
  add_library(impulsor::session_library ALIAS impulsor_session_library)
  target_link_libraries(impulsor_session_library INTERFACE ${ARGN})
  impulsor_register_target(impulsor_session_library domain)
  set_target_properties(impulsor_session_library PROPERTIES IMPULSOR_DOMAIN session IMPULSOR_ENGINE_FREE TRUE)
endfunction()

function(impulsor_add_executable target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "LAYER;ENTRY;OUTPUT_NAME" "INTERFACES;SOURCES;DEPS;TEST_DEPS")
  if(NOT arg_LAYER MATCHES "^(cmd|service|tool)$")
    message(FATAL_ERROR "impulsor_add_executable(${target}): LAYER must be cmd, service or tool")
  endif()
  if(NOT arg_ENTRY)
    message(FATAL_ERROR "impulsor_add_executable(${target}): ENTRY is required")
  endif()

  add_executable("${target}" "${arg_ENTRY}" ${arg_SOURCES})
  if(arg_INTERFACES)
    target_sources("${target}"
      PRIVATE
        FILE_SET CXX_MODULES
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES ${arg_INTERFACES})
  endif()
  _impulsor_apply_policy("${target}")
  target_link_libraries("${target}" PRIVATE ${arg_DEPS})
  if(arg_OUTPUT_NAME)
    set_property(TARGET "${target}" PROPERTY OUTPUT_NAME "${arg_OUTPUT_NAME}")
  endif()
  set_property(TARGET "${target}" PROPERTY RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
  impulsor_register_target("${target}" "${arg_LAYER}")

  if(NOT arg_LAYER STREQUAL "tool")
    install(TARGETS "${target}" RUNTIME)
  endif()

  # Command and service tests compile the implementation sources with Catch2's
  # entry point instead of the application's main().
  _impulsor_add_colocated_tests("${target}" RECURSE SOURCES ${arg_SOURCES} INTERFACES ${arg_INTERFACES}
    LINK ${arg_DEPS} ${arg_TEST_DEPS})
endfunction()

# Writes <build>/test-executables.txt, listing every colocated test binary, for
# scripts/check-test-discovery.sh.
function(impulsor_write_test_manifest)
  get_property(executables GLOBAL PROPERTY IMPULSOR_TEST_EXECUTABLES)
  list(JOIN executables "\n" content)
  file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/test-executables.txt" CONTENT "${content}\n")
endfunction()
