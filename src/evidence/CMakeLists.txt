# The grader's export of a run: one JSONL file from the engine's history and impulsor's records (docs/cli.md, R14).
impulsor_add_module(evidence
  LAYER domain
  DOMAIN evidence
  INTERFACES evidence.cppm
  SOURCES evidence.cpp grader.cpp
  DEPS impulsor::store centurion_engine::store
  PRIVATE_DEPS glaze::glaze centurion_engine::version)

# Tested end to end through `impulsor export` (src/cmds/impulsor/impulsor.t.cpp).
