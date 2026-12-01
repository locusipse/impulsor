# The scenario library (lua/impulsor.lua, embedded) and the bundle builder (design 3.1, gap G2 option a).
planar_impulsor_add_module(scenario
  LAYER domain
  DOMAIN scenario
  INTERFACES scenario.cppm
  SOURCES scenario.cpp
  PRIVATE_DEPS glaze::glaze centurion_engine::crypto
  TEST_DEPS
    glaze::glaze
    planar_impulsor::activities
    centurion_engine::activity
    centurion_engine::async
    centurion_engine::extension
    centurion_engine::runtime
    centurion_engine::store
    centurion_engine::workflow)

# scenario.cpp embeds the library with #embed; rebuild it when the library changes.
set_property(SOURCE scenario.cpp APPEND PROPERTY OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/lua/impulsor.lua")

# The T-071 scenarios the tests run.
if(TARGET planar_impulsor_scenario_tests)
  target_compile_definitions(planar_impulsor_scenario_tests
    PRIVATE IMPULSOR_SCENARIOS="${PROJECT_SOURCE_DIR}/scenarios")
endif()
