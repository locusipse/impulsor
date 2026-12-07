# asciicast v3 recording and libghostty-vt replay (ADR 0009).
impulsor_add_module(session_recording
  LAYER domain
  DOMAIN session
  INTERFACES recording.cppm
  SOURCES recording.cpp
  DEPS impulsor::session
  PRIVATE_DEPS impulsor::session_vt glaze::glaze
  TEST_DEPS glaze::glaze
  ENGINE_FREE)
