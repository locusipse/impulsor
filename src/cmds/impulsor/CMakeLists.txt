# The `impulsor` binary: the engine's runtime with planar-impulsor's activities and commands (design 3.11).
planar_impulsor_add_executable(impulsor
  LAYER cmd
  ENTRY main.cpp
  OUTPUT_NAME impulsor
  INTERFACES application.cppm
  SOURCES application.cpp
  DEPS
    planar_impulsor::activities
    planar_impulsor::backend
    planar_impulsor::backend_herdr
    planar_impulsor::evidence
    planar_impulsor::host_claude
    planar_impulsor::host_codex
    planar_impulsor::host_machine
    planar_impulsor::scenario
    planar_impulsor::store
    planar_impulsor::viewer
    glaze::glaze
    centurion_engine::async
    centurion_engine::cli
    centurion_engine::extension
    centurion_engine::runtime
    centurion_engine::store
    centurion_engine::version)

foreach(target impulsor impulsor_tests)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE IMPULSOR_VERSION="${PROJECT_VERSION}")
  endif()
endforeach()
