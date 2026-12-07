cmake_minimum_required(VERSION 4.5)
project(impulsor_session_consumer LANGUAGES C CXX)

if(NOT SESSION_TEST_IMPULSOR_SOURCE)
  message(FATAL_ERROR "Pass the Impulsor source directory in SESSION_TEST_IMPULSOR_SOURCE")
endif()

if(SESSION_TEST_ENGINE_SOURCE)
  add_subdirectory("${SESSION_TEST_ENGINE_SOURCE}" engine EXCLUDE_FROM_ALL)
  if(NOT TARGET centurion_engine::runtime)
    message(FATAL_ERROR "The parent project's engine target was not configured")
  endif()
  get_property(parent_vendor_cache CACHE CPM_SOURCE_CACHE PROPERTY VALUE)
endif()

set(IMPULSOR_LIBRARY_ONLY ON)
set(IMPULSOR_VT ON)
add_subdirectory("${SESSION_TEST_IMPULSOR_SOURCE}" impulsor EXCLUDE_FROM_ALL)
if(NOT TARGET impulsor::session_library)
  message(FATAL_ERROR "Impulsor did not expose its session library")
endif()
if(TARGET impulsor OR TARGET impulsor::activities OR TARGET impulsor::store OR
   TARGET impulsor_session_probe OR TARGET impulsor_session_local_tests OR TARGET impulsor_tests)
  message(FATAL_ERROR "Impulsor configured CLI, orchestration or test targets in library-only mode")
endif()
if(NOT SESSION_TEST_ENGINE_SOURCE AND TARGET centurion_engine::runtime)
  message(FATAL_ERROR "Impulsor introduced the engine in library-only mode")
endif()
get_property(impulsor_children DIRECTORY "${SESSION_TEST_IMPULSOR_SOURCE}" PROPERTY SUBDIRECTORIES)
if("${SESSION_TEST_IMPULSOR_SOURCE}/extern/centurion-engine" IN_LIST impulsor_children)
  message(FATAL_ERROR "Impulsor configured its own engine subdirectory")
endif()
if(SESSION_TEST_ENGINE_SOURCE)
  get_property(vendor_cache_after CACHE CPM_SOURCE_CACHE PROPERTY VALUE)
  if(NOT vendor_cache_after STREQUAL parent_vendor_cache)
    message(FATAL_ERROR "Impulsor changed the parent project's vendor cache")
  endif()
endif()

add_executable(session_consumer main.cpp)
set_target_properties(session_consumer PROPERTIES
  CXX_STANDARD 26
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES ON
  CXX_MODULE_STD ON)
target_link_libraries(session_consumer PRIVATE impulsor::session_library)

enable_testing()
add_test(NAME session_consumer COMMAND session_consumer)
set_tests_properties(session_consumer PROPERTIES TIMEOUT 20)
