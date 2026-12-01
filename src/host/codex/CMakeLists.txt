# The Codex host reader: rollouts, turns, subagents and the opening context.
planar_impulsor_add_module(host_codex
  LAYER domain
  DOMAIN host
  INTERFACES codex.cppm
  PRIVATE_INTERFACES zstd.cppm
  SOURCES codex.cpp index.cpp classify.cpp zstd.cpp
  PRIVATE_DEPS glaze::glaze zstd::zstd)

# The redacted rollouts the tests read (provenance in testdata/README.md).
if(TARGET planar_impulsor_host_codex_tests)
  target_compile_definitions(planar_impulsor_host_codex_tests
    PRIVATE IMPULSOR_CODEX_TESTDATA="${CMAKE_CURRENT_SOURCE_DIR}/testdata")
endif()
