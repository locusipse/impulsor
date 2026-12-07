# The POSIX pseudo-terminal layer of impulsor's own backend: a program on a pty, started, fed, resized, signalled and
# reaped (ADR 0009). macOS first; the tests run the session probe (src/tools/session_probe).
impulsor_add_module(session_pty
  LAYER domain
  DOMAIN session
  INTERFACES pty.cppm
  SOURCES pty.cpp
  DEPS impulsor::session
  ENGINE_FREE)

# The tests start the probe by its path.
if(TARGET impulsor_session_pty_tests)
  target_compile_definitions(impulsor_session_pty_tests PRIVATE IMPULSOR_SESSION_PROBE="$<TARGET_FILE:impulsor_session_probe>")
  add_dependencies(impulsor_session_pty_tests impulsor_session_probe)
endif()
