# The session interface and its first implementation, over any terminal backend (architecture 5.1, ADR 0009).
impulsor_add_module(session
  LAYER domain
  DOMAIN session
  INTERFACES session.cppm
  SOURCES session.cpp
  DEPS impulsor::backend
  ENGINE_FREE)
