# The session interface and its first implementation, over any terminal backend.
impulsor_add_module(session
  LAYER domain
  DOMAIN session
  INTERFACES session.cppm
  SOURCES session.cpp
  DEPS impulsor::backend
  ENGINE_FREE)

# The local backend's layers need libghostty-vt, built with Zig (cmake/dependencies.cmake); macOS first.
if(IMPULSOR_VT)
  add_subdirectory(vt)
  add_subdirectory(pty)
  add_subdirectory(recording)
  add_subdirectory(local)
  impulsor_add_session_library(impulsor::session impulsor::session_local impulsor::session_recording)
endif()
