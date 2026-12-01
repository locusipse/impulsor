# The prompter activities on the engine's extension registry (design 3.2): launch, send, await_turn, capture.
herdr_prompter_add_module(activities
  LAYER domain
  DOMAIN activities
  INTERFACES activities.cppm
  PRIVATE_INTERFACES support.cppm
  SOURCES activities.cpp support.cpp launch.cpp send.cpp await_turn.cpp capture.cpp bookkeeping.cpp campaign.cpp
  DEPS
    herdr_prompter::backend
    herdr_prompter::host_codex
    herdr_prompter::host_claude
    centurion_engine::activity
    centurion_engine::async
    centurion_engine::extension
    centurion_engine::store
  PRIVATE_DEPS
    glaze::glaze
    centurion_engine::crypto
  TEST_DEPS
    glaze::glaze
    centurion_engine::runtime
    centurion_engine::workflow)

# The redacted Codex rollouts the tests replay (src/host/codex/testdata/README.md).
if(TARGET herdr_prompter_activities_tests)
  target_compile_definitions(herdr_prompter_activities_tests
    PRIVATE PROMPTER_CODEX_TESTDATA="${PROJECT_SOURCE_DIR}/src/host/codex/testdata")
endif()
