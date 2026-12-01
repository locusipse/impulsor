# The impulsor activities on the engine's extension registry (design 3.2, 3.13): the chat steps, and the campaign's
# setup and teardown steps.
planar_impulsor_add_module(activities
  LAYER domain
  DOMAIN activities
  INTERFACES activities.cppm
  PRIVATE_INTERFACES support.cppm
  SOURCES activities.cpp support.cpp launch.cpp send.cpp await_turn.cpp capture.cpp bookkeeping.cpp campaign.cpp machine.cpp
  DEPS
    planar_impulsor::backend
    planar_impulsor::host_codex
    planar_impulsor::host_claude
    planar_impulsor::host_machine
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
if(TARGET planar_impulsor_activities_tests)
  target_compile_definitions(planar_impulsor_activities_tests
    PRIVATE IMPULSOR_CODEX_TESTDATA="${PROJECT_SOURCE_DIR}/src/host/codex/testdata")
endif()
