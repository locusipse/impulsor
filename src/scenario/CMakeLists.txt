# The scenario library (lua/prompter.lua, embedded) and the bundle builder (design 3.1, gap G2 option a).
herdr_prompter_add_module(scenario
  LAYER domain
  DOMAIN scenario
  INTERFACES scenario.cppm
  SOURCES scenario.cpp
  PRIVATE_DEPS glaze::glaze centurion_engine::crypto
  TEST_DEPS
    glaze::glaze
    herdr_prompter::activities
    centurion_engine::activity
    centurion_engine::async
    centurion_engine::extension
    centurion_engine::runtime
    centurion_engine::store
    centurion_engine::workflow)

# scenario.cpp embeds the library with #embed; rebuild it when the library changes.
set_property(SOURCE scenario.cpp APPEND PROPERTY OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/lua/prompter.lua")

# The T-071 scenarios the tests run.
if(TARGET herdr_prompter_scenario_tests)
  target_compile_definitions(herdr_prompter_scenario_tests
    PRIVATE PROMPTER_SCENARIOS="${PROJECT_SOURCE_DIR}/scenarios")
endif()
