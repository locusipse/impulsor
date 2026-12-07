# The terminal and host work as operations that name no engine type (architecture 3.2, 5.2): launch, send, await_turn,
# capture, await_quiet and the campaign's fixture, host_config and release steps. The engine activities wrap it.
impulsor_add_module(driver
  LAYER domain
  DOMAIN driver
  INTERFACES driver.cppm
  PRIVATE_INTERFACES support.cppm
  SOURCES driver.cpp support.cpp launch.cpp send.cpp await_turn.cpp capture.cpp quiet.cpp machine.cpp
  DEPS
    impulsor::backend
    impulsor::host_codex
    impulsor::host_machine
    impulsor::session
  PRIVATE_DEPS
    impulsor::host_claude
    impulsor::digest
    glaze::glaze
  TEST_DEPS
    glaze::glaze
    impulsor::host_claude
  ENGINE_FREE)

# The redacted Codex rollouts the tests replay (src/host/codex/testdata/README.md).
if(TARGET impulsor_driver_tests)
  target_compile_definitions(impulsor_driver_tests
    PRIVATE IMPULSOR_CODEX_TESTDATA="${PROJECT_SOURCE_DIR}/src/host/codex/testdata")
endif()
