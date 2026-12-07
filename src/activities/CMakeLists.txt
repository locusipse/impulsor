# The impulsor activities on the engine's extension registry (architecture 3.2, 3.13): their frozen contracts, the engine
# adapter over impulsor.driver, and the bookkeeping and precondition steps that touch only the engine's records.
impulsor_add_module(activities
  LAYER domain
  DOMAIN activities
  INTERFACES activities.cppm
  PRIVATE_INTERFACES json.cppm
  SOURCES activities.cpp contract.cpp bookkeeping.cpp precondition.cpp
  DEPS
    impulsor::driver
    centurion_engine::activity
    centurion_engine::async
    centurion_engine::extension
    centurion_engine::store
  PRIVATE_DEPS
    glaze::glaze
    centurion_engine::crypto
  TEST_DEPS
    glaze::glaze
    impulsor::digest
    centurion_engine::crypto
    centurion_engine::runtime
    centurion_engine::workflow)

# The redacted Codex rollouts the tests replay (src/host/codex/testdata/README.md).
if(TARGET impulsor_activities_tests)
  target_compile_definitions(impulsor_activities_tests
    PRIVATE IMPULSOR_CODEX_TESTDATA="${PROJECT_SOURCE_DIR}/src/host/codex/testdata")
endif()
