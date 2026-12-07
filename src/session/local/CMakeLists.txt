# The local host: impulsor's own terminal backend, `session::host` over a pseudo-terminal and libghostty-vt, with one I/O
# thread, an event log and a derived status (ADR 0009). macOS first; the tests run the session probe.
impulsor_add_module(session_local
  LAYER domain
  DOMAIN session
  INTERFACES local.cppm
  SOURCES local.cpp
  DEPS impulsor::session
  PRIVATE_DEPS impulsor::session_pty impulsor::session_vt impulsor::session_recording impulsor::host_machine
  TEST_DEPS impulsor::session_recording
  ENGINE_FREE)

# The tests start the probe by its path.
if(TARGET impulsor_session_local_tests)
  target_compile_definitions(impulsor_session_local_tests PRIVATE IMPULSOR_SESSION_PROBE="$<TARGET_FILE:impulsor_session_probe>")
  add_dependencies(impulsor_session_local_tests impulsor_session_probe)
endif()
