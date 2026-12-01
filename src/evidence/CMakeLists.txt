# The grader's export of a run: one JSONL file from the engine's history and prompter's records (design 3.6, R14).
herdr_prompter_add_module(evidence
  LAYER domain
  DOMAIN evidence
  INTERFACES evidence.cppm
  SOURCES evidence.cpp grader.cpp
  DEPS herdr_prompter::store centurion_engine::store
  PRIVATE_DEPS glaze::glaze centurion_engine::version)

# Tested end to end through `prompter export` (src/cmds/prompter/prompter.t.cpp).
