# The `prompter` binary: the engine's runtime with herdr-prompter's activities and commands (design 3.11).
herdr_prompter_add_executable(prompter
  LAYER cmd
  ENTRY main.cpp
  OUTPUT_NAME prompter
  INTERFACES application.cppm
  SOURCES application.cpp
  DEPS
    herdr_prompter::activities
    herdr_prompter::backend
    herdr_prompter::backend_herdr
    herdr_prompter::evidence
    herdr_prompter::host_claude
    herdr_prompter::host_codex
    herdr_prompter::scenario
    herdr_prompter::store
    herdr_prompter::viewer
    glaze::glaze
    centurion_engine::async
    centurion_engine::cli
    centurion_engine::extension
    centurion_engine::runtime
    centurion_engine::store
    centurion_engine::version)

foreach(target prompter prompter_tests)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE PROMPTER_VERSION="${PROJECT_VERSION}")
  endif()
endforeach()
