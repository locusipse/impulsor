# The libghostty-vt wrapper: a byte stream in, a screen, a cursor and the terminal's own signals out.
impulsor_add_module(session_vt
  LAYER domain
  DOMAIN session
  INTERFACES vt.cppm
  SOURCES vt.cpp
  DEPS impulsor::session
  PRIVATE_DEPS ghostty::vt
  ENGINE_FREE)
