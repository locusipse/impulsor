# The Codex host reader: rollouts, turns, subagents and the opening context.
herdr_prompter_add_module(host_codex
  LAYER domain
  DOMAIN host
  INTERFACES codex.cppm
  PRIVATE_INTERFACES zstd.cppm
  SOURCES codex.cpp index.cpp classify.cpp zstd.cpp
  PRIVATE_DEPS glaze::glaze zstd::zstd)

# The redacted rollouts the tests read (provenance in testdata/README.md).
if(TARGET herdr_prompter_host_codex_tests)
  target_compile_definitions(herdr_prompter_host_codex_tests
    PRIVATE PROMPTER_CODEX_TESTDATA="${CMAKE_CURRENT_SOURCE_DIR}/testdata")
endif()
