# The grader's export of a run: one JSONL file from the engine's history and impulsor's records (design 3.6, R14).
planar_impulsor_add_module(evidence
  LAYER domain
  DOMAIN evidence
  INTERFACES evidence.cppm
  SOURCES evidence.cpp grader.cpp
  DEPS planar_impulsor::store centurion_engine::store
  PRIVATE_DEPS glaze::glaze centurion_engine::version)

# Tested end to end through `impulsor export` (src/cmds/impulsor/impulsor.t.cpp).
