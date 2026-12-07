# The `impulsor` binary: the engine's runtime with impulsor's activities and commands (architecture 3.11).
if(IMPULSOR_VT)
  set(local_session_dependency impulsor::session_local)
endif()
impulsor_add_executable(impulsor
  LAYER cmd
  ENTRY main.cpp
  OUTPUT_NAME impulsor
  INTERFACES application.cppm
  SOURCES application.cpp
  DEPS
    impulsor::activities
    impulsor::backend
    impulsor::backend_herdr
    impulsor::evidence
    impulsor::host_claude
    impulsor::host_codex
    impulsor::host_machine
    impulsor::scenario
    impulsor::session
    ${local_session_dependency}
    impulsor::store
    impulsor::viewer
    glaze::glaze
    centurion_engine::async
    centurion_engine::cli
    centurion_engine::crypto
    centurion_engine::extension
    centurion_engine::runtime
    centurion_engine::store
    centurion_engine::version)

foreach(target impulsor impulsor_tests)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE IMPULSOR_VERSION="${PROJECT_VERSION}")
    if(IMPULSOR_VT)
      target_compile_definitions(${target} PRIVATE IMPULSOR_VT)
    endif()
  endif()
endforeach()
