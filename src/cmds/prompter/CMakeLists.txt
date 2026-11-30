# The `prompter` binary: the engine's runtime with herdr-prompter's commands (docs/design.md section 2). It starts
# with `version`; the run, scenario and binding commands arrive with the activities that need them.
herdr_prompter_add_executable(prompter
  LAYER cmd
  ENTRY main.cpp
  OUTPUT_NAME prompter
  INTERFACES application.cppm
  SOURCES application.cpp
  DEPS
    herdr_prompter::host_codex
    centurion_engine::cli
    centurion_engine::runtime
    centurion_engine::version)

foreach(target prompter prompter_tests)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE PROMPTER_VERSION="${PROJECT_VERSION}")
  endif()
endforeach()
