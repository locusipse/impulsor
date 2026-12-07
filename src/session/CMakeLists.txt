# The session interface and its first implementation, over any terminal backend (architecture 5.1, ADR 0009).
impulsor_add_module(session
  LAYER domain
  DOMAIN session
  INTERFACES session.cppm
  SOURCES session.cpp
  DEPS impulsor::backend
  ENGINE_FREE)

# The local backend's layers need libghostty-vt, built with Zig (cmake/dependencies.cmake, ADR 0009); macOS first.
if(IMPULSOR_VT)
  add_subdirectory(vt)
  add_subdirectory(pty)
  add_subdirectory(recording)
  add_subdirectory(local)
  impulsor_add_session_library(impulsor::session impulsor::session_local impulsor::session_recording)
endif()
